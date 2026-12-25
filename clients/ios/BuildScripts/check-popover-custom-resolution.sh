#!/bin/bash
set -euo pipefail

ios_root="$(cd "$(dirname "$0")/.." && pwd)"
en_strings="$ios_root/Limelight/en.lproj/StreamTarget.strings"
zh_strings="$ios_root/Limelight/zh-Hans.lproj/StreamTarget.strings"
popover_h="$ios_root/Limelight/ViewControllers/SLStreamPopoverCardView.h"
popover_m="$ios_root/Limelight/ViewControllers/SLStreamPopoverCardView.m"
stream_vc="$ios_root/Limelight/ViewControllers/StreamFrameViewController.m"
settings_vc="$ios_root/Limelight/ViewControllers/SettingsViewController.m"

main_vc="$ios_root/Limelight/ViewControllers/MainFrameViewController.m"

# 1. Validate localization syntax and exact key parity.
plutil -lint "$en_strings" >/dev/null
plutil -lint "$zh_strings" >/dev/null

python3 - "$en_strings" "$zh_strings" <<'PY'
import plistlib
import subprocess
import sys

def load_strings(path):
    xml = subprocess.check_output(["plutil", "-convert", "xml1", "-o", "-", path])
    return plistlib.loads(xml)

en = load_strings(sys.argv[1])
zh = load_strings(sys.argv[2])

required_keys = [
    "settings.custom",
    "settings.custom_res.title",
    "settings.custom_res.message",
    "settings.custom_res.prompt_message",
    "settings.custom_res.prompt_message_limited",
    "settings.custom_res.width_placeholder",
    "settings.custom_res.height_placeholder",
    "settings.custom_res.invalid_title",
    "settings.custom_res.invalid_format",
    "settings.custom_res.invalid_range",
    "settings.custom_res.invalid_even",
    "settings.custom_res.invalid_area",
    "settings.custom_res.retry",
    "settings.custom_res.cancel",
    "settings.custom_res.ok",
]
for key in required_keys:
    assert key in en and en[key].strip(), f"Missing/empty EN key: {key}"
    assert key in zh and zh[key].strip(), f"Missing/empty ZH key: {key}"

en_custom = {k for k in en if k.startswith("settings.custom_res.")}
zh_custom = {k for k in zh if k.startswith("settings.custom_res.")}
assert en_custom == zh_custom, f"Key mismatch: EN-only={en_custom - zh_custom}, ZH-only={zh_custom - en_custom}"

for key in ("settings.custom_res.prompt_message", "settings.custom_res.prompt_message_limited", "settings.custom_res.invalid_range"):
    assert en[key].count("%ld") == 2, f"Expected two %ld placeholders in EN {key}: {en[key]!r}"
    assert zh[key].count("%ld") == 2, f"Expected two %ld placeholders in ZH {key}: {zh[key]!r}"

assert "positive whole numbers" in en["settings.custom_res.invalid_format"], en["settings.custom_res.invalid_format"]
assert "正整数" in zh["settings.custom_res.invalid_format"], zh["settings.custom_res.invalid_format"]
PY

# 2. Verify popover custom resolution wiring and tvOS guards.
grep -q '#if !TARGET_OS_TV' "$popover_h"
grep -q '#if !TARGET_OS_TV' "$popover_m"
grep -q 'onCustomResolutionRequested' "$popover_h"
grep -q 'display-card-resolution-custom' "$popover_m"
grep -q '480p (854 × 480)' "$popover_m"
grep -q '1440p (2560 × 1440)' "$popover_m"
grep -q 'handleCustomResolutionActionTapped' "$popover_m"

# 3. Verify StreamFrameViewController and SettingsViewController share validation, weakAlert, maxDim, and number pad input.
grep -q 'card.onCustomResolutionRequested' "$stream_vc"
grep -q 'presentCustomResolutionAlertWithWidth:' "$stream_vc"
grep -q 'ManualVideoValidateResolutionStringsWithMax' "$stream_vc"
grep -q 'ManualVideoResolutionValidationMessageForMaxDimension' "$stream_vc"
grep -q 'ManualVideoResolutionPromptMessageForMaxDimension' "$stream_vc"
grep -q 'maxSupportedResolutionDimension' "$stream_vc"
grep -q '__weak UIAlertController \*weakAlert = alert;' "$stream_vc"
grep -q 'UIAlertController \*strongAlert = weakAlert;' "$stream_vc"
grep -q 'manual\.error\.unavailable' "$stream_vc"
grep -q 'UIKeyboardTypeNumberPad' "$stream_vc"

grep -q 'ManualVideoValidateResolutionStringsWithMax' "$settings_vc"
grep -q 'ManualVideoResolutionValidationMessageForMaxDimension' "$settings_vc"
grep -q 'ManualVideoResolutionPromptMessageForMaxDimension' "$settings_vc"
grep -q '__weak UIAlertController \*weakAlert = alertController;' "$settings_vc"
grep -q 'UIAlertController \*strongAlert = weakAlert;' "$settings_vc"
grep -q 'settings.custom_res.retry' "$settings_vc"

# 4. Verify saved custom resolutions [64, 254] are not clamped to 256.
python3 - "$settings_vc" "$main_vc" "$stream_vc" <<'PY'
import pathlib, re, sys

for path in sys.argv[1:3]:
    text = pathlib.Path(path).read_text()
    assert "ManualVideoNormalizeResolution(savedWidth" in text or "ManualVideoNormalizeResolution(_streamConfig.width" in text
    assert "kManualVideoMinDimension" in text, f"Missing kManualVideoMinDimension in {path}"
    for m in re.finditer(r"ManualVideoNormalizeResolution\([^;]+;", text):
        call = m.group(0)
        if "savedWidth" in call or "_streamConfig.width" in call:
            assert "kManualVideoMinDimension" in call, f"Stale minDimension in {path}: {call}"

stream_text = pathlib.Path(sys.argv[3]).read_text()
idx = stream_text.index("- (void)applyCustomResolutionWidth:")
body = stream_text[idx:idx + 1400]
assert "saveVideoWidth:" not in body, "applyCustomResolutionWidth must not silently write CoreData when unavailable"
PY

# 5. Run ManualVideoProtocolCheck (includes CheckCustomResolutionValidation).
bash "$ios_root/BuildScripts/check-manual-video.sh"

echo "Popover custom resolution checks passed."
