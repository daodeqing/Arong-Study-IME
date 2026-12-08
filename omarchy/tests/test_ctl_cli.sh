#!/usr/bin/env bash

set -euo pipefail

SCRIPT_DIR="$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")" && pwd)"
readonly SCRIPT_DIR
OMARCHY_DIR="$(cd -- "${SCRIPT_DIR}/.." && pwd)"
readonly OMARCHY_DIR
PLUGIN_DIR="${OMARCHY_DIR}/plugin"
readonly PLUGIN_DIR

tests_run=0

pass() {
  tests_run=$((tests_run + 1))
  printf 'ok %d - %s\n' "$tests_run" "$1"
}

fail() {
  printf 'not ok - %s\n' "$1" >&2
  exit 1
}

assert_eq() {
  local expected="$1"
  local actual="$2"
  local message="$3"
  [[ "$expected" == "$actual" ]] || fail "${message} (expected '${expected}', got '${actual}')"
}

assert_contains() {
  local haystack="$1"
  local needle="$2"
  local message="$3"
  [[ "$haystack" == *"$needle"* ]] || fail "${message} (missing '${needle}')"
}

assert_file_contains() {
  local file="$1"
  local pattern="$2"
  local message="$3"
  grep -Fq -- "$pattern" "$file" || fail "${message} (missing '${pattern}' in ${file})"
}

assert_file_not_contains() {
  local file="$1"
  local pattern="$2"
  local message="$3"
  if grep -Fq -- "$pattern" "$file"; then
    fail "${message} (unexpected '${pattern}' in ${file})"
  fi
}

resolve_ctl_bin() {
  if [[ -n "${ARONG_STUDYCTL:-}" && -x "${ARONG_STUDYCTL}" ]]; then
    printf '%s\n' "$ARONG_STUDYCTL"
    return 0
  fi
  if [[ -n "${ARONG_CTL_BIN:-}" && -x "${ARONG_CTL_BIN}" ]]; then
    printf '%s\n' "$ARONG_CTL_BIN"
    return 0
  fi
  if [[ -n "${1:-}" && -x "$1" ]]; then
    printf '%s\n' "$1"
    return 0
  fi
  local candidate
  for candidate in \
    "${OMARCHY_DIR}/build-sanitizers/arong-studyctl" \
    "${OMARCHY_DIR}/build-arch/arong-studyctl" \
    "${OMARCHY_DIR}/build/arong-studyctl" \
    "${OMARCHY_DIR}/build-asan/arong-studyctl" \
    "${OMARCHY_DIR}/build-release/arong-studyctl" \
    "${OMARCHY_DIR}/../build/arong-studyctl"; do
    if [[ -x "$candidate" ]]; then
      printf '%s\n' "$candidate"
      return 0
    fi
  done
  if command -v arong-studyctl >/dev/null 2>&1; then
    command -v arong-studyctl
    return 0
  fi
  return 1
}

# ---------------------------------------------------------------------------
# 1. Validate manifest.json Omarchy 4 schema & QML invariants
# ---------------------------------------------------------------------------
python3 - "$PLUGIN_DIR" "${OMARCHY_DIR}/.." <<'PY'
import json
import pathlib
import re
import sys

plugin_dir = pathlib.Path(sys.argv[1])
repo_root = pathlib.Path(sys.argv[2])
manifest_path = plugin_dir / "manifest.json"
data = json.loads(manifest_path.read_text(encoding="utf-8"))
version_txt = (repo_root / "version.txt").read_text(encoding="utf-8").strip()

assert data["schemaVersion"] == 1, "schemaVersion must be 1"
assert data["id"] == "community.arong-study-ime", f"unexpected id: {data['id']}"
assert isinstance(data["name"], str) and data["name"], "name missing"
assert isinstance(data["version"], str) and data["version"] == version_txt, (
    f"version mismatch: manifest={data.get('version')!r}, version.txt={version_txt!r}"
)
assert isinstance(data["author"], str) and data["author"], "author missing"
assert isinstance(data["license"], str) and data["license"], "license missing"
assert isinstance(data["description"], str) and data["description"], "description missing"
assert "bar-widget" in data["kinds"], "kinds must include bar-widget"
assert data["entryPoints"]["barWidget"] == "BarWidget.qml", "entryPoints.barWidget mismatch"

bw = data["barWidget"]
for key in ("displayName", "description", "category", "defaultSection"):
    assert isinstance(bw.get(key), str) and bw[key], f"barWidget.{key} missing"
assert bw["allowMultiple"] is False, "barWidget.allowMultiple must be false"

for rel in ("BarWidget.qml", "Panel.qml", "scripts/setup"):
    assert (plugin_dir / rel).is_file(), f"missing plugin file: {rel}"

