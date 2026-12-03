/**
 * FLEET APEX v0.6 - IOSThermalBridge
 *
 * The iOS implementation of the thermal seam. It is declared as plain C++ so
 * that every other translation unit stays free of Objective-C, and it is
 * implemented in Objective-C++ (src/Engine/IOSThermalBridge.mm), which is
 * compiled only when the Geode target platform is iOS.
 *
 * ---------------------------------------------------------------------------
 * API (public Foundation, no private API)
 * ---------------------------------------------------------------------------
 *   NSProcessInfo.thermalState
 *     https://developer.apple.com/documentation/foundation/processinfo/thermalstate-swift.enum
 *     Nominal (0), Fair (1), Serious (2), Critical (3).
 *
 *   It is a CONDITION, not a temperature: no Celsius value is produced here
 *   and the caller never reports one. There is no root access, no vendor SDK,
 *   no shell command and no undocumented symbol.
 *
 *   NSProcessInfoThermalStateDidChangeNotification keeps the cached value
 *   current between the bounded polls of ThermalProbe. A read is O(1),
 *   non-blocking and allocation-free, so the render thread never waits on a
 *   platform call.
 *
 * ---------------------------------------------------------------------------
 * LIFETIME
 * ---------------------------------------------------------------------------
 *   beginObserving() registers at most one observer and endObserving()
 *   removes it; both are idempotent and fail open. The owner object removes
 *   the observer from its destructor too, so a mod unload cannot leave a
 *   block pointing into an unloaded image.
 */

#ifndef FLEET_APEX_IOS_THERMAL_BRIDGE_H
#define FLEET_APEX_IOS_THERMAL_BRIDGE_H

namespace fleetapex {
namespace ios_thermal {

/// True when this build has the bridge and NSProcessInfo answered right now.
/// This is a capability check of the platform, never of the mod.
bool available();

/// The current NSProcessInfo thermal state (0..3), or -1 when unavailable.
/// Fails closed: a missing answer is -1, never a healthy 0.
int currentStatus();

/// Start receiving NSProcessInfoThermalStateDidChangeNotification updates.
/// Idempotent, non-blocking and fail-open: a registration error leaves the
/// direct property read in charge and returns false.
bool beginObserving();

/// Stop receiving notifications and forget the cached value. Idempotent and
/// safe to call when nothing was registered.
void endObserving();

} // namespace ios_thermal
} // namespace fleetapex

#endif // FLEET_APEX_IOS_THERMAL_BRIDGE_H
