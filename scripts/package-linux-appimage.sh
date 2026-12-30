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
# Host-ABI libraries (glibc, libstdc++, libm, libgcc_s, EGL/GLES2/GL, Vulkan,
# DRM, VA-API, PipeWire, Wayland, Mesa DRI drivers) are strictly excluded so
# SteamOS/host GPU drivers load cleanly at runtime.
# WebKitGTK 4.1, JavaScriptCoreGTK 4.1, libsoup 3.0, Ayatana AppIndicator3,
# and DBusMenu libraries/helpers ARE bundled because stock immutable SteamOS
# does not preinstall them.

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
    --tauri-bin) require_arg "$1" "$#"; TAURI_BIN="$2"; shift 2 ;;
    --player-bin) require_arg "$1" "$#"; PLAYER_BIN="$2"; shift 2 ;;
    --tsnet-bin) require_arg "$1" "$#"; TSNET_BIN="$2"; shift 2 ;;
    --easytier-bin) require_arg "$1" "$#"; EASYTIER_BIN="$2"; shift 2 ;;
    --version) require_arg "$1" "$#"; VERSION="$2"; shift 2 ;;
    --icon) require_arg "$1" "$#"; ICON_PATH="$2"; shift 2 ;;
    --sdl3-lib-dir) require_arg "$1" "$#"; SDL3_LIB_DIR="$2"; shift 2 ;;
    --output-dir) require_arg "$1" "$#"; OUTPUT_DIR="$2"; shift 2 ;;
    --appimagetool) require_arg "$1" "$#"; APPIMAGETOOL="$2"; shift 2 ;;
    --work-dir) require_arg "$1" "$#"; WORK_DIR="$2"; shift 2 ;;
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
APPDIR="$(dirname "${SELF}")"
export APPDIR

# Save original working directory before switching to $APPDIR/usr so patched
# relative WebKitGTK PKGLIBEXECDIR paths (././/lib/x86_64-linux-gnu/webkit2gtk-4.1)
# resolve cleanly inside the AppImage mount.
export SIDELANTERN_ORIG_PWD="${PWD}"
cd "${APPDIR}/usr"

# Prepend bundled non-host-ABI libraries (libSDL3, libdav1d, libopus, WebKitGTK 4.1,
# Ayatana AppIndicator3) without overriding host GPU / Mesa / VA-API / PipeWire /
# Wayland / image / system base libraries. FFmpeg (decode-only) is statically linked
# into sidelantern-player so no apt FFmpeg or encoder/OpenCL libraries are bundled.
if [[ -d "${APPDIR}/usr/lib" ]]; then
  export LD_LIBRARY_PATH="${APPDIR}/usr/lib${LD_LIBRARY_PATH:+:${LD_LIBRARY_PATH}}"
fi
if [[ -d "${APPDIR}/usr/lib/x86_64-linux-gnu/webkit2gtk-4.1" ]]; then
  export WEBKIT_EXEC_PATH="${APPDIR}/usr/lib/x86_64-linux-gnu/webkit2gtk-4.1"
fi
if [[ -d "${APPDIR}/usr/lib/x86_64-linux-gnu/webkit2gtk-4.1/injected-bundle" ]]; then
  export WEBKIT_INJECTED_BUNDLE_PATH="${APPDIR}/usr/lib/x86_64-linux-gnu/webkit2gtk-4.1/injected-bundle"
fi
if [[ -d "${APPDIR}/usr/lib/x86_64-linux-gnu/gio/modules" ]]; then
  export GIO_EXTRA_MODULES="${APPDIR}/usr/lib/x86_64-linux-gnu/gio/modules${GIO_EXTRA_MODULES:+:${GIO_EXTRA_MODULES}}"
fi
# Prevent bubblewrap (bwrap) inside SteamOS / Gamescope from blocking bundled
# WebKitWebProcess from reading /tmp/.mount_*.
export WEBKIT_DISABLE_SANDBOX_THIS_IS_DANGEROUS="${WEBKIT_DISABLE_SANDBOX_THIS_IS_DANGEROUS:-1}"

exec "${APPDIR}/usr/bin/side-lantern" "$@"
EOF
chmod 0755 "${APPDIR}/AppRun"

