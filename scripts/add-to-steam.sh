#!/usr/bin/env bash
set -euo pipefail

# Install SideLantern AppImage on SteamOS / Linux Desktop and optionally register
# it as a Non-Steam shortcut in Steam's shortcuts.vdf.
#
# Usage:
#   ./add-to-steam.sh [--appimage <path>] [--register-steam] [--steam-userdata-dir <dir>]

SCRIPT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
APPIMAGE_SRC=""
ICON_SRC=""
REGISTER_STEAM=0
STEAM_USERDATA_DIR=""

usage() {
  cat <<'EOF'
Usage: add-to-steam.sh [options]

Options:
  --appimage <path>             Path to SideLantern-*.AppImage (auto-detected if omitted)
  --icon <path>                 Optional PNG icon fallback path
  --register-steam              Append Non-Steam shortcut to shortcuts.vdf (requires Steam closed)
  --steam-userdata-dir <dir>    Override Steam userdata directory (advanced / testing)
  -h, --help                    Show this help message
EOF
}

while [[ $# -gt 0 ]]; do
  case "$1" in
    --appimage) APPIMAGE_SRC="$2"; shift 2 ;;
    --icon) ICON_SRC="$2"; shift 2 ;;
    --register-steam) REGISTER_STEAM=1; shift ;;
    --steam-userdata-dir) STEAM_USERDATA_DIR="$2"; shift 2 ;;
    -h|--help) usage; exit 0 ;;
    *)
      echo "Error: Unknown option '$1'" >&2
      usage >&2
      exit 1
      ;;
  esac
done

# Auto-detect downloaded SideLantern-*.AppImage.
if [[ -z "${APPIMAGE_SRC}" ]]; then
  for search_dir in "${PWD}" "${SCRIPT_DIR}" "${HOME}/Downloads"; do
    [[ ! -d "${search_dir}" ]] && continue
    candidate="$(find "${search_dir}" -maxdepth 1 -type f -name 'SideLantern-*.AppImage' | sort -V | tail -n 1 || true)"
    if [[ -n "${candidate}" ]]; then
      APPIMAGE_SRC="${candidate}"
      break
    fi
  done
fi

if [[ -z "${APPIMAGE_SRC}" || ! -f "${APPIMAGE_SRC}" ]]; then
  echo "Error / 错误: Could not find SideLantern-*.AppImage. Pass --appimage <path>." >&2
  exit 1
fi

if [[ -L "${APPIMAGE_SRC}" ]]; then
  echo "Error / 错误: Refusing symlink AppImage source: ${APPIMAGE_SRC}" >&2
  exit 1
fi

INSTALL_DIR="${HOME}/Applications"
INSTALL_PATH="${INSTALL_DIR}/SideLantern.AppImage"
ICON_DIR="${HOME}/.local/share/icons/hicolor/512x512/apps"
ICON_DEST="${ICON_DIR}/sidelantern.png"
DESKTOP_DIR="${HOME}/.local/share/applications"
DESKTOP_PATH="${DESKTOP_DIR}/sidelantern.desktop"

mkdir -p "${INSTALL_DIR}" "${ICON_DIR}" "${DESKTOP_DIR}"

src_real="$(readlink -f "${APPIMAGE_SRC}")"
dst_real="$(readlink -f "${INSTALL_PATH}" 2>/dev/null || echo "${INSTALL_PATH}")"
if [[ "${src_real}" != "${dst_real}" ]]; then
  cp -f "${APPIMAGE_SRC}" "${INSTALL_PATH}.tmp"
  chmod 0755 "${INSTALL_PATH}.tmp"
  mv -f "${INSTALL_PATH}.tmp" "${INSTALL_PATH}"
else
  chmod 0755 "${INSTALL_PATH}"
fi
echo "Installed / 已安装: ${INSTALL_PATH}"

# Install icon (extract from AppImage when possible, otherwise use --icon fallback).
icon_installed=0
if tmp_extract="$(mktemp -d -t sidelantern-icon.XXXXXX)"; then
  if (
    cd "${tmp_extract}"
    "${INSTALL_PATH}" --appimage-extract sidelantern.png >/dev/null 2>&1
  ) && [[ -f "${tmp_extract}/squashfs-root/sidelantern.png" ]]; then
    install -m 0644 "${tmp_extract}/squashfs-root/sidelantern.png" "${ICON_DEST}"
    icon_installed=1
  fi
  rm -rf "${tmp_extract}"
