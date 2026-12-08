/**
 * FLEET APEX v0.7.7 - Benchmark metadata
 *
 * The record that makes one capture independently identifiable. It answers
 * "what was measured, on what, with which build and which effective
 * configuration" without a human reading a chat log.
 *
 * ---------------------------------------------------------------------------
 * RULES
 * ---------------------------------------------------------------------------
 *   - An unavailable value is the EMPTY string (or an explicit availability
 *     flag), never a plausible-looking placeholder. `validate()` reports which
 *     required fields a marine consumer needs but this capture could not
 *     supply, and the report says so.
 *   - Nothing personal is collected: no serial number, IMEI, account id, IP or
 *     player name. Device model and OS version are the most specific values.
 *   - The record describes the EFFECTIVE runtime configuration, not the saved
 *     preferences. `activeOptimizations` is filled from the executor's
 *     confirmed state and `workload` from the engine's own flags, so a
 *     preference the engine refused cannot appear as active.
 *   - A metadata record is immutable once its capture finishes. The capture
 *     path replaces the whole record at the start of the next capture; no field
 *     is carried over, so run 2 cannot inherit run 1's device, mode or
 *     timestamps.
 *   - `schemaVersion` travels with every export. A future field means a higher
 *     number, and an importer rejects a schema it does not understand instead
 *     of guessing.
 *
 * This header is Geode-free and host-testable.
 */

#ifndef FLEET_APEX_BENCHMARK_METADATA_H
#define FLEET_APEX_BENCHMARK_METADATA_H

#include "ThermalSource.h"

#include <cstdint>
#include <ctime>
#include <string>
#include <vector>

namespace fleetapex {

/// Version of the benchmark record/exports. Raised whenever a field changes
/// meaning or a required field is added.
constexpr int kBenchmarkSchemaVersion = 2;

/// Where a record came from. This is the one field that can never be inferred,
/// so it is stored explicitly and printed on every report.
enum class RunProvenance : int {
    /// Recorded by the mod's own recorder while FLEET APEX was running.
    InternalCapture = 0,
    /// Externally measured raw frame samples, imported and converted.
    ExternalRawSamples = 1,
    /// Externally measured aggregate values only (no frame samples).
    ExternalAggregate = 2
};

inline const char* provenanceId(RunProvenance provenance) {
    switch (provenance) {
        case RunProvenance::InternalCapture: return "internal_capture";
        case RunProvenance::ExternalRawSamples: return "external_raw_samples";
        case RunProvenance::ExternalAggregate: return "external_aggregate";
    }
    return "internal_capture";
}

inline const char* provenanceLabel(RunProvenance provenance) {
    switch (provenance) {
        case RunProvenance::InternalCapture: return "INTERNAL CAPTURE";
        case RunProvenance::ExternalRawSamples: return "EXTERNAL BASELINE (raw samples)";
        case RunProvenance::ExternalAggregate: return "EXTERNAL BASELINE (aggregate only)";
    }
    return "INTERNAL CAPTURE";
}

inline bool provenanceIsExternal(RunProvenance provenance) {
    return provenance != RunProvenance::InternalCapture;
}

inline RunProvenance sanitiseProvenance(int value) {
    switch (value) {
        case static_cast<int>(RunProvenance::InternalCapture):
        case static_cast<int>(RunProvenance::ExternalRawSamples):
        case static_cast<int>(RunProvenance::ExternalAggregate):
            return static_cast<RunProvenance>(value);
        default:
            return RunProvenance::InternalCapture;
    }
}

/// Stable, geode-free name for a thermal state, used by every export.
inline const char* thermalStateId(ThermalState state) {
    switch (state) {
        case ThermalState::Unavailable: return "unavailable";
        case ThermalState::Unknown: return "unknown";
        case ThermalState::Nominal: return "nominal";
        case ThermalState::Fair: return "fair";
        case ThermalState::Moderate: return "moderate";
        case ThermalState::Severe: return "severe";
        case ThermalState::Critical: return "critical";
        case ThermalState::Emergency: return "emergency";
    }
    return "unavailable";
}

/// A capture's full identity. Every string field is empty when the value could
/// not be obtained; the exports render an empty field as `null`/`UNAVAILABLE`
/// rather than as `""` or `0`.
struct BenchmarkMetadata {
    int schemaVersion = kBenchmarkSchemaVersion;
    RunProvenance provenance = RunProvenance::InternalCapture;

