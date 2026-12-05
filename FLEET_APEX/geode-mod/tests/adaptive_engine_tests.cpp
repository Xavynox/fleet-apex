/**
 * FLEET APEX v0.4 - AdaptiveEngine passive-analysis tests
 *
 * Exercises the REAL production implementation against the REAL profiler and
 * analyzer. The engine must never act on missing data, never fabricate CPU/GPU
 * evidence and never optimize.
 *
 * Build and run (from FLEET_APEX/geode-mod):
 *
 *   g++ -std=c++17 -Wall -Wextra -Werror -Iinclude -Iinclude/Engine \
 *       src/Engine/Profiler.cpp src/Engine/LevelAnalyzer.cpp \
 *       src/Engine/BottleneckClassifier.cpp src/Engine/CPULiberationEngine.cpp \
 *       src/Engine/GPUAssistEngine.cpp src/Engine/AdaptiveEngine.cpp \
 *       tests/adaptive_engine_tests.cpp -o adaptive_tests && ./adaptive_tests
 */

#include "AdaptiveEngine.h"
#include "BottleneckClassifier.h"
#include "LevelAnalyzer.h"
#include "Profiler.h"

#include <chrono>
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

using fleetapex::AdaptiveEngine;
using fleetapex::BottleneckClassifier;
using fleetapex::LevelAnalyzer;
using fleetapex::Profiler;

using State = BottleneckClassifier::BottleneckState;

void feed(Profiler& p, int count, double ms) {
    for (int i = 0; i < count; ++i) p.recordFrameInterval(ms);
}

void buildLevel(LevelAnalyzer& a, int objects, const char* name) {
    a.beginLevelScan(name, 77);
    for (int i = 0; i < objects; ++i) {
        a.addObject(i, i * 100, 0, 1);
    }
    a.endLevelScan();
}

// ---------------------------------------------------------------------------
// 1. No data at all
// ---------------------------------------------------------------------------
void test_noData() {
    g_currentTest = "no data";
    Profiler p;
    LevelAnalyzer a;
    AdaptiveEngine e(p, a);

    const auto& r = e.analyze();
    CHECK(!r.hasFrameData);
    CHECK(!r.hasFps);
    CHECK(!r.hasAverageFrameTime);
    CHECK(r.sampleCount == 0);
    CHECK(!r.sufficientSamples);
    CHECK(r.bottleneck == State::INSUFFICIENT_DATA);
    CHECK(!r.classificationValid);
    CHECK(r.frameTimeCondition == "unavailable");
    CHECK(!r.structuralAvailable);
    CHECK(!r.cpuCallbackMeasured);
    CHECK(!r.gpuTimeAvailable);
    CHECK(!r.shouldOptimize);
    CHECK(!r.activeSession);          // generation 0 => no session
    CHECK(!r.diagnostic.empty());
    CHECK(!e.isOptimized());
    CHECK(!e.hasEnoughData());
}

// ---------------------------------------------------------------------------
// 2. Session started but still no measurements
// ---------------------------------------------------------------------------
void test_sessionWithoutMeasurements() {
    g_currentTest = "session without measurements";
    Profiler p;
    LevelAnalyzer a;
    AdaptiveEngine e(p, a);
    e.beginSession(4);

    const auto& r = e.analyze();
    CHECK(r.activeSession);
    CHECK(r.sessionGeneration == 4);
    CHECK(!r.hasFrameData);
    CHECK(r.bottleneck == State::INSUFFICIENT_DATA);
    CHECK(!r.classificationValid);
    // A missing measurement is not a healthy reading.
    CHECK(r.frameTimeCondition != "stable");
}

// ---------------------------------------------------------------------------
// 3. Valid measurements produce a real classification
// ---------------------------------------------------------------------------
void test_validMeasurements() {
    g_currentTest = "valid measurements";
    Profiler p;
    LevelAnalyzer a;
    AdaptiveEngine e(p, a);
    e.beginSession(1);
    feed(p, 10, 16.0);

    const auto& r = e.analyze();
    CHECK(r.hasFrameData);
    CHECK(r.sampleCount == 10);
    CHECK(r.hasFps);
    CHECK(r.hasAverageFrameTime);
    CHECK(r.sufficientSamples);
    CHECK(r.classificationValid);
    CHECK(r.bottleneck == State::STABLE);
    CHECK(r.bottleneckName == "stable");
    CHECK(r.frameTimeCondition == "stable");
    CHECK(r.hasEnoughData);
}

