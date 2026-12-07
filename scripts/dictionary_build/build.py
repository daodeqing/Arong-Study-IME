"""构建流程：自包含生成 Windows 端精简双库（msime.db + english.db），写清单与校验和并验证，通过后再替换 MetasequoiaImeDict/out/。"""

from __future__ import annotations

import hashlib
import importlib.util
import json
import shutil
import sqlite3
import time
from collections import defaultdict
from contextlib import closing
from datetime import datetime, timezone
from pathlib import Path

from . import english_db, inputs, pinyin_db, textutil

ROOT = Path(__file__).resolve().parents[2]
DICT_ROOT = ROOT / "MetasequoiaImeDict"
OUT = DICT_ROOT / "out"
BACKUP = DICT_ROOT / "out.bak"
CACHE = DICT_ROOT / "cache" / "inputs"
MARKER = "local-dictionary.json"
REPOSITORY = "daodeqing/Arong-Study-IME"
NOTICE_FILES: tuple[str, ...] = ()

# 均衡档（目标：msime.db 42–55 MB，english.db <= 1.5 MB）
BASE_MIN_WEIGHT = 1
BASE_MIN_WEIGHT_3PLUS = 5
EXT_MIN_WEIGHT = 20
EXT_MIN_WEIGHT_3PLUS = 40
TENCENT_MIN_WEIGHT = 1
THUOCL_IT_MIN_FREQ = 500

_spec = importlib.util.spec_from_file_location("dictionary_product", ROOT / "scripts" / "dictionary_product.py")
_product = importlib.util.module_from_spec(_spec)
_spec.loader.exec_module(_product)


class Stages:
    """逐阶段打印耗时与结果。"""

    def __call__(self, name: str, action):
        print(f"[build] {name}", flush=True)
        started = time.perf_counter()
        summary = action()
        print(f"[done] {name} in {time.perf_counter() - started:.1f}s: {summary}", flush=True)
        return summary


def build_msime(
    source: inputs.Inputs,
    path: Path,
    stage: Stages,
    *,
    export_omarchy_path: Path | None = None,
) -> None:
    single_chars: list[pinyin_db.Word] = []
    base_words: list[pinyin_db.Word] = []
    ext_words: list[pinyin_db.Word] = []
    tencent_words: list[pinyin_db.Word] = []
    thuocl_words: list[pinyin_db.Word] = []
    dev_spoken_words: list[pinyin_db.Word] = []

    def load_single():
        nonlocal single_chars
        single_chars = pinyin_db.parse_rime_yaml_entries(
            source.frost("cn_dicts/8105.dict.yaml"),
            min_weight=0,
            max_chars=1,
            basic_cjk_only=False,
        )
        return f"{len(single_chars)} single chars"

    stage("rime-frost-8105", load_single)

    def load_phrases():
        nonlocal base_words, ext_words, tencent_words
        base_words = pinyin_db.parse_rime_yaml_entries(
            source.frost("cn_dicts/base.dict.yaml"),
            min_weight=BASE_MIN_WEIGHT,
            min_weight_3plus=BASE_MIN_WEIGHT_3PLUS,
        )
        ext_words = pinyin_db.parse_rime_yaml_entries(
            source.frost("cn_dicts/ext.dict.yaml"),
            min_weight=EXT_MIN_WEIGHT,
            min_weight_3plus=EXT_MIN_WEIGHT_3PLUS,
        )
        tencent_words = pinyin_db.parse_rime_yaml_entries(
            source.frost("cn_dicts/tencent.dict.yaml"),
            min_weight=TENCENT_MIN_WEIGHT,
            min_weight_3plus=TENCENT_MIN_WEIGHT,
        )
        return f"base={len(base_words)}, ext={len(ext_words)}, tencent={len(tencent_words)}"

    stage("rime-frost-phrases", load_phrases)

    def load_thuocl_and_dev():
        nonlocal thuocl_words, dev_spoken_words
        unambiguous = pinyin_db.extract_unambiguous_char_readings(single_chars)
        existing_readings: dict[str, list[tuple[str, int]]] = defaultdict(list)
        for word in (*base_words, *ext_words):
            existing_readings[word.value].append((word.key, word.weight))
        thuocl_words = pinyin_db.annotate_thuocl_it(
            source.thuocl_it,
            unambiguous,
            existing_readings,
            min_freq=THUOCL_IT_MIN_FREQ,
        )
        dev_spoken_words = pinyin_db.parse_word_list(
            textutil.read(source.dev_spoken_words),
            "dictionaries/dev_spoken_words.tsv",
        )
        return f"THUOCL_IT={len(thuocl_words)} annotated, dev_spoken={len(dev_spoken_words)}"

    stage("thuocl-it-and-dev-spoken", load_thuocl_and_dev)

    if export_omarchy_path is not None:
        stage(
            "export-omarchy-dict",
            lambda: f"{pinyin_db.export_omarchy_dict(export_omarchy_path, [dev_spoken_words, thuocl_words])} entries -> {export_omarchy_path}",
        )

    connection = sqlite3.connect(path)
    try:
        def populate_quanpin():
            total_rows, tables = pinyin_db.build_quanpin(
                connection,
                [single_chars, base_words, ext_words, tencent_words, thuocl_words, dev_spoken_words],
            )
            return f"{total_rows} unique rows across {tables} tbl_* tables (with covering indexes)"

        stage("quanpin-tables-and-covering-indexes", populate_quanpin)

        def corrections():
            name = "pinyin-reading-corrections.txt"
            entries = pinyin_db.parse_reading_corrections(textutil.read(source.reading_corrections), name)
            removed, migrated, clean = pinyin_db.apply_reading_corrections(connection, entries, name)
            return f"{len(entries)} rules: {removed} removed ({migrated} migrated to correct reading), {clean} already absent"

        stage("reading-corrections", corrections)

        def quick_phrases():
            pinyin_db.build_quick_phrases(connection)
            return "empty quick_parases table"

        stage("quick-phrases", quick_phrases)
        textutil.integrity_check(connection)
        with connection:
            textutil.analyze(connection, optimize=True)
    finally:
        connection.close()
    textutil.freeze(path)


