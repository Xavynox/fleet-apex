/**
 * FLEET APEX v0.6 - Thermal intelligence tests
 *
 * Exercises the REAL production implementations of:
 *
 *   ThermalSource mapping      android/mac status -> ThermalState
 *   ThermalProbe               bounded cadence, staleness, failed reads
 *   BottleneckClassifier       thermal-aware classification
 *   OptimizationLayer          thermal-aware automation policy
 *   Benchmark                  environment metadata, comparability rules
 *   Presentation               thermal and benchmark dashboard sections
 *
 * Build and run (from FLEET_APEX/geode-mod):
 *
 *   g++ -std=c++17 -Wall -Wextra -Werror -Iinclude -Iinclude/Engine \
 *       src/Engine/Profiler.cpp src/Engine/ThermalSource.cpp \
 *       src/Engine/ThermalProbe.cpp src/Engine/BottleneckClassifier.cpp \
 *       src/Engine/OptimizationLayer.cpp src/Engine/Benchmark.cpp \
 *       src/UI/Presentation.cpp tests/thermal_tests.cpp -o thermal_tests
 *
 * Scope: engine and presentation logic over synthetic thermal readings. No
 * platform thermal API, no device and no rendering is exercised here.
 */

#include "Benchmark.h"
#include "BottleneckClassifier.h"
#include "OptimizationLayer.h"
#include "Presentation.h"
#include "Profiler.h"
#include "ThermalProbe.h"
#include "ThermalSource.h"

#include <chrono>
#include <cmath>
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

using namespace fleetapex;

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

class FakeThermalSource final : public ThermalSource {
public:
    bool isSupported = true;
    bool readOk = true;
    ThermalReading reading;
    int reads = 0;

    bool supported() const override { return isSupported; }
    bool read(ThermalReading& out) override {
        ++reads;
        if (!readOk) return false;
        out = reading;
        return true;
    }
};

class FakeExecutor final : public OptimizationExecutor {
public:
    bool fastPathAvailable = true;
    bool diagnosticsAvailable = true;

    bool available(OptimizationFeature feature) const override {
        switch (feature) {
            case OptimizationFeature::CpuSpriteFastPath: return fastPathAvailable;
            case OptimizationFeature::DiagnosticsWorkload: return diagnosticsAvailable;
            default: return false;
        }
    }

    bool apply(OptimizationFeature feature) override {
        if (!available(feature)) return false;
        const size_t index = static_cast<size_t>(feature);
        if (m_active[index]) return false;
        m_active[index] = true;
        ++applies;
        return true;
    }

    bool rollback(OptimizationFeature feature) override {
        const size_t index = static_cast<size_t>(feature);
        if (!m_active[index]) return false;
        m_active[index] = false;
        ++rollbacks;
        return true;
    }

    bool active(OptimizationFeature feature) const override {
        return m_active[static_cast<size_t>(feature)];
    }

    int applies = 0;
    int rollbacks = 0;

private:
    bool m_active[static_cast<size_t>(OptimizationFeature::Count)] = {};
};

OptimizationLayer::Policy automationPolicy() {
    OptimizationLayer::Policy policy;
    policy.profile = PerformanceProfile::Balanced;
    policy.automationEnabled = true;
    return policy;
}

Evidence slowCpuEvidence() {
    Evidence evidence;
    evidence.hasFrameData = true;
    evidence.sampleCount = 200;
    evidence.sufficient = true;
    evidence.averageFrameTimeMs = 30.0;
    evidence.targetFrameTimeMs = 16.67;
    evidence.hasBottleneckEvidence = true;
    evidence.bottleneckConfident = true;
    evidence.bottleneck = BottleneckEvidence::CpuBound;
    return evidence;
}

