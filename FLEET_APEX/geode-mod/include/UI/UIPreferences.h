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
#include "OperatingMode.h"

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

/// The build version the preset identity follows. CMake supplies it (see
/// CMakeLists.txt); the fallback keeps a host-only test build compiling with
/// the same value. No preset may hardcode an older release again.
#ifndef FLEET_APEX_VERSION
#define FLEET_APEX_VERSION "0.7.10"
#endif

/// One diagnostics run identity: what the capture is labelled and under which
/// configuration it was taken. The pair travels verbatim into the recorder's
/// configuration, and therefore into its JSON/summary export.
struct BenchmarkPreset {
    const char* label;
    const char* conditions;
};

/// The configurations the device campaign compares, plus an idle baseline.
/// Index 2 is THIS build and is the honest default for a capture started from
/// this build: its label is built from FLEET_APEX_VERSION, so a release cannot
/// ship a preset naming a previous version.
///
/// Index 0 is deliberately NOT called a mod-off baseline. A capture started
/// here always runs with FLEET APEX active, so it cannot measure the game
/// without the mod; a true no-mod run needs the mod disabled or an external
/// measurement, and the label says so.
constexpr BenchmarkPreset kBenchmarkPresets[] = {
    {"NO MOD (EXTERNAL)",
     "Geometry Dash 2.2081 with FLEET APEX disabled - external run only"},
    {"APEX BETA 2", "FLEET APEX Beta 2 enabled, same level and settings"},
    {"APEX V" FLEET_APEX_VERSION,
     "FLEET APEX v" FLEET_APEX_VERSION " enabled, same level and settings"},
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
    /// Default lowered to 2 Hz by the v0.7.6 hotfix: on the Galaxy M12 an 8 Hz
    /// dashboard cost a full model build + signature + row rewrite eight times
    /// a second on the render thread for no additional information.
    int refreshHz = 2;

    /// The selected workload mode. Lightweight on a fresh install and after any
    /// corrupt save; Diagnostic and Experimental exist only because the player
    /// selected them, and that selection is what is persisted.
    OperatingMode operatingMode = kDefaultOperatingMode;

    /// The player's EXPLICIT consent to the particle allocation budget.
    /// Never granted by a profile, never on a fresh install.
    bool particleBudgetEnabled = false;
    /// Player-selectable cap. Validated against the engine's bounded range;
    /// an invalid or zero value falls back to the default.
    int particleBudgetCap = static_cast<int>(kDefaultParticleBudget);

    /// The player's EXPLICIT consent to the CPU sprite draw fast-path. It is
    /// stored separately from the operating mode, so leaving Experimental and
    /// returning does not silently re-arm it: the mode gate is re-checked and
    /// the player grants consent again. Never enabled by a profile.
    bool spriteFastPathEnabled = false;

    /// FLEET APEX's OWN diagnostics workload (analysis cadence and slice size).
    /// This never reduces Geometry Dash's work; it only reduces the mod's. On
    /// by default, because the mod should not cost more than it has to.
    bool diagnosticsWorkloadReduction = true;

    /// Diagnostics-only benchmark capture preset (see kBenchmarkPresets). It
    /// supplies the recorder's run label AND its conditions string. A phone has
    /// no keyboard, so this is a documented preset rather than free text; it
    /// never enables capture on its own.
    int benchmarkPreset = kDefaultBenchmarkPreset;

    /// The frame-rate target a benchmark capture is measured against. The
    /// dashboard reads the engine's actual configured target when the platform
    /// reports one and otherwise uses this explicit selection. It is never
    /// silently assumed to be 60: the value travels into the capture config.
    int targetFps = 60;

    /// v0.8 preference schema version 2 fields.
    /// The last dashboard section selected (0..5, Overview first). Navigation
    /// state only; it never affects gameplay.
    int dashboardSection = 0;
    /// Advanced diagnostics are opt-in and off by default. Turning this on
    /// reveals extra detail; it never grants consent or changes a preset.
    bool advancedDiagnostics = false;
};

/// Every stored refresh rate must be one of these; anything else is clamped to
/// the nearest allowed value so a corrupt save cannot cause per-frame redraws.
///
/// 8 Hz was removed in the v0.7.6 hotfix. It gave no additional information on
/// the Galaxy M12 (the underlying measurement window updates far more slowly)
/// while tripling main-thread dashboard work, and the recording showed the
/// panel rebuilding at that rate. A faster option returns only with a device
/// measurement that shows a practical benefit and acceptable overhead.
constexpr int kRefreshOptions[] = {2, 4};
constexpr int kRefreshOptionCount = 2;
constexpr int kMinRefreshHz = 2;
constexpr int kMaxRefreshHz = 4;

/// Frame-rate targets a capture may be measured against. The recorder computes
/// frame-budget-relative statistics only from an explicit, non-zero target.
constexpr int kTargetFpsOptions[] = {30, 60, 90, 120};
constexpr int kTargetFpsOptionCount = 4;
constexpr int kMinTargetFps = 30;
constexpr int kMaxTargetFps = 120;

