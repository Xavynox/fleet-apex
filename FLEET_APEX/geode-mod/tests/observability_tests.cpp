/**
 * FLEET APEX v0.4 - Stage 4B observability tests
 *
 * Exercises the REAL production engine and presentation code added in Stage 4B:
 *
 *   - FleetCore::beginCallbackMeasurement / endCallbackMeasurement pairing
 *   - GJBaseGameLayer::update contract (one duration per instrumented callback)
 *   - LevelAnalyzer object lifecycle: add / duplicate / move / remove
 *   - session cleanup and object-id reuse
 *   - unavailable metrics that must never be invented
 *   - optimisation stubs that must never report false success
 *   - dashboard presentation of insufficient / stale / valid states
 *
 * What this proves: the engine's bookkeeping rules hold over production code.
 * What this does NOT prove: that Geode delivers the hook on a device, that
 * touch/render behaviour is correct, or that any optimisation is applied.
 * Those are runtime concerns and are reported as unverified.
 *
 * Build and run (from FLEET_APEX/geode-mod):
 *
 *   g++ -std=c++17 -Wall -Wextra -Werror -Iinclude -Iinclude/Engine \
 *       src/Engine/Profiler.cpp src/Engine/LevelAnalyzer.cpp \
 *       src/Engine/BottleneckClassifier.cpp src/Engine/CPULiberationEngine.cpp \
 *       src/Engine/GPUAssistEngine.cpp src/Engine/AdaptiveEngine.cpp \
 *       src/Engine/FleetCore.cpp src/UI/Presentation.cpp src/UI/UIPreferences.cpp \
 *       src/UI/EngineView.cpp tests/observability_tests.cpp -o observability_tests
 *   ./observability_tests
 */

#include "FleetCore.h"
#include "BottleneckClassifier.h"
#include "CPULiberationEngine.h"
#include "GPUAssistEngine.h"
#include "UI/EngineView.h"
#include "UI/Presentation.h"

#include <cstdio>
#include <string>
#include <vector>

