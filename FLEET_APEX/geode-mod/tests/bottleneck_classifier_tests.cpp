/**
 * FLEET APEX v0.4 - BottleneckClassifier tests
 *
 * Exercises the REAL production implementation (BottleneckClassifier.cpp) against
 * the REAL production profiler with synthetic timestamps. No reimplementation of
 * either algorithm.
 *
 * Build and run (from FLEET_APEX/geode-mod):
 *
 *   g++ -std=c++17 -Wall -Wextra -Werror -Iinclude -Iinclude/Engine \
 *       src/Engine/Profiler.cpp src/Engine/BottleneckClassifier.cpp \
 *       tests/bottleneck_classifier_tests.cpp -o bottleneck_tests && ./bottleneck_tests
 */

#include "BottleneckClassifier.h"
#include "Profiler.h"

#include <chrono>
#include <cmath>
#include <cstdio>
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

// Precondition guard: aborts the current test function instead of continuing into
// an out-of-bounds read after a failed structural expectation.
#define REQUIRE(cond)                                                        \
    do {                                                                     \
        ++g_checks;                                                          \
        if (!(cond)) {                                                        \
            fail(__FILE__, __LINE__, "required: " #cond);                    \
            return;                                                          \
        }                                                                    \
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

using fleetapex::BottleneckClassifier;
using fleetapex::FrameClock;
using fleetapex::Profiler;

using State = BottleneckClassifier::BottleneckState;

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

constexpr double kTol = 1e-9;

void feed(Profiler& p, int count, double ms) {
    for (int i = 0; i < count; ++i) p.recordFrameInterval(ms);
}

// ---------------------------------------------------------------------------
// 1. Empty profiler
// ---------------------------------------------------------------------------
void test_emptyProfiler() {
    g_currentTest = "empty profiler";
    Profiler p;
    BottleneckClassifier c(p);

    const auto r = c.classify();
    CHECK(r.state == State::INSUFFICIENT_DATA);
    CHECK(!r.classificationValid);
    CHECK(r.sampleCount == 0);
    CHECK(!r.sufficientSamples);
    CHECK(!r.cpuRatioValid);
    CHECK(!r.gpuRatioValid);
    CHECK(!r.memoryValid);
    CHECK(!r.orderedStatisticsUsable);
    CHECK(r.primaryCpuCostSource == "unavailable");
    CHECK(r.primaryGpuCostSource == "unavailable");
    CHECK(!r.reason.empty());
}

// ---------------------------------------------------------------------------
// 2. Insufficient samples
// ---------------------------------------------------------------------------
void test_insufficientSamples() {
    g_currentTest = "insufficient samples";
    Profiler p;
    BottleneckClassifier c(p);
    feed(p, 3, 16.0);

    const auto r = c.classify();
    CHECK(r.state == State::INSUFFICIENT_DATA);
    CHECK(!r.classificationValid);
    CHECK(r.sampleCount == 3);
    CHECK(!r.sufficientSamples);
    CHECK(r.confidence == BottleneckClassifier::ConfidenceLevel::UNKNOWN);
}

// ---------------------------------------------------------------------------
// 3. Valid, stable frame timing (and fresh ordered statistics)
// ---------------------------------------------------------------------------
void test_validFrameTiming() {
    g_currentTest = "valid frame timing";
    Profiler p;
    BottleneckClassifier c(p);
    feed(p, 10, 16.0);

    const auto r = c.classify();
    CHECK(r.state == State::STABLE);
    CHECK(r.classificationValid);
    CHECK(r.sufficientSamples);
    CHECK(r.confidence == BottleneckClassifier::ConfidenceLevel::HIGH);
    CHECK_NEAR(r.frameTime, 16.0, kTol);
    // Documented default target: 16.67 ms (60 FPS), not recomputed.
    CHECK_NEAR(r.targetFrameTime, 16.67, 1e-9);
    CHECK_NEAR(r.stabilityScore, 1.0, 1e-6);

    // Warm-up recomputes on every sample, so ordered statistics are fresh and
    // the classifier publishes them.
    CHECK(r.orderedStatisticsFresh);
    CHECK(r.orderedStatisticsUsable);
    CHECK_NEAR(r.medianFrameTimeMs, 16.0, kTol);
    CHECK_NEAR(r.p99FrameTimeMs, 16.0, kTol);
    CHECK_NEAR(r.worstFrameTimeMs, 16.0, kTol);
}

// ---------------------------------------------------------------------------
// 4. High frame-time variability without CPU/GPU evidence
// ---------------------------------------------------------------------------
void test_highVariability() {
    g_currentTest = "high variability";
    Profiler p;
    BottleneckClassifier c(p);
    for (int i = 0; i < 10; ++i) {
        p.recordFrameInterval(i % 2 == 0 ? 8.0 : 40.0);
    }

    const auto r = c.classify();
    // Frame time is over target but nothing identifies the source.
    CHECK(r.state == State::FRAME_TIME_UNSTABLE);
    CHECK(r.classificationValid);
    CHECK(r.state != State::CPU_BOUND);
    CHECK(r.state != State::GPU_BOUND);
    // Exact population variance over {8 x5, 40 x5}: mean 24, var 256, so
    // stability = 1 - 256/(40^2 + 0.001) = 0.84 exactly.
    CHECK_NEAR(r.stabilityScore, 0.84, 1e-6);
}

// ---------------------------------------------------------------------------
// 5. Stale ordered statistics are never used as current
// ---------------------------------------------------------------------------
void test_staleOrderedStatistics() {
    g_currentTest = "stale ordered statistics";
    Profiler p;   // default capacity 120, recompute cadence 30
    BottleneckClassifier c(p);

    feed(p, 120, 16.0);
    const auto& fresh = p.getSnapshot().current;
    CHECK(fresh.orderedStatisticsFresh);

    // Advance into the steady-state cadence window: the window is full, its size
    // is unchanged, and the cached percentiles are now behind the newest samples.
    feed(p, 5, 16.0);
    const auto& stale = p.getSnapshot().current;
    CHECK(!stale.orderedStatisticsFresh);
    CHECK(stale.samplesSinceOrderedRecompute > 0);

    const auto r = c.classify();
    CHECK(!r.orderedStatisticsFresh);
    CHECK(!r.orderedStatisticsUsable);
    CHECK(r.samplesSinceOrderedRecompute > 0);
    // Stale values are not published as if they were current.
    CHECK_NEAR(r.medianFrameTimeMs, 0.0, kTol);
    CHECK_NEAR(r.p99FrameTimeMs, 0.0, kTol);
    CHECK_NEAR(r.worstFrameTimeMs, 0.0, kTol);
    // ... but staleness never blocks a classification built on exact metrics.
    CHECK(r.classificationValid);
    CHECK(r.state == State::STABLE);
    CHECK(r.reason.find("stale") != std::string::npos);
}

// ---------------------------------------------------------------------------
// 6. Invalid CPU measurement (unavailable is not zero)
// ---------------------------------------------------------------------------
void test_invalidCpuMeasurement() {
    g_currentTest = "invalid CPU measurement";
    Profiler p;
    BottleneckClassifier c(p);
    feed(p, 10, 40.0);   // well over target, no CPU bracket installed

    const auto r = c.classify();
    CHECK(!r.cpuRatioValid);
    CHECK_NEAR(r.cpuWorkRatio, 0.0, kTol);
    CHECK(r.state != State::CPU_BOUND);
    CHECK(r.state == State::FRAME_TIME_UNSTABLE);
    CHECK(r.primaryCpuCostSource == "unavailable");
}

// ---------------------------------------------------------------------------
// 7. Invalid GPU measurement
// ---------------------------------------------------------------------------
void test_invalidGpuMeasurement() {
    g_currentTest = "invalid GPU measurement";
    Profiler p;
    BottleneckClassifier c(p);
    p.markGpuTimeUnavailable();
    feed(p, 10, 40.0);

    const auto r = c.classify();
    CHECK(!r.gpuRatioValid);
    CHECK_NEAR(r.gpuWorkRatio, 0.0, kTol);
    CHECK(r.state != State::GPU_BOUND);
    CHECK(r.primaryGpuCostSource == "unavailable");
    // Memory has no producer either, so MEMORY_BOUND must also be unreachable.
    CHECK(!r.memoryValid);
    CHECK(r.state != State::MEMORY_BOUND);
}

// ---------------------------------------------------------------------------
// 8. Valid CPU bottleneck evidence (legitimate producer: the clock bracket)
// ---------------------------------------------------------------------------
void test_cpuBottleneckEvidence() {
    g_currentTest = "CPU bottleneck evidence";
    FakeClock clock;
    Profiler p;
    p.setFrameClock(&clock);
    BottleneckClassifier c(p);

    feed(p, 6, 40.0);

    // Bracket an instrumented callback for 40 ms of a 40 ms frame.
    p.beginFrame();
    clock.advanceMs(40.0);
    p.endFrame();
    CHECK(p.getSnapshot().current.cpuTimeValid);
    CHECK_NEAR(p.getSnapshot().current.cpuTimeMs, 40.0, 1e-6);

    const auto r = c.classify();
    CHECK(r.cpuRatioValid);
    CHECK_NEAR(r.cpuWorkRatio, 1.0, 1e-6);
    CHECK(r.state == State::CPU_BOUND);
    CHECK(r.classificationValid);
    CHECK(r.confidence == BottleneckClassifier::ConfidenceLevel::HIGH);
    CHECK(r.primaryCpuCostSource == "instrumented_callback");
    CHECK(r.reason.find("CPU") != std::string::npos);
}

// ---------------------------------------------------------------------------
// 9. Reset between sessions
// ---------------------------------------------------------------------------
void test_resetBetweenSessions() {
    g_currentTest = "reset between sessions";
    Profiler p;
    BottleneckClassifier c(p);
    feed(p, 10, 16.0);
    CHECK(c.classify().state == State::STABLE);

    p.resetFrameStatistics();
    const auto r = c.classify();
    CHECK(r.state == State::INSUFFICIENT_DATA);
    CHECK(!r.classificationValid);
    CHECK(r.sampleCount == 0);
    CHECK(!r.orderedStatisticsUsable);
}

// ---------------------------------------------------------------------------
// 10. Metrics must not be conflated
// ---------------------------------------------------------------------------
void test_metricsNotConflated() {
    g_currentTest = "metrics not conflated";
    Profiler p;
    BottleneckClassifier c(p);

    // A huge level object count is structural data, not a time measurement.
    p.setObjectCount(250000);
    feed(p, 10, 16.0);

    const auto r = c.classify();
    CHECK(p.getSnapshot().current.objectCountValid);
    CHECK(r.state == State::STABLE);
    CHECK(r.state != State::CPU_BOUND);
    CHECK(r.state != State::GPU_BOUND);
    CHECK(r.state != State::MEMORY_BOUND);
}

// ---------------------------------------------------------------------------
// 11. Target frame rate handling and spike correlation
// ---------------------------------------------------------------------------
void test_targetAndSpikes() {
    g_currentTest = "target and spikes";
    Profiler p;
    BottleneckClassifier c(p);

    c.setTargetFrameTime(30.0);
    CHECK_NEAR(c.getTargetFrameTime(), 1000.0 / 30.0, 1e-6);

    feed(p, 5, 16.0);
    p.recordFrameInterval(50.0);   // spike above the 33.3 ms threshold

    const auto r = c.classify();
    REQUIRE(!r.spikeCorrelations.empty());
    CHECK(r.spikeCorrelations[0].correlationSource == "none");
    CHECK(r.spikeCorrelations[0].confidence == BottleneckClassifier::ConfidenceLevel::UNKNOWN);
    CHECK_NEAR(r.spikeCorrelations[0].spikeFrameTime, 50.0, kTol);

    // 50 ms at a 33.33 ms target is over target (threshold factor 1.3).
    CHECK(r.state == State::FRAME_TIME_UNSTABLE);
    CHECK(r.frameTime > r.targetFrameTime);
}

// ---------------------------------------------------------------------------
// 12. History is bounded
// ---------------------------------------------------------------------------
void test_historyBounded() {
    g_currentTest = "history bounded";
    Profiler p;
    BottleneckClassifier c(p);
    feed(p, 10, 16.0);

    for (int i = 0; i < 200; ++i) c.classify();
    CHECK(c.getHistory().size() == BottleneckClassifier::kMaxHistory);
    CHECK(c.getLastReport() != nullptr);

    c.clearHistory();
    CHECK(c.getHistory().empty());
    CHECK(c.getLastReport() == nullptr);
}

// ---------------------------------------------------------------------------
// 13. State names are stable and distinct
// ---------------------------------------------------------------------------
void test_stateNames() {
    g_currentTest = "state names";
    CHECK(std::string(BottleneckClassifier::stateName(State::CPU_BOUND)) == "CPU-bound");
    CHECK(std::string(BottleneckClassifier::stateName(State::FRAME_TIME_UNSTABLE)) ==
          "frame-time unstable");
    CHECK(std::string(BottleneckClassifier::stateName(State::INSUFFICIENT_DATA)) ==
          "insufficient data");
    CHECK(std::string(BottleneckClassifier::stateName(State::STABLE)) == "stable");
}

} // namespace

int main() {
    std::printf("FLEET APEX BottleneckClassifier tests\n");

    test_emptyProfiler();
    test_insufficientSamples();
    test_validFrameTiming();
    test_highVariability();
    test_staleOrderedStatistics();
    test_invalidCpuMeasurement();
    test_invalidGpuMeasurement();
    test_cpuBottleneckEvidence();
    test_resetBetweenSessions();
    test_metricsNotConflated();
    test_targetAndSpikes();
    test_historyBounded();
    test_stateNames();

    std::printf("checks: %d, failures: %d\n", g_checks, g_failures);
    if (g_failures != 0) {
        std::printf("RESULT: FAILED\n");
        return 1;
    }
    std::printf("RESULT: PASSED\n");
    return 0;
}