# Host-ABI libraries that MUST NEVER be bundled inside the AppImage.
# Includes SteamOS/Arch-shared image, GPU ICD, GCC runtime, and core base libs
# whose matching SONAMEs would hijack host libraries via LD_LIBRARY_PATH.
# Note: WebKitGTK 4.1, JavaScriptCoreGTK 4.1, libsoup 3.0, Ayatana AppIndicator3,
# DBusMenu, libxml2.so.2, libicu*.so.70, libdav1d.so.5, libopus.so.0, libSDL3.so.0,
# and the libgnutls.so.30 TLS stack are intentionally NOT excluded.
# FFmpeg is built minimal decode-only and statically linked into sidelantern-player,
# so bloated apt FFmpeg / encoder / OpenCL libraries are never pulled in.
is_excluded_host_lib() {
  local base="$1"
  case "${base}" in
    libc.so*|libstdc++.so*|libm.so*|libgcc_s.so*|libatomic.so*|libgomp.so*|libpthread.so*|libdl.so*|librt.so*|libresolv.so*|libnsl.so*|libcrypt.so*|libutil.so*|libanl.so*|libmvec.so*|libnss_*.so*|ld-linux*.so*)
      return 0 ;;
    libEGL.so*|libEGL_mesa.so*|libGLESv2.so*|libGLESv1_CM.so*|libGL.so*|libGLX*.so*|libGLdispatch.so*|libOpenGL.so*|libglapi.so*|libgbm.so*)
      return 0 ;;
    libvulkan.so*|libdrm.so*|libdrm_*.so*|libva*.so*|libvdpau.so*)
      return 0 ;;
    libpipewire*.so*|libspa-*.so*|libpulse.so*|libpulse-*.so*|libpulsecommon-*.so*|libasound.so*|libsndio.so*)
      return 0 ;;
    libwayland*.so*|libxkbcommon.so*|libxkbcommon-x11.so*)
      return 0 ;;
    libX11.so*|libX11-*.so*|libxcb.so*|libxcb-*.so*|libXext.so*|libXrandr.so*|libXi.so*|libXcursor.so*|libXfixes.so*|libXinerama.so*|libXss.so*|libXrender.so*|libXdamage.so*|libXcomposite.so*|libXtst.so*|libXau.so*|libXdmcp.so*|libxshmfence.so*)
      return 0 ;;
    libdbus-1.so*|libsystemd.so*|libudev.so*|libgudev-1.0.so*|libevdev.so*|libcap.so*|libseccomp.so*|libexpat.so*|libz.so*|libffi.so*|libfontconfig.so*|libfreetype.so*|libharfbuzz.so*|libgraphite2.so*|libfribidi.so*|libthai.so*|libdatrie.so*|libpango*.so*|libcairo*.so*|libpixman-1.so*|libgdk_pixbuf*.so*|libatk*.so*|libatspi.so*|libepoxy.so*)
      return 0 ;;
    libjpeg.so*|libpng16.so*|libtiff.so*|libwebp*.so*|libsqlite3.so*)
      return 0 ;;
    libglib-2.0.so*|libgobject-2.0.so*|libgio-2.0.so*|libgmodule-2.0.so*|libgthread-2.0.so*|libgtk-3.so*|libgdk-3.so*|libssl.so*|libcrypto.so*|libgpg-error.so*|libgcrypt.so*|liblzma.so*|liblz4.so*|libbz2.so*|libzstd.so*|libpcre*.so*|libmount.so*|libblkid.so*|libselinux.so*|libuuid.so*)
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

# Seed recursive ldd queue with all 4 app/sidecar binaries plus WebKitGTK 4.1
# helpers, GIO TLS modules, and dlopen'd libayatana-appindicator3.
declare -A SEEN_SONAMES=()
queue=(
  "${APPDIR}/usr/bin/side-lantern"
  "${APPDIR}/usr/lib/SideLantern/player/sidelantern-player"
  "${APPDIR}/usr/lib/SideLantern/engine/side-lantern-tsnet"
  "${APPDIR}/usr/lib/SideLantern/engine/side-lantern-easytier"
)
check_bins=(
  "${APPDIR}/usr/bin/side-lantern"
  "${APPDIR}/usr/lib/SideLantern/player/sidelantern-player"
  "${APPDIR}/usr/lib/SideLantern/engine/side-lantern-tsnet"
  "${APPDIR}/usr/lib/SideLantern/engine/side-lantern-easytier"
)

