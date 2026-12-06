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

#include "ParticleBudget.h"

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

/// One diagnostics run identity: what the capture is labelled and under which
/// configuration it was taken. The pair travels verbatim into the recorder's
/// configuration, and therefore into its JSON/summary export.
struct BenchmarkPreset {
    const char* label;
    const char* conditions;
};

/// The three configurations the v0.7.6 device campaign compares, plus an idle
/// baseline. Index 2 is the current build, which is the honest default for a
/// capture a developer starts from this build.
constexpr BenchmarkPreset kBenchmarkPresets[] = {
    {"GD ONLY", "Geometry Dash 2.2081 with FLEET APEX inactive"},
    {"APEX BETA2", "FLEET APEX Beta 2 enabled, same level and settings"},
    {"APEX V0.7.6", "FLEET APEX v0.7.6 enabled, same level and settings"},
    {"IDLE MENU", "main menu idle, no gameplay"},
};
constexpr int kBenchmarkPresetCount = 4;
constexpr int kDefaultBenchmarkPreset = 2;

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

    /// The player's EXPLICIT consent to the particle allocation budget.
    /// Never granted by a profile, never on a fresh install.
    bool particleBudgetEnabled = false;
    /// Player-selectable cap. Validated against the engine's bounded range;
    /// an invalid or zero value falls back to the default.
    int particleBudgetCap = static_cast<int>(kDefaultParticleBudget);

    /// Diagnostics-only benchmark capture preset (see kBenchmarkPresets). It
    /// supplies the recorder's run label AND its conditions string. A phone has
    /// no keyboard, so this is a documented preset rather than free text; it
    /// never enables capture on its own.
    int benchmarkPreset = kDefaultBenchmarkPreset;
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
constexpr char kKeyParticleBudgetEnabled[] = "fleet-apex.ui.particleBudgetEnabled";
constexpr char kKeyParticleBudgetCap[] = "fleet-apex.ui.particleBudgetCap";
constexpr char kKeyBenchmarkPreset[] = "fleet-apex.benchmark.preset";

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

/// Cycle helpers for the cyclical controls.
HudAnchor nextAnchor(HudAnchor anchor);
int nextRefreshRate(int currentHz);
/// Next bounded particle cap. An invalid current value maps to the default.
int nextParticleBudgetCap(int currentCap);

/// Next benchmark capture preset. An invalid current index maps to the default.
int nextBenchmarkPreset(int currentIndex);
/// Label / conditions of a preset, or the default preset's when out of range.
const char* benchmarkPresetLabel(int index);
const char* benchmarkPresetConditions(int index);

/// Human-readable anchor/refresh labels for the controls.
const char* anchorName(HudAnchor anchor);
std::string refreshName(int hz);
/// Formatted cap label ("1500 PARTICLES").
std::string particleCapName(int cap);

/// Process-wide preferences. Presentation only; the engine never reads these.
Preferences& current();
void setCurrent(const Preferences& prefs);

} // namespace ui
} // namespace fleetapex

#endif // FLEET_APEX_UI_PREFERENCES_H