bar_qml = (plugin_dir / "BarWidget.qml").read_text(encoding="utf-8")
assert "SplitParser" in bar_qml, "BarWidget.qml must use SplitParser for zero-polling watch"
assert 'command: [root.controlPath, "watch"]' in bar_qml, "BarWidget.qml must run arong-studyctl watch"
assert "repeat: true" not in bar_qml, "BarWidget.qml must not contain a repeating polling Timer"

panel_qml = (plugin_dir / "Panel.qml").read_text(encoding="utf-8")
assert "advancedExpanded: false" in panel_qml, "Panel.qml must default advanced section collapsed"
assert '"--test-api"' in panel_qml and '"--json"' in panel_qml, "Panel.qml must wire inline --test-api --json"
m_count = re.search(r"readonly property int controlCount:\s*(\d+)", panel_qml)
assert m_count, "Panel.qml must define controlCount"
control_count = int(m_count.group(1))
indices = sorted({int(x) for x in re.findall(r"focusIndex === (\d+)", panel_qml)})
assert indices == list(range(control_count)), (
    f"Panel.qml focusIndex mismatch: controlCount={control_count}, indices={indices}"
)
PY
pass "manifest.json schema, version parity, and QML zero-polling/focus/disclosure invariants verified"

# ---------------------------------------------------------------------------
# 2. Validate plugin/scripts/setup --help and SHA-256 tamper rejection
# ---------------------------------------------------------------------------
setup_help="$(bash "${PLUGIN_DIR}/scripts/setup" --help)"
assert_contains "$setup_help" "--from-ui" "setup --help missing --from-ui"
assert_contains "$setup_help" "--enable" "setup --help missing --enable"
assert_contains "$setup_help" "--version" "setup --help missing --version"
pass "plugin/scripts/setup --help succeeds with expected options"

test_root="$(mktemp -d)"
cleanup() {
  if [[ -n "$test_root" && -d "$test_root" ]]; then
    rm -rf -- "$test_root"
  fi
}
trap cleanup EXIT

mock_bin="${test_root}/mock-bin"
mock_log="${test_root}/mock.log"
mkdir -p "$mock_bin"
: >"$mock_log"

cat >"${mock_bin}/curl" <<'MOCK'
#!/usr/bin/env bash
out=""
url=""
while [[ $# -gt 0 ]]; do
  case "$1" in
    -o) out="$2"; shift 2 ;;
    -H|--proto) shift 2 ;;
    -*) shift ;;
    *) url="$1"; shift ;;
  esac
done
if [[ "$url" == *.sha256 ]]; then
  printf '0000000000000000000000000000000000000000000000000000000000000000  fcitx5-arong-study-0.8.18-1-x86_64.pkg.tar.zst\n' >"$out"
elif [[ -n "$out" ]]; then
  printf 'tampered-package-bytes\n' >"$out"
fi
MOCK

cat >"${mock_bin}/pacman" <<'MOCK'
#!/usr/bin/env bash
printf 'pacman %s\n' "$*" >>"$MOCK_LOG"
MOCK

cat >"${mock_bin}/sudo" <<'MOCK'
#!/usr/bin/env bash
printf 'sudo %s\n' "$*" >>"$MOCK_LOG"
"$@"
MOCK

chmod +x "${mock_bin}/curl" "${mock_bin}/pacman" "${mock_bin}/sudo"

if MOCK_LOG="$mock_log" \
   ARONG_SETUP_CURL="${mock_bin}/curl" \
   ARONG_SETUP_PACMAN="${mock_bin}/pacman" \
   ARONG_SETUP_SUDO="${mock_bin}/sudo" \
   bash "${PLUGIN_DIR}/scripts/setup" --version 0.8.18 >/dev/null 2>&1; then
  fail "scripts/setup must abort when SHA-256 verification fails"
fi
assert_eq "0" "$(wc -c <"$mock_log" | tr -d '[:space:]')" "pacman/sudo must never run after checksum mismatch"
pass "plugin/scripts/setup rejects tampered package checksum before pacman"

# ---------------------------------------------------------------------------
# 3. Hermetic arong-studyctl CLI integration tests
# ---------------------------------------------------------------------------
CTL_BIN="$(resolve_ctl_bin "${1:-}")" || fail "arong-studyctl binary not found (set ARONG_CTL_BIN or build first)"
readonly CTL_BIN

export DBUS_SESSION_BUS_ADDRESS=""
export HOME="${test_root}/home"
mkdir -p "$HOME"

cfg_root="${test_root}/config"
state_root="${test_root}/state"
mkdir -p "${cfg_root}/fcitx5" "$state_root"

help_out="$("$CTL_BIN" --help)"
assert_contains "$help_out" "--enable" "--help missing --enable"
assert_contains "$help_out" "--disable" "--help missing --disable"
assert_contains "$help_out" "--rollback" "--help missing --rollback"
assert_contains "$help_out" "--waybar" "--help missing --waybar"
assert_contains "$help_out" "--doctor" "--help missing --doctor"
pass "arong-studyctl --help succeeds"

