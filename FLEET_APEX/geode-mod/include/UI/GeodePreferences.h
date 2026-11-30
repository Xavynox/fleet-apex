/**
 * FLEET APEX v0.4 - Geode-backed preference persistence
 *
 * Thin adapter over Geode's saved values. All the rules (defaults, clamping,
 * which keys exist) live in UIPreferences, which is unit-tested; this file only
 * moves strings in and out of Geode's storage.
 */

#ifndef FLEET_APEX_UI_GEODE_PREFERENCES_H
#define FLEET_APEX_UI_GEODE_PREFERENCES_H

#include "UI/UIPreferences.h"

namespace fleetapex {
namespace ui {

/// Load the player's saved presentation preferences into the process-wide
/// current() value. `defaultHudVisible` is the project's existing configuration
/// default, used only when nothing has ever been saved.
void loadPreferencesFromMod(bool defaultHudVisible);

/// Persist preferences, then make them current. Sanitises first.
void persistPreferences(const Preferences& prefs);

} // namespace ui
} // namespace fleetapex

#endif // FLEET_APEX_UI_GEODE_PREFERENCES_H