// ---------------------------------------------------------------------------
// 4/6. Structure is reported distinctly from measured time
// ---------------------------------------------------------------------------
void test_structureIsSeparate() {
    g_currentTest = "structure separate from time";
    Profiler p;
    LevelAnalyzer a;
    AdaptiveEngine e(p, a);
    e.beginSession(1);
    buildLevel(a, 5, "Structured");
    feed(p, 10, 16.0);

    const auto& r = e.analyze();
    CHECK(r.structuralAvailable);
    CHECK(r.totalObjects == 5);
    CHECK(r.staticObjects == 0);
    CHECK(r.dynamicObjects == 5);
    CHECK(r.regionCount >= 1);
    CHECK(r.estimatedStructuralCost > 0.0);
    CHECK(!r.structuralHint.empty());
    CHECK(!r.structuralRegionsTruncated);

    // Structural hint and measured classification are different values that
    // must never be presented as each other.
    CHECK(r.bottleneck == State::STABLE);
    CHECK(r.structuralHint != r.bottleneckName);
    CHECK(!r.gpuTimeAvailable);
}

// ---------------------------------------------------------------------------
// 5. No CPU/GPU instrumentation must not become a verdict
// ---------------------------------------------------------------------------
void test_noCpuGpuInstrumentation() {
    g_currentTest = "no CPU/GPU instrumentation";
    Profiler p;
    LevelAnalyzer a;
    AdaptiveEngine e(p, a);
    e.beginSession(1);
    buildLevel(a, 300, "Heavy");
    feed(p, 10, 40.0);   // far over target

    const auto& r = e.analyze();
    CHECK(!r.cpuCallbackMeasured);
    CHECK(!r.gpuTimeAvailable);
    CHECK(r.bottleneck != State::CPU_BOUND);
    CHECK(r.bottleneck != State::GPU_BOUND);
    CHECK(r.bottleneck != State::MEMORY_BOUND);
    // The slowdown is real; its source is not known.
    CHECK(r.bottleneck == State::FRAME_TIME_UNSTABLE);
    CHECK(r.classificationValid);
}

// ---------------------------------------------------------------------------
// 7. Bounded analysis cadence
// ---------------------------------------------------------------------------
void test_boundedCadence() {
    g_currentTest = "bounded cadence";
    Profiler p;
    LevelAnalyzer a;
    AdaptiveEngine e(p, a);
    e.beginSession(1);
    buildLevel(a, 3, "Throttle");
    feed(p, 10, 16.0);

    CHECK(e.analyze().totalObjects == 3);

    // Structural data changes without any new frame sample. A throttled update
    // must not re-run the analysis, so the retained result stays as published.
    a.addObject(999, 50000, 0, 1);
    CHECK(a.getProfile().totalObjectCount == 4);

    e.update();
    CHECK(e.getAnalysis().totalObjects == 3);

    // Forcing the analysis observes the new data.
    CHECK(e.analyze().totalObjects == 4);
}

// ---------------------------------------------------------------------------
// 7b. A saturated frame window must not stall the analysis cadence
// ---------------------------------------------------------------------------
void test_updateAfterWindowSaturates() {
    g_currentTest = "update after window saturation";
    Profiler p;
    LevelAnalyzer a;
    AdaptiveEngine e(p, a);
    e.beginSession(1);
    buildLevel(a, 3, "Saturated");

    // Fill the retained window (capacity 120) and analyse the full window.
    feed(p, 200, 16.0);
    CHECK(p.getSnapshot().frameSamples == p.getHistorySize());
    CHECK(p.getSnapshot().acceptedSamples == 200);
    CHECK(e.analyze().totalObjects == 3);

    // Samples keep arriving while the window size stays at capacity, so the
    // size alone cannot say that a new sample arrived. Before, the cadence
    // compared the saturated size against the previous size and never fired
    // again, freezing the analysis for the rest of the session.
    a.addObject(500, 0, 0, 1);
    feed(p, e.diagnosticsAnalysisCadence(), 16.0);
    CHECK(p.getSnapshot().frameSamples == p.getHistorySize());
    CHECK(p.getSnapshot().acceptedSamples > 200);

    e.update();
    CHECK(e.getAnalysis().totalObjects == 4);
}

// ---------------------------------------------------------------------------
// 8. Session end invalidates every result
// ---------------------------------------------------------------------------
void test_sessionEnd() {
    g_currentTest = "session end";
    Profiler p;
    LevelAnalyzer a;
    AdaptiveEngine e(p, a);
    e.beginSession(9);
    buildLevel(a, 4, "Ending");
    feed(p, 10, 16.0);
    CHECK(e.analyze().classificationValid);

    e.endSession();
    CHECK(!e.hasAnalysis());
    const auto& r = e.getAnalysis();
    CHECK(!r.activeSession);
    CHECK(!r.hasFrameData);
    CHECK(!r.structuralAvailable);
    CHECK(r.bottleneck == State::UNKNOWN);
    CHECK(!r.classificationValid);
    CHECK(!r.shouldOptimize);
}