def build_english(source: inputs.Inputs, path: Path, msime: Path, stage: Stages) -> bytes:
    """构建精简版 english.db 并返回 SCOWL Copyright 原文。"""
    package = english_db.read_scowl_package(source.scowl)
    notice_text = package.copyright.decode("utf-8")
    connection = sqlite3.connect(path)
    try:
        def build():
            base = english_db.parse_rime_en_yaml(textutil.read(source.frost("en_dicts/en.dict.yaml")), "en.dict.yaml")
            ext = english_db.parse_rime_en_yaml(
                textutil.read(source.frost("en_dicts/en_ext.dict.yaml")), "en_ext.dict.yaml"
            )
            ext_added = english_db.merge_words(base, ext)
            with closing(sqlite3.connect(f"file:{msime}?mode=ro", uri=True)) as pinyin:
                stats = english_db.build_slim_english_and_glosses(
                    connection,
                    base,
                    source.ecdict,
                    pinyin,
                    english_db.letter_forms(package),
                    notice_text,
                )
            return (
                f"{stats['distinct_words']} words in {stats['word_rows']} rows (+{ext_added} from en_ext), "
                f"{stats['en_zh']} en->zh, {stats['zh_en']} zh->en"
            )

        stage("english-and-glosses", build)
    finally:
        connection.close()
    textutil.freeze(path)
    return package.copyright


def build_all(
    source: inputs.Inputs,
    staging: Path,
    *,
    export_omarchy_path: Path | None = None,
) -> None:
    stage = Stages()
    build_msime(source, staging / "msime.db", stage, export_omarchy_path=export_omarchy_path)
    build_english(source, staging / "english.db", staging / "msime.db", stage)


def check_outputs(directory: Path) -> None:
    """与引擎/打包契约对应的最低检查：精简双库、复合覆盖索引、无废弃表。"""
    with closing(sqlite3.connect(f"file:{directory / 'msime.db'}?mode=ro", uri=True)) as msime:
        tables = {row[0] for row in msime.execute("SELECT name FROM sqlite_master WHERE type='table'")}
        for retired in ("wubi86", "japanese_lexicon"):
            if retired in tables:
                raise ValueError(f"msime.db 不应包含已裁剪表：{retired}")
        for table in ("tbl_1_a", "tbl_2_n", "tbl_others_s"):
            if table not in tables or not msime.execute(f'SELECT 1 FROM "{table}" LIMIT 1').fetchone():
                raise ValueError(f"msime.db 缺少表或表为空：{table}")
        indexes = {row[0] for row in msime.execute("SELECT name FROM sqlite_master WHERE type='index'")}
        for index in ("idx_key_wt_1_a", "idx_jp_wt_1_a"):
            if index not in indexes:
                raise ValueError(f"msime.db 缺少复合覆盖索引：{index}")
        if "quick_parases" not in tables:
            raise ValueError("msime.db 缺少表：quick_parases")
        if msime.execute('SELECT 1 FROM "quick_parases" LIMIT 1').fetchone():
            raise ValueError("msime.db 的 quick_parases 不应带内置快捷短语")

    with closing(sqlite3.connect(f"file:{directory / 'english.db'}?mode=ro", uri=True)) as english:
        columns = list(english.execute("PRAGMA table_info(english_words)"))
        if "weight" not in {c[1] for c in columns} or [c[1] for c in columns if c[5] > 0] != ["word", "display"]:
            raise ValueError("english.db 的 english_words schema 与 Windows 端不符")
        tables = {row[0] for row in english.execute("SELECT name FROM sqlite_master WHERE type='table'")}
        for table in ("en_zh_glosses", "zh_en_glosses"):
            if table not in tables or not english.execute(f'SELECT 1 FROM "{table}" LIMIT 1').fetchone():
                raise ValueError(f"english.db 缺少或为空表：{table}")
        user_version = english.execute("PRAGMA user_version").fetchone()[0]
        if user_version != 3:
            raise ValueError(f"english.db PRAGMA user_version={user_version}, expected 3")


