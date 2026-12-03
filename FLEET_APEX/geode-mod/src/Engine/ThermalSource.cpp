#include "ThermalSource.h"

#include <cmath>

// The Android thermal API is available from API level 30. Compiling against a
// lower __ANDROID_API__ must keep working, so the whole section is guarded
// and the source simply reports unsupported there.
#if defined(__ANDROID__) && defined(__ANDROID_API__) && __ANDROID_API__ >= 30
#include <android/api-level.h>
#include <android/thermal.h>
#define FLEET_APEX_ANDROID_THERMAL 1
#endif

namespace fleetapex {

const char* thermalStateName(ThermalState state) {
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
    return "unknown";
}

ThermalState thermalStateFromAndroidStatus(int status) {
    // AThermalStatus: 0 NONE, 1 LIGHT, 2 MODERATE, 3 SEVERE, 4 CRITICAL,
    // 5 EMERGENCY, 6 SHUTDOWN (and ATHERMAL_STATUS_ERROR in the API).
    switch (status) {
        case 0: return ThermalState::Nominal;
        case 1: return ThermalState::Fair;
        case 2: return ThermalState::Moderate;
        case 3: return ThermalState::Severe;
        case 4: return ThermalState::Critical;
        case 5: return ThermalState::Emergency;
        case 6: return ThermalState::Emergency;
        default: return ThermalState::Unknown;
    }
}

ThermalState thermalStateFromMacStatus(int status) {
    // NSProcessInfoThermalState: 0 nominal, 1 fair, 2 serious, 3 critical.
    switch (status) {
        case 0: return ThermalState::Nominal;
        case 1: return ThermalState::Fair;
        case 2: return ThermalState::Severe;
        case 3: return ThermalState::Critical;
        default: return ThermalState::Unknown;
    }
}

bool PlatformThermalSource::supported() const {
#if defined(FLEET_APEX_ANDROID_THERMAL)
    // The symbols exist from API 30. The device may still run an older
    // release, so the runtime level is checked before the first call.
    return android_get_device_api_level() >= 30;
#else
    return false;
#endif
}

bool PlatformThermalSource::read(ThermalReading& out) {
#if defined(FLEET_APEX_ANDROID_THERMAL)
    if (android_get_device_api_level() < 30) return false;

    AThermalManager* manager = AThermal_acquireManager();
    if (manager == nullptr) return false;

    const AThermalStatus status = AThermal_getCurrentThermalStatus(manager);
    AThermal_releaseManager(manager);

    // An error status is not a healthy device: report no reading at all.
    if (status == ATHERMAL_STATUS_ERROR) return false;

    out.state = thermalStateFromAndroidStatus(static_cast<int>(status));
    // The platform reports a status, not a temperature.
    out.hasTemperature = false;
    out.celsius = 0.0;
    out.source = "android.thermal_status";
    return true;
#else
    // Windows, macOS and everything else: no dependable, non-invasive source
    // is wired into this build, so no reading exists.
    (void)out;
    return false;
#endif
}

} // namespace fleetapex
