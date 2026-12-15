#!/usr/bin/env bash
# v0.7.8.1 - sanitizer run for the render core.
#
# Builds the renderer translation units and the render core tests with
# AddressSanitizer + UndefinedBehaviorSanitizer and runs them. The render core is
# the component this milestone changed, so it is the one under the sanitizers.
#
# What this proves: no heap overflow, no use-after-free, no double free, no
# signed/unsigned or alignment undefined behaviour, on the host, for the paths
# the tests exercise.
#
# What it does NOT prove: anything about Geode, the real game, a phone driver or
# a GPU. There is no ThreadSanitizer run: the render core is single-threaded by
# design (every GL call happens on the render thread), so a thread race would
# be a design error, not a data race these tests could find.
set -uo pipefail
ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
MOD="$ROOT/geode-mod"
OUT="${TMPDIR:-/tmp}/apex_sanitizers"
mkdir -p "$OUT"
cd "$MOD" || exit 1

FLAGS="-std=c++17 -O1 -g -fno-omit-frame-pointer -fsanitize=address,undefined -fno-sanitize-recover=all -Wall -Wextra -Werror -Iinclude -Iinclude/Engine"
RENDERER="src/Engine/Renderer/RenderTypes.cpp src/Engine/Renderer/RenderDescriptorDatabase.cpp src/Engine/Renderer/BatchLayout.cpp src/Engine/Renderer/DynamicStateBridge.cpp src/Engine/Renderer/CpuReferenceRenderer.cpp src/Engine/Renderer/RenderParity.cpp src/Engine/Renderer/GpuCapabilityProbe.cpp src/Engine/Renderer/GlesApi.cpp src/Engine/Renderer/GlesComputeBackend.cpp src/Engine/Renderer/ComputeScheduler.cpp src/Engine/Renderer/RendererCoordinator.cpp src/Engine/Renderer/GlesDiagnostics.cpp src/Engine/Renderer/EglContextQuery.cpp src/Engine/Renderer/PlatformGlesRuntime.cpp src/Engine/Renderer/CocosBatchAdapter.cpp src/Engine/Renderer/BatchObservation.cpp src/Engine/Renderer/BatchOwnership.cpp src/Engine/Renderer/ShadowRenderer.cpp src/Engine/Renderer/RendererBackendSelection.cpp src/Engine/Renderer/RendererBenchmark.cpp"

SUITES=(
  "RenderCore|$RENDERER|tests/renderer_core_tests.cpp"
  "PlatformGlesRuntime|$RENDERER|tests/platform_gles_runtime_tests.cpp"
)

failures=0
for entry in "${SUITES[@]}"; do
  IFS='|' read -r name srcs test <<< "$entry"
  echo "=== sanitizer suite: $name ==="
  if ! g++ $FLAGS $srcs "$test" -o "$OUT/$name" > "$OUT/$name.build.log" 2>&1; then
    echo "BUILD FAILED: $name"
    sed -n '1,20p' "$OUT/$name.build.log"
    failures=$((failures + 1))
    continue
  fi
  ASAN_OPTIONS=detect_leaks=1:abort_on_error=0 UBSAN_OPTIONS=print_stacktrace=1 \
    "$OUT/$name" > "$OUT/$name.log" 2>&1
  rc=$?
  tail -3 "$OUT/$name.log"
  if [ "$rc" -ne 0 ]; then
    echo "FAILED: $name (exit $rc)"
    grep -E "ERROR: AddressSanitizer|runtime error" "$OUT/$name.log" | head -5
    failures=$((failures + 1))
  fi
done

if [ "$failures" -eq 0 ]; then
  echo "sanitizers: clean"
else
  echo "sanitizers: $failures suite(s) failed"
fi
exit $failures
