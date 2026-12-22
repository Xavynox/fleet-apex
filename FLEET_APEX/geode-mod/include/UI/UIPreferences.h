/**
 * FLEET APEX v0.4 - Presentation preferences
 *
 * Player-controlled presentation settings only. Nothing here affects the engine:
 * these flags change what the interface *shows*, never what is measured or
 * applied. Optimisation configuration is deliberately absent, because no
 * optimisation is implemented.
 *
 * The module is free of Geode so persistence rules can be tested with a real
 * store implementation on the desktop. The Geode-backed store lives in
 * src/UI/GeodePreferenceStore.cpp and is a thin adapter over Mod saved values.
 */

#ifndef FLEET_APEX_UI_PREFERENCES_H
#define FLEET_APEX_UI_PREFERENCES_H

#include <string>

namespace fleetapex {
namespace ui {

/// Where the compact HUD sits. Four corners only, so every placement is
/// comfortably reachable and cannot end up partly off-screen.
enum class HudAnchor : int {
    BottomLeft = 0,
    BottomRight = 1,
    TopLeft = 2,
    TopRight = 3
};

struct Preferences {
    /// Compact overlay visibility. The initial value comes from the existing
    /// FleetCore configuration default when no saved preference exists.
    bool hudVisible = false;
    HudAnchor hudAnchor = HudAnchor::BottomLeft;
    bool showGraph = true;
    bool showLevelDetails = true;
    bool showEngineStatus = true;
    /// Dashboard/HUD refresh rate in Hz. Restricted to kRefreshOptions.
    int refreshHz = 4;
};

/// Every stored refresh rate must be one of these; anything else is clamped to
/// the nearest allowed value so a corrupt save cannot cause per-frame redraws.
constexpr int kRefreshOptions[] = {2, 4, 8};
constexpr int kRefreshOptionCount = 3;
constexpr int kMinRefreshHz = 2;
constexpr int kMaxRefreshHz = 8;

/// Saved-value keys. Stable, because they are persisted on players' devices.
constexpr char kKeyHudVisible[] = "fleet-apex.hud.visible";
constexpr char kKeyHudAnchor[] = "fleet-apex.hud.anchor";
constexpr char kKeyGraphVisible[] = "fleet-apex.ui.graph";
constexpr char kKeyLevelDetails[] = "fleet-apex.ui.levelDetails";
constexpr char kKeyEngineStatus[] = "fleet-apex.ui.engineStatus";
constexpr char kKeyRefreshHz[] = "fleet-apex.ui.refreshHz";

/// Particle-budget persistence keys. These live outside `Preferences` because
/// particle budget is an optimisation setting, not a presentation setting.
constexpr char kKeyParticleBudgetEnabled[] = "fleet-apex.particleBudget.enabled";
constexpr char kKeyParticleBudgetCap[] = "fleet-apex.particleBudget.cap";

/// Default particle-budget cap. Matches FleetCore::Config::particleBudget.
constexpr size_t kDefaultParticleBudgetCap = 1500;
constexpr size_t kMinParticleBudgetCap = 100;
constexpr size_t kMaxParticleBudgetCap = 10000;

/// Particle-budget persistence (engine settings, not presentation).
class PreferenceStore;
bool loadParticleBudget(PreferenceStore& store, bool& enabled, size_t& cap);
void saveParticleBudget(PreferenceStore& store, bool enabled, size_t cap);

/// Minimal persistence backend. Implemented by Geode saved values in the mod,
/// and by an in-memory map in tests - both exercise the same production rules.
class PreferenceStore {
public:
    virtual ~PreferenceStore() = default;
    virtual bool getBool(const std::string& key, bool fallback) = 0;
    virtual void setBool(const std::string& key, bool value) = 0;
    virtual int getInt(const std::string& key, int fallback) = 0;
    virtual void setInt(const std::string& key, int value) = 0;
};

/// Clamp every field into its supported range.
Preferences sanitise(const Preferences& prefs);

/// Read preferences. `defaultHudVisible` is used only when no value was saved,
/// so the project's existing configuration default is preserved exactly.
Preferences loadPreferences(PreferenceStore& store, bool defaultHudVisible);

/// Write preferences after sanitising them.
void savePreferences(PreferenceStore& store, const Preferences& prefs);

/// Cycle helpers for the two cyclical controls.
HudAnchor nextAnchor(HudAnchor anchor);
int nextRefreshRate(int currentHz);

/// Human-readable anchor/refresh labels for the controls.
const char* anchorName(HudAnchor anchor);
std::string refreshName(int hz);

/// Process-wide preferences. Presentation only; the engine never reads these.
Preferences& current();
void setCurrent(const Preferences& prefs);

} // namespace ui
} // namespace fleetapex

#endif // FLEET_APEX_UI_PREFERENCES_H
