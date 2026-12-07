"""msime.db 构建器：精简全拼表（rime-frost + THUOCL_IT + dev_spoken_words + 读音纠错）、
复合覆盖索引 idx_key_wt_* / idx_jp_wt_*，以及兼容旧用户词库回放契约的空表 quick_parases。

同时支持导出供 Omarchy 端 libime_pinyindict 编译使用的日常口语/开发高频词文本。
"""

from __future__ import annotations

import importlib.util
import sqlite3
from collections import defaultdict
from dataclasses import dataclass
from pathlib import Path

from . import textutil

_ROOT = Path(__file__).resolve().parents[2]
_spec = importlib.util.spec_from_file_location("dictionary_format", _ROOT / "engine/contracts/dictionary/format.py")
_format = importlib.util.module_from_spec(_spec)
_spec.loader.exec_module(_format)

QUANPIN_TABLES: list[str] = _format.quanpin_tables()
_SHIPPED = frozenset(QUANPIN_TABLES)

CREATE_QUANPIN_TABLE = (
    '\ncreate table if not exists {} (\n   "key" text, -- 全拼拼音\n   "jp" text, -- 全拼简拼\n'
    '   "value" text, -- 对应的汉字或者词组\n   "weight" integer default 0 -- 权重\n);\n'
)
CREATE_QUICK_PHRASES = (
    '\n            CREATE TABLE quick_parases (\n                "key" TEXT NOT NULL,\n                "value" TEXT NOT NULL,\n'
    '                "weight" INTEGER NOT NULL DEFAULT 0,\n                UNIQUE("key", "value")\n            )\n            '
)
QUICK_PHRASE_INDEXES = ('CREATE INDEX idx_quick_parases_key_weight ON quick_parases("key", "weight" DESC)',)


def pinyin_table(key: str) -> str | None:
    table = _format.pinyin_table(key)
    return table if table in _SHIPPED else None


def jianpin(key: str) -> str:
    syllables = key.split("'")
    if any(not syllable for syllable in syllables):
        raise ValueError(f"{key!r} has an empty syllable")
    return "".join(syllable[0] for syllable in syllables)


def is_quanpin(key: str) -> bool:
    return bool(key) and all(s and s.isascii() and s.isalpha() and s.islower() for s in key.split("'")) and pinyin_table(key) is not None


def _is_basic_cjk(text: str) -> bool:
    return bool(text) and all(0x4E00 <= ord(ch) <= 0x9FFF or ord(ch) == 0x3007 for ch in text)


@dataclass
class Word:
    value: str
    key: str
    weight: int


def parse_rime_yaml_entries(
    path: Path,
    *,
    min_weight: int = 0,
    min_weight_3plus: int | None = None,
    max_chars: int = 10,
    basic_cjk_only: bool = True,
) -> list[Word]:
    """解析 Rime .dict.yaml（跳过 ... 表头），规范化拼音为 ' 分隔，并按字数/权重过滤噪声。"""
    text = textutil.without_bom(textutil.read(path))
    in_body = False
    has_header = False
    entries: dict[tuple[str, str], int] = {}

    for raw_line in textutil.universal_lines(text):
        stripped = raw_line.strip()
        if not in_body:
            if stripped == "...":
                in_body = True
                has_header = True
            continue
        if not stripped or stripped.startswith("#"):
            continue
        parts = stripped.split("\t")
        if len(parts) < 2:
            continue
        value = parts[0].strip()
        if not value or len(value) > max_chars:
            continue
        if basic_cjk_only and not _is_basic_cjk(value):
            continue

        syllables = parts[1].strip().lower().split()
        if not syllables:
            continue
        key = "'".join(syllables)
        if not is_quanpin(key):
            continue

        weight = 0
        if len(parts) >= 3:
            parsed = textutil.parse_int(parts[2].strip())
            if parsed is not None:
                weight = max(parsed, 0)

        if weight < min_weight:
            continue
        if min_weight_3plus is not None and len(value) >= 3 and weight < min_weight_3plus:
            continue

        pair = (key, value)
        prev = entries.get(pair)
        if prev is None or weight > prev:
            entries[pair] = weight

    if not has_header:
        raise ValueError(f"{path}: expected Rime YAML header terminator '...'")

    return [Word(value=value, key=key, weight=weight) for (key, value), weight in entries.items()]


def parse_word_list(text: str, name: str) -> list[Word]:
    """解析仓内 TSV（`词<TAB>全拼<TAB>权重`）。格式错误直接失败；重复的 (拼音, 词) 留权重高的。"""
    entries: dict[tuple[str, str], Word] = {}
    for number, line in enumerate(textutil.without_bom(text).splitlines(), start=1):
        stripped = line.strip()
        if not stripped or stripped.startswith("#"):
            continue
        fields = stripped.split("\t")
        if len(fields) != 3:
            raise ValueError(f"{name}:{number}: expected word, pinyin and weight: {line!r}")
        value, key, weight_text = (field.strip() for field in fields)
        if not value:
            raise ValueError(f"{name}:{number}: the word is empty")
        if not is_quanpin(key):
            raise ValueError(f"{name}:{number}: {key!r} is not quanpin separated by \"'\"")
        weight = textutil.parse_int(weight_text)
        if weight is None:
            raise ValueError(f"{name}:{number}: weight {weight_text!r} is not an integer")
        if weight < 1:
            raise ValueError(f"{name}:{number}: weight {weight} is below 1")
        previous = entries.get((key, value))
        if previous is None or previous.weight < weight:
            entries[(key, value)] = Word(value, key, weight)
    return list(entries.values())


