#!/bin/bash
set -euo pipefail
if [ "$#" -ne 2 ]; then
    echo "Usage: $0 /path/to/Debug-iphonesimulator/SideLantern.app simulator-udid" >&2
    exit 2
fi
osc_check_root="$(cd "$(dirname "$0")/.." && pwd)"
osc_check_dir="$(mktemp -d "${TMPDIR:-/tmp}/osc-default-check.XXXXXX")"
trap 'rm -rf "$osc_check_dir"' EXIT
osc_check_sdk="$(xcrun --sdk iphonesimulator --show-sdk-path)"
osc_check_bundle="$(/usr/libexec/PlistBuddy -c 'Print CFBundleIdentifier' "$1/Info.plist")"
xcrun --sdk iphonesimulator clang -fobjc-arc -dynamiclib -arch arm64 -isysroot "$osc_check_sdk" \
    -mios-simulator-version-min=15.0 -framework Foundation -framework UIKit -framework CoreGraphics \
    "$osc_check_root/Tests/OSCDefaultRuntimeCheck.m" -o "$osc_check_dir/check.dylib"
# Uninstall first so the check always exercises a truly fresh install.
xcrun simctl uninstall "$2" "$osc_check_bundle" >/dev/null 2>&1 || true
xcrun simctl install "$2" "$1"
SIMCTL_CHILD_DYLD_INSERT_LIBRARIES="$osc_check_dir/check.dylib" \
    xcrun simctl launch --console --terminate-running-process "$2" "$osc_check_bundle" --sidelantern-stream-preview \
    | tee "$osc_check_dir/output.log"
rg -q 'OSC default runtime checks passed:' "$osc_check_dir/output.log"
