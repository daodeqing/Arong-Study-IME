#!/usr/bin/env bash

set -euo pipefail

SCRIPT_DIR="$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")" && pwd)"
readonly SCRIPT_DIR
REPO_ROOT="$(cd -- "${SCRIPT_DIR}/../.." && pwd)"
readonly REPO_ROOT

REMOTE_HOST="${ARONG_REMOTE_HOST:-}"
REMOTE_DIR="${ARONG_REMOTE_DIR:-~/arong-study-ime-remote}"
SYNC_ONLY=false
SKIP_BENCH=false

usage() {
  cat <<'USAGE'
Usage: sync-and-test-remote.sh --host <ssh-host> [OPTIONS]

Sync the local workspace to a remote Linux build host via rsync (excluding .git,
build directories, and binary caches) and run Omarchy CMake + ASan/UBSan CTest
+ CLI integration checks remotely.

Options:
  --host <ssh-host>      SSH host alias or user@host (or set ARONG_REMOTE_HOST)
  --remote-dir <path>    Remote target directory (default: ~/arong-study-ime-remote)
  --sync-only            Only synchronize files without running remote build/tests
  --skip-bench           Skip optional benchmark/engine checks on remote host
  -h, --help             Show this help message
USAGE
}

while [[ $# -gt 0 ]]; do
  case "$1" in
    --host)
      [[ $# -ge 2 ]] || { echo "Error: --host requires an argument" >&2; exit 2; }
      REMOTE_HOST="$2"
      shift 2
      ;;
    --remote-dir)
      [[ $# -ge 2 ]] || { echo "Error: --remote-dir requires an argument" >&2; exit 2; }
      REMOTE_DIR="$2"
      shift 2
      ;;
    --sync-only)
      SYNC_ONLY=true
      shift
      ;;
    --skip-bench)
      SKIP_BENCH=true
      shift
      ;;
    -h|--help)
      usage
      exit 0
      ;;
    *)
      echo "Error: Unknown option '$1' (see --help)" >&2
      exit 2
      ;;
  esac
done

if [[ -z "$REMOTE_HOST" ]]; then
  echo "Error: missing remote host; pass --host <ssh-host> or set ARONG_REMOTE_HOST" >&2
  usage >&2
  exit 2
fi

for cmd in rsync ssh; do
  if ! command -v "$cmd" >/dev/null 2>&1; then
    echo "Error: required command not found: $cmd" >&2
    exit 1
  fi
done

printf '==> Syncing workspace %s -> %s:%s\n' "$REPO_ROOT" "$REMOTE_HOST" "$REMOTE_DIR"
rsync -az --delete \
  --exclude='.git/' \
  --exclude='build*/' \
  --exclude='*/build*/' \
  --exclude='MetasequoiaImeDict/' \
  --exclude='language-model/cache/' \
  --exclude='installer/Output/' \
  --exclude='installer/app_data/' \
  --exclude='installer/server_exe/' \
  --exclude='installer/tsf_dll/' \
  --exclude='dist-omarchy/' \
  "${REPO_ROOT}/" "${REMOTE_HOST}:${REMOTE_DIR}/"

if [[ "$SYNC_ONLY" == true ]]; then
  printf '==> Sync complete (--sync-only).\n'
  exit 0
fi

printf '==> Running remote build and verification on %s\n' "$REMOTE_HOST"
quoted_remote_dir="$(printf '%q' "$REMOTE_DIR")"
quoted_skip_bench="$(printf '%q' "$SKIP_BENCH")"
ssh -T "$REMOTE_HOST" "bash -s -- ${quoted_remote_dir} ${quoted_skip_bench}" <<'REMOTE_EOF'
set -euo pipefail
REMOTE_DIR="$1"
SKIP_BENCH="$2"

case "$REMOTE_DIR" in
  "~") target_dir="$HOME" ;;
  "~/"*) target_dir="$HOME/${REMOTE_DIR#~/}" ;;
  *) target_dir="$REMOTE_DIR" ;;
esac

cd "$target_dir"

build_addon="OFF"
if pkg-config --exists Fcitx5Core 2>/dev/null; then
  build_addon="ON"
fi

build_app="OFF"
if pkg-config --exists Qt6Quick 2>/dev/null || [[ -f /usr/lib/cmake/Qt6Quick/Qt6QuickConfig.cmake ]]; then
  build_app="ON"
fi

cmake -S omarchy -B omarchy/build-remote -G Ninja \
  -DCMAKE_BUILD_TYPE=Debug \
  -DARONG_BUILD_ADDON="$build_addon" \
  -DARONG_BUILD_CTL=ON \
  -DARONG_BUILD_APP="$build_app" \
  -DBUILD_TESTING=ON \
  -DARONG_ENABLE_SANITIZERS=ON \
  -DARONG_CET_JSON_PATH="$PWD/server/assets/vocabulary/cet.json"
cmake --build omarchy/build-remote --parallel
QT_QPA_PLATFORM=offscreen ctest --test-dir omarchy/build-remote --output-on-failure --no-tests=error
ARONG_STUDYCTL="$PWD/omarchy/build-remote/arong-studyctl" \
ARONG_STUDY_APP="$PWD/omarchy/build-remote/arong-study-app" \
  bash omarchy/tests/test_ctl_cli.sh

if [[ "$SKIP_BENCH" == false ]] && [[ -f engine/CMakeLists.txt ]]; then
  if cmake -S engine -B engine/build-remote -G Ninja \
    -DCMAKE_BUILD_TYPE=Release \
    -DBUILD_TESTING=ON >/dev/null 2>&1; then
    cmake --build engine/build-remote --parallel
    ctest --test-dir engine/build-remote --output-on-failure --no-tests=error
  fi
fi
REMOTE_EOF

printf '==> Remote verification succeeded on %s.\n' "$REMOTE_HOST"
