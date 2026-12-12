/**
 * FLEET APEX v0.7.7 - A/B comparison engine tests
 *
 * Runs the production comparison engine (src/Engine/BenchmarkComparison.cpp)
 * against synthetic records. The point is what it REFUSES: incompatible game
 * versions, different frame targets, different scenarios, too few runs and
 * differences inside the noise floor. Nothing here is device evidence.
 */

#include "BenchmarkComparison.h"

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
    } while (false)

#define REQUIRE(cond)                                                        \
    do {                                                                     \
        ++g_checks;                                                          \
        if (!(cond)) {                                                       \
            fail(__FILE__, __LINE__, "required: " #cond);                     \
            return;                                                          \
        }                                                                    \
    } while (false)

using fleetapex::CompareCompatibility;
using fleetapex::CompareOutcome;
using fleetapex::ComparisonRequest;
using fleetapex::ComparisonResult;
using fleetapex::RunProvenance;
using fleetapex::RunRecord;

RunRecord record(const std::string& runId, double averageMs, double p95Ms, double p99Ms,
                 int spikeCount) {
    RunRecord run;
    run.metadata.runId = runId;
    run.metadata.apexVersion = "0.7.7";
    run.metadata.gameVersion = "2.2081";
    run.metadata.geodeVersion = "5.11.1";
    run.metadata.osName = "Android";
    run.metadata.osVersion = "13";
    run.metadata.deviceModel = "Samsung Galaxy M12";
    run.metadata.architecture = "arm64";
    run.metadata.operatingMode = "lightweight";
    run.metadata.scenarioLabel = "M12 level 1";
    run.metadata.targetFpsAvailable = true;
    run.metadata.targetFps = 60.0;
    run.metadata.thermalStart = "nominal";
    run.metadata.thermalEnd = "fair";
    run.metadata.complete = true;
    run.metadata.sealed = true;

    run.hasFrameStatistics = true;
    run.hasOrderedStatistics = true;
    run.hasIncidentCounts = true;
    run.frames = 10000;
    run.durationMs = 166700.0;
    run.averageMs = averageMs;
    run.medianMs = averageMs - 0.1;
    run.p90Ms = averageMs + 0.4;
    run.p95Ms = p95Ms;
    run.p99Ms = p99Ms;
    run.p999Ms = p99Ms + 5.0;
    run.p999Reliable = true;
    run.minMs = averageMs - 2.0;
    run.maxMs = p99Ms + 20.0;
    run.standardDeviationMs = 1.0;
    run.averageFps = 1000.0 / averageMs;
    run.thresholdCounts = {100, 30, 15, 6, 1, 0};
    run.incidentTypeCounts[static_cast<size_t>(fleetapex::IncidentType::FrameTimeSpike)] =
        static_cast<uint64_t>(spikeCount);
    return run;
}

std::vector<RunRecord> side(double averageMs, double p95Ms, double p99Ms, int spikes) {
    // Three runs with a small, realistic run-to-run variation.
    return {record("a1", averageMs, p95Ms, p99Ms, spikes),
            record("a2", averageMs + 0.15, p95Ms + 0.2, p99Ms + 0.3, spikes),
            record("a3", averageMs - 0.12, p95Ms - 0.1, p99Ms - 0.2, spikes)};
}

void renameRuns(std::vector<RunRecord>& runs, const std::string& prefix) {
    for (size_t i = 0; i < runs.size(); ++i) {
        runs[i].metadata.runId = prefix + std::to_string(i + 1);
    }
}

ComparisonRequest baseRequest() {
    ComparisonRequest request;
    request.aLabel = "v0.7.7 LIGHTWEIGHT";
    request.bLabel = "v0.7.7 DIAGNOSTIC";
    request.a = side(17.0, 19.0, 24.0, 10);
    request.b = side(16.0, 18.0, 22.0, 6);
    renameRuns(request.b, "b");
    return request;
}

// ---------------------------------------------------------------------------
// Eligibility and compatibility
// ---------------------------------------------------------------------------

void test_insufficientRuns() {
    g_currentTest = "insufficient runs";
    ComparisonRequest request = baseRequest();
    request.b.resize(2);
    const ComparisonResult result = fleetapex::compareConfigurations(request);
    CHECK(result.compatibility == CompareCompatibility::InsufficientData);
    CHECK(result.outcome == CompareOutcome::InsufficientEvidence);
    CHECK(result.aRuns == 3);
    CHECK(result.bRuns == 2);
    CHECK(result.metrics.empty());
    REQUIRE(!result.reasons.empty());
    CHECK(result.reasons.front().find("at least 3") != std::string::npos);
    CHECK(result.summaryLine().find("INSUFFICIENT EVIDENCE") != std::string::npos);

    // Two runs on the other side behaves the same way.
    ComparisonRequest mirrored = baseRequest();
    mirrored.a.resize(1);
    const ComparisonResult mirroredResult = fleetapex::compareConfigurations(mirrored);
    CHECK(mirroredResult.compatibility == CompareCompatibility::InsufficientData);
    CHECK(mirroredResult.metrics.empty());
}

void test_incompatibleGameVersion() {
    g_currentTest = "incompatible game version";
    ComparisonRequest request = baseRequest();
    for (RunRecord& run : request.b) run.metadata.gameVersion = "2.209";
    const ComparisonResult result = fleetapex::compareConfigurations(request);
    CHECK(result.compatibility == CompareCompatibility::Incompatible);
    CHECK(result.outcome == CompareOutcome::IncompatibleComparison);
    // No metric may be computed from incomparable runs.
    CHECK(result.metrics.empty());
    CHECK(result.summaryLine().find("INCOMPATIBLE COMPARISON") != std::string::npos);
    bool namedGameVersion = false;
    for (const auto& check : result.checks) {
        if (check.field == "game_version" && !check.passed) namedGameVersion = true;
    }
    CHECK(namedGameVersion);
}

void test_incompatibleFrameTarget() {
    g_currentTest = "incompatible frame target";
    ComparisonRequest request = baseRequest();
    for (RunRecord& run : request.b) run.metadata.targetFps = 30.0;
    const ComparisonResult result = fleetapex::compareConfigurations(request);
    CHECK(result.compatibility == CompareCompatibility::Incompatible);
    CHECK(result.metrics.empty());
}

void test_incompatibleScenarioAndMode() {
    g_currentTest = "incompatible scenario and mode";
    {
        ComparisonRequest request = baseRequest();
        for (RunRecord& run : request.b) run.metadata.scenarioLabel = "different level";
        const ComparisonResult result = fleetapex::compareConfigurations(request);
        CHECK(result.compatibility == CompareCompatibility::Incompatible);
    }
    {
        ComparisonRequest request = baseRequest();
        for (RunRecord& run : request.b) run.metadata.operatingMode = "diagnostic";
        const ComparisonResult result = fleetapex::compareConfigurations(request);
        CHECK(result.compatibility == CompareCompatibility::Incompatible);
    }
    {
        ComparisonRequest request = baseRequest();
        for (RunRecord& run : request.b) run.metadata.architecture = "arm32";
        const ComparisonResult result = fleetapex::compareConfigurations(request);
        CHECK(result.compatibility == CompareCompatibility::Incompatible);
    }
}

void test_conditionalCompatibility() {
    g_currentTest = "conditional compatibility";
    {
        ComparisonRequest request = baseRequest();
        for (RunRecord& run : request.b) run.metadata.deviceModel = "Pixel 6a";
        const ComparisonResult result = fleetapex::compareConfigurations(request);
        CHECK(result.compatibility == CompareCompatibility::ConditionallyCompatible);
        bool qualified = false;
        for (const auto& check : result.checks) {
            if (check.field == "device_model" && !check.passed && !check.required) {
                qualified = true;
            }
        }
        CHECK(qualified);
        // The comparison is still computed, with the qualification stated.
        CHECK(!result.metrics.empty());
        CHECK(result.summaryLine().find("BENEFIT OBSERVED") != std::string::npos);
    }
    {
        // An unknown thermal state on one side qualifies rather than passing.
        ComparisonRequest request = baseRequest();
        for (RunRecord& run : request.b) run.metadata.thermalEnd = "unavailable";
        const ComparisonResult result = fleetapex::compareConfigurations(request);
        CHECK(result.compatibility == CompareCompatibility::ConditionallyCompatible);
    }
    {
        // Everything matching and known is fully compatible.
        const ComparisonResult result =
            fleetapex::compareConfigurations(baseRequest());
        CHECK(result.compatibility == CompareCompatibility::Compatible);
    }
}

// ---------------------------------------------------------------------------
// Outcomes
// ---------------------------------------------------------------------------

void test_benefitAndRegression() {
    g_currentTest = "benefit and regression";
    {
        const ComparisonResult result =
            fleetapex::compareConfigurations(baseRequest());
        CHECK(result.outcome == CompareOutcome::BenefitObserved);
        const auto* average = result.metric("average_frame_ms");
        REQUIRE(average != nullptr);
        CHECK(average->available);
        CHECK(average->clear);
        CHECK(average->direction == "better");
        CHECK(average->aValue > average->bValue);
        CHECK(average->delta < 0.0);
        CHECK(average->percentChange < 0.0);
        REQUIRE(result.metric("average_fps") != nullptr);
        CHECK(result.metric("average_fps")->direction == "better");
        CHECK(result.metric("frame_spikes_per_minute")->direction == "better");
        CHECK(result.summaryLine().find("BENEFIT OBSERVED") != std::string::npos);
        REQUIRE(!result.reasons.empty());
        bool statesNotProof = false;
        for (const std::string& reason : result.reasons) {
            if (reason.find("not a statistical proof") != std::string::npos) {
                statesNotProof = true;
            }
        }
        CHECK(statesNotProof);
    }
    {
        // Swap the sides: the same data must report a regression, not a benefit.
        ComparisonRequest request = baseRequest();
        std::swap(request.a, request.b);
        const ComparisonResult result = fleetapex::compareConfigurations(request);
        CHECK(result.outcome == CompareOutcome::RegressionObserved);
        CHECK(result.metric("average_frame_ms")->direction == "worse");
        CHECK(result.summaryLine().find("REGRESSION OBSERVED") != std::string::npos);
    }
}

void test_noClearDifference() {
    g_currentTest = "no clear difference";
    ComparisonRequest request = baseRequest();
    request.b = side(17.02, 19.01, 24.02, 10);
    renameRuns(request.b, "b");
    const ComparisonResult result = fleetapex::compareConfigurations(request);
    CHECK(result.outcome == CompareOutcome::NoClearDifference);
    const auto* average = result.metric("average_frame_ms");
    REQUIRE(average != nullptr);
    CHECK(!average->clear);
    CHECK(average->direction == "within noise");
    CHECK(result.summaryLine().find("NO CLEAR DIFFERENCE") != std::string::npos);
}

void test_mixedEvidenceIsNotABenefit() {
    g_currentTest = "mixed evidence is not a benefit";
    ComparisonRequest request = baseRequest();
    // Mean and p95 improve, but the p99 tail and the spike rate get worse. A
    // higher average FPS must not hide a worse tail.
    request.b = side(16.0, 18.0, 40.0, 30);
    renameRuns(request.b, "b");
    const ComparisonResult result = fleetapex::compareConfigurations(request);
    CHECK(result.outcome == CompareOutcome::NoClearDifference);
    CHECK(result.metric("average_frame_ms")->direction == "better");
    CHECK(result.metric("p99_frame_ms")->direction == "worse");
    bool mixed = false;
    for (const std::string& reason : result.reasons) {
        if (reason.find("mixed evidence") != std::string::npos) mixed = true;
    }
    CHECK(mixed);
}

void test_p999GateAndUnavailableMetrics() {
    g_currentTest = "p999 gate and unavailable metrics";
    {
        ComparisonRequest request = baseRequest();
        for (RunRecord& run : request.b) run.p999Reliable = false;
        const ComparisonResult result = fleetapex::compareConfigurations(request);
        const auto* p999 = result.metric("p999_frame_ms");
        REQUIRE(p999 != nullptr);
        CHECK(!p999->available);
        CHECK(p999->direction == "unavailable");
    }
    {
        // CPU callback missing on one side: that metric is unavailable, the
        // comparison itself still works.
        ComparisonRequest request = baseRequest();
        for (RunRecord& run : request.a) {
            run.hasCpuCallback = true;
            run.cpuCallbackAverageMs = 7.0;
        }
        const ComparisonResult result = fleetapex::compareConfigurations(request);
        const auto* callback = result.metric("cpu_callback_ms");
        REQUIRE(callback != nullptr);
        CHECK(!callback->available);
        CHECK(result.outcome == CompareOutcome::BenefitObserved);
    }
}

// ---------------------------------------------------------------------------
// External baselines
// ---------------------------------------------------------------------------

void test_externalBaselines() {
    g_currentTest = "external baselines";
    {
        // An aggregate-only baseline: mean frame time only.
        ComparisonRequest request = baseRequest();
        for (RunRecord& run : request.a) {
            run.metadata.provenance = RunProvenance::ExternalAggregate;
            run.p95Ms = 0.0;
            run.p99Ms = 0.0;
            run.p999Ms = 0.0;
            run.p999Reliable = false;
            run.hasOrderedStatistics = false;
            run.hasIncidentCounts = false;
            run.maxMs = 0.0;
            run.minMs = 0.0;
            run.thresholdCounts = {};
            run.incidentTypeCounts = {};
        }
        const ComparisonResult result = fleetapex::compareConfigurations(request);
        CHECK(result.externalInvolved);
        CHECK(result.aggregateOnlyInvolved);
        CHECK(result.compatibility == CompareCompatibility::ConditionallyCompatible);
        // The mean can still be compared; sample-derived metrics cannot.
        CHECK(result.metric("average_frame_ms")->available);
        CHECK(!result.metric("p95_frame_ms")->available);
        CHECK(!result.metric("frames_over_33_3ms")->available);
        CHECK(!result.metric("frame_spikes_per_minute")->available);
        bool labelled = false;
        for (const std::string& reason : result.reasons) {
            if (reason.find("EXTERNAL") != std::string::npos) labelled = true;
        }
        CHECK(labelled);
    }
    {
        // A raw-sample external baseline keeps its percentiles.
        ComparisonRequest request = baseRequest();
        for (RunRecord& run : request.a) {
            run.metadata.provenance = RunProvenance::ExternalRawSamples;
        }
        const ComparisonResult result = fleetapex::compareConfigurations(request);
        CHECK(result.externalInvolved);
        CHECK(!result.aggregateOnlyInvolved);
        CHECK(result.metric("p95_frame_ms")->available);
        CHECK(result.compatibility == CompareCompatibility::ConditionallyCompatible);
    }
    {
        // An external baseline missing required metadata is incompatible rather
        // than silently compared.
        ComparisonRequest request = baseRequest();
        for (RunRecord& run : request.a) {
            run.metadata.provenance = RunProvenance::ExternalAggregate;
            run.metadata.architecture.clear();
        }
        const ComparisonResult result = fleetapex::compareConfigurations(request);
        CHECK(result.compatibility == CompareCompatibility::Incompatible);
        CHECK(result.metrics.empty());
    }
}

// ---------------------------------------------------------------------------
// Exports
// ---------------------------------------------------------------------------

void test_comparisonExports() {
    g_currentTest = "comparison exports";
    const ComparisonResult result = fleetapex::compareConfigurations(baseRequest());

    const std::string json = fleetapex::comparisonToJson(result);
    CHECK(json.find("\"tool\": \"fleet-apex-benchmark-comparison\"") != std::string::npos);
    CHECK(json.find("\"outcome\": \"benefit_observed\"") != std::string::npos);
    CHECK(json.find("\"compatibility\": \"compatible\"") != std::string::npos);
    CHECK(json.find("\"min_runs\": 3") != std::string::npos);
    CHECK(json.find("\"a_runs\": 3") != std::string::npos);
    CHECK(json.find("\"checks\"") != std::string::npos);
    CHECK(json.find("\"metrics\"") != std::string::npos);
    CHECK(json.find("\"percent_change\"") != std::string::npos);

    const std::string text = fleetapex::comparisonToText(result);
    CHECK(text.find("FLEET APEX comparison") != std::string::npos);
    CHECK(text.find("CHECKS") != std::string::npos);
    CHECK(text.find("METRICS (A -> B") != std::string::npos);
    CHECK(text.find("REASONS") != std::string::npos);
    CHECK(text.find("never a licence") != std::string::npos);

    // An incompatible result still exports its refusal with the reason.
    ComparisonRequest incompatible = baseRequest();
    for (RunRecord& run : incompatible.b) run.metadata.gameVersion = "2.209";
    const std::string refused =
        fleetapex::comparisonToText(fleetapex::compareConfigurations(incompatible));
    CHECK(refused.find("INCOMPATIBLE RUN") != std::string::npos);
    CHECK(refused.find("game_version") != std::string::npos);
    CHECK(refused.find("INCOMPATIBLE COMPARISON") != std::string::npos);
}

} // namespace

int main() {
    std::printf("FLEET APEX v0.7.7 comparison tests\n\n");
    test_insufficientRuns();
    test_incompatibleGameVersion();
    test_incompatibleFrameTarget();
    test_incompatibleScenarioAndMode();
    test_conditionalCompatibility();
    test_benefitAndRegression();
    test_noClearDifference();
    test_mixedEvidenceIsNotABenefit();
    test_p999GateAndUnavailableMetrics();
    test_externalBaselines();
    test_comparisonExports();

    std::printf("\nchecks: %d, failures: %d\n", g_checks, g_failures);
    std::printf("RESULT: %s\n", g_failures == 0 ? "PASSED" : "FAILED");
    return g_failures == 0 ? 0 : 1;
}
