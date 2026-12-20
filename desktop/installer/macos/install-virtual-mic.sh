#!/usr/bin/env bash
set -euo pipefail

HAL_DIR="/Library/Audio/Plug-Ins/HAL"
DRIVER_NAME="SideLanternMic.driver"
SCRIPT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"

if [[ -n "${1:-}" ]]; then
  DRIVER_SRC="$1"
elif [[ -d "$SCRIPT_DIR/../../dist/macos/SideLantern.app/Contents/Resources/drivers/$DRIVER_NAME" ]]; then
  DRIVER_SRC="$SCRIPT_DIR/../../dist/macos/SideLantern.app/Contents/Resources/drivers/$DRIVER_NAME"
elif [[ -d "$SCRIPT_DIR/../../../cmake-build-sidelantern/$DRIVER_NAME" ]]; then
  DRIVER_SRC="$SCRIPT_DIR/../../../cmake-build-sidelantern/$DRIVER_NAME"
else
  echo "Usage: $0 <path-to-SideLanternMic.driver>" >&2
  exit 1
fi

[[ -d "$DRIVER_SRC" && -f "$DRIVER_SRC/Contents/MacOS/SideLanternMic" && -f "$DRIVER_SRC/Contents/Info.plist" ]] || {
  echo "Driver bundle incomplete or not found: $DRIVER_SRC" >&2
  exit 1
}

DEST="$HAL_DIR/$DRIVER_NAME"
sudo mkdir -p "$HAL_DIR"
sudo rm -rf "$DEST"
sudo ditto "$DRIVER_SRC" "$DEST"
sudo chown -R root:wheel "$DEST"
sudo chmod -R a+rX,go-w "$DEST"
sudo launchctl kickstart -kp system/com.apple.audio.coreaudiod

echo "Installed $DRIVER_NAME to $DEST and restarted coreaudiod."
