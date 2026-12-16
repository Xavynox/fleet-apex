#!/usr/bin/env bash
# Host test runner for FLEET APEX. Mirrors the CI g++ invocations exactly and
# adds the suites that are only run locally (hotfix performance, benchmark
# recorder). Every suite is built with -Wall -Wextra -Werror.
set -uo pipefail
MOD="${1:-$PWD/FLEET_APEX/geode-mod}"
OUT="${TMPDIR:-/tmp}/apex_host_tests"
mkdir -p "$OUT"
cd "$MOD" || exit 1

F="-std=c++17 -Wall -Wextra -Werror -Iinclude -Iinclude/Engine -Iinclude/UI"
# v0.7.8 FLEET Render Core. FleetCore owns the coordinator, so every suite that
# links the core needs these translation units.
RENDERER="src/Engine/Renderer/RenderTypes.cpp src/Engine/Renderer/RenderDescriptorDatabase.cpp src/Engine/Renderer/BatchLayout.cpp src/Engine/Renderer/DynamicStateBridge.cpp src/Engine/Renderer/CpuReferenceRenderer.cpp src/Engine/Renderer/RenderParity.cpp src/Engine/Renderer/GpuCapabilityProbe.cpp src/Engine/Renderer/GlesApi.cpp src/Engine/Renderer/GlesComputeBackend.cpp src/Engine/Renderer/ComputeScheduler.cpp src/Engine/Renderer/RendererCoordinator.cpp src/Engine/Renderer/GlesDiagnostics.cpp src/Engine/Renderer/EglContextQuery.cpp src/Engine/Renderer/PlatformGlesRuntime.cpp src/Engine/Renderer/CocosBatchAdapter.cpp src/Engine/Renderer/BatchObservation.cpp src/Engine/Renderer/BatchOwnership.cpp src/Engine/Renderer/ShadowRenderer.cpp src/Engine/Renderer/RendererBackendSelection.cpp src/Engine/Renderer/RendererBenchmark.cpp"
CORE="$RENDERER src/Engine/Profiler.cpp src/Engine/LevelAnalyzer.cpp src/Engine/BottleneckClassifier.cpp src/Engine/CPULiberationEngine.cpp src/Engine/GPUAssistEngine.cpp src/Engine/AdaptiveEngine.cpp src/Engine/FleetCore.cpp src/Engine/OptimizationLayer.cpp src/Engine/RenderFilter.cpp src/Engine/GpuTimer.cpp src/Engine/ParticleBudget.cpp src/Engine/Benchmark.cpp src/Engine/BenchmarkRecorder.cpp src/Engine/BenchmarkMetadata.cpp src/Engine/MemoryProbe.cpp src/Engine/ThermalSource.cpp src/Engine/ThermalProbe.cpp"
# v0.7.7 campaign/comparison/export components: Geode-free, host-testable.
CAMPAIGN="src/Engine/BenchmarkRecorder.cpp src/Engine/BenchmarkMetadata.cpp src/Engine/BenchmarkJson.cpp src/Engine/BenchmarkCampaign.cpp"

total_checks=0
total_failures=0
declare -a summary=()

run_suite() {
  local name="$1"; shift
  local srcs="$1"; shift
  local testfile="$1"
  local extra="${2:-}"
  local bin="$OUT/$name"
  local log="$OUT/$name.log"
  if ! g++ $F $extra $srcs "$testfile" -o "$bin" >"$log" 2>&1; then
    echo "COMPILE FAILED: $name"
    sed -n '1,25p' "$log"
    summary+=("$name|COMPILE FAILED|0|0")
    total_failures=$((total_failures + 1))
    return
  fi
  local output
  output=$("$bin" 2>&1)
  local rc=$?
  echo "$output" > "$log"
  local checks failures
  checks=$(printf '%s\n' "$output" | grep -oE '(checks: [0-9]+|[0-9]+ checks)' | grep -oE '[0-9]+' | tail -1)
  failures=$(printf '%s\n' "$output" | grep -oE '(failures: [0-9]+|[0-9]+ failure)' | grep -oE '[0-9]+' | tail -1)
  checks=${checks:-0}
  failures=${failures:-0}
  if [ "$rc" -ne 0 ] && [ "$failures" -eq 0 ]; then failures=1; fi
  total_checks=$((total_checks + checks))
  total_failures=$((total_failures + failures))
  summary+=("$name|$([ "$rc" -eq 0 ] && echo PASSED || echo FAILED)|$checks|$failures")
  if [ "$rc" -ne 0 ]; then
    echo "---- $name FAILED ----"
    printf '%s\n' "$output" | grep -E 'FAIL|failure' | head -20
  fi
}

