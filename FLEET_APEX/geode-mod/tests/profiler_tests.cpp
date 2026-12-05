/**
 * FLEET APEX v0.4 - Profiler determinism / correctness tests
 *
 * These tests exercise the REAL production implementation
 * (src/Engine/Profiler.cpp). No reimplementation, no sleeping, no real clock:
 * all timestamps are synthetic and injected through the FrameClock seam.
 *
 * Build and run (from FLEET_APEX/geode-mod):
 *
 *   g++ -std=c++17 -Wall -Wextra -Werror \
 *       -Iinclude -Iinclude/Engine \
 *       src/Engine/Profiler.cpp tests/profiler_tests.cpp -o profiler_tests
 *   ./profiler_tests
 *
 * Exit code 0 means every assertion held.
 */

#include "Profiler.h"

#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <limits>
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

/// Deterministic clock. Timestamps only move when the test moves them.
class FakeClock final : public fleetapex::FrameClock {
public:
    TimePoint now() const override { return m_now; }

    void advanceMs(double ms) {
        m_now += std::chrono::duration_cast<TimePoint::duration>(
            std::chrono::duration<double, std::milli>(ms));
    }

    void rewindMs(double ms) { advanceMs(-ms); }

private:
    TimePoint m_now{};
};

constexpr double kTol = 1e-6;
constexpr double kLooseTol = 1e-3;

// ---------------------------------------------------------------------------
// 1. First timestamp initialization
// ---------------------------------------------------------------------------
void test_firstTimestampIsBaseline() {
    g_currentTest = "first timestamp is baseline";
    FakeClock clock;
    fleetapex::Profiler p;
    p.setFrameClock(&clock);

    const double recorded = p.onFrameObserved();

    CHECK_NEAR(recorded, 0.0, 0.0);
    CHECK(p.getSampleCount() == 0);
    CHECK(!p.hasValidData());
    CHECK(p.getSnapshot().frameHistory.empty());
    CHECK(!p.getSnapshot().current.fpsValid);
    // No measurement, so no fabricated statistics.
    CHECK_NEAR(p.getSnapshot().current.averageFrameTimeMs, 0.0, 0.0);
    CHECK_NEAR(p.getSnapshot().current.frameTimeMs, 0.0, 0.0);
}

// ---------------------------------------------------------------------------
// 2. Two consecutive frame observations
// ---------------------------------------------------------------------------
void test_twoConsecutiveObservations() {
    g_currentTest = "two consecutive observations";
    FakeClock clock;
    fleetapex::Profiler p;
    p.setFrameClock(&clock);

    p.onFrameObserved();       // baseline
    clock.advanceMs(16.0);
    const double recorded = p.onFrameObserved();

    CHECK_NEAR(recorded, 16.0, kTol);
    CHECK(p.getSampleCount() == 1);          // one interval from two observations
    CHECK(p.hasValidData());
    CHECK_NEAR(p.getSnapshot().current.frameTimeMs, 16.0, kTol);
    CHECK_NEAR(p.getSnapshot().current.fps, 62.5, kLooseTol);
    CHECK(p.getSnapshot().current.fpsValid);
    CHECK(p.getSnapshot().frameHistory.size() == 1);
}

// ---------------------------------------------------------------------------
// 3. Constant 60 FPS synthetic intervals
// ---------------------------------------------------------------------------
void test_constant60Fps() {
    g_currentTest = "constant 60 fps";
    FakeClock clock;
    fleetapex::Profiler p;
    p.setFrameClock(&clock);

    p.onFrameObserved();
    for (int i = 0; i < 60; ++i) {
        clock.advanceMs(1000.0 / 60.0);
        p.onFrameObserved();
    }

    CHECK(p.getSampleCount() == 60);
    CHECK_NEAR(p.getSnapshot().current.averageFrameTimeMs, 1000.0 / 60.0, kLooseTol);
    CHECK_NEAR(p.getSnapshot().current.fps, 60.0, kLooseTol);
    CHECK_NEAR(p.getAverageFrameTime(), 1000.0 / 60.0, kLooseTol);
}

// ---------------------------------------------------------------------------
// 4. Constant 120 FPS synthetic intervals
// ---------------------------------------------------------------------------
void test_constant120Fps() {
    g_currentTest = "constant 120 fps";
    FakeClock clock;
    fleetapex::Profiler p;
    p.setFrameClock(&clock);

    p.onFrameObserved();
    for (int i = 0; i < 100; ++i) {
        clock.advanceMs(1000.0 / 120.0);
        p.onFrameObserved();
    }

    CHECK(p.getSampleCount() == 100);
    CHECK_NEAR(p.getSnapshot().current.averageFrameTimeMs, 1000.0 / 120.0, kLooseTol);
    CHECK_NEAR(p.getSnapshot().current.fps, 120.0, kLooseTol);
}

