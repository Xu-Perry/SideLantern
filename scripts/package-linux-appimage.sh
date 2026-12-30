#!/usr/bin/env bash
set -euo pipefail

# Assemble a portable SteamOS / Linux x86_64 AppImage for SideLantern.
#
# Exact $APPDIR layout matches desktop/src-tauri/src/platform_linux.rs:
#   usr/bin/side-lantern
#   usr/lib/SideLantern/player/sidelantern-player
#   usr/lib/SideLantern/engine/side-lantern-tsnet
#   usr/lib/SideLantern/engine/side-lantern-easytier
#
# Host-ABI libraries (glibc, libstdc++, EGL/GLES2/GL, Vulkan, DRM, VA-API,
# PipeWire, Wayland, Mesa DRI drivers, GTK/WebKitGTK) are strictly excluded so
# SteamOS/host GPU drivers load cleanly at runtime.

SCRIPT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
REPO_ROOT="$(cd "${SCRIPT_DIR}/.." && pwd)"

TAURI_BIN=""
PLAYER_BIN=""
TSNET_BIN=""
EASYTIER_BIN=""
VERSION=""
ICON_PATH="${REPO_ROOT}/desktop/assets/app-icon.png"
SDL3_LIB_DIR=""
OUTPUT_DIR=""
APPIMAGETOOL=""
WORK_DIR=""
SKIP_PACK=0

APPIMAGETOOL_URL="https://github.com/AppImage/appimagetool/releases/download/continuous/appimagetool-x86_64.AppImage"

usage() {
  cat <<'EOF'
Usage: scripts/package-linux-appimage.sh [options]

Required:
  --tauri-bin <path>       Path to release `side-lantern` binary
  --player-bin <path>      Path to release `sidelantern-player` binary
  --tsnet-bin <path>       Path to release `side-lantern-tsnet` binary
  --easytier-bin <path>    Path to release `side-lantern-easytier` binary
  --version <version>      Package version (e.g. 0.0.6-rc.6)
  --output-dir <dir>       Output directory for AppImage and SHA256SUMS-linux.txt

Optional:
  --icon <path>            PNG icon path (default: desktop/assets/app-icon.png)
  --sdl3-lib-dir <dir>     Directory containing libSDL3.so* built from source
  --appimagetool <path>    Path to pre-downloaded appimagetool binary
  --work-dir <dir>         Staging directory (default: temporary directory cleaned on exit)
  --skip-pack              Stage and verify $APPDIR only (do not run appimagetool)
  -h, --help               Show this help message
EOF
}

while [[ $# -gt 0 ]]; do
  case "$1" in
    --tauri-bin) TAURI_BIN="$2"; shift 2 ;;
    --player-bin) PLAYER_BIN="$2"; shift 2 ;;
    --tsnet-bin) TSNET_BIN="$2"; shift 2 ;;
    --easytier-bin) EASYTIER_BIN="$2"; shift 2 ;;
    --version) VERSION="$2"; shift 2 ;;
    --icon) ICON_PATH="$2"; shift 2 ;;
    --sdl3-lib-dir) SDL3_LIB_DIR="$2"; shift 2 ;;
    --output-dir) OUTPUT_DIR="$2"; shift 2 ;;
    --appimagetool) APPIMAGETOOL="$2"; shift 2 ;;
    --work-dir) WORK_DIR="$2"; shift 2 ;;
    --skip-pack) SKIP_PACK=1; shift ;;
    -h|--help) usage; exit 0 ;;
    *)
      echo "Error: Unknown option '$1'" >&2
      usage >&2
      exit 1
      ;;
  esac
done

for req in TAURI_BIN PLAYER_BIN TSNET_BIN EASYTIER_BIN VERSION OUTPUT_DIR; do
  if [[ -z "${!req}" ]]; then
    echo "Error: Missing required argument for ${req}." >&2
    usage >&2
    exit 1
  fi
done

for bin in "${TAURI_BIN}" "${PLAYER_BIN}" "${TSNET_BIN}" "${EASYTIER_BIN}"; do
  if [[ ! -f "${bin}" || ! -s "${bin}" ]]; then
    echo "Error: Required binary missing or empty: ${bin}" >&2
    exit 1
  fi
done

if [[ ! -f "${ICON_PATH}" ]]; then
  echo "Error: Icon file not found: ${ICON_PATH}" >&2
  exit 1
fi