version_out="$("$CTL_BIN" --version)"
assert_contains "$version_out" "arong-studyctl" "--version missing binary name"
pass "arong-studyctl --version succeeds"

status_json="$("$CTL_BIN" --status --config-root "$cfg_root" --state-root "$state_root")"
python3 - "$status_json" <<'PY'
import json
import sys

obj = json.loads(sys.argv[1])
for key in (
    "ready",
    "active",
    "mode",
    "output_mode",
    "sentence_translation",
    "translation_state",
    "prompt_preset",
    "cet_gloss",
    "schema",
    "shuangpin_schema",
    "fuzzy_pinyin",
    "api_configured",
    "startupLanguage",
    "label",
    "tooltip",
    "message",
):
    assert key in obj, f"status JSON missing key: {key}"
assert obj["ready"] is False, "offline status must report ready=false"
assert obj["label"] == "--", f"offline label must be '--', got {obj['label']!r}"
assert obj["schema"] == "quanpin"
assert obj["fuzzy_pinyin"] is False
PY
pass "arong-studyctl --status emits valid fallback JSON without D-Bus"

waybar_json="$("$CTL_BIN" --status --waybar --config-root "$cfg_root" --state-root "$state_root")"
python3 - "$waybar_json" <<'PY'
import json
import sys

obj = json.loads(sys.argv[1])
assert obj["text"] == "--"
assert isinstance(obj["tooltip"], str) and obj["tooltip"]
assert obj["class"] == "arong-not-ready"
PY
pass "arong-studyctl --status --waybar emits valid Waybar JSON"

# Seed existing Fcitx5 config + profile to test non-destructive enable/backup/rollback
cat >"${cfg_root}/fcitx5/config" <<'EOF'
# Keep this comment.
[Behavior]
ShareInputState=No
ActiveByDefault=False

[Hotkey/TriggerKeys]
0=Alt+space
EOF

cat >"${cfg_root}/fcitx5/profile" <<'EOF'
[Groups/0]
Name=Default
Default Layout=us
DefaultIM=keyboard-us

[Groups/0/Items/0]
Name=keyboard-us
Layout=

[GroupOrder]
0=Default
EOF

dry_out="$("$CTL_BIN" --enable --dry-run --no-plugin --config-root "$cfg_root" --state-root "$state_root")"
assert_contains "$dry_out" "[dry-run]" "--enable --dry-run missing dry-run marker"
if [[ -f "${cfg_root}/arong-study-ime/config.toml" ]]; then
  fail "--enable --dry-run created config.toml"
fi
if [[ -d "${state_root}/community.arong-study-ime/backups" ]]; then
  fail "--enable --dry-run created backups directory"
fi
assert_file_not_contains "${cfg_root}/fcitx5/profile" "arongstudy" "--enable --dry-run mutated profile"
pass "arong-studyctl --enable --dry-run makes zero filesystem mutations"

"$CTL_BIN" --enable --no-plugin --config-root "$cfg_root" --state-root "$state_root" >/dev/null
assert_file_contains "${cfg_root}/fcitx5/config" "# Keep this comment." "--enable dropped comment"
assert_file_contains "${cfg_root}/fcitx5/config" "0=Alt+space" "--enable overwrote existing trigger key"
assert_file_not_contains "${cfg_root}/fcitx5/config" "Control+space" "--enable must not inject a global Ctrl+Space shortcut"
assert_file_contains "${cfg_root}/fcitx5/config" "ActiveByDefault=False" "--enable changed ActiveByDefault"
assert_file_contains "${cfg_root}/fcitx5/profile" "Name=keyboard-us" "--enable dropped keyboard-us"
assert_file_contains "${cfg_root}/fcitx5/profile" "Name=arongstudy" "--enable did not add arongstudy"
[[ -f "${cfg_root}/arong-study-ime/config.toml" ]] || fail "--enable did not create config.toml"
cfg_perms="$(stat -c '%a' "${cfg_root}/arong-study-ime/config.toml")"
assert_eq "600" "$cfg_perms" "config.toml permissions must be 0600"
pass "arong-studyctl --enable backs up, updates Fcitx5 non-destructively, and writes 0600 config"

# Idempotency check
"$CTL_BIN" --enable --no-plugin --config-root "$cfg_root" --state-root "$state_root" >/dev/null
ctrl_count="$(grep -c 'Control+space' "${cfg_root}/fcitx5/config" || true)"
im_count="$(grep -c 'Name=arongstudy' "${cfg_root}/fcitx5/profile")"
assert_eq "0" "$ctrl_count" "--enable injected a global Control+space shortcut"
assert_eq "1" "$im_count" "--enable duplicated arongstudy in profile"
pass "arong-studyctl --enable is idempotent"

