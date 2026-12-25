#!/usr/bin/env bash
set -euo pipefail

# Build minimal static FFmpeg prefixes ("player" and/or "sunshine") from the
# checked-out third-party/build-deps sources and patches without modifying the
# build-deps submodule.

SCRIPT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
REPO_ROOT="$(cd "${SCRIPT_DIR}/.." && pwd)"

PROFILE="all"
OUTPUT_DIR=""
BUILD_DEPS_DIR="${REPO_ROOT}/third-party/build-deps"
WORK_DIR=""
CACHE_DIR=""
JOBS=""
DEPLOYMENT_TARGET="${MACOSX_DEPLOYMENT_TARGET:-15.0}"
STAMP=""

usage() {
  cat <<'EOF'
Usage: scripts/build-trimmed-ffmpeg.sh [options]

Options:
  --profile <player|sunshine|all>   Profile(s) to build (default: all)
  --output-dir <dir>                Output root directory (creates ffmpeg-player / ffmpeg-sunshine)
  --build-deps-dir <dir>            Path to third-party/build-deps (default: <repo>/third-party/build-deps)
  --work-dir <dir>                  Staging build directory (default: temporary directory, cleaned on exit)
  --cache-dir <dir>                 Optional cache directory for downloaded dav1d/opus source tarballs
  --jobs <n>                        Parallel build jobs (default: auto-detected)
  --deployment-target <ver>         macOS deployment target (default: $MACOSX_DEPLOYMENT_TARGET or 15.0)
  --stamp <value>                   Expected build stamp; skips profile rebuild when stamp + artifacts match
  -h, --help                        Show this help message
EOF
}

while [[ $# -gt 0 ]]; do
  case "$1" in
    --profile)
      PROFILE="$2"
      shift 2
      ;;
    --output-dir)
      OUTPUT_DIR="$2"
      shift 2
      ;;
    --build-deps-dir)
      BUILD_DEPS_DIR="$2"
      shift 2
      ;;
    --work-dir)
      WORK_DIR="$2"
      shift 2
      ;;
    --cache-dir)
      CACHE_DIR="$2"
      shift 2
      ;;
    --jobs)
      JOBS="$2"
      shift 2
      ;;
    --deployment-target)
      DEPLOYMENT_TARGET="$2"
      shift 2
      ;;
    --stamp)
      STAMP="$2"
      shift 2
      ;;
    -h|--help)
      usage
      exit 0
      ;;
    *)
      echo "Error: Unknown option '$1'" >&2
      usage >&2
      exit 1
      ;;
  esac
done

case "${PROFILE}" in
  player|sunshine|all) ;;
  *)
    echo "Error: Invalid --profile '${PROFILE}'. Expected player, sunshine, or all." >&2
    exit 1
    ;;
esac

if [[ -z "${OUTPUT_DIR}" ]]; then
  echo "Error: --output-dir is required." >&2
  usage >&2
  exit 1
fi

mkdir -p "${OUTPUT_DIR}"
OUTPUT_DIR="$(cd "${OUTPUT_DIR}" && pwd)"
BUILD_DEPS_DIR="$(cd "${BUILD_DEPS_DIR}" && pwd)"

if [[ ! -d "${BUILD_DEPS_DIR}/third-party/FFmpeg/FFmpeg" ]]; then
  echo "Error: FFmpeg sources not found at ${BUILD_DEPS_DIR}/third-party/FFmpeg/FFmpeg" >&2
  echo "Make sure third-party/build-deps and its recursive submodules are initialized." >&2
  exit 1
fi

if [[ ! -f "${BUILD_DEPS_DIR}/package-lock.cmake" ]]; then
  echo "Error: Missing ${BUILD_DEPS_DIR}/package-lock.cmake" >&2
  exit 1
fi

UNAME_S="$(uname -s)"
UNAME_M="$(uname -m)"
HOST_OS=""
HOST_ARCH=""
IS_WINDOWS=0
IS_MACOS=0

case "${UNAME_S}" in
  Darwin)
    HOST_OS="macos"
    IS_MACOS=1
    export MACOSX_DEPLOYMENT_TARGET="${DEPLOYMENT_TARGET}"
    ;;
  MINGW*|MSYS*|CYGWIN*)
    HOST_OS="windows"
    IS_WINDOWS=1
    ;;
  *)
    echo "Error: Unsupported host OS '${UNAME_S}'. Supported: macOS (Darwin), Windows MSYS2 UCRT64." >&2
    exit 1
    ;;
esac

case "${UNAME_M}" in
  arm64|aarch64)
    HOST_ARCH="arm64"
    ;;
  x86_64|amd64)
    HOST_ARCH="x86_64"
    ;;
  *)
    echo "Error: Unsupported host architecture '${UNAME_M}'." >&2
    exit 1
    ;;
esac

if [[ -z "${JOBS}" ]]; then
  if (( IS_MACOS )); then
    JOBS="$(sysctl -n hw.ncpu)"
  elif command -v nproc >/dev/null 2>&1; then
    JOBS="$(nproc)"
  else
    JOBS=4
  fi
fi

# Platform toolchain configuration
if (( IS_MACOS )); then
  CC_BIN="${CC:-clang}"
  CXX_BIN="${CXX:-clang++}"
  AR_BIN="${AR:-ar}"
  RANLIB_BIN="${RANLIB:-ranlib}"
  NM_BIN="${NM:-nm}"
  LIBTOOL_STATIC="/usr/bin/libtool"
  CMAKE_GENERATOR="Ninja"
  if ! command -v ninja >/dev/null 2>&1; then
    CMAKE_GENERATOR="Unix Makefiles"
  fi
  BASE_CFLAGS="-w -O3 -arch ${HOST_ARCH} -mmacosx-version-min=${DEPLOYMENT_TARGET}"
  BASE_CXXFLAGS="-w -O3 -arch ${HOST_ARCH} -mmacosx-version-min=${DEPLOYMENT_TARGET}"
  BASE_LDFLAGS="-arch ${HOST_ARCH} -mmacosx-version-min=${DEPLOYMENT_TARGET}"
  BASE_EXTRA_LIBS="-lpthread -lm"
else
  CC_BIN="${CC:-gcc}"
  CXX_BIN="${CXX:-g++}"
  AR_BIN="${AR:-ar}"
  RANLIB_BIN="${RANLIB:-ranlib}"
  NM_BIN="${NM:-nm}"
  CMAKE_GENERATOR="Ninja"
  if ! command -v ninja >/dev/null 2>&1; then
    CMAKE_GENERATOR="MSYS Makefiles"
  fi
  BASE_CFLAGS="-w -O3"
  BASE_CXXFLAGS="-w -O3"
  BASE_LDFLAGS=""
  BASE_EXTRA_LIBS="-lpthread -lm"
fi

