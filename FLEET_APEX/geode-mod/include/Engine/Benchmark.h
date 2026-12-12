/**
 * FLEET APEX v0.6 - Benchmark
 *
 * A fixed-capacity, repeatable in-game benchmark with ENVIRONMENT METADATA, so
 * two runs can be qualified before anything is called an improvement.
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
 *   - Every run records where it was taken: platform, architecture, mod and game
 *     version, frame-time target, the thermal condition at start and end, the
 *     measurement sources that produced data, and the player's own conditions.
 *     No serial number, account identifier or other personal data is recorded.
 *   - A comparison is only offered when both runs hold enough samples, share a
 *     frame-time target, and their thermal conditions are compatible. Results
 *     that differ materially in thermal condition are REJECTED; an unknown
 *     thermal condition is reported as a qualification, not silently ignored.
 *   - Comparing runs is reported as a note, never as a proven improvement:
 *     FPS is never claimed to have improved from one pair of runs.
 */

#ifndef FLEET_APEX_BENCHMARK_H
#define FLEET_APEX_BENCHMARK_H

#include "ThermalSource.h"

#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

namespace fleetapex {

struct ThermalSnapshot;

class Benchmark {
public:
    static constexpr size_t kCapacity = 2048;
    /// A comparison needs at least this many samples in each run to be worth
    /// reporting at all; below it the note says the run is too short.
    static constexpr size_t kMinComparisonSamples = 60;
    static constexpr double kMinFrameMs = 0.0;
    static constexpr double kMaxFrameMs = 5000.0;

    /// Where a run was taken. Descriptive metadata only - never a device
    /// identifier, serial number or account.
    struct Environment {
        bool captured = false;
        std::string platform;
        std::string architecture;
        std::string modVersion;
        std::string gameVersion;
        double targetFrameTimeMs = 0.0;

        bool startThermalKnown = false;
        ThermalState startThermal = ThermalState::Unavailable;
        bool endThermalKnown = false;
        ThermalState endThermal = ThermalState::Unavailable;

        /// For example "frame interval; cpu callback; gpu: unavailable".
        std::string measurementSources;
        /// The player's own description of the test conditions.
        std::string conditions;
    };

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
        /// True only when both runs have enough samples, share a target and
        /// their thermal conditions are compatible.
        bool comparable = false;
        size_t beforeSamples = 0;
        size_t afterSamples = 0;

        // Deltas are (after - before); negative means the later run was
        // faster. They are only meaningful when `comparable` is true.
        double averageFrameTimeDeltaMs = 0.0;
        double medianFrameTimeDeltaMs = 0.0;
        double p95FrameTimeDeltaMs = 0.0;
        double p99FrameTimeDeltaMs = 0.0;
        double worstFrameTimeDeltaMs = 0.0;
        bool hasOnePercentLowDelta = false;
        double onePercentLowDeltaMs = 0.0;
        bool hasCpuCallbackDelta = false;
        double cpuCallbackDeltaMs = 0.0;

        /// True only when the average AND P99 both moved in the right
        /// direction by a margin that is not noise.
        bool frameTimeImproved = false;

        // --- Thermal provenance of the pair ---
        bool thermalKnown = false;
        bool thermalConditionsDiffer = false;
        ThermalState beforeThermal = ThermalState::Unavailable;
        ThermalState afterThermal = ThermalState::Unavailable;
        std::string thermalNote;

        std::string note;
    };

    Benchmark() { reserve(); }

    /// Start a run. Conditions are recorded verbatim so a report can state the
    /// hardware/game/refresh-rate context it was taken under.
    void begin(const std::string& conditions, double targetFrameTimeMs);
    /// Start a run with the full environment captured.
    void begin(const std::string& conditions, double targetFrameTimeMs,
               const Environment& environment);
    /// Stop a run. Data is retained for reporting until reset().
    void stop();
    /// Stop a run and record the thermal condition at the end of it.
    void stop(const ThermalSnapshot& thermal);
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

    /// True once a completed run has been retained for comparison.
    bool hasPreviousRun() const { return m_hasPrevious; }
    /// The current run against the immediately preceding completed run. The
    /// result says why it is not comparable when it is not.
    Comparison comparisonToPrevious() const;

    const Environment& environment() const { return m_environment; }
    const std::string& conditions() const { return m_conditions; }
    double targetFrameTimeMs() const { return m_target; }
    size_t sampleCount() const { return m_frames.size(); }

private:
    void reserve();
    /// Move the completed run into the retained "previous" slot.
    void writePrevious();

    struct RunSummary {
        Summary summary;
        Environment environment;
        double target = 16.67;
    };

    static Comparison compareRuns(const RunSummary& before, const RunSummary& after);

    std::vector<double> m_frames;
    std::vector<double> m_gpu;
    /// Reused sort buffer: `summary()` is a query, not the per-frame path.
    mutable std::vector<double> m_scratch;

    std::string m_conditions;
    Environment m_environment;
    double m_target = 16.67;
    double m_callbackSum = 0.0;
    size_t m_callbackCount = 0;
    uint64_t m_appliedActions = 0;
    uint64_t m_filterSkips = 0;
    bool m_recording = false;

    // --- Retained previous run (bounded: one run, no growth) ---
    RunSummary m_previous;
    bool m_hasPrevious = false;
};

} // namespace fleetapex

#endif // FLEET_APEX_BENCHMARK_H
