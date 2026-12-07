"""english.db 构建器：精简英文前缀候选（rime-frost en/en_ext + 核心 ECDICT + 现代开发词汇）与双向释义。

保留完全兼容引擎 EnglishDictionary 与 Prepare-PackageFiles.ps1 的表结构：
  - english_words(word COLLATE BINARY, display, weight) WITHOUT ROWID, PRIMARY KEY(word, display)
  - en_zh_glosses(english COLLATE BINARY PRIMARY KEY, chinese_gloss) WITHOUT ROWID
  - zh_en_glosses(chinese COLLATE BINARY PRIMARY KEY, english_gloss) WITHOUT ROWID
  - source_notices(source PRIMARY KEY, notice) WITHOUT ROWID
  - PRAGMA user_version=3
"""

from __future__ import annotations

import bz2
import csv
import io
import re
import sqlite3
import tarfile
from dataclasses import dataclass
from pathlib import Path

from . import textutil

CREATE_ENGLISH_WORDS = (
    "\n            CREATE TABLE english_words (\n                word TEXT COLLATE BINARY NOT NULL,\n"
    "                display TEXT NOT NULL,\n                weight INTEGER NOT NULL DEFAULT 0,\n"
    "                PRIMARY KEY (word, display)\n            ) WITHOUT ROWID\n            "
)

SCOWL_LISTS = ("en-common.cwl", "en_US-wo_accents-only.cwl", "en_GB-ise-wo_accents-only.cwl")
NOTICE_SOURCE = "SCOWL"

EnglishWords = dict[str, list[str]]

# 现代开发/AI/系统核心英文词表（首字母/大小写规范）
CURATED_DEV_DISPLAYS: tuple[str, ...] = (
    "Omarchy", "Hyprland", "Wayland", "Quickshell", "Fcitx",
    "OpenAI", "DeepSeek", "Claude", "Anthropic", "Gemini",
    "TypeScript", "JavaScript", "PostgreSQL", "SQLite", "Kubernetes",
    "Docker", "GitHub", "GitLab", "CMake", "Rust", "LLVM", "CUDA",
    "JSON", "YAML", "TOML", "HTTP", "HTTPS", "gRPC", "REST", "GraphQL",
    "OAuth", "JWT", "UUID", "CPU", "GPU", "NPU", "API", "SDK",
    "CLI", "GUI", "IPC", "LRU", "SIMD", "UTF", "ASCII", "README",
    "TODO", "FIXME", "Linux", "Python", "Windows", "DirectWrite", "mmap",
)
CURATED_DEV_WORDS: frozenset[str] = frozenset(w.lower() for w in CURATED_DEV_DISPLAYS)
CURATED_PREFERRED: dict[str, str] = {w.lower(): w for w in CURATED_DEV_DISPLAYS}


def _is_ascii_word(value: str) -> bool:
    return 1 <= len(value) <= 48 and textutil.is_ascii_alpha(value)


def _add_display(words: EnglishWords, display: str) -> None:
    displays = words.setdefault(display.lower(), [])
    if display not in displays:
        displays.append(display)


def parse_rime_en_yaml(text: str, name: str) -> EnglishWords:
    """解析 rime-frost `en_dicts/*.dict.yaml`（跳过 ... 表头，提取纯 ASCII 字母显示词）。"""
    words: EnglishWords = {}
    in_body = False
    has_header = False
    for raw_line in textutil.universal_lines(textutil.without_bom(text)):
        stripped = raw_line.strip()
        if not in_body:
            if stripped == "...":
                in_body = True
                has_header = True
            continue
        if not stripped or stripped.startswith("#"):
            continue
        parts = stripped.split("\t")
        display = parts[0].strip()
        if _is_ascii_word(display):
            _add_display(words, display)
    if not has_header:
        raise ValueError(f"{name}: expected Rime YAML header terminator '...'")
    if not words:
        raise ValueError(f"{name}: no pure English words found")
    return words


