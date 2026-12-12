/**
 * FLEET APEX v0.6 - ThermalProbe
 *
 * Bounded thermal polling plus the thermal-aware automation policy.
 *
 * ---------------------------------------------------------------------------
 * POLLING CONTRACT
 * ---------------------------------------------------------------------------
 *   - The probe reads at most once per kPollIntervalMs of MONOTONIC time. The
 *     per-frame call is O(1) and performs no allocation: it compares two
 *     integers and, only when the interval elapsed, one platform read.
 *   - A reading older than kStaleAfterMs is reported STALE. It is never used
 *     as if it were current.
 *   - A failed read increments a failure counter and leaves the metric
 *     UNKNOWN/UNAVAILABLE. It never becomes Nominal.
 *   - A non-monotonic timestamp (a clock reset) forces a read instead of
 *     stalling the cadence forever.
 *   - reset() forgets the last reading; the platform source is kept.
 *
 * The probe never blocks the render thread and never waits for the platform.
 */

#ifndef FLEET_APEX_THERMAL_PROBE_H
#define FLEET_APEX_THERMAL_PROBE_H

#include "OptimizationLayer.h"
#include "ThermalSource.h"

#include <cstdint>
#include <cstddef>

namespace fleetapex {

/// What a consumer may read. `state` is only usable when `stateKnown` is true
/// and `stale` is false.
struct ThermalSnapshot {
    ThermalState state = ThermalState::Unavailable;
    /// A dependable platform source exists on this build.
    bool supported = false;
    /// A usable, current reading was committed for the retained condition.
    bool stateKnown = false;
    /// The retained reading is older than kStaleAfterMs (or absent).
    bool stale = true;
    uint64_t ageMs = 0;
    bool hasTemperature = false;
    double celsius = 0.0;
    const char* source = "none";

    /// Thermal pressure that must constrain automation right now.
    bool constrained() const {
        return stateKnown && !stale && isThermallyConstrained(state);
    }
};

/**
 * Thermal-aware automation policy.
 *
 * Kept deliberately small and free of engine types, so the rule is testable
 * on its own and can never be conflated with the bottleneck policy.
 */
class ThermalPolicy {
public:
    /// Under thermal pressure automation may only reduce FLEET APEX's own
    /// diagnostics workload; it must not run an experiment that could add
    /// heat or change the visible frame.
    static bool restrictsAutomation(const ThermalSnapshot& thermal) {
        return thermal.constrained();
    }

    /// True when the reading is real enough to carry into a classification.
    static bool supportsClassification(const ThermalSnapshot& thermal) {
        return thermal.stateKnown && !thermal.stale &&
               hasThermalEvidence(thermal.state);
    }
};

class ThermalProbe {
public:
    /// Bounded polling cadence. A platform status changes on the scale of
    /// seconds; 1.5 s is several frames of headroom and costs one API call.
    static constexpr uint32_t kPollIntervalMs = 1500;
    /// A reading this old is stale (3 polls plus headroom).
    static constexpr uint64_t kStaleAfterMs = 5000;
    /// A faster cadence cannot observe a platform status changing that fast,
    /// so it is clamped rather than honoured.
    static constexpr uint32_t kMinPollIntervalMs = 100;

    ThermalProbe() = default;
    ~ThermalProbe() = default;

    /// The source is NOT owned and must outlive the probe.
    void setSource(ThermalSource* source) { m_source = source; }
    ThermalSource* source() const { return m_source; }

    /// Clamp the cadence. Zero or a value below 100 ms would poll far more
    /// often than a platform status can change, so it is clamped.
    void setPollIntervalMs(uint32_t ms) {
        m_interval = ms < kMinPollIntervalMs ? kMinPollIntervalMs : ms;
    }
    uint32_t pollIntervalMs() const { return m_interval; }

    /// Poll when due. O(1), allocation-free on the skipped path. Returns true
    /// only when a new reading was committed.
    bool update(uint64_t nowMs);

    /// What a consumer may read now. O(1), no allocation.
    ThermalSnapshot snapshot(uint64_t nowMs) const;

    bool supported() const { return m_source != nullptr && m_source->supported(); }
    uint64_t readings() const { return m_readings; }
    uint64_t failures() const { return m_failures; }
    bool hasReading() const { return m_hasReading; }

    /// Forget the retained reading (keeps the platform source and counters).
    void reset();

private:
    ThermalSource* m_source = nullptr;

    ThermalState m_state = ThermalState::Unavailable;
    bool m_stateKnown = false;
    bool m_hasTemperature = false;
    double m_celsius = 0.0;
    const char* m_sourceName = "none";

    bool m_hasReading = false;
    uint64_t m_lastPollMs = 0;
    uint32_t m_interval = kPollIntervalMs;

    uint64_t m_readings = 0;
    uint64_t m_failures = 0;
};

} // namespace fleetapex

#endif // FLEET_APEX_THERMAL_PROBE_H
