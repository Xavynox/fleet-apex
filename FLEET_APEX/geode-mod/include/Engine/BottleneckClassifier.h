/**
 * FLEET APEX v0.6 - BottleneckClassifier (thermal-aware)
 *
 * Interprets MEASURED evidence. It consumes the Profiler snapshot and nothing
 * else: level structure, object counts and estimated complexity are deliberately
 * not inputs, because none of them is a time measurement.
 *
 * ---------------------------------------------------------------------------
 * INPUT CONTRACTS (per metric, from Profiler::FrameMetrics)
 * ---------------------------------------------------------------------------
 *   frameTimeMs / fps      exact, describes the most recent accepted interval.
 *                          Valid when the snapshot has valid data.
 *   frameTimeVariance      exact, O(1) running statistic over the retained
 *                          window. Used for frame-time stability.
 *   spikeCount             exact, spikes inside the retained window.
 *   cpuTimeMs              only meaningful when cpuTimeValid. It is the duration
 *                          of an *instrumented callback*, not total CPU frame
 *                          work, so it yields "CPU callback share", never a
 *                          whole-frame CPU/GPU budget.
 *   gpuTimeMs              unavailable on every platform here (gpuTimeValid is
 *                          always false), so GPU_BOUND is unreachable in
 *                          production. That is reported, not worked around.
 *   memoryUsageMb          only meaningful when memoryValid (no producer yet).
 *   median/p99/worst       ORDERED statistics: cadence-bound once the window is
 *                          full. Used for diagnostics only, and only when
 *                          orderedStatisticsFresh is true.
 *
 * ---------------------------------------------------------------------------
 * FRESHNESS POLICY
 * ---------------------------------------------------------------------------
 * Ordered statistics are never treated as current unless the profiler says they
 * are fresh. They are also insufficient on their own, so staleness can never
 * block a classification: the decision path uses exact metrics only, and the
 * ordered statistics merely enrich the diagnostic reason when they are fresh.
 */

#ifndef FLEET_APEX_BOTTLENECK_CLASSIFIER_H
#define FLEET_APEX_BOTTLENECK_CLASSIFIER_H

#include "Profiler.h"
#include "ThermalSource.h"

#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

namespace fleetapex {

class BottleneckClassifier {
public:
    enum class BottleneckState {
        CPU_BOUND,
        GPU_BOUND,
        MEMORY_BOUND,
        LOADING_BOUND,
        THERMALLY_CONSTRAINED,
        HYBRID,
        /// Frame time is measurably above target, but no valid CPU/GPU/memory
        /// evidence identifies the source. This is the honest label for a general
        /// frame-time problem.
        FRAME_TIME_UNSTABLE,
        STABLE,
        /// Not enough accepted samples to say anything about performance.
        INSUFFICIENT_DATA,
        UNKNOWN
    };

    enum class ConfidenceLevel {
        HIGH,
        MEDIUM,
        LOW,
        UNKNOWN
    };

    /**
     * The device thermal condition offered to the classifier. `known` is false
     * whenever no fresh reading exists, and an unknown condition therefore
     * never contributes a thermal verdict.
     */
    struct ThermalCondition {
        bool known = false;
        ThermalState state = ThermalState::Unavailable;
    };

    struct SpikeCorrelation {
        double spikeFrameTime = 0.0;
        std::string correlationSource;
        ConfidenceLevel confidence = ConfidenceLevel::UNKNOWN;
        std::string details;
    };

    struct BottleneckReport {
        BottleneckState state = BottleneckState::UNKNOWN;
        ConfidenceLevel confidence = ConfidenceLevel::UNKNOWN;

        // Measured work shares. Zero unless the matching *Valid flag is set -
        // an unavailable ratio is not a ratio of zero.
        double cpuWorkRatio = 0.0;
        bool cpuRatioValid = false;
        double gpuWorkRatio = 0.0;
        bool gpuRatioValid = false;
        bool memoryValid = false;

        double frameTime = 0.0;
        double targetFrameTime = 0.0;
        double stabilityScore = 0.0;

        size_t sampleCount = 0;
        bool sufficientSamples = false;

        // Ordered-statistics provenance, copied from the profiler so a consumer
        // can see whether the diagnostics below describe the current window.
        bool orderedStatisticsFresh = false;
        bool orderedStatisticsUsable = false;
        size_t orderedStatisticsSamples = 0;
        size_t samplesSinceOrderedRecompute = 0;
        double medianFrameTimeMs = 0.0;
        double p99FrameTimeMs = 0.0;
        double worstFrameTimeMs = 0.0;

        // Thermal provenance. `thermalKnown` is false when no fresh reading
        // exists, so "unknown" can never be read as "nominal".
        bool thermalKnown = false;
        ThermalState thermalState = ThermalState::Unavailable;
        bool thermallyConstrained = false;

        std::vector<SpikeCorrelation> spikeCorrelations;
        std::string primaryCpuCostSource;
        std::string primaryGpuCostSource;

        /// True only for a state the evidence actually supports.
        bool classificationValid = false;
        /// Human-readable justification: which metrics were used, which were
        /// unavailable, which rule fired.
        std::string reason;
        std::string description;
    };

private:
    const Profiler& m_profiler;
    std::vector<BottleneckReport> m_history;
    double m_targetFrameTime = 16.67;  // 60 FPS default

public:
    /// Minimum accepted samples before any performance verdict is issued.
    static constexpr size_t kMinSamples = 5;
    /// Cap on retained reports; keeps memory bounded without per-frame growth.
    static constexpr size_t kMaxHistory = 50;
    /// A frame interval above this multiple of the target counts as over target.
    static constexpr double kOverTargetFactor = 1.3;
    /// Memory pressure threshold (MB); only meaningful when memoryValid.
    static constexpr uint64_t kMemoryPressureMb = 1500;
    /// Work share above which a valid ratio is considered dominant.
    static constexpr double kDominantRatio = 0.6;

    explicit BottleneckClassifier(const Profiler& profiler);
    ~BottleneckClassifier();

    void setTargetFrameTime(double fps);
    double getTargetFrameTime() const { return m_targetFrameTime; }

    BottleneckReport classify();
    /// Classify with the device thermal condition available as evidence. A slow
    /// frame under thermal pressure is NOT turned into a CPU or GPU verdict,
    /// and a measured CPU/GPU share is never overridden by heat.
    BottleneckReport classify(const ThermalCondition& thermal);

    const std::vector<BottleneckReport>& getHistory() const;
    const BottleneckReport* getLastReport() const;
    void clearHistory();

    /// Stable, machine-readable name for a state (e.g. "CPU-bound").
    static const char* stateName(BottleneckState state);
};

} // namespace fleetapex

#endif // FLEET_APEX_BOTTLENECK_CLASSIFIER_H