run_suite profiler "src/Engine/Profiler.cpp" tests/profiler_tests.cpp
run_suite performance_engine "src/Engine/RenderFilter.cpp src/Engine/ParticleBudget.cpp src/Engine/GpuTimer.cpp src/Engine/Benchmark.cpp src/Engine/MemoryProbe.cpp src/Engine/ProcessMemorySource.cpp src/Engine/OptimizationLayer.cpp src/Engine/ThermalSource.cpp src/Engine/ThermalProbe.cpp" tests/performance_engine_tests.cpp
run_suite thermal "src/Engine/Profiler.cpp src/Engine/ThermalSource.cpp src/Engine/ThermalProbe.cpp src/Engine/BottleneckClassifier.cpp src/Engine/OptimizationLayer.cpp src/Engine/Benchmark.cpp src/UI/Presentation.cpp" tests/thermal_tests.cpp
run_suite level_analyzer "src/Engine/LevelAnalyzer.cpp" tests/level_analyzer_tests.cpp
run_suite bottleneck "src/Engine/Profiler.cpp src/Engine/BottleneckClassifier.cpp src/Engine/ThermalSource.cpp src/Engine/ThermalProbe.cpp" tests/bottleneck_classifier_tests.cpp
run_suite adaptive "src/Engine/Profiler.cpp src/Engine/LevelAnalyzer.cpp src/Engine/BottleneckClassifier.cpp src/Engine/CPULiberationEngine.cpp src/Engine/GPUAssistEngine.cpp src/Engine/AdaptiveEngine.cpp src/Engine/OptimizationLayer.cpp src/Engine/RenderFilter.cpp src/Engine/GpuTimer.cpp src/Engine/ParticleBudget.cpp src/Engine/Benchmark.cpp src/Engine/MemoryProbe.cpp src/Engine/ThermalSource.cpp src/Engine/ThermalProbe.cpp" tests/adaptive_engine_tests.cpp
run_suite pipeline "$CORE" tests/pipeline_integration_tests.cpp
run_suite ui_presentation "$CORE src/UI/Presentation.cpp src/UI/UIPreferences.cpp src/UI/EngineView.cpp src/UI/UIInteraction.cpp" tests/ui_presentation_tests.cpp
run_suite ui_interaction "src/UI/UIInteraction.cpp" tests/ui_interaction_tests.cpp
# v0.8: versioned preference schema, migration, corruption and future-version guard.
run_suite preference_schema "src/UI/UIPreferences.cpp src/Engine/ParticleBudget.cpp" tests/preference_schema_tests.cpp
# v0.8: phone-first dashboard shell, shared feature status and shared metric value.
run_suite ui_shell "src/UI/DashboardShell.cpp src/UI/UIPreferences.cpp src/Engine/ParticleBudget.cpp" tests/ui_shell_tests.cpp
run_suite observability "$CORE src/UI/Presentation.cpp src/UI/UIPreferences.cpp src/UI/EngineView.cpp" tests/observability_tests.cpp
run_suite hotfix "src/Engine/OptimizationLayer.cpp src/Engine/ThermalSource.cpp src/Engine/ThermalProbe.cpp" tests/hotfix_performance_tests.cpp
run_suite benchmark_recorder "src/Engine/BenchmarkRecorder.cpp" tests/benchmark_recorder_tests.cpp
run_suite operating_mode "$CORE src/UI/UIPreferences.cpp" tests/operating_mode_tests.cpp
run_suite benchmark_metadata "$CORE" tests/benchmark_metadata_tests.cpp
run_suite benchmark_campaign "$CAMPAIGN" tests/benchmark_campaign_tests.cpp
run_suite benchmark_comparison "$CAMPAIGN src/Engine/BenchmarkComparison.cpp" tests/benchmark_comparison_tests.cpp
# v0.7.7 phase 3: capability taxonomy, truthful analysis, GPU backend report.
run_suite real_optimization "$CORE" tests/real_optimization_tests.cpp
# v0.7.8 render core: descriptors, layout, dynamic state, reference, parity,
# capability rules, scheduling, mock-driver backend and ownership.
run_suite render_core "$RENDERER" tests/renderer_core_tests.cpp
# v0.7.10 platform GLES adapter with an injected library lookup: successful
# resolution, missing library, missing EGL symbols and no-context-query paths.
run_suite platform_gles_runtime "$RENDERER" tests/platform_gles_runtime_tests.cpp
# Host microbenchmarks are a separate executable, but their DETERMINISTIC
# assertions (schema, iteration counts, warm-up exclusion) belong in the total.
# Their wall-clock numbers never fail a build.
run_suite host_microbenchmark "$CORE src/Engine/BenchmarkJson.cpp src/Engine/BenchmarkCampaign.cpp src/Engine/BenchmarkComparison.cpp src/UI/Presentation.cpp src/UI/UIPreferences.cpp src/UI/EngineView.cpp src/UI/UIInteraction.cpp" tests/host_microbenchmarks.cpp -O2

echo
echo "================ HOST TEST RESULTS ================"
printf '%-24s %-14s %8s %8s\n' SUITE RESULT CHECKS FAILURES
for row in "${summary[@]}"; do
  IFS='|' read -r n r c f <<< "$row"
  printf '%-24s %-14s %8s %8s\n' "$n" "$r" "$c" "$f"
done
echo "---------------------------------------------------"
printf '%-24s %-14s %8s %8s\n' TOTAL "" "$total_checks" "$total_failures"
[ "$total_failures" -eq 0 ] || exit 1
