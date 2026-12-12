/**
 * FLEET APEX v0.6 - Adaptive Engine
 *
 * Coordinator of the analysis pipeline and of the thermal probe.
 *
 * ---------------------------------------------------------------------------
 * OBSERVATION AND ACTUATION
 * ---------------------------------------------------------------------------
 * The pass itself observes and interprets:
 *
 *   Profiler measurements -> validity/freshness check -> BottleneckClassifier
 *   (with the device thermal condition) -> AnalysisResult (diagnostics)
 *
 * It also drives the ACTIVE optimization layer (`OptimizationLayer`), but only
 * through an explicit, opt-in policy: automatic optimisation is OFF by default,
 * every action passes a capability check, and every action is reversible. An
 * applied action is only ever reported after the executor confirmed it. Under
 * measured thermal pressure automation is limited to the diagnostics workload.
 * `shouldOptimize` reports whether the automation chose to act, and `isOptimized()`
 * whether anything is currently applied - both false on a fresh install.
 *
 * Passive analysis is deliberately independent of `FleetCore::Config
 * ::enableAutoOptimization`: that flag governs whether optimizations may ever be
 * *applied*, not whether the pipeline is allowed to *observe*. Analysis is driven
 * by `update()` (throttled) or `analyze()` (forced).
 *
 * ---------------------------------------------------------------------------
 * COST
 * ---------------------------------------------------------------------------
 * `update()` is O(1) when the analysis cadence says "not yet" (a comparison
 * against the sample counter). When it fires, it performs one snapshot read,
 * one O(1) classification, one O(1) read of the structural profile, and builds
 * a short diagnostic string. No level scan, no sorting, no allocation on the
 * skipped path.
 *
 * ---------------------------------------------------------------------------
 * THREADING
 * ---------------------------------------------------------------------------
 * Engine thread only, matching the Profiler and LevelAnalyzer contracts.
 */

#ifndef FLEET_APEX_ADAPTIVE_ENGINE_H
#define FLEET_APEX_ADAPTIVE_ENGINE_H

#include "Benchmark.h"
#include "BottleneckClassifier.h"
#include "GpuTimer.h"
#include "MemoryProbe.h"
#include "OptimizationLayer.h"
#include "ThermalProbe.h"

#include <cstddef>
#include <cstdint>
#include <memory>
#include <string>
#include <vector>

namespace fleetapex {

class Profiler;
class LevelAnalyzer;
class BottleneckClassifier;
class CPULiberationEngine;
class GPUAssistEngine;

class AdaptiveEngine {
public:
    enum class PerformanceMode {
        SAFE,
        BALANCED,
        PERFORMANCE,
        TURBO,
        CUSTOM
    };

    struct OptimizationDecision {
        PerformanceMode mode = PerformanceMode::SAFE;
        bool shouldOptimize = false;
        double expectedBenefitMs = 0.0;
        double riskLevel = 0.0;
    };

    struct RuntimeState {
        double frameTimeStability = 0.0;
        int recentSpikeCount = 0;
        double cpuUsageRatio = 0.0;
        double gpuUsageRatio = 0.0;
        uint64_t memoryPressure = 0;
        bool cpuRatioValid = false;
        bool gpuRatioValid = false;
    };

    /**
     * The product of one passive analysis pass.
     *
     * Every numeric field is accompanied by the flag that says whether it is
     * real. A metric that could not be measured is left at its default and its
     * flag is false - never substituted with a plausible zero.
     */
    struct AnalysisResult {
        /// Session identity this result belongs to. Compare against the current
        /// generation to detect a result that describes an earlier level.
        uint64_t sessionGeneration = 0;
        bool activeSession = false;

        // --- Frame timing (measured) ---
        bool hasFrameData = false;
        size_t sampleCount = 0;
        double measuredFps = 0.0;
        bool hasFps = false;
        double averageFrameTimeMs = 0.0;
        bool hasAverageFrameTime = false;
        double frameTimeVariance = 0.0;
        double stabilityScore = 0.0;
        /// "stable" | "elevated" | "unstable" | "unknown" | "unavailable"
        std::string frameTimeCondition;

        // --- Classification (interpreted measured evidence) ---
        BottleneckClassifier::BottleneckState bottleneck =
            BottleneckClassifier::BottleneckState::UNKNOWN;
        bool classificationValid = false;
        /// The classifier's own confidence, mapped to 0.0-1.0. 0.0 unless a
        /// classification was actually made, so a report never states a
        /// plausible-looking confidence the classifier did not produce.
        double classificationConfidence = 0.0;
        std::string classificationReason;
        std::string bottleneckName;

