/**
 * FLEET APEX v0.7.7 - Campaign, persistence and export/import tests
 *
 * Runs the production CampaignStore, record serializer, CSV/TXT writers and
 * import validator against synthetic records. No device, no gameplay, no cloud.
 */

#include "BenchmarkCampaign.h"
#include "BenchmarkJson.h"

#include <cmath>
#include <cstdio>
#include <filesystem>
#include <fstream>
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
using fleetapex::Campaign;
using fleetapex::CampaignStore;
using fleetapex::RunProvenance;
using fleetapex::RunRecord;

RunRecord makeRecord(const std::string& runId, double averageMs,
                     RunProvenance provenance = RunProvenance::InternalCapture) {
    RunRecord record;
    record.metadata.runId = runId;
    record.metadata.provenance = provenance;
    record.metadata.apexVersion = "0.7.7";
    record.metadata.gameVersion = "2.2081";
    record.metadata.geodeVersion = "5.11.1";
    record.metadata.osName = "Android";
    record.metadata.osVersion = "13";
    record.metadata.deviceModel = "Samsung Galaxy M12";
    record.metadata.architecture = "arm64";
    record.metadata.operatingMode = "lightweight";
    record.metadata.profile = "BALANCED";
    record.metadata.workload = "profiling=on level_analysis=off";
    record.metadata.scenarioLabel = "M12 campaign";
    record.metadata.targetFpsAvailable = true;
    record.metadata.targetFps = 60.0;
    record.metadata.startedAtUtc = "2026-12-08T04:00:00Z";
    record.metadata.endedAtUtc = "2026-12-08T04:03:00Z";
    record.metadata.monotonicDurationAvailable = true;
    record.metadata.monotonicDurationMs = 180000.0;
    record.metadata.thermalStart = "nominal";
    record.metadata.thermalEnd = "fair";
    record.metadata.complete = true;
    record.metadata.sealed = true;

    record.hasFrameStatistics = true;
    record.frames = 10000;
    record.durationMs = 166700.0;
    record.averageMs = averageMs;
    record.medianMs = averageMs - 0.2;
    record.p90Ms = averageMs + 0.5;
    record.p95Ms = averageMs + 1.0;
    record.p99Ms = averageMs + 4.0;
    record.p999Ms = averageMs + 9.0;
    record.p999Reliable = true;
    record.minMs = averageMs - 2.0;
    record.maxMs = averageMs + 40.0;
    record.standardDeviationMs = 1.5;
    record.averageFps = 1000.0 / averageMs;
    record.thresholdCounts = {120, 40, 20, 8, 2, 0};
    record.thresholdPer1000 = {12.0, 4.0, 2.0, 0.8, 0.2, 0.0};
    record.hasCpuCallback = true;
    record.cpuCallbackSamples = 10000;
    record.cpuCallbackAverageMs = 6.0;
    record.cpuCallbackP95Ms = 8.0;
    record.hasRecorderOverhead = true;
    record.recorderOverheadAverageMs = 0.004;
    record.recorderOverheadMaxMs = 0.020;
    record.incidentsCaptured = 2;
    record.incidentTypeCounts[static_cast<size_t>(
        fleetapex::IncidentType::FrameTimeSpike)] = 5;
    fleetapex::SpikeIncident incident;
    incident.incidentId = 1;
    incident.frameIndex = 120;
    incident.elapsedMs = 2000.0;
    incident.frameMs = 80.0;
    incident.frameBudgetMs = 1000.0 / 60.0;
    incident.type = fleetapex::IncidentType::FrameTimeSpike;
    incident.severity = fleetapex::IncidentSeverity::Severe;
    incident.subsystem = fleetapex::Subsystem::CpuCallback;
    incident.attribution = fleetapex::IncidentAttribution::Confirmed;
    incident.measuredAvailable = true;
    incident.measuredMs = 70.0;
    incident.thresholdMs = 50.0;
    record.incidents.push_back(incident);

    fleetapex::SubsystemSummary callback;
    callback.available = true;
    callback.samples = 512;
    callback.totalSamples = 10000;
    callback.averageMs = 6.0;
    callback.p95Ms = 8.0;
    callback.p99Ms = 12.0;
    callback.maxMs = 30.0;
    record.subsystems[static_cast<size_t>(fleetapex::Subsystem::CpuCallback)] = callback;
    return record;
}

