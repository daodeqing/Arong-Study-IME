#!/usr/bin/env bash

set -euo pipefail

SCRIPT_DIR="$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")" && pwd)"
readonly SCRIPT_DIR
TEMPLATE_PATH="${SCRIPT_DIR}/../packaging/PKGBUILD.in"

pkgver=""
commit_sha=""
tarball_sha256=""
output_path=""

usage() {
  cat <<'USAGE'
Usage: render-pkgbuild.sh --pkgver <ver> --commit <40-hex> --sha256 <64-hex> --output <path>

Render omarchy/packaging/PKGBUILD.in into a concrete Arch PKGBUILD pinned to an
exact 40-character Git commit SHA and verified 64-character SHA-256 checksum.
USAGE
}

render_pkgbuild() {
  if [[ ! -f "$TEMPLATE_PATH" ]]; then
    printf 'Error: PKGBUILD template not found: %s\n' "$TEMPLATE_PATH" >&2
    return 1
  fi
  if [[ ! "$pkgver" =~ ^[0-9]+\.[0-9]+\.[0-9]+([._][0-9A-Za-z._-]+)?$ ]]; then
    printf 'Error: invalid pkgver format: %s\n' "$pkgver" >&2
    return 1
  fi
  commit_sha="${commit_sha,,}"
  if [[ ! "$commit_sha" =~ ^[0-9a-f]{40}$ ]]; then
    printf 'Error: --commit must be an exact 40-character hex Git commit SHA, got: %s\n' "$commit_sha" >&2
    return 1
  fi
  tarball_sha256="${tarball_sha256,,}"
  if [[ ! "$tarball_sha256" =~ ^[0-9a-f]{64}$ ]]; then
    printf 'Error: --sha256 must be an exact 64-character hex SHA-256 digest, got: %s\n' "$tarball_sha256" >&2
    return 1
  fi
  if [[ -z "$output_path" ]]; then
    printf 'Error: --output is required\n' >&2
    return 1
  fi

  local out_dir
  out_dir="$(dirname -- "$output_path")"
  mkdir -p -- "$out_dir"

  local tmp_out
  tmp_out="$(mktemp "${out_dir}/.PKGBUILD.tmp.XXXXXX")"
  sed \
    -e "s|@ARONG_PKGVER@|${pkgver}|g" \
    -e "s|@ARONG_COMMIT@|${commit_sha}|g" \
    -e "s|@ARONG_SHA256@|${tarball_sha256}|g" \
    "$TEMPLATE_PATH" >"$tmp_out"

  if grep -qE '@ARONG_|sha256sums=\(.SKIP.\)' "$tmp_out"; then
    rm -f -- "$tmp_out"
    printf 'Error: rendered PKGBUILD contains unresolved placeholders or SKIP\n' >&2
    return 1
  fi

  mv -f -- "$tmp_out" "$output_path"
  return 0
}

while [[ $# -gt 0 ]]; do
  case "$1" in
    --template)
      [[ $# -ge 2 ]] || { printf 'Error: --template requires an argument\n' >&2; exit 1; }
      TEMPLATE_PATH="$2"
      shift 2
      ;;
    --pkgver)
      [[ $# -ge 2 ]] || { printf 'Error: --pkgver requires an argument\n' >&2; exit 1; }
      pkgver="$2"
      shift 2
      ;;
    --commit)
      [[ $# -ge 2 ]] || { printf 'Error: --commit requires an argument\n' >&2; exit 1; }
      commit_sha="$2"
      shift 2
      ;;
    --sha256)
      [[ $# -ge 2 ]] || { printf 'Error: --sha256 requires an argument\n' >&2; exit 1; }
      tarball_sha256="$2"
      shift 2
      ;;
    --output)
      [[ $# -ge 2 ]] || { printf 'Error: --output requires an argument\n' >&2; exit 1; }
      output_path="$2"
      shift 2
      ;;
    -h|--help)
      usage
      exit 0
      ;;
    *)
      printf 'Error: unknown option: %s\n' "$1" >&2
      usage >&2
      exit 1
      ;;
  esac
done

render_pkgbuild
