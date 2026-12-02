/**
 * FLEET APEX v0.5 - Benchmark
 *
 * A fixed-capacity, repeatable in-game benchmark.
 *
 * ---------------------------------------------------------------------------
 * RULES
 * ---------------------------------------------------------------------------
 *   - Recording starts on the first ACTIVE gameplay frame; the caller (FleetCore)
 *     only feeds frames while a level session is active, so the pause menu and
 *     loading screen never contribute.
 *   - Buffers are reserved once (kCapacity); addFrame() never allocates after
 *     the first kCapacity samples, so the per-frame path does not grow.
 *   - Frame intervals, the CPU callback duration and GPU time (when a validated
 *     timer produced one) are recorded separately and never added together.
 *   - A comparison is only offered when both runs hold enough samples and share
 *     the same target. Comparing single runs is reported as a note, not as a
 *     proven improvement: FPS is never claimed to have improved from one pair of
 *     runs.
 */

#ifndef FLEET_APEX_BENCHMARK_H
#define FLEET_APEX_BENCHMARK_H

#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

namespace fleetapex {

class Benchmark {
public:
    static constexpr size_t kCapacity = 2048;
    /// A comparison needs at least this many samples in each run to be worth
    /// reporting at all; below it the note says the run is too short.
    static constexpr size_t kMinComparisonSamples = 60;
    static constexpr double kMinFrameMs = 0.0;
    static constexpr double kMaxFrameMs = 5000.0;

    struct Summary {
        bool hasData = false;
        size_t samples = 0;
        double averageMs = 0.0;
        double medianMs = 0.0;
        double p95Ms = 0.0;
        double p99Ms = 0.0;
        double worstMs = 0.0;
        /// Mean of the slowest 1% of frames. Needs >= 100 samples.
        double onePercentLowMs = 0.0;
        bool hasOnePercentLow = false;

        bool hasCpuCallback = false;
        double averageCpuCallbackMs = 0.0;
        size_t cpuCallbackSamples = 0;

        bool hasGpuTime = false;
        double averageGpuMs = 0.0;
        size_t gpuSamples = 0;

        uint64_t appliedActions = 0;
        uint64_t filterSkips = 0;
    };

    struct Comparison {
        /// True only when both runs have enough samples and share a target.
        bool comparable = false;
        size_t beforeSamples = 0;
        size_t afterSamples = 0;
        double averageFrameTimeDeltaMs = 0.0;
        double p99FrameTimeDeltaMs = 0.0;
        /// True only when the average AND P99 both moved in the right
        /// direction by a margin that is not noise.
        bool frameTimeImproved = false;
        std::string note;
    };

    Benchmark() { reserve(); }

    /// Start a run. Conditions are recorded verbatim so a report can state the
    /// hardware/game/refresh-rate context it was taken under.
    void begin(const std::string& conditions, double targetFrameTimeMs);
    /// Stop a run. Data is retained for reporting until reset().
    void stop();
    bool isRecording() const { return m_recording; }
    void reset();

    void addFrame(double ms);
    void addGpu(double ms);
    void addCpuCallback(double ms);
    void addAppliedAction() { ++m_appliedActions; }
    void addFilterSkip() { ++m_filterSkips; }

    Summary summary() const;

    /// Compare two completed runs. Never claims an improvement from a single
    /// pair of runs; the note says what is needed to confirm one.
    static Comparison compare(const Benchmark& before, const Benchmark& after);

    const std::string& conditions() const { return m_conditions; }
    double targetFrameTimeMs() const { return m_target; }
    size_t sampleCount() const { return m_frames.size(); }

private:
    void reserve();

    std::vector<double> m_frames;
    std::vector<double> m_gpu;
    /// Reused sort buffer: `summary()` is a query, not the per-frame path.
    mutable std::vector<double> m_scratch;

    std::string m_conditions;
    double m_target = 16.67;
    double m_callbackSum = 0.0;
    size_t m_callbackCount = 0;
    uint64_t m_appliedActions = 0;
    uint64_t m_filterSkips = 0;
    bool m_recording = false;
};

} // namespace fleetapex

#endif // FLEET_APEX_BENCHMARK_H