// ---------------------------------------------------------------------------
// 1 - Platform status mapping is explicit and never guesses
// ---------------------------------------------------------------------------
void test_state_mapping() {
    g_currentTest = "thermal state mapping";

    CHECK(thermalStateFromAndroidStatus(0) == ThermalState::Nominal);
    CHECK(thermalStateFromAndroidStatus(1) == ThermalState::Fair);
    CHECK(thermalStateFromAndroidStatus(2) == ThermalState::Moderate);
    CHECK(thermalStateFromAndroidStatus(3) == ThermalState::Severe);
    CHECK(thermalStateFromAndroidStatus(4) == ThermalState::Critical);
    CHECK(thermalStateFromAndroidStatus(5) == ThermalState::Emergency);
    CHECK(thermalStateFromAndroidStatus(6) == ThermalState::Emergency);
    // An unrecognised level is not a healthy device.
    CHECK(thermalStateFromAndroidStatus(99) == ThermalState::Unknown);
    CHECK(thermalStateFromAndroidStatus(-1) == ThermalState::Unknown);

    // iOS shares this enum with macOS: serious is FLEET APEX's Severe, and no
    // documented level becomes Moderate or Emergency.
    CHECK(thermalStateFromAppleStatus(0) == ThermalState::Nominal);
    CHECK(thermalStateFromAppleStatus(1) == ThermalState::Fair);
    CHECK(thermalStateFromAppleStatus(2) == ThermalState::Severe);
    CHECK(thermalStateFromAppleStatus(3) == ThermalState::Critical);
    CHECK(thermalStateFromAppleStatus(4) == ThermalState::Unknown);
    CHECK(thermalStateFromAppleStatus(9) == ThermalState::Unknown);
    CHECK(thermalStateFromAppleStatus(-1) == ThermalState::Unknown);

    CHECK(std::string(thermalStateName(ThermalState::Unavailable)) == "unavailable");
    CHECK(std::string(thermalStateName(ThermalState::Unknown)) == "unknown");
    CHECK(std::string(thermalStateName(ThermalState::Severe)) == "severe");
    CHECK(std::string(thermalStateName(ThermalState::Emergency)) == "emergency");

    CHECK(!isThermallyConstrained(ThermalState::Unavailable));
    CHECK(!isThermallyConstrained(ThermalState::Unknown));
    CHECK(!isThermallyConstrained(ThermalState::Nominal));
    CHECK(!isThermallyConstrained(ThermalState::Fair));
    CHECK(isThermallyConstrained(ThermalState::Moderate));
    CHECK(isThermallyConstrained(ThermalState::Severe));
    CHECK(isThermallyConstrained(ThermalState::Critical));
    CHECK(isThermallyConstrained(ThermalState::Emergency));

    CHECK(!hasThermalEvidence(ThermalState::Unavailable));
    CHECK(!hasThermalEvidence(ThermalState::Unknown));
    CHECK(hasThermalEvidence(ThermalState::Nominal));

    // The platform source is honest about this build: no thermal API is wired
    // in on the desktop, and an unsupported source never returns a reading.
    PlatformThermalSource platform;
    ThermalReading reading;
    if (!platform.supported()) {
        CHECK(!platform.read(reading));
    }

    // An unsupported or failed source keeps the metric unavailable instead of
    // reporting a nominal device, and it never constrains automation.
    ThermalProbe unsupportedProbe;
    unsupportedProbe.setSource(&platform);
    (void)unsupportedProbe.update(1000);
    const ThermalSnapshot unsupported = unsupportedProbe.snapshot(1000);
    CHECK(!unsupported.stateKnown);
    CHECK(!unsupported.constrained());
    CHECK(!ThermalPolicy::supportsClassification(unsupported));
    CHECK(!ThermalPolicy::restrictsAutomation(unsupported));

    // iOS-derived states reach the policy unchanged: fair does not restrict,
    // serious and critical do, and the reading carries no temperature.
    FakeThermalSource iosSource;
    iosSource.reading.state = thermalStateFromAppleStatus(1);
    iosSource.reading.source = "ios.nsprocessinfo_thermal_state";
    iosSource.reading.hasTemperature = false;
    iosSource.reading.celsius = 0.0;

    ThermalProbe iosProbe;
    iosProbe.setSource(&iosSource);
    CHECK(iosProbe.update(1000));
    const ThermalSnapshot fair = iosProbe.snapshot(1000);
    CHECK(fair.supported);
    CHECK(fair.stateKnown);
    CHECK(!fair.stale);
    CHECK(!fair.hasTemperature);
    CHECK(fair.celsius == 0.0);
    CHECK(!fair.constrained());
    CHECK(ThermalPolicy::supportsClassification(fair));
    CHECK(!ThermalPolicy::restrictsAutomation(fair));

    iosSource.reading.state = thermalStateFromAppleStatus(2);
    CHECK(iosProbe.update(3000));
    const ThermalSnapshot serious = iosProbe.snapshot(3000);
    CHECK(serious.supported);
    CHECK(serious.constrained());
    CHECK(ThermalPolicy::restrictsAutomation(serious));

    iosSource.reading.state = thermalStateFromAppleStatus(3);
    CHECK(iosProbe.update(5000));
    const ThermalSnapshot critical = iosProbe.snapshot(5000);
    CHECK(critical.constrained());

    // A failed iOS-shaped read stays unknown rather than becoming nominal.
    iosSource.readOk = false;
    CHECK(!iosProbe.update(7000));
    const ThermalSnapshot failed = iosProbe.snapshot(7000);
    CHECK(!failed.stateKnown);
    CHECK(!failed.constrained());
}

