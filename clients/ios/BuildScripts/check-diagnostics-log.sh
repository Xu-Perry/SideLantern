#!/bin/bash
set -euo pipefail

ios_root="$(cd "$(dirname "$0")/.." && pwd)"
tmp_dir="$(mktemp -d "${TMPDIR:-/tmp}/diagnostics-log-check.XXXXXX")"
trap 'rm -rf "$tmp_dir"' EXIT

xcrun --sdk macosx clang -fobjc-arc -framework Foundation \
    -I "$ios_root/Limelight/Network" \
    -I "$ios_root/Limelight/Utility" \
    "$ios_root/Tests/DiagnosticsLogMeshSummaryCheck.m" \
    "$ios_root/Limelight/Utility/SLDiagnosticsLog.m" \
    "$ios_root/Limelight/Utility/SLLanguageManager.m" \
    "$ios_root/Limelight/Utility/Logger.m" \
    "$ios_root/Limelight/Network/SLMeshProvider.m" \
    "$ios_root/Limelight/Network/TailscaleState.m" \
    "$ios_root/Limelight/Network/SLEasyTierState.m" \
    -o "$tmp_dir/check-diagnostics-log"

"$tmp_dir/check-diagnostics-log"
