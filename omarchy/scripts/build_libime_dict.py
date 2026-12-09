#!/usr/bin/env python3
"""Convert curated word/pinyin/weight TSV table to libime text format and optionally compile with libime_pinyindict."""

from __future__ import annotations

import argparse
import os
import pathlib
import re
import subprocess
import sys
import tempfile

SYLLABLE_RE = re.compile(r"^[a-z]+$")


def normalize_line(line: str, line_no: int) -> tuple[str, str] | None:
    stripped = line.strip()
    if not stripped or stripped.startswith("#"):
        return None
    parts = [p.strip() for p in stripped.split("\t") if p.strip()]
    if len(parts) < 2:
        parts = stripped.split(None, 2)
    if len(parts) < 2:
        raise ValueError(f"Line {line_no}: expected <word>\\t<pinyin>[\\t<weight>], got {line!r}")

    word = parts[0]
    raw_pinyin = parts[1].replace("'", " ").replace("ü", "v").replace("u:", "v").lower()
    syllables = [s for s in raw_pinyin.split() if s]
    if not word or not syllables:
        raise ValueError(f"Line {line_no}: empty word or pinyin: {line!r}")
    for sy in syllables:
        if not SYLLABLE_RE.fullmatch(sy):
            raise ValueError(f"Line {line_no}: invalid syllable {sy!r} in {line!r}")

    return word, "'".join(syllables)


MAX_INPUT_BYTES = 64 * 1024 * 1024


def convert_to_libime_text(input_path: pathlib.Path) -> tuple[str, int]:
    size = input_path.stat().st_size
    if size > MAX_INPUT_BYTES:
        raise ValueError(f"Input file exceeds {MAX_INPUT_BYTES} byte safety limit: {input_path} ({size} bytes)")
    seen: set[tuple[str, str]] = set()
    out_lines: list[str] = []
    for idx, line in enumerate(input_path.read_text(encoding="utf-8").splitlines(), 1):
        parsed = normalize_line(line, idx)
        if parsed is None:
            continue
        if parsed in seen:
            continue
        seen.add(parsed)
        word, py = parsed
        # Use 0.0 cost in the supplementary trie so KenLM unigram/bigram scores remain natural.
        out_lines.append(f"{word} {py} 0.0\n")
    return "".join(out_lines), len(out_lines)


def main(argv: list[str] | None = None) -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--input", required=True, type=pathlib.Path, help="Input TSV dictionary path")
    parser.add_argument("--output", type=pathlib.Path, help="Output binary .dict path")
    parser.add_argument("--pinyindict", default="libime_pinyindict", help="Path or command name for libime_pinyindict")
    parser.add_argument("--text-only", type=pathlib.Path, help="Write converted libime text file and exit")
    args = parser.parse_args(argv)

    if not args.input.is_file():
        print(f"error: input file not found: {args.input}", file=sys.stderr)
        return 1
    if not args.text_only and not args.output:
        print("error: --output is required unless --text-only is specified", file=sys.stderr)
        return 1

    text_payload, entry_count = convert_to_libime_text(args.input)
    if entry_count == 0:
        print(f"error: no dictionary entries parsed from {args.input}", file=sys.stderr)
        return 1

    if args.text_only:
        args.text_only.parent.mkdir(parents=True, exist_ok=True)
        args.text_only.write_text(text_payload, encoding="utf-8")
        print(f"Wrote {entry_count} libime text entries to {args.text_only}")
        return 0

    assert args.output is not None
    args.output.parent.mkdir(parents=True, exist_ok=True)

    fd, tmp_txt_str = tempfile.mkstemp(prefix="arong_libime_", suffix=".txt", dir=str(args.output.parent))
    tmp_txt = pathlib.Path(tmp_txt_str)
    tmp_dict = args.output.with_name(f".{args.output.name}.tmp.{os.getpid()}")
    try:
        with os.fdopen(fd, "w", encoding="utf-8") as handle:
            handle.write(text_payload)
        subprocess.run([args.pinyindict, str(tmp_txt), str(tmp_dict)], check=True)
        if not tmp_dict.is_file() or tmp_dict.stat().st_size == 0:
            raise RuntimeError(f"libime_pinyindict produced empty output: {tmp_dict}")
        os.replace(tmp_dict, args.output)
    finally:
        tmp_txt.unlink(missing_ok=True)
        if tmp_dict.exists():
            tmp_dict.unlink(missing_ok=True)

    print(f"Compiled {entry_count} entries into {args.output} ({args.output.stat().st_size} bytes)")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
