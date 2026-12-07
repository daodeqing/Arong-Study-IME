"""构建输入：自包含词库构建管线，按 inputs.lock.json 固定的上游提交与 SHA-256 下载并缓存上游源。

包括 rime-frost（8105/base/ext/tencent/en/en_ext）、THUOCL（THUOCL_IT）、msime 读音纠错表、ECDICT 与 SCOWL Aspell 包，
以及本仓维护的 dictionaries/dev_spoken_words.tsv。不再依赖外部 msime-dictionary checkout。
"""

from __future__ import annotations

import hashlib
import json
import subprocess
import sys
from dataclasses import dataclass
from pathlib import Path

LOCK = Path(__file__).with_name("inputs.lock.json")


def sha256(path: Path) -> str:
    digest = hashlib.sha256()
    with path.open("rb") as stream:
        for chunk in iter(lambda: stream.read(1 << 20), b""):
            digest.update(chunk)
    return digest.hexdigest()


def download(url: str, target: Path) -> None:
    """curl 断点续传加重试；raw.githubusercontent.com 偶尔握手失败，多试几轮。"""
    target.parent.mkdir(parents=True, exist_ok=True)
    partial = target.with_name(target.name + ".part")
    curl = ["curl.exe" if sys.platform == "win32" else "curl", "-L", "--fail", "--progress-bar",
            "--retry", "5", "--retry-delay", "3", "--retry-all-errors"]
    for _ in range(3):
        if subprocess.run(curl + ["-C", "-", "-o", str(partial), url]).returncode == 0:
            partial.replace(target)
            return
    # 续传本身失败（比如 .part 已经完整时服务器回 416），丢掉 .part 从头再下一次。
    partial.unlink(missing_ok=True)
    subprocess.run(curl + ["-o", str(partial), url], check=True)
    partial.replace(target)


def _ensure(path: Path, url: str, size: int, digest: str, label: str) -> Path:
    if path.is_file() and path.stat().st_size == size and sha256(path) == digest:
        return path
    print(f"下载 {label} ...")
    download(url, path)
    if path.stat().st_size != size or sha256(path) != digest:
        raise ValueError(f"{label} 的大小或 SHA-256 与 {LOCK.name} 不符")
    return path


@dataclass
class Inputs:
    """自包含词库构建所需的全部本地输入路径。"""
    repo_root: Path
    dev_spoken_words: Path
    rime_frost_commit: str
    rime_frost_files: dict[str, Path]
    thuocl_commit: str
    thuocl_it: Path
    msime_commit: str
    reading_corrections: Path
    ecdict: Path
    scowl: Path

    def frost(self, relative: str) -> Path:
        return self.rime_frost_files[relative]


def fetch(repo_root: Path, cache: Path) -> Inputs:
    """按 inputs.lock.json 下载并校验全部上游文件，结合仓内 dictionaries/dev_spoken_words.tsv 返回 Inputs。"""
    dev_spoken = repo_root / "dictionaries" / "dev_spoken_words.tsv"
    if not dev_spoken.is_file():
        raise FileNotFoundError(f"缺少仓内日常口语与开发高频词表：{dev_spoken}")

    lock = json.loads(LOCK.read_text(encoding="utf-8"))

    frost_cfg = lock["rime_frost"]
    frost_files: dict[str, Path] = {}
    for relative, entry in frost_cfg["files"].items():
        url = f"https://raw.githubusercontent.com/{frost_cfg['repository']}/{frost_cfg['commit']}/{relative}"
        frost_files[relative] = _ensure(
            cache / "rime_frost" / frost_cfg["commit"][:12] / relative,
            url,
            entry["size"],
            entry["sha256"],
            f"rime-frost/{relative}",
        )

    thuocl_cfg = lock["thuocl"]
    thuocl_entry = thuocl_cfg["files"]["data/THUOCL_IT.txt"]
    thuocl_url = f"https://raw.githubusercontent.com/{thuocl_cfg['repository']}/{thuocl_cfg['commit']}/data/THUOCL_IT.txt"
    thuocl_it = _ensure(
        cache / "thuocl" / thuocl_cfg["commit"][:12] / "THUOCL_IT.txt",
        thuocl_url,
        thuocl_entry["size"],
        thuocl_entry["sha256"],
        "THUOCL/data/THUOCL_IT.txt",
    )

    msime_cfg = lock["msime"]
    corr_entry = msime_cfg["files"]["pinyin-reading-corrections.txt"]
    corr_url = (f"https://raw.githubusercontent.com/{msime_cfg['repository']}/{msime_cfg['commit']}/"
                f"{msime_cfg['path']}/pinyin-reading-corrections.txt")
    reading_corrections = _ensure(
        cache / "msime" / msime_cfg["commit"][:12] / "pinyin-reading-corrections.txt",
        corr_url,
        corr_entry["size"],
        corr_entry["sha256"],
        "msime/pinyin-reading-corrections.txt",
    )

    external = {
        name: _ensure(cache / name, entry["url"], entry["size"], entry["sha256"], name)
        for name, entry in lock["external"].items()
    }
    return Inputs(
        repo_root=repo_root,
        dev_spoken_words=dev_spoken,
        rime_frost_commit=frost_cfg["commit"],
        rime_frost_files=frost_files,
        thuocl_commit=thuocl_cfg["commit"],
        thuocl_it=thuocl_it,
        msime_commit=msime_cfg["commit"],
        reading_corrections=reading_corrections,
        ecdict=external["ecdict.csv"],
        scowl=external["aspell6-en-2026.02.25-0.tar.bz2"],
    )


def git_state(repo_root: Path) -> tuple[str, bool]:
    """当前仓库 HEAD 提交，以及词库构建器/输入清单/合同是否有未提交的改动。"""
    try:
        commit = subprocess.run(["git", "-C", str(repo_root), "rev-parse", "HEAD"], capture_output=True, text=True,
                                check=True).stdout.strip()
        status = subprocess.run(
            [
                "git",
                "-C",
                str(repo_root),
                "status",
                "--porcelain",
                "--",
                "scripts/build-dictionary.py",
                "scripts/dictionary_build",
                "dictionaries",
                "engine/contracts/dictionary",
            ],
            capture_output=True,
            text=True,
            check=True,
        ).stdout
    except (OSError, subprocess.CalledProcessError):
        return "", True
    return commit, bool(status.strip())