namespace {

int g_checks = 0;
int g_failures = 0;
const char* g_currentTest = "";

void fail(const char* file, int line, const std::string& message) {
    ++g_failures;
    std::printf("  FAIL %s:%d [%s] %s\n", file, line, g_currentTest, message.c_str());
}

#define CHECK(cond)                                                          \
    do {                                                                     \
        ++g_checks;                                                          \
        if (!(cond)) fail(__FILE__, __LINE__, "expected: " #cond);            \
    } while (0)

#define REQUIRE(cond)                                                        \
    do {                                                                     \
        ++g_checks;                                                          \
        if (!(cond)) {                                                        \
            fail(__FILE__, __LINE__, "required: " #cond);                     \
            return;                                                          \
        }                                                                    \
    } while (0)

#define CHECK_EQ_STR(actual, expected)                                       \
    do {                                                                     \
        ++g_checks;                                                          \
        const std::string a_ = (actual);                                      \
        const std::string e_ = (expected);                                    \
        if (a_ != e_) {                                                       \
            fail(__FILE__, __LINE__,                                          \
                 std::string(#actual) + " expected \"" + e_ + "\", got \"" +   \
                     a_ + "\"");                                              \
        }                                                                    \
    } while (0)

using namespace fleetapex;
using namespace fleetapex::ui;

/// Deterministic clock: time only moves when the test moves it.
class FakeClock final : public FrameClock {
public:
    TimePoint now() const override { return m_now; }
    void advance(double ms) {
        m_now += std::chrono::microseconds(static_cast<long long>(ms * 1000.0));
    }

private:
    TimePoint m_now{};
};

struct Harness {
    FleetCore core;
    FakeClock clock;

    bool start() {
        FleetCore::Config config;
        config.enableProfiling = true;
        config.enableLevelAnalysis = true;
        config.enableAutoOptimization = false;
        config.enableCPULiberation = false;
        config.enableGPUAssist = false;
        config.frameHistorySize = 120;
        core.setConfig(config);
        if (!core.initialize()) return false;
        core.getProfiler().setFrameClock(&clock);
        return true;
    }

    void beginLevel(const std::string& name, int32_t id) {
        core.onLevelLoadStarted(name, id);
    }

    void object(int32_t objectId, int32_t x, int32_t y, int32_t type = 1) {
        core.onObjectAdded(objectId, x, y, type);
    }

    void complete() { core.onLevelLoadComplete(); }

    void frames(int count, double intervalMs) {
        for (int i = 0; i < count; ++i) {
            clock.advance(intervalMs);
            core.onFrameObserved();
        }
    }

    EngineView view() {
        EngineView v;
        v.snapshot = &core.getProfiler().getSnapshot();
        v.profile = &core.getAnalyzer().getProfile();
        v.hasProfile = core.getAnalyzer().hasProfile();
        const auto& analysis = core.getAdaptiveEngine().getAnalysis();
        v.analysis = &analysis;
        v.hasAnalysis = core.getAdaptiveEngine().hasAnalysis();
        v.sessionState = FleetCore::sessionStateName(core.getSessionState());
        v.paused = core.isPaused();
        v.levelName = core.getSessionLevelName();
        v.levelId = std::to_string(core.getSessionLevelId());
        v.sessionGeneration = core.getSessionGeneration();
        v.targetFrameTimeMs = core.getAdaptiveEngine().getTargetFrameTimeMs();
        v.profilingEnabled = core.getConfig().enableProfiling;
        v.levelAnalysisEnabled = core.getConfig().enableLevelAnalysis;
        v.autoOptimizationEnabled = core.getConfig().enableAutoOptimization;
        v.cpuLiberationEnabled = core.getConfig().enableCPULiberation;
        v.gpuAssistEnabled = core.getConfig().enableGPUAssist;
        v.cpuLiberationImplemented = core.getAdaptiveEngine().cpuLiberationImplemented();
        v.gpuAssistImplemented = core.getAdaptiveEngine().gpuAssistImplemented();
        v.optimization = makeOptimizationView(core);
        return v;
    }
};

const Metric* findMetric(const std::vector<Metric>& metrics, const std::string& label) {
    for (const auto& metric : metrics) {
        if (metric.label == label) return &metric;
    }
    return nullptr;
}

const Metric* findDashboardMetric(const DashboardModel& model, const std::string& label) {
    for (const auto& section : model.sections) {
        if (const auto* metric = findMetric(section.metrics, label)) return metric;
    }
    return findMetric(model.planned.metrics, label);
}

const Metric* findHudLine(const HudModel& model, const std::string& label) {
    return findMetric(model.lines, label);
}

bool contains(const std::string& haystack, const std::string& needle) {
    return haystack.find(needle) != std::string::npos;
}

std::string joinNotes(const Metric& metric) {
    std::string joined;
    for (const auto& line : metric.noteLines) {
        if (!joined.empty()) joined += " ";
        joined += line;
    }
    return joined;
}

// ---------------------------------------------------------------------------
// Callback timing: starts and ends exactly once per callback
// ---------------------------------------------------------------------------
void test_callbackPairing() {
    g_currentTest = "callback pairing";
    Harness h;
    REQUIRE(h.start());

    // No gameplay session: nothing may start. This is what keeps menu and
    // loading frames out of the measurement.
    CHECK(!h.core.beginCallbackMeasurement());
    CHECK(!h.core.isCallbackMeasurementInFlight());

    h.beginLevel("Pairing", 1);
    h.object(1, 0, 0);
    h.complete();

    CHECK(h.core.beginCallbackMeasurement());
    CHECK(h.core.isCallbackMeasurementInFlight());
    // A nested or duplicated begin must not bracket the same callback twice.
    CHECK(!h.core.beginCallbackMeasurement());

    h.core.endCallbackMeasurement();
    CHECK(!h.core.isCallbackMeasurementInFlight());
    CHECK_EQ_STR(std::to_string(h.core.getCallbackMeasurementCount()), "1");
    CHECK(h.core.getProfiler().getSnapshot().current.cpuTimeValid);

    // A duplicated end is a no-op: it cannot commit a second duration.
    h.core.endCallbackMeasurement();
    CHECK_EQ_STR(std::to_string(h.core.getCallbackMeasurementCount()), "1");

    // A fresh callback measures again.
    CHECK(h.core.beginCallbackMeasurement());
    h.core.endCallbackMeasurement();
    CHECK_EQ_STR(std::to_string(h.core.getCallbackMeasurementCount()), "2");

    // onFrameStart / onFrameEnd are the same paired entry points.
    h.core.onFrameStart();
    h.core.onFrameEnd();
    CHECK_EQ_STR(std::to_string(h.core.getCallbackMeasurementCount()), "3");
    // An end without a begin cannot commit anything.
    h.core.onFrameEnd();
    CHECK_EQ_STR(std::to_string(h.core.getCallbackMeasurementCount()), "3");
}

// ---------------------------------------------------------------------------
// A callback duration is not a frame interval
// ---------------------------------------------------------------------------
void test_callbackIsNotFrameInterval() {
    g_currentTest = "callback is not a frame interval";
    Harness h;
    REQUIRE(h.start());
    h.beginLevel("Distinct", 2);
    h.object(1, 0, 0);
    h.complete();

    h.core.beginCallbackMeasurement();
    h.core.endCallbackMeasurement();

    const auto& snapshot = h.core.getProfiler().getSnapshot();
    // Measuring a callback must not create a frame interval sample.
    CHECK_EQ_STR(std::to_string(snapshot.frameSamples), "0");
    CHECK(!snapshot.hasValidData);
    CHECK(snapshot.current.cpuTimeValid);

    // A frame interval must not be reported as CPU callback time either: the
    // CPU field stays whatever the callback measurement wrote, and the frame
    // fields describe the interval.
    h.frames(3, 25.0);   // the first observation only sets the baseline
    const auto& after = h.core.getProfiler().getSnapshot();
    CHECK_EQ_STR(std::to_string(after.frameSamples), "2");
    CHECK(after.hasValidData);
    CHECK(after.current.frameTimeMs > 24.0 && after.current.frameTimeMs < 26.0);

    // The presentation keeps the two apart by name and by provenance.
    h.clock.advance(5.0);
    h.core.beginCallbackMeasurement();
    h.core.endCallbackMeasurement();
    // Analysis is throttled: force the pass that publishes the new count.
    h.core.getAdaptiveEngine().analyze();
    const auto view = h.view();
    const auto dashboard = buildDashboard(view, PresentationOptions{});
    const auto* cpu = findDashboardMetric(dashboard, "CPU CALLBACK");
    REQUIRE(cpu != nullptr);
    CHECK(cpu->state == ValueState::Measured);
    CHECK(contains(joinNotes(*cpu), "not whole-frame CPU work"));
    const auto* callbackSamples = findDashboardMetric(dashboard, "CALLBACK SAMPLES");
    REQUIRE(callbackSamples != nullptr);
    CHECK_EQ_STR(callbackSamples->value, "2");
}

// ---------------------------------------------------------------------------
// Pause and session boundaries reset the open measurement
// ---------------------------------------------------------------------------
void test_callbackResetOnPauseAndSession() {
    g_currentTest = "callback reset on pause and session";
    Harness h;
    REQUIRE(h.start());
    h.beginLevel("Reset", 3);
    h.object(1, 0, 0);
    h.complete();

    CHECK(h.core.beginCallbackMeasurement());
    h.core.onGameplayPaused();
    CHECK(!h.core.isCallbackMeasurementInFlight());
    // The in-flight end cannot commit a duration that spans the pause.
    h.core.endCallbackMeasurement();
    CHECK_EQ_STR(std::to_string(h.core.getCallbackMeasurementCount()), "0");
    CHECK(h.core.beginCallbackMeasurement() == false);  // paused: no measurement
    h.core.onGameplayResumed();
    CHECK(h.core.beginCallbackMeasurement());

    // A session boundary drops the measurement and the session count.
    h.beginLevel("Next", 4);
    CHECK(!h.core.isCallbackMeasurementInFlight());
    h.core.endCallbackMeasurement();
    CHECK_EQ_STR(std::to_string(h.core.getCallbackMeasurementCount()), "0");
}

// ---------------------------------------------------------------------------
// Duplicate object notifications never inflate the count
// ---------------------------------------------------------------------------
void test_duplicateObjects() {
    g_currentTest = "duplicate object notifications";
    Harness h;
    REQUIRE(h.start());
    h.beginLevel("Duplicates", 5);
    h.object(41, 100, 100);
    h.object(42, 200, 100, 13);
    // The same object reported again must update, not count twice.
    h.object(41, 150, 100);
    h.object(41, 150, 100);
    h.complete();

    const auto& profile = h.core.getAnalyzer().getProfile();
    CHECK_EQ_STR(std::to_string(profile.totalObjectCount), "2");
    CHECK_EQ_STR(std::to_string(profile.objectDistribution.at(
                     LevelAnalyzer::ObjectType::CUBE)), "1");

    // The published object count is the analysed content count.
    const auto& snapshot = h.core.getProfiler().getSnapshot();
    CHECK(snapshot.current.objectCountValid);
    CHECK_EQ_STR(std::to_string(snapshot.current.objectCount), "2");
}

// ---------------------------------------------------------------------------
// Dynamic additions, movement and removal
// ---------------------------------------------------------------------------
void test_dynamicLifecycle() {
    g_currentTest = "dynamic add/move/remove";
    Harness h;
    REQUIRE(h.start());
    h.beginLevel("Lifecycle", 6);
    h.object(1, 100, 100);
    h.complete();
    h.core.update();

    const auto& profile = h.core.getAnalyzer();
    CHECK_EQ_STR(std::to_string(profile.getObjectCount()), "1");
    CHECK_EQ_STR(std::to_string(profile.getProfile().regions.size()), "1");

    // Added after the scan, during the ACTIVE session.
    h.object(2, 5100, 100);
    CHECK_EQ_STR(std::to_string(profile.getObjectCount()), "2");
    h.core.update();
    CHECK_EQ_STR(std::to_string(profile.getProfile().regions.size()), "2");
    CHECK_EQ_STR(std::to_string(h.core.getProfiler().getSnapshot().current.objectCount), "2");

    // Movement within one bucket changes no region count.
    h.core.onObjectMoved(2, 5200, 140);
    h.core.update();
    CHECK_EQ_STR(std::to_string(profile.getProfile().regions.size()), "2");

    // Movement across the level moves the object to another bucket.
    h.core.onObjectMoved(2, 150, 150);
    h.core.update();
    CHECK_EQ_STR(std::to_string(profile.getProfile().regions.size()), "1");
    CHECK_EQ_STR(std::to_string(profile.getObjectCount()), "2");

    // Verified removal drops the object and its spatial contribution.
    h.core.onObjectRemoved(1);
    h.core.update();
    CHECK_EQ_STR(std::to_string(profile.getObjectCount()), "1");
    CHECK_EQ_STR(std::to_string(profile.getProfile().regions.size()), "1");
    CHECK_EQ_STR(std::to_string(h.core.getProfiler().getSnapshot().current.objectCount), "1");

    // A repeated removal is a no-op and cannot underflow anything.
    h.core.onObjectRemoved(1);
    CHECK_EQ_STR(std::to_string(profile.getObjectCount()), "1");
    CHECK_EQ_STR(std::to_string(profile.getProfile().totalObjectCount), "1");
}

// ---------------------------------------------------------------------------
// Objects added while the level is still loading are not counted twice
// ---------------------------------------------------------------------------
void test_loadingSessionIgnoresAdds() {
    g_currentTest = "loading ignores additions";
    Harness h;
    REQUIRE(h.start());
    h.beginLevel("Loading", 7);
    // Objects added while loading belong to this session and are counted once.
    h.object(1, 100, 100);
    CHECK_EQ_STR(std::to_string(h.core.getAnalyzer().getObjectCount()), "1");
    // The scan reports the same object: it must update, not count twice.
    h.object(1, 100, 100);
    h.object(2, 200, 100);
    CHECK_EQ_STR(std::to_string(h.core.getAnalyzer().getObjectCount()), "2");
    h.complete();
    CHECK_EQ_STR(std::to_string(h.core.getAnalyzer().getObjectCount()), "2");

    // Additions outside a session are ignored entirely.
    h.core.onLevelExit();
    h.core.onObjectAdded(3, 0, 0, 1);
    CHECK_EQ_STR(std::to_string(h.core.getAnalyzer().getObjectCount()), "0");
}

// ---------------------------------------------------------------------------
// Session cleanup and object-id reuse
// ---------------------------------------------------------------------------
void test_sessionCleanupAndIdReuse() {
    g_currentTest = "session cleanup and id reuse";
    Harness h;
    REQUIRE(h.start());
    h.beginLevel("First", 8);
    h.object(9, 100, 100);
    h.object(10, 300, 100);
    h.complete();
    const uint64_t generation = h.core.getSessionGeneration();
    CHECK_EQ_STR(std::to_string(h.core.getAnalyzer().getObjectCount()), "2");

    h.core.onLevelExit();
    CHECK_EQ_STR(std::to_string(h.core.getAnalyzer().getObjectCount()), "0");
    CHECK(!h.core.getAnalyzer().hasProfile());
    CHECK(!h.view().hasProfile);
    // No object may survive as a stale published count either.
    CHECK(!h.core.getProfiler().getSnapshot().current.objectCountValid);

    // The same ids in a new session are new objects, not duplicates.
    h.beginLevel("Second", 9);
    CHECK(h.core.getSessionGeneration() == generation + 1);
    h.object(9, 100, 100);
    h.object(10, 300, 100);
    h.complete();
    CHECK_EQ_STR(std::to_string(h.core.getAnalyzer().getObjectCount()), "2");
    CHECK_EQ_STR(h.core.getAnalyzer().getProfile().levelName, "Second");
}

// ---------------------------------------------------------------------------
// Unavailable metrics are never invented
// ---------------------------------------------------------------------------
void test_unavailableMetrics() {
    g_currentTest = "unavailable metrics";
    Harness h;
    REQUIRE(h.start());
    h.beginLevel("Unavailable", 10);
    h.object(1, 0, 0);
    h.complete();
    h.frames(10, 16.67);

    const auto& snapshot = h.core.getProfiler().getSnapshot();
    // GPU time, memory, draw calls, visible objects and particles have no
    // verified producer in this build.
    CHECK(!snapshot.current.gpuTimeValid);
    CHECK(!snapshot.current.memoryValid);
    CHECK(!snapshot.current.drawCallCountValid);
    CHECK(!snapshot.current.visibleObjectCountValid);
    CHECK(!snapshot.current.particleCountValid);
    // A count of callback measurements is real data, not an unavailable value.
    CHECK(snapshot.current.callbackMeasurements == 0);

    const auto view = h.view();
    const auto dashboard = buildDashboard(view, PresentationOptions{});
    CHECK(findDashboardMetric(dashboard, "GPU TIME")->state == ValueState::Unavailable);

    const auto hud = buildHud(view);
    // The callback line is present and explicitly not instrumented.
    const auto* cpu = findHudLine(hud, "CPU CALLBACK");
    REQUIRE(cpu != nullptr);
    CHECK(cpu->state == ValueState::Unavailable);
    CHECK_EQ_STR(cpu->value, "NOT INSTRUMENTED");

    // Structural weight stays labelled as a dimensionless heuristic.
    const auto* weight = findDashboardMetric(dashboard, "STRUCTURAL WEIGHT");
    REQUIRE(weight != nullptr);
    CHECK(contains(joinNotes(*weight), "dimensionless"));
    CHECK(!contains(weight->value, "ms"));
}

// ---------------------------------------------------------------------------
// Optimisation stubs never report false success
// ---------------------------------------------------------------------------
void test_optimisationStubs() {
    g_currentTest = "optimisation stubs";
    Profiler profiler;
    LevelAnalyzer analyzer;
    analyzer.beginLevelScan("Stub", 11);
    for (int i = 0; i < 40; ++i) analyzer.addObject(i, i * 50, 100, 1);
    analyzer.endLevelScan();

    CPULiberationEngine cpu(profiler, analyzer);
    cpu.enable();
    // v0.5 implements the safe sprite fast-path and the particle budget;
    // the legacy structural actions are still NOT IMPLEMENTED.
    CHECK(cpu.isImplemented());
    CHECK(contains(cpu.getStatus(), "NOT IMPLEMENTED"));
    // Every action reports NOT IMPLEMENTED, never success.
    CHECK(!cpu.executeAction(CPULiberationEngine::CPULiberationAction::STATIC_CACHING));
    CHECK(!cpu.executeAction(CPULiberationEngine::CPULiberationAction::INCREASE_OBJECT_POOLING));
    CHECK(!cpu.executeActions(cpu.generateOptimizationActions()));
    CHECK(cpu.getOptimizationHistory().empty());   // nothing was applied

    // Analysis may still report opportunities; that is not an applied change.
    const auto report = cpu.analyze();
    CHECK(!report.empty());

    GPUAssistEngine gpu(profiler, analyzer);
    gpu.enable();
    // The batch filter and the GPU timer exist; GPU compute does not, and the
    // status still says so.
    CHECK(gpu.isImplemented());
    CHECK(contains(gpu.getStatus(), "NOT IMPLEMENTED"));
    CHECK(gpu.analyze().empty());   // no verifiable candidate
    CHECK(gpu.getHistory().empty());

    Harness h;
    REQUIRE(h.start());
    h.beginLevel("Adaptive", 12);
    h.object(1, 0, 0);
    h.complete();
    h.frames(20, 16.67);
    const auto result = h.core.getAdaptiveEngine().analyze();
    CHECK(!result.shouldOptimize);
    // Automatic optimisation is off by default, so nothing was applied
    // automatically. The one player default that is a real, confirmed switch
    // is the diagnostics workload, which only lowers FLEET APEX's own analysis
    // work. The experimental sprite fast-path is off by default.
    CHECK(h.core.getAdaptiveEngine().isOptimized());
    CHECK(h.core.optimization().appliedCount() == 1);
    CHECK(!h.core.optimization().isApplied(
        fleetapex::OptimizationFeature::CpuSpriteFastPath));
    CHECK(h.core.optimization().isApplied(
        fleetapex::OptimizationFeature::DiagnosticsWorkload));
    CHECK(h.core.getAdaptiveEngine().cpuLiberationImplemented());
    CHECK(h.core.getAdaptiveEngine().gpuAssistImplemented());

    // The dashboard reads the engine's own capability table, not a flag.
    const auto view = h.view();
    const auto dashboard = buildDashboard(view, PresentationOptions{});
    const auto* cpuCapability =
        findDashboardMetric(dashboard, "CPU sprite draw fast-path");
    const auto* gpuCapability = findDashboardMetric(dashboard, "Batch render filter");
    REQUIRE(cpuCapability != nullptr);
    REQUIRE(gpuCapability != nullptr);
    // The experimental sprite fast-path is off by default, so the capability
    // table reports it as disabled rather than as applied.
    CHECK_EQ_STR(cpuCapability->value, "DISABLED BY POLICY");
    // The batch filter needs device verification, so it is not permitted yet.
    CHECK_EQ_STR(gpuCapability->value, "DISABLED BY POLICY");
    const auto* applied = findDashboardMetric(dashboard, "APPLIED NOW");
    REQUIRE(applied != nullptr);
    // Only the diagnostics workload is on: the experimental sprite fast-path
    // is off by default, so a single action is applied.
    CHECK_EQ_STR(applied->value, "1");

    // GPU compute is genuinely not implemented, and the dashboard says so.
    const auto* compute = findMetric(dashboard.planned.metrics, "GPU COMPUTE FILTERING");
    REQUIRE(compute != nullptr);
    CHECK_EQ_STR(compute->value, "NOT IMPLEMENTED");

    // A view without the actuation layer can never claim a capability.
    EngineView claimed = view;
    claimed.optimization.available = false;
    const auto claimedDashboard = buildDashboard(claimed, PresentationOptions{});
    const auto* claimedState =
        findDashboardMetric(claimedDashboard, "OPTIMISATION STATE");
    REQUIRE(claimedState != nullptr);
    CHECK_EQ_STR(claimedState->value, "UNAVAILABLE");
}

// ---------------------------------------------------------------------------
// Missing / insufficient / stale / valid measurement states
// ---------------------------------------------------------------------------
void test_measurementStates() {
    g_currentTest = "measurement states";
    Harness h;
    REQUIRE(h.start());
    h.beginLevel("States", 13);
    h.object(1, 0, 0);
    h.complete();

    // No samples: nothing is measured (missing / collecting, never a number).
    auto view = h.view();
    auto dashboard = buildDashboard(view, PresentationOptions{});
    const auto* missing = findDashboardMetric(dashboard, "MEDIAN FRAME TIME");
    REQUIRE(missing != nullptr);
    CHECK(missing->state == ValueState::Collecting);

    // Fewer samples than the classifier minimum: real value, insufficient
    // basis.
    h.frames(3, 16.0);
    view = h.view();
    dashboard = buildDashboard(view, PresentationOptions{});
    const auto* insufficient = findDashboardMetric(dashboard, "MEDIAN FRAME TIME");
    REQUIRE(insufficient != nullptr);
    CHECK(insufficient->state == ValueState::Insufficient);
    CHECK(contains(joinNotes(*insufficient), "INSUFFICIENT"));

    // Above the minimum: a valid measured value.
    h.frames(10, 16.0);
    view = h.view();
    dashboard = buildDashboard(view, PresentationOptions{});
    const auto* valid = findDashboardMetric(dashboard, "MEDIAN FRAME TIME");
    REQUIRE(valid != nullptr);
    CHECK(valid->state == ValueState::Measured);
    CHECK_EQ_STR(valid->value, "16.00");

    // Cadence-bound: only a FULL window is cadence-bound, so fill it first.
    h.frames(115, 16.0);
    h.frames(5, 16.0);
    view = h.view();
    REQUIRE(view.snapshot != nullptr);
    REQUIRE(!view.snapshot->current.orderedStatisticsFresh);
    dashboard = buildDashboard(view, PresentationOptions{});
    const auto* stale = findDashboardMetric(dashboard, "MEDIAN FRAME TIME");
    REQUIRE(stale != nullptr);
    CHECK(stale->state == ValueState::Stale);

    // The four states render as four different machine-readable names.
    CHECK_EQ_STR(valueStateName(ValueState::Collecting), "collecting");
    CHECK_EQ_STR(valueStateName(ValueState::Insufficient), "insufficient");
    CHECK_EQ_STR(valueStateName(ValueState::Stale), "stale");
    CHECK_EQ_STR(valueStateName(ValueState::Measured), "measured");
}

// ---------------------------------------------------------------------------
// Analysis validation proves field values are copied from the source
// ---------------------------------------------------------------------------
void test_analysisProvenance() {
    g_currentTest = "analysis provenance";
    Harness h;
    REQUIRE(h.start());
    h.beginLevel("Provenance", 14);
    h.object(1, 0, 0);
    h.complete();
    h.frames(8, 16.67);

    h.core.beginCallbackMeasurement();
    h.core.endCallbackMeasurement();
    h.core.beginCallbackMeasurement();
    h.core.endCallbackMeasurement();

    const auto result = h.core.getAdaptiveEngine().analyze();
    CHECK(result.cpuCallbackMeasured);
    CHECK(result.callbackMeasurementCount == 2);
    CHECK(!result.gpuTimeAvailable);
    CHECK(!result.shouldOptimize);
    CHECK(result.structuralAvailable);
    CHECK(result.classificationValid);
    CHECK(contains(result.diagnostic, "cpu=measured"));
    CHECK(contains(result.diagnostic, "gpu=unavailable"));

    // The view and the analysis agree: one source, one answer.
    const auto view = h.view();
    CHECK(view.analysis == &h.core.getAdaptiveEngine().getAnalysis());
    CHECK(view.analysis->sessionGeneration == h.core.getSessionGeneration());
}

} // namespace

int main() {
    std::printf("FLEET APEX observability tests\n");

    test_callbackPairing();
    test_callbackIsNotFrameInterval();
    test_callbackResetOnPauseAndSession();
    test_duplicateObjects();
    test_dynamicLifecycle();
    test_loadingSessionIgnoresAdds();
    test_sessionCleanupAndIdReuse();
    test_unavailableMetrics();
    test_optimisationStubs();
    test_measurementStates();
    test_analysisProvenance();

    std::printf("checks: %d, failures: %d\n", g_checks, g_failures);
    if (g_failures != 0) {
        std::printf("RESULT: FAILED\n");
        return 1;
    }
    std::printf("RESULT: PASSED\n");
    return 0;
}
