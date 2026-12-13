/**
 * FLEET APEX v0.4 - UI presentation tests
 *
 * Exercises the REAL production presentation layer (src/UI/Presentation.cpp and
 * src/UI/UIPreferences.cpp) against the REAL engine (Profiler, LevelAnalyzer,
 * BottleneckClassifier, AdaptiveEngine, FleetCore).
 *
 * What this proves: every displayed string and state is derived from engine
 * data, unavailable values are never rendered as numbers, and preferences
 * persist and sanitise correctly.
 *
 * What this does NOT prove: that Geode renders the nodes, that touch input
 * works, or that the layout fits a real device. Those are runtime concerns and
 * are reported as unverified.
 *
 * Build and run (from FLEET_APEX/geode-mod):
 *
 *   g++ -std=c++17 -Wall -Wextra -Werror -Iinclude -Iinclude/Engine \
 *       src/Engine/Profiler.cpp src/Engine/LevelAnalyzer.cpp \
 *       src/Engine/BottleneckClassifier.cpp src/Engine/CPULiberationEngine.cpp \
 *       src/Engine/GPUAssistEngine.cpp src/Engine/AdaptiveEngine.cpp \
 *       src/Engine/FleetCore.cpp src/UI/Presentation.cpp src/UI/UIPreferences.cpp \
 *       tests/ui_presentation_tests.cpp -o ui_presentation_tests
 *   ./ui_presentation_tests
 */

#include "CPULiberationEngine.h"
#include "FleetCore.h"
#include "UI/DashboardStructure.h"
#include "UI/EngineView.h"
#include "UI/Presentation.h"
#include "UI/UIPreferences.h"

#include <cmath>
#include <cstdio>
#include <map>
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
        if (!(cond)) fail(__FILE__, __LINE__, "expected: " #cond);           \
    } while (0)

