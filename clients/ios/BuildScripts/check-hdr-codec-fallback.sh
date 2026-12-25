#!/bin/bash
set -euo pipefail

ios_root="$(cd "$(dirname "$0")/.." && pwd)"
tmp_dir="$(mktemp -d "${TMPDIR:-/tmp}/hdr-codec-fallback-check.XXXXXX")"
trap 'rm -rf "$tmp_dir"' EXIT

xcrun --sdk macosx clang -fobjc-arc -framework Foundation \
    -Wall -Wextra -Werror \
    -I "$ios_root/Limelight/Stream" \
    "$ios_root/Tests/HdrCodecFallbackCheck.m" \
    -o "$tmp_dir/check-hdr-codec-fallback"

"$tmp_dir/check-hdr-codec-fallback"