def merge_words(words: EnglishWords, other: EnglishWords) -> int:
    added = 0
    for word in sorted(other):
        if word not in words:
            added += 1
        for display in other[word]:
            _add_display(words, display)
    return added


# ---- SCOWL Aspell 包 ----

def _prezip_words(data: bytes) -> list[bytes]:
    if data[:1] != b"\x02":
        raise ValueError("not a prezip word list")
    words: list[bytes] = []
    stored = bytearray()
    at = 1
    while True:
        if at >= len(data):
            raise ValueError("prezip word list ends without its terminator")
        first = data[at]
        at += 1
        prefix = first
        if first == 30:
            while True:
                if at >= len(data):
                    raise ValueError("prezip word list ends inside a prefix length")
                byte = data[at]
                at += 1
                prefix += byte
                if byte != 255:
                    break
        if prefix > len(stored):
            raise ValueError(f"prezip prefix length {prefix} exceeds the previous word")
        del stored[prefix:]
        while at < len(data) and data[at] > 30:
            stored.append(data[at])
            at += 1
        word = bytearray()
        index = 0
        finished = False
        while index < len(stored):
            if stored[index] != 31:
                word.append(stored[index])
                index += 1
                continue
            following = stored[index + 1] if index + 1 < len(stored) else None
            if following is not None and 32 <= following <= 63:
                word.append(following - 32)
            elif following == 255 and index + 2 == len(stored):
                finished = True
                break
            else:
                raise ValueError("corrupt prezip escape")
            index += 2
        if finished:
            if word:
                words.append(bytes(word))
            if at != len(data):
                raise ValueError("prezip word list has data after its terminator")
            return words
        words.append(bytes(word))


@dataclass
class ScowlPackage:
    lists: list[tuple[str, list[bytes]]]
    copyright: bytes


def read_scowl_package(path: Path) -> ScowlPackage:
    members: dict[str, list[bytes]] = {}
    with tarfile.open(fileobj=io.BytesIO(bz2.decompress(path.read_bytes())), mode="r:") as archive:
        for info in archive.getmembers():
            if info.isfile():
                members.setdefault(info.name.rsplit("/", 1)[-1], []).append(archive.extractfile(info).read())

    def member(name: str) -> bytes:
        found = members.get(name, [])
        if len(found) != 1:
            raise ValueError(f"the Aspell package has {len(found) or 'no'} {name}")
        return found[0]

    return ScowlPackage([(name, _prezip_words(member(name))) for name in SCOWL_LISTS], member("Copyright"))


def letter_forms(package: ScowlPackage) -> set[str]:
    return {
        word.decode("ascii")
        for _, words in package.lists
        for word in words
        if word and all(65 <= b <= 90 or 97 <= b <= 122 for b in word)
    }


def _leading_display(word: str, displays: list[str], attested: set[str]) -> str | None:
    preferred = CURATED_PREFERRED.get(word)
    if preferred is not None and preferred in displays:
        return preferred
    lowercase = next((d for d in displays if d == word), None)
    attested_first = next((d for d in displays if d in attested), None)
    if attested_first is not None and word not in attested:
        return attested_first
    return lowercase if lowercase is not None else (displays[0] if displays else None)


# ---- ECDICT 解析与瘦身释义 ----