std::string tempPath(const char* name) {
    return (std::filesystem::temp_directory_path() / name).string();
}

// ---------------------------------------------------------------------------
// Store behaviour
// ---------------------------------------------------------------------------

void test_storeBasics() {
    g_currentTest = "store basics";
    CampaignStore store;
    CHECK(store.empty());
    CHECK(store.count() == 0);

    std::string error;
    Campaign* campaign = store.createCampaign("v0.7.7 LIGHTWEIGHT", "M12 campaign", error);
    REQUIRE(campaign != nullptr);
    CHECK(error.empty());
    CHECK(!campaign->id.empty());
    CHECK(campaign->label == "v0.7.7 LIGHTWEIGHT");
    CHECK(!campaign->createdAtUtc.empty());
    CHECK(store.count() == 1);

    REQUIRE(store.addRun(campaign->id, makeRecord("run-1", 17.0), error));
    CHECK(error.empty());
    REQUIRE(store.addRun(campaign->id, makeRecord("run-2", 17.2), error));
    CHECK(store.addRun(campaign->id, makeRecord("run-3", 16.9), error));
    const Campaign* loaded = store.find(campaign->id);
    REQUIRE(loaded != nullptr);
    CHECK(loaded->runs.size() == 3);
    CHECK(loaded->usableRuns() == 3);
    CHECK(loaded->countByProvenance(RunProvenance::InternalCapture) == 3);

    // A duplicate run id would turn one capture into two "independent" runs.
    CHECK(!store.addRun(campaign->id, makeRecord("run-1", 17.0), error));
    CHECK(error.find("already holds") != std::string::npos);
    // An unknown campaign is refused.
    CHECK(!store.addRun("nope", makeRecord("run-9", 17.0), error));
    // A record without frame statistics cannot be stored as a run.
    RunRecord noStats = makeRecord("run-4", 17.0);
    noStats.hasFrameStatistics = false;
    CHECK(!store.addRun(campaign->id, noStats, error));
    // An invalid record is refused.
    RunRecord corrupt = makeRecord("run-5", 17.0);
    corrupt.frames = 5;
    CHECK(!store.addRun(campaign->id, corrupt, error));

    CHECK(store.removeRun(campaign->id, "run-2"));
    CHECK(!store.removeRun(campaign->id, "run-2"));
    CHECK(store.find(campaign->id)->runs.size() == 2);

    CHECK(store.deleteCampaign(campaign->id));
    CHECK(!store.deleteCampaign(campaign->id));
    CHECK(store.empty());
}

void test_storeLimits() {
    g_currentTest = "store limits";
    CampaignStore store(2, 2);
    std::string error;
    Campaign* first = store.createCampaign("A", "scenario", error);
    REQUIRE(first != nullptr);
    const std::string firstId = first->id;
    CHECK(store.createCampaign("B", "scenario", error) != nullptr);
    // The limit is refused with a reason, not an eviction.
    CHECK(store.createCampaign("C", "scenario", error) == nullptr);
    CHECK(error.find("limit") != std::string::npos);
    CHECK(store.count() == 2);

    REQUIRE(store.addRun(firstId, makeRecord("r1", 17.0), error));
    REQUIRE(store.addRun(firstId, makeRecord("r2", 17.1), error));
    CHECK(!store.addRun(firstId, makeRecord("r3", 17.2), error));
    CHECK(error.find("limit") != std::string::npos);
    CHECK(store.find(firstId)->runs.size() == 2);
}

// ---------------------------------------------------------------------------
// Round-trip and import validation
// ---------------------------------------------------------------------------

