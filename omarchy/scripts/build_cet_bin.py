#!/usr/bin/env python3
"""Compile server/assets/vocabulary/cet.json into a zero-copy mmap ACET v1 binary table.

Binary format (little-endian):
  Header (32 bytes):
    magic[4]            = b"ACET"
    version (uint32)    = 1
    entry_count (u32)   = number of EntryRecord structs
    form_count (u32)    = number of FormRecord structs
    string_pool_off(u32)= byte offset where NUL-terminated UTF-8 string pool begins
    string_pool_len(u32)= byte length of string pool
    payload_crc32 (u32) = IEEE CRC32 over bytes [32 .. file_size)
    reserved (u32)      = 0

  EntryRecord[entry_count] (20 bytes each, sorted lexicographically by ASCII word):
    word_off (u32)
    phonetic_off (u32)
    pos_off (u32)
    gloss_off (u32)
    flags (u32)         = 1 for CET4, 2 for CET6

  FormRecord[form_count] (8 bytes each, sorted lexicographically by ASCII form):
    form_off (u32)
    entry_index (u32)

  String pool (NUL-terminated UTF-8 strings; offset 0 is always "").
"""

from __future__ import annotations

import argparse
import json
import pathlib
import struct
import sys
import zlib

HEADER_FMT = "<4sIIIIIII"
ENTRY_FMT = "<IIIII"
FORM_FMT = "<II"
HEADER_SIZE = struct.calcsize(HEADER_FMT)
ENTRY_SIZE = struct.calcsize(ENTRY_FMT)
FORM_SIZE = struct.calcsize(FORM_FMT)

LEVEL_CET4 = 1
LEVEL_CET6 = 2


class StringPool:
    def __init__(self) -> None:
        self._buf = bytearray(b"\x00")
        self._offsets: dict[str, int] = {"": 0}

    def add(self, text: str) -> int:
        existing = self._offsets.get(text)
        if existing is not None:
            return existing
        encoded = text.encode("utf-8")
        if b"\x00" in encoded:
            encoded = encoded.replace(b"\x00", b" ")
        offset = len(self._buf)
        self._buf.extend(encoded)
        self._buf.append(0)
        self._offsets[text] = offset
        return offset

    def to_bytes(self) -> bytes:
        return bytes(self._buf)


MAX_INPUT_BYTES = 64 * 1024 * 1024


def build_cet_bin(input_path: pathlib.Path, output_path: pathlib.Path) -> tuple[int, int, int]:
    if not input_path.is_file():
        raise FileNotFoundError(f"Input file not found: {input_path}")
    size = input_path.stat().st_size
    if size > MAX_INPUT_BYTES:
        raise ValueError(f"Input file exceeds {MAX_INPUT_BYTES} byte safety limit: {input_path} ({size} bytes)")
    raw = json.loads(input_path.read_text(encoding="utf-8"))
    if raw.get("schema") != 1:
        raise ValueError(f"Unsupported cet.json schema: {raw.get('schema')!r}")

    dedup_entries: dict[str, tuple[str, int, str, str, str, list[str]]] = {}
    for row in raw.get("entries", []):
        word = str(row.get("word", "")).strip().lower()
        level_str = str(row.get("level", "")).strip()
        gloss = str(row.get("gloss", "")).strip()
        if not word or not gloss:
            continue
        if level_str == "CET4":
            level_flag = LEVEL_CET4
        elif level_str == "CET6":
            level_flag = LEVEL_CET6
        else:
            continue
        phonetic = str(row.get("phonetic", "")).strip()
        pos = str(row.get("pos", "")).strip()
        forms = [
            str(f).strip().lower()
            for f in row.get("forms", [])
            if isinstance(f, str) and str(f).strip()
        ]
        dedup_entries[word] = (word, level_flag, phonetic, pos, gloss, forms)

    sorted_words = sorted(dedup_entries.keys())
    pool = StringPool()
    entry_records: list[bytes] = []
    form_map: dict[str, int] = {}

    for idx, word in enumerate(sorted_words):
        w, level_flag, phonetic, pos, gloss, forms = dedup_entries[word]
        entry_records.append(
            struct.pack(
                ENTRY_FMT,
                pool.add(w),
                pool.add(phonetic),
                pool.add(pos),
                pool.add(gloss),
                level_flag,
            )
        )
        for form in forms:
            if form != w and form not in dedup_entries and form not in form_map:
                form_map[form] = idx

    sorted_forms = sorted(form_map.keys())
    form_records: list[bytes] = []
    for form in sorted_forms:
        form_records.append(struct.pack(FORM_FMT, pool.add(form), form_map[form]))

    pool_bytes = pool.to_bytes()
    entry_count = len(entry_records)
    form_count = len(form_records)
    string_pool_off = HEADER_SIZE + entry_count * ENTRY_SIZE + form_count * FORM_SIZE

    payload = b"".join(entry_records) + b"".join(form_records) + pool_bytes
    payload_crc32 = zlib.crc32(payload) & 0xFFFFFFFF

    header = struct.pack(
        HEADER_FMT,
        b"ACET",
        1,
        entry_count,
        form_count,
        string_pool_off,
        len(pool_bytes),
        payload_crc32,
        0,
    )

    output_path.parent.mkdir(parents=True, exist_ok=True)
    tmp_path = output_path.with_suffix(output_path.suffix + ".tmp")
    tmp_path.write_bytes(header + payload)
    tmp_path.replace(output_path)
    return entry_count, form_count, HEADER_SIZE + len(payload)


def main(argv: list[str]) -> int:
    parser = argparse.ArgumentParser(description="Compile cet.json to ACET v1 binary dictionary.")
    default_input = (
        pathlib.Path(__file__).resolve().parents[2]
        / "server"
        / "assets"
        / "vocabulary"
        / "cet.json"
    )
    parser.add_argument("--input", type=pathlib.Path, default=default_input)
    parser.add_argument("--output", type=pathlib.Path, required=True)
    args = parser.parse_args(argv)

    entries, forms, total_bytes = build_cet_bin(args.input, args.output)
    print(f"Built {args.output}: {entries} entries, {forms} inflected forms, {total_bytes} bytes")
    return 0


if __name__ == "__main__":
    raise SystemExit(main(sys.argv[1:]))