#define REQUIRE(cond)                                                        \
    do {                                                                     \
        ++g_checks;                                                          \
        if (!(cond)) {                                                        \
            fail(__FILE__, __LINE__, "required: " #cond);                    \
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
                 std::string(#actual) + " expected \"" + e_ + "\", got \"" +  \
                     a_ + "\"");                                             \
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

/// Wraps a real FleetCore so tests exercise production lifecycle code.
struct Harness {
    FleetCore core;
    FakeClock clock;
    bool started = false;

    bool start() {
        FleetCore::Config config;
        config.enableProfiling = true;
        config.enableLevelAnalysis = true;
        config.enableAutoOptimization = false;
        config.frameHistorySize = 120;
        core.setConfig(config);
        started = core.initialize();
        if (started) core.getProfiler().setFrameClock(&clock);
        return started;
    }

    void beginLevel(const std::string& name, int32_t id) {
        core.onLevelLoadStarted(name, id);
    }

    void objects(int count) {
        for (int i = 0; i < count; ++i) {
            core.onObjectAdded(i, 100 * i, 200, 1);
        }
    }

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

const Metric* findMetric(const Section& section, const std::string& label) {
    return findMetric(section.metrics, label);
}

const Section* findSection(const DashboardModel& model, const std::string& title) {
    for (const auto& section : model.sections) {
        if (section.title == title) return &section;
    }
    return nullptr;
}

const Metric* findDashboardMetric(const DashboardModel& model, const std::string& label) {
    for (const auto& section : model.sections) {
        if (const auto* metric = findMetric(section, label)) return metric;
    }
    if (const auto* metric = findMetric(model.planned, label)) return metric;
    return nullptr;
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

/// In-memory PreferenceStore that records writes, so persistence is testable
/// without Geode.
class MemoryStore final : public PreferenceStore {
public:
    bool getBool(const std::string& key, bool fallback) override {
        auto it = m_values.find(key);
        if (it == m_values.end()) return fallback;
        return it->second != "0";
    }
    void setBool(const std::string& key, bool value) override {
        m_values[key] = value ? "1" : "0";
        ++writes;
    }
    int getInt(const std::string& key, int fallback) override {
        auto it = m_values.find(key);
        if (it == m_values.end()) return fallback;
        try {
            return std::stoi(it->second);
        } catch (...) {
            return fallback;
        }
    }
    void setInt(const std::string& key, int value) override {
        m_values[key] = std::to_string(value);
        ++writes;
    }

    void put(const std::string& key, const std::string& value) { m_values[key] = value; }

    std::map<std::string, std::string> m_values;
    int writes = 0;
};

// ---------------------------------------------------------------------------
// Test 1 - valid profiler data
// ---------------------------------------------------------------------------
void test_validProfilerData() {
    g_currentTest = "valid profiler data";
    Harness h;
    REQUIRE(h.start());
    h.beginLevel("Valid", 11);
    h.objects(4);
    h.core.onLevelLoadComplete();
    h.frames(20, 16.67);

    auto view = h.view();
    REQUIRE(view.snapshot != nullptr);

    const auto hud = buildHud(view);
    const auto* fps = findHudLine(hud, "FPS");
    REQUIRE(fps != nullptr);
    CHECK(fps->state == ValueState::Measured);
    CHECK_EQ_STR(fps->value, "60.0");

    const auto* frame = findHudLine(hud, "FRAME");
    REQUIRE(frame != nullptr);
    CHECK(frame->state == ValueState::Measured);
    CHECK_EQ_STR(frame->value, "16.67 ms");

    const auto dashboard = buildDashboard(view, PresentationOptions{});
    const auto* dashFps = findDashboardMetric(dashboard, "FPS");
    REQUIRE(dashFps != nullptr);
    CHECK(dashFps->state == ValueState::Measured);

    const auto* mean = findDashboardMetric(dashboard, "MEAN FRAME TIME");
    REQUIRE(mean != nullptr);
    CHECK(mean->state == ValueState::Measured);
    CHECK(contains(mean->value, "16.6"));

    const auto* median = findDashboardMetric(dashboard, "MEDIAN FRAME TIME");
    REQUIRE(median != nullptr);
    CHECK(median->state == ValueState::Measured);
    CHECK(contains(median->value, "16.67"));

    // 20 observations produce 19 intervals: the first observation only
    // establishes the timestamp baseline.
    const auto* samples = findDashboardMetric(dashboard, "FRAME SAMPLES");
    REQUIRE(samples != nullptr);
    CHECK_EQ_STR(samples->value, "19");
}

// ---------------------------------------------------------------------------
// Test 2 - insufficient data never invents numbers
// ---------------------------------------------------------------------------
void test_insufficientData() {
    g_currentTest = "insufficient data";
    Harness h;
    REQUIRE(h.start());
    h.beginLevel("Empty", 12);
    h.core.onLevelLoadComplete();

    auto view = h.view();
    const auto hud = buildHud(view);
    const auto* fps = findHudLine(hud, "FPS");
    REQUIRE(fps != nullptr);
    CHECK(fps->state == ValueState::Collecting);
    CHECK_EQ_STR(fps->value, "COLLECTING");

    const auto dashboard = buildDashboard(view, PresentationOptions{});
    const auto* dashFps = findDashboardMetric(dashboard, "FPS");
    REQUIRE(dashFps != nullptr);
    CHECK(dashFps->state != ValueState::Measured);
    CHECK(dashFps->value != "0.0");

    const auto* median = findDashboardMetric(dashboard, "MEDIAN FRAME TIME");
    REQUIRE(median != nullptr);
    CHECK(median->state == ValueState::Collecting);
    CHECK_EQ_STR(median->value, "NOT MEASURED");

    // Sample count is a real zero and is reported as a real zero.
    const auto* samples = findDashboardMetric(dashboard, "FRAME SAMPLES");
    REQUIRE(samples != nullptr);
    CHECK_EQ_STR(samples->value, "0");
    CHECK(samples->state == ValueState::Measured);

    CHECK(!dashboard.graph.available);
    CHECK(!dashboard.graph.emptyReason.empty());
}

// ---------------------------------------------------------------------------
// Test 3 - stale ordered statistics are marked stale
// ---------------------------------------------------------------------------
void test_staleOrderedStatistics() {
    g_currentTest = "stale ordered statistics";
    Harness h;
    REQUIRE(h.start());
    h.beginLevel("Stale", 13);
    h.objects(2);
    h.core.onLevelLoadComplete();

    // Fill the window, then commit a few samples that the ordered cache has not
    // yet seen: the published median/P99/worst are now behind the window.
    h.frames(120, 16.67);
    h.frames(5, 16.67);

    auto view = h.view();
    REQUIRE(view.snapshot != nullptr);
    REQUIRE(!view.snapshot->current.orderedStatisticsFresh);

    const auto dashboard = buildDashboard(view, PresentationOptions{});
    const auto* median = findDashboardMetric(dashboard, "MEDIAN FRAME TIME");
    REQUIRE(median != nullptr);
    CHECK(median->state == ValueState::Stale);
    CHECK(contains(joinNotes(*median), "STALE"));
    CHECK(contains(joinNotes(*median), "since recompute"));

    const auto* freshness = findDashboardMetric(dashboard, "ORDERED STATS");
    REQUIRE(freshness != nullptr);
    CHECK(freshness->state == ValueState::Stale);
    CHECK(contains(freshness->value, "STALE"));

    const auto hud = buildHud(view);
    const auto* stats = findHudLine(hud, "STATS");
    REQUIRE(stats != nullptr);
    CHECK(stats->state == ValueState::Stale);
    CHECK_EQ_STR(stats->value, "STALE");
}

// ---------------------------------------------------------------------------
// Test 4 - missing CPU timing is unavailable, never zero
// ---------------------------------------------------------------------------
void test_missingCpuTiming() {
    g_currentTest = "missing CPU timing";
    Harness h;
    REQUIRE(h.start());
    h.beginLevel("NoCpu", 14);
    h.objects(2);
    h.core.onLevelLoadComplete();
    h.frames(15, 16.67);

    auto view = h.view();
    REQUIRE(view.analysis != nullptr);
    CHECK(!view.analysis->cpuCallbackMeasured);

    const auto hud = buildHud(view);
    const auto* cpu = findHudLine(hud, "CPU CALLBACK");
    REQUIRE(cpu != nullptr);
    CHECK(cpu->state == ValueState::Unavailable);
    CHECK_EQ_STR(cpu->value, "NOT INSTRUMENTED");

    const auto dashboard = buildDashboard(view, PresentationOptions{});
    const auto* dashCpu = findDashboardMetric(dashboard, "CPU CALLBACK");
    REQUIRE(dashCpu != nullptr);
    CHECK(dashCpu->state == ValueState::Unavailable);
    CHECK_EQ_STR(dashCpu->value, "NOT INSTRUMENTED");
    CHECK(!contains(dashCpu->value, "0.00"));
}

// ---------------------------------------------------------------------------
// Test 5 - missing GPU timing is unavailable
// ---------------------------------------------------------------------------
void test_missingGpuTiming() {
    g_currentTest = "missing GPU timing";
    Harness h;
    REQUIRE(h.start());
    h.beginLevel("NoGpu", 15);
    h.objects(2);
    h.core.onLevelLoadComplete();
    h.frames(15, 16.67);

    auto view = h.view();
    const auto hud = buildHud(view);
    const auto* gpu = findHudLine(hud, "GPU");
    REQUIRE(gpu != nullptr);
    CHECK(gpu->state == ValueState::Unavailable);
    CHECK_EQ_STR(gpu->value, "UNAVAILABLE");

    const auto dashboard = buildDashboard(view, PresentationOptions{});
    const auto* dashGpu = findDashboardMetric(dashboard, "GPU TIME");
    REQUIRE(dashGpu != nullptr);
    CHECK(dashGpu->state == ValueState::Unavailable);
    CHECK_EQ_STR(dashGpu->value, "UNAVAILABLE");

    // The per-feature list must not contradict the status rows: with no GPU
    // timer ring this build cannot execute a timer query, so offering the
    // feature as AVAILABLE (merely because the policy permits it) was a lie.
    const auto* feature = findDashboardMetric(dashboard, "GPU timer queries");
    REQUIRE(feature != nullptr);
    CHECK(feature->state == ValueState::Inactive);
    CHECK_EQ_STR(feature->value, "UNAVAILABLE IN THIS BUILD");
}

// ---------------------------------------------------------------------------
// Test 6 - level structure values and labels
// ---------------------------------------------------------------------------
void test_levelStructure() {
    g_currentTest = "level structure";
    Harness h;
    REQUIRE(h.start());
    h.beginLevel("Structured", 16);
    h.objects(7);
    h.core.onLevelLoadComplete();

    auto view = h.view();
    REQUIRE(view.hasProfile);

    const auto dashboard = buildDashboard(view, PresentationOptions{});
    const auto* total = findDashboardMetric(dashboard, "LEVEL OBJECTS");
    REQUIRE(total != nullptr);
    CHECK_EQ_STR(total->value, "7");
    CHECK(contains(joinNotes(*total), "not CPU time"));

    const auto* weight = findDashboardMetric(dashboard, "STRUCTURAL WEIGHT");
    REQUIRE(weight != nullptr);
    CHECK(weight->state == ValueState::Measured);
    CHECK(contains(joinNotes(*weight), "dimensionless"));

    const auto* dynamic = findDashboardMetric(dashboard, "DYNAMIC OBJECTS");
    REQUIRE(dynamic != nullptr);
    CHECK_EQ_STR(dynamic->value, "7");

    // Hiding level details removes only that section.
    PresentationOptions options;
    options.showLevelDetails = false;
    const auto hidden = buildDashboard(view, options);
    CHECK(findSection(hidden, "LEVEL ANALYSIS") == nullptr);
    CHECK(findSection(hidden, "OVERVIEW") != nullptr);
}

// ---------------------------------------------------------------------------
// Test 7 - every classification state renders with its real name
// ---------------------------------------------------------------------------
void test_classificationStates() {
    g_currentTest = "classification states";
    Harness h;
    REQUIRE(h.start());
    h.beginLevel("Classify", 17);
    h.objects(2);
    h.core.onLevelLoadComplete();

    struct Case {
        BottleneckClassifier::BottleneckState state;
        bool valid;
        ValueState expectedUiState;
    };
    const Case cases[] = {
        {BottleneckClassifier::BottleneckState::STABLE, true, ValueState::Measured},
        {BottleneckClassifier::BottleneckState::CPU_BOUND, true, ValueState::Problem},
        {BottleneckClassifier::BottleneckState::GPU_BOUND, true, ValueState::Problem},
        {BottleneckClassifier::BottleneckState::MEMORY_BOUND, true, ValueState::Problem},
        {BottleneckClassifier::BottleneckState::FRAME_TIME_UNSTABLE, true, ValueState::Warning},
    };

    for (const auto& testCase : cases) {
        AdaptiveEngine::AnalysisResult analysis;
        analysis.bottleneck = testCase.state;
        analysis.classificationValid = testCase.valid;
        analysis.bottleneckName = BottleneckClassifier::stateName(testCase.state);
        analysis.classificationReason = "synthetic reason for the presentation test";
        analysis.hasFrameData = true;
        analysis.sampleCount = 40;
        analysis.sufficientSamples = true;
        analysis.averageFrameTimeMs = 18.0;

        EngineView view = h.view();
        view.analysis = &analysis;
        view.hasAnalysis = true;
        view.targetFrameTimeMs = 16.67;

        const auto dashboard = buildDashboard(view, PresentationOptions{});
        const auto* metric = findDashboardMetric(dashboard, "CLASSIFICATION");
        REQUIRE(metric != nullptr);
        // The name shown is the classifier's own name for the state.
        CHECK_EQ_STR(metric->value, BottleneckClassifier::stateName(testCase.state));
        CHECK(metric->state == testCase.expectedUiState);

        const auto* identified = findDashboardMetric(dashboard, "SOURCE IDENTIFIED");
        REQUIRE(identified != nullptr);
        CHECK_EQ_STR(identified->value, "YES");
    }
}

// ---------------------------------------------------------------------------
// Test 8 - UNKNOWN / INSUFFICIENT_DATA are never healthy
// ---------------------------------------------------------------------------
void test_unknownIsNotHealthy() {
    g_currentTest = "unknown state is not healthy";
    Harness h;
    REQUIRE(h.start());
    h.beginLevel("Unknown", 18);
    h.objects(1);
    h.core.onLevelLoadComplete();
    h.frames(3, 16.67);  // below the classifier minimum

    auto view = h.view();
    REQUIRE(view.analysis != nullptr);
    CHECK(view.analysis->bottleneck ==
          BottleneckClassifier::BottleneckState::INSUFFICIENT_DATA);
    CHECK(!view.analysis->classificationValid);

    const auto dashboard = buildDashboard(view, PresentationOptions{});
    const auto* metric = findDashboardMetric(dashboard, "CLASSIFICATION");
    REQUIRE(metric != nullptr);
    CHECK(metric->state != ValueState::Measured);
    CHECK(metric->state != ValueState::Problem);
    CHECK(metric->value != "STABLE");

    const auto* identified = findDashboardMetric(dashboard, "SOURCE IDENTIFIED");
    REQUIRE(identified != nullptr);
    CHECK_EQ_STR(identified->value, "NO");

    const auto hud = buildHud(view);
    const auto* state = findHudLine(hud, "STATE");
    REQUIRE(state != nullptr);
    CHECK_EQ_STR(state->value, "UNIDENTIFIED");
    // UNIDENTIFIED is insufficient evidence, never healthy and never a problem.
    CHECK(state->state == ValueState::Insufficient ||
          state->state == ValueState::Collecting || state->state == ValueState::Warning);

    // A synthetic UNKNOWN with no valid evidence behaves the same way.
    AdaptiveEngine::AnalysisResult analysis;
    analysis.bottleneck = BottleneckClassifier::BottleneckState::UNKNOWN;
    analysis.classificationValid = false;
    EngineView unknown = h.view();
    unknown.analysis = &analysis;
    unknown.hasAnalysis = true;
    const auto unknownDashboard = buildDashboard(unknown, PresentationOptions{});
    const auto* unknownMetric = findDashboardMetric(unknownDashboard, "CLASSIFICATION");
    REQUIRE(unknownMetric != nullptr);
    CHECK(unknownMetric->state != ValueState::Measured);
    CHECK(unknownMetric->state != ValueState::Problem);
}

// ---------------------------------------------------------------------------
// Test 9 - session transition drops the previous level's information
// ---------------------------------------------------------------------------
void test_sessionTransition() {
    g_currentTest = "session transition";
    Harness h;
    REQUIRE(h.start());

    h.beginLevel("First", 21);
    h.objects(9);
    h.core.onLevelLoadComplete();
    h.frames(10, 16.67);

    const uint64_t firstGeneration = h.core.getSessionGeneration();
    auto first = h.view();
    const auto firstDashboard = buildDashboard(first, PresentationOptions{});
    const auto* firstObjects = findDashboardMetric(firstDashboard, "LEVEL OBJECTS");
    REQUIRE(firstObjects != nullptr);
    CHECK_EQ_STR(firstObjects->value, "9");

    h.core.onLevelExit();
    const auto between = h.view();
    const auto betweenDashboard = buildDashboard(between, PresentationOptions{});
    const auto* betweenObjects = findDashboardMetric(betweenDashboard, "LEVEL OBJECTS");
    REQUIRE(betweenObjects != nullptr);
    CHECK(betweenObjects->state != ValueState::Measured);
    const auto* session = findDashboardMetric(betweenDashboard, "SESSION");
    REQUIRE(session != nullptr);
    CHECK_EQ_STR(session->value, "NONE");

    h.beginLevel("Second", 22);
    h.objects(3);
    h.core.onLevelLoadComplete();

    auto second = h.view();
    CHECK(h.core.getSessionGeneration() == firstGeneration + 1);
    const auto secondDashboard = buildDashboard(second, PresentationOptions{});
    const auto* secondObjects = findDashboardMetric(secondDashboard, "LEVEL OBJECTS");
    REQUIRE(secondObjects != nullptr);
    CHECK_EQ_STR(secondObjects->value, "3");
    CHECK(contains(secondDashboard.context, "Second"));

    const auto hud = buildHud(second);
    const auto* fps = findHudLine(hud, "FPS");
    REQUIRE(fps != nullptr);
    CHECK(fps->state == ValueState::Collecting);  // the new session has no samples yet
}

// ---------------------------------------------------------------------------
// Test 10 - HUD visibility preference is respected
// ---------------------------------------------------------------------------
void test_hudVisibility() {
    g_currentTest = "HUD visibility";
    MemoryStore store;
    Preferences prefs = loadPreferences(store, false);
    CHECK(!prefs.hudVisible);  // existing config default preserved

    prefs.hudVisible = true;
    savePreferences(store, prefs);
    setCurrent(prefs);
    CHECK(current().hudVisible);

    const Preferences reloaded = loadPreferences(store, false);
    CHECK(reloaded.hudVisible);

    current().hudVisible = false;
    savePreferences(store, current());
    CHECK(!loadPreferences(store, true).hudVisible);
    CHECK(!loadPreferences(store, false).hudVisible);

    // The default applies only when nothing has been saved.
    MemoryStore empty;
    CHECK(!loadPreferences(empty, false).hudVisible);
    CHECK(loadPreferences(empty, true).hudVisible);
}

// ---------------------------------------------------------------------------
// Test 11 - opening the dashboard does not disturb engine state
// ---------------------------------------------------------------------------
void test_dashboardDoesNotResetEngine() {
    g_currentTest = "dashboard does not reset the engine";
    Harness h;
    REQUIRE(h.start());
    h.beginLevel("Stable", 31);
    h.objects(5);
    h.core.onLevelLoadComplete();
    h.frames(40, 16.67);

    const size_t samplesBefore = h.core.getProfiler().getSnapshot().frameSamples;
    const uint64_t generationBefore = h.core.getAdaptiveEngine().getAnalysisGeneration();
    const uint64_t sessionBefore = h.core.getSessionGeneration();

    for (int i = 0; i < 5; ++i) {
        auto view = h.view();
        const auto model = buildDashboard(view, PresentationOptions{});
        (void)model;
        const auto hud = buildHud(view);
        (void)hud;
    }

    CHECK(h.core.getProfiler().getSnapshot().frameSamples == samplesBefore);
    CHECK(h.core.getAdaptiveEngine().getAnalysisGeneration() == generationBefore);
    CHECK(h.core.getSessionGeneration() == sessionBefore);
    CHECK(h.core.hasActiveSession());
}

// ---------------------------------------------------------------------------
// Test 12 - optimisation features are visibly unavailable
// ---------------------------------------------------------------------------
void test_optimisationFeaturesUnavailable() {
    g_currentTest = "optimisation features unavailable";
    Harness h;
    REQUIRE(h.start());
    h.beginLevel("Flags", 41);
    h.objects(2);
    h.core.onLevelLoadComplete();
    h.frames(12, 16.67);

    auto view = h.view();
    // Configuration flags alone must never make a feature look applied.
    view.cpuLiberationEnabled = true;
    view.gpuAssistEnabled = true;
    view.autoOptimizationEnabled = true;

    const auto dashboard = buildDashboard(view, PresentationOptions{});

    // The live section reads the actuation layer, not the flags: the flags did
    // not apply anything, only the player's safe default (the diagnostics
    // workload) is on. Automation is still off by default, and the experimental
    // sprite fast-path is off by default too.
    const auto* applied = findDashboardMetric(dashboard, "APPLIED NOW");
    REQUIRE(applied != nullptr);
    CHECK_EQ_STR(applied->value, "1");
    const auto* automation = findDashboardMetric(dashboard, "AUTOMATIC OPTIMISATION");
    REQUIRE(automation != nullptr);
    CHECK_EQ_STR(automation->value, "OFF");

    // Genuinely unimplemented capabilities stay explicitly labelled.
    const auto* compute = findMetric(dashboard.planned, "GPU COMPUTE FILTERING");
    REQUIRE(compute != nullptr);
    CHECK_EQ_STR(compute->value, "NOT IMPLEMENTED");
    CHECK(compute->state == ValueState::Unavailable);
    const auto* batch = findMetric(dashboard.planned, "GPU BATCH ACTIVATION");
    REQUIRE(batch != nullptr);
    CHECK_EQ_STR(batch->value, "NOT ACTIVATED");
    // The heading names the running build, not a hardcoded release literal: it
    // is the same FLEET_APEX_VERSION the HUD footer reports.
    CHECK_EQ_STR(dashboard.planned.title, std::string("NOT IMPLEMENTED IN v") + FLEET_APEX_VERSION);
    CHECK(dashboard.planned.title.find(FLEET_APEX_VERSION) != std::string::npos);

    // The ENGINE STATUS row reports the live actuation layer, not a stale
    // "NOT IMPLEMENTED" claim: the layer exists and applies the safe defaults.
    const auto* engineSection = findSection(dashboard, "ENGINE STATUS");
    REQUIRE(engineSection != nullptr);
    const auto* layer = findMetric(*engineSection, "OPTIMISATION LAYER");
    REQUIRE(layer != nullptr);
    CHECK(layer->state == ValueState::Measured);
    CHECK_EQ_STR(layer->value, "IMPLEMENTED");

    // The stale "particle creation cap NOT WIRED" claim is gone: the budget
    // has its own truthful rows in OPTIMISATION instead.
    CHECK(findMetric(dashboard.planned, "PARTICLE CREATION CAP") == nullptr);
    CHECK(findDashboardMetric(dashboard, "PARTICLE CREATION CAP") == nullptr);
}

// ---------------------------------------------------------------------------
// Test 12b - particle budget states are distinct and truthful
// ---------------------------------------------------------------------------
void test_particleBudgetPresentation() {
    g_currentTest = "particle budget presentation";

    EngineView view;
    view.optimization.available = true;
    view.optimization.particleBudget.supported = true;
    view.optimization.particleBudget.supportReason =
        "available on macOS (hook installed); device verification pending";
    view.optimization.particleBudget.configuredCap = 1500;
    view.optimization.particleBudget.effectiveCap = 1500;

    // Available but disabled: not the same as unavailable.
    auto dashboard = buildDashboard(view, PresentationOptions{});
    const auto* status = findDashboardMetric(dashboard, "PARTICLE BUDGET");
    REQUIRE(status != nullptr);
    CHECK_EQ_STR(status->value, "AVAILABLE - DISABLED");
    CHECK(status->state == ValueState::Inactive);

    // The PERFORMANCE profile offers it, but consent is still required.
    view.optimization.particleBudget.offerFromProfile = true;
    dashboard = buildDashboard(view, PresentationOptions{});
    status = findDashboardMetric(dashboard, "PARTICLE BUDGET");
    REQUIRE(status != nullptr);
    CHECK_EQ_STR(status->value, "AVAILABLE - CONSENT REQUIRED");
    CHECK(status->state == ValueState::Inactive);

    // Consent saved, but the executor has not confirmed: never APPLIED.
    view.optimization.particleBudget.consentEnabled = true;
    dashboard = buildDashboard(view, PresentationOptions{});
    status = findDashboardMetric(dashboard, "PARTICLE BUDGET");
    REQUIRE(status != nullptr);
    CHECK_EQ_STR(status->value, "CONSENTED, NOT APPLIED");
    CHECK(status->state == ValueState::Warning);

    // Confirmed by the executor: APPLIED, with the clamp counters.
    view.optimization.particleBudget.applied = true;
    view.optimization.particleBudget.clampedSystems = 7;
    view.optimization.particleBudget.requestedTotal = 21000;
    view.optimization.particleBudget.effectiveTotal = 10500;
    dashboard = buildDashboard(view, PresentationOptions{});
    status = findDashboardMetric(dashboard, "PARTICLE BUDGET");
    REQUIRE(status != nullptr);
    CHECK_EQ_STR(status->value, "APPLIED");
    CHECK(status->state == ValueState::Measured);

    const auto* clamps = findDashboardMetric(dashboard, "BUDGET CLAMPS");
    REQUIRE(clamps != nullptr);
    CHECK_EQ_STR(clamps->value, "7");
    const auto* requests = findDashboardMetric(dashboard, "PARTICLE REQUESTS");
    REQUIRE(requests != nullptr);
    CHECK_EQ_STR(requests->value, "21000 -> 10500");
    const auto* cap = findDashboardMetric(dashboard, "BUDGET CAP");
    REQUIRE(cap != nullptr);
    CHECK_EQ_STR(cap->value, "1500");
    const auto* platform = findDashboardMetric(dashboard, "BUDGET PLATFORM");
    REQUIRE(platform != nullptr);
    CHECK_EQ_STR(platform->value, "SUPPORTED");

    // Unsupported platform: disabled control, explicit reason, never APPLIED.
    view.optimization.particleBudget.supported = false;
    view.optimization.particleBudget.applied = false;
    view.optimization.particleBudget.consentEnabled = true;
    view.optimization.particleBudget.supportReason =
        "unavailable on Android: the particle-creation binding is inlined";
    dashboard = buildDashboard(view, PresentationOptions{});
    status = findDashboardMetric(dashboard, "PARTICLE BUDGET");
    REQUIRE(status != nullptr);
    CHECK_EQ_STR(status->value, "UNAVAILABLE");
    CHECK(status->state == ValueState::Unavailable);
    platform = findDashboardMetric(dashboard, "BUDGET PLATFORM");
    REQUIRE(platform != nullptr);
    CHECK_EQ_STR(platform->value, "UNSUPPORTED");
    REQUIRE(!platform->noteLines.empty());
    CHECK(platform->noteLines.at(0).find("unavailable on Android") == 0);

    // Engine truth on this host: no verified hook, so no APPLIED and no
    // runtime change from apply().
    Harness h;
    REQUIRE(h.start());
    CHECK(!h.core.particleBudgetSupported());
    CHECK(!h.core.particleBudgetSupportReason().empty());
    CHECK(!h.core.apply(OptimizationFeature::CpuParticleBudget));
    CHECK(!h.core.active(OptimizationFeature::CpuParticleBudget));
    CHECK(!h.core.particleBudgetActive());

    auto config = h.core.getConfig();
    config.enableParticleBudget = true;
    config.particleBudget = 0;   // invalid, must be rejected safely
    h.core.setConfig(config);
    CHECK(h.core.particleBudgetCap() == kDefaultParticleBudget);
    config.particleBudget = static_cast<size_t>(1) << 40;
    h.core.setConfig(config);
    CHECK(h.core.particleBudgetCap() == kDefaultParticleBudget);
    config.particleBudget = 2000;
    h.core.setConfig(config);
    CHECK(h.core.particleBudgetCap() == 2000);

    // Diagnostics counters only move when a creation hook records a clamp;
    // ordinary frames never count as a budget application.
    CHECK(h.core.particleBudgetClampedSystems() == 0);
    CHECK(h.core.particleBudgetRequestedTotal() == 0);
    h.frames(4, 16.67);
    CHECK(h.core.particleBudgetClampedSystems() == 0);
    h.core.recordParticleBudget(5000, 1500);
    CHECK(h.core.particleBudgetClampedSystems() == 1);
    CHECK(h.core.particleBudgetRequestedTotal() == 5000);
    CHECK(h.core.particleBudgetEffectiveTotal() == 1500);
    h.core.recordParticleBudget(200, 200);
    CHECK(h.core.particleBudgetClampedSystems() == 2);
    CHECK(h.core.particleBudgetRequestedTotal() == 5200);

    // Cumulative counters saturate instead of wrapping.
    CHECK(CPULiberationEngine::saturatingAdd(UINT64_MAX, 1) == UINT64_MAX);
    CHECK(CPULiberationEngine::saturatingAdd(UINT64_MAX - 1, 1) == UINT64_MAX);
    CHECK(CPULiberationEngine::saturatingAdd(10, 5) == 15);

    // Profile transitions: PERFORMANCE neither grants nor clears an explicit
    // choice, CUSTOM preserves it, and selecting BALANCED clears it.
    auto profileConfig = h.core.getConfig();
    profileConfig.enableParticleBudget = true;
    profileConfig.particleBudget = 1200;
    profileConfig.defaultMode = AdaptiveEngine::PerformanceMode::SAFE;
    h.core.setConfig(profileConfig);
    CHECK(h.core.getConfig().enableParticleBudget);   // unrelated write kept it
    profileConfig.defaultMode = AdaptiveEngine::PerformanceMode::PERFORMANCE;
    h.core.setConfig(profileConfig);
    CHECK(h.core.getConfig().enableParticleBudget);   // offer, not consent
    profileConfig.defaultMode = AdaptiveEngine::PerformanceMode::CUSTOM;
    h.core.setConfig(profileConfig);
    CHECK(h.core.getConfig().enableParticleBudget);   // preserved by CUSTOM
    profileConfig.defaultMode = AdaptiveEngine::PerformanceMode::BALANCED;
    h.core.setConfig(profileConfig);
    CHECK(!h.core.getConfig().enableParticleBudget);  // BALANCED clears it

    // Session exit and shutdown restore the runtime state.
    h.core.onLevelExit();
    CHECK(!h.core.particleBudgetActive());
    h.core.shutdown();
    CHECK(!h.core.particleBudgetActive());
}

// ---------------------------------------------------------------------------
// Test 13 - configuration persistence and sanitising
// ---------------------------------------------------------------------------
void test_preferencePersistence() {
    g_currentTest = "preference persistence";
    MemoryStore store;

    Preferences prefs;
    prefs.hudVisible = true;
    prefs.hudAnchor = HudAnchor::TopRight;
    prefs.showGraph = false;
    prefs.showLevelDetails = false;
    prefs.showEngineStatus = true;
    prefs.refreshHz = 4;
    prefs.particleBudgetEnabled = true;
    prefs.particleBudgetCap = 2000;
    savePreferences(store, prefs);

    const Preferences loaded = loadPreferences(store, false);
    CHECK(loaded.hudVisible);
    CHECK(loaded.hudAnchor == HudAnchor::TopRight);
    CHECK(!loaded.showGraph);
    CHECK(!loaded.showLevelDetails);
    CHECK(loaded.showEngineStatus);
    CHECK(loaded.refreshHz == 4);
    // 8 Hz is no longer a supported option: it is clamped into the set on load,
    // so a save written by an older build cannot restore the high-rate loop.
    MemoryStore oldSave;
    oldSave.put(kKeyRefreshHz, "8");
    CHECK(loadPreferences(oldSave, false).refreshHz == kMaxRefreshHz);
    CHECK(kMaxRefreshHz == 4);
    CHECK(loaded.particleBudgetEnabled);
    CHECK(loaded.particleBudgetCap == 2000);

    // Corruption is clamped, never trusted.
    MemoryStore corrupt;
    corrupt.put(kKeyHudAnchor, "99");
    corrupt.put(kKeyRefreshHz, "1000");
    const Preferences clamped = loadPreferences(corrupt, false);
    CHECK(clamped.hudAnchor == HudAnchor::BottomLeft);
    CHECK(clamped.refreshHz == kMaxRefreshHz);

    MemoryStore corruptLow;
    corruptLow.put(kKeyRefreshHz, "-5");
    CHECK(loadPreferences(corruptLow, false).refreshHz == kMinRefreshHz);

    // A corrupt particle cap is rejected safely, never applied as zero.
    MemoryStore corruptBudget;
    corruptBudget.put(kKeyParticleBudgetCap, "0");
    CHECK(loadPreferences(corruptBudget, false).particleBudgetCap ==
          static_cast<int>(kDefaultParticleBudget));
    corruptBudget.put(kKeyParticleBudgetCap, "-50");
    CHECK(loadPreferences(corruptBudget, false).particleBudgetCap ==
          static_cast<int>(kDefaultParticleBudget));
    corruptBudget.put(kKeyParticleBudgetCap, "999999");
    CHECK(loadPreferences(corruptBudget, false).particleBudgetCap ==
          static_cast<int>(kDefaultParticleBudget));

    // Consent defaults to OFF on a fresh install and stays OFF unless saved.
    MemoryStore fresh;
    CHECK(!loadPreferences(fresh, false).particleBudgetEnabled);

    // Explicit consent can be granted and cleared, and the cleared state is
    // what persists afterwards.
    MemoryStore consentStore;
    Preferences consented;
    consented.particleBudgetEnabled = true;
    savePreferences(consentStore, consented);
    CHECK(loadPreferences(consentStore, false).particleBudgetEnabled);
    consented.particleBudgetEnabled = false;
    savePreferences(consentStore, consented);
    CHECK(!loadPreferences(consentStore, false).particleBudgetEnabled);

    // Changing unrelated presentation preferences never enables consent.
    Preferences unrelated;
    unrelated.hudVisible = true;
    unrelated.showGraph = false;
    unrelated.refreshHz = 2;
    savePreferences(fresh, unrelated);
    const Preferences unrelatedLoaded = loadPreferences(fresh, false);
    CHECK(!unrelatedLoaded.particleBudgetEnabled);
    CHECK(unrelatedLoaded.particleBudgetCap ==
          static_cast<int>(kDefaultParticleBudget));

    CHECK(nextParticleBudgetCap(500) == 1000);
    CHECK(nextParticleBudgetCap(3000) == 500);
    CHECK(nextParticleBudgetCap(0) == static_cast<int>(kDefaultParticleBudget));
    CHECK_EQ_STR(particleCapName(1500), "1500 PARTICLES");
    CHECK_EQ_STR(particleCapName(0),
                 std::to_string(kDefaultParticleBudget) + " PARTICLES");

    MemoryStore corruptMid;
    corruptMid.put(kKeyRefreshHz, "60");
    CHECK(loadPreferences(corruptMid, false).refreshHz == kMaxRefreshHz);

    // Cycling controls stay inside their option sets.
    CHECK(nextRefreshRate(2) == 4);
    CHECK(nextRefreshRate(4) == 2);
    CHECK(nextRefreshRate(8) == 2);
    CHECK(nextRefreshRate(37) == 2);

    CHECK(nextAnchor(HudAnchor::BottomLeft) == HudAnchor::BottomRight);
    CHECK(nextAnchor(HudAnchor::TopRight) == HudAnchor::BottomLeft);
}

// ---------------------------------------------------------------------------
// Test 14 - empty / incomplete snapshots are safe empties
// ---------------------------------------------------------------------------
void test_emptySnapshots() {
    g_currentTest = "empty snapshots";
    EngineView view;  // every pointer null

    const auto hud = buildHud(view);
    CHECK(!hud.lines.empty());
    for (const auto& line : hud.lines) {
        CHECK(line.state == ValueState::Inactive || line.state == ValueState::Collecting ||
              line.state == ValueState::Insufficient || line.state == ValueState::Unavailable);
        CHECK(line.value != "0");
    }

    const auto dashboard = buildDashboard(view, PresentationOptions{});
    CHECK(!dashboard.sections.empty());
    CHECK(!dashboard.graph.available);
    for (const auto& section : dashboard.sections) {
        CHECK(!section.metrics.empty());
        for (const auto& metric : section.metrics) {
            CHECK(!metric.value.empty());
            CHECK(metric.state != ValueState::Problem);
        }
    }

    // Sections can be removed without breaking the rest of the model.
    PresentationOptions options;
    options.showGraph = false;
    options.showLevelDetails = false;
    options.showEngineStatus = false;
    const auto minimal = buildDashboard(view, options);
    CHECK(findSection(minimal, "LEVEL ANALYSIS") == nullptr);
    CHECK(findSection(minimal, "ENGINE STATUS") == nullptr);
    CHECK(!minimal.showGraph);
    CHECK(findSection(minimal, "OVERVIEW") != nullptr);
}

// ---------------------------------------------------------------------------
// Test 15 - long-running display stays bounded
// ---------------------------------------------------------------------------
void test_longRunningBounded() {
    g_currentTest = "long-running display bounded";
    Profiler profiler;
    FakeClock clock;
    profiler.setFrameClock(&clock);
    profiler.setHistorySize(120);

    for (int i = 0; i < 50000; ++i) {
        clock.advance(16.0 + static_cast<double>(i % 5));
        profiler.onFrameObserved();
    }

    const auto& snapshot = profiler.getSnapshot();
    CHECK(snapshot.frameHistory.size() <= 120);

    const auto graph = buildGraph(snapshot);
    REQUIRE(graph.available);
    CHECK(graph.points.size() <= kGraphPointBudget);
    CHECK(graph.sampleCount == graph.points.size());
    CHECK(graph.droppedSamples == 0);

    const auto narrow = buildGraph(snapshot, 30);
    REQUIRE(narrow.available);
    CHECK(narrow.points.size() == 30);
    CHECK(narrow.droppedSamples == 90);

    // Every point carries a real interval, and the scale always covers the peak.
    for (const auto& point : graph.points) {
        CHECK(point.ms > 0.0f);
        CHECK(point.normalised >= 0.0f);
        CHECK(point.normalised <= 1.0f);
    }
    CHECK(graph.scaleMaxMs >= graph.maxMs);

    // An empty window is an explicit empty state, not a flat zero line.
    Profiler empty;
    const auto emptyGraph = buildGraph(empty.getSnapshot());
    CHECK(!emptyGraph.available);
    CHECK(emptyGraph.points.empty());
    CHECK(!emptyGraph.emptyReason.empty());
}

// ---------------------------------------------------------------------------
// Formatting and wrapping
// ---------------------------------------------------------------------------
void test_formattingHelpers() {
    g_currentTest = "formatting helpers";
    CHECK_EQ_STR(formatMs(16.6667), "16.67");
    CHECK_EQ_STR(formatFps(59.94), "59.9");
    CHECK_EQ_STR(formatCount(0), "0");
    CHECK_EQ_STR(formatCount(123456), "123456");
    CHECK_EQ_STR(formatPercent(0.62), "62 %");
    CHECK_EQ_STR(formatPercent(1.7), "100 %");
    CHECK_EQ_STR(formatDouble(std::nan(""), 2), "UNAVAILABLE");

    const auto lines = wrapText("the source of the frame-time behaviour is not identified", 24);
    REQUIRE(!lines.empty());
    for (const auto& line : lines) {
        CHECK(line.size() <= 24);
    }
    std::string joined;
    for (const auto& line : lines) joined += line + " ";
    CHECK(contains(joined, "identified"));

    const auto longWord = wrapText("AAAAAAAAAAAAAAAAAAAAAAAAAAAAAA", 10);
    REQUIRE(longWord.size() >= 3);
    for (const auto& line : longWord) CHECK(line.size() <= 10);
}

// ---------------------------------------------------------------------------
// Pause policy is visible in the presentation
// ---------------------------------------------------------------------------
void test_pausePresentation() {
    g_currentTest = "pause presentation";
    Harness h;
    REQUIRE(h.start());
    h.beginLevel("Paused", 51);
    h.objects(3);
    h.core.onLevelLoadComplete();
    h.frames(20, 16.67);

    h.core.onGameplayPaused();
    auto view = h.view();
    CHECK(view.paused);

    const auto dashboard = buildDashboard(view, PresentationOptions{});
    const auto* session = findDashboardMetric(dashboard, "SESSION");
    REQUIRE(session != nullptr);
    CHECK_EQ_STR(session->value, "PAUSED");
    CHECK(session->state == ValueState::Inactive);

    // The pause discarded the window: the dashboard must not show the old numbers.
    const auto* samples = findDashboardMetric(dashboard, "FRAME SAMPLES");
    REQUIRE(samples != nullptr);
    CHECK_EQ_STR(samples->value, "0");

    h.core.onGameplayResumed();
    auto resumed = h.view();
    const auto resumedDashboard = buildDashboard(resumed, PresentationOptions{});
    const auto* resumedSession = findDashboardMetric(resumedDashboard, "SESSION");
    REQUIRE(resumedSession != nullptr);
    CHECK_EQ_STR(resumedSession->value, "ACTIVE");
}

// ---------------------------------------------------------------------------
// A real value below the classifier minimum is insufficient, not measured
// ---------------------------------------------------------------------------
void test_insufficientSampleBasis() {
    g_currentTest = "insufficient sample basis";
    Harness h;
    REQUIRE(h.start());
    h.beginLevel("Sparse", 61);
    h.objects(2);
    h.core.onLevelLoadComplete();
    h.frames(4, 16.0);   // 3 intervals: below the classifier minimum of 5

    auto view = h.view();
    REQUIRE(view.snapshot != nullptr);
    CHECK(view.snapshot->frameSamples < BottleneckClassifier::kMinSamples);

    const auto dashboard = buildDashboard(view, PresentationOptions{});
    const auto* median = findDashboardMetric(dashboard, "MEDIAN FRAME TIME");
    REQUIRE(median != nullptr);
    CHECK(median->state == ValueState::Insufficient);
    CHECK_EQ_STR(median->value, "16.00");   // a real value, not invented
    CHECK(contains(joinNotes(*median), "INSUFFICIENT"));

    const auto* classification = findDashboardMetric(dashboard, "CLASSIFICATION");
    REQUIRE(classification != nullptr);
    CHECK(classification->state != ValueState::Measured);
}

// ---------------------------------------------------------------------------
// Test 5b - a validated GPU sample is presented, not claimed unavailable
// ---------------------------------------------------------------------------
void test_measuredGpuTiming() {
    g_currentTest = "measured GPU timing";
    Harness h;
    REQUIRE(h.start());
    h.beginLevel("Gpu", 16);
    h.objects(2);
    h.core.onLevelLoadComplete();
    h.frames(15, 16.67);

    // A validated asynchronous sample, as the production GPU timer would
    // commit it. Reporting UNAVAILABLE here would deny a measurement that
    // actually exists.
    h.core.getProfiler().recordGpuTime(4.5);

    auto view = h.view();
    const auto hud = buildHud(view);
    const auto* gpu = findHudLine(hud, "GPU");
    REQUIRE(gpu != nullptr);
    CHECK(gpu->state == ValueState::Measured);
    CHECK_EQ_STR(gpu->value, "4.5 ms");

    const auto dashboard = buildDashboard(view, PresentationOptions{});
    const auto* dashGpu = findDashboardMetric(dashboard, "GPU TIME");
    REQUIRE(dashGpu != nullptr);
    CHECK(dashGpu->state == ValueState::Measured);
    CHECK_EQ_STR(dashGpu->value, "4.50 ms");
}

// ---------------------------------------------------------------------------
// v0.7.6: the diagnostics benchmark capture is addressed through presets, and
// its state is formatted from the recorder's own flags.
// ---------------------------------------------------------------------------
void test_benchmarkPresets() {
    g_currentTest = "benchmark presets";

    // Every preset has both parts; the current build is the default identity.
    for (int i = 0; i < kBenchmarkPresetCount; ++i) {
        const std::string label = benchmarkPresetLabel(i);
        const std::string conditions = benchmarkPresetConditions(i);
        CHECK(!label.empty());
        CHECK(!conditions.empty());
    }
    // The default preset names the build it was taken from, and the label is
    // built from FLEET_APEX_VERSION, so it follows the version automatically
    // instead of advertising a previous release.
    CHECK(std::string(benchmarkPresetLabel(kDefaultBenchmarkPreset)) ==
          "APEX V" FLEET_APEX_VERSION);
    CHECK(std::string(benchmarkPresetConditions(kDefaultBenchmarkPreset))
              .find(FLEET_APEX_VERSION) != std::string::npos);
    // No preset may claim to be a mod-off baseline taken from inside the mod.
    CHECK(std::string(benchmarkPresetLabel(0)) == "NO MOD (EXTERNAL)");
    CHECK(std::string(benchmarkPresetConditions(0)).find("disabled") !=
          std::string::npos);

    // An out-of-range stored index is clamped, never trusted.
    Preferences corrupt;
    corrupt.benchmarkPreset = 99;
    CHECK(sanitise(corrupt).benchmarkPreset == kDefaultBenchmarkPreset);
    corrupt.benchmarkPreset = -3;
    CHECK(sanitise(corrupt).benchmarkPreset == kDefaultBenchmarkPreset);
    CHECK(std::string(benchmarkPresetLabel(99)) ==
          std::string(benchmarkPresetLabel(kDefaultBenchmarkPreset)));

    // Cycling wraps and always stays in range.
    int index = 0;
    for (int i = 0; i < kBenchmarkPresetCount + 1; ++i) {
        index = nextBenchmarkPreset(index);
        CHECK(index >= 0 && index < kBenchmarkPresetCount);
    }
    CHECK(nextBenchmarkPreset(kDefaultBenchmarkPreset) ==
          (kDefaultBenchmarkPreset + 1) % kBenchmarkPresetCount);

    // Persistence round trip, including the corruption path.
    MemoryStore store;
    Preferences prefs;
    prefs.benchmarkPreset = 0;
    savePreferences(store, prefs);
    CHECK(loadPreferences(store, false).benchmarkPreset == 0);
    store.put(kKeyBenchmarkPreset, "42");
    CHECK(loadPreferences(store, false).benchmarkPreset == kDefaultBenchmarkPreset);
    store.put(kKeyBenchmarkPreset, "not-a-number");
    CHECK(loadPreferences(store, false).benchmarkPreset == kDefaultBenchmarkPreset);

    // Choosing a capture identity never enables recording or visual density
    // reduction on its own.
    const Preferences loaded = loadPreferences(store, false);
    CHECK(!loaded.particleBudgetEnabled);
}

// The optimisation controls: explicit consent, persisted, default OFF, and
// never persisted on a platform that cannot execute them.
void test_optimizationControlPreferences() {
    g_currentTest = "optimization control preferences";

    MemoryStore fresh;
    const Preferences defaults = loadPreferences(fresh, false);
    CHECK(!defaults.spriteFastPathEnabled);
    CHECK(defaults.diagnosticsWorkloadReduction);

    // Explicit consent round-trips.
    MemoryStore store;
    Preferences prefs;
    prefs.spriteFastPathEnabled = true;
    prefs.diagnosticsWorkloadReduction = false;
    savePreferences(store, prefs);
    const Preferences loaded = loadPreferences(store, false);
    CHECK(loaded.spriteFastPathEnabled);
    CHECK(!loaded.diagnosticsWorkloadReduction);

    // Withdrawing consent persists as well.
    prefs.spriteFastPathEnabled = false;
    savePreferences(store, prefs);
    CHECK(!loadPreferences(store, false).spriteFastPathEnabled);

    // A platform with no verified particle hook must not persist the consent it
    // cannot honour, even when the caller asks for it.
    MemoryStore androidStore;
    Preferences consented;
    consented.particleBudgetEnabled = true;
    consented.particleBudgetCap = 2000;
    savePreferences(androidStore, consented, false);
    const Preferences androidLoaded = loadPreferences(androidStore, false);
    CHECK(!androidLoaded.particleBudgetEnabled);
    // The executable path still persists it.
    MemoryStore appleStore;
    savePreferences(appleStore, consented, true);
    CHECK(loadPreferences(appleStore, false).particleBudgetEnabled);
}

void test_benchmarkCapturePresentation() {
    g_currentTest = "benchmark capture presentation";

    {
        const auto idle = describeBenchmarkCapture(false, false, false, false, 0, 32768);
        CHECK(!idle.recording);
        CHECK(idle.stateText == "IDLE");
        CHECK(idle.state == ValueState::Inactive);
        CHECK(idle.framesText == "0 / 32768");
        CHECK(idle.resultText == "NO CAPTURE");
        CHECK(idle.resultState == ValueState::Inactive);
    }
    {
        const auto recording = describeBenchmarkCapture(true, false, false, false, 1234, 32768);
        CHECK(recording.recording);
        CHECK(recording.stateText == "RECORDING - 1234 FRAMES");
        CHECK(recording.state == ValueState::Warning);
        CHECK(recording.framesText == "1234 / 32768");
        // A capture still running has not produced a result.
        CHECK(recording.resultText == "NO CAPTURE");
    }
    {
        // A capture started from the pause menu has collected no gameplay
        // frames yet: it is ARMED, which is a different statement from IDLE and
        // from a broken recorder.
        const auto armed = describeBenchmarkCapture(true, false, false, false, 0, 32768);
        CHECK(armed.recording);
        CHECK(armed.stateText == "ARMED - WAITING FOR GAMEPLAY");
        CHECK(armed.state == ValueState::Warning);
        CHECK(armed.framesText == "0 / 32768");
    }
    {
        // A stopped capture with zero accepted gameplay frames is never a
        // usable benchmark.
        const auto empty = describeBenchmarkCapture(false, true, false, false, 0, 32768);
        CHECK(empty.resultText == "EMPTY CAPTURE");
        CHECK(empty.resultState == ValueState::Warning);
    }
    {
        const auto complete = describeBenchmarkCapture(false, true, true, false, 500, 32768);
        CHECK(complete.stateText == "IDLE");
        CHECK(complete.resultText == "COMPLETE");
        CHECK(complete.resultState == ValueState::Measured);
    }
    {
        const auto truncated = describeBenchmarkCapture(false, true, false, true, 32768, 32768);
        CHECK(truncated.truncated);
        CHECK(truncated.resultText == "TRUNCATED");
        CHECK(truncated.resultState == ValueState::Warning);
    }
    {
        // Stopped without truncation and without completeness: samples were
        // rejected, which must not be presented as a complete capture.
        const auto incomplete = describeBenchmarkCapture(false, true, false, false, 10, 32768);
        CHECK(incomplete.resultText == "INCOMPLETE");
        CHECK(incomplete.resultState == ValueState::Warning);
    }
}

void test_benchmarkCaptureEngineIntegration() {
    g_currentTest = "benchmark capture engine integration";

    Harness h;
    REQUIRE(h.start());
    h.beginLevel("Capture", 77);
    h.objects(10);
    h.core.onLevelLoadComplete();

    BenchmarkRecorder::Config config;
    config.label = "APEX V0.7.6";
    config.conditions = "unit test";

    // Disabled by default: no subsystem can start a capture on its own, and the
    // recorder's buffers have not been reserved.
    CHECK(!h.core.getConfig().enableBenchmarkRecorder);
    CHECK(!h.core.startBenchmarkCapture(config));
    CHECK(!h.core.benchmarkCaptureActive());
    CHECK(!h.core.benchmarkRecorder().isRecording());

    // Warm the frame-interval baseline before the capture starts: the first
    // observation after a session reset only establishes the baseline, and a
    // capture must not be asked to treat that as a frame interval.
    h.frames(2, 16.0);

    // The explicit developer action grants the configuration gate.
    auto coreConfig = h.core.getConfig();
    coreConfig.enableBenchmarkRecorder = true;
    h.core.setConfig(coreConfig);
    REQUIRE(h.core.startBenchmarkCapture(config));
    CHECK(h.core.benchmarkCaptureActive());

    // Subsystem timings reported by the hooks are attached to the next frame,
    // and the frame interval itself is a real observed interval.
    h.core.recordObjectScanTiming(0.25, 120, 48);
    h.core.recordDashboardTiming(1.5, true, 0.6);
    h.frames(3, 16.0);
    CHECK(h.core.benchmarkRecorder().frameCount() == 3);

    REQUIRE(h.core.stopBenchmarkCapture());
    const auto& stats = h.core.benchmarkRecorder().stats();
    CHECK(stats.hasData);
    CHECK(stats.frames == 3);
    CHECK(!stats.truncated);
    CHECK(stats.complete);
    CHECK(stats.averageFps > 0.0);
    CHECK(h.core.benchmarkRecorder().toSummaryText().find("frames: 3") != std::string::npos);
    CHECK(h.core.benchmarkRecorder().toJson().find("\"label\": \"APEX V0.7.6\"") !=
          std::string::npos);

    // One capture describes one level session: a new load ends it.
    REQUIRE(h.core.startBenchmarkCapture(config));
    h.beginLevel("Next level", 78);
    CHECK(!h.core.benchmarkCaptureActive());
    CHECK(!h.core.benchmarkRecorder().isRecording());
}

// ---------------------------------------------------------------------------
// Hotfix 1 - value-only state cannot change the structural signature
// ---------------------------------------------------------------------------
// This is the regression test for the device defect: FRESH/STALE/INSUFFICIENT
// transitions add and remove explanatory note lines, which used to enter the
// signature, rebuild the whole body and move every row.
void test_dashboardSignatureValueInvariance() {
    g_currentTest = "dashboard signature value invariance";
    Harness h;
    REQUIRE(h.start());
    h.beginLevel("Signature", 21);
    h.objects(4);
    h.core.onLevelLoadComplete();

    StructureOptions options;

    const auto collecting = buildDashboard(h.view(), PresentationOptions{});
    const auto baseSignature = dashboardSignatureOf(collecting, options);
    const float baseHeight = structureHeightOf(collecting);
    const float baseGraphTop = graphBlockTopOf(collecting);

    // Few samples: the ordered statistics become INSUFFICIENT.
    h.frames(4, 16.67);
    const auto insufficient = buildDashboard(h.view(), PresentationOptions{});
    CHECK(dashboardSignatureOf(insufficient, options) == baseSignature);

    // A full window: FRESH, with the explanations removed.
    h.frames(140, 16.67);
    const auto fresh = buildDashboard(h.view(), PresentationOptions{});
    CHECK(dashboardSignatureOf(fresh, options) == baseSignature);

    // FRESH versus STALE with the SAME reported number. This is the exact
    // transition the device recording showed, driven from a synthetic snapshot
    // so it does not depend on the profiler's own recompute cadence.
    EngineView synth = h.view();
    Profiler::PerformanceSnapshot snap = *synth.snapshot;
    snap.hasValidData = true;
    snap.frameSamples = 400;
    snap.current.frameTimeMs = 16.6;
    snap.current.averageFrameTimeMs = 16.6;
    snap.current.medianFrameTimeMs = 16.6;
    snap.current.p99FrameTimeMs = 20.0;
    snap.current.worstFrameTimeMs = 33.0;
    snap.current.fps = 60.0;
    snap.current.fpsValid = true;
    snap.current.orderedStatisticsFresh = true;
    snap.current.orderedStatisticsSamples = 120;
    snap.current.samplesSinceOrderedRecompute = 0;
    synth.snapshot = &snap;

    const auto synthFresh = buildDashboard(synth, PresentationOptions{});
    snap.current.orderedStatisticsFresh = false;
    snap.current.samplesSinceOrderedRecompute = 7;
    const auto synthStale = buildDashboard(synth, PresentationOptions{});

    const Metric* freshMedian = findDashboardMetric(synthFresh, "MEDIAN FRAME TIME");
    const Metric* staleMedian = findDashboardMetric(synthStale, "MEDIAN FRAME TIME");
    REQUIRE(freshMedian != nullptr);
    REQUIRE(staleMedian != nullptr);
    CHECK(freshMedian->state == ValueState::Measured);
    CHECK(staleMedian->state == ValueState::Stale);
    CHECK_EQ_STR(staleMedian->value, freshMedian->value);
    CHECK(staleMedian->noteLines.size() > freshMedian->noteLines.size());

    // Same number, one more explanatory line, identical structure and geometry.
    CHECK(dashboardSignatureOf(synthStale, options) ==
          dashboardSignatureOf(synthFresh, options));
    CHECK(structureHeightOf(synthStale) == structureHeightOf(synthFresh));

    // Geometry is identical in every state: same rows, same reserved slots,
    // same content height, same graph position.
    CHECK(structureHeightOf(collecting) == baseHeight);
    CHECK(structureHeightOf(insufficient) == baseHeight);
    CHECK(structureHeightOf(fresh) == baseHeight);
    CHECK(structureHeightOf(synthFresh) == baseHeight);
    CHECK(structureHeightOf(synthStale) == baseHeight);
    CHECK(graphBlockTopOf(fresh) == baseGraphTop);
    CHECK(graphBlockTopOf(synthStale) == baseGraphTop);

    // Values, colours, notes, context text and footer text are dynamic too.
    auto recoloured = fresh;
    recoloured.context = "another level (id 99) | session 77";
    recoloured.footer = "a completely different footer";
    for (auto& section : recoloured.sections) {
        for (auto& metric : section.metrics) {
            metric.value = "999.99";
            metric.state = ValueState::Problem;
            metric.noteLines.clear();
        }
    }
    CHECK(dashboardSignatureOf(recoloured, options) == baseSignature);
    CHECK(structureHeightOf(recoloured) == baseHeight);

    // A real structural preference change must still be detected.
    PresentationOptions graphOff;
    graphOff.showGraph = false;
    const auto withoutGraph = buildDashboard(h.view(), graphOff);
    CHECK(dashboardSignatureOf(withoutGraph, options) != baseSignature);
    CHECK(structureHeightOf(withoutGraph) != baseHeight);

    PresentationOptions levelOff;
    levelOff.showLevelDetails = false;
    CHECK(dashboardSignatureOf(buildDashboard(h.view(), levelOff), options) != baseSignature);

    // A control-caption change is a preference rebuild, and it must not be
    // confused with a section/schema change.
    StructureOptions otherCaption = options;
    otherCaption.controlsKey = "2/4";
    CHECK(dashboardSignatureOf(fresh, otherCaption).structure == baseSignature.structure);
    CHECK(dashboardSignatureOf(fresh, otherCaption) != baseSignature);
}

// ---------------------------------------------------------------------------
// Hotfix 2 - every row reserves its explanation slots
// ---------------------------------------------------------------------------
void test_noteSlotReservation() {
    g_currentTest = "note slot reservation";
    Harness h;
    REQUIRE(h.start());
    h.beginLevel("Slots", 22);
    h.objects(6);
    h.core.onLevelLoadComplete();
    h.frames(120, 16.67);

    const auto model = buildDashboard(h.view(), PresentationOptions{});

    size_t rows = 0;
    for (const auto& section : model.sections) {
        for (const auto& metric : section.metrics) {
            ++rows;
            // No row may rely on the CURRENT note count for its height.
            CHECK(metric.noteSlots >= kNoteSlotsStandard);
            CHECK(metric.noteLines.size() <= metric.noteSlots);
            CHECK(metric.noteSlots == kNoteSlotsStandard ||
                  metric.noteSlots == kNoteSlotsWide);
            CHECK(rowHeightForSlots(metric.noteSlots) > kRowBaseHeight);
        }
    }
    CHECK(rows > 50);

    // The classifier's free-form explanation gets the wider reservation.
    CHECK(reservedNoteSlotsOf(model) == kNoteSlotsWide);

    // A row's height depends only on its reserved slots.
    CHECK(rowHeightForSlots(kNoteSlotsStandard) ==
          kRowBaseHeight + kRowNoteLineHeight * static_cast<float>(kNoteSlotsStandard));
    CHECK(rowHeightForSlots(kNoteSlotsStandard) != rowHeightForSlots(kNoteSlotsWide));
}

// ---------------------------------------------------------------------------
// Hotfix 3 - the benchmark section schema is fixed in every capture state
// ---------------------------------------------------------------------------
void test_benchmarkSectionSchemaIsFixed() {
    g_currentTest = "benchmark section schema is fixed";
    Harness h;
    REQUIRE(h.start());
    h.beginLevel("Bench", 31);
    h.objects(2);
    h.core.onLevelLoadComplete();

    EngineView view = h.view();
    const auto idle = buildDashboard(view, PresentationOptions{});
    const Section* idleSection = findSection(idle, "BENCHMARK COMPARISON");
    REQUIRE(idleSection != nullptr);
    CHECK(idleSection->metrics.size() == 14);

    // A capture starting must not add or remove a row.
    EngineView recording = view;
    recording.optimization.benchmark.recording = true;
    const auto recordingModel = buildDashboard(recording, PresentationOptions{});
    CHECK(sectionSchema(recordingModel) == sectionSchema(idle));
    CHECK(structureHeightOf(recordingModel) == structureHeightOf(idle));

    // Neither must a retained run.
    EngineView retained = view;
    retained.optimization.benchmark.hasRun = true;
    retained.optimization.benchmark.samples = 500;
    retained.optimization.benchmark.environmentSummary = "Android arm64";
    retained.optimization.benchmark.measurementSources = "profiler";
    retained.optimization.benchmark.conditions = "same level and settings";
    const auto retainedModel = buildDashboard(retained, PresentationOptions{});
    CHECK(sectionSchema(retainedModel) == sectionSchema(idle));
    CHECK(structureHeightOf(retainedModel) == structureHeightOf(idle));

    const Section* retainedSection = findSection(retainedModel, "BENCHMARK COMPARISON");
    REQUIRE(retainedSection != nullptr);
    CHECK(retainedSection->metrics.size() == 14);
    const Metric* currentRun = findMetric(*retainedSection, "CURRENT RUN");
    REQUIRE(currentRun != nullptr);
    CHECK_EQ_STR(currentRun->value, "500 frames");
    CHECK(currentRun->state == ValueState::Measured);
}

// ---------------------------------------------------------------------------
// Hotfix 4 - sixty seconds of metric updates cannot request a rebuild
// ---------------------------------------------------------------------------
// The production rule is "rebuild only when the structural signature changes".
// 120 ticks is one minute at the panel's 2 Hz default refresh rate; every tick
// changes values, colours, an applied count and the capture state.
void test_sixtySecondMetricUpdateSimulation() {
    g_currentTest = "sixty second metric update simulation";
    Harness h;
    REQUIRE(h.start());
    h.beginLevel("Simulation", 41);
    h.objects(8);
    h.core.onLevelLoadComplete();
    h.frames(160, 16.67);

    EngineView view = h.view();
    StructureOptions options;
    const auto base =
        dashboardSignatureOf(buildDashboard(view, PresentationOptions{}), options);

    size_t structuralChanges = 0;
    size_t valueChanges = 0;
    size_t expectedValueChanges = 0;
    for (int tick = 0; tick < 120; ++tick) {
        EngineView tickView = view;
        tickView.optimization.benchmark.recording = (tick % 2) == 0;
        tickView.optimization.benchmark.hasRun = tick >= 10;
        tickView.optimization.benchmark.samples = static_cast<size_t>(tick) * 3;
        tickView.optimization.appliedNow = static_cast<uint32_t>(tick % 3);
        tickView.optimization.actionsThisSession = static_cast<uint32_t>(tick);
        tickView.optimization.diagnosticsReduced = (tick % 7) == 0;
        const auto model = buildDashboard(tickView, PresentationOptions{});
        if (dashboardSignatureOf(model, options) != base) ++structuralChanges;
        const Metric* run = findDashboardMetric(model, "CURRENT RUN");
        if (run != nullptr && run->value != "IDLE") ++valueChanges;
        if (tickView.optimization.benchmark.recording ||
            tickView.optimization.benchmark.hasRun) {
            ++expectedValueChanges;
        }
    }
    CHECK(structuralChanges == 0);
    CHECK(expectedValueChanges > 100);
    CHECK(valueChanges == expectedValueChanges);
}

// ---------------------------------------------------------------------------
// Hotfix 5 - low-end refresh policy and an explicit capture target
// ---------------------------------------------------------------------------
void test_lowEndRefreshPolicy() {
    g_currentTest = "low-end refresh policy";

    // Defaults favour a low-overhead panel; 8 Hz is not reachable at all.
    Preferences defaults;
    CHECK(defaults.refreshHz == 2);
    CHECK(kMaxRefreshHz == 4);
    MemoryStore fresh;
    CHECK(loadPreferences(fresh, false).refreshHz == 2);
    MemoryStore corrupt;
    corrupt.put(kKeyRefreshHz, "1000");
    CHECK(loadPreferences(corrupt, false).refreshHz == kMaxRefreshHz);

    // The capture target is explicit and never silently assumed.
    CHECK(defaults.targetFps == 60);
    CHECK(nextTargetFps(30) == 60);
    CHECK(nextTargetFps(120) == 30);
    CHECK(sanitiseTargetFps(0) == 60);
    CHECK(sanitiseTargetFps(200) == 60);
    CHECK(sanitiseTargetFps(87) == 90);
    CHECK_EQ_STR(targetFpsName(90), "90 FPS");
    MemoryStore savedTarget;
    savedTarget.put(kKeyTargetFps, "90");
    CHECK(loadPreferences(savedTarget, false).targetFps == 90);
}

} // namespace

int main() {
    std::printf("FLEET APEX UI presentation tests\n");

    test_validProfilerData();
    test_insufficientData();
    test_staleOrderedStatistics();
    test_missingCpuTiming();
    test_missingGpuTiming();
    test_measuredGpuTiming();
    test_levelStructure();
    test_classificationStates();
    test_unknownIsNotHealthy();
    test_sessionTransition();
    test_hudVisibility();
    test_dashboardDoesNotResetEngine();
    test_optimisationFeaturesUnavailable();
    test_particleBudgetPresentation();
    test_preferencePersistence();
    test_emptySnapshots();
    test_longRunningBounded();
    test_formattingHelpers();
    test_pausePresentation();
    test_insufficientSampleBasis();
    test_benchmarkPresets();
    test_optimizationControlPreferences();
    test_benchmarkCapturePresentation();
    test_benchmarkCaptureEngineIntegration();
    test_dashboardSignatureValueInvariance();
    test_noteSlotReservation();
    test_benchmarkSectionSchemaIsFixed();
    test_sixtySecondMetricUpdateSimulation();
    test_lowEndRefreshPolicy();

    std::printf("checks: %d, failures: %d\n", g_checks, g_failures);
    if (g_failures != 0) {
        std::printf("RESULT: FAILED\n");
        return 1;
    }
    std::printf("RESULT: PASSED\n");
    return 0;
}