_LEADING_DOMAIN = re.compile(r"^\s*(?:\[[^\]]+\]|【[^】]+】)\s*")
_LEADING_POS = re.compile(
    r"^\s*(?:(?:interj|abbr|modal|aux|adj|adv|prep|pron|conj|num|art|sing|pref|suff|vt|vi|ad|pl|int|n|v|a)\.?\s*)+",
    re.IGNORECASE,
)
_LEADING_PAREN = re.compile(r"^\s*[（(][^）)]*[）)]\s*")
_TRAILING_PAREN = re.compile(r"\s*[（(][^）)]*[）)]\s*\Z")
_INTERNAL_PAREN = re.compile(r"[（(].*[）)]")
_SPLIT = re.compile(r"[,，;；、]+")
_TRIM_PUNCTUATION = " \t\r\n.:：!?！？'\"“”‘’·•-—–_/\\"
_REVERSE_EXPLANATION_PREFIXES = ("表示", "用于", "用来", "用作", "指代", "即为", "一种", "一个", "某种", "某个")
_TAG_BONUS = {
    "zk": 80_000,
    "gk": 75_000,
    "cet4": 70_000,
    "cet6": 60_000,
    "ky": 55_000,
    "ielts": 50_000,
    "toefl": 45_000,
    "gre": 30_000,
}
_TERM_TABLE = re.compile(r"\Atbl_(?:[1-7]|others)_[a-z]\Z")


def _is_cjk_term(text: str) -> bool:
    return bool(text) and all(
        0x3400 <= ord(c) <= 0x4DBF or 0x4E00 <= ord(c) <= 0x9FFF or 0xF900 <= ord(c) <= 0xFAFF
        for c in text
    )


@dataclass
class GlossTerm:
    text: str
    line_index: int
    item_index: int
    domain_specific: bool
    reverse_domain_allowed: bool

    def reverse_eligible(self) -> bool:
        if (self.domain_specific and not self.reverse_domain_allowed) or not 2 <= len(self.text) <= 6:
            return False
        return not self.text.startswith(_REVERSE_EXPLANATION_PREFIXES)


def _positive_int(value: str) -> int:
    parsed = textutil.parse_int(value.strip())
    return max(parsed, 0) if parsed is not None else 0