void test_recordRoundTrip() {
    g_currentTest = "record round trip";
    const RunRecord original = makeRecord("run-round", 17.25);

    const std::string json = fleetapex::runRecordToJson(original);
    CHECK(json.find("\"schema\": 2") != std::string::npos);
    CHECK(json.find("\"provenance\": \"internal_capture\"") != std::string::npos);
    CHECK(json.find("\"run_id\": \"run-round\"") != std::string::npos);
    CHECK(json.find("\"incident_id\": 1") != std::string::npos);
    CHECK(json.find("\"attribution\": \"confirmed\"") != std::string::npos);
    CHECK(json.find("\"count_33_3ms\"") == std::string::npos);   // CSV-only names

    RunRecord parsed;
    std::string error;
    REQUIRE(fleetapex::runRecordFromJson(json, parsed, error));
    CHECK(error.empty());
    CHECK(parsed.metadata.runId == original.metadata.runId);
    CHECK(parsed.metadata.provenance == RunProvenance::InternalCapture);
    CHECK(parsed.metadata.gameVersion == "2.2081");
    CHECK(parsed.metadata.deviceModel == "Samsung Galaxy M12");
    CHECK(parsed.metadata.targetFpsAvailable);
    CHECK(std::fabs(parsed.metadata.targetFps - 60.0) < 1e-9);
    CHECK(parsed.metadata.thermalEnd == "fair");
    CHECK(parsed.metadata.sealed);
    CHECK(parsed.hasFrameStatistics);
    CHECK(parsed.frames == 10000);
    CHECK(std::fabs(parsed.averageMs - 17.25) < 1e-6);
    CHECK(std::fabs(parsed.p95Ms - 18.25) < 1e-6);
    CHECK(parsed.p999Reliable);
    CHECK(parsed.thresholdCounts[3] == 8);
    CHECK(parsed.hasCpuCallback);
    CHECK(std::fabs(parsed.cpuCallbackAverageMs - 6.0) < 1e-9);
    REQUIRE(parsed.incidents.size() == 1);
    CHECK(parsed.incidents[0].attribution ==
          fleetapex::IncidentAttribution::Confirmed);
    CHECK(parsed.incidents[0].subsystem == fleetapex::Subsystem::CpuCallback);
    CHECK(parsed.subsystems[static_cast<size_t>(fleetapex::Subsystem::CpuCallback)]
              .available);

    // Unavailable values survive as unavailable, not as zero.
    RunRecord sparse = makeRecord("run-sparse", 17.0);
    sparse.metadata.deviceModel.clear();
    sparse.metadata.thermalStart = "unavailable";
    sparse.hasCpuCallback = false;
    sparse.cpuCallbackAverageMs = 0.0;
    const std::string sparseJson = fleetapex::runRecordToJson(sparse);
    CHECK(sparseJson.find("\"device_model\": null") != std::string::npos);
    RunRecord sparseParsed;
    REQUIRE(fleetapex::runRecordFromJson(sparseJson, sparseParsed, error));
    CHECK(sparseParsed.metadata.deviceModel.empty());
    CHECK(!sparseParsed.hasCpuCallback);
}

