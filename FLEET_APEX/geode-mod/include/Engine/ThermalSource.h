/**
 * FLEET APEX v0.6 - ThermalSource
 *
 * The platform seam for DEVICE THERMAL CONDITION.
 *
 * ---------------------------------------------------------------------------
 * STATE MODEL
 * ---------------------------------------------------------------------------
 *   Unavailable  no dependable source exists on this platform/build
 *   Unknown      a source exists but returned no usable condition yet
 *   Nominal      device reports normal thermal operation
 *   Fair         mild thermal pressure
 *   Moderate     platform is throttling
 *   Severe       heavy throttling
 *   Critical     critical pressure
 *   Emergency    the platform reports an emergency/shutdown level
 *
 * `Unavailable` and `Unknown` exist so that missing telemetry can never be
 * mistaken for a healthy device. A source that cannot read reports false or
 * Unavailable; no temperature is ever invented.
 *
 * ---------------------------------------------------------------------------
 * PLATFORM SOURCES (investigated, not assumed)
 * ---------------------------------------------------------------------------
 *   Android (API 30+)  The documented NDK thermal entry points
 *                      (AThermal_acquireManager / AThermal_getCurrentThermalStatus
 *                      / AThermal_releaseManager) resolved at runtime from
 *                      libandroid.so. They exist only from API 30, and the mod
 *                      is built with a lower minimum SDK, so a runtime device
 *                      level check decides availability: API 30+ devices report
 *                      a real STATUS (not a temperature), older devices report
 *                      unsupported without breaking the build.
 *   iOS 11+            NSProcessInfo.thermalState, through the Objective-C++
 *                      bridge that is compiled only for the iOS target. It
 *                      reports a CONDITION (nominal / fair / serious /
 *                      critical), never a temperature, and a change
 *                      notification keeps the cached value current between
 *                      the bounded polls.
 *   Windows            no documented, non-invasive per-application thermal API
 *                      exists; reports unsupported.
 *   macOS              NSProcessInfo.thermalState exists there too, but the
 *                      bridge is compiled by the iOS target only, so this
 *                      build reports unsupported rather than breaking the
 *                      C++ build.
 *   Everything else    unsupported.
 *
 * No root, no vendor SDK, no shell command, no undocumented symbol and no
 * system file is used. Temperatures are only exposed where the platform
 * reports a real temperature value.
 */

#ifndef FLEET_APEX_THERMAL_SOURCE_H
#define FLEET_APEX_THERMAL_SOURCE_H

#include <cstdint>

namespace fleetapex {

enum class ThermalState {
    /// No dependable source exists on this platform.
    Unavailable = 0,
    /// A source exists, but no usable condition was reported yet.
    Unknown,
    Nominal,
    Fair,
    Moderate,
    Severe,
    Critical,
    Emergency
};

/// Stable, machine-readable name (also used verbatim in the UI/log).
const char* thermalStateName(ThermalState state);

/// True only for a condition that justifies constraining automation:
/// Moderate or worse. Unknown/Unavailable never constrain anything, because
/// missing telemetry is not evidence of pressure.
inline bool isThermallyConstrained(ThermalState state) {
    return state == ThermalState::Moderate || state == ThermalState::Severe ||
           state == ThermalState::Critical || state == ThermalState::Emergency;
}

/// True when this condition is real enough to matter for a classification.
inline bool hasThermalEvidence(ThermalState state) {
    return state != ThermalState::Unavailable && state != ThermalState::Unknown;
}

/// Android AThermalStatus (0..6) -> state. Out-of-range maps to Unknown,
/// never to Nominal: an unrecognised level is not a healthy device.
ThermalState thermalStateFromAndroidStatus(int status);

/// Apple NSProcessInfoThermalState (0..3) -> state. iOS and macOS share this
/// enum: nominal, fair, serious (Severe here) and critical. An out-of-range
/// value is Unknown, never Nominal.
ThermalState thermalStateFromAppleStatus(int status);

/// One reading. `hasTemperature` is false wherever the platform reports a
/// condition only (Android, iOS), so no temperature is fabricated.
struct ThermalReading {
    ThermalState state = ThermalState::Unknown;
    bool hasTemperature = false;
    double celsius = 0.0;
    const char* source = "none";
};

class ThermalSource {
public:
    virtual ~ThermalSource() = default;

    /// True only when this platform/build really exposes a thermal API.
    virtual bool supported() const = 0;

    /// Read the current condition. False means "no dependable reading now";
    /// the caller keeps the metric unavailable instead of assuming nominal.
    virtual bool read(ThermalReading& out) = 0;
};

/// The platform implementation. Fails open everywhere: an unsupported build
/// returns false and reports Unavailable, and a failing API is a failed read.
class PlatformThermalSource : public ThermalSource {
public:
    /// Removes the iOS change-notification observer, if one was registered,
    /// so a mod unload cannot leave a block pointing into an unloaded image.
    ~PlatformThermalSource() override;

    bool supported() const override;
    bool read(ThermalReading& out) override;
};

} // namespace fleetapex

#endif // FLEET_APEX_THERMAL_SOURCE_H