// ---------------------------------------------------------------------------
// 5. Variable frame intervals
// ---------------------------------------------------------------------------
void test_variableIntervals() {
    g_currentTest = "variable intervals";
    fleetapex::Profiler p;

    p.recordFrameInterval(10.0);
    p.recordFrameInterval(20.0);
    p.recordFrameInterval(30.0);

    CHECK(p.getSampleCount() == 3);
    CHECK_NEAR(p.getSnapshot().current.averageFrameTimeMs, 20.0, kTol);
    CHECK_NEAR(p.getAverageFrameTime(), 20.0, kTol);
    CHECK_NEAR(p.getMinFrameTime(), 10.0, kTol);
    CHECK_NEAR(p.getMaxFrameTime(), 30.0, kTol);
    CHECK_NEAR(p.getSnapshot().current.fps, 1000.0 / 30.0, kLooseTol);
}

// ---------------------------------------------------------------------------
// 6/7. Invalid timestamps and zero intervals
// ---------------------------------------------------------------------------
void test_invalidAndZeroIntervals() {
    g_currentTest = "invalid and zero intervals";
    fleetapex::Profiler p;

    p.recordFrameInterval(10.0);
    CHECK(p.getSampleCount() == 1);

    p.recordFrameInterval(std::numeric_limits<double>::quiet_NaN());
    p.recordFrameInterval(std::numeric_limits<double>::infinity());
    p.recordFrameInterval(-std::numeric_limits<double>::infinity());
    p.recordFrameInterval(-1.0);
    p.recordFrameInterval(0.0);
    p.recordFrameInterval(5000.1);   // above the documented sanity bound

    CHECK(p.getSampleCount() == 1);
    CHECK(p.getSnapshot().frameHistory.size() == 1);
    CHECK_NEAR(p.getSnapshot().current.averageFrameTimeMs, 10.0, kTol);

    // A frozen clock produces a zero-length interval -> rejected.
    FakeClock clock;
    fleetapex::Profiler q;
    q.setFrameClock(&clock);
    q.onFrameObserved();
    CHECK_NEAR(q.onFrameObserved(), 0.0, 0.0);   // same timestamp, zero delta
    CHECK(q.getSampleCount() == 0);
    CHECK(!q.hasValidData());

    // A backwards clock jump must be rejected AND must not poison the baseline.
    clock.advanceMs(16.0);
    CHECK_NEAR(q.onFrameObserved(), 16.0, kTol);
    clock.rewindMs(100.0);
    CHECK_NEAR(q.onFrameObserved(), 0.0, 0.0);   // negative delta rejected
    clock.advanceMs(16.0);
    CHECK_NEAR(q.onFrameObserved(), 16.0, kTol); // recovery is immediate
    CHECK(q.getSampleCount() == 2);

    // Callback durations are validated too.
    fleetapex::Profiler r;
    r.recordCallbackDuration(std::numeric_limits<double>::quiet_NaN());
    CHECK(!r.getSnapshot().current.cpuTimeValid);
    r.recordCallbackDuration(-3.0);
    CHECK(!r.getSnapshot().current.cpuTimeValid);
}

// ---------------------------------------------------------------------------
// 8. History capacity enforcement
// ---------------------------------------------------------------------------
void test_historyCapacity() {
    g_currentTest = "history capacity";
    fleetapex::Profiler p;
    p.setHistorySize(5);
    CHECK(p.getHistorySize() == 5);

    for (int i = 1; i <= 10; ++i) {
        p.recordFrameInterval(static_cast<double>(i));
    }

    CHECK(p.getSampleCount() == 5);
    CHECK(p.getSnapshot().frameHistory.size() == 5);
    // Oldest-first retention: 1..5 evicted, 6..10 retained.
    const auto& h = p.getSnapshot().frameHistory;
    for (size_t i = 0; i < h.size(); ++i) {
        CHECK_NEAR(h[i], static_cast<double>(6 + i), kTol);
    }
    CHECK_NEAR(p.getMinFrameTime(), 6.0, kTol);
    CHECK_NEAR(p.getMaxFrameTime(), 10.0, kTol);

    // Capacity is never exceeded no matter how many samples arrive.
    for (int i = 0; i < 1000; ++i) p.recordFrameInterval(7.0);
    CHECK(p.getSampleCount() == 5);
    CHECK(p.getSnapshot().frameHistory.size() == 5);

    // A degenerate capacity is clamped, never zero.
    p.setHistorySize(0);
    CHECK(p.getHistorySize() == 1);
    CHECK(p.getSnapshot().frameHistory.size() == 1);
}

// ---------------------------------------------------------------------------
// 9. Frame sample count accuracy (no off-by-one)
// ---------------------------------------------------------------------------
void test_sampleCountAccuracy() {
    g_currentTest = "sample count accuracy";
    FakeClock clock;
    fleetapex::Profiler p;
    p.setFrameClock(&clock);

    // n observations produce exactly n-1 intervals.
    for (int n = 1; n <= 20; ++n) {
        clock.advanceMs(1.0);
        p.onFrameObserved();
        CHECK(p.getSampleCount() == static_cast<size_t>(n - 1));
        CHECK(p.getSnapshot().frameHistory.size() == p.getSampleCount());
    }

    // recordFrameInterval commits exactly one sample per accepted value.
    fleetapex::Profiler q;
    for (int i = 0; i < 7; ++i) {
        q.recordFrameInterval(5.0);
        CHECK(q.getSampleCount() == static_cast<size_t>(i + 1));
    }
}

