#!/bin/bash
set -euo pipefail

ios_root="$(cd "$(dirname "$0")/.." && pwd)"
tmp_dir="$(mktemp -d "${TMPDIR:-/tmp}/stream-loading-beacon-check.XXXXXX")"
trap 'rm -rf "$tmp_dir"' EXIT

xcrun --sdk macosx clang -fobjc-arc -framework Foundation -framework CoreGraphics \
    -I "$ios_root/Limelight/ViewControllers" \
    "$ios_root/Tests/StreamLoadingBeaconCheck.m" \
    "$ios_root/Limelight/ViewControllers/SLStreamLoadingOverlayView.m" \
    -o "$tmp_dir/check-stream-loading"

"$tmp_dir/check-stream-loading" "$ios_root"
