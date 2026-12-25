#!/bin/bash
set -euo pipefail

ios_root="$(cd "$(dirname "$0")/.." && pwd)"
tmp_dir="$(mktemp -d "${TMPDIR:-/tmp}/update-checker-check.XXXXXX")"
trap 'rm -rf "$tmp_dir"' EXIT

xcrun --sdk macosx clang -fobjc-arc -framework Foundation \
    -Wall -Wextra -Werror \
    -I "$ios_root/Limelight/Utility" \
    "$ios_root/Tests/UpdateCheckerCheck.m" \
    "$ios_root/Limelight/Utility/SLUpdateChecker.m" \
    -o "$tmp_dir/check-update-checker"

"$tmp_dir/check-update-checker" "$ios_root"