// ---------------------------------------------------------------------------
// 2 - The probe polls on a bounded cadence and never invents a condition
// ---------------------------------------------------------------------------
void test_probe() {
    g_currentTest = "thermal probe";

    ThermalProbe probe;
    CHECK(!probe.supported());
    CHECK(!probe.update(1000));
    ThermalSnapshot empty = probe.snapshot(1000);
    CHECK(!empty.supported);
    CHECK(empty.stale);
    CHECK(!empty.stateKnown);

    FakeThermalSource source;
    source.reading.state = ThermalState::Nominal;
    source.reading.source = "fake";
    probe.setSource(&source);
    CHECK(probe.supported());

    CHECK(probe.update(1000));
    CHECK(source.reads == 1);
    CHECK(probe.readings() == 1);

    // Not due: one read per interval, and the hot path allocates nothing.
    CHECK(!probe.update(1500));
    CHECK(source.reads == 1);
    CHECK(!probe.update(2499));
    CHECK(source.reads == 1);
    CHECK(probe.update(2500));
    CHECK(source.reads == 2);

    ThermalSnapshot fresh = probe.snapshot(2600);
    CHECK(fresh.supported);
    CHECK(fresh.stateKnown);
    CHECK(!fresh.stale);
    CHECK(fresh.state == ThermalState::Nominal);
    CHECK(fresh.ageMs == 100);
    CHECK(!fresh.constrained());

    // Stale once the reading is older than the staleness bound.
    ThermalSnapshot stale = probe.snapshot(2500 + ThermalProbe::kStaleAfterMs + 1);
    CHECK(stale.stale);
    CHECK(!stale.stateKnown);
    CHECK(!stale.constrained());

    // A failing read leaves the condition UNKNOWN, never Nominal.
    source.readOk = false;
    CHECK(!probe.update(20000));
    CHECK(probe.failures() == 1);
    ThermalSnapshot failed = probe.snapshot(20000);
    CHECK(!failed.stateKnown);
    CHECK(failed.state == ThermalState::Unknown);
    CHECK(!failed.constrained());

    // A "reading" of Unavailable is not a measurement either.
    source.readOk = true;
    source.reading.state = ThermalState::Unavailable;
    CHECK(!probe.update(24000));
    CHECK(!probe.snapshot(24000).stateKnown);

    // A real constraint is reported.
    source.reading.state = ThermalState::Severe;
    CHECK(probe.update(28000));
    const ThermalSnapshot constrained = probe.snapshot(28000);
    CHECK(constrained.stateKnown);
    CHECK(constrained.state == ThermalState::Severe);
    CHECK(constrained.constrained());

    // A clock reset forces a read instead of stalling the cadence.
    const uint64_t before = probe.readings();
    CHECK(probe.update(10));
    CHECK(probe.readings() == before + 1);

    // An unknown state is a real state, but not usable evidence.
    source.reading.state = ThermalState::Unknown;
    CHECK(probe.update(30000));
    const ThermalSnapshot unknown = probe.snapshot(30000);
    CHECK(!unknown.stateKnown);
    CHECK(!unknown.constrained());

    // The cadence is clamped, so it can never become a per-frame hot loop.
    probe.setPollIntervalMs(0);
    CHECK(probe.pollIntervalMs() == ThermalProbe::kMinPollIntervalMs);
    probe.setPollIntervalMs(1500);
    CHECK(probe.pollIntervalMs() == ThermalProbe::kPollIntervalMs);

    // A temperature is only reported when the platform reports one.
    source.reading.state = ThermalState::Fair;
    source.reading.hasTemperature = true;
    source.reading.celsius = 41.5;
    CHECK(probe.update(60000));
    const ThermalSnapshot warm = probe.snapshot(60000);
    CHECK(warm.hasTemperature);
    CHECK(std::fabs(warm.celsius - 41.5) < 1e-9);

    // An unsupported source reports unsupported even after a reading.
    source.isSupported = false;
    const ThermalSnapshot unsupported = probe.snapshot(60000);
    CHECK(!unsupported.supported);

    // No frame path waits or allocates: a snapshot is O(1).
    probe.reset();
    CHECK(!probe.hasReading());
    CHECK(!probe.snapshot(70000).stateKnown);
}

