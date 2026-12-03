#include "IOSThermalBridge.h"

// This translation unit is added to APEX_CORE_SOURCES only when the Geode
// target platform is iOS (see CMakeLists.txt), so it never needs a platform
// header on Windows, macOS or Android. The guard is kept as a second line of
// defence: compiling it for another target would be a build error.
#if defined(FLEET_APEX_IOS)

#import <Foundation/Foundation.h>

#include <atomic>
#include <mutex>

namespace fleetapex {
namespace ios_thermal {

namespace {

/// Written by the notification block and read by currentStatus(). Only an
/// integer crosses the thread boundary, and the load and store are relaxed
/// because a thermal condition has no ordering dependency.
std::atomic<int> g_notificationStatus{-1};

/// The observer token. The mutex guards registration and removal; neither
/// path runs per frame, so it never touches the render thread's hot path.
std::mutex g_tokenMutex;
id g_token = nil;
std::atomic<bool> g_observerInstalled{false};

/// Reads the property directly, with no observer involved. Returns -1 when
/// the value is not one of the four documented states.
int directStatus() {
    NSProcessInfo* info = [NSProcessInfo processInfo];
    if (info == nil) return -1;

    const NSProcessInfoThermalState state = info.thermalState;
    const int value = static_cast<int>(state);
    if (value < static_cast<int>(NSProcessInfoThermalStateNominal) ||
        value > static_cast<int>(NSProcessInfoThermalStateCritical)) {
        // An unrecognised level is not a healthy device.
        return -1;
    }
    return value;
}

/// Removes the observer when the mod image goes away, so a registration can
/// never outlive the block it points into. A static destructor is the only
/// teardown hook Geode 5.11.1 offers for a mod (Mod has no unload callback).
struct ObserverOwner {
    ~ObserverOwner() { endObserving(); }
};

ObserverOwner& owner() {
    static ObserverOwner instance;
    return instance;
}

} // namespace

bool available() {
    // NSProcessInfo.thermalState exists from iOS 11 while the mod deploys to
    // iOS 14, so asking the runtime is the only capability check needed.
    return directStatus() >= 0;
}

int currentStatus() {
    const int cached = g_notificationStatus.load(std::memory_order_relaxed);
    if (cached >= 0) return cached;
    return directStatus();
}

bool beginObserving() {
    // Create the owner before the first registration so its destructor is
    // guaranteed to run after the observer exists.
    (void)owner();

    if (g_observerInstalled.load(std::memory_order_acquire)) return true;

    std::lock_guard<std::mutex> lock(g_tokenMutex);
    if (g_observerInstalled.load(std::memory_order_relaxed)) return true;

    NSNotificationCenter* center = [NSNotificationCenter defaultCenter];
    if (center == nil) return false;

    // The block writes one integer into static storage: it captures nothing,
    // allocates nothing and never touches the game or the UI. A registration
    // failure only leaves the direct property read in charge.
    id token = [center
        addObserverForName:NSProcessInfoThermalStateDidChangeNotification
                    object:nil
                     queue:nil
                usingBlock:^(NSNotification* note) {
                    (void)note;
                    const int value = static_cast<int>([NSProcessInfo processInfo].thermalState);
                    if (value >= static_cast<int>(NSProcessInfoThermalStateNominal) &&
                        value <= static_cast<int>(NSProcessInfoThermalStateCritical)) {
                        g_notificationStatus.store(value, std::memory_order_relaxed);
                    }
                }];
    if (token == nil) return false;

    g_token = token;
    g_observerInstalled.store(true, std::memory_order_release);
    return true;
}

void endObserving() {
    if (!g_observerInstalled.exchange(false, std::memory_order_acq_rel)) {
        g_notificationStatus.store(-1, std::memory_order_relaxed);
        return;
    }

    std::lock_guard<std::mutex> lock(g_tokenMutex);
    if (g_token != nil) {
        [[NSNotificationCenter defaultCenter] removeObserver:g_token];
        g_token = nil;
    }
    g_notificationStatus.store(-1, std::memory_order_relaxed);
}

} // namespace ios_thermal
} // namespace fleetapex

#endif // FLEET_APEX_IOS