// ---------------------------------------------------------------------------
// 10. Average frame interval
// ---------------------------------------------------------------------------
void test_averageFrameInterval() {
    g_currentTest = "average frame interval";
    fleetapex::Profiler p;
    p.setHistorySize(4);

    p.recordFrameInterval(10.0);
    p.recordFrameInterval(20.0);
    CHECK_NEAR(p.getSnapshot().current.averageFrameTimeMs, 15.0, kTol);

    p.recordFrameInterval(30.0);
    CHECK_NEAR(p.getSnapshot().current.averageFrameTimeMs, 20.0, kTol);

    // Rolling window: eviction must update the mean, not keep a stale sum.
    p.recordFrameInterval(40.0);
    CHECK_NEAR(p.getSnapshot().current.averageFrameTimeMs, 25.0, kTol);
    p.recordFrameInterval(50.0);   // 10.0 evicted -> {20,30,40,50}
    CHECK_NEAR(p.getSnapshot().current.averageFrameTimeMs, 35.0, kTol);

    // Variance is the population variance of the retained window.
    // values 20,30,40,50 -> mean 35, variance ((225+25+25+225)/4) = 125
    CHECK_NEAR(p.getSnapshot().current.frameTimeVariance, 125.0, kLooseTol);
}

// ---------------------------------------------------------------------------
// 11. FPS calculation
// ---------------------------------------------------------------------------
void test_fpsCalculation() {
    g_currentTest = "fps calculation";
    fleetapex::Profiler p;

    CHECK(!p.getSnapshot().current.fpsValid);

    p.recordFrameInterval(16.6666667);
    CHECK_NEAR(p.getSnapshot().current.fps, 60.0, kLooseTol);
    CHECK(p.getSnapshot().current.fpsValid);

    p.recordFrameInterval(33.3333333);
    CHECK_NEAR(p.getSnapshot().current.fps, 30.0, kLooseTol);

    // FPS always describes the newest interval, never the window mean.
    p.recordFrameInterval(8.0);
    CHECK_NEAR(p.getSnapshot().current.fps, 125.0, kLooseTol);
}

// ---------------------------------------------------------------------------
// 12. Percentiles and ordered statistics
// ---------------------------------------------------------------------------
void test_orderedStatistics() {
    g_currentTest = "ordered statistics";
    fleetapex::Profiler p;
    p.setHistorySize(30);

    // Capacity 30, exactly 30 samples -> recompute lands on this boundary.
    for (int i = 1; i <= 30; ++i) {
        p.recordFrameInterval(static_cast<double>(i));
    }

    const auto& c = p.getSnapshot().current;
    CHECK_NEAR(c.averageFrameTimeMs, 15.5, kTol);
    CHECK_NEAR(c.medianFrameTimeMs, 15.5, kTol);       // mean of two middles
    CHECK_NEAR(c.worstFrameTimeMs, 30.0, kTol);
    // P99 nearest rank: ceil(0.99 * 30) - 1 = index 29 -> 30
    CHECK_NEAR(c.p99FrameTimeMs, 30.0, kTol);
    CHECK(c.spikeCount == 0);   // default threshold is 33.3 ms

    // Odd-sized window: true middle element.
    fleetapex::Profiler q;
    q.setHistorySize(5);
    for (int i = 1; i <= 5; ++i) q.recordFrameInterval(static_cast<double>(i));
    CHECK_NEAR(q.getSnapshot().current.medianFrameTimeMs, 3.0, kTol);

    // Spikes respect the configured threshold.
    fleetapex::Profiler r;
    r.setSpikeThreshold(20.0);
    for (int i = 0; i < 40; ++i) r.recordFrameInterval(i < 10 ? 10.0 : 50.0);
    CHECK(r.getSnapshot().current.spikeCount == 30);
    CHECK(r.getSnapshot().recentSpikeIndex == 39);
}

// ---------------------------------------------------------------------------
// 13. Snapshot / history synchronisation
// ---------------------------------------------------------------------------
void test_snapshotSynchronisation() {
    g_currentTest = "snapshot synchronisation";
    fleetapex::Profiler p;
    p.setHistorySize(3);

    const double values[] = {12.0, 13.0, 14.0, 15.0, 16.0};
    for (double v : values) {
        p.recordFrameInterval(v);
        // The published history is updated on every committed sample, so it can
        // never disagree with the statistics derived from the same store.
        const auto& h = p.getSnapshot().frameHistory;
        CHECK(h.size() == p.getSampleCount());
        CHECK(!h.empty());
        CHECK_NEAR(h.back(), v, kTol);
    }

    // After eviction the published window matches the retained window exactly.
    const auto& h = p.getSnapshot().frameHistory;
    CHECK(h.size() == 3);
    CHECK_NEAR(h[0], 14.0, kTol);
    CHECK_NEAR(h[1], 15.0, kTol);
    CHECK_NEAR(h[2], 16.0, kTol);
    CHECK_NEAR(p.getAverageFrameTime(), p.getSnapshot().current.averageFrameTimeMs, kTol);
}

