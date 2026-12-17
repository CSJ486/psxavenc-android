#!/usr/bin/env bash
# ==============================================================================
# Cross-compile FFmpeg for Android NDK (arm64-v8a, armeabi-v7a, x86_64)
# Outputs headers and shared .so libraries into:
#   app/src/main/cpp/ffmpeg/${ANDROID_ABI}/{include,lib}
# And copies runtime .so libraries into:
#   app/src/main/jniLibs/${ANDROID_ABI}/
#
# Requirements:
#   - Android NDK r25+ (ANDROID_NDK_HOME or ANDROID_NDK_ROOT set)
#   - Standard build tools: curl/wget, tar, make, pkg-config
#
# Usage:
#   ANDROID_NDK_HOME=/path/to/ndk ./scripts/build_ffmpeg_android.sh
#   Optional env overrides:
#     FFMPEG_VERSION=7.1.1
#     API_LEVEL=24
#     ABIS="arm64-v8a armeabi-v7a x86_64"
#     JOBS=8
# ==============================================================================
set -euo pipefail

SCRIPT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
PROJECT_ROOT="$(cd "${SCRIPT_DIR}/.." && pwd)"

FFMPEG_VERSION="${FFMPEG_VERSION:-7.1.1}"
API_LEVEL="${API_LEVEL:-24}"
ABIS="${ABIS:-arm64-v8a armeabi-v7a x86_64}"
JOBS="${JOBS:-$(nproc 2>/dev/null || sysctl -n hw.ncpu 2>/dev/null || echo 4)}"

NDK="${ANDROID_NDK_HOME:-${ANDROID_NDK_ROOT:-}}"
if [[ -z "${NDK}" ]]; then
  # Attempt standard Android SDK locations
  SDK_ROOT="${ANDROID_SDK_ROOT:-${ANDROID_HOME:-}}"
  if [[ -n "${SDK_ROOT}" && -d "${SDK_ROOT}/ndk" ]]; then
    NDK="$(find "${SDK_ROOT}/ndk" -maxdepth 1 -mindepth 1 -type d | sort -V | tail -n 1)"
  fi
fi

if [[ -z "${NDK}" || ! -d "${NDK}" ]]; then
  echo "ERROR: Android NDK not found. Set ANDROID_NDK_HOME=/path/to/android-ndk" >&2
  exit 1
fi

HOST_OS="$(uname -s | tr '[:upper:]' '[:lower:]')"
HOST_ARCH="$(uname -m)"
case "${HOST_OS}-${HOST_ARCH}" in
  linux-x86_64)   HOST_TAG="linux-x86_64" ;;
  darwin-arm64)   HOST_TAG="darwin-x86_64" ;;
  darwin-x86_64)  HOST_TAG="darwin-x86_64" ;;
  *)
    echo "ERROR: Unsupported host platform ${HOST_OS}-${HOST_ARCH}" >&2
    exit 1
    ;;
esac

# Prefer darwin-arm64 prebuilt if present on Apple Silicon NDK r26+
if [[ "${HOST_OS}" == "darwin" && -d "${NDK}/toolchains/llvm/prebuilt/darwin-arm64" ]]; then
  HOST_TAG="darwin-arm64"
fi

TOOLCHAIN="${NDK}/toolchains/llvm/prebuilt/${HOST_TAG}"
if [[ ! -d "${TOOLCHAIN}" ]]; then
  echo "ERROR: NDK LLVM toolchain not found at ${TOOLCHAIN}" >&2
  exit 1
fi

WORK_DIR="${PROJECT_ROOT}/build/ffmpeg-android-build"
SRC_ARCHIVE="${WORK_DIR}/ffmpeg-${FFMPEG_VERSION}.tar.xz"
SRC_ARCHIVE_GZ="${WORK_DIR}/ffmpeg-${FFMPEG_VERSION}.tar.gz"
SRC_DIR="${WORK_DIR}/ffmpeg-${FFMPEG_VERSION}"
OUTPUT_BASE="${PROJECT_ROOT}/app/src/main/cpp/ffmpeg"
JNILIBS_BASE="${PROJECT_ROOT}/app/src/main/jniLibs"

mkdir -p "${WORK_DIR}"