if (( IS_WINDOWS )); then
  if ! command -v nasm >/dev/null 2>&1; then
    echo "Error: nasm is required on Windows x64 to build dav1d/x264/x265." >&2
    exit 1
  fi
  if [[ -z "${MINGW_PREFIX:-}" ]]; then
    MINGW_PREFIX="/ucrt64"
  fi
  if [[ ! -d "${MINGW_PREFIX}" ]]; then
    echo "Error: Expected MSYS2 MINGW_PREFIX directory not found: ${MINGW_PREFIX}" >&2
    exit 1
  fi
fi

to_unix_path() {
  local p="$1"
  if (( IS_WINDOWS )) && command -v cygpath >/dev/null 2>&1; then
    cygpath -u "$p"
  else
    printf '%s\n' "$p"
  fi
}

to_mixed_path() {
  local p="$1"
  if (( IS_WINDOWS )) && command -v cygpath >/dev/null 2>&1; then
    cygpath -m "$p"
  else
    printf '%s\n' "$p"
  fi
}

parse_lock_version() {
  local key="$1"
  local val
  val="$(sed -n "s/^[[:space:]]*set(${key}[[:space:]]\{1,\}\([^)[:space:]]*\)).*/\1/p" "${BUILD_DEPS_DIR}/package-lock.cmake" | head -n 1)"
  if [[ -z "${val}" ]]; then
    echo "Error: Could not parse ${key} from ${BUILD_DEPS_DIR}/package-lock.cmake" >&2
    exit 1
  fi
  printf '%s\n' "${val}"
}

DAV1D_VERSION="$(parse_lock_version DAV1D_VERSION)"
OPUS_VERSION="$(parse_lock_version OPUS_VERSION)"

run_meson() {
  if command -v meson >/dev/null 2>&1; then
    meson "$@"
  elif command -v uvx >/dev/null 2>&1; then
    uvx meson "$@"
  else
    echo "Error: meson is required to build dav1d (install meson or uv)." >&2
    exit 1
  fi
}