// ---------------------------------------------------------------------------
// 9. New session does not inherit the previous analysis
// ---------------------------------------------------------------------------
void test_newSessionIsIndependent() {
    g_currentTest = "new session independent";
    Profiler p;
    LevelAnalyzer a;
    AdaptiveEngine e(p, a);
    e.beginSession(9);
    buildLevel(a, 4, "First");
    feed(p, 10, 16.0);
    e.analyze();

    e.beginSession(10);
    CHECK(!e.hasAnalysis());
    CHECK(e.getAnalysisGeneration() == 10);

    p.resetFrameStatistics();
    a.beginLevelScan("Second", 78);
    a.addObject(0, 0, 0, 1);
    a.endLevelScan();
    feed(p, 10, 16.0);

    const auto& r = e.analyze();
    CHECK(r.sessionGeneration == 10);
    CHECK(r.activeSession);
    CHECK(r.totalObjects == 1);
}

// ---------------------------------------------------------------------------
// 10. Observation-only contract, including the legacy Report path
// ---------------------------------------------------------------------------
void test_observationOnly() {
    g_currentTest = "observation only";
    Profiler p;
    LevelAnalyzer a;
    AdaptiveEngine e(p, a);
    e.beginSession(1);
    buildLevel(a, 3, "Observe");
    feed(p, 10, 16.0);
    e.analyze();

    CHECK(!e.isOptimized());
    CHECK(e.getPendingDecisions().empty());

    const auto rep = e.getReport();
    CHECK(!rep.bottleneck.empty());
    CHECK(!rep.shouldOptimize);
    CHECK(!rep.gpuTimeAvailable);
    CHECK(!rep.memoryAvailable);
    CHECK(rep.hasSufficientData);
    CHECK(!rep.status.empty());
    CHECK(!rep.dataAvailability.empty());
}

// ---------------------------------------------------------------------------
// 10b. The legacy Report states the classifier's confidence, not a default
// ---------------------------------------------------------------------------
void test_reportConfidenceMatchesClassification() {
    g_currentTest = "report confidence matches classification";
    Profiler p;
    LevelAnalyzer a;
    AdaptiveEngine e(p, a);
    e.beginSession(1);
    buildLevel(a, 1, "Confidence");

    // Marginally over the target but a high-variance window: the classifier
    // reports a LOW-confidence FRAME_TIME_UNSTABLE result.
    const double intervals[] = {4.0, 36.0, 20.0, 20.0, 20.0};
    for (double ms : intervals) p.recordFrameInterval(ms);

    const auto& r = e.analyze();
    CHECK(r.classificationValid);
    CHECK(r.bottleneck == State::FRAME_TIME_UNSTABLE);
    CHECK(r.classificationConfidence > 0.29 && r.classificationConfidence < 0.31);

    // The legacy Report carries that LOW confidence (0.3) instead of a
    // plausible-looking 0.6 for every non-STABLE classification.
    const auto rep = e.getReport();
    CHECK(rep.confidence > 0.29 && rep.confidence < 0.31);
}

// ---------------------------------------------------------------------------
// 11. update() before any data must not fabricate a result
// ---------------------------------------------------------------------------
void test_updateWithoutData() {
    g_currentTest = "update without data";
    Profiler p;
    LevelAnalyzer a;
    AdaptiveEngine e(p, a);

    e.update();
    CHECK(e.hasAnalysis());        // an explicit "insufficient data" result
    CHECK(!e.getAnalysis().classificationValid);
    CHECK(e.getAnalysis().bottleneck == State::INSUFFICIENT_DATA);
}

} // namespace

int main() {
    std::printf("FLEET APEX AdaptiveEngine tests\n");

    test_noData();
    test_sessionWithoutMeasurements();
    test_validMeasurements();
    test_structureIsSeparate();
    test_noCpuGpuInstrumentation();
    test_boundedCadence();
    test_updateAfterWindowSaturates();
    test_sessionEnd();
    test_newSessionIsIndependent();
    test_observationOnly();
    test_reportConfidenceMatchesClassification();
    test_updateWithoutData();

    std::printf("checks: %d, failures: %d\n", g_checks, g_failures);
    if (g_failures != 0) {
        std::printf("RESULT: FAILED\n");
        return 1;
    }
    std::printf("RESULT: PASSED\n");
    return 0;
}