CLEANUP_WORK_DIR=0
if [[ -z "${WORK_DIR}" ]]; then
  WORK_DIR="$(mktemp -d -t sidelantern-appimage.XXXXXX)"
  CLEANUP_WORK_DIR=1
fi
mkdir -p "${WORK_DIR}" "${OUTPUT_DIR}"
WORK_DIR="$(cd "${WORK_DIR}" && pwd)"
OUTPUT_DIR="$(cd "${OUTPUT_DIR}" && pwd)"

cleanup() {
  if [[ "${CLEANUP_WORK_DIR}" -eq 1 && -d "${WORK_DIR}" ]]; then
    rm -rf "${WORK_DIR}"
  fi
}
trap cleanup EXIT

APPDIR="${WORK_DIR}/SideLantern.AppDir"
rm -rf "${APPDIR}"

# Exact layout resolved by desktop/src-tauri/src/platform_linux.rs:
#   $APPDIR/usr/bin/side-lantern
#   $APPDIR/usr/lib/SideLantern/player/sidelantern-player
#   $APPDIR/usr/lib/SideLantern/engine/side-lantern-tsnet
#   $APPDIR/usr/lib/SideLantern/engine/side-lantern-easytier
mkdir -p \
  "${APPDIR}/usr/bin" \
  "${APPDIR}/usr/lib/SideLantern/player" \
  "${APPDIR}/usr/lib/SideLantern/engine" \
  "${APPDIR}/usr/share/applications" \
  "${APPDIR}/usr/share/icons/hicolor/512x512/apps"

install -m 0755 "${TAURI_BIN}" "${APPDIR}/usr/bin/side-lantern"
install -m 0755 "${PLAYER_BIN}" "${APPDIR}/usr/lib/SideLantern/player/sidelantern-player"
install -m 0755 "${TSNET_BIN}" "${APPDIR}/usr/lib/SideLantern/engine/side-lantern-tsnet"
install -m 0755 "${EASYTIER_BIN}" "${APPDIR}/usr/lib/SideLantern/engine/side-lantern-easytier"

install -m 0644 "${ICON_PATH}" "${APPDIR}/usr/share/icons/hicolor/512x512/apps/sidelantern.png"
install -m 0644 "${ICON_PATH}" "${APPDIR}/sidelantern.png"
ln -sfn "sidelantern.png" "${APPDIR}/.DirIcon"

cat > "${APPDIR}/sidelantern.desktop" <<EOF
[Desktop Entry]
Type=Application
Name=SideLantern
Comment=Low-latency game streaming client for Linux and SteamOS
Exec=side-lantern %U
Icon=sidelantern
Categories=Game;Network;
Terminal=false
StartupWMClass=side-lantern
X-AppImage-Version=${VERSION}
EOF
install -m 0644 "${APPDIR}/sidelantern.desktop" "${APPDIR}/usr/share/applications/sidelantern.desktop"

cat > "${APPDIR}/AppRun" <<'EOF'
#!/usr/bin/env bash
set -euo pipefail

SELF="$(readlink -f "$0")"
APPDIR="${APPDIR:-$(dirname "${SELF}")}"
export APPDIR

# Prepend bundled non-host-ABI libraries (e.g. libSDL3, FFmpeg codecs) without
# overriding host GPU / Mesa / VA-API / PipeWire / Wayland drivers.
if [[ -d "${APPDIR}/usr/lib" ]]; then
  export LD_LIBRARY_PATH="${APPDIR}/usr/lib${LD_LIBRARY_PATH:+:${LD_LIBRARY_PATH}}"
fi

exec "${APPDIR}/usr/bin/side-lantern" "$@"
EOF
chmod 0755 "${APPDIR}/AppRun"

