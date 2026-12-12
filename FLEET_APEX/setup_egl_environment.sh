#!/usr/bin/env bash
# v0.7.8.1 - fetch a self-contained, unprivileged EGL + GLES Mesa tree.
#
# The graphics harness needs EGL and GLESv2 headers and libraries. This machine
# has no root, so the packages are downloaded from the distribution archive and
# unpacked into $MESA_ROOT with dpkg-deb. Nothing is installed system-wide and
# nothing outside $MESA_ROOT is touched.
#
# The result is a SOFTWARE renderer (llvmpipe / swrast). It exists to exercise
# the project's shaders and API usage, not to model any phone GPU.
set -uo pipefail
MESA_ROOT="${MESA_ROOT:-/tmp/mesa}"
# ONE suite only. Mixing the release and the updates suite produced a Mesa tree
# whose DRI driver was newer than its EGL library (a missing libgallium), which
# fails at eglInitialize with no useful message.
SUITES="${SUITES:-noble}"
ARCHIVE="${ARCHIVE:-http://archive.ubuntu.com/ubuntu}"
DEBS="${DEBS:-/tmp/mesa-debs}"
IDX="${IDX:-/tmp/mesa-index}"

PACKAGES="
libegl1 libegl-mesa0 libegl-dev libgles2 libgles-dev libgl1-mesa-dri libglapi-mesa
libgbm1 libllvm17t64 libdrm2 libdrm-radeon1 libdrm-amdgpu1 libdrm-nouveau2 libdrm-intel1
libexpat1 libzstd1 libpciaccess0 libglvnd0 libglvnd-dev libopengl0
libxcb1 libxcb-dri2-0 libxcb-dri3-0 libxcb-randr0 libxcb-xfixes0 libxcb-present0
libxcb-sync1 libxcb-shm0 libxcb-glx0 libxshmfence1 libx11-xcb1 libxau6 libxdmcp6
libwayland-client0 libwayland-server0 libsensors5 libudev1
"

if [ -f "$MESA_ROOT/usr/include/EGL/egl.h" ] &&
   [ -f "$MESA_ROOT/usr/lib/x86_64-linux-gnu/libEGL_mesa.so.0" ]; then
  echo "EGL environment already present in $MESA_ROOT"
  exit 0
fi

mkdir -p "$MESA_ROOT" "$DEBS" "$IDX"
for suite in $SUITES; do
  if [ ! -f "$IDX/$suite.gz" ]; then
    echo "index: $suite"
    curl -sS -o "$IDX/$suite.gz" "$ARCHIVE/dists/$suite/main/binary-amd64/Packages.gz" || {
      echo "cannot download the $suite package index"; exit 1; }
  fi
done

filename_of() {
  zcat "$IDX"/*.gz | awk -v P="$1" '
    BEGIN { RS = ""; FS = "\n" }
    { pkg = ""; file = ""
      for (i = 1; i <= NF; i++) {
        if ($i ~ /^Package: /) pkg = substr($i, 10)
        if ($i ~ /^Filename: /) file = substr($i, 11)
      }
      if (pkg == P) { print file; exit }
    }'
}

failed=0
for pkg in $PACKAGES; do
  file=$(filename_of "$pkg")
  if [ -z "$file" ]; then
    # Optional packages may be absent on some architectures; that is a note, not
    # a failure, as long as the driver and the loader are present.
    echo "note: package not in index: $pkg"
    continue
  fi
  deb="$DEBS/$(basename "$file")"
  if [ ! -f "$deb" ]; then
    curl -sS -o "$deb" "$ARCHIVE/$file" || { echo "download failed: $pkg"; failed=1; continue; }
  fi
  dpkg-deb -x "$deb" "$MESA_ROOT" || { echo "extract failed: $pkg"; failed=1; }
done

# khrplatform.h is not shipped in every package set; take it from the Khronos
# EGL registry, which is the canonical source.
mkdir -p "$MESA_ROOT/usr/include/KHR"
if [ ! -f "$MESA_ROOT/usr/include/KHR/khrplatform.h" ]; then
  curl -sS -o "$MESA_ROOT/usr/include/KHR/khrplatform.h" \
    "https://raw.githubusercontent.com/KhronosGroup/EGL-Registry/main/api/KHR/khrplatform.h" ||
    echo "warning: khrplatform.h not fetched"
fi

if [ ! -f "$MESA_ROOT/usr/lib/x86_64-linux-gnu/dri/swrast_dri.so" ]; then
  echo "no swrast driver after extraction"
  exit 1
fi

echo "EGL environment ready in $MESA_ROOT"
exit $failed