# Dry-run on config & startup mutation commands must not write files or create backups
backup_count_before="$(find "${state_root}/community.arong-study-ime/backups" -mindepth 1 -maxdepth 1 -type d | wc -l | tr -d '[:space:]')"
"$CTL_BIN" --dry-run --set-startup cn --config-root "$cfg_root" --state-root "$state_root" >/dev/null
"$CTL_BIN" --dry-run --set-prompt academic --config-root "$cfg_root" --state-root "$state_root" >/dev/null
"$CTL_BIN" --dry-run --set-cet off --config-root "$cfg_root" --state-root "$state_root" >/dev/null
"$CTL_BIN" --dry-run --toggle-output --config-root "$cfg_root" --state-root "$state_root" >/dev/null
"$CTL_BIN" --dry-run --toggle-sentence --config-root "$cfg_root" --state-root "$state_root" >/dev/null
backup_count_after="$(find "${state_root}/community.arong-study-ime/backups" -mindepth 1 -maxdepth 1 -type d | wc -l | tr -d '[:space:]')"
assert_eq "$backup_count_before" "$backup_count_after" "--dry-run --set-startup created an unexpected backup"
assert_file_contains "${cfg_root}/fcitx5/config" 'ActiveByDefault=False' "--dry-run --set-startup mutated fcitx5/config"
assert_file_contains "${cfg_root}/arong-study-ime/config.toml" 'prompt_id = "daily"' "--dry-run --set-prompt mutated config.toml"
pass "arong-studyctl --dry-run prevents mutations across set-startup/set-prompt/set-cet/toggle commands"

# Config mutation commands (including hermetic --toggle-output and --toggle-sentence with --config-root)
"$CTL_BIN" --set-prompt academic --config-root "$cfg_root" --state-root "$state_root"
"$CTL_BIN" --set-cet off --config-root "$cfg_root" --state-root "$state_root"
"$CTL_BIN" --set-startup cn --config-root "$cfg_root" --state-root "$state_root"
"$CTL_BIN" --toggle-output --config-root "$cfg_root" --state-root "$state_root"
"$CTL_BIN" --toggle-sentence --config-root "$cfg_root" --state-root "$state_root"
assert_file_contains "${cfg_root}/arong-study-ime/config.toml" 'prompt_id = "academic"' "--set-prompt failed"
assert_file_contains "${cfg_root}/arong-study-ime/config.toml" 'sentence_vocabulary = false' "--set-cet off failed"
assert_file_contains "${cfg_root}/arong-study-ime/config.toml" 'default_output_english = false' "--toggle-output failed"
assert_file_contains "${cfg_root}/arong-study-ime/config.toml" 'sentence_translation = false' "--toggle-sentence first toggle failed"
"$CTL_BIN" --toggle-sentence --config-root "$cfg_root" --state-root "$state_root"
assert_file_contains "${cfg_root}/arong-study-ime/config.toml" 'sentence_translation = true' "--toggle-sentence second toggle failed"
assert_file_contains "${cfg_root}/fcitx5/config" 'ActiveByDefault=True' "--set-startup cn failed"
pass "arong-studyctl --set-prompt, --set-cet, --set-startup, --toggle-output, and --toggle-sentence persist cleanly"

# Disable preserves config & backups while removing arongstudy
"$CTL_BIN" --disable --no-plugin --config-root "$cfg_root" --state-root "$state_root" >/dev/null
assert_file_not_contains "${cfg_root}/fcitx5/profile" "Name=arongstudy" "--disable did not remove arongstudy"
assert_file_contains "${cfg_root}/fcitx5/profile" "Name=keyboard-us" "--disable removed keyboard-us"
[[ -f "${cfg_root}/arong-study-ime/config.toml" ]] || fail "--disable deleted user config.toml"
pass "arong-studyctl --disable removes arongstudy while preserving user config"

# Rollback restores latest backup atomically
"$CTL_BIN" --rollback --config-root "$cfg_root" --state-root "$state_root" >/dev/null
assert_file_contains "${cfg_root}/fcitx5/config" "# Keep this comment." "--rollback lost comment"
assert_file_contains "${cfg_root}/fcitx5/config" "ActiveByDefault=False" "--rollback did not restore latest backup"
pass "arong-studyctl --rollback restores latest backup atomically"

