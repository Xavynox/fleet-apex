/**
 * FLEET APEX v0.8 - Preference schema tests
 *
 * Exercises the REAL UIPreferences rules: schema version, step migration from
 * the legacy unversioned key set (version 1), per-key corruption fallback, the
 * future-version backup guard, round-trip persistence and restore defaults.
 *
 * What this proves: host preference behaviour over an in-memory store.
 * What this does NOT prove: Geode saved-value I/O or a device restart.
 */

#include "UI/UIPreferences.h"

#include <cstdio>
#include <map>
#include <string>

using namespace fleetapex;
using namespace fleetapex::ui;

namespace {

int g_checks = 0;
int g_failures = 0;
const char* g_currentTest = "";

void fail(const char* file, int line, const std::string& message) {
    ++g_failures;
    std::printf("  FAIL %s:%d [%s] %s\n", file, line, g_currentTest, message.c_str());
}

#define CHECK(cond)                                                          \
    do {                                                                     \
        ++g_checks;                                                          \
        if (!(cond)) fail(__FILE__, __LINE__, "expected: " #cond);           \
    } while (0)

#define REQUIRE(cond)                                                        \
    do {                                                                     \
        ++g_checks;                                                          \
        if (!(cond)) {                                                       \
            fail(__FILE__, __LINE__, "required: " #cond);                    \
            return;                                                          \
        }                                                                    \
    } while (0)

#define CHECK_EQ_INT(actual, expected)                                       \
    do {                                                                     \
        ++g_checks;                                                          \
        const long long a_ = static_cast<long long>(actual);                 \
        const long long e_ = static_cast<long long>(expected);               \
        if (a_ != e_) {                                                      \
            char msg_[128];                                                  \
            std::snprintf(msg_, sizeof(msg_), "expected %lld, got %lld",     \
                          e_, a_);                                           \
            fail(__FILE__, __LINE__, msg_);                                  \
        }                                                                    \
    } while (0)

#define CHECK_EQ_STR(actual, expected)                                       \
    do {                                                                     \
        ++g_checks;                                                          \
        const std::string a_ = (actual);                                     \
        const std::string e_ = (expected);                                   \
        if (a_ != e_) {                                                      \
            fail(__FILE__, __LINE__, "expected '" + e_ + "', got '" + a_ + "'"); \
        }                                                                    \
    } while (0)

/// In-memory store with the same integer parsing fallback as the Geode adapter.
class MemoryStore final : public PreferenceStore {
public:
    std::map<std::string, std::string> values;

    bool getBool(const std::string& key, bool fallback) override {
        const auto it = values.find(key);
        if (it == values.end()) return fallback;
        return it->second == "1" || it->second == "true";
    }
    void setBool(const std::string& key, bool value) override {
        values[key] = value ? "1" : "0";
    }
    int getInt(const std::string& key, int fallback) override {
        const auto it = values.find(key);
        if (it == values.end()) return fallback;
        try {
            return std::stoi(it->second);
        } catch (...) {
            return fallback;
        }
    }
    void setInt(const std::string& key, int value) override {
        values[key] = std::to_string(value);
    }
    bool has(const std::string& key) const { return values.count(key) != 0; }
    std::string raw(const std::string& key) const {
        const auto it = values.find(key);
        return it == values.end() ? std::string() : it->second;
    }
    void put(const std::string& key, const std::string& value) {
        values[key] = value;
    }
};

void test_freshInstallDefaults() {
    g_currentTest = "fresh install defaults";
    MemoryStore store;
    PreferenceMigration migration;
    const Preferences prefs = loadPreferencesWithMigration(store, false, &migration);

    // Schema version 2 is stamped on first load.
    CHECK_EQ_INT(migration.fromVersion, 0);
    CHECK_EQ_INT(migration.toVersion, kPreferenceSchemaVersion);
    CHECK(migration.migrated);
    CHECK(!migration.futureVersion);
    CHECK(!migration.corruptVersion);
    CHECK_EQ_INT(store.getInt(kKeySchemaVersion, -1), kPreferenceSchemaVersion);

    // Lightweight mode, no experimental consent, no diagnostic consent.
    CHECK(prefs.operatingMode == kDefaultOperatingMode);
    CHECK(!prefs.particleBudgetEnabled);
    CHECK(!prefs.spriteFastPathEnabled);
    CHECK(!prefs.hudVisible);
    CHECK(!prefs.advancedDiagnostics);
    CHECK_EQ_INT(prefs.dashboardSection, 0);
    CHECK_EQ_INT(prefs.refreshHz, 2);
    CHECK(prefs.diagnosticsWorkloadReduction);

    // The project's HUD default is used only when no HUD value was saved.
    MemoryStore hudStore;
    CHECK(loadPreferences(hudStore, true).hudVisible);
}

void test_legacyV1Migration() {
    g_currentTest = "legacy v1 migration";
    MemoryStore store;
    // The exact v1 unversioned key set: no schema version, no v2 keys.
    store.setBool(kKeyHudVisible, true);
    store.setInt(kKeyHudAnchor, 2);
    store.setBool(kKeyGraphVisible, false);
    store.setBool(kKeyLevelDetails, false);
    store.setBool(kKeyEngineStatus, false);
    store.setInt(kKeyRefreshHz, 4);
    store.setBool(kKeyParticleBudgetEnabled, false);
    store.setInt(kKeyParticleBudgetCap, 2000);
    store.setInt(kKeyBenchmarkPreset, 1);
    store.setInt(kKeyTargetFps, 90);
    store.setInt(kKeyOperatingMode, static_cast<int>(OperatingMode::Diagnostic));
    store.setBool(kKeySpriteFastPath, false);
    store.setBool(kKeyDiagnosticsWorkload, false);

    PreferenceMigration migration;
    const Preferences prefs = loadPreferencesWithMigration(store, false, &migration);
    CHECK_EQ_INT(migration.fromVersion, 0);
    CHECK(migration.migrated);
    CHECK(!migration.futureVersion);
    CHECK_EQ_INT(store.getInt(kKeySchemaVersion, -1), kPreferenceSchemaVersion);

    // Every v1 value survives the migration.
    CHECK(prefs.hudVisible);
    CHECK(prefs.hudAnchor == HudAnchor::TopLeft);
    CHECK(!prefs.showGraph);
    CHECK(!prefs.showLevelDetails);
    CHECK(!prefs.showEngineStatus);
    CHECK_EQ_INT(prefs.refreshHz, 4);
    CHECK(!prefs.particleBudgetEnabled);
    CHECK_EQ_INT(prefs.particleBudgetCap, 2000);
    CHECK_EQ_INT(prefs.benchmarkPreset, 1);
    CHECK_EQ_INT(prefs.targetFps, 90);
    CHECK(prefs.operatingMode == OperatingMode::Diagnostic);
    CHECK(!prefs.diagnosticsWorkloadReduction);

    // New v2 keys take their safe defaults.
    CHECK(!prefs.advancedDiagnostics);
    CHECK_EQ_INT(prefs.dashboardSection, 0);

    // A stored version 1 upgrades by the same step.
    MemoryStore explicitV1;
    explicitV1.setInt(kKeySchemaVersion, 1);
    explicitV1.setInt(kKeyRefreshHz, 4);
    PreferenceMigration v1migration;
    const Preferences v1 = loadPreferencesWithMigration(explicitV1, false, &v1migration);
    CHECK_EQ_INT(v1migration.fromVersion, 1);
    CHECK(v1migration.migrated);
    CHECK_EQ_INT(v1.refreshHz, 4);
    CHECK_EQ_INT(explicitV1.getInt(kKeySchemaVersion, -1), kPreferenceSchemaVersion);
}

void test_invalidValuePerKeyFallsBack() {
    g_currentTest = "invalid value per key";
    MemoryStore store;
    store.setInt(kKeySchemaVersion, kPreferenceSchemaVersion);
    // Valid keys stay.
    store.setBool(kKeyHudVisible, true);
    store.setInt(kKeyTargetFps, 90);
    store.setBool(kKeyGraphVisible, false);
    // Invalid values fall back to their own safe defaults.
    store.setInt(kKeyRefreshHz, 999);
    store.setInt(kKeyHudAnchor, 42);
    store.setInt(kKeyParticleBudgetCap, -5);
    store.setInt(kKeyOperatingMode, 99);
    store.setInt(kKeyBenchmarkPreset, 77);
    store.setInt(kKeyDashboardSection, 99);
    store.put(kKeyAdvancedDiagnostics, "not-a-bool");

    const Preferences prefs = loadPreferences(store, false);
    CHECK(prefs.hudVisible);
    CHECK_EQ_INT(prefs.targetFps, 90);
    CHECK(!prefs.showGraph);
    CHECK_EQ_INT(prefs.refreshHz, kMaxRefreshHz);
    CHECK(prefs.hudAnchor == HudAnchor::BottomLeft);
    CHECK_EQ_INT(prefs.particleBudgetCap, static_cast<int>(kDefaultParticleBudget));
    CHECK(prefs.operatingMode == kDefaultOperatingMode);
    CHECK_EQ_INT(prefs.benchmarkPreset, kDefaultBenchmarkPreset);
    CHECK_EQ_INT(prefs.dashboardSection, 0);

    // A corrupt mode in storage never opts the player into Experimental.
    MemoryStore corruptMode;
    corruptMode.setInt(kKeySchemaVersion, kPreferenceSchemaVersion);
    corruptMode.setInt(kKeyOperatingMode, 500);
    CHECK(loadPreferences(corruptMode, false).operatingMode == kDefaultOperatingMode);
}

void test_saveAndRestoreDefaults() {
    g_currentTest = "save and restore defaults";
    MemoryStore store;
    Preferences prefs;
    prefs.dashboardSection = 4;
    prefs.advancedDiagnostics = true;
    prefs.hudVisible = true;
    prefs.showGraph = false;
    prefs.refreshHz = 4;
    prefs.targetFps = 90;
    prefs.operatingMode = OperatingMode::Diagnostic;
    prefs.spriteFastPathEnabled = true;
    prefs.diagnosticsWorkloadReduction = false;

    const PreferenceSaveResult saved = savePreferences(store, prefs);
    CHECK(saved.ok);
    CHECK(saved.reason.empty());
    CHECK_EQ_INT(store.getInt(kKeySchemaVersion, -1), kPreferenceSchemaVersion);

    const Preferences loaded = loadPreferences(store, false);
    CHECK_EQ_INT(loaded.dashboardSection, 4);
    CHECK(loaded.advancedDiagnostics);
    CHECK(loaded.hudVisible);
    CHECK(!loaded.showGraph);
    CHECK_EQ_INT(loaded.refreshHz, 4);
    CHECK_EQ_INT(loaded.targetFps, 90);
    CHECK(loaded.operatingMode == OperatingMode::Diagnostic);
    CHECK(loaded.spriteFastPathEnabled);
    CHECK(!loaded.diagnosticsWorkloadReduction);

    // Restore defaults writes safe defaults over the stored values.
    const Preferences defaults = defaultPreferences(false);
    CHECK(!defaults.advancedDiagnostics);
    CHECK_EQ_INT(defaults.dashboardSection, 0);
    CHECK(defaults.operatingMode == kDefaultOperatingMode);
    CHECK(!defaults.particleBudgetEnabled);
    CHECK(!defaults.spriteFastPathEnabled);
    CHECK(savePreferences(store, defaults).ok);
    const Preferences restored = loadPreferences(store, false);
    CHECK(!restored.advancedDiagnostics);
    CHECK_EQ_INT(restored.dashboardSection, 0);
    CHECK(restored.operatingMode == kDefaultOperatingMode);
    CHECK(!restored.spriteFastPathEnabled);
    CHECK(restored.diagnosticsWorkloadReduction);
}

void test_futureVersionIsBackedUpAndNeverOverwritten() {
    g_currentTest = "future version guard";
    MemoryStore store;
    // A newer build wrote schema 99 with its own values.
    store.setInt(kKeySchemaVersion, 99);
    store.setBool(kKeyAdvancedDiagnostics, true);
    store.setInt(kKeyDashboardSection, 3);
    store.setInt(kKeyRefreshHz, 4);
    store.setBool(kKeyHudVisible, true);

    PreferenceMigration migration;
    const Preferences prefs = loadPreferencesWithMigration(store, false, &migration);
    CHECK(migration.futureVersion);
    CHECK(!migration.migrated);
    CHECK_EQ_INT(migration.fromVersion, 99);
    CHECK_EQ_INT(migration.backedUpVersion, 99);

    // Safe defaults are loaded, never the newer build's values.
    CHECK(!prefs.advancedDiagnostics);
    CHECK_EQ_INT(prefs.dashboardSection, 0);
    CHECK_EQ_INT(prefs.refreshHz, 2);
    CHECK(!prefs.hudVisible);
    CHECK(prefs.operatingMode == kDefaultOperatingMode);

    // The newer save is untouched and a backup exists.
    CHECK_EQ_INT(store.getInt(kKeySchemaVersion, -1), 99);
    CHECK_EQ_INT(store.getInt(kKeyDashboardSection, -1), 3);
    CHECK(store.getBool(kKeyAdvancedDiagnostics, false));
    CHECK_EQ_INT(store.getInt(kKeySchemaBackup, -1), 99);
    CHECK_EQ_INT(store.getInt(std::string(kKeySchemaBackup) + "." + kKeyDashboardSection, -1), 3);
    CHECK_EQ_INT(store.getInt(std::string(kKeySchemaBackup) + "." + kKeyHudVisible, -1), 1);

    // A save attempt is refused and changes nothing.
    Preferences replacement;
    replacement.dashboardSection = 5;
    const PreferenceSaveResult result = savePreferences(store, replacement);
    CHECK(!result.ok);
    CHECK(!result.reason.empty());
    CHECK_EQ_INT(store.getInt(kKeySchemaVersion, -1), 99);
    CHECK_EQ_INT(store.getInt(kKeyDashboardSection, -1), 3);
    CHECK(store.getBool(kKeyAdvancedDiagnostics, false));
}

void test_corruptVersionIsBackedUp() {
    g_currentTest = "corrupt schema version";
    MemoryStore store;
    store.setInt(kKeySchemaVersion, -7);
    store.setBool(kKeyAdvancedDiagnostics, true);
    store.setInt(kKeyRefreshHz, 4);

    PreferenceMigration migration;
    const Preferences prefs = loadPreferencesWithMigration(store, true, &migration);
    CHECK(migration.corruptVersion);
    CHECK(!migration.futureVersion);
    CHECK_EQ_INT(migration.backedUpVersion, -7);
    // Safe defaults load; the HUD default argument is honoured.
    CHECK(prefs.hudVisible);
    CHECK(!prefs.advancedDiagnostics);
    CHECK_EQ_INT(prefs.refreshHz, 2);
    CHECK(prefs.operatingMode == kDefaultOperatingMode);
    // The corrupt version is not silently stamped over during the load.
    CHECK_EQ_INT(store.getInt(kKeySchemaVersion, -1), -7);
    CHECK_EQ_INT(store.getInt(kKeySchemaBackup, -1), -7);
    // A later explicit save recovers to the current schema.
    CHECK(savePreferences(store, defaultPreferences(false)).ok);
    CHECK_EQ_INT(store.getInt(kKeySchemaVersion, -1), kPreferenceSchemaVersion);
}

void test_presetNeverGrantsConsent() {
    g_currentTest = "preset never grants consent";
    MemoryStore store;
    const Preferences fresh = loadPreferences(store, false);
    CHECK(!fresh.particleBudgetEnabled);
    CHECK(!fresh.spriteFastPathEnabled);
    CHECK(fresh.operatingMode == kDefaultOperatingMode);
    // Selecting a more permissive mode and another benchmark preset still does
    // not grant either consent.
    Preferences prefs = fresh;
    prefs.benchmarkPreset = 0;
    prefs.operatingMode = OperatingMode::Experimental;
    CHECK(savePreferences(store, prefs).ok);
    const Preferences loaded = loadPreferences(store, false);
    CHECK(loaded.operatingMode == OperatingMode::Experimental);
    CHECK(!loaded.particleBudgetEnabled);
    CHECK(!loaded.spriteFastPathEnabled);
}

} // namespace

int main() {
    std::printf("FLEET APEX preference schema tests\n");
    test_freshInstallDefaults();
    test_legacyV1Migration();
    test_invalidValuePerKeyFallsBack();
    test_saveAndRestoreDefaults();
    test_futureVersionIsBackedUpAndNeverOverwritten();
    test_corruptVersionIsBackedUp();
    test_presetNeverGrantsConsent();

    std::printf("checks: %d, failures: %d\n", g_checks, g_failures);
    if (g_failures != 0) {
        std::printf("RESULT: FAILED\n");
        return 1;
    }
    std::printf("RESULT: PASSED\n");
    return 0;
}