        // --- Measurement provenance ---
        bool orderedStatisticsFresh = false;
        size_t samplesSinceOrderedRecompute = 0;
        bool sufficientSamples = false;

        // --- CPU / GPU ---
        /// True only when an instrumented callback was actually bracketed.
        bool cpuCallbackMeasured = false;
        double cpuCallbackMs = 0.0;
        /// No validated GPU timer exists on any supported platform.
        bool gpuTimeAvailable = false;
        /// Callback durations committed in this session (a count, not a time).
        uint64_t callbackMeasurementCount = 0;

        // --- Structure (level content, NOT a time measurement) ---
        bool structuralAvailable = false;
        uint64_t totalObjects = 0;
        uint64_t staticObjects = 0;
        uint64_t dynamicObjects = 0;
        size_t regionCount = 0;
        /// Sum of the static structural weights. Dimensionless - never ms.
        double estimatedStructuralCost = 0.0;
        /// Structural hint from level composition. NOT a measured bottleneck.
        std::string structuralHint;
        bool structuralRegionsTruncated = false;

        // --- Thermal condition (device, not level content) ---
        ThermalState thermalState = ThermalState::Unavailable;
        /// True only when a fresh reading established a real condition.
        bool thermalKnown = false;
        /// True when that condition must constrain automation.
        bool thermalConstrained = false;
        /// The retained reading is older than the probe's staleness bound.
        bool thermalStale = true;
        bool thermalHasTemperature = false;
        double thermalCelsius = 0.0;
        const char* thermalSource = "none";

        // --- Diagnostics ---
        bool hasEnoughData = false;
        std::string diagnostic;

        // --- Automatic optimisation (opt-in, off by default) ---
        /// True only when the automation chose to act in this pass.
        bool shouldOptimize = false;
        /// True when the player enabled automatic optimisation.
        bool automationEnabled = false;
        /// Optimisations currently applied by the actuation layer.
        uint32_t appliedActions = 0;
        /// Why the automation did or did not act. Always populated.
        std::string automationReason;
        /// The active performance profile.
        PerformanceProfile profile = PerformanceProfile::Balanced;
    };

    explicit AdaptiveEngine(Profiler& profiler, LevelAnalyzer& analyzer);
    ~AdaptiveEngine();

    void initialize();

    /// Throttled passive analysis. Cheap to call once per frame.
    void update();

    /// Force a passive analysis pass now (tests, or an explicit diagnostic).
    const AnalysisResult& analyze();

    /// Start a new session: invalidates all retained analysis state.
    void beginSession(uint64_t generation);
    /// End the session: no result survives that could describe a later level.
    void endSession();

    void setPerformanceMode(PerformanceMode mode);
    void setTargetFrameRate(double fps);

    /// Frame-time target, in milliseconds, that the classifier compares measured
    /// intervals against. Read-only; exposed so a presentation layer can report
    /// the real target instead of assuming one.
    double getTargetFrameTimeMs() const;

    /// Implementation status of the two optimisation subsystems. Both report
    /// false and exist so the interface can say NOT IMPLEMENTED from the source
    /// of truth instead of hard-coding an assumption about them.
    bool cpuLiberationImplemented() const;
    bool gpuAssistImplemented() const;

    // --- Actuation, benchmarking and diagnostics --------------------------
    OptimizationLayer& optimization() { return *m_optimization; }
    const OptimizationLayer& optimization() const { return *m_optimization; }

    Benchmark& benchmark() { return m_benchmark; }
    const Benchmark& benchmark() const { return m_benchmark; }
    bool beginBenchmark(const std::string& conditions);
    /// Start a run with the environment captured by the caller (platform,
    /// versions, target, thermal condition at the start).
    bool beginBenchmark(const std::string& conditions,
                        const Benchmark::Environment& environment);
    void stopBenchmark();
    bool benchmarkRecording() const { return m_benchmark.isRecording(); }

    MemoryProbe& memoryProbe() { return m_memoryProbe; }