WEBKIT_HELPER_SRC="/usr/lib/x86_64-linux-gnu/webkit2gtk-4.1"
WEBKIT_HELPER_DST="${APPDIR}/usr/lib/x86_64-linux-gnu/webkit2gtk-4.1"
if [[ -d "${WEBKIT_HELPER_SRC}" ]]; then
  mkdir -p "${WEBKIT_HELPER_DST}"
  for helper in WebKitWebProcess WebKitNetworkProcess WebKitGPUProcess; do
    if [[ -f "${WEBKIT_HELPER_SRC}/${helper}" ]]; then
      install -m 0755 "${WEBKIT_HELPER_SRC}/${helper}" "${WEBKIT_HELPER_DST}/${helper}"
      queue+=("${WEBKIT_HELPER_DST}/${helper}")
      check_bins+=("${WEBKIT_HELPER_DST}/${helper}")
      echo "Bundled WebKitGTK helper: ${helper}"
    fi
  done
  if [[ -f "${WEBKIT_HELPER_SRC}/injected-bundle/libwebkit2gtkinjectedbundle.so" ]]; then
    mkdir -p "${WEBKIT_HELPER_DST}/injected-bundle"
    install -m 0755 "${WEBKIT_HELPER_SRC}/injected-bundle/libwebkit2gtkinjectedbundle.so" \
      "${WEBKIT_HELPER_DST}/injected-bundle/libwebkit2gtkinjectedbundle.so"
    queue+=("${WEBKIT_HELPER_DST}/injected-bundle/libwebkit2gtkinjectedbundle.so")
    echo "Bundled WebKitGTK injected bundle"
  fi
fi

GIO_MOD_SRC="/usr/lib/x86_64-linux-gnu/gio/modules"
GIO_MOD_DST="${APPDIR}/usr/lib/x86_64-linux-gnu/gio/modules"
if [[ -d "${GIO_MOD_SRC}" ]]; then
  for mod in libgiognutls.so libgioopenssl.so; do
    if [[ -f "${GIO_MOD_SRC}/${mod}" ]]; then
      mkdir -p "${GIO_MOD_DST}"
      install -m 0755 "${GIO_MOD_SRC}/${mod}" "${GIO_MOD_DST}/${mod}"
      queue+=("${GIO_MOD_DST}/${mod}")
      echo "Bundled GIO TLS module: ${mod}"
    fi
  done
fi

# Tauri tray-icon loads libayatana-appindicator3 via dlopen rather than DT_NEEDED.
if [[ -e "/usr/lib/x86_64-linux-gnu/libayatana-appindicator3.so.1" ]]; then
  real_ai="$(readlink -f "/usr/lib/x86_64-linux-gnu/libayatana-appindicator3.so.1")"
  install -m 0755 "${real_ai}" "${APPDIR}/usr/lib/libayatana-appindicator3.so.1"
  SEEN_SONAMES["libayatana-appindicator3.so.1"]=1
  queue+=("${APPDIR}/usr/lib/libayatana-appindicator3.so.1")
  echo "Bundled dlopen'd lib: libayatana-appindicator3.so.1 <- ${real_ai}"
fi

# Recursively collect non-host-ABI shared library dependencies into $APPDIR/usr/lib.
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