# Rollback on fresh directory removes files that did not exist before --enable
fresh_cfg="${test_root}/fresh-config"
fresh_state="${test_root}/fresh-state"
mkdir -p "$fresh_cfg" "$fresh_state"
"$CTL_BIN" --enable --no-plugin --config-root "$fresh_cfg" --state-root "$fresh_state" >/dev/null
[[ ! -e "${fresh_cfg}/fcitx5/config" ]] || fail "fresh --enable wrote a global Fcitx5 config"
[[ -f "${fresh_cfg}/fcitx5/profile" ]] || fail "fresh --enable did not create fcitx5/profile"
"$CTL_BIN" --rollback --config-root "$fresh_cfg" --state-root "$fresh_state" >/dev/null
[[ ! -e "${fresh_cfg}/fcitx5/config" ]] || fail "fresh --rollback left newly created fcitx5/config behind"
[[ ! -e "${fresh_cfg}/fcitx5/profile" ]] || fail "fresh --rollback left newly created fcitx5/profile behind"
pass "arong-studyctl --rollback removes newly created Fcitx5 files when absent before backup"

cat >"${mock_bin}/omarchy" <<'MOCK'
#!/usr/bin/env bash
printf 'omarchy %s\n' "$*" >>"$MOCK_LOG"
MOCK
cat >"${mock_bin}/omarchy-shell" <<'MOCK'
#!/usr/bin/env bash
printf 'omarchy-shell %s\n' "$*" >>"$MOCK_LOG"
MOCK
chmod +x "${mock_bin}/omarchy" "${mock_bin}/omarchy-shell"
for attempt in 1 2; do
  PATH="${mock_bin}:$PATH" MOCK_LOG="$mock_log" "$CTL_BIN" --enable --plugin-dir "$PLUGIN_DIR" \
    --config-root "$fresh_cfg" --state-root "$fresh_state" >/dev/null || fail "plugin enable failed on attempt $attempt"
done
installed_plugin="${fresh_cfg}/omarchy/plugins/community.arong-study-ime"
cmp -s "${installed_plugin}/manifest.json" "${PLUGIN_DIR}/manifest.json" || fail "installed manifest differs"
[[ -x "${installed_plugin}/scripts/setup" ]] || fail "installed setup script is not executable"
assert_eq 2 "$(grep -c '^omarchy-shell shell rescanPlugins$' "$mock_log")" "plugin was not rescanned"
assert_eq 2 "$(grep -c '^omarchy plugin enable community.arong-study-ime$' "$mock_log")" "plugin was not enabled"
assert_file_not_contains "$mock_log" "plugin add" "package must not clone a local directory"
pass "packaged Omarchy plugin install and repeated enable are idempotent"

# Unreadable existing config.toml must never be silently overwritten with defaults
if [[ "$(id -u)" -ne 0 ]]; then
  locked_cfg="${cfg_root}/arong-study-ime/config.toml"
  chmod 000 "$locked_cfg"
  if "$CTL_BIN" --set-prompt creative --config-root "$cfg_root" --state-root "$state_root" >/dev/null 2>&1 ||
     "$CTL_BIN" --set-cet on --config-root "$cfg_root" --state-root "$state_root" >/dev/null 2>&1 ||
     "$CTL_BIN" --set-schema shuangpin --config-root "$cfg_root" --state-root "$state_root" >/dev/null 2>&1 ||
     "$CTL_BIN" --set-fuzzy on --config-root "$cfg_root" --state-root "$state_root" >/dev/null 2>&1 ||
     "$CTL_BIN" --toggle-output --config-root "$cfg_root" --state-root "$state_root" >/dev/null 2>&1 ||
     "$CTL_BIN" --toggle-sentence --config-root "$cfg_root" --state-root "$state_root" >/dev/null 2>&1; then
    chmod 600 "$locked_cfg"
    fail "arong-studyctl succeeded despite unreadable config.toml"
  fi
  chmod 600 "$locked_cfg"
  assert_file_contains "$locked_cfg" 'prompt_id = "academic"' "unreadable config.toml was overwritten"
  pass "arong-studyctl refuses to overwrite an unreadable config.toml"
fi

# ---------------------------------------------------------------------------
# 4. Stage 3: schema/fuzzy toggles, theme sync, --test-api --json, strict --doctor, helpers
# ---------------------------------------------------------------------------
libime_txt="${test_root}/arong_dev_spoken.libime.txt"
python3 "${OMARCHY_DIR}/scripts/build_libime_dict.py" \
  --input "${OMARCHY_DIR}/data/arong_dev_spoken.txt" \
  --text-only "$libime_txt" >/dev/null
python3 - "$libime_txt" <<'PY'
import pathlib, sys
lines = pathlib.Path(sys.argv[1]).read_text(encoding="utf-8").splitlines()
assert len(lines) == 6770, f"expected 6770 entries, got {len(lines)}"
assert not any(l.startswith("#") or not l.strip() for l in lines), "unexpected comment or blank line"
assert "代码 dai'ma 0.0" in lines, "missing expected formatted entry"
PY
pass "build_libime_dict.py produces clean libime text format"

