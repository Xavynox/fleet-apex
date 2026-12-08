#include "BenchmarkCampaign.h"

#include "BenchmarkJson.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <sstream>
#include <system_error>

namespace fleetapex {

namespace {

using json::Value;

std::string quoted(const std::string& text) {
    return "\"" + json::escape(text) + "\"";
}

/// A string field, `null` when unavailable. A consumer can therefore tell
/// "not measured" from "measured as an empty string".
std::string stringOrNull(const std::string& text) {
    return text.empty() ? std::string("null") : quoted(text);
}

std::string numberOrNull(bool available, double value, int precision = 4) {
    return available ? json::number(value, precision) : std::string("null");
}

std::string csvField(const std::string& value) {
    if (value.find_first_of(",\"\n\r") == std::string::npos) return value;
    std::string quotedValue = "\"";
    for (const char c : value) {
        if (c == '"') quotedValue += "\"\"";
        else quotedValue += c;
    }
    quotedValue += '"';
    return quotedValue;
}

std::string csvNumber(bool available, double value, int precision = 4) {
    return available ? json::number(value, precision) : std::string();
}

bool readStringField(const Value& object, const char* key, std::string& out,
                     std::string& error) {
    const Value* value = object.find(key);
    if (value == nullptr) return true;              // optional
    if (value->isNull()) return true;               // explicit unavailable
    if (!value->isString()) {
        error = std::string("field '") + key + "' must be a string or null";
        return false;
    }
    out = value->text;
    return true;
}

bool requireStringField(const Value& object, const char* key, std::string& out,
                        std::string& error) {
    if (!readStringField(object, key, out, error)) return false;
    if (out.empty()) {
        error = std::string("field '") + key + "' is required and must not be empty";
        return false;
    }
    return true;
}

bool readNumberField(const Value& object, const char* key, bool& available, double& out,
                     std::string& error) {
    const Value* value = object.find(key);
    if (value == nullptr || value->isNull()) return true;
    if (!value->isNumber()) {
        error = std::string("field '") + key + "' must be a number or null";
        return false;
    }
    if (!std::isfinite(value->number)) {
        error = std::string("field '") + key + "' is not finite";
        return false;
    }
    available = true;
    out = value->number;
    return true;
}

bool readBoolField(const Value& object, const char* key, bool& out, std::string& error) {
    const Value* value = object.find(key);
    if (value == nullptr) return true;
    if (!value->isBool()) {
        error = std::string("field '") + key + "' must be a boolean";
        return false;
    }
    out = value->boolean;
    return true;
}

bool readCountField(const Value& object, const char* key, uint64_t& out,
                    std::string& error) {
    const Value* value = object.find(key);
    if (value == nullptr) return true;
    // The field VALUE is inspected here, not the parent object: `integerOr`
    // looks up a key inside a value, which would silently ignore the field this
    // function was asked to read.
    if (!value->isNumber() || !std::isfinite(value->number)) {
        error = std::string("field '") + key + "' must be a non-negative integer";
        return false;
    }
    const double rounded = std::floor(value->number);
    if (rounded != value->number || rounded < 0.0 ||
        rounded > static_cast<double>(std::numeric_limits<uint64_t>::max())) {
        error = std::string("field '") + key + "' must be a non-negative integer";
        return false;
    }
    out = static_cast<uint64_t>(rounded);
    return true;
}

// ---------------------------------------------------------------------------
// Metadata (de)serialization
// ---------------------------------------------------------------------------

void writeMetadata(std::ostringstream& out, const BenchmarkMetadata& metadata) {
    out << "  \"metadata\": {\n";
    out << "    \"schema\": " << metadata.schemaVersion << ",\n";
    out << "    \"provenance\": \"" << provenanceId(metadata.provenance) << "\",\n";
    out << "    \"run_id\": " << stringOrNull(metadata.runId) << ",\n";
    out << "    \"apex_version\": " << stringOrNull(metadata.apexVersion) << ",\n";
    out << "    \"package_sha256\": " << stringOrNull(metadata.packageSha256) << ",\n";
    out << "    \"commit\": " << stringOrNull(metadata.commitSha) << ",\n";
    out << "    \"game_version\": " << stringOrNull(metadata.gameVersion) << ",\n";
    out << "    \"geode_version\": " << stringOrNull(metadata.geodeVersion) << ",\n";
    out << "    \"os_name\": " << stringOrNull(metadata.osName) << ",\n";
    out << "    \"os_version\": " << stringOrNull(metadata.osVersion) << ",\n";
    out << "    \"device_model\": " << stringOrNull(metadata.deviceModel) << ",\n";
    out << "    \"architecture\": " << stringOrNull(metadata.architecture) << ",\n";
    out << "    \"graphics_api\": " << stringOrNull(metadata.graphicsApi) << ",\n";
    out << "    \"target_fps\": "
        << numberOrNull(metadata.targetFpsAvailable, metadata.targetFps, 2) << ",\n";
    out << "    \"operating_mode\": " << stringOrNull(metadata.operatingMode) << ",\n";
    out << "    \"profile\": " << stringOrNull(metadata.profile) << ",\n";
    out << "    \"workload\": " << stringOrNull(metadata.workload) << ",\n";
    out << "    \"active_optimizations\": [";
    for (size_t i = 0; i < metadata.activeOptimizations.size(); ++i) {
        if (i) out << ", ";
        out << quoted(metadata.activeOptimizations[i]);
    }
    out << "],\n";
    out << "    \"benchmark_recording_enabled\": "
        << json::boolean(metadata.benchmarkRecordingEnabled) << ",\n";
    out << "    \"capabilities\": " << stringOrNull(metadata.capabilities) << ",\n";
    out << "    \"started_at_utc\": " << stringOrNull(metadata.startedAtUtc) << ",\n";
    out << "    \"ended_at_utc\": " << stringOrNull(metadata.endedAtUtc) << ",\n";
    out << "    \"monotonic_duration_ms\": "
        << numberOrNull(metadata.monotonicDurationAvailable, metadata.monotonicDurationMs, 3)
        << ",\n";
    out << "    \"complete\": " << json::boolean(metadata.complete) << ",\n";
    out << "    \"truncated\": " << json::boolean(metadata.truncated) << ",\n";
    out << "    \"frames\": " << metadata.frames << ",\n";
    out << "    \"offered_frames\": " << metadata.offeredFrames << ",\n";
    out << "    \"overflow_dropped_frames\": " << metadata.overflowDroppedFrames << ",\n";
    out << "    \"invalid_samples\": " << metadata.invalidSamples << ",\n";
    out << "    \"incidents_dropped\": " << metadata.incidentsDropped << ",\n";
    out << "    \"thermal_start\": " << quoted(metadata.thermalStart) << ",\n";
    out << "    \"thermal_end\": " << quoted(metadata.thermalEnd) << ",\n";
    out << "    \"scenario_label\": " << stringOrNull(metadata.scenarioLabel) << ",\n";
    out << "    \"level_fingerprint\": " << stringOrNull(metadata.levelFingerprint) << ",\n";
    out << "    \"start_position\": "
        << (metadata.startPosition >= 0 ? std::to_string(metadata.startPosition)
                                        : std::string("null"))
        << ",\n";
    out << "    \"description\": " << stringOrNull(metadata.description) << ",\n";
    out << "    \"background_apps\": " << stringOrNull(metadata.backgroundApps) << ",\n";
    out << "    \"power_mode\": " << stringOrNull(metadata.powerMode) << ",\n";
    out << "    \"sealed\": " << json::boolean(metadata.sealed) << "\n";
    out << "  },\n";
}

bool readMetadata(const Value& object, BenchmarkMetadata& metadata, std::string& error) {
    if (!object.isObject()) {
        error = "metadata must be an object";
        return false;
    }

    long long schema = kBenchmarkSchemaVersion;
    const Value* schemaValue = object.find("schema");
    if (schemaValue != nullptr) {
        if (!object.integerOr("schema", schema) || schema <= 0) {
            error = "metadata schema must be a positive integer";
            return false;
        }
        if (schema > kBenchmarkSchemaVersion) {
            error = "metadata schema is newer than this build understands";
            return false;
        }
    }
    metadata.schemaVersion = static_cast<int>(schema);

    const std::string provenance = object.stringOr("provenance", "internal_capture");
    if (provenance == "internal_capture") {
        metadata.provenance = RunProvenance::InternalCapture;
    } else if (provenance == "external_raw_samples") {
        metadata.provenance = RunProvenance::ExternalRawSamples;
    } else if (provenance == "external_aggregate") {
        metadata.provenance = RunProvenance::ExternalAggregate;
    } else {
        error = "unknown provenance '" + provenance + "'";
        return false;
    }

    if (!requireStringField(object, "run_id", metadata.runId, error)) return false;
    if (!readStringField(object, "apex_version", metadata.apexVersion, error)) return false;
    if (!readStringField(object, "package_sha256", metadata.packageSha256, error)) {
        return false;
    }
    if (!readStringField(object, "commit", metadata.commitSha, error)) return false;
    if (!readStringField(object, "game_version", metadata.gameVersion, error)) return false;
    if (!readStringField(object, "geode_version", metadata.geodeVersion, error)) return false;
    if (!readStringField(object, "os_name", metadata.osName, error)) return false;
    if (!readStringField(object, "os_version", metadata.osVersion, error)) return false;
    if (!readStringField(object, "device_model", metadata.deviceModel, error)) return false;
    if (!readStringField(object, "architecture", metadata.architecture, error)) return false;
    if (!readStringField(object, "graphics_api", metadata.graphicsApi, error)) return false;
    if (!readNumberField(object, "target_fps", metadata.targetFpsAvailable,
                         metadata.targetFps, error)) {
        return false;
    }
    if (!readStringField(object, "operating_mode", metadata.operatingMode, error)) {
        return false;
    }
    if (!readStringField(object, "profile", metadata.profile, error)) return false;
    if (!readStringField(object, "workload", metadata.workload, error)) return false;
    if (!readBoolField(object, "benchmark_recording_enabled",
                       metadata.benchmarkRecordingEnabled, error)) {
        return false;
    }
    if (!readStringField(object, "capabilities", metadata.capabilities, error)) return false;
    if (!readStringField(object, "started_at_utc", metadata.startedAtUtc, error)) return false;
    if (!readStringField(object, "ended_at_utc", metadata.endedAtUtc, error)) return false;
    if (!readNumberField(object, "monotonic_duration_ms",
                         metadata.monotonicDurationAvailable, metadata.monotonicDurationMs,
                         error)) {
        return false;
    }
    if (!readBoolField(object, "complete", metadata.complete, error)) return false;
    if (!readBoolField(object, "truncated", metadata.truncated, error)) return false;
    if (!readCountField(object, "frames", metadata.frames, error)) return false;
    if (!readCountField(object, "offered_frames", metadata.offeredFrames, error)) return false;
    if (!readCountField(object, "overflow_dropped_frames", metadata.overflowDroppedFrames,
                        error)) {
        return false;
    }
    if (!readCountField(object, "invalid_samples", metadata.invalidSamples, error)) {
        return false;
    }
    if (!readCountField(object, "incidents_dropped", metadata.incidentsDropped, error)) {
        return false;
    }
    if (!readStringField(object, "thermal_start", metadata.thermalStart, error)) return false;
    if (!readStringField(object, "thermal_end", metadata.thermalEnd, error)) return false;
    if (!readStringField(object, "scenario_label", metadata.scenarioLabel, error)) {
        return false;
    }
    if (!readStringField(object, "level_fingerprint", metadata.levelFingerprint, error)) {
        return false;
    }
    if (!readStringField(object, "description", metadata.description, error)) return false;
    if (!readStringField(object, "background_apps", metadata.backgroundApps, error)) {
        return false;
    }
    if (!readStringField(object, "power_mode", metadata.powerMode, error)) return false;
    if (!readBoolField(object, "sealed", metadata.sealed, error)) return false;

    const Value* position = object.find("start_position");
    if (position != nullptr && !position->isNull()) {
        long long parsed = -1;
        if (!object.integerOr("start_position", parsed) || parsed < 0) {
            error = "start_position must be null (unavailable) or a non-negative integer";
            return false;
        }
        metadata.startPosition = parsed;
    }

    const Value* active = object.find("active_optimizations");
    if (active != nullptr) {
        if (!active->isArray()) {
            error = "active_optimizations must be an array of strings";
            return false;
        }
        for (const Value& entry : active->array) {
            if (!entry.isString()) {
                error = "active_optimizations must be an array of strings";
                return false;
            }
            metadata.activeOptimizations.push_back(entry.text);
        }
    }
    return true;
}

// ---------------------------------------------------------------------------
// Incidents
// ---------------------------------------------------------------------------

const char* severityFromId(const std::string& id) {
    // Only used for validation; the enum is parsed below.
    if (id == "info" || id == "warning" || id == "severe") return "ok";
    return nullptr;
}

bool parseIncidentType(const std::string& id, IncidentType& out) {
    for (size_t i = 0; i < kIncidentTypeCount; ++i) {
        if (id == incidentTypeId(static_cast<IncidentType>(i))) {
            out = static_cast<IncidentType>(i);
            return true;
        }
    }
    return false;
}

bool parseSeverity(const std::string& id, IncidentSeverity& out) {
    if (severityFromId(id) == nullptr) return false;
    if (id == "info") out = IncidentSeverity::Info;
    else if (id == "warning") out = IncidentSeverity::Warning;
    else out = IncidentSeverity::Severe;
    return true;
}

bool parseAttribution(const std::string& id, IncidentAttribution& out) {
    if (id == "unknown") out = IncidentAttribution::Unknown;
    else if (id == "correlated") out = IncidentAttribution::Correlated;
    else if (id == "confirmed") out = IncidentAttribution::Confirmed;
    else return false;
    return true;
}

bool parseSubsystem(const std::string& id, Subsystem& out) {
    if (id == "unknown") {
        out = Subsystem::Count;
        return true;
    }
    for (size_t i = 0; i < kSubsystemCount; ++i) {
        if (id == subsystemName(static_cast<Subsystem>(i))) {
            out = static_cast<Subsystem>(i);
            return true;
        }
    }
    return false;
}

void writeIncident(std::ostringstream& out, const SpikeIncident& incident) {
    out << "{\"incident_id\": " << incident.incidentId
        << ", \"type\": \"" << incidentTypeId(incident.type) << "\""
        << ", \"severity\": \"" << incidentSeverityId(incident.severity) << "\""
        << ", \"attribution\": \"" << incidentAttributionId(incident.attribution) << "\""
        << ", \"subsystem\": \""
        << (incident.subsystem == Subsystem::Count ? "unknown"
                                                    : subsystemName(incident.subsystem))
        << "\""
        << ", \"frame_index\": " << incident.frameIndex
        << ", \"elapsed_ms\": " << json::number(incident.elapsedMs, 3)
        << ", \"frame_ms\": " << json::number(incident.frameMs, 3)
        << ", \"frame_budget_ms\": " << json::number(incident.frameBudgetMs, 4)
        << ", \"threshold_ms\": " << json::number(incident.thresholdMs, 3)
        << ", \"measured_ms\": "
        << numberOrNull(incident.measuredAvailable, incident.measuredMs, 4) << "}";
}

bool readIncident(const Value& object, SpikeIncident& incident, std::string& error) {
    if (!object.isObject()) {
        error = "each incident must be an object";
        return false;
    }
    if (!readCountField(object, "incident_id", incident.incidentId, error)) return false;
    if (!readCountField(object, "frame_index", incident.frameIndex, error)) return false;

    const std::string type = object.stringOr("type", "frame_time_spike");
    if (!parseIncidentType(type, incident.type)) {
        error = "unknown incident type '" + type + "'";
        return false;
    }
    const std::string severity = object.stringOr("severity", "info");
    if (!parseSeverity(severity, incident.severity)) {
        error = "unknown incident severity '" + severity + "'";
        return false;
    }
    const std::string attribution = object.stringOr("attribution", "unknown");
    if (!parseAttribution(attribution, incident.attribution)) {
        error = "unknown incident attribution '" + attribution + "'";
        return false;
    }
    const std::string subsystem = object.stringOr("subsystem", "unknown");
    if (!parseSubsystem(subsystem, incident.subsystem)) {
        error = "unknown incident subsystem '" + subsystem + "'";
        return false;
    }

    bool available = false;
    if (!readNumberField(object, "elapsed_ms", available, incident.elapsedMs, error)) {
        return false;
    }
    if (!readNumberField(object, "frame_ms", available, incident.frameMs, error)) return false;
    if (!readNumberField(object, "frame_budget_ms", available, incident.frameBudgetMs,
                         error)) {
        return false;
    }
    if (!readNumberField(object, "threshold_ms", available, incident.thresholdMs, error)) {
        return false;
    }
    if (!readNumberField(object, "measured_ms", incident.measuredAvailable,
                         incident.measuredMs, error)) {
        return false;
    }
    if (incident.frameMs < 0.0 || incident.frameBudgetMs < 0.0 ||
        incident.thresholdMs < 0.0 || incident.measuredMs < 0.0) {
        error = "an incident duration cannot be negative";
        return false;
    }
    return true;
}

// ---------------------------------------------------------------------------
// Record body
// ---------------------------------------------------------------------------

void writeRecord(std::ostringstream& out, const RunRecord& record, const char* indent) {
    const std::string pad(indent);
    out << pad << "{\n";
    out << pad << "  \"schema\": " << kBenchmarkSchemaVersion << ",\n";
    out << pad << "  \"provenance\": \"" << provenanceId(record.metadata.provenance)
        << "\",\n";
    // writeMetadata indents with two spaces; records inside a campaign are
    // emitted at the same level, so nested JSON stays valid even though it is
    // not pretty-printed per depth.
    writeMetadata(out, record.metadata);

    out << pad << "  \"summary\": {\n";
    out << pad << "    \"has_frame_statistics\": "
        << json::boolean(record.hasFrameStatistics) << ",\n";
    out << pad << "    \"has_ordered_statistics\": "
        << json::boolean(record.hasOrderedStatistics) << ",\n";
    out << pad << "    \"has_incident_counts\": "
        << json::boolean(record.hasIncidentCounts) << ",\n";
    out << pad << "    \"frames\": " << record.frames << ",\n";
    out << pad << "    \"duration_ms\": " << json::number(record.durationMs, 3) << ",\n";
    out << pad << "    \"average_frame_ms\": " << json::number(record.averageMs, 4)
        << ",\n";
    out << pad << "    \"median_frame_ms\": " << json::number(record.medianMs, 4) << ",\n";
    out << pad << "    \"p90_frame_ms\": " << json::number(record.p90Ms, 4) << ",\n";
    out << pad << "    \"p95_frame_ms\": " << json::number(record.p95Ms, 4) << ",\n";
    out << pad << "    \"p99_frame_ms\": " << json::number(record.p99Ms, 4) << ",\n";
    out << pad << "    \"p999_frame_ms\": " << json::number(record.p999Ms, 4) << ",\n";
    out << pad << "    \"p999_reliable\": " << json::boolean(record.p999Reliable) << ",\n";
    out << pad << "    \"min_frame_ms\": " << json::number(record.minMs, 4) << ",\n";
    out << pad << "    \"max_frame_ms\": " << json::number(record.maxMs, 4) << ",\n";
    out << pad << "    \"stddev_frame_ms\": "
        << json::number(record.standardDeviationMs, 4) << ",\n";
    out << pad << "    \"average_fps\": " << json::number(record.averageFps, 3) << ",\n";
    out << pad << "    \"cpu_callback\": "
        << (record.hasCpuCallback
                ? "{\"average_ms\": " + json::number(record.cpuCallbackAverageMs, 4) +
                      ", \"p95_ms\": " + json::number(record.cpuCallbackP95Ms, 4) +
                      ", \"samples\": " + std::to_string(record.cpuCallbackSamples) + "}"
                : std::string("null"))
        << ",\n";
    out << pad << "    \"recorder_overhead\": "
        << (record.hasRecorderOverhead
                ? "{\"average_ms\": " +
                      json::number(record.recorderOverheadAverageMs, 6) +
                      ", \"max_ms\": " +
                      json::number(record.recorderOverheadMaxMs, 6) + "}"
                : std::string("null"))
        << ",\n";
    out << pad << "    \"incidents_captured\": " << record.incidentsCaptured << ",\n";
    out << pad << "    \"incidents_dropped\": " << record.incidentsDropped << "\n";
    out << pad << "  },\n";

    out << pad << "  \"thresholds\": [";
    for (size_t i = 0; i < kRunThresholds.size(); ++i) {
        if (i) out << ", ";
        out << "{\"at_ms\": " << json::number(kRunThresholds[i], 2)
            << ", \"count\": " << record.thresholdCounts[i]
            << ", \"per_1000_frames\": " << json::number(record.thresholdPer1000[i], 4)
            << "}";
    }
    out << "],\n";

    out << pad << "  \"incident_type_counts\": {";
    {
        bool first = true;
        for (size_t i = 0; i < kIncidentTypeCount; ++i) {
            if (record.incidentTypeCounts[i] == 0) continue;
            if (!first) out << ", ";
            first = false;
            out << "\"" << incidentTypeId(static_cast<IncidentType>(i))
                << "\": " << record.incidentTypeCounts[i];
        }
    }
    out << "},\n";

    out << pad << "  \"subsystems\": {";
    {
        bool first = true;
        for (size_t i = 0; i < kSubsystemCount; ++i) {
            const SubsystemSummary& summary = record.subsystems[i];
            if (!summary.available) continue;
            if (!first) out << ", ";
            first = false;
            out << "\"" << subsystemName(static_cast<Subsystem>(i)) << "\": {"
                << "\"samples\": " << summary.samples
                << ", \"total_samples\": " << summary.totalSamples
                << ", \"average_ms\": " << json::number(summary.averageMs, 6)
                << ", \"p95_ms\": " << json::number(summary.p95Ms, 6)
                << ", \"p99_ms\": " << json::number(summary.p99Ms, 6)
                << ", \"max_ms\": " << json::number(summary.maxMs, 6) << "}";
        }
    }
    out << "},\n";

    out << pad << "  \"incidents\": [";
    for (size_t i = 0; i < record.incidents.size(); ++i) {
        if (i) out << ", ";
        writeIncident(out, record.incidents[i]);
    }
    out << "]\n";
    out << pad << "}";
}

bool readRecord(const Value& root, RunRecord& out, std::string& error) {
    if (!root.isObject()) {
        error = "a run record must be a JSON object";
        return false;
    }
    const Value* metadata = root.find("metadata");
    if (metadata == nullptr) {
        error = "record has no metadata object";
        return false;
    }
    if (!readMetadata(*metadata, out.metadata, error)) return false;

    if (const Value* summary = root.find("summary")) {
        if (!summary->isObject()) {
            error = "summary must be an object";
            return false;
        }
        if (!readBoolField(*summary, "has_frame_statistics", out.hasFrameStatistics,
                           error)) {
            return false;
        }
        if (!readBoolField(*summary, "has_ordered_statistics", out.hasOrderedStatistics,
                           error)) {
            return false;
        }
        if (!readBoolField(*summary, "has_incident_counts", out.hasIncidentCounts,
                           error)) {
            return false;
        }
        if (!readCountField(*summary, "frames", out.frames, error)) return false;
        if (!readBoolField(*summary, "p999_reliable", out.p999Reliable, error)) {
            return false;
        }
        struct NumberField {
            const char* key;
            double* target;
        };
        const NumberField fields[] = {
            {"duration_ms", &out.durationMs},
            {"average_frame_ms", &out.averageMs},
            {"median_frame_ms", &out.medianMs},
            {"p90_frame_ms", &out.p90Ms},
            {"p95_frame_ms", &out.p95Ms},
            {"p99_frame_ms", &out.p99Ms},
            {"p999_frame_ms", &out.p999Ms},
            {"min_frame_ms", &out.minMs},
            {"max_frame_ms", &out.maxMs},
            {"stddev_frame_ms", &out.standardDeviationMs},
            {"average_fps", &out.averageFps},
        };
        for (const NumberField& field : fields) {
            bool available = false;
            double value = 0.0;
            if (!readNumberField(*summary, field.key, available, value, error)) return false;
            if (available) {
                if (value < 0.0) {
                    error = std::string("summary field '") + field.key + "' is negative";
                    return false;
                }
                *field.target = value;
            }
        }

        if (const Value* callback = summary->find("cpu_callback")) {
            if (!callback->isNull()) {
                if (!callback->isObject()) {
                    error = "cpu_callback must be an object or null";
                    return false;
                }
                out.hasCpuCallback = true;
                bool available = false;
                if (!readNumberField(*callback, "average_ms", available,
                                     out.cpuCallbackAverageMs, error)) {
                    return false;
                }
                if (!readNumberField(*callback, "p95_ms", available, out.cpuCallbackP95Ms,
                                     error)) {
                    return false;
                }
                if (!readCountField(*callback, "samples", out.cpuCallbackSamples, error)) {
                    return false;
                }
            }
        }
        if (const Value* overhead = summary->find("recorder_overhead")) {
            if (!overhead->isNull()) {
                if (!overhead->isObject()) {
                    error = "recorder_overhead must be an object or null";
                    return false;
                }
                out.hasRecorderOverhead = true;
                bool available = false;
                if (!readNumberField(*overhead, "average_ms", available,
                                     out.recorderOverheadAverageMs, error)) {
                    return false;
                }
                if (!readNumberField(*overhead, "max_ms", available,
                                     out.recorderOverheadMaxMs, error)) {
                    return false;
                }
            }
        }
        if (!readCountField(*summary, "incidents_captured", out.incidentsCaptured, error)) {
            return false;
        }
        if (!readCountField(*summary, "incidents_dropped", out.incidentsDropped, error)) {
            return false;
        }
    }

    if (const Value* thresholds = root.find("thresholds")) {
        if (!thresholds->isArray()) {
            error = "thresholds must be an array";
            return false;
        }
        for (const Value& entry : thresholds->array) {
            if (!entry.isObject()) {
                error = "each threshold must be an object";
                return false;
            }
            const double at = entry.numberOr("at_ms", -1.0);
            uint64_t count = 0;
            double per1000 = 0.0;
            if (!readCountField(entry, "count", count, error)) return false;
            bool available = false;
            if (!readNumberField(entry, "per_1000_frames", available, per1000, error)) {
                return false;
            }
            for (size_t i = 0; i < kRunThresholds.size(); ++i) {
                if (std::fabs(kRunThresholds[i] - at) < 0.005) {
                    out.thresholdCounts[i] = count;
                    out.thresholdPer1000[i] = per1000;
                    break;
                }
            }
        }
    }

    if (const Value* types = root.find("incident_type_counts")) {
        if (!types->isObject()) {
            error = "incident_type_counts must be an object";
            return false;
        }
        for (size_t i = 0; i < kIncidentTypeCount; ++i) {
            const char* id = incidentTypeId(static_cast<IncidentType>(i));
            if (types->find(id) == nullptr) continue;
            uint64_t value = 0;
            if (!readCountField(*types, id, value, error)) return false;
            out.incidentTypeCounts[i] = value;
        }
    }

    if (const Value* subsystems = root.find("subsystems")) {
        if (!subsystems->isObject()) {
            error = "subsystems must be an object";
            return false;
        }
        for (size_t i = 0; i < kSubsystemCount; ++i) {
            const char* id = subsystemName(static_cast<Subsystem>(i));
            const Value* entry = subsystems->find(id);
            if (entry == nullptr) continue;
            if (!entry->isObject()) {
                error = std::string("subsystem '") + id + "' must be an object";
                return false;
            }
            SubsystemSummary summary;
            summary.available = true;
            uint64_t total = 0;
            uint64_t samples = 0;
            if (!readCountField(*entry, "total_samples", total, error)) return false;
            if (!readCountField(*entry, "samples", samples, error)) return false;
            summary.totalSamples = total;
            summary.samples = static_cast<size_t>(samples);
            bool available = false;
            const char* keys[] = {"average_ms", "p95_ms", "p99_ms", "max_ms"};
            double* targets[] = {&summary.averageMs, &summary.p95Ms, &summary.p99Ms,
                                 &summary.maxMs};
            for (size_t k = 0; k < 4; ++k) {
                if (!readNumberField(*entry, keys[k], available, *targets[k], error)) {
                    return false;
                }
                if (*targets[k] < 0.0) {
                    error = std::string("subsystem field '") + keys[k] + "' is negative";
                    return false;
                }
            }
            if (summary.samples > kSubsystemSampleCapacity) {
                error = std::string("subsystem '") + id +
                        "' reports more percentile samples than the ring holds";
                return false;
            }
            out.subsystems[i] = summary;
        }
    }

    if (const Value* incidents = root.find("incidents")) {
        if (!incidents->isArray()) {
            error = "incidents must be an array";
            return false;
        }
        if (incidents->array.size() > kMaxStoredIncidents) {
            error = "incident list is larger than the stored-record limit";
            return false;
        }
        for (const Value& entry : incidents->array) {
            SpikeIncident incident;
            if (!readIncident(entry, incident, error)) return false;
            out.incidents.push_back(incident);
        }
    }

    const auto issues = out.validate();
    if (!issues.empty()) {
        error = "record rejected: " + issues.front();
        return false;
    }
    return true;
}

// ---------------------------------------------------------------------------
// Text helpers
// ---------------------------------------------------------------------------

void appendRunText(std::ostringstream& out, const Campaign& campaign,
                   const RunRecord& run, size_t index) {
    const BenchmarkMetadata& metadata = run.metadata;
    out << "RUN " << (index + 1) << " / " << campaign.runs.size() << "  "
        << (metadata.runId.empty() ? "(no id)" : metadata.runId) << "\n";
    out << "  provenance: " << provenanceLabel(metadata.provenance) << "\n";
    out << "  build: apex " << (metadata.apexVersion.empty() ? "UNAVAILABLE" : metadata.apexVersion)
        << "  gd " << (metadata.gameVersion.empty() ? "UNAVAILABLE" : metadata.gameVersion)
        << "  geode "
        << (metadata.geodeVersion.empty() ? "UNAVAILABLE" : metadata.geodeVersion) << "\n";
    out << "  device: "
        << (metadata.deviceModel.empty() ? "UNAVAILABLE" : metadata.deviceModel) << "  os "
        << (metadata.osName.empty() ? "UNAVAILABLE" : metadata.osName) << " "
        << (metadata.osVersion.empty() ? "" : metadata.osVersion) << "\n";
    out << "  arch: "
        << (metadata.architecture.empty() ? "UNAVAILABLE" : metadata.architecture)
        << "  graphics api: "
        << (metadata.graphicsApi.empty() ? "UNAVAILABLE" : metadata.graphicsApi) << "\n";
    out << "  mode: "
        << (metadata.operatingMode.empty() ? "UNAVAILABLE" : metadata.operatingMode)
        << "  profile: " << (metadata.profile.empty() ? "UNAVAILABLE" : metadata.profile)
        << "\n";
    out << "  workload: "
        << (metadata.workload.empty() ? "UNAVAILABLE" : metadata.workload) << "\n";
    out << "  active optimisations: ";
    if (metadata.activeOptimizations.empty()) {
        out << "none";
    } else {
        for (size_t i = 0; i < metadata.activeOptimizations.size(); ++i) {
            if (i) out << ", ";
            out << metadata.activeOptimizations[i];
        }
    }
    out << "\n";
    out << "  capabilities: "
        << (metadata.capabilities.empty() ? "UNAVAILABLE" : metadata.capabilities) << "\n";
    out << "  scenario: "
        << (metadata.scenarioLabel.empty() ? "UNAVAILABLE" : metadata.scenarioLabel) << "\n";
    out << "  description: "
        << (metadata.description.empty() ? "not recorded" : metadata.description) << "\n";
    out << "  thermal: start " << metadata.thermalStart << ", end " << metadata.thermalEnd
        << "\n";
    out << "  started: "
        << (metadata.startedAtUtc.empty() ? "UNAVAILABLE" : metadata.startedAtUtc)
        << "  ended: " << (metadata.endedAtUtc.empty() ? "UNAVAILABLE" : metadata.endedAtUtc)
        << "\n";
    out << "  monotonic duration: "
        << (metadata.monotonicDurationAvailable
                ? json::number(metadata.monotonicDurationMs / 1000.0, 3) + " s"
                : std::string("UNAVAILABLE"))
        << "\n";
    out << "  complete: " << (metadata.complete ? "yes" : "NO")
        << "  truncated: " << (metadata.truncated ? "yes" : "no")
        << "  frames: " << metadata.frames << " offered: " << metadata.offeredFrames
        << " overflow-dropped: " << metadata.overflowDroppedFrames
        << " invalid: " << metadata.invalidSamples << "\n";

    if (!run.hasFrameStatistics) {
        out << "  frame statistics: UNAVAILABLE (this record carries no frame samples)\n";
        return;
    }
    out << "  frame ms: avg " << json::number(run.averageMs, 3) << " median "
        << json::number(run.medianMs, 3) << " p90 " << json::number(run.p90Ms, 3)
        << " p95 " << json::number(run.p95Ms, 3) << " p99 " << json::number(run.p99Ms, 3)
        << " p99.9 " << json::number(run.p999Ms, 3) << " worst "
        << json::number(run.maxMs, 3) << " sd " << json::number(run.standardDeviationMs, 3)
        << "\n";
    if (!run.p999Reliable) {
        out << "  p99.9: UNRELIABLE - " << run.frames << " frames (the value above is the "
                                                          "worst frame)\n";
    }
    out << "  average fps: " << json::number(run.averageFps, 2) << "  target: "
        << (metadata.targetFpsAvailable ? json::number(metadata.targetFps, 2)
                                        : std::string("UNAVAILABLE"))
        << "\n";
    for (size_t i = 0; i < kRunThresholds.size(); ++i) {
        out << "  >= " << json::number(kRunThresholds[i], 2) << " ms: "
            << run.thresholdCounts[i] << " (" << json::number(run.thresholdPer1000[i], 2)
            << "/1000 frames)\n";
    }
    if (run.hasCpuCallback) {
        out << "  cpu callback ms: avg " << json::number(run.cpuCallbackAverageMs, 3)
            << " p95 " << json::number(run.cpuCallbackP95Ms, 3) << " over "
            << run.cpuCallbackSamples << " sample(s)\n";
    } else {
        out << "  cpu callback: UNAVAILABLE\n";
    }
    if (run.hasRecorderOverhead) {
        out << "  recorder overhead ms: avg "
            << json::number(run.recorderOverheadAverageMs, 5) << " max "
            << json::number(run.recorderOverheadMaxMs, 5) << "\n";
    } else {
        out << "  recorder overhead: not measured\n";
    }
    out << "  subsystems:\n";
    bool any = false;
    for (size_t i = 0; i < kSubsystemCount; ++i) {
        const SubsystemSummary& summary = run.subsystems[i];
        if (!summary.available) continue;
        any = true;
        out << "    " << subsystemName(static_cast<Subsystem>(i)) << " ms: avg "
            << json::number(summary.averageMs, 4) << " p95 "
            << json::number(summary.p95Ms, 4) << " p99 " << json::number(summary.p99Ms, 4)
            << " max " << json::number(summary.maxMs, 4) << " samples "
            << summary.totalSamples << " (percentiles from " << summary.samples << ")\n";
    }
    if (!any) out << "    UNAVAILABLE (no subsystem was timed in this run)\n";

    out << "  incidents: captured " << run.incidentsCaptured << ", dropped "
        << run.incidentsDropped << "\n";
    for (size_t i = 0; i < kIncidentTypeCount; ++i) {
        if (run.incidentTypeCounts[i] == 0) continue;
        out << "    " << incidentTypeId(static_cast<IncidentType>(i)) << ": "
            << run.incidentTypeCounts[i] << "\n";
    }
    if (run.incidentsDropped > 0) {
        out << "    WARNING: incident data was truncated; this is not a clean capture\n";
    }
    if (run.incidents.empty()) {
        out << "    (no incident record retained)\n";
    } else {
        out << "    retained incidents (id, frame, elapsed, ms, type, attribution, cause):\n";
        for (const SpikeIncident& incident : run.incidents) {
            out << "      #" << incident.incidentId << "  frame " << incident.frameIndex
                << "  t+" << json::number(incident.elapsedMs / 1000.0, 2) << "s  "
                << json::number(incident.frameMs, 2) << " ms  "
                << incidentTypeId(incident.type) << "  "
                << incidentAttributionId(incident.attribution) << "  "
                << (incident.subsystem == Subsystem::Count
                        ? "unknown"
                        : subsystemName(incident.subsystem));
            if (incident.measuredAvailable) {
                out << " (" << json::number(incident.measuredMs, 3) << " ms)";
            }
            out << "\n";
        }
    }
}

} // namespace

// ---------------------------------------------------------------------------
// RunRecord
// ---------------------------------------------------------------------------

RunRecord RunRecord::fromRecorder(const BenchmarkRecorder& recorder,
                                  const BenchmarkMetadata& metadata) {
    RunRecord record;
    record.metadata = metadata;
    if (!recorder.hasResult()) return record;

    const BenchmarkRecorder::Stats& stats = recorder.stats();
    record.frames = stats.frames;
    record.durationMs = stats.durationMs;
    record.averageMs = stats.averageMs;
    record.medianMs = stats.medianMs;
    record.p90Ms = stats.p90Ms;
    record.p95Ms = stats.p95Ms;
    record.p99Ms = stats.p99Ms;
    record.p999Ms = stats.p999Ms;
    record.p999Reliable = stats.p999Reliable;
    record.minMs = stats.minMs;
    record.maxMs = stats.maxMs;
    record.standardDeviationMs = stats.standardDeviationMs;
    record.averageFps = stats.averageFps;
    record.hasFrameStatistics = stats.hasData;
    record.hasOrderedStatistics = stats.hasData;
    record.hasIncidentCounts = true;

    record.thresholdCounts[0] = stats.thresholds.fine[0];
    record.thresholdCounts[1] = stats.thresholds.fine[1];
    record.thresholdCounts[2] = stats.thresholds.absolute[0];
    record.thresholdCounts[3] = stats.thresholds.absolute[1];
    record.thresholdCounts[4] = stats.thresholds.absolute[2];
    record.thresholdCounts[5] = stats.thresholds.absolute[3];

    record.thresholdPer1000[0] = stats.thresholds.finePer1000Frames[0];
    record.thresholdPer1000[1] = stats.thresholds.finePer1000Frames[1];
    record.thresholdPer1000[2] = stats.thresholds.per1000Frames[0];
    record.thresholdPer1000[3] = stats.thresholds.per1000Frames[1];
    record.thresholdPer1000[4] = stats.thresholds.per1000Frames[2];
    record.thresholdPer1000[5] = stats.thresholds.per1000Frames[3];

    record.hasCpuCallback = stats.hasCpuCallback;
    record.cpuCallbackSamples = stats.cpuCallbackSamples;
    record.cpuCallbackAverageMs = stats.averageCpuCallbackMs;
    record.cpuCallbackP95Ms = stats.p95CpuCallbackMs;

    record.hasRecorderOverhead = stats.hasOwnOverhead;
    record.recorderOverheadAverageMs = stats.averageOwnOverheadMs;
    record.recorderOverheadMaxMs = stats.maxOwnOverheadMs;

    record.incidentsCaptured = stats.incidents;
    record.incidentsDropped = stats.incidentsDropped;
    record.incidentTypeCounts = stats.incidentTypeCounts;
    record.subsystems = stats.subsystems;

    const auto& incidents = recorder.incidents();
    record.incidents.reserve(std::min(incidents.size(), kMaxStoredIncidents));
    for (size_t i = 0; i < incidents.size() && i < kMaxStoredIncidents; ++i) {
        record.incidents.push_back(incidents[i]);
    }

    // The metadata's capture block is filled from the recorder so the two
    // cannot disagree about how many frames were recorded.
    record.metadata.frames = stats.frames;
    record.metadata.offeredFrames = stats.offeredFrames;
    record.metadata.overflowDroppedFrames = stats.overflowDroppedFrames;
    record.metadata.invalidSamples = stats.rejectedInvalidFrames;
    record.metadata.incidentsDropped = stats.incidentsDropped;
    record.metadata.complete = stats.complete;
    record.metadata.truncated = stats.truncated;
    record.metadata.runId = recorder.runId();
    if (record.metadata.apexVersion.empty() && !recorder.config().label.empty()) {
        // The label is not a version; leave apex_version unavailable rather than
        // inventing one from it.
    }
    return record;
}

uint64_t RunRecord::incidentCount(IncidentType type) const {
    const size_t index = static_cast<size_t>(type);
    if (index >= kIncidentTypeCount) return 0;
    return incidentTypeCounts[index];
}

double RunRecord::incidentRatePerMinute(IncidentType type) const {
    if (!(durationMs > 0.0)) return 0.0;
    return static_cast<double>(incidentCount(type)) * 60000.0 / durationMs;
}

std::vector<std::string> RunRecord::validate() const {
    std::vector<std::string> issues = metadata.validate();
    if (metadata.runId.empty()) issues.emplace_back("run id is empty");
    if (hasFrameStatistics && frames == 0) {
        issues.emplace_back("a record with frame statistics has no frames");
    }
    if (incidents.size() > kMaxStoredIncidents) {
        issues.emplace_back("incident list exceeds the stored limit");
    }
    for (size_t i = 0; i < kRunThresholds.size(); ++i) {
        if (thresholdCounts[i] > frames) {
            issues.emplace_back("a threshold count exceeds the frame count");
            break;
        }
        if (!(thresholdPer1000[i] >= 0.0)) {
            issues.emplace_back("a threshold rate is negative");
            break;
        }
    }
    if (hasFrameStatistics) {
        if (!(durationMs >= 0.0) || !(averageMs >= 0.0) || !(minMs >= 0.0) ||
            !(maxMs >= 0.0) || !(standardDeviationMs >= 0.0)) {
            issues.emplace_back("a frame statistic is negative");
        }
        // Range and ordering checks apply only when a maximum was supplied.
        // An aggregate-only baseline legitimately carries a mean and nothing
        // else, and 0 is not a measurement.
        if (maxMs > 0.0) {
            if (minMs > maxMs) issues.emplace_back("min frame time exceeds the maximum");
            if (averageMs + 1e-6 < minMs || averageMs - 1e-6 > maxMs) {
                issues.emplace_back("the average frame time is outside min..max");
            }
            const double ordered[] = {medianMs, p90Ms, p95Ms, p99Ms, p999Ms};
            for (size_t i = 1; i < 5; ++i) {
                if (ordered[i] + 1e-6 < ordered[i - 1]) {
                    issues.emplace_back("frame-time percentiles are not ordered");
                    break;
                }
            }
            if (ordered[4] - 1e-6 > maxMs) {
                issues.emplace_back("p99.9 exceeds the maximum frame time");
            }
        }
    }
    return issues;
}

// ---------------------------------------------------------------------------
// Campaign
// ---------------------------------------------------------------------------

size_t Campaign::countByProvenance(RunProvenance provenance) const {
    size_t count = 0;
    for (const RunRecord& run : runs) {
        if (run.metadata.provenance == provenance) ++count;
    }
    return count;
}

size_t Campaign::usableRuns() const {
    size_t count = 0;
    for (const RunRecord& run : runs) {
        if (run.usable()) ++count;
    }
    return count;
}

const RunRecord* Campaign::findRun(const std::string& runId) const {
    for (const RunRecord& run : runs) {
        if (run.metadata.runId == runId) return &run;
    }
    return nullptr;
}

// ---------------------------------------------------------------------------
// Serialization
// ---------------------------------------------------------------------------

std::string runRecordToJson(const RunRecord& record) {
    std::ostringstream out;
    writeRecord(out, record, "");
    out << "\n";
    return out.str();
}

bool runRecordFromJson(const std::string& text, RunRecord& out, std::string& error) {
    Value root;
    if (!json::parse(text, root, error)) return false;
    out = RunRecord();
    return readRecord(root, out, error);
}

std::string campaignToJson(const Campaign& campaign) {
    std::ostringstream out;
    out << "{\n";
    out << "  \"tool\": \"fleet-apex-benchmark-campaign\",\n";
    out << "  \"schema\": " << kBenchmarkSchemaVersion << ",\n";
    out << "  \"id\": " << quoted(campaign.id) << ",\n";
    out << "  \"label\": " << quoted(campaign.label) << ",\n";
    out << "  \"scenario\": " << quoted(campaign.scenario) << ",\n";
    out << "  \"created_at_utc\": " << stringOrNull(campaign.createdAtUtc) << ",\n";
    out << "  \"runs\": [";
    for (size_t i = 0; i < campaign.runs.size(); ++i) {
        if (i) out << ",";
        out << "\n";
        writeRecord(out, campaign.runs[i], "    ");
    }
    if (!campaign.runs.empty()) out << "\n  ";
    out << "]\n}\n";
    return out.str();
}

bool campaignFromJson(const std::string& text, Campaign& out, std::string& error) {
    Value root;
    if (!json::parse(text, root, error)) return false;
    if (!root.isObject()) {
        error = "a campaign document must be an object";
        return false;
    }
    long long schema = kBenchmarkSchemaVersion;
    if (root.find("schema") != nullptr && (!root.integerOr("schema", schema) || schema <= 0)) {
        error = "campaign schema must be a positive integer";
        return false;
    }
    if (schema > kBenchmarkSchemaVersion) {
        error = "campaign schema is newer than this build understands";
        return false;
    }
    Campaign campaign;
    campaign.label = root.stringOr("label");
    campaign.scenario = root.stringOr("scenario");
    campaign.id = root.stringOr("id");
    campaign.createdAtUtc = root.stringOr("created_at_utc");
    if (campaign.label.empty()) {
        error = "campaign label is required";
        return false;
    }
    const Value* runs = root.find("runs");
    if (runs == nullptr || !runs->isArray()) {
        error = "campaign has no runs array";
        return false;
    }
    if (runs->array.size() > kMaxRunsPerCampaign) {
        error = "campaign holds more runs than the storage limit";
        return false;
    }
    for (const Value& entry : runs->array) {
        RunRecord record;
        if (!readRecord(entry, record, error)) return false;
        for (const RunRecord& existing : campaign.runs) {
            if (existing.metadata.runId == record.metadata.runId) {
                error = "campaign contains a duplicate run id '" + record.metadata.runId + "'";
                return false;
            }
        }
        campaign.runs.push_back(std::move(record));
    }
    out = std::move(campaign);
    return true;
}

std::string campaignToCsv(const Campaign& campaign) {
    std::ostringstream out;
    out << "campaign_id,campaign_label,run_id,provenance,scenario,apex_version,"
           "game_version,geode_version,device_model,os_name,os_version,architecture,"
           "graphics_api,target_fps,operating_mode,profile,complete,frames,duration_ms,"
           "average_frame_ms,median_frame_ms,p90_frame_ms,p95_frame_ms,p99_frame_ms,"
           "p999_frame_ms,p999_reliable,worst_frame_ms,stddev_frame_ms,average_fps,";
    for (size_t i = 0; i < kRunThresholdNames.size(); ++i) {
        if (i) out << ',';
        out << kRunThresholdNames[i];
    }
    out << ",cpu_callback_available,cpu_callback_average_ms,cpu_callback_p95_ms,"
           "incidents_captured,incidents_dropped,recorder_overhead_average_ms\n";

    for (const RunRecord& run : campaign.runs) {
        const BenchmarkMetadata& metadata = run.metadata;
        out << csvField(campaign.id) << ','
            << csvField(campaign.label) << ','
            << csvField(metadata.runId) << ','
            << provenanceId(metadata.provenance) << ','
            << csvField(metadata.scenarioLabel) << ','
            << csvField(metadata.apexVersion) << ','
            << csvField(metadata.gameVersion) << ','
            << csvField(metadata.geodeVersion) << ','
            << csvField(metadata.deviceModel) << ','
            << csvField(metadata.osName) << ','
            << csvField(metadata.osVersion) << ','
            << csvField(metadata.architecture) << ','
            << csvField(metadata.graphicsApi) << ','
            << csvNumber(metadata.targetFpsAvailable, metadata.targetFps, 2) << ','
            << csvField(metadata.operatingMode) << ','
            << csvField(metadata.profile) << ','
            << (metadata.complete ? "true" : "false") << ','
            << run.frames << ','
            << csvNumber(run.hasFrameStatistics, run.durationMs, 3) << ','
            << csvNumber(run.hasFrameStatistics, run.averageMs) << ','
            << csvNumber(run.hasOrderedStatistics, run.medianMs) << ','
            << csvNumber(run.hasOrderedStatistics, run.p90Ms) << ','
            << csvNumber(run.hasOrderedStatistics, run.p95Ms) << ','
            << csvNumber(run.hasOrderedStatistics, run.p99Ms) << ','
            << csvNumber(run.hasOrderedStatistics, run.p999Ms) << ','
            << (run.p999Reliable ? "true" : "false") << ','
            << csvNumber(run.hasOrderedStatistics, run.maxMs) << ','
            << csvNumber(run.hasOrderedStatistics, run.standardDeviationMs) << ','
            << csvNumber(run.hasFrameStatistics, run.averageFps, 3);
        for (size_t i = 0; i < kRunThresholds.size(); ++i) {
            out << ',' << (run.hasOrderedStatistics ? std::to_string(run.thresholdCounts[i])
                                                   : std::string());
        }
        out << ',' << (run.hasCpuCallback ? "true" : "false") << ','
            << csvNumber(run.hasCpuCallback, run.cpuCallbackAverageMs) << ','
            << csvNumber(run.hasCpuCallback, run.cpuCallbackP95Ms) << ','
            << run.incidentsCaptured << ',' << run.incidentsDropped << ','
            << csvNumber(run.hasRecorderOverhead, run.recorderOverheadAverageMs, 6) << '\n';
    }
    return out.str();
}

std::string campaignToText(const Campaign& campaign) {
    std::ostringstream out;
    out << "FLEET APEX benchmark campaign\n";
    out << "  campaign: " << (campaign.label.empty() ? "(unlabelled)" : campaign.label)
        << "\n";
    out << "  id: " << (campaign.id.empty() ? "UNAVAILABLE" : campaign.id) << "\n";
    out << "  scenario: " << (campaign.scenario.empty() ? "UNAVAILABLE" : campaign.scenario)
        << "\n";
    out << "  created: " << (campaign.createdAtUtc.empty() ? "UNAVAILABLE"
                                                          : campaign.createdAtUtc)
        << "\n";
    out << "  runs: " << campaign.runs.size() << " (usable " << campaign.usableRuns()
        << ")\n";
    out << "  internal captures: "
        << campaign.countByProvenance(RunProvenance::InternalCapture)
        << "  external raw: "
        << campaign.countByProvenance(RunProvenance::ExternalRawSamples)
        << "  external aggregate: "
        << campaign.countByProvenance(RunProvenance::ExternalAggregate) << "\n";
    out << "\n";

    for (size_t i = 0; i < campaign.runs.size(); ++i) {
        appendRunText(out, campaign, campaign.runs[i], i);
        out << "\n";
    }

    out << "CAVEATS\n";
    out << "  - A run describes the level session it was captured in. Comparing runs\n"
           "    of different levels, frame-rate targets or thermal states is not a fair\n"
           "    comparison.\n";
    out << "  - FLEET APEX cannot record a game-only baseline: with the mod absent\n"
           "    nothing records. An EXTERNAL record is imported evidence, not a capture\n"
           "    this build produced.\n";
    out << "  - Host unit tests and host microbenchmarks are not device results and are\n"
           "    never labelled as such.\n";
    out << "  - One run is never evidence of a performance change. At least three\n"
           "    independent runs per configuration are required before a difference is\n"
           "    reported, and even then it is a measured difference, not a proof.\n";
    return out.str();
}

// ---------------------------------------------------------------------------
// CampaignStore
// ---------------------------------------------------------------------------

std::string CampaignStore::nextCampaignId() {
    ++m_campaignCounter;
    return "apex-campaign-" + std::to_string(m_campaignCounter);
}

std::string CampaignStore::nextRunId(const Campaign& campaign) const {
    return (campaign.id.empty() ? std::string("apex-campaign") : campaign.id) + "-run-" +
           std::to_string(campaign.runs.size() + 1);
}

void CampaignStore::noteIdsFrom(const std::string& id, bool campaign) {
    // Keep the counters monotonic across a reload so a new campaign or run can
    // never reuse an id that is already stored.
    const size_t dash = id.find_last_of('-');
    if (dash == std::string::npos || dash + 1 >= id.size()) return;
    const std::string tail = id.substr(dash + 1);
    if (tail.empty()) return;
    for (const char c : tail) {
        if (c < '0' || c > '9') return;
    }
    const uint64_t value = static_cast<uint64_t>(std::stoull(tail));
    if (campaign) {
        if (value > m_campaignCounter) m_campaignCounter = value;
    } else if (value > m_runCounter) {
        m_runCounter = value;
    }
}

Campaign* CampaignStore::createCampaign(const std::string& label, const std::string& scenario,
                                        std::string& error) {
    if (m_campaigns.size() >= m_maxCampaigns) {
        error = "campaign limit reached (" + std::to_string(m_maxCampaigns) +
                "); delete a campaign before creating another";
        return nullptr;
    }
    if (label.empty()) {
        error = "a campaign needs a label";
        return nullptr;
    }
    Campaign campaign;
    campaign.id = nextCampaignId();
    campaign.label = label;
    campaign.scenario = scenario;
    campaign.createdAtUtc = formatUtcTimestamp(std::time(nullptr));
    m_campaigns.push_back(std::move(campaign));
    return &m_campaigns.back();
}

bool CampaignStore::deleteCampaign(const std::string& id) {
    for (auto it = m_campaigns.begin(); it != m_campaigns.end(); ++it) {
        if (it->id == id) {
            m_campaigns.erase(it);
            return true;
        }
    }
    return false;
}

Campaign* CampaignStore::find(const std::string& id) {
    for (Campaign& campaign : m_campaigns) {
        if (campaign.id == id) return &campaign;
    }
    return nullptr;
}

const Campaign* CampaignStore::find(const std::string& id) const {
    for (const Campaign& campaign : m_campaigns) {
        if (campaign.id == id) return &campaign;
    }
    return nullptr;
}

Campaign* CampaignStore::at(size_t index) {
    return index < m_campaigns.size() ? &m_campaigns[index] : nullptr;
}

const Campaign* CampaignStore::at(size_t index) const {
    return index < m_campaigns.size() ? &m_campaigns[index] : nullptr;
}

bool CampaignStore::addRun(const std::string& campaignId, RunRecord record,
                           std::string& error) {
    if (record.metadata.runId.empty()) {
        error = "a run needs an id";
        return false;
    }
    if (!record.hasFrameStatistics) {
        error = "a run without frame statistics cannot be stored";
        return false;
    }
    const auto issues = record.validate();
    if (!issues.empty()) {
        error = "run rejected: " + issues.front();
        return false;
    }
    Campaign* campaign = find(campaignId);
    if (campaign == nullptr) {
        error = "no campaign with id '" + campaignId + "'";
        return false;
    }
    if (campaign->runs.size() >= m_maxRunsPerCampaign) {
        error = "run limit reached for this campaign (" +
                std::to_string(m_maxRunsPerCampaign) +
                "); remove an old run before adding another";
        return false;
    }
    if (campaign->findRun(record.metadata.runId) != nullptr) {
        error = "this campaign already holds run '" + record.metadata.runId + "'";
        return false;
    }
    noteIdsFrom(record.metadata.runId, false);
    campaign->runs.push_back(std::move(record));
    return true;
}

bool CampaignStore::removeRun(const std::string& campaignId, const std::string& runId) {
    Campaign* campaign = find(campaignId);
    if (campaign == nullptr) return false;
    for (auto it = campaign->runs.begin(); it != campaign->runs.end(); ++it) {
        if (it->metadata.runId == runId) {
            campaign->runs.erase(it);
            return true;
        }
    }
    return false;
}

std::string CampaignStore::toJson() const {
    std::ostringstream out;
    out << "{\n";
    out << "  \"tool\": \"fleet-apex-campaign-store\",\n";
    out << "  \"schema\": " << kBenchmarkSchemaVersion << ",\n";
    out << "  \"limits\": {\"campaigns\": " << m_maxCampaigns
        << ", \"runs_per_campaign\": " << m_maxRunsPerCampaign << "},\n";
    out << "  \"campaigns\": [";
    for (size_t i = 0; i < m_campaigns.size(); ++i) {
        if (i) out << ",";
        out << "\n    {\n";
        out << "      \"id\": " << quoted(m_campaigns[i].id) << ",\n";
        out << "      \"label\": " << quoted(m_campaigns[i].label) << ",\n";
        out << "      \"scenario\": " << quoted(m_campaigns[i].scenario) << ",\n";
        out << "      \"created_at_utc\": "
            << stringOrNull(m_campaigns[i].createdAtUtc) << ",\n";
        out << "      \"runs\": [";
        for (size_t j = 0; j < m_campaigns[i].runs.size(); ++j) {
            if (j) out << ",";
            out << "\n";
            writeRecord(out, m_campaigns[i].runs[j], "        ");
        }
        if (!m_campaigns[i].runs.empty()) out << "\n      ";
        out << "]\n";
        out << "    }";
    }
    if (!m_campaigns.empty()) out << "\n  ";
    out << "]\n}\n";
    return out.str();
}

bool CampaignStore::fromJson(const std::string& text, std::string& error) {
    Value root;
    if (!json::parse(text, root, error, kMaxStoreBytes, json::kMaxDepth)) return false;
    if (!root.isObject()) {
        error = "the campaign store must be a JSON object";
        return false;
    }
    const std::string tool = root.stringOr("tool");
    if (!tool.empty() && tool != "fleet-apex-campaign-store") {
        error = "not a FLEET APEX campaign store (tool '" + tool + "')";
        return false;
    }
    long long schema = kBenchmarkSchemaVersion;
    if (root.find("schema") != nullptr && (!root.integerOr("schema", schema) || schema <= 0)) {
        error = "store schema must be a positive integer";
        return false;
    }
    if (schema > kBenchmarkSchemaVersion) {
        error = "store schema is newer than this build understands";
        return false;
    }
    const Value* campaigns = root.find("campaigns");
    if (campaigns == nullptr || !campaigns->isArray()) {
        error = "the campaign store has no campaigns array";
        return false;
    }
    if (campaigns->array.size() > m_maxCampaigns) {
        error = "the store holds more campaigns than the configured limit";
        return false;
    }

    std::vector<Campaign> parsed;
    parsed.reserve(campaigns->array.size());
    uint64_t campaignCounter = m_campaignCounter;
    for (const Value& entry : campaigns->array) {
        if (!entry.isObject()) {
            error = "each campaign must be an object";
            return false;
        }
        Campaign campaign;
        campaign.id = entry.stringOr("id");
        campaign.label = entry.stringOr("label");
        campaign.scenario = entry.stringOr("scenario");
        campaign.createdAtUtc = entry.stringOr("created_at_utc");
        if (campaign.id.empty()) {
            error = "a stored campaign has no id";
            return false;
        }
        for (const Campaign& existing : parsed) {
            if (existing.id == campaign.id) {
                error = "duplicate campaign id '" + campaign.id + "'";
                return false;
            }
        }
        const Value* runs = entry.find("runs");
        if (runs == nullptr || !runs->isArray()) {
            error = "campaign '" + campaign.id + "' has no runs array";
            return false;
        }
        if (runs->array.size() > m_maxRunsPerCampaign) {
            error = "campaign '" + campaign.id + "' holds more runs than the limit";
            return false;
        }
        for (const Value& runValue : runs->array) {
            RunRecord record;
            if (!readRecord(runValue, record, error)) return false;
            if (campaign.findRun(record.metadata.runId) != nullptr) {
                error = "campaign '" + campaign.id + "' holds duplicate run id '" +
                        record.metadata.runId + "'";
                return false;
            }
            campaign.runs.push_back(std::move(record));
        }
        parsed.push_back(std::move(campaign));
        const size_t dash = parsed.back().id.find_last_of('-');
        if (dash != std::string::npos && dash + 1 < parsed.back().id.size()) {
            const std::string tail = parsed.back().id.substr(dash + 1);
            bool numeric = !tail.empty();
            for (const char c : tail) numeric = numeric && c >= '0' && c <= '9';
            if (numeric) {
                const uint64_t value = static_cast<uint64_t>(std::stoull(tail));
                if (value > campaignCounter) campaignCounter = value;
            }
        }
    }

    // Commit only after the whole document validated, so a corrupt file cannot
    // leave a half-loaded store behind.
    m_campaigns = std::move(parsed);
    m_campaignCounter = campaignCounter;
    return true;
}

bool CampaignStore::save(const std::string& path, std::string& error) const {
    const std::string text = toJson();
    const std::string temporary = path + ".tmp";

    {
        std::ofstream file(temporary, std::ios::binary | std::ios::trunc);
        if (!file) {
            error = "could not open the temporary file for writing";
            return false;
        }
        file.write(text.data(), static_cast<std::streamsize>(text.size()));
        file.flush();
        if (!file) {
            error = "writing the temporary file failed";
            std::error_code ignored;
            std::filesystem::remove(temporary, ignored);
            return false;
        }
    }

    std::error_code ec;
    std::filesystem::rename(temporary, path, ec);
    if (ec) {
        // Windows cannot rename over an existing file. The previous store is
        // removed only now, after the temporary file is known to be complete, so
        // the worst case is a missing store rather than a truncated one.
        std::error_code removeError;
        std::filesystem::remove(path, removeError);
        std::filesystem::rename(temporary, path, ec);
        if (ec) {
            error = "could not replace the stored campaigns: " + ec.message();
            std::error_code ignored;
            std::filesystem::remove(temporary, ignored);
            return false;
        }
    }
    return true;
}

bool CampaignStore::load(const std::string& path, std::string& error) {
    std::error_code ec;
    if (!std::filesystem::exists(path, ec)) {
        error = "no stored campaigns at that path";
        return false;
    }
    const auto size = std::filesystem::file_size(path, ec);
    if (ec) {
        error = "could not read the campaign store's size";
        return false;
    }
    if (size > kMaxStoreBytes) {
        error = "the campaign store is larger than the import limit";
        return false;
    }
    std::ifstream file(path, std::ios::binary);
    if (!file) {
        error = "could not open the campaign store";
        return false;
    }
    std::string text((std::istreambuf_iterator<char>(file)),
                     std::istreambuf_iterator<char>());
    return fromJson(text, error);
}

void CampaignStore::clear() {
    m_campaigns.clear();
}

} // namespace fleetapex
