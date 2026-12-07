#!/usr/bin/env bash
set -euo pipefail

# Formatting has to be reproducible across contributor machines and CI, so the
# formatter version is pinned here and installed from PyPI instead of being
# taken from whatever the host toolchain happens to ship. Apple, Debian and
# LLVM upstream all disagree about clang-format defaults between releases.
#
# Ported from MSIME-Linux, which has run this in CI since before the
# consolidation. Each component keeps its own .clang-format; --style=file picks
# up the nearest one, so server/, windows/, ui/, log/ and engine/ stay
# independent.
clang_format_version=18.1.8

project_root=$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)
venv_root=${METASEQUOIA_CLANG_FORMAT_VENV:-"${TMPDIR:-/tmp}/metasequoia-clang-format-$clang_format_version"}
clang_format="$venv_root/bin/clang-format"

if [[ ! -x "$clang_format" ]]; then
    python3 -m venv "$venv_root"
    "$venv_root/bin/pip" install --quiet "clang-format==$clang_format_version"
fi

mode=${1:---write}
case "$mode" in
    --check) clang_format_arguments=(--dry-run --Werror) ;;
    --write) clang_format_arguments=(-i) ;;
    *)
        echo "Usage: ${BASH_SOURCE[0]} [--check|--write]" >&2
        exit 2
        ;;
esac

cd "$project_root"
# --others --exclude-standard so a newly written file that has not been staged
# yet is still formatted. Without it the script reports a clean tree while
# skipping exactly the file being worked on.
#
# vendor/ is excluded as third-party upstream code.
#
# engine/ is covered here rather than by a script of its own. The exclusions below
# are upstream copies and generated headers:
#
#   - ngram/kenlm and utfcpp are upstream copies, so neither is ours to reformat.
#   - The four generated headers are emitted from JSON by
#     contracts/{assets,dictionary,punctuation,webview}/generate.py. No CI job
#     re-runs those generators; after editing the JSON, run each generate.py
#     yourself (all of them take --check). Reformatting the checked-in copy
#     would only make it disagree with what the generator produces.
git ls-files --cached --others --exclude-standard \
        'server/*.cpp' 'server/*.h' \
        'windows/*.cpp' 'windows/*.h' \
        'ui/*.cpp' 'ui/*.h' \
        'log/*.cpp' 'log/*.h' \
        'engine/*.cpp' 'engine/*.h' 'engine/*.hpp' \
    | grep -v '/vendor/' \
    | grep -vE '^engine/(ngram/kenlm|utfcpp)/' \
    | grep -vxF \
        -e engine/contracts/assets/assets.h \
        -e engine/contracts/dictionary/format.h \
        -e engine/contracts/punctuation/policy.h \
        -e engine/contracts/webview/schema.h \
    | sort -u \
    | while IFS= read -r path; do [[ -f "$path" ]] && printf '%s\n' "$path"; done \
    | xargs "$clang_format" "${clang_format_arguments[@]}" --style=file
