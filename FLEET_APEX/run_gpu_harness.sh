#!/usr/bin/env bash
# v0.7.8.1 graphics harness runner.
#
# Builds and runs tests/gpu_harness_egl.cpp against a REAL OpenGL ES context on
# this host. The context is a software rasteriser (Mesa llvmpipe) or whatever
# the host offers - it is NOT a phone and NOT a Mali GPU. See
# docs/V0.7.8.1_GRAPHICS_TEST_MATRIX.md for what a pass does and does not mean.
#
# Requirements (all optional, the script reports what is missing):
#   - EGL + GLESv2 headers and libraries
#   - Mesa's swrast DRI driver, for a GPU-less host
#
# MESA_ROOT may point at an extracted Mesa tree (usr/include, usr/lib/...).
set -uo pipefail
ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
MOD="$ROOT/geode-mod"
MESA_ROOT="${MESA_ROOT:-/tmp/mesa}"
OUT="${TMPDIR:-/tmp}/apex_gpu_harness"
mkdir -p "$OUT"

INCLUDES=()
LIBDIRS=()
if [ ! -f "$MESA_ROOT/usr/include/EGL/egl.h" ]; then
  echo "=== no EGL headers in $MESA_ROOT - fetching the unprivileged Mesa tree ==="
  MESA_ROOT="$MESA_ROOT" bash "$ROOT/setup_egl_environment.sh" || {
    echo "The EGL environment could not be prepared. The graphics harness needs an"
    echo "EGL + GLESv2 driver on this host; see docs/V0.7.8.1_GRAPHICS_TEST_MATRIX.md."
    exit 3
  }
fi
if [ -d "$MESA_ROOT/usr/include/EGL" ]; then
  INCLUDES+=("-I$MESA_ROOT/usr/include")
  LIBDIRS+=("-L$MESA_ROOT/usr/lib/x86_64-linux-gnu" "-Wl,-rpath,$MESA_ROOT/usr/lib/x86_64-linux-gnu")
  export LD_LIBRARY_PATH="$MESA_ROOT/usr/lib/x86_64-linux-gnu${LD_LIBRARY_PATH:+:$LD_LIBRARY_PATH}"
  export LIBGL_DRIVERS_PATH="$MESA_ROOT/usr/lib/x86_64-linux-gnu/dri"
  if [ -f "$MESA_ROOT/usr/share/glvnd/egl_vendor.d/50_mesa.json" ]; then
    export __EGL_VENDOR_LIBRARY_FILENAMES="$MESA_ROOT/usr/share/glvnd/egl_vendor.d/50_mesa.json"
  fi
fi

# A headless host has no DRM device. The surfaceless platform plus a software
# rasteriser is the only configuration that works there; both are requested
# explicitly so the run does not silently depend on a display server.
export EGL_PLATFORM="${EGL_PLATFORM:-surfaceless}"
export LIBGL_ALWAYS_SOFTWARE="${LIBGL_ALWAYS_SOFTWARE:-1}"

SRC="$MOD/tests/gpu_harness_egl.cpp"
RENDERER_SRC="
  $MOD/src/Engine/Renderer/RenderTypes.cpp
  $MOD/src/Engine/Renderer/RenderDescriptorDatabase.cpp
  $MOD/src/Engine/Renderer/BatchLayout.cpp
  $MOD/src/Engine/Renderer/DynamicStateBridge.cpp
  $MOD/src/Engine/Renderer/CpuReferenceRenderer.cpp
  $MOD/src/Engine/Renderer/RenderParity.cpp
  $MOD/src/Engine/Renderer/GpuCapabilityProbe.cpp
  $MOD/src/Engine/Renderer/GlesApi.cpp
  $MOD/src/Engine/Renderer/GlesComputeBackend.cpp
  $MOD/src/Engine/Renderer/ComputeScheduler.cpp
  $MOD/src/Engine/Renderer/GlesDiagnostics.cpp
  $MOD/src/Engine/Renderer/EglContextQuery.cpp
  $MOD/src/Engine/Renderer/CocosBatchAdapter.cpp
  $MOD/src/Engine/Renderer/BatchObservation.cpp
  $MOD/src/Engine/Renderer/BatchOwnership.cpp
  $MOD/src/Engine/Renderer/ShadowRenderer.cpp
  $MOD/src/Engine/Renderer/RendererBackendSelection.cpp
  $MOD/src/Engine/Renderer/RendererBenchmark.cpp
"

echo "=== builder: ${CC:-g++} ==="
if ! ${CC:-g++} -std=c++17 -O1 -g -Wall -Wextra -Werror \
     "-I$MOD/include" "-I$MOD/include/Engine" "${INCLUDES[@]}" \
     $RENDERER_SRC "$SRC" -o "$OUT/gpu_harness" "${LIBDIRS[@]}" \
     -lEGL -lGLESv2 -lGLdispatch -ldl > "$OUT/build.log" 2>&1; then
  echo "BUILD FAILED"
  sed -n '1,40p' "$OUT/build.log"
  exit 2
fi

echo "=== run ==="
"$OUT/gpu_harness"
rc=$?
echo "=== exit code: $rc ==="
exit $rc