// ---------------------------------------------------------------------------
// 3 - Thermal-aware classification: throttling is not a CPU/GPU bottleneck
// ---------------------------------------------------------------------------
void test_classifier() {
    g_currentTest = "thermal-aware classification";

    FakeClock clock;
    Profiler profiler;
    profiler.setFrameClock(&clock);
    BottleneckClassifier classifier(profiler);
    classifier.setTargetFrameTime(60.0);   // 16.67 ms

    for (int i = 0; i < 8; ++i) {
        clock.advanceMs(33.0);
        profiler.onFrameObserved();
    }

    // No thermal evidence: the existing honest fallback is unchanged.
    const auto plain = classifier.classify();
    CHECK(plain.state == BottleneckClassifier::BottleneckState::FRAME_TIME_UNSTABLE);
    CHECK(!plain.thermalKnown);
    CHECK(!plain.thermallyConstrained);

    // A fresh thermal reading of pressure turns the slowdown into a thermal
    // verdict instead of guessing a CPU or GPU source.
    const auto thermal = classifier.classify({true, ThermalState::Severe});
    CHECK(thermal.state == BottleneckClassifier::BottleneckState::THERMALLY_CONSTRAINED);
    CHECK(thermal.classificationValid);
    CHECK(thermal.confidence == BottleneckClassifier::ConfidenceLevel::MEDIUM);
    CHECK(thermal.thermalKnown);
    CHECK(thermal.thermallyConstrained);
    CHECK(thermal.reason.find("severe") != std::string::npos);

    // A measured CPU share is never overridden by heat, but the thermal
    // condition is still stated so the slowdown is not attributed to work
    // alone.
    profiler.recordCallbackDuration(25.0);
    const auto measuredCpu = classifier.classify({true, ThermalState::Severe});
    CHECK(measuredCpu.state == BottleneckClassifier::BottleneckState::CPU_BOUND);
    CHECK(measuredCpu.reason.find("thermal pressure") != std::string::npos);

    // A nominal condition is not a constraint.
    const auto nominal = classifier.classify({true, ThermalState::Nominal});
    CHECK(nominal.state != BottleneckClassifier::BottleneckState::THERMALLY_CONSTRAINED);
    CHECK(nominal.thermalKnown);
    CHECK(!nominal.thermallyConstrained);

    // An unknown condition is not evidence of pressure.
    const auto unknown = classifier.classify({false, ThermalState::Unavailable});
    CHECK(unknown.state != BottleneckClassifier::BottleneckState::THERMALLY_CONSTRAINED);
    CHECK(!unknown.thermalKnown);

    // Insufficient samples stay insufficient, whatever the device reports.
    FakeClock coldClock;
    Profiler coldProfiler;
    coldProfiler.setFrameClock(&coldClock);
    BottleneckClassifier coldClassifier(coldProfiler);
    const auto insufficient = coldClassifier.classify({true, ThermalState::Critical});
    CHECK(insufficient.state ==
          BottleneckClassifier::BottleneckState::INSUFFICIENT_DATA);
}