def vocabulary_quality(collins: str, oxford: str, tag: str, bnc: str, frq: str) -> int:
    tag_bonus = max((_TAG_BONUS.get(name, 0) for name in tag.lower().split()), default=0)
    frq_value, bnc_value = _positive_int(frq), _positive_int(bnc)
    frq_bonus = max(50_000 - min(frq_value, 50_000), 0) if frq_value else 0
    bnc_bonus = max(25_000 - min(bnc_value, 50_000) // 2, 0) if bnc_value else 0
    return (
        min(_positive_int(collins), 5) * 100_000
        + (80_000 if _positive_int(oxford) else 0)
        + tag_bonus
        + frq_bonus
        + bnc_bonus
    )


def _strip_parenthetical_qualifiers(value: str) -> str | None:
    while True:
        following = _TRAILING_PAREN.sub("", _LEADING_PAREN.sub("", value, count=1), count=1)
        if following == value:
            break
        value = following
    return None if _INTERNAL_PAREN.search(value) else value


def extract_gloss_terms(translation: str) -> list[GlossTerm]:
    terms = []
    seen = set()
    for line_index, raw_line in enumerate(translation.replace("\\n", "\n").splitlines()):
        line = raw_line.strip()
        if not line:
            continue
        domain_specific = reverse_domain_allowed = False
        while (found := _LEADING_DOMAIN.match(line)) is not None:
            domain_specific = True
            label = found.group()
            reverse_domain_allowed = reverse_domain_allowed or "计" in label or "网络" in label
            line = line[found.end():]
        found = _LEADING_POS.match(line)
        line = (line[found.end():] if found else line).strip()
        for item_index, raw_item in enumerate(_SPLIT.split(line)):
            item = _strip_parenthetical_qualifiers(raw_item.strip(_TRIM_PUNCTUATION))
            if item is None:
                continue
            item = item.strip(_TRIM_PUNCTUATION)
            if len(item) > 8 or not _is_cjk_term(item) or item in seen:
                continue
            seen.add(item)
            terms.append(GlossTerm(item, line_index, item_index, domain_specific, reverse_domain_allowed))
    return terms


def choose_chinese_gloss(terms: list[GlossTerm], weights: dict[str, int]) -> str:
    texts = {term.text for term in terms}
    ranked = [term for term in terms if not (term.text.endswith("的") and term.text[:-1] in texts)]
    ranked.sort(
        key=lambda t: (t.domain_specific, -weights.get(t.text, 0), t.line_index, t.item_index, len(t.text), t.text)
    )
    return "；".join(term.text for term in ranked[:2])


def _chinese_term_weights(msime: sqlite3.Connection, terms: set[str]) -> dict[str, int]:
    tables = [
        row[0]
        for row in msime.execute(
            "SELECT name FROM sqlite_master WHERE type='table' AND name GLOB 'tbl_*_[a-z]' ORDER BY name"
        )
        if _TERM_TABLE.match(row[0])
    ]
    weights: dict[str, int] = {}
    for table in tables:
        for value, weight in msime.execute(f'SELECT value,weight FROM "{table}"'):
            if value is not None and value in terms:
                weights[value] = max(weights.get(value, 0), weight or 0)
    return weights


def _finalize_reverse_gloss(candidates: dict[str, int]) -> str | None:
    ranked = sorted(candidates.items(), key=lambda item: (-item[1], len(item[0]), item[0]))
    if not ranked:
        return None
    top = ranked[0][1]
    return "; ".join([english for english, score in ranked if score * 100 >= top * 45][:2])


def build_slim_english_and_glosses(
    connection: sqlite3.Connection,
    base: EnglishWords,
    ecdict: Path,
    msime: sqlite3.Connection,
    attested: set[str],
    notice_text: str,
    *,
    extra_ecdict_min_quality: int = 80_000,
    en_zh_min_quality: int = 30_000,
    zh_en_min_quality: int = 60_000,
) -> dict[str, int]:
    """合并词表与 ECDICT 质量信号，一次性生成瘦身后的 english_words 与中英双向释义表。"""
    csv.field_size_limit(1 << 30)
    entries: dict[str, tuple[str, int, list[GlossTerm]]] = {}

    with ecdict.open("r", encoding="utf-8-sig", newline="") as stream:
        reader = csv.reader(stream)
        headers = next(reader)
        required = ["word", "translation", "collins", "oxford", "tag", "bnc", "frq"]
        missing = [name for name in required if name not in headers]
        if missing:
            raise ValueError(f"ECDICT CSV is missing columns: {missing}")
        column = {name: headers.index(name) for name in required}
        exchange_column = headers.index("exchange") if "exchange" in headers else None

        for record in reader:
            def field(index: int | None) -> str:
                return record[index] if index is not None and index < len(record) else ""

            raw_word = field(column["word"]).strip()
            if not _is_ascii_word(raw_word):
                continue
            word = raw_word.lower()
            quality = vocabulary_quality(
                field(column["collins"]),
                field(column["oxford"]),
                field(column["tag"]),
                field(column["bnc"]),
                field(column["frq"]),
            )
            in_base = word in base
            if not in_base and quality < extra_ecdict_min_quality:
                continue

            if not in_base and word in attested:
                _add_display(base, word)
            elif not in_base:
                _add_display(base, raw_word)

            translation = field(column["translation"]).strip()
            if not translation:
                continue
            terms = extract_gloss_terms(translation)
            if not terms:
                continue

            reverse_english = next(
                (
                    lemma
                    for lemma in (
                        item[2:].strip().lower() for item in field(exchange_column).split("/") if item.startswith("0:")
                    )
                    if _is_ascii_word(lemma) and (lemma in base or quality >= extra_ecdict_min_quality)
                ),
                word,
            )
            previous = entries.get(word)
            if previous is None or (quality, len(terms)) > (previous[1], len(previous[2])):
                entries[word] = (reverse_english, quality, terms)

    # 补充标准全拼测试用到的基础小写词及现代开发词
    for display in CURATED_DEV_DISPLAYS:
        _add_display(base, display)

    word_rows: list[tuple[str, str, int]] = []
    for word in sorted(base):
        displays = base[word]
        leading = _leading_display(word, displays, attested)
        entry = entries.get(word)
        quality = entry[1] if entry is not None else 0
        if word in CURATED_DEV_WORDS:
            quality = max(quality, 60_000)
        leading_weight = max(quality, 1) if len(displays) > 1 or quality > 0 else 0
        for display in displays:
            weight = leading_weight if display == leading else max(leading_weight - 1, 0)
            word_rows.append((word, display, weight))

    reverse: dict[str, dict[str, int]] = {}
    relevant_terms: set[str] = set()
    kept_en_zh_words: list[str] = []
    for word in sorted(entries):
        reverse_english, quality, terms = entries[word]
        if word in base and (quality >= en_zh_min_quality or word in CURATED_DEV_WORDS):
            kept_en_zh_words.append(word)
            relevant_terms.update(term.text for term in terms)
        if quality >= zh_en_min_quality:
            for term in terms:
                if not term.reverse_eligible():
                    continue
                relevant_terms.add(term.text)
                position_bonus = max(30_000 - term.line_index * 2_000 - term.item_index * 500, 0)
                score = quality + position_bonus - len(reverse_english) * 10
                best = reverse.setdefault(term.text, {})
                best[reverse_english] = max(best.get(reverse_english, score), score)

    weights = _chinese_term_weights(msime, relevant_terms)
    en_zh = {word: choose_chinese_gloss(entries[word][2], weights) for word in kept_en_zh_words}
    en_zh = {word: gloss for word, gloss in en_zh.items() if gloss}
    zh_en = {}
    for chinese, scored in reverse.items():
        if chinese in weights and (gloss := _finalize_reverse_gloss(scored)) is not None:
            zh_en[chinese] = gloss

    with connection:
        connection.execute("DROP TABLE IF EXISTS english_words")
        connection.execute(CREATE_ENGLISH_WORDS)
        connection.executemany("INSERT INTO english_words(word, display, weight) VALUES (?, ?, ?)", word_rows)
        connection.execute("DROP TABLE IF EXISTS source_notices")
        connection.execute(
            "CREATE TABLE source_notices (source TEXT NOT NULL PRIMARY KEY, notice TEXT NOT NULL) WITHOUT ROWID"
        )
        connection.execute("INSERT INTO source_notices(source, notice) VALUES (?, ?)", (NOTICE_SOURCE, notice_text))
        textutil.analyze(connection, optimize=True)

    connection.executescript(
        """
        DROP TABLE IF EXISTS en_zh_glosses_new;
        DROP TABLE IF EXISTS zh_en_glosses_new;
        CREATE TABLE en_zh_glosses_new (
            english TEXT COLLATE BINARY PRIMARY KEY,
            chinese_gloss TEXT NOT NULL
        ) WITHOUT ROWID;
        CREATE TABLE zh_en_glosses_new (
            chinese TEXT COLLATE BINARY PRIMARY KEY,
            english_gloss TEXT NOT NULL
        ) WITHOUT ROWID;
        """
    )
    with connection:
        connection.executemany(
            "INSERT INTO en_zh_glosses_new(english,chinese_gloss) VALUES(?1,?2)", sorted(en_zh.items())
        )
        connection.executemany(
            "INSERT INTO zh_en_glosses_new(chinese,english_gloss) VALUES(?1,?2)", sorted(zh_en.items())
        )
    connection.executescript(
        """
        DROP TABLE IF EXISTS en_zh_glosses;
        ALTER TABLE en_zh_glosses_new RENAME TO en_zh_glosses;
        DROP TABLE IF EXISTS zh_en_glosses;
        ALTER TABLE zh_en_glosses_new RENAME TO zh_en_glosses;
        PRAGMA user_version=3;
        """
    )
    textutil.integrity_check(connection)
    return {
        "distinct_words": len(base),
        "word_rows": len(word_rows),
        "en_zh": len(en_zh),
        "zh_en": len(zh_en),
    }