// ---------------------------------------------------------------------------
// 14. Recompute cadence
// ---------------------------------------------------------------------------
void test_recomputeCadence() {
    g_currentTest = "recompute cadence";
    fleetapex::Profiler p;
    p.setHistorySize(120);

    // Two samples => both exact.
    p.recordFrameInterval(100.0);
    p.recordFrameInterval(100.0);
    CHECK_NEAR(p.getSnapshot().current.medianFrameTimeMs, 100.0, kTol);

    // 27 further samples bring the window to 29. The window is still growing,
    // so the ordered statistics must describe the current 29 samples: 27 ones
    // and two hundreds sort to 1 x27, 100, 100 - the middle (index 14) is 1.0.
    // Publishing 100.0 here would report an earlier, smaller window.
    for (int i = 0; i < 27; ++i) p.recordFrameInterval(1.0);
    CHECK(p.getSampleCount() == 29);
    CHECK_NEAR(p.getSnapshot().current.medianFrameTimeMs, 1.0, kTol);
    CHECK_NEAR(p.getSnapshot().current.p99FrameTimeMs, 100.0, kTol);
    CHECK_NEAR(p.getSnapshot().current.worstFrameTimeMs, 100.0, kTol);
    CHECK(p.getSnapshot().current.orderedStatisticsFresh);
    CHECK(p.getSnapshot().current.orderedStatisticsSamples == 29);

    // The exact O(1) statistics are never stale either.
    CHECK_NEAR(p.getSnapshot().current.averageFrameTimeMs, (200.0 + 27.0) / 29.0, kTol);

    // The thirtieth sample is still warm-up: still exact.
    p.recordFrameInterval(1.0);
    CHECK(p.getSampleCount() == 30);
    CHECK_NEAR(p.getSnapshot().current.medianFrameTimeMs, 1.0, kTol);
    CHECK_NEAR(p.getSnapshot().current.worstFrameTimeMs, 100.0, kTol);
    CHECK(p.getSnapshot().current.orderedStatisticsFresh);

    // The cadence is capped by capacity: a 4-sample window recomputes every 4
    // samples rather than waiting 30 commits it can never accumulate.
    fleetapex::Profiler capped;
    capped.setHistorySize(4);
    for (int i = 0; i < 4; ++i) capped.recordFrameInterval(static_cast<double>(i + 1));
    CHECK(capped.getSampleCount() == 4);
    CHECK_NEAR(capped.getSnapshot().current.medianFrameTimeMs, 2.5, kTol);
}

// ---------------------------------------------------------------------------
// 14a. Warm-up ordered statistics are exact (growth must never publish an
//      earlier window's numbers)
// ---------------------------------------------------------------------------

// Expected median of the ascending window 1..n is (n + 1) / 2 for both
// parities; the largest value is n; nearest-rank P99 is the value at
// ceil(0.99 * n) - 1, i.e. ceil(0.99 * n) for this ascending window.
double ascendingMedian(size_t n) { return 0.5 * (static_cast<double>(n) + 1.0); }
double ascendingP99(size_t n) {
    return std::ceil(0.99 * static_cast<double>(n));
}

void test_warmUpOrderedStatisticsAreExact() {
    g_currentTest = "warm-up ordered statistics are exact";
    fleetapex::Profiler p;
    p.setHistorySize(120);

    // Every single insertion from an empty window to the first full window.
    for (size_t n = 1; n <= 120; ++n) {
        p.recordFrameInterval(static_cast<double>(n));

        const auto& c = p.getSnapshot().current;
        CHECK(p.getSampleCount() == n);
        CHECK_NEAR(c.medianFrameTimeMs, ascendingMedian(n), kTol);
        CHECK_NEAR(c.p99FrameTimeMs, ascendingP99(n), kTol);
        CHECK_NEAR(c.worstFrameTimeMs, static_cast<double>(n), kTol);

        // While growing, the published statistics describe the current window.
        CHECK(c.orderedStatisticsFresh);
        CHECK(c.orderedStatisticsSamples == n);
        CHECK(c.samplesSinceOrderedRecompute == 0);
    }

    // The first full window is exact, not the previous window's leftovers.
    const auto& c = p.getSnapshot().current;
    CHECK(c.orderedStatisticsSamples == 120);
    CHECK_NEAR(c.worstFrameTimeMs, 120.0, kTol);
}