if [[ ! -f "${SRC_DIR}/configure" ]]; then
  ARCHIVE_TO_USE=""
  if [[ -f "${SRC_ARCHIVE}" ]]; then
    ARCHIVE_TO_USE="${SRC_ARCHIVE}"
  elif [[ -f "${SRC_ARCHIVE_GZ}" ]]; then
    ARCHIVE_TO_USE="${SRC_ARCHIVE_GZ}"
  else
    echo ">>> Downloading FFmpeg ${FFMPEG_VERSION}..."
    FFMPEG_URL="https://ffmpeg.org/releases/ffmpeg-${FFMPEG_VERSION}.tar.xz"
    FFMPEG_FALLBACK_URL="https://github.com/FFmpeg/FFmpeg/archive/refs/tags/n${FFMPEG_VERSION}.tar.gz"
    if curl -fSL --retry 3 "${FFMPEG_URL}" -o "${SRC_ARCHIVE}" 2>/dev/null; then
      echo "Downloaded from ffmpeg.org."
      ARCHIVE_TO_USE="${SRC_ARCHIVE}"
    elif curl -fSL --retry 3 "${FFMPEG_FALLBACK_URL}" -o "${SRC_ARCHIVE_GZ}" 2>/dev/null; then
      echo "Downloaded from GitHub release mirror."
      ARCHIVE_TO_USE="${SRC_ARCHIVE_GZ}"
    elif wget -O "${SRC_ARCHIVE}" "${FFMPEG_URL}" 2>/dev/null; then
      echo "Downloaded via wget."
      ARCHIVE_TO_USE="${SRC_ARCHIVE}"
    else
      rm -f "${SRC_ARCHIVE}" "${SRC_ARCHIVE_GZ}"
      echo "ERROR: Failed to download FFmpeg ${FFMPEG_VERSION}." >&2
      exit 1
    fi
  fi

  echo ">>> Extracting FFmpeg ${FFMPEG_VERSION}..."
  UNPACK_DIR="${WORK_DIR}/unpack"
  rm -rf "${UNPACK_DIR}" "${SRC_DIR}"
  mkdir -p "${UNPACK_DIR}"
  tar -xf "${ARCHIVE_TO_USE}" -C "${UNPACK_DIR}"
  EXTRACTED_SUBDIR="$(find "${UNPACK_DIR}" -maxdepth 1 -mindepth 1 -type d \( -name "*ffmpeg*" -o -name "*FFmpeg*" \) | head -n 1)"
  if [[ -n "${EXTRACTED_SUBDIR}" && -f "${EXTRACTED_SUBDIR}/configure" ]]; then
    mv "${EXTRACTED_SUBDIR}" "${SRC_DIR}"
  fi
  rm -rf "${UNPACK_DIR}"

  if [[ ! -f "${SRC_DIR}/configure" ]]; then
    rm -rf "${SRC_DIR}"
    echo "ERROR: Failed to locate configure script after extracting FFmpeg ${FFMPEG_VERSION}." >&2
    exit 1
  fi
fi

