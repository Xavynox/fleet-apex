/**
 * FLEET APEX v0.4 - End-to-end pipeline integration tests
 *
 * Drives the REAL production pipeline exactly as the game hook does:
 *
 *   session lifecycle -> FleetCore -> Profiler -> LevelAnalyzer
 *                     -> BottleneckClassifier -> AdaptiveEngine result
 *
 * Synthetic frame timestamps come from an injected FrameClock; there are no
 * sleeps and no real clock. No production algorithm is reimplemented here.
 *
 * Build and run (from FLEET_APEX/geode-mod):
 *
 *   g++ -std=c++17 -Wall -Wextra -Werror -Iinclude -Iinclude/Engine \
 *       src/Engine/Profiler.cpp src/Engine/LevelAnalyzer.cpp \
 *       src/Engine/BottleneckClassifier.cpp src/Engine/CPULiberationEngine.cpp \
 *       src/Engine/GPUAssistEngine.cpp src/Engine/AdaptiveEngine.cpp \
 *       src/Engine/FleetCore.cpp \
 *       tests/pipeline_integration_tests.cpp -o pipeline_tests && ./pipeline_tests
 */

#include "AdaptiveEngine.h"
#include "BottleneckClassifier.h"
#include "FleetCore.h"
#include "LevelAnalyzer.h"
#include "Profiler.h"

#include <chrono>
#include <cmath>
#include <cstdio>
#include <memory>
#include <string>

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