fi
if [[ "${icon_installed}" -eq 0 && -n "${ICON_SRC}" && -f "${ICON_SRC}" ]]; then
  install -m 0644 "${ICON_SRC}" "${ICON_DEST}"
  icon_installed=1
elif [[ "${icon_installed}" -eq 0 && -f "${SCRIPT_DIR}/../desktop/assets/app-icon.png" ]]; then
  install -m 0644 "${SCRIPT_DIR}/../desktop/assets/app-icon.png" "${ICON_DEST}"
  icon_installed=1
fi

cat > "${DESKTOP_PATH}" <<EOF
[Desktop Entry]
Type=Application
Name=SideLantern
Comment=Low-latency game streaming client for Linux and SteamOS
Exec="${INSTALL_PATH}" %U
Icon=sidelantern
Categories=Game;Network;
Terminal=false
StartupWMClass=side-lantern
EOF
chmod 0644 "${DESKTOP_PATH}"
echo "Wrote desktop entry / 已写入桌面入口: ${DESKTOP_PATH}"

register_steam_shortcut() {
  if command -v pgrep >/dev/null 2>&1; then
    if pgrep -x steam >/dev/null 2>&1 || pgrep -f '[s]teamwebhelper' >/dev/null 2>&1; then
      echo "Error / 错误: Steam appears to be running." >&2
      echo "Please fully exit Steam before using --register-steam to avoid corrupting shortcuts.vdf." >&2
      echo "请先完全退出 Steam 后再运行 --register-steam，以免损坏 shortcuts.vdf。" >&2
      exit 1
    fi
  fi

  local userdata_root="${STEAM_USERDATA_DIR}"
  if [[ -z "${userdata_root}" ]]; then
    for cand in "${HOME}/.local/share/Steam/userdata" "${HOME}/.steam/steam/userdata"; do
      if [[ -d "${cand}" ]]; then
        userdata_root="${cand}"
        break
      fi
    done
  fi

  if [[ -z "${userdata_root}" || ! -d "${userdata_root}" ]]; then
    echo "Error / 错误: Steam userdata directory not found." >&2
    echo "You can add SideLantern manually via Desktop Mode: right-click SideLantern -> Add to Steam." >&2
    exit 1
  fi

  if ! command -v python3 >/dev/null 2>&1; then
    echo "Error / 错误: python3 is required for --register-steam." >&2
    exit 1
  fi

  local found_user=0
  local user_dir
  for user_dir in "${userdata_root}"/*; do
    [[ ! -d "${user_dir}" ]] && continue
    local user_id
    user_id="$(basename "${user_dir}")"
    [[ ! "${user_id}" =~ ^[0-9]+$ || "${user_id}" == "0" ]] && continue
    found_user=1

    local config_dir="${user_dir}/config"
    local vdf_path="${config_dir}/shortcuts.vdf"
    mkdir -p "${config_dir}"

    if [[ -f "${vdf_path}" ]]; then
      local backup_path="${vdf_path}.bak.$(date +%Y%m%d-%H%M%S)"
      cp -p "${vdf_path}" "${backup_path}"
      echo "Backed up / 已备份: ${backup_path}"
    fi

    python3 - "${vdf_path}" "${INSTALL_PATH}" "${ICON_DEST}" <<'PY'
import os
import struct
import sys
import tempfile
import zlib

vdf_path, exe_path, icon_path = sys.argv[1], sys.argv[2], sys.argv[3]
quoted_exe = f'"{exe_path}"'
start_dir = f'"{os.path.dirname(exe_path)}"'
app_name = "SideLantern"

def read_cstring(buf, pos):
    end = buf.find(b"\x00", pos)
    if end == -1:
        raise ValueError("Unterminated VDF string")
    return buf[pos:end].decode("utf-8", errors="replace"), end + 1

def parse_map(buf, pos):
    out = {}
    while pos < len(buf):
        t = buf[pos]
        pos += 1
        if t == 0x08:
            return out, pos
        key, pos = read_cstring(buf, pos)
        if t == 0x00:
            val, pos = parse_map(buf, pos)
        elif t == 0x01:
            val, pos = read_cstring(buf, pos)
        elif t == 0x02:
            if pos + 4 > len(buf):
                raise ValueError("Truncated VDF int32")
            val = struct.unpack_from("<i", buf, pos)[0]
            pos += 4
        else:
            raise ValueError(f"Unsupported VDF type byte: 0x{t:02x}")
        out[key] = (t, val)
    raise ValueError("Unexpected EOF while parsing VDF map")

def encode_entry(obj):
    parts = bytearray()
    for k, (t, v) in obj.items():
        parts.append(t)
        parts.extend(k.encode("utf-8") + b"\x00")
        if t == 0x00:
            parts.extend(encode_entry(v))
        elif t == 0x01:
            parts.extend(str(v).encode("utf-8") + b"\x00")
        elif t == 0x02:
            parts.extend(struct.pack("<i", int(v)))
    parts.append(0x08)
    return bytes(parts)

shortcuts = {}
if os.path.exists(vdf_path) and os.path.getsize(vdf_path) > 0:
    raw = open(vdf_path, "rb").read()
    root, _ = parse_map(raw, 0)
    if "shortcuts" in root and root["shortcuts"][0] == 0x00:
        shortcuts = root["shortcuts"][1]

for _, (t, entry) in shortcuts.items():
    if t != 0x00:
        continue
    existing_exe = entry.get("Exe", (0x01, ""))[1]
    if existing_exe == quoted_exe or existing_exe == exe_path:
        print(f"Already registered in {vdf_path}; skipping.")
        sys.exit(0)

next_idx = 0
for k in shortcuts.keys():
    if k.isdigit():
        next_idx = max(next_idx, int(k) + 1)

# Deterministic non-Steam AppID compatible with Steam's CRC32 formula.
appid_u32 = zlib.crc32((quoted_exe + app_name).encode("utf-8")) | 0x80000000
appid_i32 = struct.unpack("<i", struct.pack("<I", appid_u32))[0]

shortcuts[str(next_idx)] = (0x00, {
    "appid": (0x02, appid_i32),
    "AppName": (0x01, app_name),
    "Exe": (0x01, quoted_exe),
    "StartDir": (0x01, start_dir),
    "icon": (0x01, icon_path if os.path.exists(icon_path) else ""),
    "ShortcutPath": (0x01, ""),
    "LaunchOptions": (0x01, ""),
    "IsHidden": (0x02, 0),
    "AllowDesktopConfig": (0x02, 1),
    "AllowOverlay": (0x02, 1),
    "OpenVR": (0x02, 0),
    "Devkit": (0x02, 0),
    "DevkitGameID": (0x01, ""),
    "DevkitOverrideAppID": (0x02, 0),
    "LastPlayTime": (0x02, 0),
    "FlatpakAppID": (0x01, ""),
    "tags": (0x00, {}),
})

payload = encode_entry({"shortcuts": (0x00, shortcuts)})
dir_name = os.path.dirname(vdf_path)
fd, tmp_path = tempfile.mkstemp(prefix=".shortcuts.vdf.", dir=dir_name)
try:
    with os.fdopen(fd, "wb") as f:
        f.write(payload)
    os.replace(tmp_path, vdf_path)
except Exception:
    if os.path.exists(tmp_path):
        os.unlink(tmp_path)
    raise

print(f"Registered SideLantern shortcut #{next_idx} in {vdf_path}")
PY
  done

  if [[ "${found_user}" -eq 0 ]]; then
    echo "Error / 错误: No numeric Steam user directories found under ${userdata_root}." >&2
    exit 1
  fi
}

if [[ "${REGISTER_STEAM}" -eq 1 ]]; then
  register_steam_shortcut
fi

cat <<EOF

Done! / 安装完成！

SteamOS Desktop Mode / 桌面模式:
  - Open Application Launcher -> Games -> SideLantern
  - Right-click "SideLantern" -> "Add to Steam" (添加到 Steam)

SteamOS Gaming Mode / 游戏模式:
  - Launch SideLantern from Library -> Non-Steam (库 -> 非 Steam 游戏)
  - Optional: pass --register-steam while Steam is completely closed to update shortcuts.vdf automatically.
EOF