void test_importValidation() {
    g_currentTest = "import validation";
    RunRecord parsed;
    std::string error;

    CHECK(!fleetapex::runRecordFromJson("", parsed, error));
    CHECK(!error.empty());
    CHECK(!fleetapex::runRecordFromJson("{", parsed, error));
    CHECK(!fleetapex::runRecordFromJson("[]", parsed, error));
    CHECK(!fleetapex::runRecordFromJson("{\"schema\":2}", parsed, error));
    CHECK(error.find("metadata") != std::string::npos);

    // Missing run id.
    CHECK(!fleetapex::runRecordFromJson(
        "{\"schema\":2,\"metadata\":{\"run_id\":\"\"}}", parsed, error));
    CHECK(!error.empty());

    // Future schema.
    CHECK(!fleetapex::runRecordFromJson(
        "{\"schema\":2,\"metadata\":{\"schema\":99,\"run_id\":\"r\"}}", parsed, error));
    CHECK(error.find("newer") != std::string::npos);

    // Unknown provenance.
    CHECK(!fleetapex::runRecordFromJson(
        "{\"schema\":2,\"metadata\":{\"run_id\":\"r\",\"provenance\":\"mine\"}}", parsed,
        error));
    CHECK(error.find("provenance") != std::string::npos);

    // A negative count is impossible.
    CHECK(!fleetapex::runRecordFromJson(
        "{\"schema\":2,\"metadata\":{\"run_id\":\"r\"},\"summary\":"
        "{\"has_frame_statistics\":true,\"frames\":-5}}",
        parsed, error));
    CHECK(error.find("non-negative") != std::string::npos);

    // A fractional frame count is not an integer.
    CHECK(!fleetapex::runRecordFromJson(
        "{\"schema\":2,\"metadata\":{\"run_id\":\"r\"},\"summary\":"
        "{\"has_frame_statistics\":true,\"frames\":1.5}}",
        parsed, error));

    // A wrong-typed field is rejected, not coerced.
    CHECK(!fleetapex::runRecordFromJson(
        "{\"schema\":2,\"metadata\":{\"run_id\":\"r\",\"device_model\":5}}", parsed,
        error));
    CHECK(error.find("device_model") != std::string::npos);

    // An impossible threshold count is rejected.
    CHECK(!fleetapex::runRecordFromJson(
        "{\"schema\":2,\"metadata\":{\"run_id\":\"r\"},\"summary\":"
        "{\"has_frame_statistics\":true,\"frames\":10},"
        "\"thresholds\":[{\"at_ms\":33.3,\"count\":50}]}",
        parsed, error));
    CHECK(error.find("threshold") != std::string::npos);

    // NaN and Infinity are not JSON and cannot enter a statistic.
    CHECK(!fleetapex::runRecordFromJson(
        "{\"schema\":2,\"metadata\":{\"run_id\":\"r\"},\"summary\":"
        "{\"has_frame_statistics\":true,\"frames\":10,\"average_frame_ms\":NaN}}",
        parsed, error));

    // A record with more incidents than the ring holds is refused.
    std::string many = "{\"schema\":2,\"metadata\":{\"run_id\":\"r\"},\"incidents\":[";
    for (size_t i = 0; i < fleetapex::kMaxStoredIncidents + 1; ++i) {
        if (i) many += ",";
        many += "{\"incident_id\":1}";
    }
    many += "]}";
    CHECK(!fleetapex::runRecordFromJson(many, parsed, error));
    CHECK(error.find("limit") != std::string::npos);

    // A valid minimal record is accepted.
    CHECK(fleetapex::runRecordFromJson(
        "{\"schema\":2,\"metadata\":{\"run_id\":\"ok\"},\"summary\":"
        "{\"has_frame_statistics\":true,\"frames\":10,\"average_frame_ms\":16.7}}",
        parsed, error));
    CHECK(parsed.metadata.runId == "ok");
    CHECK(std::fabs(parsed.averageMs - 16.7) < 1e-9);
    CHECK(parsed.incidents.empty());
}

void test_jsonUnicodeAndEscapes() {
    g_currentTest = "json unicode and escapes";
    fleetapex::json::Value value;
    std::string error;
    REQUIRE(fleetapex::json::parse(
        "{\"text\":\"caf\\u00e9 \\\"quoted\\\" \\n line\",\"n\":-1.5e2,\"ok\":true,"
        "\"none\":null,\"list\":[1,2,3]}",
        value, error));
    CHECK(value.stringOr("text").find("caf") == 0);
    CHECK(value.stringOr("text").find("\"quoted\"") != std::string::npos);
    CHECK(value.stringOr("text").find('\n') != std::string::npos);
    CHECK(std::fabs(value.numberOr("n") + 150.0) < 1e-9);
    CHECK(value.boolOr("ok"));
    CHECK(value.find("none") != nullptr && value.find("none")->isNull());
    REQUIRE(value.find("list") != nullptr);
    CHECK(value.find("list")->array.size() == 3);

    // Trailing garbage, leading zeros, control characters and lone `+` are not
    // JSON.
    CHECK(!fleetapex::json::parse("{} trailing", value, error));
    CHECK(!fleetapex::json::parse("{\"n\":01}", value, error));
    CHECK(!fleetapex::json::parse("{\"n\":+1}", value, error));
    CHECK(!fleetapex::json::parse("{\"s\":\"a\nb\"}", value, error));
    CHECK(!fleetapex::json::parse("{\"s\":\"unterminated}", value, error));

    // Deep nesting is refused rather than exhausting the stack.
    std::string deep(200, '[');
    deep += std::string(200, ']');
    CHECK(!fleetapex::json::parse(deep, value, error));

    // Oversized input is refused before parsing.
    CHECK(!fleetapex::json::parse(std::string(64, ' '), value, error, 32, 8));

    CHECK(fleetapex::json::escape("a\"b\\c\nd") == "a\\\"b\\\\c\\nd");
    CHECK(fleetapex::json::number(std::numeric_limits<double>::quiet_NaN()) == "null");
}

