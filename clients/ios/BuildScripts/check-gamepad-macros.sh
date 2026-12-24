#!/bin/bash
set -euo pipefail

ios_root="$(cd "$(dirname "$0")/.." && pwd)"
tmp_dir="$(mktemp -d "${TMPDIR:-/tmp}/gamepad-macro-check.XXXXXX")"
trap 'rm -rf "$tmp_dir"' EXIT

xcrun --sdk macosx clang -fobjc-arc -Wall -Wextra -Werror \
    -framework Foundation -framework CoreGraphics -framework CoreText \
    -I "$ios_root/Limelight/Input" \
    -I "$ios_root/Limelight/ViewControllers" \
    "$ios_root/Tests/GamepadMacroCheck.m" \
    "$ios_root/Limelight/Input/VirtualGamepadLayout.m" \
    "$ios_root/Limelight/Input/SLVirtualGamepadMacroEngine.m" \
    "$ios_root/Limelight/Input/SLVirtualGamepadArt.m" \
    "$ios_root/Limelight/ViewControllers/SLStreamRadialMenuView.m" \
    "$ios_root/Limelight/ViewControllers/SLGravityOrientationMonitor.m" \
    -o "$tmp_dir/check-gamepad-macros"

"$tmp_dir/check-gamepad-macros"