    // --- build and environment -------------------------------------------
    std::string apexVersion;
    /// SHA-256 of the installed package, when a packager supplied it.
    std::string packageSha256;
    std::string commitSha;
    std::string gameVersion;
    std::string geodeVersion;
    std::string osName;
    std::string osVersion;
    std::string deviceModel;
    std::string architecture;
    /// Detected graphics API. Empty on every current build: no verified
    /// detection path exists, so it is UNAVAILABLE rather than assumed.
    std::string graphicsApi;
    bool targetFpsAvailable = false;
    double targetFps = 0.0;

    // --- effective runtime configuration ----------------------------------
    /// LIGHTWEIGHT / DIAGNOSTIC / EXPERIMENTAL, the mode the engine was
    /// actually running.
    std::string operatingMode;
    /// Effective profile (BALANCED / PERFORMANCE / CUSTOM).
    std::string profile;
    /// Compact description of the effective workload gates.
    std::string workload;
    /// Confirmed-active optimisation identifiers, from the executor's state.
    std::vector<std::string> activeOptimizations;
    bool benchmarkRecordingEnabled = false;
    /// Which measurement capabilities this build/capture actually had.
    std::string capabilities;

    // --- capture identity -------------------------------------------------
    std::string runId;
    std::string startedAtUtc;
    std::string endedAtUtc;
    /// Monotonic capture duration, from steady_clock, when the clock could be
    /// read. `durationMs` in the summary is the sum of frame intervals and is
    /// not a substitute for wall time.
    bool monotonicDurationAvailable = false;
    double monotonicDurationMs = 0.0;
    bool complete = false;
    bool truncated = false;
    uint64_t frames = 0;
    uint64_t offeredFrames = 0;
    uint64_t overflowDroppedFrames = 0;
    uint64_t invalidSamples = 0;
    uint64_t incidentsDropped = 0;
    std::string thermalStart = "unavailable";
    std::string thermalEnd = "unavailable";

    // --- user-provided test conditions ------------------------------------
    std::string scenarioLabel;
    /// A non-sensitive level identifier or fingerprint. The cache id is an
    /// integer; a level name is only recorded when the player supplied it as
    /// the scenario label.
    std::string levelFingerprint;
    /// -1 means the start position was not supplied.
    long long startPosition = -1;
    std::string description;
    std::string backgroundApps;
    std::string powerMode;

    /// True once the capture has stopped and this record was sealed. The
    /// engine refuses to modify a sealed record; a new capture replaces it.
    bool sealed = false;

    /// Required fields a comparison needs. Returns the field names that are
    /// missing, so a report can name the gap instead of guessing.
    std::vector<std::string> missingComparisonFields() const;

    /// Structural problems with this record (negative counts, a run id that is
    /// empty, a schema from the future). An empty result means valid.
    std::vector<std::string> validate() const;

    /// One-line identity used in the dashboard and the text report.
    std::string identityLine() const;
};

/// ISO-8601 UTC seconds, e.g. "2026-12-08T04:15:22Z". Returns an empty string
/// when the clock cannot be read, which every consumer renders as UNAVAILABLE.
inline std::string formatUtcTimestamp(std::time_t seconds) {
    if (seconds <= 0) return std::string();
    std::tm utc{};
#if defined(_WIN32)
    if (gmtime_s(&utc, &seconds) != 0) return std::string();
#else
    if (gmtime_r(&seconds, &utc) == nullptr) return std::string();
#endif
    char buffer[32];
    const int written = std::snprintf(buffer, sizeof(buffer), "%04d-%02d-%02dT%02d:%02d:%02dZ",
                                      utc.tm_year + 1900, utc.tm_mon + 1, utc.tm_mday,
                                      utc.tm_hour, utc.tm_min, utc.tm_sec);
    if (written <= 0) return std::string();
    return std::string(buffer, static_cast<size_t>(written));
}

} // namespace fleetapex

#endif // FLEET_APEX_BENCHMARK_METADATA_H