// ---------------------------------------------------------------------------
// Campaign + store persistence
// ---------------------------------------------------------------------------

void test_campaignSerialization() {
    g_currentTest = "campaign serialization";
    CampaignStore store;
    std::string error;
    Campaign* campaign = store.createCampaign("M12 A/B", "Level 1 first 3 minutes", error);
    REQUIRE(campaign != nullptr);
    REQUIRE(store.addRun(campaign->id, makeRecord("r1", 17.0), error));
    REQUIRE(store.addRun(campaign->id, makeRecord("r2", 17.2), error));

    const Campaign* stored = store.find(campaign->id);
    REQUIRE(stored != nullptr);
    const std::string json = fleetapex::campaignToJson(*stored);
    CHECK(json.find("\"tool\": \"fleet-apex-benchmark-campaign\"") != std::string::npos);
    CHECK(json.find("\"runs\"") != std::string::npos);

    Campaign parsed;
    REQUIRE(fleetapex::campaignFromJson(json, parsed, error));
    CHECK(parsed.id == stored->id);
    CHECK(parsed.label == "M12 A/B");
    CHECK(parsed.runs.size() == 2);
    CHECK(parsed.runs[0].metadata.runId == "r1");

    // A duplicate run id inside one campaign is corrupt data, not two runs.
    Campaign ignored;
    CHECK(!fleetapex::campaignFromJson(
        "{\"label\":\"x\",\"runs\":["
        "{\"schema\":2,\"metadata\":{\"run_id\":\"same\"},"
        "\"summary\":{\"has_frame_statistics\":true,\"frames\":10}},"
        "{\"schema\":2,\"metadata\":{\"run_id\":\"same\"},"
        "\"summary\":{\"has_frame_statistics\":true,\"frames\":10}}]}",
        ignored, error));
    CHECK(error.find("duplicate") != std::string::npos);

    // The whole store round-trips.
    const std::string storeJson = store.toJson();
    CHECK(storeJson.find("\"tool\": \"fleet-apex-campaign-store\"") != std::string::npos);
    CampaignStore reloaded;
    REQUIRE(reloaded.fromJson(storeJson, error));
    CHECK(reloaded.count() == 1);
    REQUIRE(reloaded.find(stored->id) != nullptr);
    CHECK(reloaded.find(stored->id)->runs.size() == 2);
    CHECK(reloaded.find(stored->id)->runs[1].metadata.runId == "r2");

    // A future store schema is refused rather than guessed.
    CampaignStore future;
    CHECK(!future.fromJson("{\"tool\":\"fleet-apex-campaign-store\",\"schema\":99,"
                           "\"campaigns\":[]}",
                           error));
    CHECK(error.find("newer") != std::string::npos);
    // A foreign document is refused.
    CHECK(!future.fromJson("{\"tool\":\"something-else\",\"campaigns\":[]}", error));
    CHECK(error.find("not a FLEET APEX") != std::string::npos);
    // A corrupt campaign inside a valid store rejects the whole file.
    CHECK(!future.fromJson("{\"schema\":2,\"campaigns\":[{\"id\":\"c\",\"runs\":[]},"
                           "{\"id\":\"c\",\"runs\":[]}]}",
                           error));
    CHECK(error.find("duplicate") != std::string::npos);
    // ...and the failed load left the previous store untouched.
    CHECK(future.count() == 0);
}

