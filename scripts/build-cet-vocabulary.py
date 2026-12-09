"""Rebuild the bundled CET lexicon from the SHA256-pinned ECDICT source."""
from pathlib import Path
import csv
import hashlib
import io
import json
import re
import sys
import urllib.request

sys.stdout.reconfigure(encoding="utf-8")


def fetch_verified(entry: dict, max_bytes: int, timeout: int) -> bytes:
    expected_size = int(entry["size"])
    expected_sha256 = str(entry["sha256"]).lower()
    if expected_size <= 0 or expected_size > max_bytes:
        raise ValueError(f"Pinned size {expected_size} exceeds safety cap {max_bytes}")
    with urllib.request.urlopen(entry["url"], timeout=timeout) as response:
        data = response.read(max_bytes + 1)
    if len(data) > max_bytes:
        raise ValueError(f"Downloaded payload from {entry['url']} exceeded {max_bytes} byte safety limit")
    actual_sha256 = hashlib.sha256(data).hexdigest()
    if len(data) != expected_size or actual_sha256 != expected_sha256:
        raise ValueError(
            f"Integrity check failed for {entry['url']}: "
            f"size={len(data)} (expected {expected_size}), sha256={actual_sha256} (expected {expected_sha256})"
        )
    return data


root = Path(__file__).resolve().parents[1]
external = json.loads((root / "scripts/dictionary_build/inputs.lock.json").read_text(encoding="utf-8"))["external"]
lock = external["ecdict.csv"]
license_lock = external["ecdict.LICENSE"]

data = fetch_verified(lock, max_bytes=128 * 1024 * 1024, timeout=60)
license_bytes = fetch_verified(license_lock, max_bytes=64 * 1024, timeout=30)

csv.field_size_limit(1 << 24)
entries = []
for row in csv.DictReader(io.StringIO(data.decode("utf-8-sig"))):
    tags = row.get("tag", "").split()
    word = row["word"].lower()
    if not re.fullmatch("[a-z]+", word) or not {"cet4", "cet6"}.intersection(tags):
        continue
    translation = row.get("translation", "").replace("\\n", "\n")
    gloss = translation.splitlines()[0] if translation else ""
    match = re.match(r"^([a-z./ ]+)\.\s*(.+)", gloss)
    pos = match.group(1) + "." if match else row.get("pos", "")
    gloss = match.group(2) if match else gloss
    gloss = re.split("[；;]", gloss)[0][:64]
    if not gloss:
        continue
    forms = []
    for item in row.get("exchange", "").split("/"):
        if ":" in item:
            tag, value = item.split(":", 1)
            if tag not in ["0", "1"] and re.fullmatch("[a-z]+", value):
                forms.append(value)
    entries.append(
        {
            "word": word,
            "level": "CET6" if "cet6" in tags and "cet4" not in tags else "CET4",
            "phonetic": row.get("phonetic", ""),
            "pos": pos,
            "gloss": gloss,
            "forms": sorted(set(forms)),
        }
    )

out = root / "server/assets/vocabulary"
out.mkdir(parents=True, exist_ok=True)
payload = {
    "schema": 1,
    "source": lock["url"],
    "source_sha256": lock["sha256"],
    "entries": sorted(entries, key=lambda x: x["word"]),
}
(out / "cet.json").write_text(json.dumps(payload, ensure_ascii=False, separators=(",", ":")) + "\n", encoding="utf-8")
(out / "ECDICT-LICENSE.txt").write_text(license_bytes.decode("utf-8"), encoding="utf-8")
print(
    "Generated CET vocabulary",
    len(entries),
    "entries,",
    (out / "cet.json").stat().st_size,
    "bytes; verified source SHA256",
    lock["sha256"],
    "and LICENSE SHA256",
    license_lock["sha256"],
)
