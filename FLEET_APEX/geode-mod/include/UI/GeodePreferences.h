/**
 * FLEET APEX v0.4 - Geode-backed preference persistence
 *
 * Thin adapter over Geode's saved values. All the rules (defaults, clamping,
 * which keys exist) live in UIPreferences, which is unit-tested; this file only
 * moves strings in and out of Geode's storage.
 */

#ifndef FLEET_APEX_UI_GEODE_PREFERENCES_H
#define FLEET_APEX_UI_GEODE_PREFERENCES_H

#include "UI/UIInteraction.h"
#include "UI/UIPreferences.h"

namespace fleetapex {
namespace ui {

/// Load the player's saved presentation preferences into the process-wide
/// current() value. `defaultHudVisible` is the project's existing configuration
/// default, used only when nothing has ever been saved.
void loadPreferencesFromMod(bool defaultHudVisible);

/// Persist preferences, then make them current. Sanitises first.
void persistPreferences(const Preferences& prefs);

/// Position of the pause-menu APEX entry for the current window. Returns the
/// shipped top-right placement when nothing has been saved, and always a
/// position that is inside the window and clear of the pause menu's controls.
Point loadApexButtonCentre(float windowWidth, float windowHeight, Size button);

/// Persist the APEX entry centre as a fraction of the window, so it survives a
/// restart and follows a different resolution or aspect ratio.
void persistApexButtonCentre(const Point& centre, float windowWidth, float windowHeight);

/// Load the player's saved particle-budget enable/cap from Geode saved values.
/// Returns the defaults (disabled, 1500) when nothing has been saved.
void loadParticleBudgetFromMod(bool& enabled, size_t& cap);

/// Persist the player's particle-budget enable/cap to Geode saved values.
void persistParticleBudgetToMod(bool enabled, size_t cap);

} // namespace ui
} // namespace fleetapex

#endif // FLEET_APEX_UI_GEODE_PREFERENCES_H