/// Preference schema version. Version 1 is the original unversioned key set.
/// Version 2 adds the dashboard section and the advanced diagnostics toggle.
constexpr int kPreferenceSchemaVersion = 2;
constexpr int kPreferenceLegacyUnversionedVersion = 1;
constexpr int kPreferenceDashboardSectionCount = 6;

/// Saved-value keys. Stable, because they are persisted on players' devices.
constexpr char kKeySchemaVersion[] = "fleet-apex.schema.version";
constexpr char kKeySchemaBackup[] = "fleet-apex.schema.backup";
constexpr char kKeyDashboardSection[] = "fleet-apex.ui.section";
constexpr char kKeyAdvancedDiagnostics[] = "fleet-apex.ui.advancedDiagnostics";
constexpr char kKeyHudVisible[] = "fleet-apex.hud.visible";
constexpr char kKeyHudAnchor[] = "fleet-apex.hud.anchor";
constexpr char kKeyGraphVisible[] = "fleet-apex.ui.graph";
constexpr char kKeyLevelDetails[] = "fleet-apex.ui.levelDetails";
constexpr char kKeyEngineStatus[] = "fleet-apex.ui.engineStatus";
constexpr char kKeyRefreshHz[] = "fleet-apex.ui.refreshHz";
constexpr char kKeyParticleBudgetEnabled[] = "fleet-apex.ui.particleBudgetEnabled";
constexpr char kKeyParticleBudgetCap[] = "fleet-apex.ui.particleBudgetCap";
constexpr char kKeyBenchmarkPreset[] = "fleet-apex.benchmark.preset";
constexpr char kKeyTargetFps[] = "fleet-apex.benchmark.targetFps";
constexpr char kKeyOperatingMode[] = "fleet-apex.mode";
constexpr char kKeySpriteFastPath[] = "fleet-apex.opt.spriteFastPath";
constexpr char kKeyDiagnosticsWorkload[] = "fleet-apex.opt.diagnosticsWorkload";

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

/// What the schema migration did during a load. Shown in logs and tests so an
/// upgrade, a legacy save and a future save are never confused.
struct PreferenceMigration {
    /// Stored schema version before migration; 0 means no version was saved.
    int fromVersion = 0;
    int toVersion = kPreferenceSchemaVersion;
    bool migrated = false;
    /// True when the stored version is newer than this build understands.
    bool futureVersion = false;
    /// True when the stored version was negative or otherwise invalid.
    bool corruptVersion = false;
    /// The backed-up version value, or 0 when no backup was written.
    int backedUpVersion = 0;
};

/// Result of a save attempt. A refused save never changes stored values.
struct PreferenceSaveResult {
    bool ok = true;
    std::string reason;
};

/// Clamp every field into its supported range.
Preferences sanitise(const Preferences& prefs);

/// Fresh-install defaults: Lightweight mode, every experimental feature off,
/// no renderer or diagnostic consent. `hudVisible` comes from the existing
/// project configuration default.
Preferences defaultPreferences(bool defaultHudVisible);

/// Run the versioned schema migration. Unversioned saves are treated as
/// version 1 and upgraded step by step. A future or invalid version is backed
/// up and never overwritten; the caller then loads safe defaults.
PreferenceMigration migratePreferenceSchema(PreferenceStore& store);

/// Read preferences. `defaultHudVisible` is used only when no value was saved,
/// so the project's existing configuration default is preserved exactly.
Preferences loadPreferences(PreferenceStore& store, bool defaultHudVisible);

/// Same as loadPreferences, and reports what the migration did.
Preferences loadPreferencesWithMigration(PreferenceStore& store, bool defaultHudVisible,
                                         PreferenceMigration* migration);

/// Write preferences after sanitising them, stamped with the current schema
/// version. A save from a future schema is refused so newer data is never
/// overwritten; the reason says why.
///
/// `particleBudgetExecutable` says whether this build has a verified particle
/// creation hook. When it is false the saved consent is forced to false, so an
/// Android install can never persist an opt-in that no code can execute. The
/// default keeps the existing call sites (and host tests) unchanged.
PreferenceSaveResult savePreferences(PreferenceStore& store, const Preferences& prefs,
                                     bool particleBudgetExecutable = true);

/// Cycle helpers for the cyclical controls.
HudAnchor nextAnchor(HudAnchor anchor);
int nextRefreshRate(int currentHz);
/// Next bounded particle cap. An invalid current value maps to the default.
int nextParticleBudgetCap(int currentCap);

/// Next benchmark capture preset. An invalid current index maps to the default.
int nextBenchmarkPreset(int currentIndex);
/// Next explicit frame-rate target. An invalid value maps to 60.
int nextTargetFps(int currentFps);
/// Next operating mode in the Lightweight -> Diagnostic -> Experimental cycle.
/// An unknown value starts the cycle at Lightweight.
OperatingMode nextMode(OperatingMode current);
/// Display label and one-line disclosure for the mode control.
const char* modeName(OperatingMode mode);
const char* modeDescription(OperatingMode mode);
/// Formatted target label ("60 FPS").
std::string targetFpsName(int fps);
/// Snap a requested target into the supported option set.
int sanitiseTargetFps(int fps);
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
