#include "ThermalProbe.h"

#include <cmath>

namespace fleetapex {

bool ThermalProbe::update(uint64_t nowMs) {
    if (m_source == nullptr) return false;

    // A clock that went backwards must not stall the cadence: poll now.
    const bool clockReset = m_hasReading && nowMs < m_lastPollMs;
    if (m_hasReading && !clockReset && nowMs - m_lastPollMs < m_interval) {
        return false;
    }

    m_lastPollMs = nowMs;
    m_hasReading = true;

    ThermalReading reading;
    if (!m_source->read(reading)) {
        // A failed read is NOT a healthy device: drop the usable state so a
        // stale condition cannot be reported as current.
        ++m_failures;
        m_state = ThermalState::Unknown;
        m_stateKnown = false;
        m_hasTemperature = false;
        m_celsius = 0.0;
        m_sourceName = "unavailable";
        return false;
    }

    // A reading of Unavailable is not a measurement either.
    if (reading.state == ThermalState::Unavailable) {
        ++m_failures;
        m_state = ThermalState::Unknown;
        m_stateKnown = false;
        m_hasTemperature = false;
        m_celsius = 0.0;
        m_sourceName = reading.source != nullptr ? reading.source : "unavailable";
        return false;
    }

    m_state = reading.state;
    // Unknown is a real state, but it does not establish a condition, so it is
    // retained as Unknown and not treated as usable evidence.
    m_stateKnown = reading.state != ThermalState::Unknown;
    m_hasTemperature = reading.hasTemperature && std::isfinite(reading.celsius) &&
                       reading.celsius > -273.15 && reading.celsius < 1000.0;
    m_celsius = m_hasTemperature ? reading.celsius : 0.0;
    m_sourceName = reading.source != nullptr ? reading.source : "unknown";
    ++m_readings;
    return true;
}

ThermalSnapshot ThermalProbe::snapshot(uint64_t nowMs) const {
    ThermalSnapshot snapshot;

    snapshot.supported = m_source != nullptr && m_source->supported();
    snapshot.source = m_sourceName;

    if (!m_hasReading) {
        snapshot.stale = true;
        snapshot.ageMs = 0;
        return snapshot;
    }

    snapshot.ageMs = nowMs >= m_lastPollMs ? nowMs - m_lastPollMs : 0;
    snapshot.stale = snapshot.ageMs > kStaleAfterMs;

    snapshot.state = m_state;
    snapshot.stateKnown = m_stateKnown && !snapshot.stale;
    snapshot.hasTemperature = m_hasTemperature && !snapshot.stale;
    snapshot.celsius = snapshot.hasTemperature ? m_celsius : 0.0;
    return snapshot;
}

void ThermalProbe::reset() {
    m_state = ThermalState::Unavailable;
    m_stateKnown = false;
    m_hasTemperature = false;
    m_celsius = 0.0;
    m_sourceName = "none";
    m_hasReading = false;
    m_lastPollMs = 0;
}

} // namespace fleetapex
