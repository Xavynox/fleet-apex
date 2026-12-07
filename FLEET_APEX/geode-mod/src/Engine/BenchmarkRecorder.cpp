#include "BenchmarkRecorder.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <sstream>

namespace fleetapex {

namespace {

bool acceptableFrame(double ms) {
    if (!std::isfinite(ms)) return false;
    return ms > BenchmarkRecorder::kMinFrameMs && ms <= BenchmarkRecorder::kMaxFrameMs;
}

/// Nearest-rank percentile over an ascending sorted range.
double percentile(const std::vector<double>& sorted, double q) {
    if (sorted.empty()) return 0.0;
    if (q <= 0.0) return sorted.front();
    if (q >= 1.0) return sorted.back();
    const size_t n = sorted.size();
    size_t rank = static_cast<size_t>(std::ceil(q * static_cast<double>(n)));
    if (rank == 0) rank = 1;
    if (rank > n) rank = n;
    return sorted[rank - 1];
}

double ratePer1000(uint64_t count, size_t frames) {
    if (frames == 0) return 0.0;
    return static_cast<double>(count) * 1000.0 / static_cast<double>(frames);
}

double ratePerMinute(uint64_t count, double durationMs) {
    if (!(durationMs > 0.0)) return 0.0;
    return static_cast<double>(count) * 60000.0 / durationMs;
}

const char* thermalLabel(ThermalState state) {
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

std::string escapeJson(const std::string& value) {
    std::string out;
    out.reserve(value.size() + 8);
    for (const char c : value) {
        switch (c) {
            case '"': out += "\\\""; break;
            case '\\': out += "\\\\"; break;
            case '\n': out += "\\n"; break;
            case '\r': out += "\\r"; break;
            case '\t': out += "\\t"; break;
            default:
                if (static_cast<unsigned char>(c) < 0x20) {
                    char buffer[8];
                    std::snprintf(buffer, sizeof(buffer), "\\u%04x",
                                  static_cast<unsigned int>(static_cast<unsigned char>(c)));
                    out += buffer;
                } else {
                    out += c;
                }
                break;
        }
    }
    return out;
}

std::string number(double value, int precision = 3) {
    if (!std::isfinite(value)) return "null";
    char buffer[64];
    std::snprintf(buffer, sizeof(buffer), "%.*f", precision, value);
    return buffer;
}

} // namespace

const char* subsystemName(Subsystem subsystem) {
    switch (subsystem) {
        case Subsystem::Profiler: return "profiler";
        case Subsystem::AdaptiveAnalysis: return "adaptive_analysis";
        case Subsystem::ObjectScan: return "object_scan";
        case Subsystem::LevelAnalysis: return "level_analysis";
        case Subsystem::DashboardRefresh: return "dashboard_refresh";
        case Subsystem::GraphRedraw: return "graph_redraw";
        case Subsystem::CpuCallback: return "cpu_callback";
        case Subsystem::Count: break;
    }
    return "unknown";
}

void BenchmarkRecorder::reserve() {
    // Reserved once per capture. A default-constructed recorder owns no storage,
    // so an installed mod that never starts a capture pays nothing.
    if (m_frames.capacity() < kFrameCapacity) {
        m_frames.reserve(kFrameCapacity);
        m_callbacks.reserve(kFrameCapacity);
        m_scratch.reserve(kFrameCapacity);
    }
    if (m_incidents.capacity() < kIncidentCapacity) {
        m_incidents.reserve(kIncidentCapacity);
    }
}

void BenchmarkRecorder::resetCaptureState() {
    // One place for every capture-scoped field, used by both begin() and reset().
    // The dashboard runs START -> STOP -> START without a reset() in between, so
    // begin() must clear the per-subsystem accumulators itself: otherwise the
    // second capture inherited the first capture's counts, sums, maxima and ring
    // contents, which contaminated every A/B comparison the recorder exists to
    // support.
    //
    // Capacity is kept (the vectors are cleared, not freed) and m_runCounter is
    // deliberately NOT reset: run identity has to stay unique for the life of the
    // process, so two captures can never share a run id.

    m_frames.clear();
    m_callbacks.clear();
    m_scratch.clear();
    m_incidents.clear();
    m_stats = Stats();

    m_sumMs = 0.0;
    m_sumSqMs = 0.0;
    m_minMs = 0.0;
    m_maxMs = 0.0;
    m_callbackSum = 0.0;

    m_overheadSum = 0.0;
    m_overheadMax = 0.0;
    m_overheadSamples = 0;

    m_offeredFrames = 0;
    m_rejectedInvalid = 0;
    m_overflowDropped = 0;
    m_incidentsDropped = 0;
    m_overflow = false;
    m_hasResult = false;

    // Fixed rings: restoring the valid range (stored = head = 0) and the totals is
    // what makes the percentiles read only this capture's samples. The value array
    // is NOT zeroed: a slot is written before it can be read, and computeStats()
    // only reads [0, m_subsystemStored), so clearing 7 x 512 doubles per capture
    // would be pure cost with no correctness effect.
    for (size_t i = 0; i < kSubsystemCount; ++i) {
        m_subsystemStored[i] = 0;
        m_subsystemHead[i] = 0;
        m_subsystemTotal[i] = 0;
        m_subsystemSum[i] = 0.0;
        m_subsystemMax[i] = 0.0;
    }
}

bool BenchmarkRecorder::begin(const Config& config) {
    if (m_recording) return false;
    if (!std::isfinite(config.targetFps) || config.targetFps <= 0.0 ||
        config.targetFps > 1000.0) {
        return false;
    }
    if (!std::isfinite(config.hitchThresholdMs) || config.hitchThresholdMs <= 0.0 ||
        config.hitchThresholdMs > kMaxFrameMs) {
        return false;
    }

    reserve();
    resetCaptureState();

    m_config = config;
    m_runId = "apex-run-" + std::to_string(++m_runCounter);
    m_recording = true;
    return true;
}

bool BenchmarkRecorder::stop() {
    if (!m_recording) return false;
    m_recording = false;
    computeStats();
    m_hasResult = true;
    return true;
}

void BenchmarkRecorder::reset() {
    m_recording = false;
    m_config = Config();
    m_runId.clear();
    resetCaptureState();
}

void BenchmarkRecorder::recordSubsystem(Subsystem subsystem, double ms) {
    if (!m_recording) return;
    const size_t index = static_cast<size_t>(subsystem);
    if (index >= kSubsystemCount) return;
    if (!std::isfinite(ms) || ms < 0.0 || ms > kMaxFrameMs) return;

    // Fixed ring: the newest kSubsystemSampleCapacity values, overwritten in
    // place. Every cumulative figure is still updated, so a long run reports its
    // true count/mean/max even after the ring wraps.
    m_subsystemValues[index][m_subsystemHead[index]] = ms;
    m_subsystemHead[index] = (m_subsystemHead[index] + 1) % kSubsystemSampleCapacity;
    if (m_subsystemStored[index] < kSubsystemSampleCapacity) ++m_subsystemStored[index];
    ++m_subsystemTotal[index];
    m_subsystemSum[index] += ms;
    if (ms > m_subsystemMax[index]) m_subsystemMax[index] = ms;
}

void BenchmarkRecorder::addUiSample(double refreshMs, bool graphRedrew, double graphRedrawMs) {
    if (!m_recording) return;
    recordSubsystem(Subsystem::DashboardRefresh, refreshMs);
    if (graphRedrew) recordSubsystem(Subsystem::GraphRedraw, graphRedrawMs);
}

bool BenchmarkRecorder::addFrame(double frameMs, const FrameSampleDetails& details) {
    if (!m_recording) return false;

    ++m_offeredFrames;

    if (!acceptableFrame(frameMs)) {
        ++m_rejectedInvalid;
        return false;
    }

    if (m_frames.size() >= kFrameCapacity) {
        // Bounded storage: the capture cannot grow and it must not pretend the
        // dropped frames were analysed. The overflow is reported in the export.
        m_overflow = true;
        ++m_overflowDropped;
        return false;
    }

    const double budgetMs = 1000.0 / m_config.targetFps;

    m_frames.push_back(frameMs);
    m_sumMs += frameMs;
    m_sumSqMs += frameMs * frameMs;
    if (m_frames.size() == 1) {
        m_minMs = frameMs;
        m_maxMs = frameMs;
    } else {
        if (frameMs < m_minMs) m_minMs = frameMs;
        if (frameMs > m_maxMs) m_maxMs = frameMs;
    }

    if (details.cpuCallbackAvailable && std::isfinite(details.cpuCallbackMs) &&
        details.cpuCallbackMs >= 0.0 && details.cpuCallbackMs <= kMaxFrameMs) {
        if (m_callbacks.size() < kFrameCapacity) {
            m_callbacks.push_back(details.cpuCallbackMs);
            m_callbackSum += details.cpuCallbackMs;
        }
    }

    // Full-run subsystem cost. Each measurement keeps its own availability, so
    // a subsystem that produced nothing stays unavailable. Dashboard and graph
    // values are deliberately NOT fed from here: they arrive through
    // addUiSample() while the game is paused, and counting them twice would
    // report dashboard work that never happened.
    if (details.profilerAvailable) recordSubsystem(Subsystem::Profiler, details.profilerMs);
    if (details.analysisAvailable) {
        recordSubsystem(Subsystem::AdaptiveAnalysis, details.analysisMs);
    }
    if (details.objectScanAvailable) {
        recordSubsystem(Subsystem::ObjectScan, details.objectScanMs);
    }
    if (details.levelAnalysisAvailable) {
        recordSubsystem(Subsystem::LevelAnalysis, details.levelAnalysisMs);
    }
    if (details.cpuCallbackAvailable) {
        recordSubsystem(Subsystem::CpuCallback, details.cpuCallbackMs);
    }

    if (frameMs >= m_config.hitchThresholdMs) {
        if (m_incidents.size() < kIncidentCapacity) {
            SpikeIncident incident;
            incident.frameIndex = m_frames.size() - 1;
            incident.frameMs = frameMs;
            incident.frameBudgetMs = budgetMs;
            incident.details = details;
            m_incidents.push_back(incident);
        } else {
            // Never silently drop an incident: the count travels with the report.
            ++m_incidentsDropped;
        }
    }

    return true;
}

void BenchmarkRecorder::recordOwnOverhead(double ms) {
    if (!m_recording) return;
    if (!std::isfinite(ms) || ms < 0.0 || ms > kMaxFrameMs) return;
    m_overheadSum += ms;
    if (ms > m_overheadMax) m_overheadMax = ms;
    ++m_overheadSamples;
}

void BenchmarkRecorder::computeStats() {
    Stats stats;
    stats.offeredFrames = m_offeredFrames;
    stats.rejectedInvalidFrames = m_rejectedInvalid;
    stats.overflowDroppedFrames = m_overflowDropped;
    stats.truncated = m_overflow || m_incidentsDropped > 0;
    stats.incidents = m_incidents.size();
    stats.incidentsDropped = m_incidentsDropped;
    stats.targetFps = m_config.targetFps;
    stats.frameBudgetMs = 1000.0 / m_config.targetFps;

    if (m_overheadSamples > 0) {
        stats.hasOwnOverhead = true;
        stats.ownOverheadSamples = m_overheadSamples;
        stats.averageOwnOverheadMs = m_overheadSum / static_cast<double>(m_overheadSamples);
        stats.maxOwnOverheadMs = m_overheadMax;
    }

    // Per-subsystem full-run summaries, computed once here from the fixed rings.
    // They are aggregated BEFORE the frame-count early return: dashboard work
    // happens while the game is paused, so a capture stopped without recording a
    // single gameplay frame must still keep the dashboard measurements it took.
    for (size_t i = 0; i < kSubsystemCount; ++i) {
        if (m_subsystemTotal[i] == 0) continue;
        SubsystemSummary summary;
        summary.available = true;
        summary.samples = m_subsystemStored[i];
        summary.totalSamples = m_subsystemTotal[i];
        summary.maxMs = m_subsystemMax[i];
        summary.averageMs = m_subsystemSum[i] / static_cast<double>(m_subsystemTotal[i]);
        if (m_subsystemStored[i] > 0) {
            m_scratch.assign(m_subsystemValues[i].begin(),
                             m_subsystemValues[i].begin() +
                                 static_cast<std::ptrdiff_t>(m_subsystemStored[i]));
            std::sort(m_scratch.begin(), m_scratch.end());
            summary.p95Ms = percentile(m_scratch, 0.95);
            summary.p99Ms = percentile(m_scratch, 0.99);
        }
        stats.subsystems[i] = summary;
    }

    const size_t count = m_frames.size();
    stats.frames = count;
    if (count == 0) {
        stats.hasData = false;
        stats.complete = false;
        m_stats = stats;
        return;
    }

    stats.hasData = true;
    stats.complete = !stats.truncated && m_rejectedInvalid == 0;
    stats.durationMs = m_sumMs;
    stats.averageMs = m_sumMs / static_cast<double>(count);
    stats.minMs = m_minMs;
    stats.maxMs = m_maxMs;
    if (stats.averageMs > 0.0) stats.averageFps = 1000.0 / stats.averageMs;

    const double mean = stats.averageMs;
    double variance = (m_sumSqMs / static_cast<double>(count)) - (mean * mean);
    if (variance < 0.0) variance = 0.0;
    stats.standardDeviationMs = std::sqrt(variance);

    // Ordered statistics: computed once, here, never in the frame path.
    m_scratch.assign(m_frames.begin(), m_frames.end());
    std::sort(m_scratch.begin(), m_scratch.end());
    stats.medianMs = percentile(m_scratch, 0.50);
    stats.p90Ms = percentile(m_scratch, 0.90);
    stats.p95Ms = percentile(m_scratch, 0.95);
    stats.p99Ms = percentile(m_scratch, 0.99);
    stats.p999Ms = percentile(m_scratch, 0.999);

    // Absolute thresholds, from the same sorted window. `lower_bound` gives the
    // exact count of samples at or above each threshold without another pass.
    for (size_t i = 0; i < kAbsoluteThresholds.size(); ++i) {
        const auto it = std::lower_bound(m_scratch.begin(), m_scratch.end(),
                                         kAbsoluteThresholds[i]);
        const uint64_t hits = static_cast<uint64_t>(m_scratch.end() - it);
        stats.thresholds.absolute[i] = hits;
        stats.thresholds.per1000Frames[i] = ratePer1000(hits, count);
        stats.thresholds.perMinute[i] = ratePerMinute(hits, stats.durationMs);
    }

    // Frame-budget-relative thresholds use the configured target, so a run at a
    // different frame rate is interpreted against its own deadline.
    for (size_t i = 0; i < kBudgetMultipliers.size(); ++i) {
        const double limit = stats.frameBudgetMs * kBudgetMultipliers[i];
        // "Exceeding" the budget multiple means strictly greater than the limit,
        // so upper_bound (first > limit) is the right partition point.
        const auto first = std::upper_bound(m_scratch.begin(), m_scratch.end(), limit);
        const uint64_t hits = static_cast<uint64_t>(m_scratch.end() - first);
        stats.thresholds.budgetRelative[i] = hits;
        stats.thresholds.budgetRelativePer1000Frames[i] = ratePer1000(hits, count);
        stats.thresholds.budgetRelativePerMinute[i] =
            ratePerMinute(hits, stats.durationMs);
    }

    if (!m_callbacks.empty()) {
        stats.hasCpuCallback = true;
        stats.cpuCallbackSamples = m_callbacks.size();
        stats.averageCpuCallbackMs =
            m_callbackSum / static_cast<double>(m_callbacks.size());
        m_scratch.assign(m_callbacks.begin(), m_callbacks.end());
        std::sort(m_scratch.begin(), m_scratch.end());
        stats.p95CpuCallbackMs = percentile(m_scratch, 0.95);
        m_scratch.assign(m_frames.begin(), m_frames.end());
        std::sort(m_scratch.begin(), m_scratch.end());
    }

    m_stats = stats;
}

std::string BenchmarkRecorder::toSummaryText() const {
    if (!m_hasResult) return std::string();

    const Stats& s = m_stats;
    std::ostringstream out;
    out << "FLEET APEX benchmark " << m_runId << "\n";
    out << "  label: " << (m_config.label.empty() ? "unlabelled" : m_config.label) << "\n";
    out << "  commit: " << (m_config.commitSha.empty() ? "unknown" : m_config.commitSha) << "\n";
    out << "  package sha256: "
        << (m_config.packageSha256.empty() ? "unknown" : m_config.packageSha256) << "\n";
    out << "  device: " << (m_config.device.empty() ? "unknown" : m_config.device) << "\n";
    out << "  os: " << (m_config.os.empty() ? "unknown" : m_config.os) << "\n";
    out << "  game: " << (m_config.gameVersion.empty() ? "unknown" : m_config.gameVersion)
        << " / geode: "
        << (m_config.geodeVersion.empty() ? "unknown" : m_config.geodeVersion) << "\n";
    out << "  conditions: "
        << (m_config.conditions.empty() ? "not recorded" : m_config.conditions) << "\n";
    out << "  target fps: " << number(s.targetFps, 2) << " (budget "
        << number(s.frameBudgetMs, 3) << " ms)\n";
    out << "  frames: " << s.frames << " offered: " << s.offeredFrames
        << " rejected: " << s.rejectedInvalidFrames
        << " overflow-dropped: " << s.overflowDroppedFrames << "\n";
    out << "  complete: " << (s.complete ? "yes" : "NO (truncated or rejected samples)")
        << "\n";
    out << "  duration: " << number(s.durationMs / 1000.0, 3) << " s\n";
    out << "  average fps: " << number(s.averageFps, 2) << "\n";
    out << "  frame ms: avg " << number(s.averageMs) << " median " << number(s.medianMs)
        << " p90 " << number(s.p90Ms) << " p95 " << number(s.p95Ms) << " p99 "
        << number(s.p99Ms) << " p99.9 " << number(s.p999Ms) << " worst " << number(s.maxMs)
        << " sd " << number(s.standardDeviationMs) << "\n";
    for (size_t i = 0; i < kAbsoluteThresholds.size(); ++i) {
        out << "  >= " << number(kAbsoluteThresholds[i], 1) << " ms: "
            << s.thresholds.absolute[i] << " ("
            << number(s.thresholds.per1000Frames[i], 2) << "/1000 frames, "
            << number(s.thresholds.perMinute[i], 2) << "/min)\n";
    }
    for (size_t i = 0; i < kBudgetMultipliers.size(); ++i) {
        out << "  > " << number(kBudgetMultipliers[i], 1) << "x budget: "
            << s.thresholds.budgetRelative[i] << " ("
            << number(s.thresholds.budgetRelativePer1000Frames[i], 2) << "/1000 frames, "
            << number(s.thresholds.budgetRelativePerMinute[i], 2) << "/min)\n";
    }
    if (s.hasCpuCallback) {
        out << "  cpu callback ms: avg " << number(s.averageCpuCallbackMs) << " p95 "
            << number(s.p95CpuCallbackMs) << " over " << s.cpuCallbackSamples
            << " sample(s)\n";
    } else {
        out << "  cpu callback: unavailable\n";
    }
    out << "  subsystems (full run):\n";
    for (size_t i = 0; i < kSubsystemCount; ++i) {
        const SubsystemSummary& summary = s.subsystems[i];
        if (!summary.available) continue;
        out << "    " << subsystemName(static_cast<Subsystem>(i)) << " ms: avg "
            << number(summary.averageMs, 4) << " p95 " << number(summary.p95Ms, 4)
            << " p99 " << number(summary.p99Ms, 4) << " max "
            << number(summary.maxMs, 4) << " samples " << summary.totalSamples
            << " (percentiles from " << summary.samples << ")\n";
    }
    out << "  incidents captured: " << s.incidents
        << " dropped: " << s.incidentsDropped << "\n";
    if (s.hasOwnOverhead) {
        out << "  recorder overhead ms: avg " << number(s.averageOwnOverheadMs, 5) << " max "
            << number(s.maxOwnOverheadMs, 5) << " over " << s.ownOverheadSamples
            << " frame(s)\n";
    } else {
        out << "  recorder overhead: not measured\n";
    }
    out << "  note: this is a capture produced by the mod. It is not device validation\n"
           "  beyond the run it describes.\n";
    return out.str();
}

std::string BenchmarkRecorder::toJson() const {
    if (!m_hasResult) return std::string();

    const Stats& s = m_stats;
    std::ostringstream out;
    out << "{\n";
    out << "  \"tool\": \"fleet-apex-benchmark-recorder\",\n";
    out << "  \"schema\": 1,\n";
    out << "  \"run_id\": \"" << escapeJson(m_runId) << "\",\n";
    out << "  \"label\": \"" << escapeJson(m_config.label) << "\",\n";
    out << "  \"commit\": \"" << escapeJson(m_config.commitSha) << "\",\n";
    out << "  \"package_sha256\": \"" << escapeJson(m_config.packageSha256) << "\",\n";
    out << "  \"device\": \"" << escapeJson(m_config.device) << "\",\n";
    out << "  \"os\": \"" << escapeJson(m_config.os) << "\",\n";
    out << "  \"game_version\": \"" << escapeJson(m_config.gameVersion) << "\",\n";
    out << "  \"geode_version\": \"" << escapeJson(m_config.geodeVersion) << "\",\n";
    out << "  \"conditions\": \"" << escapeJson(m_config.conditions) << "\",\n";
    out << "  \"target_fps\": " << number(s.targetFps, 2) << ",\n";
    out << "  \"frame_budget_ms\": " << number(s.frameBudgetMs, 4) << ",\n";
    out << "  \"recorder_enabled\": true,\n";
    out << "  \"complete\": " << (s.complete ? "true" : "false") << ",\n";
    out << "  \"truncated\": " << (s.truncated ? "true" : "false") << ",\n";
    out << "  \"frames\": " << s.frames << ",\n";
    out << "  \"offered_frames\": " << s.offeredFrames << ",\n";
    out << "  \"rejected_invalid_frames\": " << s.rejectedInvalidFrames << ",\n";
    out << "  \"overflow_dropped_frames\": " << s.overflowDroppedFrames << ",\n";
    out << "  \"duration_ms\": " << number(s.durationMs, 3) << ",\n";
    out << "  \"frames_per_second\": " << number(s.averageFps, 3) << ",\n";
    out << "  \"frame_ms\": {\n";
    out << "    \"average\": " << number(s.averageMs) << ",\n";
    out << "    \"median\": " << number(s.medianMs) << ",\n";
    out << "    \"p90\": " << number(s.p90Ms) << ",\n";
    out << "    \"p95\": " << number(s.p95Ms) << ",\n";
    out << "    \"p99\": " << number(s.p99Ms) << ",\n";
    out << "    \"p99_9\": " << number(s.p999Ms) << ",\n";
    out << "    \"worst\": " << number(s.maxMs) << ",\n";
    out << "    \"best\": " << number(s.minMs) << ",\n";
    out << "    \"standard_deviation\": " << number(s.standardDeviationMs) << "\n";
    out << "  },\n";
    out << "  \"thresholds_ms\": [";
    for (size_t i = 0; i < kAbsoluteThresholds.size(); ++i) {
        if (i) out << ", ";
        out << "{\"at_ms\": " << number(kAbsoluteThresholds[i], 1)
            << ", \"count\": " << s.thresholds.absolute[i]
            << ", \"per_1000_frames\": " << number(s.thresholds.per1000Frames[i], 4)
            << ", \"per_minute\": " << number(s.thresholds.perMinute[i], 4) << "}";
    }
    out << "],\n";
    out << "  \"thresholds_frame_budget\": [";
    for (size_t i = 0; i < kBudgetMultipliers.size(); ++i) {
        if (i) out << ", ";
        out << "{\"multiple\": " << number(kBudgetMultipliers[i], 2)
            << ", \"count\": " << s.thresholds.budgetRelative[i]
            << ", \"per_1000_frames\": "
            << number(s.thresholds.budgetRelativePer1000Frames[i], 4)
            << ", \"per_minute\": " << number(s.thresholds.budgetRelativePerMinute[i], 4)
            << "}";
    }
    out << "],\n";
    if (s.hasCpuCallback) {
        out << "  \"cpu_callback_ms\": {\"average\": " << number(s.averageCpuCallbackMs)
            << ", \"p95\": " << number(s.p95CpuCallbackMs)
            << ", \"samples\": " << s.cpuCallbackSamples << "},\n";
    } else {
        out << "  \"cpu_callback_ms\": null,\n";
    }
    if (s.hasOwnOverhead) {
        out << "  \"recorder_overhead_ms\": {\"average\": "
            << number(s.averageOwnOverheadMs, 6) << ", \"max\": "
            << number(s.maxOwnOverheadMs, 6) << ", \"samples\": " << s.ownOverheadSamples
            << "},\n";
    } else {
        out << "  \"recorder_overhead_ms\": null,\n";
    }
    out << "  \"subsystems\": {\n";
    {
        bool first = true;
        for (size_t i = 0; i < kSubsystemCount; ++i) {
            const SubsystemSummary& summary = s.subsystems[i];
            if (!summary.available) continue;
            if (!first) out << ",\n";
            first = false;
            out << "    \"" << subsystemName(static_cast<Subsystem>(i)) << "\": {\"average\": "
                << number(summary.averageMs, 6) << ", \"p95\": "
                << number(summary.p95Ms, 6) << ", \"p99\": " << number(summary.p99Ms, 6)
                << ", \"max\": " << number(summary.maxMs, 6)
                << ", \"samples\": " << summary.totalSamples
                << ", \"percentile_samples\": " << summary.samples << "}";
        }
        out << "\n  },\n";
    }
    out << "  \"incidents_captured\": " << s.incidents << ",\n";
    out << "  \"incidents_dropped\": " << s.incidentsDropped << ",\n";
    out << "  \"incidents\": [";
    for (size_t i = 0; i < m_incidents.size(); ++i) {
        const SpikeIncident& incident = m_incidents[i];
        const FrameSampleDetails& d = incident.details;
        if (i) out << ",";
        out << "\n    {\"frame_index\": " << incident.frameIndex
            << ", \"frame_ms\": " << number(incident.frameMs)
            << ", \"frame_budget_ms\": " << number(incident.frameBudgetMs, 4)
            << ", \"session_generation\": " << d.sessionGeneration;
        if (d.cpuCallbackAvailable) {
            out << ", \"cpu_callback_ms\": " << number(d.cpuCallbackMs);
        } else {
            out << ", \"cpu_callback_ms\": null";
        }
        if (d.objectScanAvailable) {
            out << ", \"object_scan_ms\": " << number(d.objectScanMs);
        } else {
            out << ", \"object_scan_ms\": null";
        }
        if (d.analysisAvailable) {
            out << ", \"analysis_ms\": " << number(d.analysisMs);
        } else {
            out << ", \"analysis_ms\": null";
        }
        if (d.levelAnalysisAvailable) {
            out << ", \"level_analysis_ms\": " << number(d.levelAnalysisMs);
        } else {
            out << ", \"level_analysis_ms\": null";
        }
        if (d.profilerAvailable) {
            out << ", \"profiler_ms\": " << number(d.profilerMs);
        } else {
            out << ", \"profiler_ms\": null";
        }
        if (d.uiRefreshAvailable) {
            out << ", \"ui_refresh_ms\": " << number(d.uiRefreshMs);
        } else {
            out << ", \"ui_refresh_ms\": null";
        }
        if (d.graphRedrawAvailable) {
            out << ", \"graph_redrew\": " << (d.graphRedrew ? "true" : "false")
                << ", \"graph_redraw_ms\": " << number(d.graphRedrawMs);
        } else {
            out << ", \"graph_redrew\": null, \"graph_redraw_ms\": null";
        }
        if (d.rescanAvailable) {
            out << ", \"rescan_cursor\": " << d.rescanCursor
                << ", \"rescan_objects\": " << d.rescanObjects;
        } else {
            out << ", \"rescan_cursor\": null, \"rescan_objects\": null";
        }
        out << ", \"thermal\": \""
            << (d.thermalAvailable ? thermalLabel(d.thermal) : "unavailable") << "\"";
        if (d.memoryAvailable) {
            out << ", \"memory_mb\": " << d.memoryMb;
        } else {
            out << ", \"memory_mb\": null";
        }
        if (d.policyAvailable) {
            out << ", \"policy_flags\": " << static_cast<unsigned int>(d.policyFlags);
        } else {
            out << ", \"policy_flags\": null";
        }
        out << "}";
    }
    if (!m_incidents.empty()) out << "\n  ";
    out << "]\n}\n";
    return out.str();
}

std::string BenchmarkRecorder::toCsv() const {
    if (!m_hasResult) return std::string();

    const Stats& s = m_stats;
    std::ostringstream out;
    out << "run_id,label,commit,package_sha256,device,os,game_version,geode_version,"
           "conditions,target_fps,frame_budget_ms,duration_ms,frames,offered_frames,"
           "rejected_invalid_frames,overflow_dropped_frames,complete,truncated,"
           "average_fps,min_ms,average_ms,median_ms,p90_ms,p95_ms,p99_ms,p999_ms,"
           "worst_ms,stddev_ms,count_33_3,count_50,count_100,count_250,"
           "per1000_33_3,per1000_50,per1000_100,per1000_250,"
           "permin_33_3,permin_50,permin_100,permin_250,"
           "over_1_5x_budget,over_3x_budget,over_6x_budget,"
           "cpu_callback_available,cpu_callback_avg_ms,cpu_callback_p95_ms,"
           "incidents_captured,incidents_dropped,"
           "recorder_avg_overhead_ms,recorder_max_overhead_ms\n";

    auto csvField = [](const std::string& value) {
        if (value.find_first_of(",\"\n") == std::string::npos) return value;
        std::string quoted = "\"";
        for (const char c : value) {
            if (c == '"') quoted += "\"\"";
            else quoted += c;
        }
        quoted += '"';
        return quoted;
    };

    out << csvField(m_runId) << ','
        << csvField(m_config.label) << ','
        << csvField(m_config.commitSha) << ','
        << csvField(m_config.packageSha256) << ','
        << csvField(m_config.device) << ','
        << csvField(m_config.os) << ','
        << csvField(m_config.gameVersion) << ','
        << csvField(m_config.geodeVersion) << ','
        << csvField(m_config.conditions) << ','
        << number(s.targetFps, 2) << ','
        << number(s.frameBudgetMs, 4) << ','
        << number(s.durationMs, 3) << ','
        << s.frames << ','
        << s.offeredFrames << ','
        << s.rejectedInvalidFrames << ','
        << s.overflowDroppedFrames << ','
        << (s.complete ? "true" : "false") << ','
        << (s.truncated ? "true" : "false") << ','
        << number(s.averageFps, 3) << ','
        << number(s.minMs) << ','
        << number(s.averageMs) << ','
        << number(s.medianMs) << ','
        << number(s.p90Ms) << ','
        << number(s.p95Ms) << ','
        << number(s.p99Ms) << ','
        << number(s.p999Ms) << ','
        << number(s.maxMs) << ','
        << number(s.standardDeviationMs) << ','
        << s.thresholds.absolute[0] << ','
        << s.thresholds.absolute[1] << ','
        << s.thresholds.absolute[2] << ','
        << s.thresholds.absolute[3] << ','
        << number(s.thresholds.per1000Frames[0], 4) << ','
        << number(s.thresholds.per1000Frames[1], 4) << ','
        << number(s.thresholds.per1000Frames[2], 4) << ','
        << number(s.thresholds.per1000Frames[3], 4) << ','
        << number(s.thresholds.perMinute[0], 4) << ','
        << number(s.thresholds.perMinute[1], 4) << ','
        << number(s.thresholds.perMinute[2], 4) << ','
        << number(s.thresholds.perMinute[3], 4) << ','
        << s.thresholds.budgetRelative[0] << ','
        << s.thresholds.budgetRelative[1] << ','
        << s.thresholds.budgetRelative[2] << ','
        << (s.hasCpuCallback ? "true" : "false") << ','
        << (s.hasCpuCallback ? number(s.averageCpuCallbackMs) : std::string("")) << ','
        << (s.hasCpuCallback ? number(s.p95CpuCallbackMs) : std::string("")) << ','
        << s.incidents << ','
        << s.incidentsDropped << ','
        << (s.hasOwnOverhead ? number(s.averageOwnOverheadMs, 6) : std::string("")) << ','
        << (s.hasOwnOverhead ? number(s.maxOwnOverheadMs, 6) : std::string("")) << '\n';
    return out.str();
}

} // namespace fleetapex
