/**
 * FLEET APEX v0.7.6 - Benchmark recorder tests
 *
 * These compile and run the REAL production recorder (src/Engine/
 * BenchmarkRecorder.cpp) against synthetic frame intervals. No device, no GPU,
 * no real clock and no file I/O is involved.
 *
 * Scope: statistics correctness, bounded storage, overflow honesty, incident
 * capture, export metadata and the disabled-by-default contract. Synthetic host
 * results are NOT device benchmark results and are never presented as such.
 *
 * Build and run (from FLEET_APEX/geode-mod):
 *
 *   g++ -std=c++17 -Wall -Wextra -Werror -Iinclude -Iinclude/Engine \
 *       src/Engine/BenchmarkRecorder.cpp tests/benchmark_recorder_tests.cpp \
 *       -o /tmp/benchmark_recorder_tests
 *   /tmp/benchmark_recorder_tests
 */

#include "BenchmarkRecorder.h"

#include <cmath>
#include <cstdio>
#include <limits>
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
    } while (false)

#define REQUIRE(cond)                                                        \
    do {                                                                     \
        ++g_checks;                                                          \
        if (!(cond)) {                                                       \
            fail(__FILE__, __LINE__, "required: " #cond);                     \
            return;                                                          \
        }                                                                    \
    } while (false)

#define CHECK_NEAR(actual, expected, tol)                                    \
    do {                                                                     \
        ++g_checks;                                                          \
        const double a_ = (actual);                                          \
        const double e_ = (expected);                                        \
        if (!(std::fabs(a_ - e_) <= (tol))) {                                 \
            char buffer_[160];                                               \
            std::snprintf(buffer_, sizeof(buffer_),                          \
                          "%s = %.6f, expected %.6f +/- %.6f", #actual, a_, e_, \
                          static_cast<double>(tol));                          \
            fail(__FILE__, __LINE__, buffer_);                                \
        }                                                                     \
    } while (false)

using fleetapex::BenchmarkRecorder;
using fleetapex::FrameSampleDetails;

BenchmarkRecorder::Config makeConfig(double targetFps = 60.0, double hitchMs = 50.0) {
    BenchmarkRecorder::Config config;
    config.label = "unit-test";
    config.commitSha = "0123456789abcdef0123456789abcdef01234567";
    config.packageSha256 = "feedface";
    config.device = "Samsung Galaxy M12";
    config.os = "Android 13";
    config.gameVersion = "2.2081";
    config.geodeVersion = "5.11.1";
    config.conditions = "dashboard closed, 60 Hz, charger disconnected";
    config.targetFps = targetFps;
    config.hitchThresholdMs = hitchMs;
    return config;
}

void recordAll(BenchmarkRecorder& recorder, const std::vector<double>& intervals) {
    for (const double ms : intervals) recorder.addFrame(ms);
}

// ---------------------------------------------------------------------------
// 1 - Disabled by default
// ---------------------------------------------------------------------------

void test_disabledByDefault() {
    g_currentTest = "disabled by default";

    BenchmarkRecorder recorder;
    CHECK(!recorder.isRecording());
    CHECK(!recorder.hasResult());
    CHECK(recorder.frameCount() == 0);
    CHECK(recorder.offeredFrames() == 0);
    CHECK(recorder.incidents().empty());

    // No frame may be recorded before an explicit begin().
    CHECK(!recorder.addFrame(16.0));
    CHECK(recorder.offeredFrames() == 0);
    CHECK(!recorder.stop());

    // Nothing may be exported before a capture has run and stopped.
    CHECK(recorder.toJson().empty());
    CHECK(recorder.toCsv().empty());
    CHECK(recorder.toSummaryText().empty());
    CHECK(!recorder.stats().hasData);
}

// ---------------------------------------------------------------------------
// 2 - Start/stop lifecycle and configuration validation
// ---------------------------------------------------------------------------

void test_lifecycle() {
    g_currentTest = "start/stop lifecycle";

    BenchmarkRecorder recorder;

    BenchmarkRecorder::Config bad = makeConfig();
    bad.targetFps = 0.0;
    CHECK(!recorder.begin(bad));
    bad.targetFps = -60.0;
    CHECK(!recorder.begin(bad));
    bad.targetFps = std::numeric_limits<double>::quiet_NaN();
    CHECK(!recorder.begin(bad));
    bad = makeConfig();
    bad.hitchThresholdMs = 0.0;
    CHECK(!recorder.begin(bad));
    CHECK(!recorder.isRecording());

    REQUIRE(recorder.begin(makeConfig()));
    CHECK(recorder.isRecording());
    CHECK(!recorder.hasResult());
    // A second begin while recording is refused and must not disturb the run.
    CHECK(!recorder.begin(makeConfig(30.0)));
    CHECK(recorder.isRecording());
    CHECK_NEAR(recorder.config().targetFps, 60.0, 1e-9);

    recorder.addFrame(16.0);
    CHECK(recorder.stop());
    CHECK(!recorder.isRecording());
    CHECK(recorder.hasResult());
    CHECK(recorder.frameCount() == 1);
    // A duplicated stop cannot publish twice.
    CHECK(!recorder.stop());
    CHECK(recorder.frameCount() == 1);

    // A fresh begin() starts a new run with its own identity and empty window.
    const std::string firstRun = recorder.runId();
    REQUIRE(recorder.begin(makeConfig()));
    CHECK(recorder.frameCount() == 0);
    CHECK(recorder.offeredFrames() == 0);
    CHECK(recorder.runId() != firstRun);
    CHECK(recorder.isRecording());
}

// ---------------------------------------------------------------------------
// 3 - Frame counts, duration and basic aggregates
// ---------------------------------------------------------------------------

void test_aggregates() {
    g_currentTest = "aggregates";

    BenchmarkRecorder recorder;
    REQUIRE(recorder.begin(makeConfig()));
    recordAll(recorder, {10.0, 20.0, 30.0});
    REQUIRE(recorder.stop());

    const auto& stats = recorder.stats();
    CHECK(stats.hasData);
    CHECK(stats.complete);
    CHECK(!stats.truncated);
    CHECK(stats.frames == 3);
    CHECK(stats.offeredFrames == 3);
    CHECK_NEAR(stats.durationMs, 60.0, 1e-9);
    CHECK_NEAR(stats.averageMs, 20.0, 1e-9);
    CHECK_NEAR(stats.minMs, 10.0, 1e-9);
    CHECK_NEAR(stats.maxMs, 30.0, 1e-9);
    CHECK_NEAR(stats.medianMs, 20.0, 1e-9);
    CHECK_NEAR(stats.averageFps, 50.0, 1e-9);
    CHECK_NEAR(stats.frameBudgetMs, 1000.0 / 60.0, 1e-6);
    // Standard deviation of {10,20,30} about the mean 20 is sqrt(200/3).
    CHECK_NEAR(stats.standardDeviationMs, std::sqrt(200.0 / 3.0), 1e-9);
}

// ---------------------------------------------------------------------------
// 4 - Percentiles (P95, P99, P99.9) and worst frame
// ---------------------------------------------------------------------------

void test_percentiles() {
    g_currentTest = "percentiles";

    BenchmarkRecorder recorder;
    REQUIRE(recorder.begin(makeConfig()));
    for (int i = 1; i <= 100; ++i) recorder.addFrame(static_cast<double>(i));
    REQUIRE(recorder.stop());

    const auto& stats = recorder.stats();
    CHECK(stats.frames == 100);
    CHECK_NEAR(stats.medianMs, 50.0, 1e-9);
    CHECK_NEAR(stats.p90Ms, 90.0, 1e-9);
    CHECK_NEAR(stats.p95Ms, 95.0, 1e-9);
    CHECK_NEAR(stats.p99Ms, 99.0, 1e-9);
    // Nearest rank at 99.9% of 100 samples is the last sample.
    CHECK_NEAR(stats.p999Ms, 100.0, 1e-9);
    CHECK_NEAR(stats.maxMs, 100.0, 1e-9);
    CHECK_NEAR(stats.p999Ms, stats.maxMs, 1e-9);
}

// ---------------------------------------------------------------------------
// 5 - Absolute hitch thresholds, rates and independence
// ---------------------------------------------------------------------------

void test_thresholds() {
    g_currentTest = "absolute thresholds";

    BenchmarkRecorder recorder;
    REQUIRE(recorder.begin(makeConfig(60.0, 1000.0)));   // no incidents here
    recordAll(recorder, {10.0, 40.0, 60.0, 120.0, 300.0});
    REQUIRE(recorder.stop());

    const auto& stats = recorder.stats();
    const auto& t = stats.thresholds;

    // Thresholds are independent: each reports its own population.
    CHECK(t.absolute[0] == 4);   // >= 33.3 : 40, 60, 120, 300
    CHECK(t.absolute[1] == 3);   // >= 50   : 60, 120, 300
    CHECK(t.absolute[2] == 2);   // >= 100  : 120, 300
    CHECK(t.absolute[3] == 1);   // >= 250  : 300

    // Per 1000 frames: count * 1000 / 5.
    CHECK_NEAR(t.per1000Frames[0], 800.0, 1e-9);
    CHECK_NEAR(t.per1000Frames[1], 600.0, 1e-9);
    CHECK_NEAR(t.per1000Frames[2], 400.0, 1e-9);
    CHECK_NEAR(t.per1000Frames[3], 200.0, 1e-9);

    // Per minute, from the recorded duration (530 ms total).
    CHECK_NEAR(t.perMinute[1], 3.0 * 60000.0 / 530.0, 1e-6);
    CHECK_NEAR(t.perMinute[3], 60000.0 / 530.0, 1e-6);

    // A run with no samples cannot claim a rate.
    BenchmarkRecorder empty;
    REQUIRE(empty.begin(makeConfig()));
    REQUIRE(empty.stop());
    CHECK(!empty.stats().hasData);
    CHECK(empty.stats().thresholds.absolute[0] == 0);
    CHECK_NEAR(empty.stats().thresholds.perMinute[0], 0.0, 0.0);
}

// ---------------------------------------------------------------------------
// 6 - Frame-budget-relative thresholds use the configured target
// ---------------------------------------------------------------------------

void test_budgetRelativeThresholds() {
    g_currentTest = "budget-relative thresholds";

    BenchmarkRecorder sixty;
    REQUIRE(sixty.begin(makeConfig(60.0, 1000.0)));
    recordAll(sixty, {10.0, 40.0, 60.0, 120.0, 300.0});
    REQUIRE(sixty.stop());
    // 60 FPS budget is 16.667 ms: 1.5x = 25, 3x = 50, 6x = 100.
    CHECK(sixty.stats().thresholds.budgetRelative[0] == 4);   // 40,60,120,300
    CHECK(sixty.stats().thresholds.budgetRelative[1] == 3);   // 60,120,300
    CHECK(sixty.stats().thresholds.budgetRelative[2] == 2);   // 120,300

    // At 30 FPS the budget doubles, so the same intervals are less exceptional.
    BenchmarkRecorder thirty;
    REQUIRE(thirty.begin(makeConfig(30.0, 1000.0)));
    recordAll(thirty, {10.0, 40.0, 60.0, 120.0, 300.0});
    REQUIRE(thirty.stop());
    // 33.333 ms budget: 1.5x = 50, 3x = 100, 6x = 200.
    CHECK(thirty.stats().thresholds.budgetRelative[0] == 3);   // 60,120,300
    CHECK(thirty.stats().thresholds.budgetRelative[1] == 2);   // 120,300
    CHECK(thirty.stats().thresholds.budgetRelative[2] == 1);   // 300
    CHECK_NEAR(thirty.stats().frameBudgetMs, 1000.0 / 30.0, 1e-9);
}

// ---------------------------------------------------------------------------
// 7 - Empty and short recordings
// ---------------------------------------------------------------------------

void test_emptyAndShort() {
    g_currentTest = "empty and short recordings";

    BenchmarkRecorder recorder;
    REQUIRE(recorder.begin(makeConfig()));
    CHECK(recorder.stop());
    CHECK(!recorder.stats().hasData);
    CHECK(!recorder.stats().complete);
    CHECK(recorder.stats().frames == 0);
    // A stopped empty capture still exports, and says it holds no data.
    CHECK(!recorder.toJson().empty());
    CHECK(recorder.toJson().find("\"frames\": 0") != std::string::npos);
    CHECK(!recorder.toCsv().empty());

    BenchmarkRecorder single;
    REQUIRE(single.begin(makeConfig()));
    single.addFrame(21.5);
    REQUIRE(single.stop());
    CHECK(single.stats().hasData);
    CHECK(single.stats().frames == 1);
    CHECK_NEAR(single.stats().medianMs, 21.5, 1e-9);
    CHECK_NEAR(single.stats().p99Ms, 21.5, 1e-9);
    CHECK_NEAR(single.stats().standardDeviationMs, 0.0, 1e-9);
}

// ---------------------------------------------------------------------------
// 8 - Bounded storage, overflow reporting and invalid samples
// ---------------------------------------------------------------------------

void test_capacityAndOverflow() {
    g_currentTest = "capacity and overflow";

    BenchmarkRecorder recorder;
    REQUIRE(recorder.begin(makeConfig(60.0, 1000.0)));
    REQUIRE(BenchmarkRecorder::kFrameCapacity <= 65536);
    for (size_t i = 0; i < BenchmarkRecorder::kFrameCapacity; ++i) {
        recorder.addFrame(16.0);
    }
    CHECK(recorder.frameCount() == BenchmarkRecorder::kFrameCapacity);
    CHECK(!recorder.truncated());

    // Five further frames exceed the buffer: the capture cannot grow and must
    // report the drop rather than pretending the run was complete.
    for (int i = 0; i < 5; ++i) CHECK(!recorder.addFrame(16.0));
    CHECK(recorder.truncated());
    CHECK(recorder.frameCount() == BenchmarkRecorder::kFrameCapacity);
    CHECK(recorder.offeredFrames() == BenchmarkRecorder::kFrameCapacity + 5);
    REQUIRE(recorder.stop());
    CHECK(recorder.stats().overflowDroppedFrames == 5);
    CHECK(recorder.stats().truncated);
    CHECK(!recorder.stats().complete);
    CHECK(recorder.toJson().find("\"complete\": false") != std::string::npos);
    CHECK(recorder.toJson().find("\"overflow_dropped_frames\": 5") != std::string::npos);

    // Invalid samples are counted, not silently replaced with a placeholder.
    BenchmarkRecorder invalid;
    REQUIRE(invalid.begin(makeConfig()));
    CHECK(!invalid.addFrame(std::numeric_limits<double>::quiet_NaN()));
    CHECK(!invalid.addFrame(std::numeric_limits<double>::infinity()));
    CHECK(!invalid.addFrame(0.0));
    CHECK(!invalid.addFrame(-5.0));
    CHECK(!invalid.addFrame(6000.0));
    CHECK(invalid.addFrame(16.0));
    REQUIRE(invalid.stop());
    CHECK(invalid.stats().frames == 1);
    CHECK(invalid.stats().offeredFrames == 6);
    CHECK(invalid.stats().rejectedInvalidFrames == 5);
    // Rejected samples make the run incomplete rather than invisible.
    CHECK(!invalid.stats().complete);
    CHECK(invalid.toSummaryText().find("rejected: 5") != std::string::npos);
}

// ---------------------------------------------------------------------------
// 9 - Spike incidents: capture, detail preservation and bounded drops
// ---------------------------------------------------------------------------

void test_incidents() {
    g_currentTest = "spike incidents";

    BenchmarkRecorder recorder;
    REQUIRE(recorder.begin(makeConfig(60.0, 50.0)));

    FrameSampleDetails detail;
    detail.cpuCallbackAvailable = true;
    detail.cpuCallbackMs = 4.5;
    detail.objectScanAvailable = true;
    detail.objectScanMs = 0.8;
    detail.rescanAvailable = true;
    detail.rescanCursor = 4096;
    detail.rescanObjects = 48;
    detail.thermalAvailable = true;
    detail.thermal = fleetapex::ThermalState::Fair;
    detail.memoryAvailable = true;
    detail.memoryMb = 812;
    detail.policyAvailable = true;
    detail.policyFlags = 0x04;
    detail.graphRedrawAvailable = true;
    detail.graphRedrew = false;
    detail.sessionGeneration = 7;

    // A fast frame is recorded but is not a hitch, so it creates no incident.
    CHECK(recorder.addFrame(12.0, detail));
    CHECK(recorder.incidents().empty());
    CHECK(recorder.addFrame(60.0, detail));
    CHECK(recorder.addFrame(52.0));            // no details: they stay unavailable
    CHECK(recorder.addFrame(300.0, detail));
    REQUIRE(recorder.stop());

    const auto& stats = recorder.stats();
    CHECK(stats.incidents == 3);               // 60, 52, 300 (threshold 50)
    CHECK(stats.incidentsDropped == 0);
    CHECK(stats.complete);

    const auto& incidents = recorder.incidents();
    REQUIRE(incidents.size() == 3);
    CHECK_NEAR(incidents[0].frameMs, 60.0, 1e-9);
    CHECK(incidents[0].frameIndex == 1);
    CHECK_NEAR(incidents[0].frameBudgetMs, 1000.0 / 60.0, 1e-6);
    CHECK(incidents[0].details.cpuCallbackAvailable);
    CHECK_NEAR(incidents[0].details.cpuCallbackMs, 4.5, 1e-9);
    CHECK(incidents[0].details.rescanCursor == 4096);
    CHECK(incidents[0].details.rescanObjects == 48);
    CHECK(incidents[0].details.thermalAvailable);
    CHECK(incidents[0].details.thermal == fleetapex::ThermalState::Fair);
    CHECK(incidents[0].details.memoryMb == 812);
    CHECK(incidents[0].details.policyFlags == 0x04);
    CHECK(incidents[0].details.graphRedrawAvailable);
    CHECK(!incidents[0].details.graphRedrew);
    CHECK(incidents[0].details.sessionGeneration == 7);

    // A frame recorded without details must not claim any subsystem reading.
    CHECK(!incidents[1].details.cpuCallbackAvailable);
    CHECK(!incidents[1].details.objectScanAvailable);
    CHECK(!incidents[1].details.thermalAvailable);
    CHECK(!incidents[1].details.memoryAvailable);
    CHECK(incidents[1].details.sessionGeneration == 0);
    CHECK_NEAR(incidents[1].frameMs, 52.0, 1e-9);

    // JSON marks missing subsystem values as null, never as zero.
    const std::string json = recorder.toJson();
    CHECK(json.find("\"cpu_callback_ms\": null") != std::string::npos);
    CHECK(json.find("\"thermal\": \"fair\"") != std::string::npos);
    CHECK(json.find("\"thermal\": \"unavailable\"") != std::string::npos);
    CHECK(json.find("\"incidents_captured\": 3") != std::string::npos);

    // The incident ring is bounded and reports what it dropped.
    BenchmarkRecorder many;
    REQUIRE(many.begin(makeConfig(60.0, 1.0)));
    for (size_t i = 0; i < BenchmarkRecorder::kIncidentCapacity + 4; ++i) {
        CHECK(many.addFrame(20.0));
    }
    REQUIRE(many.stop());
    CHECK(many.incidents().size() == BenchmarkRecorder::kIncidentCapacity);
    CHECK(many.stats().incidents == BenchmarkRecorder::kIncidentCapacity);
    CHECK(many.stats().incidentsDropped == 4);
    CHECK(many.stats().truncated);
    CHECK(!many.stats().complete);
}

// ---------------------------------------------------------------------------
// 10 - CPU callback statistics
// ---------------------------------------------------------------------------

void test_cpuCallback() {
    g_currentTest = "cpu callback statistics";

    BenchmarkRecorder recorder;
    REQUIRE(recorder.begin(makeConfig(60.0, 1000.0)));
    for (int i = 1; i <= 100; ++i) {
        FrameSampleDetails detail;
        detail.cpuCallbackAvailable = true;
        detail.cpuCallbackMs = static_cast<double>(i);
        recorder.addFrame(16.0, detail);
    }
    // A frame without a callback measurement must not be counted as zero.
    recorder.addFrame(16.0);
    REQUIRE(recorder.stop());

    const auto& stats = recorder.stats();
    CHECK(stats.hasCpuCallback);
    CHECK(stats.cpuCallbackSamples == 100);
    CHECK_NEAR(stats.averageCpuCallbackMs, 50.5, 1e-9);
    CHECK_NEAR(stats.p95CpuCallbackMs, 95.0, 1e-9);

    BenchmarkRecorder none;
    REQUIRE(none.begin(makeConfig()));
    none.addFrame(16.0);
    REQUIRE(none.stop());
    CHECK(!none.stats().hasCpuCallback);
    CHECK(none.stats().cpuCallbackSamples == 0);
    CHECK(none.toJson().find("\"cpu_callback_ms\": null") != std::string::npos);
}

// ---------------------------------------------------------------------------
// 11 - Recorder overhead is measured, not assumed
// ---------------------------------------------------------------------------

void test_ownOverhead() {
    g_currentTest = "recorder overhead";

    BenchmarkRecorder recorder;
    REQUIRE(recorder.begin(makeConfig(60.0, 1000.0)));
    recorder.recordOwnOverhead(0.001);
    recorder.recordOwnOverhead(0.003);
    recorder.addFrame(16.0);
    REQUIRE(recorder.stop());

    const auto& stats = recorder.stats();
    CHECK(stats.hasOwnOverhead);
    CHECK(stats.ownOverheadSamples == 2);
    CHECK_NEAR(stats.averageOwnOverheadMs, 0.002, 1e-9);
    CHECK_NEAR(stats.maxOwnOverheadMs, 0.003, 1e-9);
    CHECK(recorder.toSummaryText().find("recorder overhead ms") != std::string::npos);

    BenchmarkRecorder unmeasured;
    REQUIRE(unmeasured.begin(makeConfig()));
    unmeasured.addFrame(16.0);
    REQUIRE(unmeasured.stop());
    CHECK(!unmeasured.stats().hasOwnOverhead);
    CHECK(unmeasured.toSummaryText().find("recorder overhead: not measured") !=
          std::string::npos);
}

// ---------------------------------------------------------------------------
// 12 - Export metadata
// ---------------------------------------------------------------------------

void test_exports() {
    g_currentTest = "exports";

    BenchmarkRecorder recorder;
    REQUIRE(recorder.begin(makeConfig()));
    recordAll(recorder, {16.6, 16.7, 16.8});
    REQUIRE(recorder.stop());

    const std::string json = recorder.toJson();
    CHECK(json.find("\"run_id\": \"" + recorder.runId() + "\"") != std::string::npos);
    CHECK(json.find("\"label\": \"unit-test\"") != std::string::npos);
    CHECK(json.find("\"commit\": \"0123456789abcdef0123456789abcdef01234567\"") !=
          std::string::npos);
    CHECK(json.find("\"package_sha256\": \"feedface\"") != std::string::npos);
    CHECK(json.find("\"device\": \"Samsung Galaxy M12\"") != std::string::npos);
    CHECK(json.find("\"os\": \"Android 13\"") != std::string::npos);
    CHECK(json.find("\"game_version\": \"2.2081\"") != std::string::npos);
    CHECK(json.find("\"geode_version\": \"5.11.1\"") != std::string::npos);
    CHECK(json.find("\"target_fps\": 60.00") != std::string::npos);
    CHECK(json.find("\"complete\": true") != std::string::npos);
    CHECK(json.find("\"p99_9\"") != std::string::npos);

    // A quote in a metadata string cannot break the JSON document.
    BenchmarkRecorder quoted;
    BenchmarkRecorder::Config config = makeConfig();
    config.label = "run \"A\"";
    REQUIRE(quoted.begin(config));
    quoted.addFrame(16.0);
    REQUIRE(quoted.stop());
    CHECK(quoted.toJson().find("\"label\": \"run \\\"A\\\"\"") != std::string::npos);

    const std::string csv = recorder.toCsv();
    CHECK(csv.find("run_id,label,commit,package_sha256") == 0);
    CHECK(csv.find("unit-test") != std::string::npos);
    // Header plus exactly one data row.
    size_t lines = 0;
    for (const char c : csv) {
        if (c == '\n') ++lines;
    }
    CHECK(lines == 2);

    const std::string text = recorder.toSummaryText();
    CHECK(text.find("frames: 3") != std::string::npos);
    CHECK(text.find("p95") != std::string::npos);
    CHECK(text.find(">= 100.0 ms") != std::string::npos);
    CHECK(text.find("not device validation") != std::string::npos);
}

// ---------------------------------------------------------------------------
// 13 - Reset discards session-specific data
// ---------------------------------------------------------------------------

void test_resetClearsState() {
    g_currentTest = "reset clears state";

    BenchmarkRecorder recorder;
    REQUIRE(recorder.begin(makeConfig(60.0, 20.0)));
    recordAll(recorder, {16.0, 30.0, 120.0});
    REQUIRE(recorder.stop());
    CHECK(recorder.hasResult());
    REQUIRE(recorder.incidents().size() == 2);

    recorder.reset();
    CHECK(!recorder.isRecording());
    CHECK(!recorder.hasResult());
    CHECK(recorder.frameCount() == 0);
    CHECK(recorder.offeredFrames() == 0);
    CHECK(recorder.incidents().empty());
    CHECK(!recorder.stats().hasData);
    CHECK(recorder.toJson().empty());
    CHECK(recorder.runId().empty());

    // A capture restarted after a reset cannot inherit the previous session.
    REQUIRE(recorder.begin(makeConfig(60.0, 20.0)));
    recorder.addFrame(16.0);
    REQUIRE(recorder.stop());
    CHECK(recorder.stats().frames == 1);
    CHECK(recorder.incidents().empty());
}

// ---------------------------------------------------------------------------
// Optional subsystem measurements: available fields are carried per frame and
// exported, unavailable ones stay explicitly unavailable (never zero).
// ---------------------------------------------------------------------------
void test_optionalSubsystemFields() {
    g_currentTest = "optional subsystem fields";

    BenchmarkRecorder recorder;
    REQUIRE(recorder.begin(makeConfig()));

    FrameSampleDetails details;
    details.cpuCallbackAvailable = true;
    details.cpuCallbackMs = 11.5;
    details.objectScanAvailable = true;
    details.objectScanMs = 0.42;
    details.analysisAvailable = true;
    details.analysisMs = 0.31;
    details.levelAnalysisAvailable = true;
    details.levelAnalysisMs = 0.08;
    details.profilerAvailable = true;
    details.profilerMs = 0.05;
    details.uiRefreshAvailable = true;
    details.uiRefreshMs = 1.7;
    details.graphRedrawAvailable = true;
    details.graphRedrew = true;
    details.graphRedrawMs = 0.9;
    details.rescanAvailable = true;
    details.rescanCursor = 480;
    details.rescanObjects = 48;
    details.thermalAvailable = false;   // no supported reading was available
    details.memoryAvailable = true;
    details.memoryMb = 512;
    details.policyAvailable = true;
    details.policyFlags = 0x5;
    details.sessionGeneration = 9;

    CHECK(recorder.addFrame(60.0, details));   // >= hitch threshold: incident
    // A frame offered without details must not inherit the previous frame's
    // readings: every optional field starts unavailable.
    CHECK(recorder.addFrame(70.0));
    CHECK(recorder.addFrame(16.0));
    REQUIRE(recorder.stop());

    REQUIRE(recorder.incidents().size() == 2);
    const FrameSampleDetails& first = recorder.incidents()[0].details;
    CHECK(first.objectScanAvailable);
    CHECK_NEAR(first.objectScanMs, 0.42, 1e-9);
    CHECK(first.analysisAvailable);
    CHECK_NEAR(first.analysisMs, 0.31, 1e-9);
    CHECK(first.levelAnalysisAvailable);
    CHECK_NEAR(first.levelAnalysisMs, 0.08, 1e-9);
    CHECK(first.profilerAvailable);
    CHECK_NEAR(first.profilerMs, 0.05, 1e-9);
    CHECK(first.uiRefreshAvailable);
    CHECK_NEAR(first.uiRefreshMs, 1.7, 1e-9);
    CHECK(first.graphRedrawAvailable);
    CHECK(first.graphRedrew);
    CHECK_NEAR(first.graphRedrawMs, 0.9, 1e-9);
    CHECK(first.rescanAvailable);
    CHECK(first.rescanCursor == 480);
    CHECK(first.rescanObjects == 48);
    CHECK(!first.thermalAvailable);
    CHECK(first.memoryAvailable);
    CHECK(first.memoryMb == 512);
    CHECK(first.policyAvailable);
    CHECK(first.policyFlags == 0x5);
    CHECK(first.sessionGeneration == 9);

    const FrameSampleDetails& second = recorder.incidents()[1].details;
    CHECK(!second.cpuCallbackAvailable);
    CHECK(!second.objectScanAvailable);
    CHECK(!second.analysisAvailable);
    CHECK(!second.levelAnalysisAvailable);
    CHECK(!second.profilerAvailable);
    CHECK(!second.uiRefreshAvailable);
    CHECK(!second.graphRedrawAvailable);
    CHECK(!second.rescanAvailable);
    CHECK(!second.thermalAvailable);
    CHECK(!second.memoryAvailable);
    CHECK(!second.policyAvailable);
    CHECK(second.sessionGeneration == 0);

    const std::string json = recorder.toJson();
    CHECK(json.find("\"object_scan_ms\": 0.420") != std::string::npos);
    CHECK(json.find("\"level_analysis_ms\": 0.080") != std::string::npos);
    CHECK(json.find("\"graph_redraw_ms\": 0.900") != std::string::npos);
    CHECK(json.find("\"rescan_cursor\": 480") != std::string::npos);
    CHECK(json.find("\"thermal\": \"unavailable\"") != std::string::npos);
    // The second incident states every missing measurement explicitly.
    CHECK(json.find("\"object_scan_ms\": null") != std::string::npos);
    CHECK(json.find("\"level_analysis_ms\": null") != std::string::npos);
    CHECK(json.find("\"graph_redraw_ms\": null") != std::string::npos);
    CHECK(json.find("\"rescan_objects\": null") != std::string::npos);
}

// ---------------------------------------------------------------------------
// v0.7.6 hotfix - full-run subsystem summaries
// ---------------------------------------------------------------------------
// Incident-only timing cannot state what a subsystem costs on an ORDINARY
// frame. These summaries aggregate every measured value across the run, in a
// fixed ring reserved with the recorder.
void test_subsystemSummaries() {
    g_currentTest = "subsystem summaries";

    fleetapex::BenchmarkRecorder recorder;
    fleetapex::BenchmarkRecorder::Config config;
    config.label = "APEX V0.7.6";
    config.targetFps = 60.0;
    REQUIRE(recorder.begin(config));

    for (int i = 0; i < 100; ++i) {
        fleetapex::FrameSampleDetails details;
        details.profilerAvailable = true;
        details.profilerMs = 0.020;
        details.analysisAvailable = true;
        details.analysisMs = 0.100;
        details.objectScanAvailable = true;
        details.objectScanMs = 0.300;
        details.levelAnalysisAvailable = true;
        details.levelAnalysisMs = 0.050;
        details.cpuCallbackAvailable = true;
        details.cpuCallbackMs = 12.0;
        recorder.addFrame(16.7, details);
    }

    // Dashboard work happens while paused: it is recorded independently of any
    // gameplay frame and must never need one to be retained.
    recorder.addUiSample(1.5, true, 0.4);
    recorder.addUiSample(2.5, false, 0.0);

    REQUIRE(recorder.stop());
    const auto& stats = recorder.stats();

    const auto& profiler = stats.subsystems[static_cast<size_t>(fleetapex::Subsystem::Profiler)];
    CHECK(profiler.available);
    CHECK(profiler.totalSamples == 100);
    CHECK_NEAR(profiler.averageMs, 0.020, 1e-12);
    CHECK_NEAR(profiler.p95Ms, 0.020, 1e-12);
    CHECK_NEAR(profiler.maxMs, 0.020, 1e-12);

    const auto& analysis =
        stats.subsystems[static_cast<size_t>(fleetapex::Subsystem::AdaptiveAnalysis)];
    CHECK(analysis.available);
    CHECK_NEAR(analysis.averageMs, 0.100, 1e-12);

    const auto& scan = stats.subsystems[static_cast<size_t>(fleetapex::Subsystem::ObjectScan)];
    CHECK(scan.available);
    CHECK(scan.totalSamples == 100);

    const auto& dashboard =
        stats.subsystems[static_cast<size_t>(fleetapex::Subsystem::DashboardRefresh)];
    CHECK(dashboard.available);
    CHECK(dashboard.totalSamples == 2);
    CHECK_NEAR(dashboard.averageMs, 2.0, 1e-12);
    CHECK_NEAR(dashboard.maxMs, 2.5, 1e-12);

    const auto& redraw =
        stats.subsystems[static_cast<size_t>(fleetapex::Subsystem::GraphRedraw)];
    CHECK(redraw.available);
    CHECK(redraw.totalSamples == 1);

    const std::string json = recorder.toJson();
    CHECK(json.find("\"subsystems\"") != std::string::npos);
    CHECK(json.find("\"dashboard_refresh\"") != std::string::npos);
    CHECK(json.find("\"graph_redraw\"") != std::string::npos);
    CHECK(json.find("\"percentile_samples\"") != std::string::npos);
    const std::string summary = recorder.toSummaryText();
    CHECK(summary.find("subsystems (full run)") != std::string::npos);
    CHECK(summary.find("dashboard_refresh ms") != std::string::npos);

    // A subsystem that produced nothing in a run stays UNAVAILABLE.
    fleetapex::BenchmarkRecorder bare;
    REQUIRE(bare.begin(config));
    bare.addFrame(16.7);
    REQUIRE(bare.stop());
    CHECK(!bare.stats().subsystems[static_cast<size_t>(fleetapex::Subsystem::CpuCallback)]
               .available);
    CHECK(!bare.stats().subsystems[static_cast<size_t>(fleetapex::Subsystem::DashboardRefresh)]
               .available);

    // Bounded storage: the ring keeps the newest values and never grows.
    fleetapex::BenchmarkRecorder bounded;
    REQUIRE(bounded.begin(config));
    for (int i = 0; i < 600; ++i) {
        fleetapex::FrameSampleDetails details;
        details.profilerAvailable = true;
        details.profilerMs = 0.01;
        bounded.addFrame(16.7, details);
    }
    REQUIRE(bounded.stop());
    const auto& ring =
        bounded.stats().subsystems[static_cast<size_t>(fleetapex::Subsystem::Profiler)];
    CHECK(ring.available);
    CHECK(ring.totalSamples == 600);
    CHECK(ring.samples == fleetapex::kSubsystemSampleCapacity);
}

// ---------------------------------------------------------------------------
// A capture stopped while paused keeps the dashboard measurements it took
// ---------------------------------------------------------------------------
void test_uiTimingWithoutFrames() {
    g_currentTest = "ui timing without frames";

    fleetapex::BenchmarkRecorder recorder;
    fleetapex::BenchmarkRecorder::Config config;
    config.targetFps = 60.0;
    REQUIRE(recorder.begin(config));

    // No gameplay frame is recorded at all: the dashboard is open and the game
    // is paused behind it.
    recorder.addUiSample(3.0, true, 0.5);
    recorder.addUiSample(4.0, true, 0.6);

    REQUIRE(recorder.stop());
    const auto& stats = recorder.stats();
    CHECK(!stats.hasData);
    CHECK(stats.frames == 0);
    CHECK(stats.subsystems[static_cast<size_t>(fleetapex::Subsystem::DashboardRefresh)].available);
    CHECK(stats.subsystems[static_cast<size_t>(fleetapex::Subsystem::DashboardRefresh)]
              .totalSamples == 2);
    CHECK_NEAR(
        stats.subsystems[static_cast<size_t>(fleetapex::Subsystem::DashboardRefresh)].maxMs, 4.0,
        1e-12);
    CHECK(stats.subsystems[static_cast<size_t>(fleetapex::Subsystem::GraphRedraw)].totalSamples ==
          2);

    // Outside a capture the UI channel records nothing at all.
    recorder.addUiSample(9.0, true, 1.0);
    CHECK(recorder.stats()
              .subsystems[static_cast<size_t>(fleetapex::Subsystem::DashboardRefresh)]
              .totalSamples == 2);
}

// ---------------------------------------------------------------------------
// v0.7.6 benchmark-isolation hotfix - consecutive captures without reset()
// ---------------------------------------------------------------------------
// The dashboard supports START -> STOP -> START and never calls reset();
// startBenchmarkCapture() goes straight into begin(). The per-subsystem rings
// therefore have to be re-initialised by begin() itself, or a second capture
// inherits the first one's counts, sums, maxima and ring state. Every test below
// begins the second capture WITHOUT reset() on purpose.

using fleetapex::Subsystem;
using fleetapex::SubsystemSummary;

const SubsystemSummary& summaryOf(const BenchmarkRecorder& recorder, Subsystem subsystem) {
    return recorder.stats().subsystems[static_cast<size_t>(subsystem)];
}

/// Five subsystem measurements at recognisable, well-separated values.
FrameSampleDetails detailSet(double base) {
    FrameSampleDetails details;
    details.profilerAvailable = true;
    details.profilerMs = base + 0.010;
    details.analysisAvailable = true;
    details.analysisMs = base + 0.020;
    details.objectScanAvailable = true;
    details.objectScanMs = base + 0.030;
    details.levelAnalysisAvailable = true;
    details.levelAnalysisMs = base + 0.040;
    details.cpuCallbackAvailable = true;
    details.cpuCallbackMs = base + 0.050;
    return details;
}

// Test A - Capture 1 at 1.x, capture 2 at 3.x, begun directly.
void test_consecutiveCaptureIsolation() {
    g_currentTest = "consecutive captures without reset";

    BenchmarkRecorder recorder;

    REQUIRE(recorder.begin(makeConfig()));
    for (int i = 0; i < 100; ++i) {
        recorder.addFrame(16.0, detailSet(1.0));
        recorder.addUiSample(0.10, true, 0.05);
    }
    REQUIRE(recorder.stop());
    const std::string firstRun = recorder.runId();
    CHECK(recorder.stats().frames == 100);
    CHECK(summaryOf(recorder, Subsystem::Profiler).totalSamples == 100);
    CHECK_NEAR(summaryOf(recorder, Subsystem::Profiler).averageMs, 1.010, 1e-9);
    CHECK_NEAR(summaryOf(recorder, Subsystem::DashboardRefresh).averageMs, 0.10, 1e-9);
    CHECK_NEAR(summaryOf(recorder, Subsystem::GraphRedraw).averageMs, 0.05, 1e-9);
    CHECK(summaryOf(recorder, Subsystem::GraphRedraw).totalSamples == 100);
    CHECK(recorder.incidents().empty());

    // No reset(): begin() alone must isolate the new capture.
    REQUIRE(recorder.begin(makeConfig()));
    for (int i = 0; i < 7; ++i) recorder.addFrame(20.0, detailSet(3.0));
    REQUIRE(recorder.stop());

    CHECK(recorder.runId() != firstRun);
    CHECK(recorder.stats().frames == 7);
    CHECK(recorder.stats().offeredFrames == 7);
    CHECK(recorder.incidents().empty());

    const auto& profiler = summaryOf(recorder, Subsystem::Profiler);
    CHECK(profiler.available);
    CHECK(profiler.totalSamples == 7);
    CHECK(profiler.samples == 7);
    CHECK_NEAR(profiler.averageMs, 3.010, 1e-9);
    CHECK_NEAR(profiler.p95Ms, 3.010, 1e-9);
    CHECK_NEAR(profiler.p99Ms, 3.010, 1e-9);
    CHECK_NEAR(profiler.maxMs, 3.010, 1e-9);

    const auto& analysis = summaryOf(recorder, Subsystem::AdaptiveAnalysis);
    CHECK(analysis.totalSamples == 7);
    CHECK(analysis.samples == 7);
    CHECK_NEAR(analysis.averageMs, 3.020, 1e-9);
    CHECK_NEAR(analysis.maxMs, 3.020, 1e-9);

    const auto& scan = summaryOf(recorder, Subsystem::ObjectScan);
    CHECK(scan.totalSamples == 7);
    CHECK_NEAR(scan.maxMs, 3.030, 1e-9);

    const auto& level = summaryOf(recorder, Subsystem::LevelAnalysis);
    CHECK(level.totalSamples == 7);
    CHECK_NEAR(level.maxMs, 3.040, 1e-9);

    const auto& callback = summaryOf(recorder, Subsystem::CpuCallback);
    CHECK(callback.totalSamples == 7);
    CHECK_NEAR(callback.maxMs, 3.050, 1e-9);
    CHECK_NEAR(recorder.stats().averageCpuCallbackMs, 3.050, 1e-9);

    // Capture 2 took no dashboard measurement at all, so nothing may be inherited
    // from capture 1's 100 samples.
    CHECK(!summaryOf(recorder, Subsystem::DashboardRefresh).available);
    CHECK(!summaryOf(recorder, Subsystem::GraphRedraw).available);
    CHECK(summaryOf(recorder, Subsystem::DashboardRefresh).totalSamples == 0);
    CHECK_NEAR(summaryOf(recorder, Subsystem::DashboardRefresh).maxMs, 0.0, 0.0);
}

// Test B - a capture that measures nothing must report every subsystem
// unavailable, not the previous capture's numbers.
void test_emptySecondCaptureIsUnavailable() {
    g_currentTest = "empty second capture inherits nothing";

    BenchmarkRecorder recorder;
    REQUIRE(recorder.begin(makeConfig()));
    for (int i = 0; i < 50; ++i) recorder.addFrame(16.0, detailSet(2.0));
    recorder.addUiSample(1.5, true, 0.4);
    REQUIRE(recorder.stop());
    CHECK(summaryOf(recorder, Subsystem::Profiler).available);
    CHECK(summaryOf(recorder, Subsystem::Profiler).totalSamples == 50);

    REQUIRE(recorder.begin(makeConfig()));
    recorder.addFrame(16.0);   // a frame, but no subsystem measurement
    REQUIRE(recorder.stop());

    for (size_t i = 0; i < fleetapex::kSubsystemCount; ++i) {
        const auto& summary = recorder.stats().subsystems[i];
        CHECK(!summary.available);
        CHECK(summary.samples == 0);
        CHECK(summary.totalSamples == 0);
        CHECK_NEAR(summary.averageMs, 0.0, 0.0);
        CHECK_NEAR(summary.p95Ms, 0.0, 0.0);
        CHECK_NEAR(summary.p99Ms, 0.0, 0.0);
        CHECK_NEAR(summary.maxMs, 0.0, 0.0);
    }

    const std::string json = recorder.toJson();
    CHECK(json.find("dashboard_refresh") == std::string::npos);
    CHECK(json.find("\"percentile_samples\"") == std::string::npos);
    CHECK(recorder.toSummaryText().find("subsystems (full run)") != std::string::npos);
}

// Test C - gameplay capture, then a dashboard-only capture.
void test_mixedUiAndGameplayIsolation() {
    g_currentTest = "mixed ui and gameplay captures";

    BenchmarkRecorder recorder;
    REQUIRE(recorder.begin(makeConfig()));
    for (int i = 0; i < 20; ++i) recorder.addFrame(16.0, detailSet(0.5));
    for (int i = 0; i < 3; ++i) recorder.addUiSample(3.0, true, 0.5);
    REQUIRE(recorder.stop());
    CHECK(summaryOf(recorder, Subsystem::DashboardRefresh).totalSamples == 3);
    CHECK_NEAR(summaryOf(recorder, Subsystem::DashboardRefresh).averageMs, 3.0, 1e-12);
    CHECK_NEAR(summaryOf(recorder, Subsystem::GraphRedraw).averageMs, 0.5, 1e-12);

    // Dashboard only: the game is paused behind the panel, so no gameplay frame
    // carries a subsystem timing.
    REQUIRE(recorder.begin(makeConfig()));
    for (int i = 0; i < 4; ++i) recorder.addUiSample(0.25, false, 0.0);
    REQUIRE(recorder.stop());

    const auto& dashboard = summaryOf(recorder, Subsystem::DashboardRefresh);
    CHECK(dashboard.available);
    CHECK(dashboard.totalSamples == 4);
    CHECK(dashboard.samples == 4);
    CHECK_NEAR(dashboard.averageMs, 0.25, 1e-12);
    CHECK_NEAR(dashboard.maxMs, 0.25, 1e-12);
    CHECK_NEAR(dashboard.p95Ms, 0.25, 1e-12);
    // None of the four refreshes redrew the graph.
    CHECK(!summaryOf(recorder, Subsystem::GraphRedraw).available);
    CHECK(!summaryOf(recorder, Subsystem::Profiler).available);
    CHECK(!recorder.stats().hasData);
    CHECK(recorder.stats().frames == 0);
}

// Test D - five START -> STOP -> START cycles, each independent.
void test_fiveConsecutiveCaptures() {
    g_currentTest = "five consecutive captures";

    BenchmarkRecorder recorder;
    std::vector<std::string> runIds;

    for (int cycle = 1; cycle <= 5; ++cycle) {
        REQUIRE(recorder.begin(makeConfig()));
        const double value = static_cast<double>(cycle);
        for (int i = 0; i < cycle; ++i) {
            FrameSampleDetails details;
            details.profilerAvailable = true;
            details.profilerMs = value;
            recorder.addFrame(16.0, details);
        }
        recorder.addUiSample(value * 2.0, false, 0.0);
        REQUIRE(recorder.stop());

        const auto& profiler = summaryOf(recorder, Subsystem::Profiler);
        CHECK(profiler.available);
        CHECK(profiler.totalSamples == static_cast<uint64_t>(cycle));
        CHECK(profiler.samples == static_cast<size_t>(cycle));
        CHECK_NEAR(profiler.averageMs, value, 1e-12);
        CHECK_NEAR(profiler.maxMs, value, 1e-12);
        CHECK_NEAR(profiler.p99Ms, value, 1e-12);

        const auto& dashboard = summaryOf(recorder, Subsystem::DashboardRefresh);
        CHECK(dashboard.totalSamples == 1);
        CHECK_NEAR(dashboard.averageMs, value * 2.0, 1e-12);
        // Never measured in any cycle: cannot inherit anything either.
        CHECK(!summaryOf(recorder, Subsystem::CpuCallback).available);
        CHECK(recorder.stats().frames == static_cast<size_t>(cycle));

        runIds.push_back(recorder.runId());
    }

    for (size_t i = 1; i < runIds.size(); ++i) {
        CHECK(!runIds[i].empty());
        CHECK(runIds[i] != runIds[i - 1]);
    }
}

// Test E - a wrapped ring must not leak old samples into a new capture.
void test_ringCapacityIsolatedAcrossCaptures() {
    g_currentTest = "ring capacity across captures";

    BenchmarkRecorder recorder;
    REQUIRE(recorder.begin(makeConfig()));
    for (int i = 0; i < 600; ++i) {
        FrameSampleDetails details;
        details.profilerAvailable = true;
        details.profilerMs = 400.0;
        recorder.addFrame(16.0, details);
    }
    REQUIRE(recorder.stop());
    const auto& wrapped = summaryOf(recorder, Subsystem::Profiler);
    CHECK(wrapped.totalSamples == 600);
    CHECK(wrapped.samples == fleetapex::kSubsystemSampleCapacity);
    CHECK_NEAR(wrapped.p95Ms, 400.0, 1e-9);
    CHECK_NEAR(wrapped.maxMs, 400.0, 1e-9);

    // New capture without reset(): ring indices must restart from a clean range,
    // so no 400 ms sample can enter the new percentiles.
    REQUIRE(recorder.begin(makeConfig()));
    for (int i = 0; i < 3; ++i) {
        FrameSampleDetails details;
        details.profilerAvailable = true;
        details.profilerMs = 2.0;
        recorder.addFrame(16.0, details);
    }
    REQUIRE(recorder.stop());

    const auto& fresh = summaryOf(recorder, Subsystem::Profiler);
    CHECK(fresh.totalSamples == 3);
    CHECK(fresh.samples == 3);
    CHECK_NEAR(fresh.averageMs, 2.0, 1e-12);
    CHECK_NEAR(fresh.p95Ms, 2.0, 1e-12);
    CHECK_NEAR(fresh.p99Ms, 2.0, 1e-12);
    CHECK_NEAR(fresh.maxMs, 2.0, 1e-12);
}

// Test F - JSON, CSV and text exports of the second capture contain none of the
// first capture's values, label or incidents.
void test_exportIsolationBetweenCaptures() {
    g_currentTest = "export isolation between captures";

    BenchmarkRecorder recorder;

    BenchmarkRecorder::Config first = makeConfig(60.0, 50.0);
    first.label = "capture-one";
    REQUIRE(recorder.begin(first));
    for (int i = 0; i < 40; ++i) {
        FrameSampleDetails details;
        details.profilerAvailable = true;
        details.profilerMs = 12.345;
        details.sessionGeneration = 42;
        recorder.addFrame(16.0, details);
    }
    FrameSampleDetails spike;
    spike.sessionGeneration = 42;
    recorder.addFrame(300.0, spike);
    REQUIRE(recorder.stop());

    const std::string firstRun = recorder.runId();
    const std::string firstJson = recorder.toJson();
    const std::string firstCsv = recorder.toCsv();
    const std::string firstText = recorder.toSummaryText();
    CHECK(firstJson.find("capture-one") != std::string::npos);
    CHECK(firstJson.find("12.345") != std::string::npos);
    CHECK(firstJson.find("\"incidents_captured\": 1") != std::string::npos);
    CHECK(firstCsv.find("capture-one") != std::string::npos);
    CHECK(firstText.find("capture-one") != std::string::npos);
    // The stopped capture stays exportable until the next begin() replaces it.
    CHECK(!recorder.toJson().empty());

    BenchmarkRecorder::Config second = makeConfig(60.0, 50.0);
    second.label = "capture-two";
    REQUIRE(recorder.begin(second));
    // While the new capture runs, the previous report must not be exported as if
    // it were this capture's result.
    CHECK(recorder.toJson().empty());
    CHECK(recorder.toCsv().empty());
    CHECK(recorder.toSummaryText().empty());

    for (int i = 0; i < 3; ++i) recorder.addFrame(16.0);
    REQUIRE(recorder.stop());

    const std::string json = recorder.toJson();
    const std::string csv = recorder.toCsv();
    const std::string text = recorder.toSummaryText();

    CHECK(recorder.runId() != firstRun);
    CHECK(json.find("capture-two") != std::string::npos);
    CHECK(csv.find("capture-two") != std::string::npos);
    CHECK(text.find("capture-two") != std::string::npos);

    CHECK(json.find("capture-one") == std::string::npos);
    CHECK(csv.find("capture-one") == std::string::npos);
    CHECK(text.find("capture-one") == std::string::npos);
    CHECK(json.find(firstRun) == std::string::npos);
    CHECK(csv.find(firstRun) == std::string::npos);
    CHECK(text.find(firstRun) == std::string::npos);

    // No inherited subsystem value, no inherited incident.
    CHECK(json.find("12.345") == std::string::npos);
    CHECK(text.find("12.345") == std::string::npos);
    CHECK(json.find("300.000") == std::string::npos);
    CHECK(json.find("\"incidents_captured\": 0") != std::string::npos);
    CHECK(json.find("\"profiler\"") == std::string::npos);
    CHECK(recorder.stats().frames == 3);
}

} // namespace

int main() {
    std::printf("FLEET APEX v0.7.6 - benchmark recorder tests\n\n");

    test_disabledByDefault();
    test_lifecycle();
    test_aggregates();
    test_percentiles();
    test_thresholds();
    test_budgetRelativeThresholds();
    test_emptyAndShort();
    test_capacityAndOverflow();
    test_incidents();
    test_cpuCallback();
    test_ownOverhead();
    test_exports();
    test_resetClearsState();
    test_optionalSubsystemFields();
    test_subsystemSummaries();
    test_uiTimingWithoutFrames();
    test_consecutiveCaptureIsolation();
    test_emptySecondCaptureIsUnavailable();
    test_mixedUiAndGameplayIsolation();
    test_fiveConsecutiveCaptures();
    test_ringCapacityIsolatedAcrossCaptures();
    test_exportIsolationBetweenCaptures();

    std::printf("\n%d checks, %d failure%s\n", g_checks, g_failures,
                g_failures == 1 ? "" : "s");
    return g_failures == 0 ? 0 : 1;
}