# Host-ABI libraries that MUST NEVER be bundled inside the AppImage.
is_excluded_host_lib() {
  local base="$1"
  case "${base}" in
    libc.so*|libstdc++.so*|libm.so*|libgcc_s.so*|libpthread.so*|libdl.so*|librt.so*|libresolv.so*|libnsl.so*|libcrypt.so*|libutil.so*|libanl.so*|libmvec.so*|libnss_*.so*|ld-linux*.so*)
      return 0 ;;
    libEGL.so*|libGLESv2.so*|libGLESv1_CM.so*|libGL.so*|libGLdispatch.so*|libGLX.so*|libOpenGL.so*|libEGL_mesa.so*|libGLX_mesa.so*|libglapi.so*|libgbm.so*)
      return 0 ;;
    libvulkan.so*|libdrm.so*|libdrm_*.so*|libva.so*|libva-drm.so*|libva-x11.so*|libva-wayland.so*|libva-glx.so*|libvdpau.so*)
      return 0 ;;
    libpipewire-0.3.so*|libspa-*.so*|libpulse.so*|libpulse-*.so*|libpulsecommon-*.so*|libasound.so*|libsndio.so*)
      return 0 ;;
    libwayland-client.so*|libwayland-egl.so*|libwayland-cursor.so*|libwayland-server.so*|libxkbcommon.so*|libxkbcommon-x11.so*)
      return 0 ;;
    libX11.so*|libX11-*.so*|libxcb.so*|libxcb-*.so*|libXext.so*|libXrandr.so*|libXi.so*|libXcursor.so*|libXfixes.so*|libXinerama.so*|libXss.so*|libXrender.so*|libXdamage.so*|libXcomposite.so*|libXtst.so*|libXau.so*|libXdmcp.so*|libxshmfence.so*)
      return 0 ;;
    libdbus-1.so*|libsystemd.so*|libudev.so*|libexpat.so*|libz.so*|libffi.so*|libfontconfig.so*|libfreetype.so*|libharfbuzz.so*|libfribidi.so*|libpango*.so*|libcairo*.so*|libpixman-1.so*|libgdk_pixbuf*.so*|libatk*.so*|libatspi.so*|libepoxy.so*)
      return 0 ;;
    libglib-2.0.so*|libgobject-2.0.so*|libgio-2.0.so*|libgmodule-2.0.so*|libgthread-2.0.so*|libgtk-3.so*|libgdk-3.so*|libwebkit2gtk-4.1.so*|libjavascriptcoregtk-4.1.so*|libsoup-3.0.so*|libayatana-appindicator3.so*|libayatana-ido3-0.4.so*|libayatana-indicator3.so*|libdbusmenu-*.so*|libssl.so*|libcrypto.so*|libgpg-error.so*|libgcrypt.so*|liblzma.so*|libbz2.so*|libzstd.so*|libpcre*.so*|libmount.so*|libblkid.so*|libselinux.so*|libuuid.so*)
      return 0 ;;
    *_dri.so|libgallium*.so*|libLLVM*.so*|libz3.so*|libelf.so*|libedit.so*|libsensors.so*|libpciaccess.so*)
      return 0 ;;
  esac
  return 1
}

SEARCH_LD_PATH="${APPDIR}/usr/lib"
if [[ -n "${SDL3_LIB_DIR}" && -d "${SDL3_LIB_DIR}" ]]; then
  SEARCH_LD_PATH="${SDL3_LIB_DIR}:${SEARCH_LD_PATH}"
fi

# Recursively collect non-host-ABI shared library dependencies into $APPDIR/usr/lib.
declare -A SEEN_SONAMES=()
queue=(
  "${APPDIR}/usr/bin/side-lantern"
  "${APPDIR}/usr/lib/SideLantern/player/sidelantern-player"
  "${APPDIR}/usr/lib/SideLantern/engine/side-lantern-tsnet"
  "${APPDIR}/usr/lib/SideLantern/engine/side-lantern-easytier"
)