remote_help="$(bash "${OMARCHY_DIR}/scripts/sync-and-test-remote.sh" --help)"
assert_contains "$remote_help" "--host" "sync-and-test-remote.sh --help missing --host"
assert_contains "$remote_help" "--remote-dir" "sync-and-test-remote.sh --help missing --remote-dir"
pass "sync-and-test-remote.sh --help succeeds"

# --set-schema and --set-fuzzy (--dry-run, persistence, invalid args)
"$CTL_BIN" --dry-run --set-schema shuangpin:ziranma --config-root "$cfg_root" --state-root "$state_root" >/dev/null
"$CTL_BIN" --dry-run --set-fuzzy on --config-root "$cfg_root" --state-root "$state_root" >/dev/null
assert_file_contains "${cfg_root}/arong-study-ime/config.toml" 'schema = "quanpin"' "--dry-run --set-schema mutated config"
assert_file_contains "${cfg_root}/arong-study-ime/config.toml" 'fuzzy_pinyin = false' "--dry-run --set-fuzzy mutated config"

"$CTL_BIN" --set-schema shuangpin:ziranma --config-root "$cfg_root" --state-root "$state_root"
"$CTL_BIN" --set-fuzzy on --config-root "$cfg_root" --state-root "$state_root"
assert_file_contains "${cfg_root}/arong-study-ime/config.toml" 'schema = "shuangpin"' "--set-schema shuangpin failed"
assert_file_contains "${cfg_root}/arong-study-ime/config.toml" 'shuangpin_schema = "ziranma"' "--set-schema layout failed"
assert_file_contains "${cfg_root}/arong-study-ime/config.toml" 'fuzzy_pinyin = true' "--set-fuzzy on failed"

"$CTL_BIN" --set-schema quanpin --config-root "$cfg_root" --state-root "$state_root"
"$CTL_BIN" --set-fuzzy off --config-root "$cfg_root" --state-root "$state_root"
assert_file_contains "${cfg_root}/arong-study-ime/config.toml" 'schema = "quanpin"' "--set-schema quanpin failed"
assert_file_contains "${cfg_root}/arong-study-ime/config.toml" 'fuzzy_pinyin = false' "--set-fuzzy off failed"

if "$CTL_BIN" --set-schema wubi --config-root "$cfg_root" --state-root "$state_root" >/dev/null 2>&1 ||
   "$CTL_BIN" --set-schema shuangpin:invalidlayout --config-root "$cfg_root" --state-root "$state_root" >/dev/null 2>&1 ||
   "$CTL_BIN" --set-fuzzy maybe --config-root "$cfg_root" --state-root "$state_root" >/dev/null 2>&1; then
  fail "invalid --set-schema / --set-fuzzy argument should fail"
fi
pass "arong-studyctl --set-schema and --set-fuzzy validate, dry-run, and persist cleanly"

# Theme sync via omarchy-theme-set-fcitx5 in --enable and --sync-theme
theme_log="${test_root}/theme.log"
: >"$theme_log"
cat >"${mock_bin}/omarchy-theme-set-fcitx5" <<'MOCK'
#!/usr/bin/env bash
printf 'omarchy-theme-set-fcitx5 %s\n' "$*" >>"$THEME_LOG"
MOCK
chmod +x "${mock_bin}/omarchy-theme-set-fcitx5"

theme_cfg="${test_root}/theme-cfg"
theme_state="${test_root}/theme-state"
mkdir -p "${theme_cfg}/fcitx5/conf" "$theme_state"
cat >"${theme_cfg}/fcitx5/conf/classicui.conf" <<'EOF'
Theme=default
ScaleWithDPI=True
EOF

dry_theme_out="$(PATH="${mock_bin}:$PATH" THEME_LOG="$theme_log" "$CTL_BIN" --enable --dry-run --no-plugin \
  --config-root "$theme_cfg" --state-root "$theme_state")"
assert_contains "$dry_theme_out" "omarchy-theme-set-fcitx5 --activate" "--enable --dry-run did not mention theme sync"
assert_eq "0" "$(wc -c <"$theme_log" | tr -d '[:space:]')" "--enable --dry-run invoked theme script"

PATH="${mock_bin}:$PATH" THEME_LOG="$theme_log" "$CTL_BIN" --enable --no-plugin \
  --config-root "$theme_cfg" --state-root "$theme_state" >/dev/null
assert_eq "1" "$(grep -c '^omarchy-theme-set-fcitx5 --activate$' "$theme_log")" "--enable did not run theme sync"

cat >"${theme_cfg}/fcitx5/conf/classicui.conf" <<'EOF'
Theme=catppuccin-mocha
ScaleWithDPI=True
EOF
PATH="${mock_bin}:$PATH" THEME_LOG="$theme_log" "$CTL_BIN" --enable --no-plugin \
  --config-root "$theme_cfg" --state-root "$theme_state" >/dev/null