#define CHECK_NEAR(actual, expected, tol)                                    \
    do {                                                                     \
        ++g_checks;                                                          \
        const double a_ = (actual);                                          \
        const double e_ = (expected);                                        \
        const double t_ = (tol);                                             \
        if (!(std::fabs(a_ - e_) <= t_)) {                                   \
            char buf_[256];                                                  \
            std::snprintf(buf_, sizeof(buf_),                                \
                "expected %s ~= %.9f (tol %.9f), got %.9f",                  \
                #actual, e_, t_, a_);                                        \
            fail(__FILE__, __LINE__, buf_);                                  \
        }                                                                    \
    } while (0)

using fleetapex::AdaptiveEngine;
using fleetapex::BottleneckClassifier;
using fleetapex::FleetCore;
using fleetapex::FrameClock;
using fleetapex::GpuQueryBackend;
using fleetapex::GpuTimerRing;
using fleetapex::LevelAnalyzer;
using fleetapex::OptimizationFeature;
using fleetapex::Profiler;

using State = BottleneckClassifier::BottleneckState;
using SessionState = FleetCore::SessionState;

class FakeClock final : public FrameClock {
public:
    TimePoint now() const override { return m_now; }
    void advanceMs(double ms) {
        m_now += std::chrono::duration_cast<TimePoint::duration>(
            std::chrono::duration<double, std::milli>(ms));
    }

private:
    TimePoint m_now{};
};

/// A core configured exactly like the shipped diagnostic defaults.
struct Harness {
    FakeClock clock;
    FleetCore core;

    explicit Harness(bool autoOptimize = false, size_t history = 120) {
        FleetCore::Config config;
        config.enableProfiling = true;
        config.enableLevelAnalysis = true;
        config.enableAutoOptimization = autoOptimize;
        config.frameHistorySize = history;
        config.defaultMode = AdaptiveEngine::PerformanceMode::SAFE;
        config.enableCPULiberation = false;
        config.enableGPUAssist = false;
        core.setConfig(config);
        // Inject the deterministic clock through the real production seam.
        core.getProfiler().setFrameClock(&clock);
    }

    bool start() { return core.initialize(); }

    void frames(int count, double ms) {
        for (int i = 0; i < count; ++i) {
            clock.advanceMs(ms);
            core.onFrameObserved();
        }
    }

    const AdaptiveEngine::AnalysisResult& analysis() {
        return core.getAdaptiveEngine().analyze();
    }
};

// ---------------------------------------------------------------------------
// Scenario 1 - fresh gameplay session
// ---------------------------------------------------------------------------
void test_scenario1_freshSession() {
    g_currentTest = "scenario 1: fresh session";
    Harness h;
    CHECK(h.start());
    CHECK(h.core.getSessionState() == SessionState::NONE);

    h.core.onLevelLoadStarted("Fresh Level", 11);
    CHECK(h.core.getSessionState() == SessionState::LOADING);
    CHECK(h.core.getSessionGeneration() == 1);
    CHECK(h.core.getSessionLevelId() == 11);

    h.core.onObjectAdded(0, 0, 0, 1);
    h.core.onObjectAdded(1, 500, 0, 1);
    h.core.onObjectAdded(2, 100, 900, 99);

    h.core.onLevelLoadComplete();
    CHECK(h.core.getSessionState() == SessionState::ACTIVE);
    CHECK(h.core.hasActiveSession());
    CHECK(h.core.getAnalyzer().hasProfile());
    CHECK(h.core.getAnalyzer().getProfile().totalObjectCount == 3);

    h.frames(12, 16.0);
    CHECK(h.core.getProfiler().getSnapshot().frameSamples == 11);

    const auto& r = h.analysis();
    CHECK(r.activeSession);
    CHECK(r.sessionGeneration == 1);
    CHECK(r.hasFrameData);
    CHECK(r.classificationValid);
    CHECK(r.bottleneck == State::STABLE);
    CHECK(r.structuralAvailable);
    CHECK(r.totalObjects == 3);
    CHECK(!r.shouldOptimize);
}

// ---------------------------------------------------------------------------
// Scenario 2 - level transition clears the previous session
// ---------------------------------------------------------------------------
void test_scenario2_levelTransition() {
    g_currentTest = "scenario 2: level transition";
    Harness h;
    CHECK(h.start());

    h.core.onLevelLoadStarted("First", 21);
    for (int i = 0; i < 3; ++i) h.core.onObjectAdded(i, i * 100, 0, 1);
    h.core.onLevelLoadComplete();
    h.frames(12, 16.0);
    CHECK(h.core.getProfiler().getSnapshot().frameSamples == 11);
    CHECK(h.analysis().totalObjects == 3);

    h.core.onLevelExit();
    CHECK(h.core.getSessionState() == SessionState::NONE);
    CHECK(h.core.getProfiler().getSnapshot().frameSamples == 0);
    CHECK(!h.core.getProfiler().getSnapshot().hasValidData);
    CHECK(!h.core.getAnalyzer().hasProfile());
    CHECK(!h.core.getAdaptiveEngine().hasAnalysis());

    h.core.onLevelLoadStarted("Second", 22);
    CHECK(h.core.getSessionGeneration() == 2);
    CHECK(h.core.getAnalyzer().getGeneration() == 2);
    CHECK(h.core.getAnalyzer().getObjectCount() == 0);

    h.core.onObjectAdded(0, 0, 0, 1);
    h.core.onLevelLoadComplete();
    CHECK(h.core.getAnalyzer().getProfile().totalObjectCount == 1);

    h.frames(12, 16.0);
    const auto& r = h.analysis();
    CHECK(r.sessionGeneration == 2);
    // Independent state: the second level did not inherit the first's objects.
    CHECK(r.totalObjects == 1);
}

// ---------------------------------------------------------------------------
// Scenario 3 - invalid / insufficient measurements
// ---------------------------------------------------------------------------
void test_scenario3_invalidMeasurements() {
    g_currentTest = "scenario 3: invalid measurements";
    Harness h;
    CHECK(h.start());
    h.core.onLevelLoadStarted("Silent", 31);
    h.core.onLevelLoadComplete();

    const auto& r = h.analysis();
    CHECK(!r.hasFrameData);
    CHECK(r.sampleCount == 0);
    CHECK(r.bottleneck == State::INSUFFICIENT_DATA);
    CHECK(!r.classificationValid);
    CHECK(r.frameTimeCondition != "stable");
    CHECK(!r.shouldOptimize);

    // Menu/loading frames outside an ACTIVE session are not measured at all.
    Harness idle;
    CHECK(idle.start());
    idle.frames(20, 16.0);
    CHECK(idle.core.getProfiler().getSnapshot().frameSamples == 0);
    CHECK(!idle.core.getProfiler().getSnapshot().hasValidData);
}

// ---------------------------------------------------------------------------
// Scenario 4 - stale ordered statistics are respected
// ---------------------------------------------------------------------------
void test_scenario4_staleOrderedStatistics() {
    g_currentTest = "scenario 4: stale ordered statistics";
    Harness h(false, 120);
    CHECK(h.start());
    h.core.onLevelLoadStarted("Steady", 41);
    h.core.onLevelLoadComplete();

    // 125 observations => 124 samples: the window is full and the bounded
    // recompute cadence has moved past the last ordered-statistics update.
    h.frames(125, 16.0);
    const auto& current = h.core.getProfiler().getSnapshot().current;
    CHECK(current.orderedStatisticsFresh == false);
    CHECK(current.samplesSinceOrderedRecompute > 0);

    const auto& r = h.analysis();
    CHECK(!r.orderedStatisticsFresh);
    CHECK(r.samplesSinceOrderedRecompute > 0);
    // Exact metrics still support a classification; only the stale percentiles
    // are withheld from diagnostics.
    CHECK(r.classificationValid);
    CHECK(r.bottleneck == State::STABLE);
}

// ---------------------------------------------------------------------------
// Scenario 5 - no CPU/GPU instrumentation
// ---------------------------------------------------------------------------
void test_scenario5_noCpuGpu() {
    g_currentTest = "scenario 5: no CPU/GPU instrumentation";
    Harness h;
    CHECK(h.start());
    h.core.onLevelLoadStarted("NoTimers", 51);
    for (int i = 0; i < 50; ++i) h.core.onObjectAdded(i, i * 50, 0, 1);
    h.core.onLevelLoadComplete();
    h.frames(20, 40.0);   // clearly over target

    const auto& r = h.analysis();
    CHECK(!r.cpuCallbackMeasured);
    CHECK(!r.gpuTimeAvailable);
    CHECK(r.bottleneck != State::CPU_BOUND);
    CHECK(r.bottleneck != State::GPU_BOUND);
    CHECK(r.bottleneck != State::MEMORY_BOUND);
    CHECK(r.bottleneck == State::FRAME_TIME_UNSTABLE);
    // A large object count did not become a CPU/GPU verdict.
    CHECK(r.totalObjects == 50);
}

// ---------------------------------------------------------------------------
// Scenario 6 - structural complexity reported separately
// ---------------------------------------------------------------------------
void test_scenario6_structuralComplexity() {
    g_currentTest = "scenario 6: structural complexity";
    Harness h;
    CHECK(h.start());
    h.core.onLevelLoadStarted("Structure", 61);
    h.core.onObjectAdded(0, 0, 0, 1);
    h.core.onObjectAdded(1, 2000, 0, 1);
    h.core.onObjectAdded(2, 0, 2000, 1);
    h.core.onObjectAdded(3, 2000, 2000, 1);
    h.core.onLevelLoadComplete();
    h.frames(12, 16.0);

    const auto& r = h.analysis();
    CHECK(r.structuralAvailable);
    CHECK(r.totalObjects == 4);
    CHECK(r.regionCount == 4);
    CHECK_NEAR(r.estimatedStructuralCost, 4.0, 1e-9);
    CHECK(!r.structuralHint.empty());
    // Structural hint is NOT the measured classification.
    CHECK(r.bottleneck == State::STABLE);
    CHECK(r.structuralHint != r.bottleneckName);
    CHECK(r.dynamicObjects == 4);
    CHECK(r.staticObjects == 0);
}

// ---------------------------------------------------------------------------
// Scenario 7 - passive analysis with optimization disabled
// ---------------------------------------------------------------------------
void test_scenario7_passiveWithOptimizationOff() {
    g_currentTest = "scenario 7: passive analysis with optimization off";
    Harness h(/*autoOptimize=*/false);
    CHECK(h.start());
    CHECK(!h.core.getConfig().enableAutoOptimization);

    h.core.onLevelLoadStarted("Passive", 71);
    h.core.onObjectAdded(0, 0, 0, 1);
    h.core.onLevelLoadComplete();
    h.frames(15, 16.0);

    // NOTHING here forces an analysis pass: the result must have been produced by
    // the frame path itself (FleetCore::onFrameObserved -> AdaptiveEngine::update)
    // even though enableAutoOptimization is off. Gating that path on the
    // optimization toggle would leave this false.
    CHECK(h.core.getAdaptiveEngine().hasAnalysis());
    const auto& r = h.core.getAdaptiveEngine().getAnalysis();
    CHECK(r.hasFrameData);
    CHECK(r.classificationValid);
    CHECK(r.bottleneck == State::STABLE);

    // ... and produced no AUTOMATIC optimisation side effect. The only applied
    // action is the player's default: the diagnostics workload lowers only
    // FLEET APEX's own analysis work, so it is on without any automation
    // decision.
    CHECK(!r.shouldOptimize);
    CHECK(h.core.getAdaptiveEngine().isOptimized());
    // One player default is really on. The experimental sprite fast-path is
    // off by default and was not applied here.
    CHECK(h.core.optimization().appliedCount() == 1);
    CHECK(!h.core.optimization().isApplied(
        fleetapex::OptimizationFeature::CpuSpriteFastPath));
    CHECK(h.core.optimization().isApplied(
        fleetapex::OptimizationFeature::DiagnosticsWorkload));
    CHECK(h.core.optimization().history().back().explanation.find("player") !=
          std::string::npos);
    CHECK(h.core.getAdaptiveEngine().getPendingDecisions().empty());
    CHECK(!h.core.getConfig().enableCPULiberation);
    CHECK(!h.core.getConfig().enableGPUAssist);
    CHECK(h.core.getProfiler().getSnapshot().current.gpuTimeValid == false);
}

// ---------------------------------------------------------------------------
// Scenario 8 - repeated lifecycle events
// ---------------------------------------------------------------------------
void test_scenario8_repeatedLifecycle() {
    g_currentTest = "scenario 8: repeated lifecycle events";
    Harness h;
    CHECK(h.start());

    h.core.onLevelLoadStarted("Dup", 81);
    const uint64_t generation = h.core.getSessionGeneration();
    h.core.onLevelLoadStarted("Dup", 81);   // duplicate notification
    CHECK(h.core.getSessionGeneration() == generation);
    CHECK(h.core.getSessionState() == SessionState::LOADING);

    h.core.onObjectAdded(0, 0, 0, 1);
    h.core.onObjectAdded(1, 50, 0, 1);
    h.core.onLevelLoadComplete();
    h.core.onLevelLoadComplete();           // duplicate completion
    CHECK(h.core.getSessionState() == SessionState::ACTIVE);
    // Object accounting stayed consistent: no double counting.
    CHECK(h.core.getAnalyzer().getProfile().totalObjectCount == 2);
    CHECK(h.core.getProfiler().getSnapshot().current.objectCount == 2);

    // A repeated object event for an existing id is idempotent.
    h.core.onObjectAdded(0, 0, 0, 1);
    CHECK(h.core.getAnalyzer().getProfile().totalObjectCount == 2);

    h.core.onLevelExit();
    h.core.onLevelExit();                   // duplicate exit
    CHECK(h.core.getSessionState() == SessionState::NONE);
}

// ---------------------------------------------------------------------------
// Scenario 9 - reset and recovery
// ---------------------------------------------------------------------------
void test_scenario9_resetAndRecovery() {
    g_currentTest = "scenario 9: reset and recovery";
    Harness h;
    CHECK(h.start());

    h.core.onLevelLoadStarted("Before", 91);
    h.core.onObjectAdded(0, 0, 0, 1);
    h.core.onLevelLoadComplete();
    h.frames(12, 16.0);
    CHECK(h.analysis().classificationValid);
    const uint64_t previousGeneration = h.core.getSessionGeneration();

    h.core.onLevelExit();
    CHECK(!h.core.getAdaptiveEngine().hasAnalysis());
    CHECK(h.core.getProfiler().getSnapshot().frameSamples == 0);
    CHECK(h.core.getAnalyzer().getObjectCount() == 0);

    h.core.onLevelLoadStarted("After", 92);
    CHECK(h.core.getSessionGeneration() == previousGeneration + 1);
    CHECK(h.core.getAnalyzer().getGeneration() == previousGeneration + 1);

    const auto& stale = h.core.getAdaptiveEngine().getAnalysis();
    CHECK(!stale.hasFrameData);            // nothing survived the transition

    h.core.onLevelLoadComplete();
    h.frames(12, 16.0);
    const auto& r = h.analysis();
    CHECK(r.sessionGeneration == previousGeneration + 1);
    CHECK(r.totalObjects == 0);            // genuinely empty level
    CHECK(r.classificationValid);
}

// ---------------------------------------------------------------------------
// Scenario 10 - long session boundedness
// ---------------------------------------------------------------------------
void test_scenario10_longSessionBounded() {
    g_currentTest = "scenario 10: long session bounded";
    Harness h(false, 120);
    CHECK(h.start());

    h.core.onLevelLoadStarted("Long", 101);
    for (int32_t i = 0; i < 3000; ++i) {
        h.core.onObjectAdded(i, i * LevelAnalyzer::kRegionSize, 0, 1);
    }
    h.core.onLevelLoadComplete();

    h.frames(5000, 16.0);

    const auto& snapshot = h.core.getProfiler().getSnapshot();
    CHECK(snapshot.frameSamples <= 120);
    CHECK(snapshot.frameHistory.size() <= 120);
    CHECK(h.core.getProfiler().getHistorySize() == 120);

    const auto& profile = h.core.getAnalyzer().getProfile();
    CHECK(profile.totalObjectCount == 3000);
    CHECK(profile.regions.size() <= LevelAnalyzer::kMaxRegions);
    CHECK(h.core.getAnalyzer().getObjectCount() == 3000);

    const auto& r = h.analysis();
    CHECK(r.sampleCount <= 120);
    CHECK(r.classificationValid);
}

// ---------------------------------------------------------------------------
// Pause policy - a pause must not become a frame interval
// ---------------------------------------------------------------------------
void test_pausePolicy() {
    g_currentTest = "pause policy";
    Harness h;
    CHECK(h.start());
    h.core.onLevelLoadStarted("Paused", 111);
    h.core.onLevelLoadComplete();
    h.frames(6, 16.0);
    CHECK(h.core.getProfiler().getSnapshot().frameSamples > 0);

    h.core.onGameplayPaused();
    CHECK(h.core.isPaused());
    CHECK(h.core.getProfiler().getSnapshot().frameSamples == 0);

    // Frames arriving while paused are not measured.
    h.clock.advanceMs(3000.0);
    h.core.onFrameObserved();
    CHECK(h.core.getProfiler().getSnapshot().frameSamples == 0);

    h.core.onGameplayResumed();
    CHECK(!h.core.isPaused());
    CHECK(h.core.getProfiler().getSnapshot().frameSamples == 0);

    // First post-resume observation establishes the baseline again, so the
    // three-second pause can never be committed as one enormous frame.
    h.clock.advanceMs(16.0);
    h.core.onFrameObserved();
    CHECK(h.core.getProfiler().getSnapshot().frameSamples == 0);

    h.clock.advanceMs(16.0);
    h.core.onFrameObserved();
    CHECK(h.core.getProfiler().getSnapshot().frameSamples == 1);
    CHECK_NEAR(h.core.getProfiler().getSnapshot().current.frameTimeMs, 16.0, 1e-6);
}

// ---------------------------------------------------------------------------
// A resume that was not preceded by a pause is inert
// ---------------------------------------------------------------------------
void test_resumeWithoutPauseIsInert() {
    g_currentTest = "resume without pause";
    Harness h;
    CHECK(h.start());
    h.core.onLevelLoadStarted("Inert", 161);
    h.core.onLevelLoadComplete();
    h.frames(6, 16.0);
    CHECK(h.core.getProfiler().getSnapshot().frameSamples == 5);

    // The dashboard's close path must never discard a session's measurements,
    // so a resume observed while gameplay is already running (never paused) is
    // inert: it must not touch the session's retained window.
    CHECK(!h.core.isPaused());
    h.core.onGameplayResumed();
    CHECK(!h.core.isPaused());
    CHECK(h.core.getProfiler().getSnapshot().frameSamples == 5);
    CHECK(h.core.getSessionState() == SessionState::ACTIVE);

    // A repeated resume after one real pause stays idempotent.
    h.core.onGameplayPaused();
    CHECK(h.core.getProfiler().getSnapshot().frameSamples == 0);
    h.core.onGameplayResumed();
    h.core.onGameplayResumed();
    CHECK(!h.core.isPaused());
    CHECK(h.core.getProfiler().getSnapshot().frameSamples == 0);
}

// ---------------------------------------------------------------------------
// Shutdown leaves a well-defined state
// ---------------------------------------------------------------------------
void test_shutdown() {
    g_currentTest = "shutdown";
    Harness h;
    CHECK(h.start());
    h.core.onLevelLoadStarted("Closing", 121);
    h.core.onLevelLoadComplete();
    h.frames(12, 16.0);

    h.core.shutdown();
    CHECK(h.core.getStatus() == FleetCore::InitStatus::NOT_INITIALIZED);
    CHECK(h.core.getSessionState() == SessionState::NONE);
    CHECK(h.core.getProfiler().getSnapshot().frameSamples == 0);
    CHECK(!h.core.getAnalyzer().hasProfile());
    CHECK(!h.core.getAdaptiveEngine().hasAnalysis());
}

// ---------------------------------------------------------------------------
// GL context loss and recovery (v0.7.10 audit)
// ---------------------------------------------------------------------------
using fleetapex::renderer::GlContextIdentity;
using fleetapex::renderer::GlContextQueryState;
using fleetapex::renderer::GlesApi;
using fleetapex::renderer::IGlesRuntime;

class FakeContextRuntime final : public IGlesRuntime {
public:
    bool loaded() const override { return loadedFlag; }
    const std::string& loadStatus() const override { return status; }
    GlContextIdentity currentContext() const override { return context; }
    GlContextQueryState contextQueryState() const override { return queryState; }
    const GlesApi& api() const override { return entryPoints; }
    std::string platformLine() const override { return "fake context runtime"; }

    bool loadedFlag = true;
    std::string status = "LOADED";
    GlContextIdentity context;
    GlContextQueryState queryState = GlContextQueryState::Valid;
    GlesApi entryPoints;
};

void testGlContextLossAndRecovery() {
    g_currentTest = "GL context loss and recovery";
    auto owner = std::make_unique<FakeContextRuntime>();
    FakeContextRuntime* runtime = owner.get();
    runtime->context.eglDisplay = reinterpret_cast<void*>(0x100);
    runtime->context.eglContext = reinterpret_cast<void*>(0x101);
    runtime->context.eglSurface = reinterpret_cast<void*>(0x102);
    runtime->context.valid = true;

    FleetCore core(std::move(owner));
    CHECK(core.initialize());
    CHECK(core.glDiagnosticPending());
    CHECK(core.glContextGeneration() == 1);

    // First observed context is recorded; it is not a change.
    CHECK(!core.pollGlContextChange());
    CHECK(core.glContextGeneration() == 1);
    CHECK(!core.renderer().capabilityProbed());

    // A replacement context invalidates ownership, drops the cached report and
    // requests a fresh probe.
    runtime->context.eglContext = reinterpret_cast<void*>(0x201);
    CHECK(core.pollGlContextChange());
    CHECK(core.glContextGeneration() == 2);
    CHECK(core.renderer().ownership() == fleetapex::renderer::RenderOwnership::InvalidGeneration);
    CHECK(!core.renderer().capabilityProbed());
    CHECK(core.glDiagnostics().cache().invalidations() >= 1);
    CHECK(core.glDiagnosticPending());
    // The same context again is stable: no repeated invalidation.
    CHECK(!core.pollGlContextChange());
    CHECK(core.glContextGeneration() == 2);

    // No current context: the old context is gone and the state is invalidated.
    runtime->context = GlContextIdentity();
    CHECK(core.pollGlContextChange());
    CHECK(core.glContextGeneration() == 3);
    CHECK(core.renderer().ownership() == fleetapex::renderer::RenderOwnership::InvalidGeneration);
    CHECK(core.glDiagnosticPending());
    CHECK(!core.pollGlContextChange());

    // A new context appears: ownership stays invalid until a fresh probe and
    // session preparation, and a fresh probe is pending.
    runtime->context.eglDisplay = reinterpret_cast<void*>(0x300);
    runtime->context.eglContext = reinterpret_cast<void*>(0x301);
    runtime->context.eglSurface = reinterpret_cast<void*>(0x302);
    runtime->context.valid = true;
    CHECK(core.pollGlContextChange());
    CHECK(core.glContextGeneration() == 4);
    CHECK(core.renderer().ownership() == fleetapex::renderer::RenderOwnership::InvalidGeneration);
    CHECK(core.glDiagnosticPending());

    // A runtime that cannot answer the EGL query never reports a fake change.
    runtime->queryState = GlContextQueryState::Unsupported;
    CHECK(!core.pollGlContextChange());
    CHECK(core.glContextGeneration() == 4);
    core.shutdown();
}

/// A deterministic GPU query backend. It never blocks: the ring logic, not the
/// graphics API, is what these tests exercise.
class FakeGpuBackend final : public GpuQueryBackend {
public:
    bool supportsTimerQueries() const override { return true; }
    bool beginQuery() override { return true; }
    bool endQuery() override { return true; }
    Poll poll(double& outMs) override {
        outMs = 3.0;
        return Poll::Pending;
    }
};

// ---------------------------------------------------------------------------
// A benchmark run describes exactly one level
// ---------------------------------------------------------------------------
void test_benchmarkStopsAtLevelTransition() {
    g_currentTest = "benchmark stops at a level transition";
    Harness h;
    CHECK(h.start());

    CHECK(h.core.beginBenchmark("first level run"));
    CHECK(h.core.benchmarkRecording());
    h.frames(0, 16.0);

    // A level load that does not pass through onLevelExit() must still end the
    // retained run. Otherwise the next level's frames are appended to it and
    // the reported run describes two different levels.
    h.core.onLevelLoadStarted("Second", 131);
    CHECK(!h.core.benchmarkRecording());
    CHECK(h.core.benchmark().sampleCount() == 0);
}

// ---------------------------------------------------------------------------
// Shutdown releases the GPU timer instead of leaving it recording
// ---------------------------------------------------------------------------
void test_shutdownReleasesGpuTimer() {
    g_currentTest = "shutdown releases the GPU timer";
    Harness h;
    CHECK(h.start());

    FakeGpuBackend backend;
    GpuTimerRing ring;
    ring.setBackend(&backend);
    CHECK(ring.available());

    h.core.setGpuTimerRing(&ring);
    h.core.applyOptimizationPolicy();
    CHECK(ring.recording());
    CHECK(h.core.optimization().isApplied(OptimizationFeature::GpuTimer));

    // Teardown must release the runtime switch. Leaving `recording` set makes
    // the next session's apply() refuse to re-enable the capability, so it is
    // reported as not applied while queries keep flowing, and unpolled ready
    // slots quietly consume the ring.
    h.core.shutdown();
    CHECK(!ring.recording());
    CHECK(!h.core.optimization().isApplied(OptimizationFeature::GpuTimer));
    CHECK(ring.samples() == 0);

    // Re-initialising re-establishes the confirmed switch.
    CHECK(h.core.initialize());
    CHECK(ring.recording());
    CHECK(h.core.optimization().isApplied(OptimizationFeature::GpuTimer));
}

// ---------------------------------------------------------------------------
// A simulated runtime sequence: steady frames, spikes, pause/resume, a level
// transition and a shutdown. DETERMINISTIC SIMULATION of the runtime path, not a
// device run: it verifies the state machine the runtime drives, not on-device
// timing.
// ---------------------------------------------------------------------------
void test_simulatedRuntimeSequence() {
    g_currentTest = "simulated runtime sequence";
    Harness h;
    CHECK(h.start());

    h.core.onLevelLoadStarted("Runtime", 155);
    for (int i = 0; i < 40; ++i) {
        h.core.onObjectAdded(i, (i % 8) * 100, (i / 8) * 100, 1);
    }
    h.core.onLevelLoadComplete();

    // 60 steady frames at exactly 16.67 ms: mean frame time and FPS must agree.
    h.frames(60, 16.67);
    const auto steady = h.core.getProfiler().getSnapshot().current;
    CHECK(steady.frameTimeMs > 16.6 && steady.frameTimeMs < 16.8);
    CHECK(steady.fps > 59.0 && steady.fps < 60.1);
    CHECK_NEAR(steady.fps, 1000.0 / steady.frameTimeMs, 1e-3);

    // Two spikes. The window is 120 samples, so both are still retained and
    // counted, and the newest observation is the 60 ms one.
    h.frames(1, 35.0);
    h.frames(1, 60.0);
    const auto& snapshot = h.core.getProfiler().getSnapshot();
    CHECK(snapshot.current.frameTimeMs >= 59.9);
    CHECK(snapshot.current.spikeCount == 2);
    CHECK(snapshot.recentSpikeIndex >= 0);
    // 62 observations, and the first of them only established the baseline.
    CHECK(snapshot.frameSamples == 61);

    // Pause: frames are not measured, and the first post-resume observation
    // re-establishes the baseline instead of committing the pause as a frame.
    h.core.onGameplayPaused();
    h.frames(5, 16.67);
    CHECK(h.core.getProfiler().getSnapshot().frameSamples == 0);
    h.core.onGameplayResumed();
    h.frames(2, 16.67);
    CHECK(h.core.getProfiler().getSnapshot().frameSamples == 1);
    CHECK_NEAR(h.core.getProfiler().getSnapshot().current.frameTimeMs, 16.67, 1e-6);

    // Level transition: nothing from the old level may leak into the new one.
    h.core.onLevelExit();
    CHECK(h.core.getProfiler().getSnapshot().frameSamples == 0);
    h.core.onLevelLoadStarted("Second", 156);
    h.core.onLevelLoadComplete();
    h.frames(5, 16.67);
    CHECK(h.core.getProfiler().getSnapshot().frameSamples == 4);
    CHECK(h.core.getProfiler().getSnapshot().current.spikeCount == 0);
    CHECK(h.core.getAdaptiveEngine().analyze().sessionGeneration == 2);

    // Shutdown leaves no live measurement behind; re-initialisation starts
    // from a clean state.
    h.core.shutdown();
    CHECK(h.core.getProfiler().getSnapshot().frameSamples == 0);
    CHECK(!h.core.getProfiler().getSnapshot().hasValidData);
    CHECK(h.start());
    CHECK(h.core.getProfiler().getSnapshot().frameSamples == 0);
}

} // namespace

int main() {
    std::printf("FLEET APEX pipeline integration tests\n");

    test_scenario1_freshSession();
    test_scenario2_levelTransition();
    test_scenario3_invalidMeasurements();
    test_scenario4_staleOrderedStatistics();
    test_scenario5_noCpuGpu();
    test_scenario6_structuralComplexity();
    test_scenario7_passiveWithOptimizationOff();
    test_scenario8_repeatedLifecycle();
    test_scenario9_resetAndRecovery();
    test_scenario10_longSessionBounded();
    test_pausePolicy();
    test_resumeWithoutPauseIsInert();
    test_shutdown();
    test_benchmarkStopsAtLevelTransition();
    test_shutdownReleasesGpuTimer();
    testGlContextLossAndRecovery();
    test_simulatedRuntimeSequence();

    std::printf("checks: %d, failures: %d\n", g_checks, g_failures);
    if (g_failures != 0) {
        std::printf("RESULT: FAILED\n");
        return 1;
    }
    std::printf("RESULT: PASSED\n");
    return 0;
}
