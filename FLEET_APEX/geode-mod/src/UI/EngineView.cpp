#include "UI/EngineView.h"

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

    return view;
}

} // namespace ui
} // namespace fleetapex