void test_atomicPersistence() {
    g_currentTest = "atomic persistence";
    const std::string path = tempPath("apex_campaign_store_test.json");
    std::error_code ec;
    std::filesystem::remove(path, ec);

    CampaignStore store;
    std::string error;
    Campaign* campaign = store.createCampaign("Persisted", "scenario", error);
    REQUIRE(campaign != nullptr);
    REQUIRE(store.addRun(campaign->id, makeRecord("saved-run", 17.0), error));
    const std::string id = campaign->id;

    REQUIRE(store.save(path, error));
    CHECK(std::filesystem::exists(path));
    CHECK(!std::filesystem::exists(path + ".tmp"));

    CampaignStore reloaded;
    REQUIRE(reloaded.load(path, error));
    CHECK(reloaded.count() == 1);
    REQUIRE(reloaded.find(id) != nullptr);
    CHECK(reloaded.find(id)->runs.size() == 1);

    // A corrupt file is refused and does not wipe the in-memory store.
    const std::string backup = path + ".backup";
    std::filesystem::rename(path, backup, ec);
    {
        std::ofstream file(path, std::ios::binary | std::ios::trunc);
        file << "{ this is not json";
    }
    CHECK(!reloaded.load(path, error));
    CHECK(!error.empty());
    CHECK(reloaded.count() == 1);

    // A save over the corrupt file replaces it completely.
    REQUIRE(reloaded.save(path, error));
    CampaignStore third;
    REQUIRE(third.load(path, error));
    CHECK(third.count() == 1);

    std::filesystem::remove(path, ec);
    std::filesystem::remove(backup, ec);
    // Loading a missing store is an error, never an empty success.
    CampaignStore missing;
    CHECK(!missing.load(tempPath("apex_missing_store.json"), error));
}

// ---------------------------------------------------------------------------
// Exports
// ---------------------------------------------------------------------------

void test_exports() {
    g_currentTest = "csv and text exports";
    CampaignStore store;
    std::string error;
    Campaign* campaign =
        store.createCampaign("M12, \"quoted\" campaign", "Level 1\nfirst 3 min", error);
    REQUIRE(campaign != nullptr);
    REQUIRE(store.addRun(campaign->id, makeRecord("run-1", 17.0), error));
    REQUIRE(store.addRun(campaign->id,
                         makeRecord("run-2", 18.0, RunProvenance::ExternalRawSamples),
                         error));

    const Campaign* stored = store.find(campaign->id);
    REQUIRE(stored != nullptr);

    const std::string csv = fleetapex::campaignToCsv(*stored);
    CHECK(csv.find("campaign_id,campaign_label,run_id") == 0);
    CHECK(csv.find("count_16_67ms") != std::string::npos);
    // Commas, quotes and newlines are quoted/escaped.
    CHECK(csv.find("\"M12, \"\"quoted\"\" campaign\"") != std::string::npos);
    size_t lines = 0;
    for (const char c : csv) {
        if (c == '\n') ++lines;
    }
    // Header, two rows, and the newline recorded inside the scenario label.
    CHECK(lines >= 3);

    const std::string text = fleetapex::campaignToText(*stored);
    CHECK(text.find("FLEET APEX benchmark campaign") != std::string::npos);
    CHECK(text.find("INTERNAL CAPTURE") != std::string::npos);
    CHECK(text.find("EXTERNAL BASELINE (raw samples)") != std::string::npos);
    CHECK(text.find("CAVEATS") != std::string::npos);
    CHECK(text.find("Samsung Galaxy M12") != std::string::npos);
    CHECK(text.find("run-1") != std::string::npos);
    CHECK(text.find("thermal: start nominal, end fair") != std::string::npos);
    CHECK(text.find("incidents: captured 2") != std::string::npos);
    CHECK(text.find("#1") != std::string::npos);

    // An aggregate-only baseline cannot pretend to have frame samples.
    RunRecord aggregate = makeRecord("ext-agg", 0.0, RunProvenance::ExternalAggregate);
    aggregate.hasFrameStatistics = false;
    aggregate.frames = 0;
    aggregate.durationMs = 0.0;
    aggregate.p999Reliable = false;
    Campaign external;
    external.id = "ext";
    external.label = "GD only baseline";
    external.runs.push_back(aggregate);
    const std::string externalText = fleetapex::campaignToText(external);
    CHECK(externalText.find("EXTERNAL BASELINE (aggregate only)") != std::string::npos);
    CHECK(externalText.find("frame statistics: UNAVAILABLE") != std::string::npos);
}

} // namespace

int main() {
    std::printf("FLEET APEX v0.7.7 campaign/export tests\n\n");
    test_storeBasics();
    test_storeLimits();
    test_recordRoundTrip();
    test_importValidation();
    test_jsonUnicodeAndEscapes();
    test_campaignSerialization();
    test_atomicPersistence();
    test_exports();

    std::printf("\nchecks: %d, failures: %d\n", g_checks, g_failures);
    std::printf("RESULT: %s\n", g_failures == 0 ? "PASSED" : "FAILED");
    return g_failures == 0 ? 0 : 1;
}
