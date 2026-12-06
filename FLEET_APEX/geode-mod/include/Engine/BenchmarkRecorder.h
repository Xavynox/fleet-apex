/**
 * FLEET APEX v0.7.6 - Benchmark recorder
 *
 * A bounded, explicit-start capture that turns one run into the statistics a
 * performance claim needs: frame-interval percentiles, absolute and
 * frame-budget-relative hitch counts, per-minute and per-1000-frame rates, and
 * a ring of spike incidents so an individual hitch can be attributed instead of
 * guessed at.
 *
 * ---------------------------------------------------------------------------
 * RULES
 * ---------------------------------------------------------------------------
 *   - DISABLED BY DEFAULT. Nothing is allocated and no frame is inspected until
 *     begin() is called by an explicit developer/diagnostic action.
 *   - Every buffer is reserved once in begin(). addFrame() is O(1): one append,
 *     a few running sums and at most one fixed-size incident record. There is no
 *     allocation, no sort, no string formatting and no I/O in the frame path.
 *   - Percentiles are computed once, in stop(), from a reused scratch buffer.
 *     Exporting is only possible after a recording stops.
 *   - Buffer contents are never silently discarded. A run that reaches the frame
 *     capacity or the incident capacity reports truncated()/complete() = false
 *     and counts the dropped records, so a short report can never be presented
 *     as a complete one.
 *   - A subsystem timing that was not supplied is UNAVAILABLE, never zero. Each
 *     optional field carries its own availability flag.
 *   - The recorder measures its own cost (recordOwnOverhead) so a report can
 *     state how much the instrumentation added.
 *
 * ---------------------------------------------------------------------------
 * SCOPE
 * ---------------------------------------------------------------------------
 * This is a host-testable measurement component. It does not read platform
 * counters, does not touch the GPU and does not write files: the caller decides
 * where an exported report goes. Host unit tests over synthetic samples are NOT
 * device benchmark results.
 */

#ifndef FLEET_APEX_BENCHMARK_RECORDER_H
#define FLEET_APEX_BENCHMARK_RECORDER_H

#include "ThermalSource.h"

#include <array>
#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

namespace fleetapex {

/// Optional per-frame details for one recorded sample. Every measurement that
/// was not taken keeps `available == false`; a zero is never substituted for a
/// missing reading.
struct FrameSampleDetails {
    bool cpuCallbackAvailable = false;
    double cpuCallbackMs = 0.0;

    bool objectScanAvailable = false;
    double objectScanMs = 0.0;

    bool analysisAvailable = false;
    double analysisMs = 0.0;

    /// LevelAnalyzer work (object add/remove/scan finalisation) that ran during
    /// the frame window. Separate from `analysisMs`, which is the adaptive
    /// engine's own analysis pass.
    bool levelAnalysisAvailable = false;
    double levelAnalysisMs = 0.0;

    bool profilerAvailable = false;
    double profilerMs = 0.0;

    bool uiRefreshAvailable = false;
    double uiRefreshMs = 0.0;

    bool graphRedrawAvailable = false;
    bool graphRedrew = false;
    double graphRedrawMs = 0.0;

    bool rescanAvailable = false;
    uint32_t rescanCursor = 0;
    uint32_t rescanObjects = 0;

    bool thermalAvailable = false;
    ThermalState thermal = ThermalState::Unavailable;

    bool memoryAvailable = false;
    uint64_t memoryMb = 0;

    bool policyAvailable = false;
    /// Bit field, so the incident ring stays a fixed-size, allocation-free POD.
    /// bit 0 automation, 1 sprite fast-path, 2 diagnostics reduction, 3 particle
    /// budget.
    uint8_t policyFlags = 0;

    uint64_t sessionGeneration = 0;
};

/// One captured hitch: the frame interval and everything the caller could state
/// about that frame. Bounded and copied by value into the ring.
struct SpikeIncident {
    uint64_t frameIndex = 0;
    double frameMs = 0.0;
    double frameBudgetMs = 0.0;
    FrameSampleDetails details;
};

class BenchmarkRecorder {
public:
    /// ~9 minutes of 60 FPS frames. Reserved only while a capture is active.
    static constexpr size_t kFrameCapacity = 32768;
    static constexpr size_t kIncidentCapacity = 128;

    /// Absolute hitch thresholds, in milliseconds.
    static constexpr std::array<double, 4> kAbsoluteThresholds{33.3, 50.0, 100.0, 250.0};
    /// Frame-budget multiples reported separately from the absolute thresholds.
    static constexpr std::array<double, 3> kBudgetMultipliers{1.5, 3.0, 6.0};

    static constexpr double kMinFrameMs = 0.0;
    static constexpr double kMaxFrameMs = 5000.0;

    struct Config {
        std::string label;
        std::string commitSha;
        std::string packageSha256;
        std::string device;
        std::string os;
        std::string gameVersion;
        std::string geodeVersion;
        std::string conditions;
        /// The configured frame-rate target, not an assumed 60 FPS.
        double targetFps = 60.0;
        /// A frame at or above this interval also becomes a spike incident.
        double hitchThresholdMs = 50.0;
    };

