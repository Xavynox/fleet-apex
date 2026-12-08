#!/usr/bin/env bash
# FLEET APEX host microbenchmark runner (v0.7.7).
#
# Builds and runs the SEPARATE host benchmark executable with optimisation on,
# prints the report, and saves its JSON beside the binary so two commits can be
# compared. Nothing here is Android or Geometry Dash performance.
#
#   bash FLEET_APEX/run_host_benchmarks.sh [geode-mod-dir]
set -uo pipefail
MOD="${1:-$PWD/FLEET_APEX/geode-mod}"
OUT="${TMPDIR:-/tmp}/apex_host_benchmarks"
mkdir -p "$OUT"
cd "$MOD" || exit 1

F="-std=c++17 -O2 -Wall -Wextra -Werror -Iinclude -Iinclude/Engine -Iinclude/UI"
CORE="src/Engine/Profiler.cpp src/Engine/LevelAnalyzer.cpp src/Engine/BottleneckClassifier.cpp src/Engine/CPULiberationEngine.cpp src/Engine/GPUAssistEngine.cpp src/Engine/AdaptiveEngine.cpp src/Engine/FleetCore.cpp src/Engine/OptimizationLayer.cpp src/Engine/RenderFilter.cpp src/Engine/GpuTimer.cpp src/Engine/ParticleBudget.cpp src/Engine/Benchmark.cpp src/Engine/BenchmarkRecorder.cpp src/Engine/BenchmarkMetadata.cpp src/Engine/BenchmarkJson.cpp src/Engine/BenchmarkCampaign.cpp src/Engine/BenchmarkComparison.cpp src/Engine/MemoryProbe.cpp src/Engine/ThermalSource.cpp src/Engine/ThermalProbe.cpp"
UI="src/UI/Presentation.cpp src/UI/UIPreferences.cpp src/UI/EngineView.cpp src/UI/UIInteraction.cpp"

if ! g++ $F $CORE $UI tests/host_microbenchmarks.cpp -o "$OUT/host_microbenchmarks" 2>"$OUT/build.log"; then
  echo "BUILD FAILED: host microbenchmarks"
  sed -n '1,40p' "$OUT/build.log"
  exit 1
fi

"$OUT/host_microbenchmarks" | tee "$OUT/report.txt"
status=${PIPESTATUS[0]}
# Keep the JSON block for commit-to-commit comparison.
sed -n '/HOST MICROBENCHMARK JSON/,$p' "$OUT/report.txt" | sed '1d' | sed '$d' | sed '$d' > "$OUT/host_microbenchmarks.json"
echo
echo "report: $OUT/report.txt"
echo "json:   $OUT/host_microbenchmarks.json"
echo "compare two commits only when the compiler, flags and architecture match."
exit "$status"
