#!/usr/bin/env python3
"""从仓内固定上游源自包含构建精简版 Windows 词库，写到 MetasequoiaImeDict/out/。

读取 scripts/dictionary_build/inputs.lock.json 固定的上游源（rime-frost 8105/base/ext/tencent/en/en_ext、
THUOCL_IT、msime 读音纠错、ECDICT、SCOWL）以及仓内 dictionaries/dev_spoken_words.tsv，产出：

    msime.db    精简全拼表（含日常口语/开发高频词、读音纠错、复合覆盖索引）+ 空的 quick_parases
    english.db  精简英文前缀候选与中英双向释义（ECDICT + SCOWL）
    以及 dictionary-manifest.json（format_version=2）、SHA256SUMS.txt、local-dictionary.json

可选加 --export-omarchy 同步导出 omarchy/data/arong_dev_spoken.txt。
"""

from __future__ import annotations

import argparse
import sqlite3
import subprocess
import sys
import tempfile
import time
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))

from dictionary_build import build, inputs  # noqa: E402


def main() -> None:
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("--verify", action="store_true", help="只校验 out/ 是否仍是本脚本构建的结果")
    parser.add_argument("--if-stale", action="store_true",
                        help="out/ 已由当前提交和当前构建脚本构建、且工作区干净时跳过，否则重新构建")
    parser.add_argument("--export-omarchy", action="store_true",
                        help="同步导出供 Omarchy libime_pinyindict 使用的 omarchy/data/arong_dev_spoken.txt")
    args = parser.parse_args()

    if args.verify:
        marker = build.verify_out()
        state = "，有未提交改动" if marker.get("dirty") else ""
        commit = marker["custom_dictionary_commit"][:12] or "不是 Git 工作区"
        print(f"词库已就绪：{build.OUT}（{commit}{state}）")
        return

    commit, dirty = inputs.git_state(build.ROOT)
    print(f"仓库提交：{commit[:12] or '不是 Git 工作区'}{'（词库相关路径有未提交改动）' if dirty else ''}")
    if args.if_stale and not args.export_omarchy:
        reason = build.stale_reason(commit, dirty)
        if reason is None:
            print(f"词库已是最新：{build.OUT}")
            return
        print(f"重新构建词库：{reason}")

    source = inputs.fetch(build.ROOT, build.CACHE)
    export_path = build.ROOT / "omarchy" / "data" / "arong_dev_spoken.txt" if args.export_omarchy else None
    started = time.perf_counter()
    build.DICT_ROOT.mkdir(parents=True, exist_ok=True)
    with tempfile.TemporaryDirectory(dir=build.DICT_ROOT, prefix="incoming-") as temporary:
        staging = Path(temporary)
        build.build_all(source, staging, export_omarchy_path=export_path)
        build.check_outputs(staging)
        build.write_manifests(staging, commit, dirty, source)
        build.install(staging)
    build.verify_out()
    print(f"词库构建完毕（{time.perf_counter() - started:.0f}s）：{build.OUT}")


if __name__ == "__main__":
    try:
        main()
    except (OSError, ValueError, KeyError, sqlite3.Error, subprocess.CalledProcessError) as error:
        raise SystemExit(f"失败：{error}") from error