assert_eq "1" "$(grep -c '^omarchy-theme-set-fcitx5 --activate$' "$theme_log")" "--enable overwrote custom third-party theme"

PATH="${mock_bin}:$PATH" THEME_LOG="$theme_log" "$CTL_BIN" --sync-theme --dry-run >/dev/null
assert_eq "1" "$(grep -c '^omarchy-theme-set-fcitx5 --activate$' "$theme_log")" "--sync-theme --dry-run ran theme script"
PATH="${mock_bin}:$PATH" THEME_LOG="$theme_log" "$CTL_BIN" --sync-theme >/dev/null
assert_eq "2" "$(grep -c '^omarchy-theme-set-fcitx5 --activate$' "$theme_log")" "--sync-theme did not run theme script"
pass "arong-studyctl theme sync honors default vs custom classicui theme and --dry-run"

# --test-api --json (unconfigured error JSON + live mock 127.0.0.1 OpenAI server JSON)
unconf_json_rc=0
unconf_json="$("$CTL_BIN" --test-api --json --config-root "$theme_cfg" --state-root "$theme_state" 2>/dev/null)" || unconf_json_rc=$?
assert_eq "1" "$unconf_json_rc" "unconfigured --test-api --json must exit 1"
python3 - "$unconf_json" <<'PY'
import json, sys
obj = json.loads(sys.argv[1])
assert obj["ok"] is False
assert isinstance(obj["error"], str) and len(obj["error"]) > 0
PY

python3 - "$CTL_BIN" "${test_root}/api-cfg" "${test_root}/api-state" <<'PY'
import http.server
import json
import os
import pathlib
import subprocess
import sys
import threading

ctl_bin = sys.argv[1]
cfg_root = pathlib.Path(sys.argv[2])
state_root = pathlib.Path(sys.argv[3])
(cfg_root / "arong-study-ime").mkdir(parents=True, exist_ok=True)
state_root.mkdir(parents=True, exist_ok=True)

class Handler(http.server.BaseHTTPRequestHandler):
    def log_message(self, format, *args):
        pass
    def do_GET(self):
        if self.path == "/v1/models":
            payload = json.dumps({
                "object": "list",
                "data": [{"id": "qwen2.5:7b"}, {"id": "local-test"}],
            }).encode("utf-8")
            self.send_response(200)
        else:
            payload = json.dumps({"error": {"message": "not found"}}).encode("utf-8")
            self.send_response(404)
        self.send_header("Content-Type", "application/json")
        self.send_header("Content-Length", str(len(payload)))
        self.end_headers()
        self.wfile.write(payload)
    def do_POST(self):
        length = int(self.headers.get("Content-Length", "0"))
        _ = self.rfile.read(length)
        payload = json.dumps({"choices": [{"message": {"content": "Hello, weather is nice today."}}]}).encode("utf-8")
        self.send_response(200)
        self.send_header("Content-Type", "application/json")
        self.send_header("Content-Length", str(len(payload)))
        self.end_headers()
        self.wfile.write(payload)

srv = http.server.ThreadingHTTPServer(("127.0.0.1", 0), Handler)
t = threading.Thread(target=srv.serve_forever, daemon=True)
t.start()
try:
    port = srv.server_address[1]
    cfg_path = cfg_root / "arong-study-ime" / "config.toml"
    cfg_path.write_text(
        f'[ai_assistant]\nendpoint = "http://127.0.0.1:{port}/v1"\nmodel = "local-test"\n',
        encoding="utf-8",
    )
    os.chmod(cfg_path, 0o600)
    res = subprocess.run(
        [ctl_bin, "--test-api", "--json", "--config-root", str(cfg_root), "--state-root", str(state_root)],
        capture_output=True,
        text=True,
        check=True,
    )
    obj = json.loads(res.stdout)
    assert obj["ok"] is True, obj
    assert obj["http_code"] == 200, obj
    assert obj["latency_ms"] >= 0, obj
    assert obj["model"] == "local-test", obj
    assert obj["sample"] == "Hello, weather is nice today.", obj

    list_res = subprocess.run(
        [
            ctl_bin,
            "--list-models",
            "--json",
            "--config-root",
            str(cfg_root),
            "--endpoint",
            f"http://127.0.0.1:{port}/v1/chat/completions",
        ],
        capture_output=True,
        text=True,
        check=True,
    )
    list_obj = json.loads(list_res.stdout)
    assert list_obj["ok"] is True, list_obj
    assert list_obj["http_code"] == 200, list_obj
    assert list_obj["models"] == ["local-test", "qwen2.5:7b"], list_obj

    override_res = subprocess.run(
        [
            ctl_bin,
            "--test-api",
            "--json",
            "--config-root",
            str(cfg_root),
            "--endpoint",
            f"http://127.0.0.1:{port}/v1",
            "--model",
            "qwen2.5:7b",
        ],
        capture_output=True,
        text=True,
        check=True,
    )
    override_obj = json.loads(override_res.stdout)
    assert override_obj["ok"] is True, override_obj
    assert override_obj["model"] == "qwen2.5:7b", override_obj
