#include "UI/GeodePreferences.h"

#include <Geode/loader/Mod.hpp>

#include <string>

namespace fleetapex {
namespace ui {

namespace {

/// Geode saved values. These are NOT Geode "settings": the mod ships no
/// settings.json, so preferences live in the mod's save container, which is
/// exactly what a persistence layer should use.
class GeodePreferenceStore final : public PreferenceStore {
public:
    bool getBool(const std::string& key, bool fallback) override {
        return geode::Mod::get()->getSavedValue<bool>(key, fallback);
    }
    void setBool(const std::string& key, bool value) override {
        geode::Mod::get()->setSavedValue<bool>(key, value);
    }
    int getInt(const std::string& key, int fallback) override {
        // Stored as a string so a malformed value can never abort the load.
        const std::string stored =
            geode::Mod::get()->getSavedValue<std::string>(key, std::string());
        if (stored.empty()) return fallback;
        try {
            return std::stoi(stored);
        } catch (...) {
            return fallback;
        }
    }
    void setInt(const std::string& key, int value) override {
        geode::Mod::get()->setSavedValue<std::string>(key, std::to_string(value));
    }
};

GeodePreferenceStore& store() {
    static GeodePreferenceStore instance;
    return instance;
}

} // namespace

void loadPreferencesFromMod(bool defaultHudVisible) {
    PreferenceMigration migration;
    const Preferences loaded =
        loadPreferencesWithMigration(store(), defaultHudVisible, &migration);
    if (migration.futureVersion || migration.corruptVersion) {
        geode::log::warn("FLEET APEX UI preferences: schema version {} was backed up "
                         "(backup={}); safe defaults loaded",
                         migration.fromVersion, migration.backedUpVersion);
    } else if (migration.migrated) {
        geode::log::info("FLEET APEX UI preferences: schema migrated {} -> {}",
                         migration.fromVersion, migration.toVersion);
    }
    setCurrent(loaded);
    geode::log::info("FLEET APEX UI preferences: hud={} anchor={} graph={} level={} engine={} rate={}Hz",
                     loaded.hudVisible, static_cast<int>(loaded.hudAnchor), loaded.showGraph,
                     loaded.showLevelDetails, loaded.showEngineStatus, loaded.refreshHz);
}

void persistPreferences(const Preferences& prefs, bool particleBudgetExecutable) {
    Preferences clean = sanitise(prefs);
    // The store refused the consent, so the in-memory value must agree with it.
    if (!particleBudgetExecutable) clean.particleBudgetEnabled = false;
    const PreferenceSaveResult result =
        savePreferences(store(), clean, particleBudgetExecutable);
    if (!result.ok) {
        // Keep the previous in-memory state when the save was refused.
        geode::log::warn("FLEET APEX UI preferences: save refused: {}", result.reason);
        return;
    }
    setCurrent(clean);
}

Point loadApexButtonCentre(float windowWidth, float windowHeight, Size button) {
    const Point centre = loadApexCentre(store(), windowWidth, windowHeight, button);
    geode::log::info("FLEET APEX UI: APEX entry position for {:.0f}x{:.0f} -> ({:.1f},{:.1f})",
              windowWidth, windowHeight, centre.x, centre.y);
    return centre;
}

void persistApexButtonCentre(const Point& centre, float windowWidth, float windowHeight) {
    saveApexCentre(store(), centre, windowWidth, windowHeight);
}

} // namespace ui
} // namespace fleetapex
