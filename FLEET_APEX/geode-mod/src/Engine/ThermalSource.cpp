#include "ThermalSource.h"

// iOS reads NSProcessInfo.thermalState through the Objective-C++ bridge in
// IOSThermalBridge.mm, which only exists in an iOS build. It is public
// Foundation API, reports a condition (never a temperature), and keeps its
// cached value current with a change notification between bounded polls.
#if defined(FLEET_APEX_IOS)
#include "IOSThermalBridge.h"
#endif

// The Android thermal API (android/thermal.h) exists from API level 30, but the
// mod is built with a lower minimum SDK, so calling it directly would break
// older targets. The three documented NDK entry points are therefore resolved
// at runtime from libandroid.so: on an API 30+ device the condition is real, and
// on an older device the resolution fails and the source reports unsupported.
// No vendor API, root access, shell command or system file is involved.
#if defined(__ANDROID__)
#include <dlfcn.h>
#include <android/api-level.h>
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

ThermalState thermalStateFromAppleStatus(int status) {
    // NSProcessInfoThermalState (iOS and macOS): 0 nominal, 1 fair,
    // 2 serious, 3 critical.
    switch (status) {
        case 0: return ThermalState::Nominal;
        case 1: return ThermalState::Fair;
        case 2: return ThermalState::Severe;
        case 3: return ThermalState::Critical;
        default: return ThermalState::Unknown;
    }
}

namespace {

#if defined(FLEET_APEX_ANDROID_THERMAL)

typedef void* (*AcquireFn)();
typedef int (*StatusFn)(void*);
typedef void (*ReleaseFn)(void*);

/// Resolved once per process. `attempted` guarantees a failed resolution is
/// not retried on every poll.
struct AndroidThermalApi {
    void* handle = nullptr;
    AcquireFn acquire = nullptr;
    StatusFn currentStatus = nullptr;
    ReleaseFn release = nullptr;
    bool attempted = false;
    bool resolved = false;
};

AndroidThermalApi& androidThermalApi() {
    static AndroidThermalApi api;
    return api;
}

/// Resolve the documented NDK thermal entry points at runtime.
bool resolveAndroidThermal() {
    AndroidThermalApi& api = androidThermalApi();
    if (api.attempted) return api.resolved;
    api.attempted = true;

    // A device older than API 30 simply has no such symbols. The device level
    // is checked first so the common case does not even open the library.
    if (android_get_device_api_level() < 30) return false;

    api.handle = dlopen("libandroid.so", RTLD_NOW | RTLD_LOCAL);
    if (api.handle == nullptr) return false;

    api.acquire = reinterpret_cast<AcquireFn>(dlsym(api.handle, "AThermal_acquireManager"));
    api.currentStatus =
        reinterpret_cast<StatusFn>(dlsym(api.handle, "AThermal_getCurrentThermalStatus"));
    api.release =
        reinterpret_cast<ReleaseFn>(dlsym(api.handle, "AThermal_releaseManager"));

    api.resolved = api.acquire != nullptr && api.currentStatus != nullptr &&
                   api.release != nullptr;
    return api.resolved;
}

#endif // FLEET_APEX_ANDROID_THERMAL

} // namespace

PlatformThermalSource::~PlatformThermalSource() {
#if defined(FLEET_APEX_IOS)
    // Removes the change-notification observer, if one was registered, so a
    // mod unload cannot leave a block pointing into an unloaded image.
    ios_thermal::endObserving();
#endif
}

bool PlatformThermalSource::supported() const {
#if defined(FLEET_APEX_IOS)
    // A capability check of the platform: Foundation answers, or it does not.
    return ios_thermal::available();
#elif defined(FLEET_APEX_ANDROID_THERMAL)
    return resolveAndroidThermal();
#else
    return false;
#endif
}

bool PlatformThermalSource::read(ThermalReading& out) {
#if defined(FLEET_APEX_IOS)
    // Register for change notifications once, then read. The registration
    // only caches the newest condition, and a failure leaves the direct
    // property read in charge, so a reading never depends on the observer.
    (void)ios_thermal::beginObserving();

    const int status = ios_thermal::currentStatus();
    if (status < 0) return false;

    out.state = thermalStateFromAppleStatus(status);
    // Foundation reports a condition, not a temperature.
    out.hasTemperature = false;
    out.celsius = 0.0;
    out.source = "ios.nsprocessinfo_thermal_state";
    return true;
#elif defined(FLEET_APEX_ANDROID_THERMAL)
    if (!resolveAndroidThermal()) return false;

    const AndroidThermalApi& api = androidThermalApi();
    void* manager = api.acquire();
    if (manager == nullptr) return false;

    const int status = api.currentStatus(manager);
    api.release(manager);

    // ATHERMAL_STATUS_ERROR is -1: an error is not a healthy device, so no
    // reading is reported at all.
    if (status < 0) return false;

    out.state = thermalStateFromAndroidStatus(status);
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