// ---------------------------------------------------------------------------
// 14b. Three-sample median regression (defect: 20 reported as 15)
// ---------------------------------------------------------------------------
void test_threeSampleMedianRegression() {
    g_currentTest = "three-sample median regression";
    fleetapex::Profiler p;
    p.setHistorySize(120);

    p.recordFrameInterval(10.0);
    {
        const auto& c = p.getSnapshot().current;
        CHECK(p.getSampleCount() == 1);
        CHECK_NEAR(c.medianFrameTimeMs, 10.0, kTol);
        CHECK_NEAR(c.p99FrameTimeMs, 10.0, kTol);
        CHECK_NEAR(c.worstFrameTimeMs, 10.0, kTol);
    }

    p.recordFrameInterval(20.0);
    {
        const auto& c = p.getSnapshot().current;
        CHECK(p.getSampleCount() == 2);
        CHECK_NEAR(c.medianFrameTimeMs, 15.0, kTol);   // mean of both middles
        CHECK_NEAR(c.p99FrameTimeMs, 20.0, kTol);
        CHECK_NEAR(c.worstFrameTimeMs, 20.0, kTol);
    }

    p.recordFrameInterval(900.0);
    {
        const auto& c = p.getSnapshot().current;
        CHECK(p.getSampleCount() == 3);
        // Sorted {10, 20, 900}: odd count, true middle element.
        CHECK_NEAR(c.medianFrameTimeMs, 20.0, kTol);
        CHECK_NEAR(c.p99FrameTimeMs, 900.0, kTol);
        CHECK_NEAR(c.worstFrameTimeMs, 900.0, kTol);
        CHECK(c.orderedStatisticsFresh);
    }
}

// ---------------------------------------------------------------------------
// 14c. Odd / even window parity
// ---------------------------------------------------------------------------
void test_orderedStatisticsParity() {
    g_currentTest = "ordered statistics parity";

    const size_t counts[] = {1, 2, 3, 5, 6, 30, 60};
    for (size_t count : counts) {
        fleetapex::Profiler p;
        p.setHistorySize(120);
        for (size_t i = 1; i <= count; ++i) {
            p.recordFrameInterval(static_cast<double>(i));
        }
        const auto& c = p.getSnapshot().current;
        CHECK(p.getSampleCount() == count);
        CHECK_NEAR(c.medianFrameTimeMs, ascendingMedian(count), kTol);
        CHECK_NEAR(c.worstFrameTimeMs, static_cast<double>(count), kTol);
    }
}

// ---------------------------------------------------------------------------
// 14d. A hitch during warm-up is visible immediately
// ---------------------------------------------------------------------------
void test_hitchVisibleDuringWarmUp() {
    g_currentTest = "hitch visible during warm-up";
    fleetapex::Profiler p;
    p.setHistorySize(120);

    const double frames[] = {16.7, 16.6, 16.8, 16.7, 16.7, 900.0, 16.7, 16.7};
    for (size_t i = 0; i < 8; ++i) {
        p.recordFrameInterval(frames[i]);
        const auto& c = p.getSnapshot().current;
        if (i + 1 < 6) {
            // Before the hitch nothing may report it.
            CHECK(c.worstFrameTimeMs < 20.0);
        } else {
            // From the hitch onward it can never be hidden by a cached value.
            CHECK_NEAR(c.worstFrameTimeMs, 900.0, kTol);
            // Nearest-rank P99 of 6..8 samples selects the top sample.
            CHECK_NEAR(c.p99FrameTimeMs, 900.0, kTol);
            CHECK_NEAR(c.medianFrameTimeMs, 16.7, kTol);
            CHECK(c.orderedStatisticsFresh);
        }
    }
}

// ---------------------------------------------------------------------------
// 14e. Capacity transition, eviction and the steady-state cadence
// ---------------------------------------------------------------------------
void test_capacityTransitionAndCadence() {
    g_currentTest = "capacity transition and cadence";
    fleetapex::Profiler p;
    p.setHistorySize(4);

    // Growth: every insertion is exact.
    for (size_t n = 1; n <= 4; ++n) {
        p.recordFrameInterval(static_cast<double>(n));
        const auto& c = p.getSnapshot().current;
        CHECK(p.getSampleCount() == n);
        CHECK_NEAR(c.medianFrameTimeMs, ascendingMedian(n), kTol);
        CHECK_NEAR(c.worstFrameTimeMs, static_cast<double>(n), kTol);
        CHECK(c.orderedStatisticsFresh);
    }

    // Full window: each further sample evicts the oldest, and the ordered
    // statistics refresh exactly once per capped cadence (min(30, 4) = 4).
    for (size_t i = 5; i <= 7; ++i) {
        p.recordFrameInterval(static_cast<double>(i));
        const auto& c = p.getSnapshot().current;
        CHECK(p.getSampleCount() == 4);
        CHECK(p.getSnapshot().frameHistory.front() == static_cast<double>(i - 3));
        CHECK(!c.orderedStatisticsFresh);
        CHECK(c.samplesSinceOrderedRecompute == i - 4);
        // Still describes the {1,2,3,4} window computed at the capacity change.
        CHECK_NEAR(c.medianFrameTimeMs, 2.5, kTol);
        CHECK_NEAR(c.worstFrameTimeMs, 4.0, kTol);
    }

    // Fourth sample after the recompute: cadence fires, eviction is accounted
    // for. Window is {5,6,7,8}.
    p.recordFrameInterval(8.0);
    {
        const auto& c = p.getSnapshot().current;
        CHECK(p.getSampleCount() == 4);
        CHECK_NEAR(c.medianFrameTimeMs, 6.5, kTol);
        CHECK_NEAR(c.worstFrameTimeMs, 8.0, kTol);
        CHECK(c.orderedStatisticsFresh);
        CHECK(c.orderedStatisticsSamples == 4);
        CHECK(c.samplesSinceOrderedRecompute == 0);
    }

    // Capacity enforcement is untouched by the freshness plumbing.
    for (int i = 0; i < 100; ++i) p.recordFrameInterval(9.0);
    CHECK(p.getSampleCount() == 4);
    CHECK(p.getSnapshot().frameHistory.size() == 4);
}