def extract_unambiguous_char_readings(single_char_words: list[Word]) -> dict[str, str]:
    """从 8105 单字表提取无歧义读音（唯一读音或主读音权重占该字总权重 >= 85%）。"""
    by_char: dict[str, list[tuple[str, int]]] = defaultdict(list)
    for word in single_char_words:
        if len(word.value) == 1:
            by_char[word.value].append((word.key, max(word.weight, 1)))

    unambiguous: dict[str, str] = {}
    for ch, readings in by_char.items():
        readings.sort(key=lambda item: (-item[1], item[0]))
        if len(readings) == 1:
            unambiguous[ch] = readings[0][0]
            continue
        total = sum(w for _, w in readings)
        if total > 0 and readings[0][1] * 100 >= total * 85:
            unambiguous[ch] = readings[0][0]
    return unambiguous


def annotate_thuocl_it(
    thuocl_path: Path,
    unambiguous_chars: dict[str, str],
    existing_word_readings: dict[str, list[tuple[str, int]]],
    *,
    min_freq: int = 500,
) -> list[Word]:
    """用 8105 无歧义单字读音与已有词读音确定性标注 THUOCL_IT，不依赖第三方分词/注音库。"""
    text = textutil.without_bom(textutil.read(thuocl_path))
    annotated: dict[tuple[str, str], int] = {}

    for raw_line in textutil.universal_lines(text):
        stripped = raw_line.strip()
        if not stripped or stripped.startswith("#"):
            continue
        parts = stripped.split("\t")
        if len(parts) < 2:
            continue
        word = parts[0].strip()
        freq = textutil.parse_int(parts[1].strip())
        if not word or freq is None or freq < min_freq:
            continue
        if not (2 <= len(word) <= 6) or not _is_basic_cjk(word):
            continue

        scaled = min(max(freq // 20, 200), 15000)

        known = existing_word_readings.get(word)
        if known:
            # 已知多读音时提升主读音权重
            best_key = max(known, key=lambda item: item[1])[0]
            pair = (best_key, word)
            if scaled > annotated.get(pair, 0):
                annotated[pair] = scaled
            continue

        syllables: list[str] = []
        ok = True
        for ch in word:
            py = unambiguous_chars.get(ch)
            if py is None:
                ok = False
                break
            syllables.append(py)
        if not ok:
            continue
        key = "'".join(syllables)
        if not is_quanpin(key):
            continue
        pair = (key, word)
        if scaled > annotated.get(pair, 0):
            annotated[pair] = scaled

    return [Word(value=value, key=key, weight=weight) for (key, value), weight in annotated.items()]


def build_quanpin(connection: sqlite3.Connection, word_lists: list[list[Word]]) -> tuple[int, int]:
    """按表聚合全部词条并在 Python 侧去重（保留最高权重），建表并创建复合覆盖索引。

    返回 (写入总行数, 涵盖非空表数)。
    """
    per_table: dict[str, dict[tuple[str, str], int]] = {table: {} for table in QUANPIN_TABLES}
    for words in word_lists:
        for word in words:
            table = pinyin_table(word.key)
            if table is None:
                continue
            pair = (word.key, word.value)
            bucket = per_table[table]
            prev = bucket.get(pair)
            if prev is None or word.weight > prev:
                bucket[pair] = word.weight

    total_rows = 0
    populated_tables = 0
    with connection:
        for table in QUANPIN_TABLES:
            connection.execute(f"\ndrop table if exists {table};\n")
            connection.execute(CREATE_QUANPIN_TABLE.format(table))
            bucket = per_table[table]
            if bucket:
                populated_tables += 1
                rows = sorted(
                    ((key, jianpin(key), value, weight) for (key, value), weight in bucket.items()),
                    key=lambda row: (row[0], -row[3], row[2]),
                )
                connection.executemany(
                    f'INSERT INTO {table} ("key", "jp", "value", "weight") VALUES (?, ?, ?, ?)',
                    rows,
                )
                total_rows += len(rows)
            suffix = table.removeprefix("tbl_")
            # 复合覆盖索引：WHERE key = ? / WHERE jp = ? ORDER BY weight DESC 不再回表，也不再 TEMP B-TREE。
            connection.execute(
                f'CREATE INDEX idx_key_wt_{suffix} ON {table}("key", "weight" DESC, "value")'
            )
            connection.execute(
                f'CREATE INDEX idx_jp_wt_{suffix} ON {table}("jp", "weight" DESC, "key", "value")'
            )

    return total_rows, populated_tables


def apply_words(connection: sqlite3.Connection, words: list[Word]) -> tuple[int, int, int]:
    """只升不降：没有的插入，已有且权重更低的调高，已有且权重更高的不动。返回 (插入, 调高, 不变)。"""
    inserted = promoted = unchanged = 0
    with connection:
        for word in words:
            table = pinyin_table(word.key)
            if table is None:
                continue
            jp = jianpin(word.key)
            row = connection.execute(
                f"select weight from {table} where key = ? and value = ?",
                (word.key, word.value),
            ).fetchone()
            if row is None:
                connection.execute(
                    f"insert into {table} (key, jp, value, weight) values (?, ?, ?, ?)",
                    (word.key, jp, word.value, word.weight),
                )
                inserted += 1
            elif row[0] < word.weight:
                connection.execute(
                    f"update {table} set weight = ?, jp = ? where key = ? and value = ?",
                    (word.weight, jp, word.key, word.value),
                )
                promoted += 1
            else:
                unchanged += 1
    return inserted, promoted, unchanged


def parse_reading_corrections(text: str, name: str) -> list[tuple[str, str, str]]:
    """`词<TAB>错误拼音<TAB>正确拼音`。"""
    entries = []
    seen = set()
    for number, line in enumerate(text.splitlines(), start=1):
        stripped = line.strip()
        if not stripped or stripped.startswith("#"):
            continue
        fields = [field.strip() for field in stripped.split("\t")]
        if len(fields) != 3:
            raise ValueError(f"{name}:{number}: expected word, wrong pinyin and correct pinyin: {line!r}")
        value, wrong, correct = fields
        if not value:
            raise ValueError(f"{name}:{number}: the word is empty")
        for key in (wrong, correct):
            if not is_quanpin(key):
                raise ValueError(f"{name}:{number}: {key!r} is not quanpin separated by \"'\"")
        if wrong == correct:
            raise ValueError(f"{name}:{number}: the wrong and correct readings are both {wrong!r}")
        if (value, wrong) in seen:
            raise ValueError(f"{name}:{number}: {value} {wrong} is listed twice")
        seen.add((value, wrong))
        entries.append((value, wrong, correct))
    return entries


def apply_reading_corrections(
    connection: sqlite3.Connection, entries: list[tuple[str, str, str]], name: str
) -> tuple[int, int, int]:
    """清理错误读音；若上游已不存在错音则跳过，若删除后正确读音因阈值裁剪缺失则沿用原权重补入正确读音。"""
    removed = 0
    already_clean = 0
    migrated = 0
    with connection:
        for value, wrong, correct in entries:
            wrong_table = pinyin_table(wrong)
            correct_table = pinyin_table(correct)
            if wrong_table is None or correct_table is None:
                raise ValueError(f"{name}: invalid pinyin table for {value} ({wrong} -> {correct})")
            prev_row = connection.execute(
                f"select max(weight) from {wrong_table} where key = ? and value = ?",
                (wrong, value),
            ).fetchone()
            deleted = connection.execute(
                f"delete from {wrong_table} where key = ? and value = ?",
                (wrong, value),
            ).rowcount
            if deleted == 0:
                already_clean += 1
                continue
            removed += deleted
            present = connection.execute(
                f"select exists(select 1 from {correct_table} where key = ? and value = ?)",
                (correct, value),
            ).fetchone()[0]
            if not present:
                fallback_weight = max(prev_row[0] or 0, 200)
                connection.execute(
                    f"insert into {correct_table} (key, jp, value, weight) values (?, ?, ?, ?)",
                    (correct, jianpin(correct), value, fallback_weight),
                )
                migrated += 1
    return removed, migrated, already_clean


def build_quick_phrases(connection: sqlite3.Connection) -> None:
    """出厂不带任何快捷短语，只建空表以兼容 user_dictionary_journal.cpp 的历史回放契约。"""
    with connection:
        connection.execute("DROP TABLE IF EXISTS quick_parases")
        connection.execute(CREATE_QUICK_PHRASES)
        for index in QUICK_PHRASE_INDEXES:
            connection.execute(index)


def export_omarchy_dict(out_path: Path, word_lists: list[list[Word]]) -> int:
    """导出 UTF-8 `<词>\\t<空格分隔拼音>\\t<权重>` 供 Stage 3 Omarchy libime 编译使用。"""
    merged: dict[tuple[str, str], int] = {}
    for words in word_lists:
        for word in words:
            space_py = word.key.replace("'", " ")
            pair = (word.value, space_py)
            if word.weight > merged.get(pair, 0):
                merged[pair] = word.weight

    lines = [
        f"{value}\t{pinyin}\t{weight}\n"
        for (value, pinyin), weight in sorted(merged.items(), key=lambda item: (-item[1], item[0][0], item[0][1]))
    ]
    out_path.parent.mkdir(parents=True, exist_ok=True)
    header = "# Arong Study IME: curated everyday spoken + dev/IT supplement for Omarchy libime\n"
    out_path.write_text(header + "".join(lines), encoding="utf-8")
    return len(lines)
