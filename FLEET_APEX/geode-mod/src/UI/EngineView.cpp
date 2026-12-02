#include "UI/EngineView.h"
#include "CPULiberationEngine.h"

namespace fleetapex {
namespace ui {

EngineView makeEngineView(FleetCore& core) {
    EngineView view;

    view.snapshot = &core.getProfiler().getSnapshot();

    const auto& analyzer = core.getAnalyzer();
    view.profile = &analyzer.getProfile();
    view.hasProfile = analyzer.hasProfile();

    const auto& engine = core.getAdaptiveEngine();
    view.analysis = &engine.getAnalysis();
    view.hasAnalysis = engine.hasAnalysis();
    view.targetFrameTimeMs = engine.getTargetFrameTimeMs();

    view.sessionState = FleetCore::sessionStateName(core.getSessionState());
    view.paused = core.isPaused();
    view.levelName = core.getSessionLevelName();
    if (core.getSessionLevelId() != 0) {
        view.levelId = std::to_string(core.getSessionLevelId());
    }
    view.sessionGeneration = core.getSessionGeneration();

    const auto& config = core.getConfig();
    view.modReady = core.isReady();
    view.profilingEnabled = config.enableProfiling;
    view.levelAnalysisEnabled = config.enableLevelAnalysis;
    view.autoOptimizationEnabled = config.enableAutoOptimization;
    view.cpuLiberationEnabled = config.enableCPULiberation;
    view.gpuAssistEnabled = config.enableGPUAssist;
    view.cpuLiberationImplemented = engine.cpuLiberationImplemented();
    view.gpuAssistImplemented = engine.gpuAssistImplemented();

    view.version = core.getFullVersion();
    view.platform = core.getPlatformString();

    // --- Actuation layer: live state, never a config flag ------------------
    view.optimization = makeOptimizationView(core);

    return view;
}

OptimizationView makeOptimizationView(FleetCore& core) {
    OptimizationView o;
    const auto& layer = core.optimization();
    const auto& policy = layer.policy();
    const auto& engine = core.getAdaptiveEngine();
    o.available = true;

    switch (policy.profile) {
        case PerformanceProfile::Balanced: o.profile = "BALANCED"; break;
        case PerformanceProfile::Performance: o.profile = "PERFORMANCE"; break;
        case PerformanceProfile::Custom: o.profile = "CUSTOM"; break;
        case PerformanceProfile::Auto: o.profile = "AUTO"; break;
    }

    o.automationEnabled = policy.automationEnabled;
    o.appliedNow = static_cast<uint32_t>(layer.appliedCount());
    o.actionsThisSession = layer.actionsApplied();
    o.rollbacks = layer.rollbacksPerformed();
    o.diagnosticsReduced = layer.diagnosticsReduced();

    const GpuTimerRing* ring = core.gpuTimerRing();
    o.gpuTimerAvailable = ring != nullptr && ring->available();
    o.memoryAvailable = core.memoryProbe().available();

    const auto& bench = core.benchmark();
    o.benchmarkRecording = bench.isRecording();
    const auto summary = bench.summary();
    o.benchmarkHasData = summary.hasData && !bench.isRecording();
    o.benchmarkSamples = summary.samples;
    if (o.benchmarkHasData) {
        o.benchmarkSummary = formatMs(summary.averageMs) + " ms avg / " +
                             formatMs(summary.p99Ms) + " ms p99";
    }

    if (const auto* last = layer.lastRecord()) {
        o.lastAction = std::string(last->applied ? "applied " : "rolled back ") +
                       OptimizationLayer::spec(last->feature).id;
    }

    for (const auto& capability : engine.cpuLiberation().capabilities()) {
        OptimizationFeatureView feature;
        feature.id = OptimizationLayer::spec(capability.feature).id;
        feature.name = OptimizationLayer::spec(capability.feature).name;

        if (!capability.implemented) {
            feature.value = "NOT IMPLEMENTED";
            feature.state = ValueState::Unavailable;
            feature.note = OptimizationLayer::spec(capability.feature).limitation;
        } else if (capability.applied) {
            feature.value = "APPLIED";
            feature.state = ValueState::Measured;
            feature.note = "currently applied by the actuation layer";
        } else if (capability.permitted) {
            feature.value = "AVAILABLE";
            feature.state = ValueState::Measured;
            feature.note = "implemented and permitted; not currently applied";
        } else {
            feature.value = "DISABLED BY POLICY";
            feature.state = ValueState::Inactive;
            feature.note = capability.reason;
        }
        o.features.push_back(std::move(feature));
    }

    return o;
}

} // namespace ui
} // namespace fleetapex