// ---------------------------------------------------------------------------
// 14f. Reset clears ordered statistics, freshness and the cadence counter
// ---------------------------------------------------------------------------
void test_resetClearsOrderedStatistics() {
    g_currentTest = "reset clears ordered statistics";
    fleetapex::Profiler p;
    p.setHistorySize(120);

    for (int i = 0; i < 50; ++i) p.recordFrameInterval(static_cast<double>(i + 1));
    CHECK(p.getSnapshot().current.orderedStatisticsSamples == 50);

    p.reset();
    {
        const auto& c = p.getSnapshot().current;
        CHECK(p.getSampleCount() == 0);
        CHECK(p.getSnapshot().frameHistory.empty());
        CHECK_NEAR(c.medianFrameTimeMs, 0.0, 0.0);
        CHECK_NEAR(c.p99FrameTimeMs, 0.0, 0.0);
        CHECK_NEAR(c.worstFrameTimeMs, 0.0, 0.0);
        CHECK(!c.orderedStatisticsFresh);
        CHECK(c.orderedStatisticsSamples == 0);
        CHECK(c.samplesSinceOrderedRecompute == 0);
    }

    // No cached value from the previous session can leak into the new one, and
    // warm-up behaviour after a reset is exact from the first sample.
    for (size_t n = 1; n <= 10; ++n) {
        p.recordFrameInterval(static_cast<double>(n));
        const auto& c = p.getSnapshot().current;
        CHECK_NEAR(c.medianFrameTimeMs, ascendingMedian(n), kTol);
        CHECK_NEAR(c.worstFrameTimeMs, static_cast<double>(n), kTol);
        CHECK(c.orderedStatisticsFresh);
    }

    // Invalid observations change no ordered-statistics state.
    const size_t before = p.getSampleCount();
    const double medianBefore = p.getSnapshot().current.medianFrameTimeMs;
    p.recordFrameInterval(std::numeric_limits<double>::quiet_NaN());
    p.recordFrameInterval(-1.0);
    p.recordFrameInterval(5000.1);
    CHECK(p.getSampleCount() == before);
    CHECK_NEAR(p.getSnapshot().current.medianFrameTimeMs, medianBefore, 0.0);
    CHECK(p.getSnapshot().current.samplesSinceOrderedRecompute == 0);
}

// ---------------------------------------------------------------------------
// 15. Duplicate recorder prevention
// ---------------------------------------------------------------------------
void test_duplicateRecorderPrevention() {
    g_currentTest = "duplicate recorder prevention";

    // A: intervals measured externally, committed through recordFrameInterval.
    fleetapex::Profiler external;
    for (int i = 0; i < 40; ++i) external.recordFrameInterval(16.5);

    // B: the same intervals derived from an injected clock by the authoritative
    // producer. Both funnel through one sink, so statistics must be identical.
    FakeClock clock;
    fleetapex::Profiler observed;
    observed.setFrameClock(&clock);
    observed.onFrameObserved();
    for (int i = 0; i < 40; ++i) {
        clock.advanceMs(16.5);
        observed.onFrameObserved();
    }

    CHECK(external.getSampleCount() == observed.getSampleCount());
    CHECK_NEAR(external.getSnapshot().current.averageFrameTimeMs,
               observed.getSnapshot().current.averageFrameTimeMs, kTol);
    CHECK_NEAR(external.getSnapshot().current.fps,
               observed.getSnapshot().current.fps, kLooseTol);
    CHECK_NEAR(external.getSnapshot().current.medianFrameTimeMs,
               observed.getSnapshot().current.medianFrameTimeMs, kTol);

    // beginFrame()/endFrame() measure CPU callback duration ONLY. They must not
    // be able to add frame-interval samples or create competing statistics.
    fleetapex::Profiler durationOnly;
    durationOnly.setFrameClock(&clock);
    durationOnly.beginFrame();
    clock.advanceMs(5.0);
    durationOnly.endFrame();

    CHECK(durationOnly.getSampleCount() == 0);
    CHECK(durationOnly.getSnapshot().frameHistory.empty());
    CHECK(!durationOnly.hasValidData());
    CHECK(durationOnly.getSnapshot().current.cpuTimeValid);
    CHECK_NEAR(durationOnly.getSnapshot().current.cpuTimeMs, 5.0, kTol);
    CHECK_NEAR(durationOnly.getSnapshot().current.frameTimeMs, 0.0, 0.0);
    CHECK(!durationOnly.getSnapshot().current.fpsValid);

    // endFrame() without a matching beginFrame() is a no-op.
    fleetapex::Profiler orphan;
    orphan.setFrameClock(&clock);
    clock.advanceMs(9.0);
    orphan.endFrame();
    CHECK(!orphan.getSnapshot().current.cpuTimeValid);
    CHECK(orphan.getSampleCount() == 0);

    // The two metrics stay separate in the metrics map as well.
    auto map = durationOnly.getMetricsMap();
    CHECK_NEAR(map["frame_time_ms"], 0.0, 0.0);
    CHECK_NEAR(map["cpu_time_ms"], 5.0, kTol);
}