// ---------------------------------------------------------------------------
// 4 - Thermal-aware automation policy
// ---------------------------------------------------------------------------
void test_policy() {
    g_currentTest = "thermal-aware policy";

    // Thermal pressure: no rendering experiment is attempted. The diagnostics
    // workload is not executable here, so nothing is applied at all.
    {
        FakeExecutor executor;
        executor.diagnosticsAvailable = false;
        OptimizationLayer layer;
        layer.setExecutor(&executor);
        layer.setPolicy(automationPolicy());
        layer.beginSession();

        Evidence evidence = slowCpuEvidence();
        evidence.thermalKnown = true;
        evidence.thermalConstrained = true;
        evidence.thermalState = ThermalState::Severe;

        Decision decision;
        for (int i = 0; i < OptimizationLayer::kSustainedPassesRequired; ++i) {
            decision = layer.evaluate(evidence);
        }
        CHECK(!decision.act);
        CHECK(!layer.isApplied(OptimizationFeature::CpuSpriteFastPath));
        CHECK(decision.reason.find("thermal pressure") != std::string::npos);
    }

    // The sprite fast-path is not an automatic decision at all, so the same
    // evidence without thermal pressure changes nothing: with no diagnostics
    // workload available, automation has no permitted action left.
    {
        FakeExecutor executor;
        executor.diagnosticsAvailable = false;
        OptimizationLayer layer;
        layer.setExecutor(&executor);
        layer.setPolicy(automationPolicy());
        layer.beginSession();

        Evidence evidence = slowCpuEvidence();
        Decision decision;
        for (int i = 0; i < OptimizationLayer::kSustainedPassesRequired; ++i) {
            decision = layer.evaluate(evidence);
        }
        CHECK(!decision.act);
        CHECK(decision.reason.find("no implemented and permitted action") !=
              std::string::npos);
        CHECK(!layer.isApplied(OptimizationFeature::CpuSpriteFastPath));
    }

    // Under pressure only the diagnostics workload may change.
    {
        FakeExecutor executor;
        OptimizationLayer layer;
        layer.setExecutor(&executor);
        layer.setPolicy(automationPolicy());
        layer.beginSession();

        Evidence evidence = slowCpuEvidence();
        evidence.thermalKnown = true;
        evidence.thermalConstrained = true;
        evidence.thermalState = ThermalState::Critical;

        Decision decision;
        for (int i = 0; i < OptimizationLayer::kSustainedPassesRequired; ++i) {
            decision = layer.evaluate(evidence);
        }
        CHECK(decision.act);
        CHECK(decision.feature == OptimizationFeature::DiagnosticsWorkload);
        CHECK(layer.apply(decision.feature, decision.reason));
        CHECK(layer.isApplied(OptimizationFeature::DiagnosticsWorkload));
        CHECK(!layer.isApplied(OptimizationFeature::CpuSpriteFastPath));

        // A cooldown follows the action, and the per-session limit still
        // applies under pressure.
        const Decision cooldown = layer.evaluate(evidence);
        CHECK(!cooldown.act);
        CHECK(cooldown.reason.find("cooling down") != std::string::npos);
    }

    // Rollback is still allowed under pressure: undoing cannot add heat.
    {
        FakeExecutor executor;
        OptimizationLayer layer;
        layer.setExecutor(&executor);
        // The rollback contract is exercised with the player's own explicit
        // setting, which is the only way the experimental fast-path is on.
        auto policy = automationPolicy();
        policy.cpuSpriteFastPath = true;
        layer.setPolicy(policy);
        layer.beginSession();
        REQUIRE(layer.apply(OptimizationFeature::CpuSpriteFastPath, "test apply"));

        Evidence evidence = slowCpuEvidence();
        evidence.averageFrameTimeMs = 30.0;   // > 16.67 * 1.45
        evidence.thermalKnown = true;
        evidence.thermalConstrained = true;
        evidence.thermalState = ThermalState::Emergency;

        const Decision decision = layer.evaluate(evidence);
        CHECK(decision.act);
        CHECK(decision.rollback);
        CHECK(decision.feature == OptimizationFeature::CpuSpriteFastPath);
    }

    // The player can widen what automation may try; that never enables an
    // unimplemented feature.
    {
        FakeExecutor executor;
        executor.diagnosticsAvailable = false;
        OptimizationLayer layer;
        layer.setExecutor(&executor);
        auto policy = automationPolicy();
        policy.thermalAwareAutomation = false;
        layer.setPolicy(policy);
        layer.beginSession();

        Evidence evidence = slowCpuEvidence();
        evidence.thermalKnown = true;
        evidence.thermalConstrained = true;
        evidence.thermalState = ThermalState::Severe;

        Decision decision;
        for (int i = 0; i < OptimizationLayer::kSustainedPassesRequired; ++i) {
            decision = layer.evaluate(evidence);
        }
        // Widening what automation may try does not make the experimental
        // sprite fast-path an automatic decision, and the diagnostics workload
        // is unavailable, so no action is taken.
        CHECK(!decision.act);
        CHECK(decision.reason.find("no implemented and permitted action") !=
              std::string::npos);
        CHECK(!layer.canApply(OptimizationFeature::GpuCompute));
        CHECK(!layer.isApplied(OptimizationFeature::CpuSpriteFastPath));
    }

    // The diagnostics workload is reduced by a real thermal reading, and only
    // by a real one.
    {
        OptimizationLayer layer;
        layer.setPolicy(automationPolicy());
        ThermalSnapshot reading;
        reading.supported = true;
        reading.stateKnown = true;
        reading.stale = false;
        reading.state = ThermalState::Severe;

        const size_t full = layer.diagnosticsRescanSlice();
        layer.observeThermal(reading);
        CHECK(layer.diagnosticsReduced());
        CHECK(layer.diagnosticsRescanSlice() < full);

        OptimizationLayer staleLayer;
        staleLayer.setPolicy(automationPolicy());
        ThermalSnapshot stale = reading;
        stale.stale = true;
        stale.stateKnown = false;
        staleLayer.observeThermal(stale);
        CHECK(!staleLayer.diagnosticsReduced());

        // The player's own switch always wins.
        OptimizationLayer offLayer;
        auto offPolicy = automationPolicy();
        offPolicy.diagnosticsWorkload = false;
        offLayer.setPolicy(offPolicy);
        offLayer.observeThermal(reading);
        CHECK(!offLayer.diagnosticsReduced());
    }
}

// ---------------------------------------------------------------------------
// 5 - Benchmark environment metadata and comparability
// ---------------------------------------------------------------------------
Benchmark::Environment environmentFor(const char* platform, ThermalState thermal,
                                      bool known) {
    Benchmark::Environment environment;
    environment.platform = platform;
    environment.architecture = "arm64";
    environment.modVersion = "0.6.0";
    environment.gameVersion = "2.2081";
    environment.measurementSources = "frame interval; cpu callback; gpu: unavailable";
    environment.conditions = "level: test";
    environment.startThermalKnown = known;
    environment.startThermal = thermal;
    return environment;
}

void runFrames(Benchmark& bench, int count, double ms) {
    for (int i = 0; i < count; ++i) bench.addFrame(ms);
}

