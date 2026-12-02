#include "AdaptiveEngine.h"
#include "Profiler.h"
#include "LevelAnalyzer.h"
#include "BottleneckClassifier.h"
#include "CPULiberationEngine.h"
#include "GPUAssistEngine.h"

#include <algorithm>
#include <sstream>
#include <string>

namespace fleetapex {

namespace {
    const char* frameTimeConditionFor(BottleneckClassifier::BottleneckState state) {
        switch (state) {
            case BottleneckClassifier::BottleneckState::STABLE:
                return "stable";
            case BottleneckClassifier::BottleneckState::CPU_BOUND:
            case BottleneckClassifier::BottleneckState::GPU_BOUND:
            case BottleneckClassifier::BottleneckState::MEMORY_BOUND:
            case BottleneckClassifier::BottleneckState::HYBRID:
                return "elevated";
            case BottleneckClassifier::BottleneckState::FRAME_TIME_UNSTABLE:
                return "unstable";
            case BottleneckClassifier::BottleneckState::INSUFFICIENT_DATA:
                return "unavailable";
            default:
                return "unknown";
        }
    }
}

AdaptiveEngine::AdaptiveEngine(Profiler& profiler, LevelAnalyzer& analyzer)
    : m_profiler(profiler)
    , m_analyzer(analyzer)
    , m_bottleneckClassifier(std::make_unique<BottleneckClassifier>(profiler))
    , m_cpuLiberation(std::make_unique<CPULiberationEngine>(profiler, analyzer))
    , m_gpuAssist(std::make_unique<GPUAssistEngine>(profiler, analyzer))
    , m_mode(PerformanceMode::SAFE)
    , m_isOptimized(false)
    , m_hasEnoughData(false)
{
    m_analysis.frameTimeCondition = "unavailable";
}

AdaptiveEngine::~AdaptiveEngine() = default;

void AdaptiveEngine::initialize() {
    m_isOptimized = false;
    m_hasEnoughData = false;
    m_runtimeState = RuntimeState();
    m_pendingDecisions.clear();
    m_decisionHistory.clear();
    m_bottleneckClassifier->clearHistory();
    m_bottleneckClassifier->setTargetFrameTime(60.0);
    resetAnalysisState();
    // OPTIMIZATION LAYER - intentionally not enabled. Passive analysis must not
    // activate either engine, and Stage 3 does not implement their actuation.
    // m_cpuLiberation->enable();
    // m_gpuAssist->enable();
}

void AdaptiveEngine::resetAnalysisState() {
    m_analysis = AnalysisResult();
    m_analysis.sessionGeneration = m_sessionGeneration;
    m_analysis.activeSession = m_sessionGeneration != 0;
    m_analysis.bottleneck = BottleneckClassifier::BottleneckState::UNKNOWN;
    m_analysis.bottleneckName = BottleneckClassifier::stateName(m_analysis.bottleneck);
    m_analysis.frameTimeCondition = "unavailable";
    m_analysis.diagnostic = "no analysis has run for this session";
    m_analysis.shouldOptimize = false;
    m_hasAnalysis = false;
    m_hasEnoughData = false;
    m_lastAnalyzedSampleCount = 0;
    m_analyzedGeneration = m_sessionGeneration;
}

void AdaptiveEngine::beginSession(uint64_t generation) {
    m_sessionGeneration = generation;
    m_bottleneckClassifier->clearHistory();
    resetAnalysisState();
    m_runtimeState = RuntimeState();
}

void AdaptiveEngine::endSession() {
    // The session is over: no result may survive that could be mistaken for a
    // reading of whatever is loaded next.
    m_sessionGeneration = 0;
    resetAnalysisState();
    m_analysis.activeSession = false;
    m_analysis.diagnostic = "no active level session";
    m_bottleneckClassifier->clearHistory();
    m_runtimeState = RuntimeState();
}

void AdaptiveEngine::update() {
    const auto& snapshot = m_profiler.getSnapshot();

    // Cheap early-out: nothing has been measured for this session yet.
    if (!snapshot.hasValidData) {
        if (!m_hasAnalysis || m_analysis.hasFrameData) {
            analyze();
        }
        return;
    }

    // Analyse on a bounded cadence rather than every frame, and immediately when
    // the sample counter went backwards (a session reset) or the session changed.
    const bool generationChanged = m_analyzedGeneration != m_sessionGeneration;
    const bool windowReset = snapshot.frameSamples < m_lastAnalyzedSampleCount;
    const bool cadenceDue =
        snapshot.frameSamples >= m_lastAnalyzedSampleCount + kAnalysisSampleInterval;

    if (generationChanged || windowReset || cadenceDue) {
        analyze();
    }
}

const AdaptiveEngine::AnalysisResult& AdaptiveEngine::analyze() {
    const auto& snapshot = m_profiler.getSnapshot();
    const auto& current = snapshot.current;

    AnalysisResult result;
    result.sessionGeneration = m_sessionGeneration;
    result.activeSession = m_sessionGeneration != 0;
    result.shouldOptimize = false;

    // --- Measured frame timing ---------------------------------------------
    result.sampleCount = snapshot.frameSamples;
    result.hasFrameData = snapshot.hasValidData && snapshot.frameSamples > 0;
    result.hasFps = result.hasFrameData && current.fpsValid;
    if (result.hasFps) result.measuredFps = current.fps;
    result.hasAverageFrameTime = result.hasFrameData;
    if (result.hasAverageFrameTime) {
        result.averageFrameTimeMs = current.averageFrameTimeMs;
    }
    result.frameTimeVariance = current.frameTimeVariance;

    // --- Provenance ---------------------------------------------------------
    result.orderedStatisticsFresh = current.orderedStatisticsFresh;
    result.samplesSinceOrderedRecompute = current.samplesSinceOrderedRecompute;
    result.cpuCallbackMeasured = current.cpuTimeValid;
    if (result.cpuCallbackMeasured) result.cpuCallbackMs = current.cpuTimeMs;
    result.gpuTimeAvailable = current.gpuTimeValid;  // false on every platform
    result.callbackMeasurementCount = current.callbackMeasurements;

    // --- Classification -----------------------------------------------------
    const auto report = m_bottleneckClassifier->classify();
    result.bottleneck = report.state;
    result.bottleneckName = BottleneckClassifier::stateName(report.state);
    result.classificationValid = report.classificationValid;
    result.classificationReason = report.reason;
    result.sufficientSamples = report.sufficientSamples;
    result.stabilityScore = report.stabilityScore;
    result.frameTimeCondition = frameTimeConditionFor(report.state);

    // --- Structure (level content, never a time measurement) ----------------
    const auto& profile = m_analyzer.getProfile();
    result.structuralAvailable = m_analyzer.hasProfile();
    if (result.structuralAvailable) {
        result.totalObjects = profile.totalObjectCount;
        result.staticObjects = profile.staticObjectCount;
        result.dynamicObjects = profile.dynamicObjectCount;
        result.regionCount = profile.regions.size();
        result.estimatedStructuralCost = profile.estimatedTotalCost;
        result.structuralHint = profile.primaryBottleneck;
        result.structuralRegionsTruncated = profile.regionsTruncated;
    }

    result.hasEnoughData = result.hasFrameData && result.sufficientSamples;

    // --- Runtime state (consumed by the existing HUD/report path) ----------
    m_hasEnoughData = result.hasEnoughData;
    m_runtimeState.frameTimeStability = result.stabilityScore;
    m_runtimeState.recentSpikeCount =
        snapshot.recentSpikeIndex >= 0 ? current.spikeCount : 0;
    m_runtimeState.cpuRatioValid = report.cpuRatioValid;
    m_runtimeState.cpuUsageRatio = report.cpuRatioValid ? report.cpuWorkRatio : 0.0;
    m_runtimeState.gpuRatioValid = report.gpuRatioValid;
    m_runtimeState.gpuUsageRatio = report.gpuRatioValid ? report.gpuWorkRatio : 0.0;
    m_runtimeState.memoryPressure = current.memoryValid ? current.memoryUsageMb : 0;

    // --- Diagnostic summary -------------------------------------------------
    std::ostringstream oss;
    if (!result.hasFrameData) {
        oss << "no measured frame data for this session";
    } else {
        oss << "samples=" << result.sampleCount
            << " fps=" << (result.hasFps ? std::to_string(static_cast<int>(result.measuredFps))
                                         : std::string("N/A"))
            << " state=" << result.bottleneckName
            << (result.classificationValid ? "" : " (not a valid classification)")
            << " ordered_stats=" << (result.orderedStatisticsFresh ? "fresh" : "stale");
        if (!result.structuralAvailable) {
            oss << " structure=unavailable";
        } else {
            oss << " objects=" << result.totalObjects
                << " regions=" << result.regionCount;
        }
        oss << " cpu=" << (result.cpuCallbackMeasured ? "measured" : "unavailable")
            << " gpu=unavailable";
    }
    result.diagnostic = oss.str();

    m_analysis = result;
    m_hasAnalysis = true;
    m_lastAnalyzedSampleCount = snapshot.frameSamples;
    m_analyzedGeneration = m_sessionGeneration;

    return m_analysis;
}

bool AdaptiveEngine::cpuLiberationImplemented() const {
    return m_cpuLiberation && m_cpuLiberation->isImplemented();
}

bool AdaptiveEngine::gpuAssistImplemented() const {
    return m_gpuAssist && m_gpuAssist->isImplemented();
}

void AdaptiveEngine::setPerformanceMode(PerformanceMode mode) {
    m_mode = mode;
}

void AdaptiveEngine::setTargetFrameRate(double fps) {
    m_bottleneckClassifier->setTargetFrameTime(fps);
}

double AdaptiveEngine::getTargetFrameTimeMs() const {
    return m_bottleneckClassifier->getTargetFrameTime();
}

AdaptiveEngine::Report AdaptiveEngine::getReport() const {
    Report report;

    const auto& snapshot = m_profiler.getSnapshot();
    const auto& current = snapshot.current;

    report.bottleneck = m_hasAnalysis ? m_analysis.bottleneckName
                                      : std::string("insufficient data");
    if (!m_hasAnalysis || !m_analysis.classificationValid) {
        report.confidence = 0.0;
    } else {
        report.confidence = m_analysis.bottleneck == BottleneckClassifier::BottleneckState::STABLE
                                ? 0.9
                                : 0.6;
    }

    report.hasSufficientData = m_hasAnalysis && m_analysis.hasEnoughData;
    report.sampleCount = snapshot.frameSamples;

    report.hasFps = m_hasAnalysis && m_analysis.hasFps;
    if (report.hasFps) report.measuredFps = m_analysis.measuredFps;
    report.hasAverageFrameTime = m_hasAnalysis && m_analysis.hasAverageFrameTime;
    if (report.hasAverageFrameTime) report.averageFrameTimeMs = m_analysis.averageFrameTimeMs;

    report.hasCpuCallbackTime = current.cpuTimeValid;
    report.cpuCallbackMs = current.cpuTimeValid ? current.cpuTimeMs : 0.0;

    report.gpuTimeAvailable = current.gpuTimeValid;   // false: no validated timer
    report.memoryAvailable = current.memoryValid;     // false: no producer
    report.objectCountAvailable = current.objectCountValid;

    report.status = report.hasSufficientData ? "Diagnostics active"
                                             : "Warming up / insufficient data";

    std::ostringstream oss;
    oss << "FPS=" << (report.hasFps ? std::to_string(static_cast<int>(report.measuredFps))
                                    : std::string("N/A"))
        << ", CPU callback="
        << (report.hasCpuCallbackTime
                ? std::to_string(static_cast<int>(report.cpuCallbackMs)) + " ms"
                : std::string("N/A"))
        << ", GPU: N/A  Memory: N/A";
    if (m_hasAnalysis && m_analysis.structuralAvailable) {
        oss << ", objects=" << m_analysis.totalObjects;
    }
    report.dataAvailability = oss.str();

    // Observation only: this engine never applies optimizations.
    report.shouldOptimize = false;
    report.recommendedAction = "Monitor and maintain";

    return report;
}

} // namespace fleetapex