idx=0
while (( idx < ${#queue[@]} )); do
  target="${queue[${idx}]}"
  idx=$((idx + 1))

  ldd_out="$(LD_LIBRARY_PATH="${SEARCH_LD_PATH}${LD_LIBRARY_PATH:+:${LD_LIBRARY_PATH}}" ldd "${target}" 2>&1 || true)"
  if [[ "${ldd_out}" == *"not a dynamic executable"* || "${ldd_out}" == *"statically linked"* ]]; then
    continue
  fi

  while IFS= read -r line; do
    [[ "${line}" != *"=>"* ]] && continue
    soname="$(awk '{print $1}' <<< "${line}")"
    resolved="$(awk '{print $3}' <<< "${line}")"
    [[ -z "${soname}" || -z "${resolved}" || "${resolved}" == "not" ]] && continue
    [[ "${resolved}" == "${APPDIR}/"* ]] && continue
    [[ ! -e "${resolved}" ]] && continue

    if is_excluded_host_lib "${soname}"; then
      continue
    fi
    if [[ -n "${SEEN_SONAMES[${soname}]:-}" ]]; then
      continue
    fi
    SEEN_SONAMES["${soname}"]=1

    real_src="$(readlink -f "${resolved}")"
    dest="${APPDIR}/usr/lib/${soname}"
    install -m 0755 "${real_src}" "${dest}"
    echo "Bundled non-host lib: ${soname} <- ${real_src}"
    queue+=("${dest}")
  done <<< "${ldd_out}"
done

# ---------------------------------------------------------------------------
# SteamOS Portability & Integrity Gate
# ---------------------------------------------------------------------------
echo "Running SteamOS AppImage portability checks..."

expected_bins=(
  "${APPDIR}/AppRun"
  "${APPDIR}/usr/bin/side-lantern"
  "${APPDIR}/usr/lib/SideLantern/player/sidelantern-player"
  "${APPDIR}/usr/lib/SideLantern/engine/side-lantern-tsnet"
  "${APPDIR}/usr/lib/SideLantern/engine/side-lantern-easytier"
)
for bin in "${expected_bins[@]}"; do
  if [[ ! -f "${bin}" || ! -s "${bin}" || ! -x "${bin}" ]]; then
    echo "Error: Missing, empty, or non-executable required file in AppDir: ${bin}" >&2
    exit 1
  fi
done

forbidden_patterns=(
  'libc.so*'
  'libstdc++.so*'
  'libm.so*'
  'libgcc_s.so*'
  'libEGL.so*'
  'libGLESv2.so*'
  'libGL.so*'
  'libvulkan.so*'
  'libdrm.so*'
  'libva.so*'
  'libva-drm.so*'
  'libpipewire-0.3.so*'
  'libwayland-client.so*'
  '*_dri.so'
  'libgallium*.so*'
)

for pat in "${forbidden_patterns[@]}"; do
  matches="$(find "${APPDIR}" -name "${pat}" -print)"
  if [[ -n "${matches}" ]]; then
    echo "Error: Forbidden host-ABI library/driver bundled inside AppDir (${pat}):" >&2
    echo "${matches}" >&2
    exit 1
  fi
done

dri_dirs="$(find "${APPDIR}" -type d -name 'dri' -print)"
if [[ -n "${dri_dirs}" ]]; then
  echo "Error: Forbidden Mesa DRI directory bundled inside AppDir:" >&2
  echo "${dri_dirs}" >&2
  exit 1
fi

for bin in \
  "${APPDIR}/usr/bin/side-lantern" \
  "${APPDIR}/usr/lib/SideLantern/player/sidelantern-player" \
  "${APPDIR}/usr/lib/SideLantern/engine/side-lantern-tsnet" \
  "${APPDIR}/usr/lib/SideLantern/engine/side-lantern-easytier"; do
  ldd_check="$(LD_LIBRARY_PATH="${APPDIR}/usr/lib" ldd "${bin}" 2>&1 || true)"
  if [[ "${ldd_check}" == *"not found"* ]]; then
    echo "Error: Unresolved dynamic library dependency in ${bin}:" >&2
    echo "${ldd_check}" >&2
    exit 1
  fi
done

if command -v desktop-file-validate >/dev/null 2>&1; then
  desktop-file-validate "${APPDIR}/sidelantern.desktop"
fi

echo "SteamOS portability gate PASSED."

if [[ "${SKIP_PACK}" -eq 1 ]]; then
  echo "Skipping appimagetool packing (--skip-pack). Staged AppDir: ${APPDIR}"
  exit 0
fi

if [[ -z "${APPIMAGETOOL}" ]]; then
  if command -v appimagetool >/dev/null 2>&1; then
    APPIMAGETOOL="$(command -v appimagetool)"
  else
    APPIMAGETOOL="${WORK_DIR}/appimagetool-x86_64.AppImage"
    echo "Downloading appimagetool from ${APPIMAGETOOL_URL}..."
    curl -fsSL "${APPIMAGETOOL_URL}" -o "${APPIMAGETOOL}"
    chmod 0755 "${APPIMAGETOOL}"
  fi
fi

APPIMAGE_NAME="SideLantern-${VERSION}-linux-x86_64.AppImage"
APPIMAGE_OUT="${OUTPUT_DIR}/${APPIMAGE_NAME}"
rm -f "${APPIMAGE_OUT}"

ARCH=x86_64 "${APPIMAGETOOL}" --appimage-extract-and-run "${APPDIR}" "${APPIMAGE_OUT}"
chmod 0755 "${APPIMAGE_OUT}"

(
  cd "${OUTPUT_DIR}"
  sha256sum "${APPIMAGE_NAME}" > SHA256SUMS-linux.txt
)

echo "Built ${APPIMAGE_OUT}"
cat "${OUTPUT_DIR}/SHA256SUMS-linux.txt"