verify_pkgconfig_relocatable() {
  local profile="$1"
  local prefix="$2"
  local pc_dir="${prefix}/lib/pkgconfig"

  [[ -d "${pc_dir}" ]] || {
    echo "Error: Missing pkgconfig directory at ${pc_dir}" >&2
    return 1
  }

  local modules=(libavcodec libavutil libswscale opus)
  if [[ "${profile}" == "player" ]]; then
    modules+=(dav1d)
  else
    modules+=(libcbs x264 x265)
  fi

  local pc
  for pc in "${pc_dir}"/*.pc; do
    [[ -f "$pc" ]] || continue
    if ! grep -q '^prefix=\${pcfiledir}/\.\./\.\.$' "$pc"; then
      echo "Error: ${pc} does not define relocatable prefix=\${pcfiledir}/../.." >&2
      return 1
    fi
  done

  # Fail if any absolute temp/staging/source path leaked into any .pc file.
  local work_dir_norm=""
  local work_dir_real=""
  if [[ -n "${WORK_DIR:-}" ]]; then
    work_dir_norm="$(python3 -c 'import os,sys; print(os.path.normpath(sys.argv[1]))' "${WORK_DIR}")"
    work_dir_real="$(python3 -c 'import os,sys; print(os.path.realpath(sys.argv[1]))' "${WORK_DIR}")"
  fi
  if ! python3 - "${pc_dir}" "${WORK_DIR:-}" "${work_dir_norm}" "${work_dir_real}" "${REPO_ROOT}" "${BUILD_DEPS_DIR}" <<'PY'
import glob
import os
import re
import sys

pc_dir, work_dir, work_norm, work_real, repo_root, build_deps = sys.argv[1:7]
forbidden_literals = set()
for p in (work_dir, work_norm, work_real, repo_root, build_deps):
    if not p:
        continue
    forbidden_literals.add(p)
    forbidden_literals.add(p.rstrip("/"))
    np = os.path.normpath(p)
    forbidden_literals.add(np)
    rp = os.path.realpath(p)
    forbidden_literals.add(rp)
    if np.startswith("/private/"):
        forbidden_literals.add(np[len("/private"):])
    elif np.startswith(("/var/", "/tmp/")):
        forbidden_literals.add("/private" + np)
forbidden_literals.add("sl-trimmed-ffmpeg")
forbidden_literals.add("/var/folders/")
forbidden_literals.add("/private/var/folders/")

bad = []
for pc in sorted(glob.glob(os.path.join(pc_dir, "*.pc"))):
    with open(pc, "r", encoding="utf-8", errors="replace") as f:
        for lineno, line in enumerate(f, 1):
            for tok in forbidden_literals:
                if tok and tok in line:
                    bad.append(f"{pc}:{lineno}: leaked '{tok}' in: {line.rstrip()}")
            # Also reject any hardcoded absolute -I/-L paths outside ${prefix}/${libdir}/${includedir}.
            for m in re.finditer(r"-[IL]((?:/|[A-Za-z]:[/\\])\S+)", line):
                path = m.group(1).strip("\"'")
                if not path.startswith("${"):
                    bad.append(f"{pc}:{lineno}: non-relocatable flag path '{path}' in: {line.rstrip()}")
if bad:
    print("Error: Non-relocatable path(s) found in pkg-config metadata:", file=sys.stderr)
    for item in bad:
        print("  " + item, file=sys.stderr)
    sys.exit(1)
PY
  then
    return 1
  fi

  # Verify every -I and -L directory reported by pkg-config actually exists on disk.
  local pkg_config_bin
  pkg_config_bin="$(command -v pkg-config)"
  local prefix_real
  prefix_real="$(cd "${prefix}" && pwd -P)"
  local mod flags tok dir
  for mod in "${modules[@]}"; do
    if ! flags="$(PKG_CONFIG_PATH="${pc_dir}" PKG_CONFIG_LIBDIR="${pc_dir}" "${pkg_config_bin}" --static --cflags --libs "${mod}")"; then
      echo "Error: pkg-config failed for module '${mod}' in ${pc_dir}" >&2
      return 1
    fi
    for tok in ${flags}; do
      case "${tok}" in
        -I*)
          dir="${tok#-I}"
          ;;
        -L*)
          dir="${tok#-L}"
          ;;
        *)
          continue
          ;;
      esac
      if [[ -z "${dir}" || ! -d "${dir}" ]]; then
        echo "Error: pkg-config module '${mod}' references non-existent path '${dir}' (from ${pc_dir})" >&2
        return 1
      fi
      # Ensure resolved path lives inside the installed prefix (prevents dangling staging refs).
      local dir_real
      dir_real="$(cd "${dir}" && pwd -P)"
      case "${dir_real}" in
        "${prefix_real}"|"${prefix_real}/"*) ;;
        *)
          echo "Error: pkg-config module '${mod}' references path outside prefix: '${dir}' -> '${dir_real}' (prefix='${prefix_real}')" >&2
          return 1
          ;;
      esac
    done
  done
  return 0
}

verify_profile_prefix() {
  local profile="$1"
  local prefix="$2"

  if [[ ! -f "${prefix}/lib/libavcodec.a" || ! -f "${prefix}/lib/libavutil.a" || ! -f "${prefix}/lib/libswscale.a" ]]; then
    return 1
  fi
  if [[ ! -f "${prefix}/include/libavcodec/avcodec.h" ]]; then
    return 1
  fi
  if [[ ! -f "${prefix}/lib/libopus.a" || ! -f "${prefix}/include/opus/opus.h" || ! -f "${prefix}/include/opus/opus_multistream.h" || ! -f "${prefix}/lib/pkgconfig/opus.pc" ]]; then
    return 1
  fi
  if [[ ! -f "${prefix}/lib/pkgconfig/libavcodec.pc" || ! -f "${prefix}/lib/pkgconfig/libavutil.pc" || ! -f "${prefix}/lib/pkgconfig/libswscale.pc" ]]; then
    return 1
  fi
  if [[ "${profile}" == "player" ]]; then
    [[ -f "${prefix}/lib/libdav1d.a" && -f "${prefix}/include/dav1d/dav1d.h" && -f "${prefix}/lib/pkgconfig/dav1d.pc" ]] || return 1
    [[ ! -e "${prefix}/lib/libSvtAv1Enc.a" && ! -e "${prefix}/lib/libx264.a" && ! -e "${prefix}/lib/libx265.a" ]] || return 1
  else
    [[ -f "${prefix}/lib/libcbs.a" && -f "${prefix}/lib/pkgconfig/libcbs.pc" ]] || return 1
    [[ -f "${prefix}/lib/libx264.a" && -f "${prefix}/include/x264.h" && -f "${prefix}/lib/pkgconfig/x264.pc" ]] || return 1
    [[ -f "${prefix}/lib/libx265.a" && -f "${prefix}/include/x265.h" && -f "${prefix}/lib/pkgconfig/x265.pc" ]] || return 1
    [[ ! -e "${prefix}/lib/libSvtAv1Enc.a" ]] || return 1
    if (( IS_WINDOWS )); then
      [[ -f "${prefix}/lib/libvpl.a" && -d "${prefix}/include/AMF" ]] || return 1
    fi
  fi
  [[ ! -e "${prefix}/lib/libavformat.a" && ! -e "${prefix}/lib/libavfilter.a" && ! -e "${prefix}/lib/libswresample.a" ]] || return 1
  return 0
}

should_skip_profile() {
  local profile="$1"
  local prefix="$2"
  local stamp_file="${prefix}/.build-stamp"
  if [[ -n "${STAMP}" && -f "${stamp_file}" ]] && [[ "$(cat "${stamp_file}")" == "${STAMP}" ]]; then
    if verify_profile_prefix "${profile}" "${prefix}"; then
      echo "==> Skipping ${profile} profile at ${prefix} (stamp matched)"
      return 0
    fi
    echo "==> Stamp matched for ${profile} but artifacts incomplete; rebuilding"
  fi
  return 1
}

NEED_PLAYER=0
NEED_SUNSHINE=0
if [[ "${PROFILE}" == "player" || "${PROFILE}" == "all" ]]; then
  if ! should_skip_profile player "${OUTPUT_DIR}/ffmpeg-player"; then
    NEED_PLAYER=1
  fi
fi
if [[ "${PROFILE}" == "sunshine" || "${PROFILE}" == "all" ]]; then
  if ! should_skip_profile sunshine "${OUTPUT_DIR}/ffmpeg-sunshine"; then
    NEED_SUNSHINE=1
  fi
fi

if (( NEED_PLAYER == 0 && NEED_SUNSHINE == 0 )); then
  echo "==> All requested trimmed FFmpeg profiles are already up to date."
  exit 0
fi

CLEANUP_WORK_DIR=0
if [[ -z "${WORK_DIR}" ]]; then
  local_tmpdir="${TMPDIR:-/tmp}"
  local_tmpdir="${local_tmpdir%/}"
  WORK_DIR="$(mktemp -d "${local_tmpdir}/sl-trimmed-ffmpeg.XXXXXX")"
  CLEANUP_WORK_DIR=1
else
  mkdir -p "${WORK_DIR}"
fi
WORK_DIR="$(cd "${WORK_DIR}" && pwd -P)"

cleanup() {
  if (( CLEANUP_WORK_DIR )); then
    rm -rf "${WORK_DIR}"
  fi
}
trap cleanup EXIT

if [[ -z "${CACHE_DIR}" ]]; then
  CACHE_DIR="${WORK_DIR}/downloads"
fi
mkdir -p "${CACHE_DIR}"
CACHE_DIR="$(cd "${CACHE_DIR}" && pwd)"

echo "==> Host: ${HOST_OS}/${HOST_ARCH} | Jobs: ${JOBS} | Deployment target: ${DEPLOYMENT_TARGET}"
echo "==> build-deps: ${BUILD_DEPS_DIR}"
echo "==> output-dir: ${OUTPUT_DIR}"
echo "==> work-dir:   ${WORK_DIR}"
echo "==> Versions:   dav1d=${DAV1D_VERSION}, opus=${OPUS_VERSION}"

copy_source_tree() {
  local src="$1"
  local dst="$2"
  rm -rf "${dst}"
  mkdir -p "${dst}"
  tar -C "${src}" --exclude='.git' -cf - . | tar -C "${dst}" -xf -
}

apply_patches() {
  local target_dir="$1"
  shift
  local patch_dir
  for patch_dir in "$@"; do
    [[ -d "${patch_dir}" ]] || continue
    local p
    local patches=()
    while IFS= read -r p; do
      patches+=("$p")
    done < <(find "${patch_dir}" -maxdepth 1 -name '*.patch' -type f | sort)
    if (( ${#patches[@]} == 0 )); then
      continue
    fi
    for p in "${patches[@]}"; do
      echo "    Applying patch: $(basename "${patch_dir}")/$(basename "$p")"
      (
        cd "${target_dir}"
        GIT_CEILING_DIRECTORIES="$(dirname "${target_dir}")" git apply --whitespace=nowarn "$p"
      )
    done
  done
}

fetch_and_extract_tarball() {
  local name="$1"
  local url="$2"
  local dst="$3"
  local archive="${CACHE_DIR}/${name}.tar.gz"

  if [[ ! -s "${archive}" ]]; then
    echo "==> Downloading ${name} from ${url}"
    curl -fsSL --retry 3 --retry-delay 2 -o "${archive}.tmp" "${url}"
    mv "${archive}.tmp" "${archive}"
  else
    echo "==> Using cached archive ${archive}"
  fi

  rm -rf "${dst}"
  mkdir -p "${dst}"
  tar -xzf "${archive}" --strip-components=1 -C "${dst}"
}

relocate_pkgconfig() {
  local prefix="$1"
  shift
  local staging_prefixes=("$@")
  local pc_dir="${prefix}/lib/pkgconfig"

  [[ -d "${pc_dir}" ]] || {
    echo "Error: Missing pkgconfig directory at ${pc_dir}" >&2
    exit 1
  }

  local pc
  for pc in "${pc_dir}"/*.pc; do
    [[ -f "$pc" ]] || continue
    local tmp="${pc}.tmp"
    python3 - "$pc" "$tmp" "${prefix}" "${IS_WINDOWS}" "${staging_prefixes[@]}" "${WORK_DIR}" <<'PY'
import os
import re
import sys

pc_path, out_path, prefix, is_windows_str, *staging = sys.argv[1:]
is_windows = is_windows_str == "1"
with open(pc_path, "r", encoding="utf-8", errors="replace") as f:
    content = f.read()

# Replace any staging/install absolute paths (including normalized, realpath,
# and macOS /var <-> /private/var symlink variants) with ${prefix}.
expanded = set()
for s in list(staging) + [prefix]:
    if not s:
        continue
    candidates = {s, s.rstrip("/"), os.path.normpath(s)}
    if os.path.isabs(s):
        try:
            candidates.add(os.path.realpath(s))
        except OSError:
            pass
    for c in list(candidates):
        if c.startswith("/private/"):
            candidates.add(c[len("/private"):])
        elif c.startswith(("/var/", "/tmp/")):
            candidates.add("/private" + c)
        # Also collapse accidental duplicate slashes from trailing TMPDIR slashes.
        if "//" in c:
            candidates.add(re.sub(r"/+", "/", c))
    expanded.update(candidates)

for s in sorted(expanded, key=len, reverse=True):
    if s:
        content = content.replace(s, "${prefix}")

# Normalize standard pkg-config variables to relocatable form.
replacements = {
    "prefix": "${pcfiledir}/../..",
    "exec_prefix": "${prefix}",
    "libdir": "${prefix}/lib",
    "includedir": "${prefix}/include",
}
for var, val in replacements.items():
    content = re.sub(rf"(?m)^{var}=.*$", f"{var}={val}", content)

base = os.path.basename(pc_path)
if is_windows and base == "libavutil.pc" and "-lpthread" not in content:
    if re.search(r"(?m)^Libs\.private:", content):
        content = re.sub(r"(?m)^(Libs\.private:.*)$", r"\1 -lpthread", content, count=1)
    else:
        content = content.rstrip("\n") + "\nLibs.private: -lpthread\n"

if is_windows and "-lvpl" in content:
    content = content.replace(" -lstdc++", "").replace("-lstdc++ ", "")
    if re.search(r"(?m)^Libs\.private:", content):
        content = re.sub(r"(?m)^(Libs\.private:.*)$", r"\1 -lstdc++", content, count=1)
    else:
        content = content.rstrip("\n") + "\nLibs.private: -lstdc++\n"

with open(out_path, "w", encoding="utf-8", newline="\n") as f:
    f.write(content)
PY
    mv "${tmp}" "${pc}"
  done
}

build_opus() {
  local opus_src="${WORK_DIR}/src-opus"
  local opus_build="${WORK_DIR}/build-opus"
  local opus_install="${WORK_DIR}/deps-opus"

  if [[ -f "${opus_install}/lib/libopus.a" && -f "${opus_install}/lib/pkgconfig/opus.pc" ]]; then
    echo "==> Reusing already-built Opus at ${opus_install}"
    return 0
  fi

  fetch_and_extract_tarball \
    "opus-${OPUS_VERSION}" \
    "https://github.com/xiph/opus/archive/refs/tags/v${OPUS_VERSION}.tar.gz" \
    "${opus_src}"

  if (( IS_WINDOWS )) && [[ "${HOST_ARCH}" == "arm64" ]]; then
    apply_patches "${opus_src}" "${BUILD_DEPS_DIR}/patches/FFmpeg/opus"
  fi

  local opus_install_cmake
  opus_install_cmake="$(to_mixed_path "${opus_install}")"
  local opus_src_cmake
  opus_src_cmake="$(to_mixed_path "${opus_src}")"
  local opus_build_cmake
  opus_build_cmake="$(to_mixed_path "${opus_build}")"

  local cmake_args=(
    -S "${opus_src_cmake}"
    -B "${opus_build_cmake}"
    -G "${CMAKE_GENERATOR}"
    -DCMAKE_BUILD_TYPE=Release
    -DCMAKE_INSTALL_PREFIX="${opus_install_cmake}"
    -DCMAKE_INSTALL_LIBDIR=lib
    -DCMAKE_C_COMPILER="${CC_BIN}"
    -DCMAKE_C_FLAGS="${BASE_CFLAGS}"
    -DCMAKE_POSITION_INDEPENDENT_CODE=ON
    -DBUILD_SHARED_LIBS=OFF
    -DOPUS_BUILD_TESTING=OFF
    -DOPUS_BUILD_PROGRAMS=OFF
    -DOPUS_INSTALL_PKG_CONFIG_MODULE=ON
  )
  if (( IS_MACOS )); then
    cmake_args+=(
      -DCMAKE_OSX_ARCHITECTURES="${HOST_ARCH}"
      -DCMAKE_OSX_DEPLOYMENT_TARGET="${DEPLOYMENT_TARGET}"
    )
  fi
  if (( IS_WINDOWS )) && [[ "${HOST_ARCH}" == "arm64" ]]; then
    cmake_args+=(-DOPUS_MAY_HAVE_NEON=ON -DOPUS_PRESUME_NEON=ON)
  fi

  echo "==> Building Opus ${OPUS_VERSION} (static)"
  cmake "${cmake_args[@]}"
  cmake --build "${opus_build_cmake}" --config Release --parallel "${JOBS}"
  cmake --install "${opus_build_cmake}" --config Release
}

build_dav1d() {
  local dav1d_src="${WORK_DIR}/src-dav1d"
  local dav1d_build="${WORK_DIR}/build-dav1d"
  local dav1d_install="${WORK_DIR}/deps-dav1d"

  fetch_and_extract_tarball \
    "dav1d-${DAV1D_VERSION}" \
    "https://github.com/videolan/dav1d/archive/refs/tags/${DAV1D_VERSION}.tar.gz" \
    "${dav1d_src}"

  local cpu_family="${HOST_ARCH}"
  if [[ "${HOST_ARCH}" == "arm64" ]]; then
    cpu_family="aarch64"
  fi
  local meson_system="darwin"
  local c_args="'-w', '-O3', '-arch', '${HOST_ARCH}', '-mmacosx-version-min=${DEPLOYMENT_TARGET}'"
  if (( IS_WINDOWS )); then
    meson_system="windows"
    c_args="'-w', '-O3'"
  fi

  local machine_file="${WORK_DIR}/dav1d-machine.ini"
  cat > "${machine_file}" <<EOF
[binaries]
c = '${CC_BIN}'
ar = '${AR_BIN}'

[built-in options]
c_args = [${c_args}]
c_link_args = [${c_args}]

[host_machine]
system = '${meson_system}'
cpu_family = '${cpu_family}'
cpu = '${HOST_ARCH}'
endian = 'little'
EOF

  rm -rf "${dav1d_build}" "${dav1d_install}"
  echo "==> Building dav1d ${DAV1D_VERSION} (static)"
  run_meson setup \
    "${dav1d_build}" \
    "${dav1d_src}" \
    --native-file "${machine_file}" \
    --prefix="${dav1d_install}" \
    --libdir=lib \
    --buildtype=release \
    --default-library=static \
    -Db_staticpic=true \
    -Denable_tools=false \
    -Denable_tests=false \
    -Denable_examples=false
  run_meson compile -C "${dav1d_build}" -j "${JOBS}"
  run_meson install -C "${dav1d_build}"
}

build_x264() {
  local x264_src="${WORK_DIR}/src-x264"
  local x264_install="${WORK_DIR}/deps-x264"

  echo "==> Staging x264 source"
  copy_source_tree "${BUILD_DEPS_DIR}/third-party/FFmpeg/x264" "${x264_src}"

  rm -rf "${x264_install}"
  echo "==> Building x264 (static, pic)"
  (
    cd "${x264_src}"
    CC="${CC_BIN}" \
    CFLAGS="${BASE_CFLAGS}" \
    LDFLAGS="${BASE_LDFLAGS}" \
    ./configure \
      --prefix="${x264_install}" \
      --disable-cli \
      --enable-pic \
      --enable-static
    make --jobs="${JOBS}"
    make install
  )
}

build_x265() {
  local x265_src="${WORK_DIR}/src-x265"
  local x265_build="${WORK_DIR}/build-x265"
  local x265_install="${WORK_DIR}/deps-x265"
  local x265_repo="${BUILD_DEPS_DIR}/third-party/FFmpeg/x265_git"

  echo "==> Staging and patching x265 source"
  copy_source_tree "${x265_repo}" "${x265_src}"
  apply_patches "${x265_src}" "${BUILD_DEPS_DIR}/patches/FFmpeg/x265_git"

  # Ensure x265's Version.cmake resolves a version tag so x265.pc is generated
  # even when the submodule is a shallow clone without tags.
  local detected_tag=""
  if detected_tag="$(git -C "${x265_repo}" describe --abbrev=0 --tags 2>/dev/null)" && [[ -n "${detected_tag}" ]]; then
    local x265_git_dir
    x265_git_dir="$(git -C "${x265_repo}" rev-parse --absolute-git-dir)"
    printf 'gitdir: %s\n' "${x265_git_dir}" > "${x265_src}/.git"
  else
    local short_sha
    short_sha="$(git -C "${x265_repo}" rev-parse --short=9 HEAD 2>/dev/null || echo '000000000')"
    cat > "${x265_src}/x265Version.txt" <<EOF
releasetag: 4.1
releasetagdistance: 0
repositorychangeset: ${short_sha}
EOF
  fi

  local hdr10_plus="OFF"
  if [[ "${HOST_ARCH}" == "x86_64" ]]; then
    hdr10_plus="ON"
  fi

  rm -rf "${x265_build}" "${x265_install}"
  mkdir -p "${x265_build}/12bit" "${x265_build}/10bit" "${x265_build}/8bit" "${x265_build}/combine"

  local x265_src_cmake
  x265_src_cmake="$(to_mixed_path "${x265_src}/source")"
  local x265_install_cmake
  x265_install_cmake="$(to_mixed_path "${x265_install}")"
  local b12_cmake
  b12_cmake="$(to_mixed_path "${x265_build}/12bit")"
  local b10_cmake
  b10_cmake="$(to_mixed_path "${x265_build}/10bit")"
  local b8_cmake
  b8_cmake="$(to_mixed_path "${x265_build}/8bit")"

  local common_args=(
    -G "${CMAKE_GENERATOR}"
    -DCMAKE_BUILD_TYPE=Release
    -DCMAKE_INSTALL_PREFIX="${x265_install_cmake}"
    -DENABLE_CLI=OFF
    -DENABLE_SHARED=OFF
    -DSTATIC_LINK_CRT=ON
    -DCMAKE_C_COMPILER="${CC_BIN}"
    -DCMAKE_CXX_COMPILER="${CXX_BIN}"
    -DCMAKE_C_FLAGS="${BASE_CFLAGS}"
    -DCMAKE_CXX_FLAGS="${BASE_CXXFLAGS}"
  )
  if (( IS_MACOS )); then
    common_args+=(
      -DCMAKE_OSX_ARCHITECTURES="${HOST_ARCH}"
      -DCMAKE_OSX_DEPLOYMENT_TARGET="${DEPLOYMENT_TARGET}"
    )
  fi

  echo "==> Building x265 (12-bit)"
  cmake -S "${x265_src_cmake}" -B "${b12_cmake}" "${common_args[@]}" \
    -DHIGH_BIT_DEPTH=ON -DMAIN12=ON -DEXPORT_C_API=OFF -DENABLE_HDR10_PLUS=OFF
  cmake --build "${b12_cmake}" --config Release --parallel "${JOBS}"

  echo "==> Building x265 (10-bit, HDR10+=${hdr10_plus})"
  cmake -S "${x265_src_cmake}" -B "${b10_cmake}" "${common_args[@]}" \
    -DHIGH_BIT_DEPTH=ON -DEXPORT_C_API=OFF -DENABLE_HDR10_PLUS="${hdr10_plus}"
  cmake --build "${b10_cmake}" --config Release --parallel "${JOBS}"

  local init_file="${x265_build}/x265-8bit-init.cmake"
  printf 'set(EXTRA_LIB "%s;%s" CACHE STRING "" FORCE)\n' \
    "${b10_cmake}/libx265.a" "${b12_cmake}/libx265.a" > "${init_file}"

  echo "==> Building x265 (8-bit, linked 10/12-bit multilib)"
  cmake -C "$(to_mixed_path "${init_file}")" -S "${x265_src_cmake}" -B "${b8_cmake}" "${common_args[@]}" \
    -DLINKED_10BIT=ON -DLINKED_12BIT=ON -DENABLE_HDR10_PLUS="${hdr10_plus}"
  cmake --build "${b8_cmake}" --config Release --parallel "${JOBS}"

  echo "==> Combining x265 8/10/12-bit archives"
  cp "${x265_build}/8bit/libx265.a" "${x265_build}/combine/libx265_main.a"
  cp "${x265_build}/10bit/libx265.a" "${x265_build}/combine/libx265_main10.a"
  cp "${x265_build}/12bit/libx265.a" "${x265_build}/combine/libx265_main12.a"
  (
    cd "${x265_build}/combine"
    if (( IS_MACOS )); then
      "${LIBTOOL_STATIC}" -static -o libx265.a libx265_main.a libx265_main10.a libx265_main12.a
    else
      cat > merge.mri <<'MRI'
CREATE libx265.a
ADDLIB libx265_main.a
ADDLIB libx265_main10.a
ADDLIB libx265_main12.a
SAVE
END
MRI
      "${AR_BIN}" -M < merge.mri
    fi
  )

  # Verify merged archive contains 10-bit and 12-bit symbols.
  local nm_flag="--defined-only"
  if (( IS_MACOS )); then
    nm_flag="-U"
  fi
  local x265_syms
  x265_syms="$("${NM_BIN}" "${nm_flag}" "${x265_build}/combine/libx265.a")"
  for depth in 10bit 12bit; do
    if ! grep -q "x265_${depth}" <<< "${x265_syms}"; then
      echo "Error: Combined libx265.a is missing x265_${depth} symbols." >&2
      exit 1
    fi
  done

  cmake --install "${b8_cmake}" --config Release
  if [[ ! -f "${x265_install}/lib/pkgconfig/x265.pc" ]]; then
    echo "Error: x265.pc was not generated at ${x265_install}/lib/pkgconfig/x265.pc" >&2
    exit 1
  fi
  if ! grep -qE '^Version:[[:space:]]*[0-9]' "${x265_install}/lib/pkgconfig/x265.pc"; then
    echo "Error: Installed x265.pc has no usable Version field." >&2
    exit 1
  fi
  if (( IS_WINDOWS )); then
    sed -i 's/-lgcc_s//g' "${x265_install}/lib/pkgconfig/x265.pc"
  fi
  cp "${x265_build}/combine/libx265.a" "${x265_install}/lib/libx265.a"
}

build_cbs() {
  local ffmpeg_src="$1"
  local out_prefix="$2"
  local cbs_build="${WORK_DIR}/build-cbs"
  local cbs_sources=(
    libavcodec/cbs.c
    libavcodec/cbs_h2645.c
    libavcodec/cbs_av1.c
    libavcodec/cbs_vp8.c
    libavcodec/cbs_vp9.c
    libavcodec/cbs_mpeg2.c
    libavcodec/cbs_jpeg.c
    libavcodec/cbs_sei.c
    libavcodec/h264_levels.c
    libavcodec/h2645_parse.c
    libavcodec/vp8data.c
    libavutil/intmath.c
  )

  rm -rf "${cbs_build}"
  mkdir -p "${cbs_build}"
  echo "==> Building libcbs.a"
  local objs=()
  local src
  for src in "${cbs_sources[@]}"; do
    local obj="${cbs_build}/$(tr '/' '_' <<< "${src}").o"
    "${CC_BIN}" \
      ${BASE_CFLAGS} \
      -fPIC \
      -Wno-incompatible-pointer-types -Wno-format -Wno-format-extra-args \
      -I"${ffmpeg_src}" \
      -c "${ffmpeg_src}/${src}" \
      -o "${obj}"
    objs+=("${obj}")
  done

  "${AR_BIN}" rcs "${out_prefix}/lib/libcbs.a" "${objs[@]}"
  "${RANLIB_BIN}" "${out_prefix}/lib/libcbs.a"

  # Install CBS headers matching third-party/build-deps/cmake/ffmpeg/ffmpeg.cmake
  local cbs_arch_path="x86"
  if [[ "${HOST_ARCH}" == "arm64" ]]; then
    cbs_arch_path="arm"
  fi

  install -m 644 "${ffmpeg_src}/config.h" "${out_prefix}/include/config.h"
  mkdir -p "${out_prefix}/include/libavcodec/hevc" "${out_prefix}/include/libavutil"
  local avcodec_headers=(
    av1.h cbs_av1.h cbs_bsf.h cbs.h cbs_h2645.h cbs_h264.h cbs_h265.h
    cbs_jpeg.h cbs_mpeg2.h cbs_sei.h cbs_vp8.h cbs_vp9.h codec_desc.h
    codec_id.h codec_par.h defs.h get_bits.h h264_levels.h h2645_parse.h
    h264.h mathops.h packet.h sei.h version_major.h vlc.h
  )
  local h
  for h in "${avcodec_headers[@]}"; do
    install -m 644 "${ffmpeg_src}/libavcodec/${h}" "${out_prefix}/include/libavcodec/${h}"
  done
  install -m 644 "${ffmpeg_src}/libavcodec/hevc/hevc.h" "${out_prefix}/include/libavcodec/hevc/hevc.h"
  for h in attributes.h attributes_internal.h intmath.h; do
    install -m 644 "${ffmpeg_src}/libavutil/${h}" "${out_prefix}/include/libavutil/${h}"
  done

  if [[ -f "${ffmpeg_src}/libavcodec/${cbs_arch_path}/mathops.h" ]]; then
    mkdir -p "${out_prefix}/include/libavcodec/${cbs_arch_path}"
    install -m 644 "${ffmpeg_src}/libavcodec/${cbs_arch_path}/mathops.h" "${out_prefix}/include/libavcodec/${cbs_arch_path}/mathops.h"
  fi
  if [[ -f "${ffmpeg_src}/libavutil/${cbs_arch_path}/asm.h" ]]; then
    mkdir -p "${out_prefix}/include/libavutil/${cbs_arch_path}"
    install -m 644 "${ffmpeg_src}/libavutil/${cbs_arch_path}/asm.h" "${out_prefix}/include/libavutil/${cbs_arch_path}/asm.h"
  fi
  if [[ -f "${ffmpeg_src}/libavutil/${cbs_arch_path}/intmath.h" ]]; then
    mkdir -p "${out_prefix}/include/libavutil/${cbs_arch_path}"
    install -m 644 "${ffmpeg_src}/libavutil/${cbs_arch_path}/intmath.h" "${out_prefix}/include/libavutil/${cbs_arch_path}/intmath.h"
  fi

  cat > "${out_prefix}/lib/pkgconfig/libcbs.pc" <<'EOF'
prefix=${pcfiledir}/../..
exec_prefix=${prefix}
libdir=${prefix}/lib
includedir=${prefix}/include

Name: build-deps
Description: Pre-built dependencies for LizardByte projects.
Version: 0.0.0
Cflags: -I"${includedir}"
Libs: -L"${libdir}" -lcbs
EOF
}

build_player_profile() {
  local out_prefix="${OUTPUT_DIR}/ffmpeg-player"
  local stage_prefix="${WORK_DIR}/stage-player"
  local ffmpeg_src="${WORK_DIR}/src-ffmpeg-player"

  echo "============================================================"
  echo "==> Building trimmed FFmpeg profile: player -> ${out_prefix}"
  echo "============================================================"

  build_dav1d
  build_opus

  echo "==> Staging and patching FFmpeg source (player)"
  copy_source_tree "${BUILD_DEPS_DIR}/third-party/FFmpeg/FFmpeg" "${ffmpeg_src}"
  apply_patches "${ffmpeg_src}" "${BUILD_DEPS_DIR}/patches/FFmpeg/FFmpeg/libavutil"

  rm -rf "${stage_prefix}" "${out_prefix}"
  mkdir -p "${stage_prefix}" "${out_prefix}"

  local dep_dav1d="${WORK_DIR}/deps-dav1d"
  local dep_opus="${WORK_DIR}/deps-opus"
  local pkg_config_path="${dep_dav1d}/lib/pkgconfig:${dep_opus}/lib/pkgconfig"

  local configure_args=(
    --prefix="${stage_prefix}"
    --cc="${CC_BIN}"
    --cxx="${CXX_BIN}"
    --ar="${AR_BIN}"
    --ranlib="${RANLIB_BIN}"
    --pkg-config="$(command -v pkg-config)"
    --pkg-config-flags=--static
    --extra-cflags="${BASE_CFLAGS} -I${dep_dav1d}/include"
    --extra-cxxflags="${BASE_CXXFLAGS}"
    --extra-ldflags="${BASE_LDFLAGS} -L${dep_dav1d}/lib"
    --extra-libs="${BASE_EXTRA_LIBS}"
    --disable-all
    --disable-autodetect
    --disable-iconv
    --disable-network
    --disable-doc
    --disable-programs
    --disable-debug
    --enable-static
    --disable-shared
    --enable-avcodec
    --enable-avutil
    --enable-swscale
    --enable-libdav1d
    --enable-decoder=h264,hevc,av1,libdav1d
    --enable-parser=h264,hevc,av1
  )

  if (( IS_MACOS )); then
    configure_args+=(
      --enable-videotoolbox
      --enable-hwaccel=h264_videotoolbox,hevc_videotoolbox,av1_videotoolbox
    )
  else
    configure_args+=(
      --enable-d3d11va
      --enable-hwaccel=h264_d3d11va,h264_d3d11va2,hevc_d3d11va,hevc_d3d11va2,av1_d3d11va,av1_d3d11va2
    )
  fi

  echo "==> Configuring FFmpeg (player)"
  (
    cd "${ffmpeg_src}"
    PKG_CONFIG_PATH="${pkg_config_path}" ./configure "${configure_args[@]}"
    make --jobs="${JOBS}"
    make install
  )

  mkdir -p "${out_prefix}/include" "${out_prefix}/lib/pkgconfig" \
    "${out_prefix}/share/licenses/ffmpeg" \
    "${out_prefix}/share/licenses/dav1d" \
    "${out_prefix}/share/licenses/opus"

  cp -R "${stage_prefix}/include/." "${out_prefix}/include/"
  cp -R "${stage_prefix}/lib/." "${out_prefix}/lib/"

  # Bundle dav1d & opus static archives, headers, and pkg-config metadata.
  cp -R "${dep_dav1d}/include/dav1d" "${out_prefix}/include/"
  cp "${dep_dav1d}/lib/libdav1d.a" "${out_prefix}/lib/"
  cp "${dep_dav1d}/lib/pkgconfig/dav1d.pc" "${out_prefix}/lib/pkgconfig/"

  cp -R "${dep_opus}/include/opus" "${out_prefix}/include/"
  cp "${dep_opus}/lib/libopus.a" "${out_prefix}/lib/"
  cp "${dep_opus}/lib/pkgconfig/opus.pc" "${out_prefix}/lib/pkgconfig/"

  cp "${ffmpeg_src}/COPYING.LGPLv2.1" "${out_prefix}/share/licenses/ffmpeg/"
  [[ -f "${WORK_DIR}/src-dav1d/COPYING" ]] && cp "${WORK_DIR}/src-dav1d/COPYING" "${out_prefix}/share/licenses/dav1d/"
  [[ -f "${WORK_DIR}/src-opus/COPYING" ]] && cp "${WORK_DIR}/src-opus/COPYING" "${out_prefix}/share/licenses/opus/"

  relocate_pkgconfig "${out_prefix}" \
    "${stage_prefix}" "$(to_mixed_path "${stage_prefix}")" \
    "${dep_dav1d}" "$(to_mixed_path "${dep_dav1d}")" \
    "${dep_opus}" "$(to_mixed_path "${dep_opus}")"

  if ! verify_profile_prefix player "${out_prefix}" || ! verify_pkgconfig_relocatable player "${out_prefix}"; then
    echo "Error: Verification failed for player profile at ${out_prefix}" >&2
    exit 1
  fi

  if [[ -n "${STAMP}" ]]; then
    printf '%s\n' "${STAMP}" > "${out_prefix}/.build-stamp"
  fi
  echo "==> Built trimmed FFmpeg player profile at ${out_prefix}"
}

build_sunshine_profile() {
  local out_prefix="${OUTPUT_DIR}/ffmpeg-sunshine"
  local stage_prefix="${WORK_DIR}/stage-sunshine"
  local ffmpeg_src="${WORK_DIR}/src-ffmpeg-sunshine"

  echo "============================================================"
  echo "==> Building trimmed FFmpeg profile: sunshine -> ${out_prefix}"
  echo "============================================================"

  build_x264
  build_x265
  build_opus

  echo "==> Staging and patching FFmpeg source (sunshine)"
  copy_source_tree "${BUILD_DEPS_DIR}/third-party/FFmpeg/FFmpeg" "${ffmpeg_src}"
  apply_patches "${ffmpeg_src}" \
    "${BUILD_DEPS_DIR}/patches/FFmpeg/FFmpeg/cbs" \
    "${BUILD_DEPS_DIR}/patches/FFmpeg/FFmpeg/libavutil" \
    "${BUILD_DEPS_DIR}/patches/FFmpeg/FFmpeg/x264" \
    "${BUILD_DEPS_DIR}/patches/FFmpeg/FFmpeg/x265"

  rm -rf "${stage_prefix}" "${out_prefix}"
  mkdir -p "${stage_prefix}" "${out_prefix}"

  local dep_x264="${WORK_DIR}/deps-x264"
  local dep_x265="${WORK_DIR}/deps-x265"
  local dep_opus="${WORK_DIR}/deps-opus"
  local dep_amf="${WORK_DIR}/deps-amf"
  local pkg_config_path="${dep_x264}/lib/pkgconfig:${dep_x265}/lib/pkgconfig:${dep_opus}/lib/pkgconfig"

  local extra_cflags="${BASE_CFLAGS} -I${dep_x264}/include -I${dep_x265}/include"
  local extra_ldflags="${BASE_LDFLAGS} -L${dep_x264}/lib -L${dep_x265}/lib"
  local extra_libs="${BASE_EXTRA_LIBS}"

  if (( IS_WINDOWS )); then
    rm -rf "${dep_amf}"
    mkdir -p "${dep_amf}/include/AMF"
    cp -R "${BUILD_DEPS_DIR}/third-party/FFmpeg/AMF/amf/public/include/." "${dep_amf}/include/AMF/"
    extra_cflags+=" -I${dep_amf}/include"
    # Static oneVPL is implemented in C++; FFmpeg probes it with the C compiler.
    extra_libs+=" -lstdc++"
    if [[ -n "${PKG_CONFIG_PATH:-}" ]]; then
      pkg_config_path="${pkg_config_path}:${PKG_CONFIG_PATH}"
    fi
  fi

  local configure_args=(
    --prefix="${stage_prefix}"
    --cc="${CC_BIN}"
    --cxx="${CXX_BIN}"
    --ar="${AR_BIN}"
    --ranlib="${RANLIB_BIN}"
    --pkg-config="$(command -v pkg-config)"
    --pkg-config-flags=--static
    --extra-cflags="${extra_cflags}"
    --extra-cxxflags="${BASE_CXXFLAGS}"
    --extra-ldflags="${extra_ldflags}"
    --extra-libs="${extra_libs}"
    --disable-all
    --disable-autodetect
    --disable-iconv
    --disable-network
    --disable-doc
    --disable-programs
    --disable-debug
    --enable-static
    --disable-shared
    --enable-gpl
    --enable-avcodec
    --enable-avutil
    --enable-swscale
    --enable-bsfs
    --enable-libx264
    --enable-encoder=libx264
    --enable-libx265
    --enable-encoder=libx265
    --enable-decoder=hevc
  )

  if (( IS_WINDOWS )); then
    configure_args+=(
      --enable-d3d11va
      --enable-libvpl
      --enable-amf
      --enable-mediafoundation
      --enable-encoder=h264_qsv,hevc_qsv,av1_qsv,h264_amf,hevc_amf,av1_amf,h264_mf,hevc_mf,av1_mf
    )
  fi

  echo "==> Configuring FFmpeg (sunshine)"
  (
    cd "${ffmpeg_src}"
    PKG_CONFIG_PATH="${pkg_config_path}" ./configure "${configure_args[@]}"
    make --jobs="${JOBS}"
    make install
  )

  mkdir -p "${out_prefix}/include" "${out_prefix}/lib/pkgconfig" \
    "${out_prefix}/share/licenses/ffmpeg" \
    "${out_prefix}/share/licenses/x264" \
    "${out_prefix}/share/licenses/x265" \
    "${out_prefix}/share/licenses/opus"

  cp -R "${stage_prefix}/include/." "${out_prefix}/include/"
  cp -R "${stage_prefix}/lib/." "${out_prefix}/lib/"

  # Bundle x264, x265, and opus static archives, headers, and pkg-config metadata.
  cp "${dep_x264}/include/x264.h" "${dep_x264}/include/x264_config.h" "${out_prefix}/include/"
  cp "${dep_x264}/lib/libx264.a" "${out_prefix}/lib/"
  cp "${dep_x264}/lib/pkgconfig/x264.pc" "${out_prefix}/lib/pkgconfig/"

  cp "${dep_x265}/include/x265.h" "${dep_x265}/include/x265_config.h" "${out_prefix}/include/"
  cp "${dep_x265}/lib/libx265.a" "${out_prefix}/lib/"
  cp "${dep_x265}/lib/pkgconfig/x265.pc" "${out_prefix}/lib/pkgconfig/"

  cp -R "${dep_opus}/include/opus" "${out_prefix}/include/"
  cp "${dep_opus}/lib/libopus.a" "${out_prefix}/lib/"
  cp "${dep_opus}/lib/pkgconfig/opus.pc" "${out_prefix}/lib/pkgconfig/"

  if (( IS_WINDOWS )); then
    mkdir -p "${out_prefix}/include/AMF" "${out_prefix}/share/licenses/amf" "${out_prefix}/share/licenses/vpl"
    cp -R "${dep_amf}/include/AMF/." "${out_prefix}/include/AMF/"
    [[ -f "${BUILD_DEPS_DIR}/third-party/FFmpeg/AMF/LICENSE.txt" ]] && \
      cp "${BUILD_DEPS_DIR}/third-party/FFmpeg/AMF/LICENSE.txt" "${out_prefix}/share/licenses/amf/"
    if [[ ! -f "${MINGW_PREFIX}/lib/libvpl.a" ]]; then
      echo "Error: Missing static libvpl.a at ${MINGW_PREFIX}/lib/libvpl.a" >&2
      exit 1
    fi
    cp "${MINGW_PREFIX}/lib/libvpl.a" "${out_prefix}/lib/"
    if [[ -d "${MINGW_PREFIX}/share/licenses/libvpl" ]]; then
      cp -R "${MINGW_PREFIX}/share/licenses/libvpl/." "${out_prefix}/share/licenses/vpl/"
    fi
  fi

  build_cbs "${ffmpeg_src}" "${out_prefix}"

  cp "${ffmpeg_src}/COPYING.LGPLv2.1" "${ffmpeg_src}/COPYING.GPLv2" "${out_prefix}/share/licenses/ffmpeg/"
  [[ -f "${WORK_DIR}/src-x264/COPYING" ]] && cp "${WORK_DIR}/src-x264/COPYING" "${out_prefix}/share/licenses/x264/"
  [[ -f "${WORK_DIR}/src-x265/COPYING" ]] && cp "${WORK_DIR}/src-x265/COPYING" "${out_prefix}/share/licenses/x265/"
  [[ -f "${WORK_DIR}/src-opus/COPYING" ]] && cp "${WORK_DIR}/src-opus/COPYING" "${out_prefix}/share/licenses/opus/"

  relocate_pkgconfig "${out_prefix}" \
    "${stage_prefix}" "$(to_mixed_path "${stage_prefix}")" \
    "${dep_x264}" "$(to_mixed_path "${dep_x264}")" \
    "${dep_x265}" "$(to_mixed_path "${dep_x265}")" \
    "${dep_opus}" "$(to_mixed_path "${dep_opus}")"

  if ! verify_profile_prefix sunshine "${out_prefix}" || ! verify_pkgconfig_relocatable sunshine "${out_prefix}"; then
    echo "Error: Verification failed for sunshine profile at ${out_prefix}" >&2
    exit 1
  fi

  if [[ -n "${STAMP}" ]]; then
    printf '%s\n' "${STAMP}" > "${out_prefix}/.build-stamp"
  fi
  echo "==> Built trimmed FFmpeg sunshine profile at ${out_prefix}"
}

if (( NEED_PLAYER )); then
  build_player_profile
fi
if (( NEED_SUNSHINE )); then
  build_sunshine_profile
fi

if (( CLEANUP_WORK_DIR )); then
  rm -rf "${WORK_DIR}"
  CLEANUP_WORK_DIR=0
fi

# Re-verify installed pkg-config metadata after removing WORK_DIR so no dangling
# staging paths can slip through into the cached prefixes.
if (( NEED_PLAYER )); then
  if ! verify_pkgconfig_relocatable player "${OUTPUT_DIR}/ffmpeg-player"; then
    echo "Error: Post-cleanup pkg-config verification failed for player profile." >&2
    exit 1
  fi
fi
if (( NEED_SUNSHINE )); then
  if ! verify_pkgconfig_relocatable sunshine "${OUTPUT_DIR}/ffmpeg-sunshine"; then
    echo "Error: Post-cleanup pkg-config verification failed for sunshine profile." >&2
    exit 1
  fi
fi

echo "==> Done."