finally:
    srv.shutdown()
    srv.server_close()
PY
pass "arong-studyctl --list-models and --test-api --json support model discovery and overrides"

app_dry_out="$("$CTL_BIN" --app --dry-run --config-root "$cfg_root" --state-root "$state_root")"
assert_contains "$app_dry_out" "[dry-run]" "--app --dry-run missing dry-run marker"
assert_contains "$app_dry_out" "--config-root" "--app --dry-run did not forward --config-root"

app_bin="${ARONG_STUDY_APP:-}"
if [[ -z "$app_bin" ]]; then
  ctl_dir="$(dirname -- "$CTL_BIN")"
  if [[ -x "${ctl_dir}/arong-study-app" ]]; then
    app_bin="${ctl_dir}/arong-study-app"
  fi
fi
if [[ -n "$app_bin" && -x "$app_bin" ]]; then
  app_ver="$("$app_bin" --version)"
  assert_contains "$app_ver" "arong-study-app" "arong-study-app --version missing binary name"
  app_help="$("$app_bin" --help)"
  assert_contains "$app_help" "--config-root" "arong-study-app --help missing --config-root"
fi

[[ -f "${OMARCHY_DIR}/desktop/arong-study-ime.desktop" ]] || fail "missing desktop file"
[[ -f "${OMARCHY_DIR}/desktop/arong-study-ime.svg" ]] || fail "missing svg icon"
if command -v desktop-file-validate >/dev/null 2>&1; then
  desktop-file-validate "${OMARCHY_DIR}/desktop/arong-study-ime.desktop"
fi
pass "arong-study-app CLI flags and desktop launcher assets verified"

# Strict --doctor checks: 0600 permissions fail, classicui/environment.d/dev_spoken/plugin validate
doc_cfg="${test_root}/doc-cfg"
doc_state="${test_root}/doc-state"
mkdir -p "${doc_cfg}/arong-study-ime" "${doc_cfg}/fcitx5/conf" "${doc_cfg}/environment.d" \
  "${doc_cfg}/omarchy/plugins/community.arong-study-ime/scripts" "$doc_state"
cat >"${doc_cfg}/arong-study-ime/config.toml" <<'EOF'
[general]
sentence_translation = true
EOF
chmod 644 "${doc_cfg}/arong-study-ime/config.toml"

doc_stub_dict="${test_root}/stub_dev_spoken.dict"
printf 'stub' >"$doc_stub_dict"
cat >"${doc_cfg}/fcitx5/conf/classicui.conf" <<'EOF'
Theme=omarchy
DarkTheme=omarchy
ScaleWithDPI=True
EOF
cat >"${doc_cfg}/environment.d/10-omarchy-fcitx.conf" <<'EOF'
XMODIFIERS=@im=fcitx
EOF
cp "${PLUGIN_DIR}/manifest.json" "${doc_cfg}/omarchy/plugins/community.arong-study-ime/"

doc_rc=0
doc_out="$(ARONG_DEV_SPOKEN_DICT_PATH="$doc_stub_dict" "$CTL_BIN" --doctor --config-root "$doc_cfg" --state-root "$doc_state")" || doc_rc=$?
assert_eq "1" "$doc_rc" "--doctor must exit 1 when config.toml permissions are insecure"
assert_contains "$doc_out" "[FAIL] Config perms" "--doctor did not report Config perms failure on 0644"
assert_contains "$doc_out" "[OK]   Dev/spoken dict" "--doctor did not detect dev/spoken dict"
assert_contains "$doc_out" "[OK]   ClassicUI theme" "--doctor did not report ClassicUI theme"
assert_contains "$doc_out" "[OK]   environment.d" "--doctor did not report environment.d"

chmod 600 "${doc_cfg}/arong-study-ime/config.toml"
cat >"${mock_bin}/omarchy" <<'MOCK'
#!/usr/bin/env bash
if [[ "${1:-}" == "plugin" && "${2:-}" == "validate" ]]; then
  exit 1
fi
exit 0
MOCK
chmod +x "${mock_bin}/omarchy"
doc_val_out="$(PATH="${mock_bin}:$PATH" ARONG_DEV_SPOKEN_DICT_PATH="$doc_stub_dict" \
  "$CTL_BIN" --doctor --config-root "$doc_cfg" --state-root "$doc_state" || true)"
assert_contains "$doc_val_out" "[FAIL] Omarchy plugin" "--doctor did not fail on failing omarchy plugin validate"
pass "arong-studyctl --doctor enforces 0600 perms and validates theme, env.d, dicts, and plugin"

printf '1..%d\n' "$tests_run"