    struct ThresholdCounts {
        /// Counts at each entry of kAbsoluteThresholds.
        std::array<uint64_t, 4> absolute{};
        std::array<double, 4> per1000Frames{};
        std::array<double, 4> perMinute{};

        /// Counts above each entry of kBudgetMultipliers times the frame budget.
        std::array<uint64_t, 3> budgetRelative{};
        std::array<double, 3> budgetRelativePer1000Frames{};
        std::array<double, 3> budgetRelativePerMinute{};
    };

    struct Stats {
        bool hasData = false;
        /// True only when a stopped run captured every offered frame and no
        /// incident record was dropped.
        bool complete = false;
        bool truncated = false;

        size_t frames = 0;
        uint64_t offeredFrames = 0;
        uint64_t rejectedInvalidFrames = 0;
        uint64_t overflowDroppedFrames = 0;

        /// Sum of the recorded frame intervals.
        double durationMs = 0.0;
        double frameBudgetMs = 0.0;
        double targetFps = 0.0;

        double minMs = 0.0;
        double maxMs = 0.0;
        double averageMs = 0.0;
        double medianMs = 0.0;
        double p90Ms = 0.0;
        double p95Ms = 0.0;
        double p99Ms = 0.0;
        double p999Ms = 0.0;
        double standardDeviationMs = 0.0;
        /// 1000 / average interval. Derived from the recorded intervals only.
        double averageFps = 0.0;

        ThresholdCounts thresholds;

        bool hasCpuCallback = false;
        size_t cpuCallbackSamples = 0;
        double averageCpuCallbackMs = 0.0;
        double p95CpuCallbackMs = 0.0;

        uint64_t incidents = 0;
        uint64_t incidentsDropped = 0;

        /// Overhead of the recorder's own commit path, when it was measured.
        bool hasOwnOverhead = false;
        size_t ownOverheadSamples = 0;
        double averageOwnOverheadMs = 0.0;
        double maxOwnOverheadMs = 0.0;
    };

    BenchmarkRecorder() = default;

    /// Start a capture. Returns false when a capture is already running or the
    /// configuration is unusable; a refused begin() leaves the current capture
    /// untouched.
    bool begin(const Config& config);
    /// Stop the running capture and compute its statistics. A no-op when no
    /// capture is running, so a duplicated stop cannot publish twice.
    bool stop();
    void reset();

    bool isRecording() const { return m_recording; }
    bool hasResult() const { return m_hasResult; }
    const Config& config() const { return m_config; }

    /// Record one frame interval. `accepted` says whether the sample entered the
    /// window; a rejected sample (non-finite, non-positive, absurdly large) is
    /// counted and never substituted with a placeholder.
    bool addFrame(double frameMs, const FrameSampleDetails& details = FrameSampleDetails());

    /// Record the recorder's own commit cost for one frame, when the caller
    /// measured it. Ignored outside a capture.
    void recordOwnOverhead(double ms);

    size_t frameCount() const { return m_frames.size(); }
    uint64_t offeredFrames() const { return m_offeredFrames; }
    bool truncated() const { return m_overflow; }

    /// Incidents are only populated for frames at or above the hitch threshold.
    const std::vector<SpikeIncident>& incidents() const { return m_incidents; }
    uint64_t incidentsDropped() const { return m_incidentsDropped; }

    /// The statistics computed by the last stop(). `hasData` is false while a
    /// capture is running and before the first stop().
    const Stats& stats() const { return m_stats; }

    /// Run identity, so two reports can be told apart.
    const std::string& runId() const { return m_runId; }

    /// Exports. Empty when no capture has been stopped, because a partial
    /// in-progress capture must never be presented as a result.
    std::string toJson() const;
    std::string toCsv() const;
    std::string toSummaryText() const;

private:
    void reserve();
    void computeStats();

    std::vector<double> m_frames;
    std::vector<double> m_callbacks;
    /// Reused for percentile selection; never touched in the frame path.
    mutable std::vector<double> m_scratch;
    std::vector<SpikeIncident> m_incidents;

    Config m_config;
    Stats m_stats;
    std::string m_runId;

    double m_sumMs = 0.0;
    double m_sumSqMs = 0.0;
    double m_minMs = 0.0;
    double m_maxMs = 0.0;
    double m_callbackSum = 0.0;

    double m_overheadSum = 0.0;
    double m_overheadMax = 0.0;
    size_t m_overheadSamples = 0;

    uint64_t m_offeredFrames = 0;
    uint64_t m_rejectedInvalid = 0;
    uint64_t m_overflowDropped = 0;
    uint64_t m_incidentsDropped = 0;
    uint64_t m_runCounter = 0;

    bool m_recording = false;
    bool m_hasResult = false;
    bool m_overflow = false;
};

} // namespace fleetapex

#endif // FLEET_APEX_BENCHMARK_RECORDER_H
