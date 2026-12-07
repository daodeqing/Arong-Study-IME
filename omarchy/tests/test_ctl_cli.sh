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
python3 - "$PLUGIN_DIR" <<'PY'
import json
import pathlib
import re
import sys

plugin_dir = pathlib.Path(sys.argv[1])
manifest_path = plugin_dir / "manifest.json"
data = json.loads(manifest_path.read_text(encoding="utf-8"))

assert data["schemaVersion"] == 1, "schemaVersion must be 1"
assert data["id"] == "community.arong-study-ime", f"unexpected id: {data['id']}"
assert isinstance(data["name"], str) and data["name"], "name missing"
assert isinstance(data["version"], str) and data["version"], "version missing"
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
m_count = re.search(r"readonly property int controlCount:\s*(\d+)", panel_qml)
assert m_count, "Panel.qml must define controlCount"
control_count = int(m_count.group(1))
indices = sorted({int(x) for x in re.findall(r"focusIndex === (\d+)", panel_qml)})
assert indices == list(range(control_count)), (
    f"Panel.qml focusIndex mismatch: controlCount={control_count}, indices={indices}"
)
PY
pass "manifest.json schema and QML zero-polling/focus invariants verified"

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
    "startupLanguage",
    "label",
    "tooltip",
    "message",
):
    assert key in obj, f"status JSON missing key: {key}"
assert obj["ready"] is False, "offline status must report ready=false"
assert obj["label"] == "--", f"offline label must be '--', got {obj['label']!r}"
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
     "$CTL_BIN" --toggle-output --config-root "$cfg_root" --state-root "$state_root" >/dev/null 2>&1 ||
     "$CTL_BIN" --toggle-sentence --config-root "$cfg_root" --state-root "$state_root" >/dev/null 2>&1; then
    chmod 600 "$locked_cfg"
    fail "arong-studyctl succeeded despite unreadable config.toml"
  fi
  chmod 600 "$locked_cfg"
  assert_file_contains "$locked_cfg" 'prompt_id = "academic"' "unreadable config.toml was overwritten"
  pass "arong-studyctl refuses to overwrite an unreadable config.toml"
fi

printf '1..%d\n' "$tests_run"
