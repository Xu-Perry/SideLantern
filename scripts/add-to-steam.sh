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

require_arg() {
  local opt="$1"
  local remaining="$2"
  if (( remaining < 2 )); then
    echo "Error: Option '${opt}' requires a value." >&2
    usage >&2
    exit 1
  fi
}

while [[ $# -gt 0 ]]; do
  case "$1" in
    --appimage) require_arg "$1" "$#"; APPIMAGE_SRC="$2"; shift 2 ;;
    --icon) require_arg "$1" "$#"; ICON_SRC="$2"; shift 2 ;;
    --register-steam) REGISTER_STEAM=1; shift ;;
    --steam-userdata-dir) require_arg "$1" "$#"; STEAM_USERDATA_DIR="$2"; shift 2 ;;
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

is_steam_running() {
  if command -v pgrep >/dev/null 2>&1; then
    if pgrep -x steam >/dev/null 2>&1 || pgrep -f '[s]teamwebhelper' >/dev/null 2>&1; then
      return 0
    fi
  else
    # Fallback when pgrep is unavailable: check steam.pid and /proc/*/comm.
    local pid_file="${HOME}/.steam/steam.pid"
    if [[ -f "${pid_file}" ]]; then
      local spid
      spid="$(tr -d '[:space:]' < "${pid_file}" 2>/dev/null || true)"
      if [[ "${spid}" =~ ^[0-9]+$ ]] && kill -0 "${spid}" 2>/dev/null; then
        return 0
      fi
    fi
    if [[ -d /proc ]]; then
      local comm_file comm
      for comm_file in /proc/[0-9]*/comm; do
        [[ ! -r "${comm_file}" ]] && continue
        comm="$(<"${comm_file}")"
        if [[ "${comm}" == "steam" || "${comm}" == "steamwebhelper" ]]; then
          return 0
        fi
      done
    fi
  fi
  return 1
}

register_steam_shortcut() {
  if is_steam_running; then
    echo "Error / 错误: Steam appears to be running." >&2
    echo "Please fully exit Steam before using --register-steam to avoid corrupting shortcuts.vdf." >&2
    echo "请先完全退出 Steam 后再运行 --register-steam，以免损坏 shortcuts.vdf。" >&2
    exit 1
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
    local backup_stamp
    backup_stamp="$(date +%Y%m%d-%H%M%S)"
    mkdir -p "${config_dir}"

    python3 - "${vdf_path}" "${INSTALL_PATH}" "${ICON_DEST}" "${backup_stamp}" <<'PY'
import os
import shutil
import struct
import sys
import tempfile
import zlib

vdf_path, exe_path, icon_path, backup_stamp = sys.argv[1], sys.argv[2], sys.argv[3], sys.argv[4]
exe_bytes = os.fsencode(exe_path)
quoted_exe = b'"' + exe_bytes + b'"'
start_dir = b'"' + os.fsencode(os.path.dirname(exe_path)) + b'"'
icon_bytes = os.fsencode(icon_path) if os.path.exists(icon_path) else b""
app_name = b"SideLantern"

def read_cstring(buf, pos):
    end = buf.find(b"\x00", pos)
    if end == -1:
        raise ValueError("Unterminated VDF string")
    return buf[pos:end], end + 1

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
        parts.extend(k + b"\x00")
        if t == 0x00:
            parts.extend(encode_entry(v))
        elif t == 0x01:
            parts.extend(v + b"\x00")
        elif t == 0x02:
            parts.extend(struct.pack("<i", int(v)))
    parts.append(0x08)
    return bytes(parts)

root = {}
if os.path.exists(vdf_path) and os.path.getsize(vdf_path) > 0:
    with open(vdf_path, "rb") as f:
        raw = f.read()
    root, pos = parse_map(raw, 0)
    if pos != len(raw):
        raise ValueError(f"Unexpected trailing bytes in {vdf_path}: parsed {pos}/{len(raw)} bytes")

if b"shortcuts" in root:
    if root[b"shortcuts"][0] != 0x00:
        raise ValueError(f"Invalid shortcuts node type in {vdf_path}: 0x{root[b'shortcuts'][0]:02x}")
    shortcuts = root[b"shortcuts"][1]
else:
    shortcuts = {}

quoted_lower = quoted_exe.lower()
exe_lower = exe_bytes.lower()
for _, (t, entry) in shortcuts.items():
    if t != 0x00:
        continue
    existing_exe = b""
    if b"Exe" in entry and entry[b"Exe"][0] == 0x01:
        existing_exe = entry[b"Exe"][1]
    elif b"exe" in entry and entry[b"exe"][0] == 0x01:
        existing_exe = entry[b"exe"][1]
    existing_lower = existing_exe.lower()
    if existing_lower == quoted_lower or existing_lower == exe_lower:
        print(f"Already registered in {vdf_path}; skipping.")
        sys.exit(0)

next_idx = 0
for k in shortcuts.keys():
    if k.isdigit():
        next_idx = max(next_idx, int(k) + 1)

# Deterministic non-Steam AppID compatible with Steam's CRC32 formula.
appid_u32 = zlib.crc32(quoted_exe + app_name) | 0x80000000
appid_i32 = struct.unpack("<i", struct.pack("<I", appid_u32))[0]

shortcuts[str(next_idx).encode("ascii")] = (0x00, {
    b"appid": (0x02, appid_i32),
    b"AppName": (0x01, app_name),
    b"Exe": (0x01, quoted_exe),
    b"StartDir": (0x01, start_dir),
    b"icon": (0x01, icon_bytes),
    b"ShortcutPath": (0x01, b""),
    b"LaunchOptions": (0x01, b""),
    b"IsHidden": (0x02, 0),
    b"AllowDesktopConfig": (0x02, 1),
    b"AllowOverlay": (0x02, 1),
    b"OpenVR": (0x02, 0),
    b"Devkit": (0x02, 0),
    b"DevkitGameID": (0x01, b""),
    b"DevkitOverrideAppID": (0x02, 0),
    b"LastPlayTime": (0x02, 0),
    b"FlatpakAppID": (0x01, b""),
    b"tags": (0x00, {}),
})

# Preserve all other top-level keys in root alongside shortcuts.
root[b"shortcuts"] = (0x00, shortcuts)
payload = encode_entry(root)

if os.path.exists(vdf_path):
    backup_path = f"{vdf_path}.bak.{backup_stamp}"
    shutil.copy2(vdf_path, backup_path)
    print(f"Backed up / 已备份: {backup_path}")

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
