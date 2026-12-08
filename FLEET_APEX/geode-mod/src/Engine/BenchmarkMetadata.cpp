#include "BenchmarkMetadata.h"

#include <sstream>

namespace fleetapex {

namespace {

void requireIfMissing(const std::string& value, const char* name,
                      std::vector<std::string>& out) {
    if (value.empty()) out.emplace_back(name);
}

} // namespace

std::vector<std::string> BenchmarkMetadata::missingComparisonFields() const {
    std::vector<std::string> missing;
    // Only fields a comparison genuinely needs. Everything optional (package
    // hash, commit, graphics API, thermal, power mode) is reported as a
    // qualification rather than blocking a comparison.
    requireIfMissing(gameVersion, "game_version", missing);
    requireIfMissing(architecture, "architecture", missing);
    requireIfMissing(osName, "os_name", missing);
    requireIfMissing(operatingMode, "operating_mode", missing);
    requireIfMissing(scenarioLabel, "scenario_label", missing);
    if (!targetFpsAvailable || !(targetFps > 0.0)) missing.emplace_back("target_fps");
    if (runId.empty()) missing.emplace_back("run_id");
    return missing;
}

std::vector<std::string> BenchmarkMetadata::validate() const {
    std::vector<std::string> issues;
    if (schemaVersion <= 0) {
        issues.emplace_back("schema_version must be positive");
    } else if (schemaVersion > kBenchmarkSchemaVersion) {
        issues.emplace_back("schema_version is newer than this build understands");
    }
    if (runId.empty()) issues.emplace_back("run_id is required");
    if (frames > offeredFrames) {
        // Recorded frames are a subset of offered ones: the inverse would mean
        // the counts were corrupted.
        issues.emplace_back("frames exceeds offered_frames");
    }
    if (overflowDroppedFrames + frames > offeredFrames) {
        issues.emplace_back("frame accounting does not add up");
    }
    if (targetFpsAvailable && (!(targetFps > 0.0) || targetFps > 1000.0)) {
        issues.emplace_back("target_fps is outside the supported range");
    }
    if (monotonicDurationAvailable && !(monotonicDurationMs >= 0.0)) {
        issues.emplace_back("monotonic_duration_ms is negative");
    }
    if (startPosition < -1) {
        issues.emplace_back("start_position must be -1 (unavailable) or >= 0");
    }
    if (sealed && endedAtUtc.empty() && monotonicDurationAvailable) {
        issues.emplace_back("a sealed capture with a duration has no end timestamp");
    }
    return issues;
}

std::string BenchmarkMetadata::identityLine() const {
    std::ostringstream out;
    out << (runId.empty() ? "run ?" : runId);
    out << " [" << provenanceId(provenance) << "]";
    out << " " << (apexVersion.empty() ? "apex ?" : ("v" + apexVersion));
    out << " / " << (operatingMode.empty() ? "mode ?" : operatingMode);
    out << " / " << (gameVersion.empty() ? "game ?" : ("GD " + gameVersion));
    out << " / " << (deviceModel.empty() ? "device ?" : deviceModel);
    return out.str();
}

} // namespace fleetapex
