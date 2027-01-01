#!/bin/bash
set -euo pipefail

ios_root="$(cd "$(dirname "$0")/.." && pwd)"
tmp_dir="$(mktemp -d "${TMPDIR:-/tmp}/haptic-context-check.XXXXXX")"
trap 'rm -rf "$tmp_dir"' EXIT

mkdir -p "$tmp_dir/stubs"
cat > "$tmp_dir/stubs/TestPrefix.h" << 'EOF'
#import <Foundation/Foundation.h>
#import "Logger.h"
EOF
cat > "$tmp_dir/stubs/TestLogger.m" << 'EOF'
#import "Logger.h"
void Log(LogLevel level, NSString* fmt, ...) {
    (void)level;
    (void)fmt;
}
EOF

xcrun --sdk macosx clang -fobjc-arc -fmodules -Wall -Wextra -Werror \
    -framework Foundation -framework CoreHaptics -framework GameController \
    -include "$tmp_dir/stubs/TestPrefix.h" \
    -I "$ios_root/Limelight/Input" \
    -I "$ios_root/Limelight/Utility" \
    "$ios_root/Tests/HapticContextCheck.m" \
    "$ios_root/Limelight/Input/HapticContext.m" \
    "$tmp_dir/stubs/TestLogger.m" \
    -o "$tmp_dir/check-haptic-context"

"$tmp_dir/check-haptic-context"
