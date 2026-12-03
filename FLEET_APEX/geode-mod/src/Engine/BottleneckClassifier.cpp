#include "BottleneckClassifier.h"
#include "Profiler.h"

#include <algorithm>
#include <cmath>

namespace fleetapex {

BottleneckClassifier::BottleneckClassifier(const Profiler& profiler)
    : m_profiler(profiler) {
}

BottleneckClassifier::~BottleneckClassifier() = default;

void BottleneckClassifier::setTargetFrameTime(double fps) {
    if (fps > 0.0) {
        m_targetFrameTime = 1000.0 / fps;
    }
}

const char* BottleneckClassifier::stateName(BottleneckState state) {
    switch (state) {
        case BottleneckState::CPU_BOUND: return "CPU-bound";
        case BottleneckState::GPU_BOUND: return "GPU-bound";
        case BottleneckState::MEMORY_BOUND: return "memory-bound";
        case BottleneckState::LOADING_BOUND: return "loading-bound";
        case BottleneckState::THERMALLY_CONSTRAINED: return "thermally constrained";
        case BottleneckState::HYBRID: return "hybrid";
        case BottleneckState::FRAME_TIME_UNSTABLE: return "frame-time unstable";
        case BottleneckState::STABLE: return "stable";
        case BottleneckState::INSUFFICIENT_DATA: return "insufficient data";
        case BottleneckState::UNKNOWN: return "unknown";
    }
    return "unknown";
}

BottleneckClassifier::BottleneckReport BottleneckClassifier::classify() {
    return classify(ThermalCondition{});
}

BottleneckClassifier::BottleneckReport
BottleneckClassifier::classify(const ThermalCondition& thermal) {
    const auto& snapshot = m_profiler.getSnapshot();
    const auto& current = snapshot.current;

    BottleneckReport report;

    // --- Provenance, copied verbatim. Nothing here is inferred. -------------
    report.frameTime = current.frameTimeMs;
    report.targetFrameTime = m_targetFrameTime;
    report.sampleCount = snapshot.frameSamples;
    report.sufficientSamples = snapshot.hasValidData && snapshot.frameSamples >= kMinSamples;

    report.cpuRatioValid = current.cpuTimeValid && current.frameTimeMs > 0.0;
    report.gpuRatioValid = current.gpuTimeValid && current.frameTimeMs > 0.0;
    report.memoryValid = current.memoryValid;

    // Thermal provenance, copied verbatim. A condition that is not a real,
    // recognised reading is reported as unknown, never as nominal.
    report.thermalKnown = thermal.known && hasThermalEvidence(thermal.state);
    report.thermalState = report.thermalKnown ? thermal.state : ThermalState::Unavailable;
    report.thermallyConstrained =
        report.thermalKnown && isThermallyConstrained(thermal.state);

    report.orderedStatisticsFresh = current.orderedStatisticsFresh;
    report.orderedStatisticsSamples = current.orderedStatisticsSamples;
    report.samplesSinceOrderedRecompute = current.samplesSinceOrderedRecompute;
    // Ordered statistics are usable only when the profiler declares them fresh
    // AND they were computed from a non-empty window.
    report.orderedStatisticsUsable =
        current.orderedStatisticsFresh && current.orderedStatisticsSamples > 0;
    if (report.orderedStatisticsUsable) {
        report.medianFrameTimeMs = current.medianFrameTimeMs;
        report.p99FrameTimeMs = current.p99FrameTimeMs;
        report.worstFrameTimeMs = current.worstFrameTimeMs;
    }

    // Cost sources stay explicitly unavailable until evidence exists.
    report.primaryCpuCostSource = "unavailable";
    report.primaryGpuCostSource = "unavailable";

    // --- Insufficient data --------------------------------------------------
    if (!report.sufficientSamples) {
        report.state = BottleneckState::INSUFFICIENT_DATA;
        report.confidence = ConfidenceLevel::UNKNOWN;
        report.classificationValid = false;
        report.reason = "only " + std::to_string(snapshot.frameSamples) +
                        " accepted frame samples (need " + std::to_string(kMinSamples) + ")";
        report.description = "Insufficient data: " + report.reason;
        m_history.push_back(report);
        if (m_history.size() > kMaxHistory) m_history.erase(m_history.begin());
        return report;
    }

    // --- Exact derived values ----------------------------------------------
    if (report.frameTime > 0.0) {
        const double denom = report.frameTime * report.frameTime + 0.001;
        report.stabilityScore = std::max(0.0, 1.0 - (current.frameTimeVariance / denom));
        report.stabilityScore = std::min(1.0, report.stabilityScore);
    }

    if (report.cpuRatioValid) {
        report.cpuWorkRatio = current.cpuTimeMs / std::max(report.frameTime, 0.001);
        report.primaryCpuCostSource = "instrumented_callback";
    }
    if (report.gpuRatioValid) {
        report.gpuWorkRatio = current.gpuTimeMs / std::max(report.frameTime, 0.001);
        report.primaryGpuCostSource = "gpu_timer";
    }

    const bool overTarget2x = report.frameTime > m_targetFrameTime * 2.0;
    const bool overTarget = report.frameTime > m_targetFrameTime * kOverTargetFactor;
    const bool marginallyOver = report.frameTime > m_targetFrameTime * 1.05;
    const bool lowFps = current.fpsValid && current.fps < 55.0;

    const std::string unavailable =
        std::string(" [CPU:") + (report.cpuRatioValid ? "valid" : "unavailable") +
        " GPU:" + (report.gpuRatioValid ? "valid" : "unavailable") +
        " Memory:" + (report.memoryValid ? "valid" : "unavailable") + "]";

    // --- Decision tree ------------------------------------------------------
    // Each branch records which evidence it relied on. CPU and GPU conclusions
    // require their matching *Valid flag, so an absent timer can never be read
    // as a zero ratio and turned into a verdict.
    if (report.memoryValid && current.memoryUsageMb > kMemoryPressureMb) {
        report.state = BottleneckState::MEMORY_BOUND;
        report.confidence = ConfidenceLevel::MEDIUM;
        report.classificationValid = true;
        report.reason = "measured memory usage above threshold";
    } else if (overTarget) {
        if (report.cpuRatioValid && report.gpuRatioValid &&
            report.cpuWorkRatio > kDominantRatio && report.gpuWorkRatio > kDominantRatio) {
            report.state = BottleneckState::HYBRID;
            report.confidence = ConfidenceLevel::MEDIUM;
            report.classificationValid = true;
            report.reason = std::string("frame time above target and both measured work shares "
                                        "above 60%") + unavailable;
        } else if (report.cpuRatioValid && report.cpuWorkRatio > kDominantRatio) {
            report.state = BottleneckState::CPU_BOUND;
            report.confidence = ConfidenceLevel::HIGH;
            report.classificationValid = true;
            report.reason = std::string("frame time above target with a dominant measured CPU "
                                        "callback share") + unavailable;
        } else if (report.gpuRatioValid && report.gpuWorkRatio > kDominantRatio) {
            report.state = BottleneckState::GPU_BOUND;
            report.confidence = ConfidenceLevel::HIGH;
            report.classificationValid = true;
            report.reason = std::string("frame time above target with a dominant measured GPU "
                                        "share") + unavailable;
        } else if (report.thermallyConstrained) {
            // Thermal pressure with no measured CPU/GPU share. The device is
            // throttling, which is a real cause; reporting CPU- or GPU-bound
            // here would attribute the slowdown to work nobody measured.
            report.state = BottleneckState::THERMALLY_CONSTRAINED;
            report.confidence = ConfidenceLevel::MEDIUM;
            report.classificationValid = true;
            report.reason = std::string("frame time above target while the device reports '") +
                             thermalStateName(report.thermalState) +
                             "' thermal pressure and no measured CPU/GPU share does" +
                             unavailable;
        } else {
            // Honest fallback: the slowdown is real, its source is not known.
            report.state = BottleneckState::FRAME_TIME_UNSTABLE;
            report.confidence = ConfidenceLevel::MEDIUM;
            report.classificationValid = true;
            report.reason = std::string("frame time above target but no valid CPU/GPU/memory "
                                        "measurement identifies the source") + unavailable;
        }

        // A measured cause is kept, but the thermal condition is still stated
        // so a reader never believes the slowdown was purely workload.
        if (report.thermalKnown && report.thermallyConstrained &&
            report.state != BottleneckState::THERMALLY_CONSTRAINED) {
            report.reason += std::string("; the device also reports '") +
                             thermalStateName(report.thermalState) + "' thermal pressure";
        }
    } else if (marginallyOver) {
        if (report.stabilityScore < 0.8) {
            report.state = BottleneckState::FRAME_TIME_UNSTABLE;
            report.confidence = ConfidenceLevel::LOW;
            report.classificationValid = true;
            report.reason = "frame time marginally over target with unstable intervals";
        } else {
            report.state = BottleneckState::UNKNOWN;
            report.confidence = ConfidenceLevel::LOW;
            report.reason = "frame time marginally over target and stable; not conclusive";
        }
    } else if (!lowFps && report.stabilityScore > 0.9) {
        report.state = BottleneckState::STABLE;
        report.confidence = ConfidenceLevel::HIGH;
        report.classificationValid = true;
        report.reason = "frame time within target with stable intervals";
    } else {
        report.state = BottleneckState::UNKNOWN;
        report.confidence = ConfidenceLevel::LOW;
        report.reason = "no rule matched the available measurements";
    }

    // --- Diagnostics only: ordered statistics, when they are fresh ----------
    if (report.orderedStatisticsUsable) {
        if (overTarget2x) {
            report.reason += "; worst-frame diagnostics available";
        }
        if (report.medianFrameTimeMs > 0.0 &&
            report.p99FrameTimeMs >= report.medianFrameTimeMs * 2.0) {
            report.reason += "; P99 is at least twice the median (hitch-heavy window)";
        }
    } else if (current.orderedStatisticsSamples > 0) {
        report.reason += "; ordered statistics stale (" +
                         std::to_string(report.samplesSinceOrderedRecompute) +
                         " samples old) and excluded from diagnostics";
    }

    // --- Spike correlation (exact window data, no freshness dependency) -----
    if (snapshot.recentSpikeIndex >= 0 &&
        static_cast<size_t>(snapshot.recentSpikeIndex) < snapshot.frameHistory.size()) {
        SpikeCorrelation spike;
        spike.spikeFrameTime = snapshot.frameHistory[static_cast<size_t>(snapshot.recentSpikeIndex)];
        spike.correlationSource = "none";
        spike.confidence = ConfidenceLevel::UNKNOWN;
        spike.details = "spike detected in the retained window; no source attribution available";
        report.spikeCorrelations.push_back(spike);
    }

    report.description = std::string(stateName(report.state)) + ": " + report.reason;

    m_history.push_back(report);
    if (m_history.size() > kMaxHistory) m_history.erase(m_history.begin());

    return report;
}

const std::vector<BottleneckClassifier::BottleneckReport>& BottleneckClassifier::getHistory() const {
    return m_history;
}

const BottleneckClassifier::BottleneckReport* BottleneckClassifier::getLastReport() const {
    return m_history.empty() ? nullptr : &m_history.back();
}

void BottleneckClassifier::clearHistory() {
    m_history.clear();
}

} // namespace fleetapex
