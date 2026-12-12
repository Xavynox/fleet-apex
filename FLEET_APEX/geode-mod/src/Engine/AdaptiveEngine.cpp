#include "AdaptiveEngine.h"
#include "Profiler.h"
#include "LevelAnalyzer.h"
#include "BottleneckClassifier.h"
#include "CPULiberationEngine.h"
#include "GPUAssistEngine.h"
#include "ThermalProbe.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <sstream>
#include <string>

namespace fleetapex {

namespace {
    /// Monotonic millisecond clock for the bounded thermal cadence.
    uint64_t thermalNowMs() {
        return static_cast<uint64_t>(
            std::chrono::duration_cast<std::chrono::milliseconds>(
                std::chrono::steady_clock::now().time_since_epoch())
                .count());
    }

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
    , m_optimization(std::make_unique<OptimizationLayer>())
    , m_bottleneckClassifier(std::make_unique<BottleneckClassifier>(profiler))
    , m_cpuLiberation(std::make_unique<CPULiberationEngine>(profiler, analyzer))
    , m_gpuAssist(std::make_unique<GPUAssistEngine>(profiler, analyzer))
    , m_mode(PerformanceMode::SAFE)
    , m_hasEnoughData(false)
{
    m_analysis.frameTimeCondition = "unavailable";
    m_cpuLiberation->setOptimizationLayer(m_optimization.get());
    m_gpuAssist->setOptimizationLayer(m_optimization.get());
    // Fresh install: BALANCED, automation OFF. Only the no-visual-change
    // fast-path is permitted, and nothing is applied until the player (or the
    // opt-in automation) asks for it.
    m_optimization->setProfile(PerformanceProfile::Balanced);
}

AdaptiveEngine::~AdaptiveEngine() = default;

void AdaptiveEngine::initialize() {
    m_optimization->reset();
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
    m_lastAnalyzedAcceptedSamples = 0;
    m_analyzedGeneration = m_sessionGeneration;
}

void AdaptiveEngine::beginSession(uint64_t generation) {
    m_sessionGeneration = generation;
    m_bottleneckClassifier->clearHistory();
    // A new level starts with nothing applied and fresh per-session limits.
    m_optimization->beginSession();
    resetAnalysisState();
    m_runtimeState = RuntimeState();
}

void AdaptiveEngine::endSession() {
    // The session is over: no result may survive that could be mistaken for a
    // reading of whatever is loaded next, and every optimisation is rolled
    // back so nothing carries into the next level.
    m_optimization->endSession();
    m_sessionGeneration = 0;
    resetAnalysisState();
    m_analysis.activeSession = false;
    m_analysis.diagnostic = "no active level session";
    m_bottleneckClassifier->clearHistory();
    m_runtimeState = RuntimeState();
}

void AdaptiveEngine::update() {
    const auto& snapshot = m_profiler.getSnapshot();

    // Bounded thermal polling: at most one platform read per probe interval.
    // O(1) and allocation-free on every frame that is not due.
    const uint64_t thermalNow = thermalNowMs();
    m_thermal.update(thermalNow);
    m_optimization->observeThermal(m_thermal.snapshot(thermalNow));

    // Feed the adaptive diagnostics workload policy and the optional benchmark
    // with the latest accepted interval. Both are observation only.
    if (snapshot.hasValidData && snapshot.current.frameTimeMs > 0.0) {
        m_optimization->observeFrame(snapshot.current.frameTimeMs,
                                     getTargetFrameTimeMs());
        if (m_benchmark.isRecording()) {
            m_benchmark.addFrame(snapshot.current.frameTimeMs);
        }
    }

    // Cheap early-out: nothing has been measured for this session yet.
    if (!snapshot.hasValidData) {
        if (!m_hasAnalysis || m_analysis.hasFrameData) {
            analyze();
        }
        return;
    }

    // Analyse on a bounded cadence rather than every frame, and immediately when
    // the accepted-sample counter went backwards (a session reset) or the session
    // changed. The counter is monotonic while the frame window is full; using
    // the bounded window size here instead meant the cadence never fired again
    // once the window saturated, so the analysis froze for the whole session.
    const bool generationChanged = m_analyzedGeneration != m_sessionGeneration;
    const bool windowReset = snapshot.acceptedSamples < m_lastAnalyzedAcceptedSamples;
    // The analysis cadence follows the diagnostics workload policy: it slows
    // down only FLEET APEX's own work when frames are slow, and never drops
    // an authoritative frame measurement.
    const int cadence = diagnosticsAnalysisCadence();
    const bool cadenceDue =
        snapshot.acceptedSamples >=
        m_lastAnalyzedAcceptedSamples + static_cast<uint64_t>(cadence);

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
    // True only when a verified GPU timer produced a sample.
    result.gpuTimeAvailable = current.gpuTimeValid;
    result.callbackMeasurementCount = current.callbackMeasurements;

    // --- Thermal condition (a device measurement, never level content) --------
    const ThermalSnapshot thermal = m_thermal.snapshot(thermalNowMs());
    result.thermalState = thermal.stateKnown ? thermal.state : ThermalState::Unavailable;
    result.thermalKnown = thermal.stateKnown && !thermal.stale &&
                          hasThermalEvidence(thermal.state);
    result.thermalConstrained = result.thermalKnown && isThermallyConstrained(thermal.state);
    result.thermalStale = thermal.stale;
    result.thermalHasTemperature = thermal.hasTemperature;
    result.thermalCelsius = thermal.hasTemperature ? thermal.celsius : 0.0;
    result.thermalSource = thermal.source;

    // --- Classification -----------------------------------------------------
    const auto report = m_bottleneckClassifier->classify(
        {result.thermalKnown, result.thermalState});
    result.bottleneck = report.state;
    result.bottleneckName = BottleneckClassifier::stateName(report.state);
    result.classificationValid = report.classificationValid;
    result.classificationReason = report.reason;
    // Carry the classifier's own confidence through, so the legacy Report can
    // state the measured confidence instead of inventing one. An unknown
    // level (including every invalid classification) stays 0.0.
    if (result.classificationValid) {
        switch (report.confidence) {
            case BottleneckClassifier::ConfidenceLevel::HIGH:
                result.classificationConfidence = 0.9;
                break;
            case BottleneckClassifier::ConfidenceLevel::MEDIUM:
                result.classificationConfidence = 0.6;
                break;
            case BottleneckClassifier::ConfidenceLevel::LOW:
                result.classificationConfidence = 0.3;
                break;
            case BottleneckClassifier::ConfidenceLevel::UNKNOWN:
                break;
        }
    }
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

    // --- Automatic optimisation (opt-in, capability-checked, reversible) -----
    Evidence evidence;
    evidence.hasFrameData = result.hasFrameData;
    evidence.sampleCount = result.sampleCount;
    evidence.sufficient = result.sufficientSamples;
    evidence.averageFrameTimeMs = result.averageFrameTimeMs;
    evidence.targetFrameTimeMs = getTargetFrameTimeMs();
    evidence.orderedFresh = result.orderedStatisticsFresh;
    evidence.hasWorst = result.hasFrameData;
    evidence.worstFrameTimeMs = current.worstFrameTimeMs;
    evidence.hasP99 = result.hasFrameData;
    evidence.p99FrameTimeMs = current.p99FrameTimeMs;
    // The device thermal condition travels with the evidence, so a decision
    // that names throttling has a measurement behind it.
    evidence.thermalKnown = result.thermalKnown;
    evidence.thermalConstrained = result.thermalConstrained;
    evidence.thermalState = result.thermalState;

    // The measured cause. A slow frame alone must never be turned into a CPU or
    // GPU decision, so the classification (and its confidence) is carried into
    // the decision as evidence rather than assumed.
    switch (report.state) {
        case BottleneckClassifier::BottleneckState::CPU_BOUND:
            evidence.bottleneck = BottleneckEvidence::CpuBound;
            break;
        case BottleneckClassifier::BottleneckState::GPU_BOUND:
            evidence.bottleneck = BottleneckEvidence::GpuBound;
            break;
        case BottleneckClassifier::BottleneckState::HYBRID:
            evidence.bottleneck = BottleneckEvidence::Hybrid;
            break;
        case BottleneckClassifier::BottleneckState::MEMORY_BOUND:
        case BottleneckClassifier::BottleneckState::LOADING_BOUND:
        case BottleneckClassifier::BottleneckState::THERMALLY_CONSTRAINED:
        case BottleneckClassifier::BottleneckState::FRAME_TIME_UNSTABLE:
            // Over target, but not a cause our optimisations address.
            evidence.bottleneck = BottleneckEvidence::FrameTimeUnstable;
            break;
        case BottleneckClassifier::BottleneckState::STABLE:
        case BottleneckClassifier::BottleneckState::INSUFFICIENT_DATA:
        case BottleneckClassifier::BottleneckState::UNKNOWN:
            evidence.bottleneck = BottleneckEvidence::None;
            break;
    }
    evidence.hasBottleneckEvidence =
        report.classificationValid && evidence.bottleneck != BottleneckEvidence::None;
    evidence.bottleneckConfident =
        report.classificationValid &&
        (report.confidence == BottleneckClassifier::ConfidenceLevel::HIGH ||
         report.confidence == BottleneckClassifier::ConfidenceLevel::MEDIUM);

    const Decision decision = m_optimization->evaluate(evidence);
    if (decision.act) {
        const bool hasMeasurement =
            result.hasAverageFrameTime && std::isfinite(result.averageFrameTimeMs);
        if (decision.rollback) {
            m_optimization->rollback(decision.feature, result.averageFrameTimeMs,
                                     hasMeasurement);
        } else {
            m_optimization->apply(decision.feature, decision.reason,
                                  result.averageFrameTimeMs, hasMeasurement);
        }
    }

    result.shouldOptimize = decision.act && !decision.rollback;
    result.automationEnabled = m_optimization->policy().automationEnabled;
    result.appliedActions = static_cast<uint32_t>(m_optimization->appliedCount());
    result.automationReason = decision.reason;
    result.profile = m_optimization->profile();

    m_analysis = result;
    m_hasAnalysis = true;
    m_lastAnalyzedAcceptedSamples = snapshot.acceptedSamples;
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
    // The confidence is the classifier's, never a plausible-looking default:
    // before, every non-STABLE classification was reported at 0.6, including
    // a LOW-confidence FRAME_TIME_UNSTABLE result.
    report.confidence = m_hasAnalysis ? m_analysis.classificationConfidence : 0.0;

    report.hasSufficientData = m_hasAnalysis && m_analysis.hasEnoughData;
    report.sampleCount = snapshot.frameSamples;

    report.hasFps = m_hasAnalysis && m_analysis.hasFps;
    if (report.hasFps) report.measuredFps = m_analysis.measuredFps;
    report.hasAverageFrameTime = m_hasAnalysis && m_analysis.hasAverageFrameTime;
    if (report.hasAverageFrameTime) report.averageFrameTimeMs = m_analysis.averageFrameTimeMs;

    report.hasCpuCallbackTime = current.cpuTimeValid;
    report.cpuCallbackMs = current.cpuTimeValid ? current.cpuTimeMs : 0.0;

    report.gpuTimeAvailable = current.gpuTimeValid;   // only a verified timer
    report.memoryAvailable = current.memoryValid;     // set only by the probe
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
        << ", GPU: " << (report.gpuTimeAvailable ? "measured" : "N/A")
        << "  Memory: " << (report.memoryAvailable ? "measured" : "N/A");
    if (m_hasAnalysis && m_analysis.structuralAvailable) {
        oss << ", objects=" << m_analysis.totalObjects;
    }
    report.dataAvailability = oss.str();

    // Automatic optimisation is opt-in; the report says what the automation
    // actually decided rather than always claiming it did nothing.
    report.shouldOptimize = m_hasAnalysis && m_analysis.shouldOptimize;
    report.recommendedAction = (m_hasAnalysis && m_analysis.automationEnabled)
                                   ? m_analysis.automationReason
                                   : std::string("Monitor and maintain");

    return report;
}

bool AdaptiveEngine::isOptimized() const {
    return m_optimization != nullptr && m_optimization->anyApplied();
}

void AdaptiveEngine::setProfile(PerformanceProfile profile) {
    m_optimization->setProfile(profile);
}

ThermalSnapshot AdaptiveEngine::thermalSnapshot() const {
    return m_thermal.snapshot(thermalNowMs());
}

size_t AdaptiveEngine::diagnosticsRescanSlice() const {
    return m_optimization ? m_optimization->diagnosticsRescanSlice()
                          : OptimizationLayer::kFullRescanSlice;
}

int AdaptiveEngine::diagnosticsAnalysisCadence() const {
    return m_optimization ? m_optimization->diagnosticsAnalysisCadence()
                          : OptimizationLayer::kFullAnalysisCadence;
}

namespace {
/// Capture the thermal condition at the start or end of a run. An absent
/// reading is recorded as "unknown", never as nominal.
void captureThermal(Benchmark::Environment& environment, bool start,
                    const ThermalSnapshot& thermal) {
    const bool usable = thermal.stateKnown && !thermal.stale &&
                        thermal.state != ThermalState::Unavailable;
    if (start) {
        environment.startThermalKnown = usable;
        environment.startThermal = usable ? thermal.state : ThermalState::Unknown;
    } else {
        environment.endThermalKnown = usable;
        environment.endThermal = usable ? thermal.state : ThermalState::Unknown;
    }
}
} // namespace

bool AdaptiveEngine::beginBenchmark(const std::string& conditions) {
    Benchmark::Environment environment;
    return beginBenchmark(conditions, environment);
}

bool AdaptiveEngine::beginBenchmark(const std::string& conditions,
                                   const Benchmark::Environment& environment) {
    if (m_benchmark.isRecording()) return false;

    Benchmark::Environment captured = environment;
    captured.conditions = conditions;
    captured.targetFrameTimeMs = getTargetFrameTimeMs();
    captured.modVersion = environment.modVersion;
    // The thermal condition the run starts under is part of its environment.
    captureThermal(captured, true, m_thermal.snapshot(thermalNowMs()));
    // End conditions are only known once the run stops.
    captured.endThermalKnown = false;
    captured.endThermal = ThermalState::Unknown;

    m_benchmark.begin(conditions, getTargetFrameTimeMs(), captured);
    return true;
}

void AdaptiveEngine::stopBenchmark() {
    m_benchmark.stop(m_thermal.snapshot(thermalNowMs()));
}

} // namespace fleetapex