def write_manifests(directory: Path, commit: str, dirty: bool, source: inputs.Inputs) -> None:
    files = {
        name: {"sha256": inputs.sha256(directory / name), "size": (directory / name).stat().st_size}
        for name in sorted(_product.DESKTOP_FILES_V2)
    }
    lock = json.loads(inputs.LOCK.read_text(encoding="utf-8"))
    manifest = {
        "manifest_version": 1,
        "profile": "desktop",
        "format_version": 2,
        "engine_compatibility": {"dictionary_format": 2},
        "source": {"repository": REPOSITORY, "path": ".", "commit": commit, "dirty": dirty},
        "sqlite_journal_mode": "delete",
        "format_contract_commit": commit,
        "custom_dictionary_commit": commit,
        "custom_dictionary_repository": REPOSITORY,
        "custom_dictionary_path": "dictionaries",
        "references": {
            "rime_frost": {"repository": f"https://github.com/{lock['rime_frost']['repository']}.git", "commit": source.rime_frost_commit},
            "thuocl": {"repository": f"https://github.com/{lock['thuocl']['repository']}.git", "commit": source.thuocl_commit},
            "msime": {"repository": f"https://github.com/{lock['msime']['repository']}.git", "commit": source.msime_commit},
            **{name: {"url": entry["url"], "sha256": entry["sha256"]} for name, entry in lock["external"].items()},
        },
        "features": ["pinyin", "quick_phrases", "english"],
        "files": files,
    }
    (directory / _product.MANIFEST_NAME).write_text(
        json.dumps(manifest, indent=2, ensure_ascii=False) + "\n", encoding="utf-8"
    )
    _product.verify_product(directory, "desktop")

    outputs = sorted(set(_product.DESKTOP_FILES_V2) | set(NOTICE_FILES) | {_product.MANIFEST_NAME})
    (directory / "SHA256SUMS.txt").write_text(
        "".join(f"{inputs.sha256(directory / name)}  {name}\n" for name in outputs), encoding="utf-8"
    )
    marker = {
        "built_from": "source",
        "repository": REPOSITORY,
        "custom_dictionary_commit": commit,
        "dirty": dirty,
        "builder": builder_digest(),
        "built_at": datetime.now(timezone.utc).isoformat(timespec="seconds"),
        "files": {name: inputs.sha256(directory / name) for name in outputs + ["SHA256SUMS.txt"]},
    }
    (directory / MARKER).write_text(json.dumps(marker, indent=2, ensure_ascii=False) + "\n", encoding="utf-8")


def builder_digest() -> str:
    digest = hashlib.sha256()
    here = Path(__file__).resolve().parent
    extra = [ROOT / "scripts" / "build-dictionary.py", ROOT / "dictionaries" / "dev_spoken_words.tsv"]
    for path in sorted([*here.glob("*.py"), here / "inputs.lock.json", *extra]):
        if path.is_file():
            digest.update(path.name.encode("utf-8") + b"\0" + path.read_bytes().replace(b"\r\n", b"\n") + b"\0")
    return digest.hexdigest()


def stale_reason(commit: str, dirty: bool) -> str | None:
    try:
        marker = verify_out()
    except ValueError as error:
        return str(error)
    if dirty or not commit:
        return "工作区有未提交的改动"
    if marker.get("dirty"):
        return "上次构建时工作区有未提交的改动"
    if marker.get("custom_dictionary_commit") != commit:
        return f"仓库提交已从 {marker.get('custom_dictionary_commit', '')[:12]} 变为 {commit[:12]}"
    if marker.get("builder") != builder_digest():
        return "构建脚本或词表输入有改动"
    return None


def verify_out() -> dict:
    marker_path = OUT / MARKER
    if not marker_path.is_file():
        raise ValueError(f"{OUT} 不是 build-dictionary.py 构建的词库（没有 {MARKER}）")
    marker = json.loads(marker_path.read_text(encoding="utf-8"))
    for name, digest in marker["files"].items():
        path = OUT / name
        if not path.is_file() or inputs.sha256(path) != digest:
            raise ValueError(f"{name} 与 {MARKER} 记录的摘要不符，重新运行 build-dictionary.py")
    return marker


def install(staging: Path) -> None:
    if OUT.exists():
        if not (OUT / MARKER).is_file() and not BACKUP.exists():
            print(f"备份旧词库到 {BACKUP}")
            shutil.copytree(OUT, BACKUP)
        shutil.rmtree(OUT)
    shutil.copytree(staging, OUT)