// ---------------------------------------------------------------------------
// 16. Session boundary resets the timestamp baseline
// ---------------------------------------------------------------------------
void test_resetClearsBaseline() {
    g_currentTest = "reset clears baseline";
    FakeClock clock;
    fleetapex::Profiler p;
    p.setFrameClock(&clock);

    p.onFrameObserved();
    clock.advanceMs(16.0);
    p.onFrameObserved();
    CHECK(p.getSampleCount() == 1);

    p.resetFrameStatistics();
    CHECK(p.getSampleCount() == 0);
    CHECK(p.getSnapshot().frameHistory.empty());
    CHECK(!p.hasValidData());
    CHECK(!p.getSnapshot().current.fpsValid);
    CHECK_NEAR(p.getSnapshot().current.averageFrameTimeMs, 0.0, 0.0);

    // A long gap across the boundary must not be recorded as one huge frame.
    clock.advanceMs(2500.0);
    CHECK_NEAR(p.onFrameObserved(), 0.0, 0.0);
    CHECK(p.getSampleCount() == 0);

    // The next real frame is measured from the new baseline.
    clock.advanceMs(16.0);
    CHECK_NEAR(p.onFrameObserved(), 16.0, kTol);
    CHECK(p.getSampleCount() == 1);
    // The injected clock survives the reset.
    CHECK(&p.frameClock() == static_cast<const fleetapex::FrameClock*>(&clock));
}

// ---------------------------------------------------------------------------
// 17. Disabled profiling records nothing
// ---------------------------------------------------------------------------
void test_disabledProfiling() {
    g_currentTest = "disabled profiling";
    FakeClock clock;
    fleetapex::Profiler p;
    p.setFrameClock(&clock);

    p.setProfilingEnabled(false);
    p.onFrameObserved();
    clock.advanceMs(16.0);
    CHECK_NEAR(p.onFrameObserved(), 0.0, 0.0);
    p.recordFrameInterval(16.0);
    CHECK(p.getSampleCount() == 0);
    CHECK(p.getSnapshot().frameHistory.empty());

    // While profiling was disabled no timestamp was sampled, so re-enabling
    // makes the next observation the new baseline rather than reporting the
    // disabled interval as a frame interval.
    p.setProfilingEnabled(true);
    clock.advanceMs(16.0);
    CHECK_NEAR(p.onFrameObserved(), 0.0, 0.0);
    clock.advanceMs(16.0);
    CHECK_NEAR(p.onFrameObserved(), 16.0, kTol);
    CHECK(p.getSampleCount() == 1);
}

// ---------------------------------------------------------------------------
// 22. Retained-window provenance: the spike index follows eviction
// ---------------------------------------------------------------------------
void test_spikeIndexFollowsWindow() {
    g_currentTest = "spike index follows the window";

    // Capacity 4, then one sample past capacity: the window becomes
    // [10, 50, 10, 10]. The spike is at index 1.
    fleetapex::Profiler p;
    p.setHistorySize(4);
    p.setSpikeThreshold(20.0);
    for (double v : {10.0, 10.0, 50.0, 10.0, 10.0}) p.recordFrameInterval(v);

    const auto& snap = p.getSnapshot();
    CHECK(snap.frameHistory.size() == 4);
    CHECK(snap.current.spikeCount == 1);
    // An unshifted index (2) would point at an ordinary 10 ms frame.
    CHECK(snap.recentSpikeIndex == 1);
    CHECK_NEAR(snap.frameHistory[static_cast<size_t>(snap.recentSpikeIndex)], 50.0, kTol);

    // A window with no spike has no recorded index at all.
    fleetapex::Profiler q;
    q.setHistorySize(3);
    q.setSpikeThreshold(20.0);
    q.recordFrameInterval(50.0);
    for (int i = 0; i < 3; ++i) q.recordFrameInterval(10.0);
    CHECK(q.getSnapshot().current.spikeCount == 0);
    CHECK(q.getSnapshot().recentSpikeIndex == -1);

    // Re-thresholding reclassifies the recorded index: no spike stays a spike
    // only because the threshold used to classify it.
    fleetapex::Profiler r;
    r.setHistorySize(8);
    r.setSpikeThreshold(20.0);
    for (int i = 0; i < 8; ++i) r.recordFrameInterval(10.0);
    r.recordFrameInterval(50.0);
    CHECK(r.getSnapshot().recentSpikeIndex ==
          static_cast<int>(r.getSampleCount()) - 1);
    r.setSpikeThreshold(100.0);
    CHECK(r.getSnapshot().recentSpikeIndex == -1);
    CHECK(r.getSnapshot().current.spikeCount == 0);
}

