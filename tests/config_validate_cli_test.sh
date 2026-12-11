#!/bin/sh

set -eu

noctalia_bin=$1

fail() {
  printf '%s\n' "config_validate_cli_test: FAIL: $*" >&2
  exit 1
}

if valid_output=$("$noctalia_bin" config validate tests/config_validate/generated-config 2>&1); then
  :
else
  status=$?
  fail "generated single-file config should validate (exit $status): $valid_output"
fi
case "$valid_output" in
  *"Config is valid"*) ;;
  *) fail "generated single-file config did not print success" ;;
esac
case "$valid_output" in
  *"WARN"*) fail "generated single-file config reported a warning" ;;
esac

warn_output=$("$noctalia_bin" config validate tests/config_validate/warn-only.toml 2>&1) \
  || fail "warning-only config should validate"
# Every diagnostic is prefixed with the file:line:column it came from.
case "$warn_output" in
  *"WARN  tests/config_validate/warn-only.toml:3:10: accessibility.ui_scl: unknown setting"*) ;;
  *) fail "warning-only config did not report the unknown setting with its origin" ;;
esac
case "$warn_output" in
  *"WARN  tests/config_validate/warn-only.toml:8:1: shell.launcher.providers.applications: custom settings are not allowed"*) ;;
  *) fail "warning-only config did not report the disallowed applications provider setting" ;;
esac
case "$warn_output" in
  *"WARN  tests/config_validate/warn-only.toml:6:19: shell.launcher.provider_prefix: is empty"*) ;;
  *) fail "warning-only config did not report the empty provider_prefix" ;;
esac
case "$warn_output" in
  *"WARN  tests/config_validate/warn-only.toml:11:1: shell.launcher.providers.nonexistent: provider is nonexistent"*) ;;
  *) fail "warning-only config did not report the nonexistent provider setting" ;;
esac
case "$warn_output" in
  *"shell.launcher.providers.author/my-plugin:entry: plugin 'author/my-plugin' is not enabled"*) ;;
  *) fail "warning-only config did not report the disabled plugin provider setting" ;;
esac
case "$warn_output" in
  *"duplicates the prefix of"*) ;;
  *) fail "warning-only config did not report the duplicate provider prefix" ;;
esac

# A value of the wrong type keeps the default but must be reported, not silently ignored.
types_output=$("$noctalia_bin" config validate tests/config_validate/wrong-types.toml 2>&1) \
  || fail "wrong-type config should validate with warnings"
for expected in \
  "wrong-types.toml:2:14: theme.shell_mode: expected one of follow, dark, light, auto, found an integer" \
  "wrong-types.toml:5:11: osd.enabled: expected a boolean, found a string" \
  "wrong-types.toml:6:17: osd.hide_delay_ms: expected an integer, found a string" \
  "wrong-types.toml:7:22: osd.background_opacity: expected a number, found a string" \
  "wrong-types.toml:8:12: osd.monitors[0]: expected a string, found an integer" \
  "wrong-types.toml:9:9: osd.kinds: expected a table, found an integer" \
  "wrong-types.toml:12:11: desktop_widgets.enabled: expected a boolean, found a string"; do
  case "$types_output" in
    *"WARN  tests/config_validate/$expected"*) ;;
    *) fail "wrong-type config did not report: $expected" ;;
  esac
done

syntax_output=$("$noctalia_bin" config validate tests/config_validate/syntax-error.toml 2>&1) \
  && fail "syntax-error config should fail"
case "$syntax_output" in
  *"ERROR tests/config_validate/syntax-error.toml:2:25: syntax: "*) ;;
  *) fail "syntax-error config did not report the source position" ;;
esac

timezone_output=$("$noctalia_bin" config validate tests/config_validate/invalid-timezone.toml 2>&1) \
  && fail "invalid timezone config should fail"
case "$timezone_output" in
  *'ERROR tests/config_validate/invalid-timezone.toml:3:12: widget.world-clock.timezone: unknown timezone "Europe/Berln"'*) ;;
  *) fail "invalid timezone config did not report the widget setting path" ;;
esac

# The exporter and the validator must agree on every section: whatever `config export
# full` emits, `config validate` has to recognize. A section wired into one but not the
# other (the historical failure mode) shows up here as an unknown section/setting.
export_dir=$(mktemp -d)
trap 'rm -rf "$export_dir"' EXIT
mkdir -p "$export_dir/config" "$export_dir/state"
XDG_CONFIG_HOME="$export_dir/config" XDG_STATE_HOME="$export_dir/state" \
  "$noctalia_bin" config export full > "$export_dir/full.toml" \
  || fail "config export full failed"

if export_output=$("$noctalia_bin" config validate "$export_dir/full.toml" 2>&1); then
  :
else
  status=$?
  fail "the exported full config should validate (exit $status): $export_output"
fi
case "$export_output" in
  *"WARN"*) fail "exported full config reported a warning: $export_output" ;;
esac
case "$export_output" in
  *"Config is valid"*) ;;
  *) fail "exported full config did not print success" ;;
esac

# Changing the shell look is reversible and independent of the user's clock face.
export XDG_CONFIG_HOME="$export_dir/config" XDG_STATE_HOME="$export_dir/state"
unset NOCTALIA_CONFIG_HOME NOCTALIA_STATE_HOME
mkdir -p "$XDG_CONFIG_HOME/noctalia"
cat > "$XDG_CONFIG_HOME/noctalia/config.toml" <<'TOML'
[bar.personal]
position = "bottom"
thickness = 57
[desktop_widgets.widget.watch]
type = "clock"
output = "HEADLESS-1"
cx = 200.0
cy = 150.0
[desktop_widgets.widget.watch.settings]
clock_style = "analog"
analog_face = "petal"
timezone = "UTC"
TOML
for look in configured anserin bioma configured; do
  printf '[theme]\nshell_appearance = "%s"\n' "$look" > "$XDG_CONFIG_HOME/noctalia/look.toml"
  "$noctalia_bin" config export full > "$export_dir/look.toml"
  python3 - "$export_dir/look.toml" "$look" <<'PY'
import sys, tomllib
with open(sys.argv[1], "rb") as f:
    config = tomllib.load(f)
look = sys.argv[2]
bar = config["bar"]
if look == "configured":
    assert bar["personal"]["position"] == "bottom" and bar["personal"]["thickness"] == 57
else:
    name = {"anserin": "anserin-band", "bioma": "bioma-membrane"}[look]
    assert name in bar and "personal" not in bar
    assert config["shell"]["panel"]["control_center_placement"] == "floating"
    assert config["shell"]["panel"]["control_center_position"] == ("center_left" if look == "anserin" else "top_right")
clock = config["desktop_widgets"]["widget"]["watch"]["settings"]
assert clock["analog_face"] == "petal" and clock["timezone"] == "UTC"
PY
done
