#include "UI/EngineView.h"
#include "CPULiberationEngine.h"
#include "ThermalProbe.h"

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

    // --- Thermal condition: live reading, never a guess --------------------
    const ThermalSnapshot thermal = core.thermalSnapshot();
    view.thermal.supported = thermal.supported;
    view.thermal.stateKnown = thermal.stateKnown;
    view.thermal.stale = thermal.stale;
    view.thermal.ageMs = thermal.ageMs;
    view.thermal.state = thermal.stateKnown ? thermal.state : ThermalState::Unavailable;
    view.thermal.stateName = thermal.stateKnown ? thermalStateName(thermal.state)
                                               : std::string("unknown");
    view.thermal.hasTemperature = thermal.hasTemperature;
    view.thermal.celsius = thermal.hasTemperature ? thermal.celsius : 0.0;
    view.thermal.source = thermal.source;
    view.thermal.automationRestricted = ThermalPolicy::restrictsAutomation(thermal);
    view.thermal.diagnosticsReducedByThermal =
        core.optimization().diagnosticsReduced() &&
        ThermalPolicy::restrictsAutomation(thermal);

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

    // --- Retained benchmark run and its comparison ------------------------
    {
        BenchmarkView& b = o.benchmark;
        const auto& environment = bench.environment();
        b.recording = bench.isRecording();
        b.hasRun = environment.captured || bench.hasPreviousRun();
        b.platform = environment.platform;
        b.architecture = environment.architecture;
        b.modVersion = environment.modVersion;
        b.gameVersion = environment.gameVersion;
        b.conditions = environment.conditions;
        b.measurementSources = environment.measurementSources;
        b.targetMs = environment.targetFrameTimeMs;
        b.samples = bench.sampleCount();
        b.thermalKnown =
            environment.startThermalKnown || environment.endThermalKnown;
        b.startThermal = environment.startThermalKnown ? environment.startThermal
                                                       : ThermalState::Unavailable;
        b.endThermal = environment.endThermalKnown ? environment.endThermal
                                                  : ThermalState::Unavailable;

        std::string env;
        if (!b.platform.empty()) env = b.platform;
        if (!b.architecture.empty()) env += env.empty() ? b.architecture
                                                        : " / " + b.architecture;
        if (!b.modVersion.empty()) {
            env += " | APEX " + b.modVersion;
        }
        if (!b.gameVersion.empty()) {
            env += " | GD " + b.gameVersion;
        }
        if (b.targetMs > 0.0) {
            env += env.empty() ? "target " + formatMs(b.targetMs) + " ms"
                               : " | target " + formatMs(b.targetMs) + " ms";
        }
        b.environmentSummary = env.empty() ? std::string("NOT RECORDED") : env;

        const auto comparison = bench.comparisonToPrevious();
        b.hasComparison = bench.hasPreviousRun();
        b.comparisonComparable = comparison.comparable;
        b.comparisonImproved = comparison.frameTimeImproved;
        b.comparisonThermalKnown = comparison.thermalKnown;
        b.comparisonThermalDiffer = comparison.thermalConditionsDiffer;
        b.comparisonNote = comparison.note;
        if (comparison.comparable) {
            b.comparisonAverage = formatDelta(comparison.averageFrameTimeDeltaMs);
            b.comparisonP95 = formatDelta(comparison.p95FrameTimeDeltaMs);
            b.comparisonP99 = formatDelta(comparison.p99FrameTimeDeltaMs);
            b.comparisonWorst = formatDelta(comparison.worstFrameTimeDeltaMs);
            b.comparisonHasOnePercentLow = comparison.hasOnePercentLowDelta;
            if (comparison.hasOnePercentLowDelta) {
                b.comparisonOnePercentLow = formatDelta(comparison.onePercentLowDeltaMs);
            }
            b.comparisonHasCpuCallback = comparison.hasCpuCallbackDelta;
            if (comparison.hasCpuCallbackDelta) {
                b.comparisonCpuCallback = formatDelta(comparison.cpuCallbackDeltaMs);
            }
        }
    }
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

    // --- Particle allocation budget: platform, consent, runtime, counters --
    {
        ParticleBudgetView& p = o.particleBudget;
        p.supported = core.particleBudgetSupported();
        p.supportReason = core.particleBudgetSupportReason();

        const auto& config = core.getConfig();
        p.consentEnabled = config.enableParticleBudget;
        p.configuredCap = core.particleBudgetCap();
        p.effectiveCap = core.particleBudgetEffectiveCap();

        // APPLIED only when the actuation layer recorded it *and* the executor
        // confirms the runtime switch. A saved preference alone is not applied.
        p.applied = layer.isApplied(OptimizationFeature::CpuParticleBudget) &&
                    core.particleBudgetActive();

        p.clampedSystems = core.particleBudgetClampedSystems();
        p.requestedTotal = core.particleBudgetRequestedTotal();
        p.effectiveTotal = core.particleBudgetEffectiveTotal();

        // The profile offers consent; it never grants it. Read from the live
        // policy so a preset change is reflected without a restart.
        p.offerFromProfile = policy.particleBudgetOffer &&
                             policy.profile == PerformanceProfile::Performance &&
                             !p.consentEnabled;

        // No device run is performed by CI or by these host tests.
        p.unverifiedOnHardware = true;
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
            feature.note = "currently applied by the actuation layer; no measured "
                            "performance benefit is claimed";
        } else if (!capability.permitted) {
            feature.value = "DISABLED BY POLICY";
            feature.state = ValueState::Inactive;
            feature.note = capability.reason;
        } else if (!capability.executable) {
            // The policy allows it, but this build has no way to execute it
            // (no GPU timer ring, no verified GPU path). Claiming AVAILABLE
            // here contradicted the dedicated status rows, which already
            // report the capability as unavailable.
            feature.value = "UNAVAILABLE IN THIS BUILD";
            feature.state = ValueState::Inactive;
            feature.note = capability.reason;
        } else {
            feature.value = "AVAILABLE";
            feature.state = ValueState::Measured;
            feature.note = "implemented and permitted; not currently applied";
        }
        o.features.push_back(std::move(feature));
    }

    return o;
}

} // namespace ui
} // namespace fleetapex
