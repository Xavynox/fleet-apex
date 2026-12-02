/**
 * FLEET APEX v0.4 - Adaptive Engine
 *
 * Coordinator of the PASSIVE analysis pipeline.
 *
 * ---------------------------------------------------------------------------
 * OBSERVATION vs ACTUATION
 * ---------------------------------------------------------------------------
 * This class performs observation only:
 *
 *   Profiler measurements -> validity/freshness check -> BottleneckClassifier
 *   -> AnalysisResult (diagnostics)
 *
 * It never changes runtime settings, never enables CPU Liberation or GPU Assist,
 * and never mutates rendering or object-processing behaviour. Those are the
 * ACTIVE optimization layer, which is out of scope here. `shouldOptimize` is
 * therefore always false and `isOptimized()` always reports false.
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

#include "BottleneckClassifier.h"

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

        // --- Diagnostics ---
        bool hasEnoughData = false;
        std::string diagnostic;
        /// Always false: this engine performs observation only.
        bool shouldOptimize = false;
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

    const RuntimeState& getRuntimeState() const { return m_runtimeState; }
    bool isOptimized() const { return m_isOptimized; }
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
    std::unique_ptr<BottleneckClassifier> m_bottleneckClassifier;
    std::unique_ptr<CPULiberationEngine> m_cpuLiberation;
    std::unique_ptr<GPUAssistEngine> m_gpuAssist;

    PerformanceMode m_mode = PerformanceMode::SAFE;
    bool m_isOptimized = false;
    bool m_hasEnoughData = false;
    RuntimeState m_runtimeState;
    std::vector<OptimizationDecision> m_pendingDecisions;
    std::vector<OptimizationDecision> m_decisionHistory;

    AnalysisResult m_analysis;
    bool m_hasAnalysis = false;
    uint64_t m_sessionGeneration = 0;
    size_t m_lastAnalyzedSampleCount = 0;
    uint64_t m_analyzedGeneration = 0;

    void resetAnalysisState();
};

} // namespace fleetapex

#endif // FLEET_APEX_ADAPTIVE_ENGINE_H