// ---------------------------------------------------------------------------
// 23. Resizing the window republishes statistics for the retained samples
// ---------------------------------------------------------------------------
void test_historyResizeRepublishesStatistics() {
    g_currentTest = "history resize republishes statistics";

    fleetapex::Profiler p;
    p.setHistorySize(200);
    for (int i = 1; i <= 10; ++i) p.recordFrameInterval(static_cast<double>(i));

    p.setHistorySize(3);
    CHECK(p.getSampleCount() == 3);
    // Retained window is [8, 9, 10]: mean 9, population variance 2/3.
    CHECK_NEAR(p.getSnapshot().current.averageFrameTimeMs, 9.0, kTol);
    CHECK_NEAR(p.getSnapshot().current.frameTimeVariance, 2.0 / 3.0, kTol);
    CHECK_NEAR(p.getSnapshot().current.worstFrameTimeMs, 10.0, kTol);
    CHECK(p.getSnapshot().current.orderedStatisticsFresh);
    CHECK(p.getSnapshot().current.orderedStatisticsSamples == 3);
    CHECK(p.getSnapshot().current.samplesSinceOrderedRecompute == 0);

    // The spike count describes the trimmed window, not the 5 spikes that
    // were dropped with it.
    fleetapex::Profiler q;
    q.setHistorySize(10);
    q.setSpikeThreshold(20.0);
    for (int i = 0; i < 10; ++i) q.recordFrameInterval(i < 5 ? 50.0 : 10.0);
    CHECK(q.getSnapshot().current.spikeCount == 5);
    q.setHistorySize(3);
    CHECK(q.getSnapshot().current.spikeCount == 0);
    CHECK(q.getSnapshot().recentSpikeIndex == -1);
}

} // namespace

// ---------------------------------------------------------------------------
// A non-finite spike threshold is rejected, not stored
// ---------------------------------------------------------------------------
void test_spikeThresholdRejectsNonFinite() {
    g_currentTest = "non-finite spike threshold";
    fleetapex::Profiler p;
    CHECK(p.getSpikeThreshold() > 0.0);

    p.recordFrameInterval(16.0);
    p.recordFrameInterval(40.0);
    CHECK(p.getSnapshot().current.spikeCount == 1);

    // NaN compares false against every sample, so storing it would classify no
    // frame as a spike for the rest of the session. Both invalid values are
    // rejected and the threshold that classified the window is kept.
    p.setSpikeThreshold(std::nan(""));
    CHECK(p.getSpikeThreshold() > 0.0);
    CHECK(p.getSnapshot().current.spikeCount == 1);

    p.setSpikeThreshold(std::numeric_limits<double>::infinity());
    CHECK(p.getSpikeThreshold() > 0.0);

    p.setSpikeThreshold(-std::numeric_limits<double>::infinity());
    CHECK(p.getSpikeThreshold() > 0.0);

    // The retained window is still classified against the real threshold.
    p.recordFrameInterval(50.0);
    CHECK(p.getSnapshot().current.spikeCount == 2);
}

int main() {
    std::printf("FLEET APEX profiler tests\n");

    test_firstTimestampIsBaseline();
    test_twoConsecutiveObservations();
    test_constant60Fps();
    test_constant120Fps();
    test_variableIntervals();
    test_invalidAndZeroIntervals();
    test_historyCapacity();
    test_sampleCountAccuracy();
    test_averageFrameInterval();
    test_fpsCalculation();
    test_orderedStatistics();
    test_snapshotSynchronisation();
    test_recomputeCadence();
    test_warmUpOrderedStatisticsAreExact();
    test_threeSampleMedianRegression();
    test_orderedStatisticsParity();
    test_hitchVisibleDuringWarmUp();
    test_spikeIndexFollowsWindow();
    test_historyResizeRepublishesStatistics();
    test_capacityTransitionAndCadence();
    test_resetClearsOrderedStatistics();
    test_duplicateRecorderPrevention();
    test_resetClearsBaseline();
    test_disabledProfiling();
    test_spikeThresholdRejectsNonFinite();

    std::printf("checks: %d, failures: %d\n", g_checks, g_failures);
    if (g_failures != 0) {
        std::printf("RESULT: FAILED\n");
        return 1;
    }
    std::printf("RESULT: PASSED\n");
    return 0;
}
