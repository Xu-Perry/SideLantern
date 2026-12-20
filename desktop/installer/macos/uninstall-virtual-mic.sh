#!/usr/bin/env bash
set -euo pipefail

DEST="/Library/Audio/Plug-Ins/HAL/SideLanternMic.driver"

if [[ -d "$DEST" ]]; then
  sudo rm -rf "$DEST"
  sudo launchctl kickstart -kp system/com.apple.audio.coreaudiod
  echo "Removed $DEST and restarted coreaudiod."
else
  echo "$DEST is not installed."
fi