# Strip unneeded symbols from sidelantern-player, WebKitGTK helpers, and bundled
# shared libraries BEFORE the WebKitGTK 40-byte binary patch and integrity gate.
# Do NOT strip Go side-lantern-tsnet (already built with -ldflags='-s -w') or Rust
# side-lantern / side-lantern-easytier (already built with Cargo strip = true).
if command -v strip >/dev/null 2>&1; then
  strip_targets=()
  if [[ -f "${APPDIR}/usr/lib/SideLantern/player/sidelantern-player" ]]; then
    strip_targets+=("${APPDIR}/usr/lib/SideLantern/player/sidelantern-player")
  fi
  for helper in WebKitWebProcess WebKitNetworkProcess WebKitGPUProcess; do
    if [[ -f "${WEBKIT_HELPER_DST}/${helper}" ]]; then
      strip_targets+=("${WEBKIT_HELPER_DST}/${helper}")
    fi
  done
  while IFS= read -r -d '' so_file; do
    strip_targets+=("${so_file}")
  done < <(find "${APPDIR}/usr/lib" -type f \( -name '*.so' -o -name '*.so.*' \) -print0)

  if (( ${#strip_targets[@]} > 0 )); then
    before_bytes=0
    after_bytes=0
    for f in "${strip_targets[@]}"; do
      sz="$(stat -c '%s' "${f}" 2>/dev/null || stat -f '%z' "${f}")"
      before_bytes=$((before_bytes + sz))
      strip --strip-unneeded "${f}"
      sz_after="$(stat -c '%s' "${f}" 2>/dev/null || stat -f '%z' "${f}")"
      after_bytes=$((after_bytes + sz_after))
    done
    saved_bytes=$((before_bytes - after_bytes))
    saved_mib="$(awk -v b="${saved_bytes}" 'BEGIN { printf "%.2f", b / 1048576 }')"
    echo "Stripped ${#strip_targets[@]} ELF target(s): saved ${saved_mib} MiB (${saved_bytes} bytes)"
  fi
fi

# Production Ubuntu libwebkit2gtk-4.1.so.0 ignores WEBKIT_EXEC_PATH and uses
# its compile-time hardcoded 40-byte PKGLIBEXECDIR path. Rewrite it in-place to
# an exact 40-byte relative path resolved from $APPDIR/usr (AppRun cd's there).
WEBKIT_OLD_PATH="/usr/lib/x86_64-linux-gnu/webkit2gtk-4.1"
WEBKIT_NEW_PATH="././/lib/x86_64-linux-gnu/webkit2gtk-4.1"
WEBKIT_LIB_FILE="${APPDIR}/usr/lib/libwebkit2gtk-4.1.so.0"
WEBKIT_PATCH_TARGETS=(
  "${WEBKIT_LIB_FILE}"
  "${WEBKIT_HELPER_DST}/WebKitWebProcess"
  "${WEBKIT_HELPER_DST}/WebKitNetworkProcess"
  "${WEBKIT_HELPER_DST}/WebKitGPUProcess"
  "${WEBKIT_HELPER_DST}/injected-bundle/libwebkit2gtkinjectedbundle.so"
)

if ! command -v python3 >/dev/null 2>&1; then
  echo "Error: python3 is required to patch WebKitGTK PKGLIBEXECDIR paths." >&2
  exit 1
fi

python3 - "${WEBKIT_OLD_PATH}" "${WEBKIT_NEW_PATH}" "${WEBKIT_LIB_FILE}" "${WEBKIT_PATCH_TARGETS[@]}" <<'PY'
import os
import sys
import tempfile

old_b = sys.argv[1].encode("ascii")
new_b = sys.argv[2].encode("ascii")
required_lib = sys.argv[3]
targets = sys.argv[4:]

if len(old_b) != len(new_b):
    raise SystemExit(
        f"Error: WebKit patch length mismatch ({len(old_b)} vs {len(new_b)} bytes)"
    )

if not os.path.isfile(required_lib):
    raise SystemExit(f"Error: Expected bundled WebKitGTK library missing: {required_lib}")

for path in targets:
    if not os.path.isfile(path):
        continue
    with open(path, "rb") as f:
        data = f.read()
    count = data.count(old_b)
    if path == required_lib and count < 1:
        raise SystemExit(
            f"Error: Expected hardcoded PKGLIBEXECDIR ({old_b!r}) not found in {path}"
        )
    if count == 0:
        continue
    patched = data.replace(old_b, new_b)
    if len(patched) != len(data):
        raise SystemExit(f"Error: Patched binary size changed for {path}")
    mode = os.stat(path).st_mode & 0o7777
    dir_name = os.path.dirname(path)
    fd, tmp_path = tempfile.mkstemp(prefix=".webkit-patch.", dir=dir_name)
    try:
        with os.fdopen(fd, "wb") as f:
            f.write(patched)
        os.chmod(tmp_path, mode)
        os.replace(tmp_path, path)
    except Exception:
        if os.path.exists(tmp_path):
            os.unlink(tmp_path)
        raise
    print(f"Patched {count} hardcoded WebKitGTK path(s) in {path}")
PY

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
  'libatomic.so*'
  'libgomp.so*'
  'libpthread.so*'
  'libdl.so*'
  'librt.so*'
  'ld-linux*.so*'
  'libEGL.so*'
  'libEGL_mesa.so*'
  'libGLESv2.so*'
  'libGLESv1_CM.so*'
  'libGL.so*'
  'libGLX*.so*'
  'libGLdispatch.so*'
  'libOpenGL.so*'
  'libglapi.so*'
  'libgbm.so*'
  'libvulkan.so*'
  'libdrm.so*'
  'libdrm_*.so*'
  'libva*.so*'
  'libpipewire*.so*'
  'libspa-*.so*'
  'libwayland*.so*'
  'libjpeg.so*'
  'libpng16.so*'
  'libtiff.so*'
  'libwebp*.so*'
  'libcap.so*'
  'liblz4.so*'
  'libgraphite2.so*'
  'libsqlite3.so*'
  'libthai.so*'
  'libdatrie.so*'
  'libgudev-1.0.so*'
  'libevdev.so*'
  'libseccomp.so*'
  '*_dri.so'
  'libgallium*.so*'
  'libavcodec.so*'
  'libavutil.so*'
  'libswscale.so*'
  'libswresample.so*'
  'libx265.so*'
  'libx264.so*'
  'libaom.so*'
  'libvpx.so*'
  'libxvidcore.so*'
  'libmfx.so*'
  'libOpenCL.so*'
  'libmp3lame.so*'
  'libopenjp2.so*'
  'libvorbisenc.so*'
  'libtheoraenc.so*'
  'libtwolame.so*'
  'libshine.so*'
  'libspeex.so*'
  'libcodec2.so*'
  'libgsm.so*'
  'libzvbi.so*'
  'libsnappy.so*'
  'libsoxr.so*'
  'libnuma.so*'
  'librsvg-2.so*'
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

python3 - "${WEBKIT_OLD_PATH}" "${WEBKIT_NEW_PATH}" "${WEBKIT_LIB_FILE}" "${WEBKIT_PATCH_TARGETS[@]}" <<'PY'
import os
import sys

old_b = sys.argv[1].encode("ascii")
new_b = sys.argv[2].encode("ascii")
required_lib = sys.argv[3]
targets = sys.argv[4:]

if not os.path.isfile(required_lib):
    raise SystemExit(f"Error: Required WebKitGTK library missing: {required_lib}")

for path in targets:
    if not os.path.isfile(path):
        continue
    with open(path, "rb") as f:
        data = f.read()
    old_count = data.count(old_b)
    if old_count != 0:
        raise SystemExit(
            f"Error: Unpatched hardcoded WebKitGTK path ({old_b!r}) remains in {path} ({old_count} occurrence(s))"
        )
    if path == required_lib:
        new_count = data.count(new_b)
        if new_count < 1:
            raise SystemExit(
                f"Error: Expected patched WebKitGTK path ({new_b!r}) missing in {path}"
            )
        print(f"Verified WebKitGTK PKGLIBEXECDIR patch in {path} ({new_count} occurrence(s), 0 hardcoded remaining)")
PY

for bin in "${check_bins[@]}"; do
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

echo "-------------------------------------------------------------------"
echo "Uncompressed AppDir size: $(du -sh "${APPDIR}" | awk '{print $1}')"
echo "Top 20 largest files in AppDir:"
find "${APPDIR}" -type f -exec du -h {} + | sort -hr | awk 'NR<=20'
echo "-------------------------------------------------------------------"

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

# Note: upstream appimagetool continuous builds mksquashfs with XZ_SUPPORT=0,
# and AppImage/type2-runtime continuous builds squashfuse with zlib/zstd only
# (no xz support). Use max-ratio zstd (-22) with 1M blocks for near-xz size
# and fast Steam Deck decompression / startup.
ARCH=x86_64 APPIMAGE_EXTRACT_AND_RUN=1 "${APPIMAGETOOL}" \
  --appimage-extract-and-run \
  --comp zstd \
  --mksquashfs-opt=-Xcompression-level \
  --mksquashfs-opt=22 \
  --mksquashfs-opt=-b \
  --mksquashfs-opt=1M \
  "${APPDIR}" "${APPIMAGE_OUT}"
chmod 0755 "${APPIMAGE_OUT}"

appimage_bytes="$(stat -c '%s' "${APPIMAGE_OUT}" 2>/dev/null || stat -f '%z' "${APPIMAGE_OUT}")"
appimage_mib="$(awk -v b="${appimage_bytes}" 'BEGIN { printf "%.2f", b / 1048576 }')"
echo "Final AppImage size: ${appimage_mib} MiB (${appimage_bytes} bytes)"

(
  cd "${OUTPUT_DIR}"
  sha256sum "${APPIMAGE_NAME}" > SHA256SUMS-linux.txt
)

echo "Built ${APPIMAGE_OUT}"
cat "${OUTPUT_DIR}/SHA256SUMS-linux.txt"
