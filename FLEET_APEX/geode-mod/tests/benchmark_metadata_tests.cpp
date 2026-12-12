/**
 * FLEET APEX v0.7.7 - Benchmark metadata, statistics and incident tests
 *
 * Exercises the REAL production components: BenchmarkMetadata validation, the
 * recorder's new statistics/incident taxonomy (BenchmarkRecorder) and the
 * engine's capture identity (FleetCore::startBenchmarkCapture /
 * stopBenchmarkCapture). Synthetic samples only: no device, no GPU, no clock
 * beyond an injected frame clock. Nothing here is a device measurement.
 */

#include "BenchmarkMetadata.h"
#include "FleetCore.h"
#include "Profiler.h"

#include <chrono>
#include <cmath>
#include <cstdio>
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
    } while (false)

#define REQUIRE(cond)                                                        \
    do {                                                                     \
        ++g_checks;                                                          \
        if (!(cond)) {                                                       \
            fail(__FILE__, __LINE__, "required: " #cond);                     \
            return;                                                          \
        }                                                                    \
    } while (false)

using fleetapex::BenchmarkMetadata;
using fleetapex::BenchmarkRecorder;
using fleetapex::FrameSampleDetails;
using fleetapex::IncidentAttribution;
using fleetapex::IncidentSeverity;
using fleetapex::IncidentType;
using fleetapex::RunProvenance;
using fleetapex::Subsystem;

BenchmarkRecorder::Config makeConfig(double targetFps = 60.0, double hitchMs = 50.0) {
    BenchmarkRecorder::Config config;
    config.label = "v0.7.7 metadata test";
    config.conditions = "scenario=unit-test";
    config.targetFps = targetFps;
    config.hitchThresholdMs = hitchMs;
    return config;
}

class FakeClock final : public fleetapex::FrameClock {
public:
    TimePoint now() const override { return m_now; }
    void advance(double ms) {
        m_now += std::chrono::microseconds(static_cast<long long>(ms * 1000.0));
    }

private:
    TimePoint m_now{};
};

struct Harness {
    fleetapex::FleetCore core;
    FakeClock clock;

    bool start(fleetapex::OperatingMode mode = fleetapex::OperatingMode::Lightweight) {
        fleetapex::FleetCore::Config config;
        config.enableProfiling = true;
        config.enableLevelAnalysis = false;
        config.enableBenchmarkRecorder = true;
        config.operatingMode = mode;
        core.setConfig(config);
        if (!core.initialize()) return false;
        core.getProfiler().setFrameClock(&clock);
        return true;
    }

    void beginLevel(const std::string& name, int32_t id) {
        core.onLevelLoadStarted(name, id);
        core.onLevelLoadComplete();
    }

    void frames(int count, double intervalMs) {
        for (int i = 0; i < count; ++i) {
            clock.advance(intervalMs);
            core.onFrameObserved();
        }
    }
};

// ---------------------------------------------------------------------------
// Metadata schema
// ---------------------------------------------------------------------------

void test_metadataValidation() {
    g_currentTest = "metadata validation";

    CHECK(fleetapex::kBenchmarkSchemaVersion >= 2);
    CHECK(std::string(fleetapex::provenanceId(RunProvenance::InternalCapture)) ==
          "internal_capture");
    CHECK(std::string(fleetapex::provenanceId(RunProvenance::ExternalAggregate)) ==
          "external_aggregate");
    CHECK(fleetapex::provenanceIsExternal(RunProvenance::ExternalRawSamples));
    CHECK(!fleetapex::provenanceIsExternal(RunProvenance::InternalCapture));
    CHECK(std::string(fleetapex::provenanceLabel(RunProvenance::ExternalAggregate))
              .find("EXTERNAL") != std::string::npos);

    // A record with no id and no numbers is structurally invalid, and says why.
    BenchmarkMetadata empty;
    CHECK(empty.runId.empty());
    const auto emptyIssues = empty.validate();
    REQUIRE(!emptyIssues.empty());
    CHECK(emptyIssues.front().find("run_id") != std::string::npos);
    CHECK(empty.missingComparisonFields().size() >= 5);

    BenchmarkMetadata valid;
    valid.runId = "apex-run-1";
    valid.gameVersion = "2.2081";
    valid.architecture = "arm64";
    valid.osName = "Android";
    valid.operatingMode = "lightweight";
    valid.scenarioLabel = "M12 A/B";
    valid.targetFpsAvailable = true;
    valid.targetFps = 60.0;
    valid.frames = 100;
    valid.offeredFrames = 100;
    CHECK(valid.validate().empty());
    CHECK(valid.missingComparisonFields().empty());

    // A schema from the future is refused, not guessed at.
    BenchmarkMetadata future = valid;
    future.schemaVersion = fleetapex::kBenchmarkSchemaVersion + 1;
    const auto futureIssues = future.validate();
    REQUIRE(!futureIssues.empty());
    CHECK(futureIssues.front().find("schema_version") != std::string::npos);

    // Impossible accounting is invalid.
    BenchmarkMetadata bad = valid;
    bad.frames = 200;
    bad.offeredFrames = 100;
    CHECK(!bad.validate().empty());

    BenchmarkMetadata badFps = valid;
    badFps.targetFps = std::numeric_limits<double>::quiet_NaN();
    CHECK(!badFps.validate().empty());

    BenchmarkMetadata negativeDuration = valid;
    negativeDuration.monotonicDurationAvailable = true;
    negativeDuration.monotonicDurationMs = -1.0;
    CHECK(!negativeDuration.validate().empty());

    // A sealed capture with a duration must carry an end timestamp.
    BenchmarkMetadata sealed = valid;
    sealed.sealed = true;
    sealed.monotonicDurationAvailable = true;
    sealed.monotonicDurationMs = 1000.0;
    CHECK(!sealed.validate().empty());
    sealed.endedAtUtc = "2026-12-08T04:00:00Z";
    CHECK(sealed.validate().empty());

    BenchmarkMetadata position = valid;
    position.startPosition = -5;
    CHECK(!position.validate().empty());

    // Unavailable is not zero: an empty string stays empty.
    CHECK(fleetapex::formatUtcTimestamp(0).empty());
    CHECK(fleetapex::formatUtcTimestamp(1765000000).find("T") != std::string::npos);
    CHECK(std::string(fleetapex::thermalStateId(fleetapex::ThermalState::Unavailable)) ==
          "unavailable");
    CHECK(valid.identityLine().find("apex-run-1") != std::string::npos);
}

// ---------------------------------------------------------------------------
// Statistics: sub-frame thresholds and percentile validity
// ---------------------------------------------------------------------------

void test_statisticsValidity() {
    g_currentTest = "statistics validity";

    BenchmarkRecorder recorder;
    REQUIRE(recorder.begin(makeConfig(60.0, 1000.0)));
    // 16.0 (inside budget), 20.0 (>= 16.67, < 25), 30.0 (>= 25), 40.0, 60.0, 300.0
    for (const double ms : {16.0, 20.0, 30.0, 40.0, 60.0, 300.0}) recorder.addFrame(ms);
    REQUIRE(recorder.stop());

    const auto& stats = recorder.stats();
    CHECK(stats.frames == 6);
    // The four original counts keep their meaning.
    CHECK(stats.thresholds.absolute[0] == 3);   // >= 33.3 : 40, 60, 300
    CHECK(stats.thresholds.absolute[1] == 2);   // >= 50   : 60, 300
    CHECK(stats.thresholds.absolute[2] == 1);   // >= 100  : 300
    CHECK(stats.thresholds.absolute[3] == 1);   // >= 250  : 300
    // The new sub-frame counts are separate fields.
    CHECK(stats.thresholds.fine[0] == 5);       // >= 16.67 : 20,30,40,60,300
    CHECK(stats.thresholds.fine[1] == 4);       // >= 25    : 30,40,60,300
    CHECK(fleetapex::BenchmarkRecorder::kFineThresholds[0] > 16.6);

    // P99.9 is not claimed from an inadequate sample.
    CHECK(stats.frames < fleetapex::kP999MinSamples);
    CHECK(!stats.p999Reliable);
    CHECK(std::fabs(stats.p999Ms - 300.0) < 1e-9);

    CHECK(recorder.toJson().find("\"p99_9_reliable\": false") != std::string::npos);
    CHECK(recorder.toJson().find("\"thresholds_fine_ms\"") != std::string::npos);
    CHECK(recorder.toSummaryText().find("p99.9: UNRELIABLE") != std::string::npos);

    // With enough samples the flag flips and the export says so.
    BenchmarkRecorder large;
    REQUIRE(large.begin(makeConfig(60.0, 1000.0)));
    for (int i = 0; i < 2000; ++i) large.addFrame(16.0 + static_cast<double>(i % 3));
    REQUIRE(large.stop());
    CHECK(large.stats().p999Reliable);
    CHECK(large.toJson().find("\"p99_9_reliable\": true") != std::string::npos);
}

// ---------------------------------------------------------------------------
// Incident identity, taxonomy and attribution
// ---------------------------------------------------------------------------

void test_incidentAttribution() {
    g_currentTest = "incident attribution";

    CHECK(std::string(fleetapex::incidentTypeId(IncidentType::FrameTimeSpike)) ==
          "frame_time_spike");
    CHECK(std::string(fleetapex::incidentAttributionId(IncidentAttribution::Confirmed)) ==
          "confirmed");

    // 60 FPS budget is 16.667 ms. A 20 ms frame overshoots by 3.33 ms; a 5 ms
    // callback is larger than the overshoot, so the cause is CONFIRMED.
    BenchmarkRecorder confirmed;
    REQUIRE(confirmed.begin(makeConfig(60.0, 18.0)));
    FrameSampleDetails slowCallback;
    slowCallback.cpuCallbackAvailable = true;
    slowCallback.cpuCallbackMs = 5.0;
    slowCallback.sessionGeneration = 3;
    confirmed.addFrame(20.0, slowCallback);
    REQUIRE(confirmed.stop());

    REQUIRE(confirmed.incidents().size() == 1);
    const auto& first = confirmed.incidents()[0];
    CHECK(first.incidentId == 1);
    CHECK(first.type == IncidentType::FrameTimeSpike);
    CHECK(first.attribution == IncidentAttribution::Confirmed);
    CHECK(first.subsystem == Subsystem::CpuCallback);
    CHECK(first.measuredAvailable);
    CHECK(std::fabs(first.measuredMs - 5.0) < 1e-9);
    CHECK(std::fabs(first.elapsedMs) < 1e-9);
    CHECK(std::fabs(first.thresholdMs - 18.0) < 1e-9);
    // 20 ms is past the 18 ms hitch threshold but well under 3x the frame
    // budget, so it is informational rather than severe.
    CHECK(first.severity == IncidentSeverity::Info);

    // A large frame with a tiny measured subsystem is CORRELATION, not cause.
    BenchmarkRecorder correlated;
    REQUIRE(correlated.begin(makeConfig(60.0, 18.0)));
    FrameSampleDetails tiny;
    tiny.analysisAvailable = true;
    tiny.analysisMs = 0.1;
    correlated.addFrame(120.0, tiny);
    REQUIRE(correlated.stop());
    REQUIRE(correlated.incidents().size() == 1);
    CHECK(correlated.incidents()[0].attribution == IncidentAttribution::Correlated);
    CHECK(correlated.incidents()[0].subsystem == Subsystem::AdaptiveAnalysis);
    CHECK(correlated.incidents()[0].severity == IncidentSeverity::Severe);

    // Nothing measured means UNKNOWN, never an invented cause.
    BenchmarkRecorder unknown;
    REQUIRE(unknown.begin(makeConfig(60.0, 18.0)));
    unknown.addFrame(120.0);
    REQUIRE(unknown.stop());
    REQUIRE(unknown.incidents().size() == 1);
    CHECK(unknown.incidents()[0].attribution == IncidentAttribution::Unknown);
    CHECK(unknown.incidents()[0].subsystem == Subsystem::Count);
    CHECK(!unknown.incidents()[0].measuredAvailable);
    CHECK(unknown.toJson().find("\"attribution\": \"unknown\"") != std::string::npos);
    CHECK(unknown.toJson().find("\"measured_ms\": null") != std::string::npos);

    // Ids and elapsed times are monotonic within a capture.
    BenchmarkRecorder ordered;
    REQUIRE(ordered.begin(makeConfig(60.0, 18.0)));
    for (int i = 0; i < 4; ++i) ordered.addFrame(30.0);
    ordered.addFrame(16.0);
    ordered.addFrame(30.0);
    REQUIRE(ordered.stop());
    REQUIRE(ordered.incidents().size() == 5);
    for (size_t i = 0; i < ordered.incidents().size(); ++i) {
        CHECK(ordered.incidents()[i].incidentId == i + 1);
        if (i > 0) {
            CHECK(ordered.incidents()[i].elapsedMs >
                  ordered.incidents()[i - 1].elapsedMs);
            CHECK(ordered.incidents()[i].frameIndex >
                  ordered.incidents()[i - 1].frameIndex);
        }
    }
    CHECK(ordered.stats().incidentTypeCounts[static_cast<size_t>(
              IncidentType::FrameTimeSpike)] == 5);
}

void test_incidentOverflowAndReset() {
    g_currentTest = "incident overflow and reset";

    BenchmarkRecorder recorder;
    REQUIRE(recorder.begin(makeConfig(60.0, 1.0)));
    for (size_t i = 0; i < BenchmarkRecorder::kIncidentCapacity + 3; ++i) {
        recorder.addFrame(20.0);
    }
    REQUIRE(recorder.stop());
    CHECK(recorder.incidents().size() == BenchmarkRecorder::kIncidentCapacity);
    CHECK(recorder.stats().incidentsDropped == 3);
    // A dropped incident is counted in the taxonomy too; the user never sees a
    // clean capture when data was discarded.
    CHECK(recorder.stats().incidentTypeCounts[static_cast<size_t>(
              IncidentType::DroppedIncident)] == 3);
    // A gap in the ids proves the loss.
    CHECK(recorder.incidents().back().incidentId ==
          BenchmarkRecorder::kIncidentCapacity);

    // A second capture begins with no inherited incident identity or counts.
    REQUIRE(recorder.begin(makeConfig(60.0, 1.0)));
    recorder.addFrame(20.0);
    REQUIRE(recorder.stop());
    REQUIRE(recorder.incidents().size() == 1);
    CHECK(recorder.incidents()[0].incidentId == 1);
    CHECK(recorder.stats().incidentsDropped == 0);
    CHECK(recorder.stats().incidentTypeCounts[static_cast<size_t>(
              IncidentType::FrameTimeSpike)] == 1);
    CHECK(recorder.stats().incidentTypeCounts[static_cast<size_t>(
              IncidentType::DroppedIncident)] == 0);

    // Capacity overflow is a typed incident with a single event.
    BenchmarkRecorder overflow;
    REQUIRE(overflow.begin(makeConfig(60.0, 1000.0)));
    for (size_t i = 0; i < BenchmarkRecorder::kFrameCapacity + 10; ++i) {
        overflow.addFrame(16.0);
    }
    REQUIRE(overflow.stop());
    CHECK(overflow.stats().overflowDroppedFrames == 10);
    CHECK(overflow.stats().capacityOverflowEvents == 1);
    CHECK(!overflow.stats().complete);

    // Caller-reported incidents are bounded and typed.
    BenchmarkRecorder typed;
    REQUIRE(typed.begin(makeConfig(60.0, 1000.0)));
    typed.recordIncident(IncidentType::SlowDashboardRefresh, IncidentSeverity::Warning,
                         12.5, 8.0, Subsystem::DashboardRefresh,
                         IncidentAttribution::Confirmed);
    REQUIRE(typed.stop());
    REQUIRE(typed.incidents().size() == 1);
    CHECK(typed.incidents()[0].type == IncidentType::SlowDashboardRefresh);
    CHECK(std::fabs(typed.incidents()[0].measuredMs - 12.5) < 1e-9);
    CHECK(typed.stats().incidentTypeCounts[static_cast<size_t>(
              IncidentType::SlowDashboardRefresh)] == 1);
    CHECK(typed.toJson().find("\"type\": \"slow_dashboard_refresh\"") !=
          std::string::npos);
}

// ---------------------------------------------------------------------------
// FleetCore: capture identity, immutability and isolation
// ---------------------------------------------------------------------------

void test_captureMetadataIdentity() {
    g_currentTest = "capture metadata identity";

    Harness h;
    REQUIRE(h.start());
    h.beginLevel("Metadata level", 4242);
    // Warm the interval baseline before the capture: the first observation after
    // a session reset only establishes a baseline, and a capture must not treat
    // that as a rejected sample.
    h.frames(2, 16.0);

    BenchmarkRecorder::Config config;
    config.label = "M12 A/B";
    config.conditions = "charger disconnected";
    config.device = "Samsung Galaxy M12";
    config.os = "Android 13";
    config.packageSha256 = "abc123";
    config.commitSha = "c76faa3";

    REQUIRE(h.core.startBenchmarkCapture(config));
    const BenchmarkMetadata& metadata = h.core.benchmarkRunMetadata();
    CHECK(!metadata.sealed);
    CHECK(metadata.runId == h.core.benchmarkRecorder().runId());
    CHECK(!metadata.runId.empty());
    CHECK(metadata.provenance == RunProvenance::InternalCapture);
    CHECK(metadata.apexVersion == h.core.getVersion());
    CHECK(metadata.gameVersion.empty());   // never invented
    CHECK(metadata.geodeVersion.empty());
    CHECK(metadata.deviceModel == "Samsung Galaxy M12");
    CHECK(metadata.osVersion == "Android 13");
    CHECK(metadata.operatingMode == "lightweight");
    CHECK(metadata.profile == "BALANCED");
    CHECK(metadata.workload.find("level_analysis=off") != std::string::npos);
    CHECK(metadata.targetFpsAvailable);
    CHECK(std::fabs(metadata.targetFps - 60.0) < 1e-9);
    CHECK(!metadata.startedAtUtc.empty());
    CHECK(metadata.endedAtUtc.empty());
    CHECK(metadata.levelFingerprint.find("4242") != std::string::npos);
    CHECK(metadata.thermalStart == "unavailable" ||
          metadata.thermalStart == "unknown");   // no source installed
    CHECK(metadata.scenarioLabel == "M12 A/B");
    CHECK(metadata.description.find("charger disconnected") != std::string::npos);
    CHECK(metadata.workload.find("mode") == std::string::npos);
    CHECK(metadata.capabilities.find("gpu_timer=") != std::string::npos);

    h.frames(5, 16.0);
    REQUIRE(h.core.stopBenchmarkCapture());

    const BenchmarkMetadata& sealed = h.core.benchmarkRunMetadata();
    CHECK(sealed.sealed);
    CHECK(!sealed.endedAtUtc.empty());
    CHECK(sealed.monotonicDurationAvailable);
    CHECK(sealed.monotonicDurationMs >= 0.0);
    CHECK(sealed.frames >= 4);
    CHECK(sealed.offeredFrames >= sealed.frames);
    CHECK(sealed.complete);
    CHECK(sealed.thermalEnd == "unavailable" || sealed.thermalEnd == "unknown");
    const std::string sealedRunId = sealed.runId;
    const std::string sealedStart = sealed.startedAtUtc;

    // Sealed metadata is immutable: changing configuration does not rewrite it.
    auto coreConfig = h.core.getConfig();
    coreConfig.enableLevelAnalysis = true;
    h.core.setConfig(coreConfig);
    CHECK(h.core.benchmarkRunMetadata().runId == sealedRunId);
    CHECK(h.core.benchmarkRunMetadata().startedAtUtc == sealedStart);
    CHECK(h.core.benchmarkRunMetadata().workload == sealed.workload);

    // The next capture is completely independent.
    REQUIRE(h.core.startBenchmarkCapture(config));
    const BenchmarkMetadata& second = h.core.benchmarkRunMetadata();
    CHECK(second.runId != sealedRunId);
    CHECK(!second.sealed);
    CHECK(second.frames == 0);
    CHECK(second.offeredFrames == 0);
    CHECK(second.endedAtUtc.empty());
    REQUIRE(h.core.stopBenchmarkCapture());
    CHECK(h.core.benchmarkRunMetadata().sealed);
    CHECK(h.core.benchmarkRunMetadata().frames == 0);   // no frames were observed
    CHECK(!h.core.benchmarkRunMetadata().complete);
}

void test_captureMetadataFollowsMode() {
    g_currentTest = "capture metadata follows the mode";

    Harness h;
    REQUIRE(h.start(fleetapex::OperatingMode::Lightweight));
    h.beginLevel("Mode level", 7);

    REQUIRE(h.core.setOperatingMode(fleetapex::OperatingMode::Diagnostic));
    BenchmarkRecorder::Config config;
    config.label = "Diagnostic run";
    config.targetFps = 60.0;
    REQUIRE(h.core.startBenchmarkCapture(config));
    const BenchmarkMetadata& metadata = h.core.benchmarkRunMetadata();
    CHECK(metadata.operatingMode == "diagnostic");
    CHECK(metadata.workload.find("level_analysis=on") != std::string::npos);
    CHECK(metadata.workload.find("incident_recording=on") != std::string::npos);
    CHECK(metadata.workload.find("automation=off") != std::string::npos);
    REQUIRE(h.core.stopBenchmarkCapture());

    // A level transition ends the capture and seals its metadata rather than
    // appending another level's frames to it.
    REQUIRE(h.core.startBenchmarkCapture(config));
    CHECK(!h.core.benchmarkRunMetadata().sealed);
    h.core.onLevelLoadStarted("Next level", 8);
    CHECK(!h.core.benchmarkCaptureActive());
    CHECK(h.core.benchmarkRunMetadata().sealed);
}

} // namespace

int main() {
    std::printf("FLEET APEX v0.7.7 benchmark metadata/statistics/incident tests\n\n");
    test_metadataValidation();
    test_statisticsValidity();
    test_incidentAttribution();
    test_incidentOverflowAndReset();
    test_captureMetadataIdentity();
    test_captureMetadataFollowsMode();

    std::printf("\nchecks: %d, failures: %d\n", g_checks, g_failures);
    std::printf("RESULT: %s\n", g_failures == 0 ? "PASSED" : "FAILED");
    return g_failures == 0 ? 0 : 1;
}
