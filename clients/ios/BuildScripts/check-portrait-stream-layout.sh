#!/bin/bash
set -euo pipefail

ios_root="$(cd "$(dirname "$0")/.." && pwd)"
tmp_dir="$(mktemp -d "${TMPDIR:-/tmp}/portrait-stream-layout-check.XXXXXX")"
trap 'rm -rf "$tmp_dir"' EXIT

xcrun --sdk macosx clang -fobjc-arc -Wall -Wextra -Werror \
    -framework Foundation -framework CoreGraphics \
    -I "$ios_root/Limelight/Stream" \
    "$ios_root/Tests/PortraitStreamLayoutCheck.m" \
    "$ios_root/Limelight/Stream/SLStreamLayoutGeometry.m" \
    -o "$tmp_dir/check-portrait-stream-layout"

"$tmp_dir/check-portrait-stream-layout" "$ios_root"