void test_benchmark() {
    g_currentTest = "benchmark environment";

    Benchmark bench;
    bench.begin("device X, 60 Hz", 16.67,
                environmentFor("Android", ThermalState::Nominal, true));
    runFrames(bench, 120, 16.0);
    bench.addCpuCallback(3.0);
    bench.stop();

    const auto& environment = bench.environment();
    CHECK(environment.captured);
    CHECK(environment.platform == "Android");
    CHECK(environment.architecture == "arm64");
    CHECK(environment.modVersion == "0.6.0");
    CHECK(environment.gameVersion == "2.2081");
    CHECK(environment.startThermalKnown);
    CHECK(environment.startThermal == ThermalState::Nominal);
    // A run stopped without a thermal reading records no end condition.
    CHECK(!environment.endThermalKnown);
    CHECK(environment.measurementSources.find("cpu callback") != std::string::npos);
    CHECK(std::fabs(environment.targetFrameTimeMs - 16.67) < 1e-9);
    CHECK(!bench.isRecording());

    // The end condition is recorded when a fresh reading is supplied.
    Benchmark thermalBench;
    thermalBench.begin("device X, 60 Hz", 16.67,
                       environmentFor("Android", ThermalState::Fair, true));
    runFrames(thermalBench, 90, 16.0);
    ThermalSnapshot end;
    end.supported = true;
    end.stateKnown = true;
    end.stale = false;
    end.state = ThermalState::Severe;
    thermalBench.stop(end);
    CHECK(thermalBench.environment().endThermalKnown);
    CHECK(thermalBench.environment().endThermal == ThermalState::Severe);

    // A stale end reading is not recorded as a condition.
    Benchmark staleEnd;
    staleEnd.begin("stale", 16.67);
    runFrames(staleEnd, 90, 16.0);
    ThermalSnapshot stale = end;
    stale.stale = true;
    stale.stateKnown = false;
    staleEnd.stop(stale);
    CHECK(!staleEnd.environment().endThermalKnown);

    // A comparable pair reports every percentile delta.
    Benchmark before;
    before.begin("before", 16.67, environmentFor("Android", ThermalState::Nominal, true));
    runFrames(before, 120, 16.0);
    before.stop();

    Benchmark after;
    after.begin("after", 16.67, environmentFor("Android", ThermalState::Nominal, true));
    runFrames(after, 120, 15.0);
    after.stop();

    auto comparison = Benchmark::compare(before, after);
    CHECK(comparison.comparable);
    CHECK(comparison.frameTimeImproved);
    CHECK(comparison.averageFrameTimeDeltaMs < -0.5);
    CHECK(comparison.medianFrameTimeDeltaMs < -0.5);
    CHECK(comparison.p95FrameTimeDeltaMs < -0.5);
    CHECK(comparison.p99FrameTimeDeltaMs < -0.5);
    CHECK(comparison.worstFrameTimeDeltaMs < -0.5);
    CHECK(comparison.thermalKnown);
    CHECK(!comparison.thermalConditionsDiffer);
    CHECK(comparison.thermalNote.find("thermal conditions") != std::string::npos);

    // Different thermal conditions reject the pair: the faster run may simply
    // have been a cooler device.
    Benchmark hot;
    hot.begin("hot", 16.67, environmentFor("Android", ThermalState::Severe, true));
    runFrames(hot, 120, 15.0);
    hot.stop();
    auto thermalMismatch = Benchmark::compare(before, hot);
    CHECK(!thermalMismatch.comparable);
    CHECK(thermalMismatch.thermalConditionsDiffer);
    CHECK(thermalMismatch.thermalNote.find("different thermal conditions") !=
          std::string::npos);

    // Both runs under pressure is comparable, and says the absolute frame
    // times are already limited.
    Benchmark hotAfter;
    hotAfter.begin("hot after", 16.67,
                   environmentFor("Android", ThermalState::Critical, true));
    runFrames(hotAfter, 120, 15.0);
    hotAfter.stop();
    const auto bothHot = Benchmark::compare(hot, hotAfter);
    CHECK(bothHot.comparable);
    CHECK(bothHot.thermalNote.find("thermal pressure") != std::string::npos);

    // An unknown thermal condition qualifies the comparison instead of
    // silently comparing it as if the conditions were equal.
    Benchmark unknownThermal;
    unknownThermal.begin("unknown", 16.67,
                         environmentFor("Android", ThermalState::Unavailable, false));
    runFrames(unknownThermal, 120, 15.0);
    unknownThermal.stop();
    const auto qualified = Benchmark::compare(unknownThermal, after);
    CHECK(qualified.comparable);
    CHECK(!qualified.thermalKnown);
    CHECK(qualified.thermalNote.find("unknown") != std::string::npos);

    // Short runs and different targets are still refused.
    Benchmark shortRun;
    shortRun.begin("short", 16.67);
    runFrames(shortRun, 5, 15.0);
    shortRun.stop();
    CHECK(!Benchmark::compare(before, shortRun).comparable);

    Benchmark otherTarget;
    otherTarget.begin("other target", 33.3);
    runFrames(otherTarget, 120, 15.0);
    otherTarget.stop();
    CHECK(!Benchmark::compare(before, otherTarget).comparable);

    // A single improvement claim stays qualified: the rule is unchanged.
    CHECK(!Benchmark::compare(before, before).frameTimeImproved);

    // The previously completed run is retained for the dashboard.
    Benchmark retained;
    retained.begin("first", 16.67, environmentFor("Android", ThermalState::Nominal, true));
    runFrames(retained, 120, 16.0);
    retained.stop();
    const auto noPrevious = retained.comparisonToPrevious();
    CHECK(!noPrevious.comparable);
    CHECK(noPrevious.note.find("no previous") != std::string::npos);

    retained.begin("second", 16.67,
                   environmentFor("Android", ThermalState::Nominal, true));
    CHECK(retained.hasPreviousRun());
    runFrames(retained, 120, 15.5);
    retained.stop();
    const auto previous = retained.comparisonToPrevious();
    CHECK(previous.comparable);
    CHECK(previous.averageFrameTimeDeltaMs < 0.0);

    // Reset drops the retained run and its environment.
    retained.reset();
    CHECK(!retained.hasPreviousRun());
    CHECK(!retained.environment().captured);
    CHECK(!retained.comparisonToPrevious().comparable);
}

