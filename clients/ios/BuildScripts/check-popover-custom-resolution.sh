#!/bin/bash
set -euo pipefail

ios_root="$(cd "$(dirname "$0")/.." && pwd)"
en_strings="$ios_root/Limelight/en.lproj/StreamTarget.strings"
zh_strings="$ios_root/Limelight/zh-Hans.lproj/StreamTarget.strings"
popover_h="$ios_root/Limelight/ViewControllers/SLStreamPopoverCardView.h"
popover_m="$ios_root/Limelight/ViewControllers/SLStreamPopoverCardView.m"
stream_vc="$ios_root/Limelight/ViewControllers/StreamFrameViewController.m"
settings_vc="$ios_root/Limelight/ViewControllers/SettingsViewController.m"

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
PY

# 2. Verify popover custom resolution wiring and tvOS guards.
grep -q '#if !TARGET_OS_TV' "$popover_h"
grep -q '#if !TARGET_OS_TV' "$popover_m"
grep -q 'onCustomResolutionRequested' "$popover_h"
grep -q 'display-card-resolution-custom' "$popover_m"
grep -q '480p (854 × 480)' "$popover_m"
grep -q '1440p (2560 × 1440)' "$popover_m"
grep -q 'handleCustomResolutionActionTapped' "$popover_m"

# 3. Verify StreamFrameViewController and SettingsViewController share validation & number pad input.
grep -q 'card.onCustomResolutionRequested' "$stream_vc"
grep -q 'presentCustomResolutionAlertWithWidth:' "$stream_vc"
grep -q 'ManualVideoValidateResolutionStrings' "$stream_vc"
grep -q 'UIKeyboardTypeNumberPad' "$stream_vc"
grep -q 'ManualVideoValidateResolutionStrings' "$settings_vc"
grep -q 'settings.custom_res.retry' "$settings_vc"

# 4. Run ManualVideoProtocolCheck (includes CheckCustomResolutionValidation).
bash "$ios_root/BuildScripts/check-manual-video.sh"

echo "Popover custom resolution checks passed."