# Patch FFmpeg configure so shared libraries emit unversioned SONAMEs (lib*.so)
# because Android's dynamic linker cannot load versioned .so.<major> symlinks inside APKs.
build_abi() {
  local ABI="$1"
  local ARCH=""
  local CPU=""
  local TRIPLE=""
  local CLANG_TRIPLE=""
  local EXTRA_CFLAGS="-O3 -fPIC -DANDROID"
  local EXTRA_LDFLAGS="-Wl,-z,max-page-size=16384"
  local EXTRA_CONF=()

  case "${ABI}" in
    arm64-v8a)
      ARCH="aarch64"
      CPU="armv8-a"
      TRIPLE="aarch64-linux-android"
      CLANG_TRIPLE="aarch64-linux-android${API_LEVEL}"
      ;;
    armeabi-v7a)
      ARCH="arm"
      CPU="armv7-a"
      TRIPLE="arm-linux-androideabi"
      CLANG_TRIPLE="armv7a-linux-androideabi${API_LEVEL}"
      EXTRA_CFLAGS="${EXTRA_CFLAGS} -march=armv7-a -mfloat-abi=softfp -mfpu=neon -mthumb"
      # Disable hand-written ARM asm to avoid DT_TEXTREL rejections on Android API 23+
      EXTRA_CONF+=(--disable-asm)
      ;;
    x86_64)
      ARCH="x86_64"
      CPU="x86-64"
      TRIPLE="x86_64-linux-android"
      CLANG_TRIPLE="x86_64-linux-android${API_LEVEL}"
      EXTRA_CFLAGS="${EXTRA_CFLAGS} -march=x86-64 -msse4.2 -mpopcnt"
      # Disable x86asm so builds succeed cleanly without external nasm/yasm
      EXTRA_CONF+=(--disable-x86asm)
      ;;
    *)
      echo "ERROR: Unsupported ABI: ${ABI}" >&2
      exit 1
      ;;
  esac

  local CC="${TOOLCHAIN}/bin/${CLANG_TRIPLE}-clang"
  local CXX="${TOOLCHAIN}/bin/${CLANG_TRIPLE}-clang++"
  local AR="${TOOLCHAIN}/bin/llvm-ar"
  local NM="${TOOLCHAIN}/bin/llvm-nm"
  local RANLIB="${TOOLCHAIN}/bin/llvm-ranlib"
  local STRIP="${TOOLCHAIN}/bin/llvm-strip"
  local SYSROOT="${TOOLCHAIN}/sysroot"

  local BUILD_DIR="${WORK_DIR}/build-${ABI}"
  local PREFIX="${OUTPUT_BASE}/${ABI}"
  local JNILIBS_DIR="${JNILIBS_BASE}/${ABI}"

  echo "======================================================================"
  echo ">>> Building FFmpeg ${FFMPEG_VERSION} for ${ABI} (API ${API_LEVEL})"
  echo ">>> Output prefix: ${PREFIX}"
  echo "======================================================================"

  rm -rf "${BUILD_DIR}" "${PREFIX}"
  mkdir -p "${BUILD_DIR}" "${PREFIX}" "${JNILIBS_DIR}"

  pushd "${BUILD_DIR}" >/dev/null

  "${SRC_DIR}/configure" \
    --prefix="${PREFIX}" \
    --target-os=android \
    --arch="${ARCH}" \
    --cpu="${CPU}" \
    --enable-cross-compile \
    --sysroot="${SYSROOT}" \
    --cc="${CC}" \
    --cxx="${CXX}" \
    --ar="${AR}" \
    --nm="${NM}" \
    --ranlib="${RANLIB}" \
    --strip="${STRIP}" \
    --enable-shared \
    --disable-static \
    --enable-pic \
    --enable-small \
    --disable-debug \
    --disable-programs \
    --disable-ffmpeg \
    --disable-ffplay \
    --disable-ffprobe \
    --disable-doc \
    --disable-htmlpages \
    --disable-manpages \
    --disable-podpages \
    --disable-txtpages \
    --disable-avdevice \
    --disable-avfilter \
    --disable-postproc \
    --disable-network \
    --disable-encoders \
    --enable-encoder=mjpeg \
    --enable-encoder=mpeg4 \
    --enable-encoder=ffv1 \
    --enable-encoder=pcm_s16le \
    --disable-muxers \
    --enable-muxer=avi \
    --enable-muxer=wav \
    --disable-devices \
    --disable-filters \
    --disable-protocols \
    --enable-protocol=file \
    --enable-protocol=pipe \
    --enable-avformat \
    --enable-avcodec \
    --enable-avutil \
    --enable-swresample \
    --enable-swscale \
    --enable-demuxers \
    --enable-decoders \
    --enable-parsers \
    --enable-zlib \
    --disable-vulkan \
    --disable-mediacodec \
    --extra-cflags="${EXTRA_CFLAGS}" \
    --extra-ldflags="${EXTRA_LDFLAGS}" \
    "${EXTRA_CONF[@]}"

  # Force unversioned SONAMEs on Android (libavcodec.so instead of libavcodec.so.61)
  make -j"${JOBS}" \
    SLIBNAME_WITH_MAJOR='$(SLIBNAME)' \
    LIB_INSTALL_EXTRA_CMD='$$(RANLIB) "$(LIBDIR)/$(LIBNAME)"' \
    SLIB_INSTALL_NAME='$(SLIBNAME)' \
    SLIB_INSTALL_LINKS=''

  make install \
    SLIBNAME_WITH_MAJOR='$(SLIBNAME)' \
    LIB_INSTALL_EXTRA_CMD='$$(RANLIB) "$(LIBDIR)/$(LIBNAME)"' \
    SLIB_INSTALL_NAME='$(SLIBNAME)' \
    SLIB_INSTALL_LINKS=''

  popd >/dev/null

  # Remove any stray versioned symlinks and copy unversioned .so libraries into jniLibs
  for LIB in libavutil libswresample libswscale libavcodec libavformat; do
    if [[ ! -f "${PREFIX}/lib/${LIB}.so" ]]; then
      echo "ERROR: Expected ${PREFIX}/lib/${LIB}.so was not produced!" >&2
      exit 1
    fi
    "${STRIP}" --strip-unneeded "${PREFIX}/lib/${LIB}.so" || true
    cp -f "${PREFIX}/lib/${LIB}.so" "${JNILIBS_DIR}/${LIB}.so"
  done

  echo ">>> Finished ${ABI}: headers in ${PREFIX}/include, libs in ${PREFIX}/lib and ${JNILIBS_DIR}"
}

for ABI in ${ABIS}; do
  build_abi "${ABI}"
done

echo "======================================================================"
echo "All FFmpeg Android builds completed successfully!"
echo "Headers & link libs: ${OUTPUT_BASE}/<abi>/"
echo "APK runtime libs:    ${JNILIBS_BASE}/<abi>/"
echo "======================================================================"