    // --- Thermal intelligence (v0.6) ------------------------------------
    /// The probe is NOT owned and its source must outlive the engine.
    void setThermalSource(ThermalSource* source) { m_thermal.setSource(source); }
    ThermalProbe& thermalProbe() { return m_thermal; }
    const ThermalProbe& thermalProbe() const { return m_thermal; }
    /// Current thermal snapshot, computed from monotonic time. O(1).
    ThermalSnapshot thermalSnapshot() const;
    void setMemorySource(MemorySource* source) { m_memoryProbe.setSource(source); }

    /// The timer ring is NOT owned and must outlive the engine.
    void setGpuTimerRing(GpuTimerRing* ring) { m_timerRing = ring; }
    GpuTimerRing* gpuTimerRing() const { return m_timerRing; }

    CPULiberationEngine& cpuLiberation() { return *m_cpuLiberation; }
    const CPULiberationEngine& cpuLiberation() const { return *m_cpuLiberation; }
    GPUAssistEngine& gpuAssist() { return *m_gpuAssist; }
    const GPUAssistEngine& gpuAssist() const { return *m_gpuAssist; }

    /// Apply a performance profile's defaults to the actuation policy.
    void setProfile(PerformanceProfile profile);
    PerformanceProfile profile() const { return m_optimization->profile(); }

    /// Adaptive diagnostics workload, read from the actuation layer. These
    /// reduce only FLEET APEX's own analysis work.
    size_t diagnosticsRescanSlice() const;
    int diagnosticsAnalysisCadence() const;

    const RuntimeState& getRuntimeState() const { return m_runtimeState; }
    /// True only when the actuation layer currently has an optimisation applied.
    bool isOptimized() const;
    bool hasEnoughData() const { return m_hasEnoughData; }

    const AnalysisResult& getAnalysis() const { return m_analysis; }
    bool hasAnalysis() const { return m_hasAnalysis; }
    uint64_t getAnalysisGeneration() const { return m_analysis.sessionGeneration; }

    const std::vector<OptimizationDecision>& getPendingDecisions() const { return m_pendingDecisions; }
    void clearPendingDecisions() { m_pendingDecisions.clear(); }

    /**
     * Diagnostic report (kept for the existing HUD consumer).
     *
     * Every field reflects what was actually measured. Fields that could
     * not be determined are reported as such instead of being filled with
     * plausible-looking defaults.
     */
    struct Report {
        std::string bottleneck;
        double confidence = 0.0;
        bool hasSufficientData = false;
        size_t sampleCount = 0;
        double measuredFps = 0.0;
        bool hasFps = false;
        double averageFrameTimeMs = 0.0;
        bool hasAverageFrameTime = false;
        double cpuCallbackMs = 0.0;
        bool hasCpuCallbackTime = false;
        bool gpuTimeAvailable = false;
        bool memoryAvailable = false;
        bool objectCountAvailable = false;
        std::string status;
        std::string dataAvailability;
        std::string recommendedAction;
        bool shouldOptimize = false;
    };

    Report getReport() const;

private:
    /// Minimum accepted samples between two automatic analysis passes.
    static constexpr size_t kAnalysisSampleInterval = 10;

    Profiler& m_profiler;
    LevelAnalyzer& m_analyzer;
    std::unique_ptr<OptimizationLayer> m_optimization;
    std::unique_ptr<BottleneckClassifier> m_bottleneckClassifier;
    std::unique_ptr<CPULiberationEngine> m_cpuLiberation;
    std::unique_ptr<GPUAssistEngine> m_gpuAssist;
    Benchmark m_benchmark;
    MemoryProbe m_memoryProbe;
    ThermalProbe m_thermal;
    GpuTimerRing* m_timerRing = nullptr;

    PerformanceMode m_mode = PerformanceMode::SAFE;
    bool m_hasEnoughData = false;
    RuntimeState m_runtimeState;
    std::vector<OptimizationDecision> m_pendingDecisions;
    std::vector<OptimizationDecision> m_decisionHistory;

    AnalysisResult m_analysis;
    bool m_hasAnalysis = false;
    uint64_t m_sessionGeneration = 0;
    /// Accepted-sample count at the last analysis. This is the profiler's
    /// monotonic counter (PerformanceSnapshot::acceptedSamples), not the
    /// retained-window size: the window saturates at its capacity while
    /// samples keep arriving, so the size cannot drive the cadence.
    uint64_t m_lastAnalyzedAcceptedSamples = 0;
    uint64_t m_analyzedGeneration = 0;

    void resetAnalysisState();
};

} // namespace fleetapex

#endif // FLEET_APEX_ADAPTIVE_ENGINE_H