// ---------------------------------------------------------------------------
// 6 - Dashboard presentation of thermal and benchmark state
// ---------------------------------------------------------------------------
const ui::Section* findSection(const ui::DashboardModel& model, const std::string& title) {
    for (const auto& section : model.sections) {
        if (section.title == title) return &section;
    }
    return nullptr;
}

const ui::Metric* findMetric(const std::vector<ui::Metric>& metrics, const std::string& label) {
    for (const auto& metric : metrics) {
        if (metric.label == label) return &metric;
    }
    return nullptr;
}

void test_presentation() {
    g_currentTest = "thermal presentation";

    ui::PresentationOptions options;
    options.showGraph = false;

    ui::EngineView view;
    view.sessionState = "none";

    // No source: the sections still exist, and say UNAVAILABLE.
    ui::DashboardModel cold = ui::buildDashboard(view, options);
    const ui::Section* thermal = findSection(cold, "THERMAL INTELLIGENCE");
    REQUIRE(thermal != nullptr);
    const ui::Metric* status = findMetric(thermal->metrics, "THERMAL STATUS");
    REQUIRE(status != nullptr);
    CHECK(status->value == "UNAVAILABLE");
    CHECK(status->state == ui::ValueState::Unavailable);
    const ui::Metric* temperature = findMetric(thermal->metrics, "TEMPERATURE");
    REQUIRE(temperature != nullptr);
    CHECK(temperature->value == "N/A");

    const ui::Section* benchmark = findSection(cold, "BENCHMARK COMPARISON");
    REQUIRE(benchmark != nullptr);
    const ui::Metric* baseline = findMetric(benchmark->metrics, "BASELINE");
    REQUIRE(baseline != nullptr);
    CHECK(baseline->value == "UNAVAILABLE");
    CHECK(baseline->state == ui::ValueState::Inactive);
    const ui::Metric* improvement = findMetric(benchmark->metrics, "IMPROVEMENT");
    REQUIRE(improvement != nullptr);
    CHECK(improvement->value == "UNAVAILABLE");

    // A live, constrained reading is shown as real data, and never as APPLIED
    // (an applied optimisation is a different fact from a thermal reading).
    view.thermal.supported = true;
    view.thermal.stateKnown = true;
    view.thermal.stale = false;
    view.thermal.state = ThermalState::Severe;
    view.thermal.stateName = thermalStateName(ThermalState::Severe);
    view.thermal.source = "android.thermal_status";
    view.thermal.automationRestricted = true;
    view.thermal.diagnosticsReducedByThermal = true;

    ui::DashboardModel hot = ui::buildDashboard(view, options);
    thermal = findSection(hot, "THERMAL INTELLIGENCE");
    REQUIRE(thermal != nullptr);
    status = findMetric(thermal->metrics, "THERMAL STATUS");
    REQUIRE(status != nullptr);
    CHECK(status->value == "severe");
    CHECK(status->state == ui::ValueState::Problem);
    for (const auto& metric : thermal->metrics) {
        CHECK(metric.value != "APPLIED");
        CHECK(metric.value != "ACTIVE");
    }
    const ui::Metric* restricted =
        findMetric(thermal->metrics, "AUTOMATION RESTRICTION");
    REQUIRE(restricted != nullptr);
    CHECK(restricted->value == "RESTRICTED");

    // A stale reading is reported as stale, not as the retained value.
    view.thermal.stale = true;
    view.thermal.stateKnown = false;
    view.thermal.ageMs = 6000;
    ui::DashboardModel staleModel = ui::buildDashboard(view, options);
    thermal = findSection(staleModel, "THERMAL INTELLIGENCE");
    REQUIRE(thermal != nullptr);
    status = findMetric(thermal->metrics, "THERMAL STATUS");
    REQUIRE(status != nullptr);
    CHECK(status->state == ui::ValueState::Stale);

    // A retained benchmark run with a qualified comparison.
    view.thermal.supported = false;
    view.optimization.benchmark.hasRun = true;
    view.optimization.benchmark.platform = "Android";
    view.optimization.benchmark.architecture = "arm64";
    view.optimization.benchmark.modVersion = "0.6.0";
    view.optimization.benchmark.gameVersion = "2.2081";
    view.optimization.benchmark.environmentSummary = "Android / arm64 | APEX 0.6.0";
    view.optimization.benchmark.measurementSources = "frame interval";
    view.optimization.benchmark.conditions = "level: test";
    view.optimization.benchmark.samples = 120;
    view.optimization.benchmark.thermalKnown = true;
    view.optimization.benchmark.startThermal = ThermalState::Nominal;
    view.optimization.benchmark.endThermal = ThermalState::Nominal;
    view.optimization.benchmark.hasComparison = true;
    view.optimization.benchmark.comparisonComparable = true;
    view.optimization.benchmark.comparisonImproved = true;
    view.optimization.benchmark.comparisonNote = "both improved; repeat to confirm";
    view.optimization.benchmark.comparisonAverage = "-1.00 ms";
    view.optimization.benchmark.comparisonP95 = "-1.20 ms";
    view.optimization.benchmark.comparisonP99 = "-1.40 ms";
    view.optimization.benchmark.comparisonWorst = "-2.00 ms";

    ui::DashboardModel benchModel = ui::buildDashboard(view, options);
    benchmark = findSection(benchModel, "BENCHMARK COMPARISON");
    REQUIRE(benchmark != nullptr);

    const ui::Metric* comparable = findMetric(benchmark->metrics, "COMPARABLE");
    REQUIRE(comparable != nullptr);
    CHECK(comparable->value == "YES");
    const ui::Metric* average = findMetric(benchmark->metrics, "AVERAGE DELTA");
    REQUIRE(average != nullptr);
    CHECK(average->value == "-1.00 ms");
    const ui::Metric* onePercent = findMetric(benchmark->metrics, "1% LOW DELTA");
    REQUIRE(onePercent != nullptr);
    CHECK(onePercent->value == "N/A");
    const ui::Metric* conditions = findMetric(benchmark->metrics, "THERMAL CONDITIONS");
    REQUIRE(conditions != nullptr);
    CHECK(conditions->value == "nominal -> nominal");

    // A measured improvement in one pair is never presented as APPLIED.
    const ui::Metric* verdict = findMetric(benchmark->metrics, "IMPROVEMENT");
    REQUIRE(verdict != nullptr);
    CHECK(verdict->value == "MEASURED IN THIS PAIR");
    CHECK(verdict->state == ui::ValueState::Insufficient);
    for (const auto& metric : benchmark->metrics) {
        CHECK(metric.value != "APPLIED");
        CHECK(metric.value != "ACTIVE");
    }

    // A pair rejected for different thermal conditions.
    view.optimization.benchmark.comparisonComparable = false;
    view.optimization.benchmark.comparisonThermalDiffer = true;
    view.optimization.benchmark.comparisonNote = "different thermal conditions";
    ui::DashboardModel rejected = ui::buildDashboard(view, options);
    benchmark = findSection(rejected, "BENCHMARK COMPARISON");
    REQUIRE(benchmark != nullptr);
    comparable = findMetric(benchmark->metrics, "COMPARABLE");
    REQUIRE(comparable != nullptr);
    CHECK(comparable->value == "NO");
    CHECK(comparable->state == ui::ValueState::Warning);
    average = findMetric(benchmark->metrics, "AVERAGE DELTA");
    REQUIRE(average != nullptr);
    CHECK(average->value == "UNAVAILABLE");
}

} // namespace

int main() {
    std::printf("FLEET APEX v0.6 - thermal intelligence tests\n\n");

    test_state_mapping();
    test_probe();
    test_classifier();
    test_policy();
    test_benchmark();
    test_presentation();

    std::printf("\n%d checks, %d failure%s\n", g_checks, g_failures,
                g_failures == 1 ? "" : "s");
    return g_failures == 0 ? 0 : 1;
}
