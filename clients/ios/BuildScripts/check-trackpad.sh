#!/bin/bash
set -euo pipefail

ios_root="$(cd "$(dirname "$0")/.." && pwd)"
tmp_dir="$(mktemp -d "${TMPDIR:-/tmp}/trackpad-check.XXXXXX")"
trap 'rm -rf "$tmp_dir"' EXIT

xcrun --sdk macosx clang -fobjc-arc -Wall -Wextra -Werror \
    -framework Foundation -framework CoreGraphics \
    -I "$ios_root/Limelight/Input" \
    "$ios_root/Tests/TrackpadEngineCheck.m" \
    "$ios_root/Limelight/Input/SLTrackpadEngine.m" \
    -o "$tmp_dir/check-trackpad"

"$tmp_dir/check-trackpad"
