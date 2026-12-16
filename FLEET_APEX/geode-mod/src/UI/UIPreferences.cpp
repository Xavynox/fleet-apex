#include "UI/UIPreferences.h"

#include <cmath>

namespace fleetapex {
namespace ui {

namespace {
Preferences g_current;

/// Record the stored values under the backup prefix before a future or
/// invalid schema is left untouched. The originals are never modified.
void backupKnownPreferences(PreferenceStore& store) {
    const std::string prefix = std::string(kKeySchemaBackup) + ".";
    auto backupBool = [&](const char* key, bool fallback) {
        store.setInt(prefix + key, store.getBool(key, fallback) ? 1 : 0);
    };
    auto backupInt = [&](const char* key, int fallback) {
        store.setInt(prefix + key, store.getInt(key, fallback));
    };
    backupInt(kKeySchemaVersion, 0);
    backupBool(kKeyHudVisible, false);
    backupInt(kKeyHudAnchor, 0);
    backupBool(kKeyGraphVisible, true);
    backupBool(kKeyLevelDetails, true);
    backupBool(kKeyEngineStatus, true);
    backupInt(kKeyRefreshHz, 2);
    backupBool(kKeyParticleBudgetEnabled, false);
    backupInt(kKeyParticleBudgetCap, static_cast<int>(kDefaultParticleBudget));
    backupInt(kKeyBenchmarkPreset, kDefaultBenchmarkPreset);
    backupInt(kKeyTargetFps, 60);
    backupInt(kKeyOperatingMode, static_cast<int>(kDefaultOperatingMode));
    backupBool(kKeySpriteFastPath, false);
    backupBool(kKeyDiagnosticsWorkload, true);
    backupInt(kKeyDashboardSection, 0);
    backupBool(kKeyAdvancedDiagnostics, false);
}
} // namespace

Preferences defaultPreferences(bool defaultHudVisible) {
    Preferences prefs;
    prefs.hudVisible = defaultHudVisible;
    return sanitise(prefs);
}

PreferenceMigration migratePreferenceSchema(PreferenceStore& store) {
    PreferenceMigration result;
    const int stored = store.getInt(kKeySchemaVersion, 0);
    result.fromVersion = stored;

    // A newer build wrote this save. Back it up, never overwrite it, and let
    // the caller load safe defaults.
    if (stored > kPreferenceSchemaVersion) {
        result.futureVersion = true;
        result.backedUpVersion = stored;
        backupKnownPreferences(store);
        store.setInt(kKeySchemaBackup, stored);
        return result;
    }
    // A negative version is corrupt. Keep a backup and load safe defaults.
    if (stored < 0) {
        result.corruptVersion = true;
        result.backedUpVersion = stored;
        backupKnownPreferences(store);
        store.setInt(kKeySchemaBackup, stored);
        return result;
    }

    // No stored version is the original unversioned key set: treat it as
    // version 1. Every step is explicit so a later schema adds one more branch.
    int version = stored == 0 ? kPreferenceLegacyUnversionedVersion : stored;
    if (version < kPreferenceSchemaVersion) {
        for (int v = version; v < kPreferenceSchemaVersion; ++v) {
            if (v == 1) {
                // v1 -> v2: add the dashboard section and advanced toggle with
                // their safe defaults. Existing v1 keys are left untouched.
                const Preferences defaults;
                store.setInt(kKeyDashboardSection, defaults.dashboardSection);
                store.setBool(kKeyAdvancedDiagnostics, defaults.advancedDiagnostics);
            }
        }
        result.migrated = true;
        store.setInt(kKeySchemaVersion, kPreferenceSchemaVersion);
    }
    return result;
}

Preferences sanitise(const Preferences& prefs) {
    Preferences out = prefs;

    const int anchor = static_cast<int>(out.hudAnchor);
    if (anchor < 0 || anchor > 3) out.hudAnchor = HudAnchor::BottomLeft;

    if (out.refreshHz < kMinRefreshHz) {
        out.refreshHz = kMinRefreshHz;
    } else if (out.refreshHz > kMaxRefreshHz) {
        out.refreshHz = kMaxRefreshHz;
    } else {
        // Snap to the nearest supported step.
        int best = kRefreshOptions[0];
        int bestDistance = std::abs(out.refreshHz - best);
        for (int i = 1; i < kRefreshOptionCount; ++i) {
            const int distance = std::abs(out.refreshHz - kRefreshOptions[i]);
            if (distance < bestDistance) {
                best = kRefreshOptions[i];
                bestDistance = distance;
            }
        }
        out.refreshHz = best;
    }

    // A corrupt, zero or out-of-range cap falls back to the default instead
    // of being applied. A zero cap would otherwise remove every particle.
    int cap = out.particleBudgetCap;
    if (cap <= 0) {
        cap = static_cast<int>(kDefaultParticleBudget);
    } else {
        cap = static_cast<int>(sanitiseParticleBudgetCap(static_cast<size_t>(cap)));
    }
    out.particleBudgetCap = cap;

    // An out-of-range preset falls back to the current build's preset; a corrupt
    // save cannot make the panel index past the table.
    if (out.benchmarkPreset < 0 || out.benchmarkPreset >= kBenchmarkPresetCount) {
        out.benchmarkPreset = kDefaultBenchmarkPreset;
    }

    out.targetFps = sanitiseTargetFps(out.targetFps);
    // An out-of-range mode is the default, not the most expensive mode: a
    // corrupt save must never opt a player into diagnostic or experimental work.
    out.operatingMode =
        sanitiseOperatingMode(static_cast<int>(out.operatingMode));
    // An invalid saved section falls back to the Overview default.
    if (out.dashboardSection < 0 ||
        out.dashboardSection >= kPreferenceDashboardSectionCount) {
        out.dashboardSection = 0;
    }
    return out;
}

int sanitiseTargetFps(int fps) {
    if (fps < kMinTargetFps || fps > kMaxTargetFps) return 60;
    int best = kTargetFpsOptions[0];
    int bestDistance = std::abs(fps - best);
    for (int i = 1; i < kTargetFpsOptionCount; ++i) {
        const int distance = std::abs(fps - kTargetFpsOptions[i]);
        if (distance < bestDistance) {
            best = kTargetFpsOptions[i];
            bestDistance = distance;
        }
    }
    return best;
}

int nextTargetFps(int currentFps) {
    for (int i = 0; i < kTargetFpsOptionCount; ++i) {
        if (kTargetFpsOptions[i] == currentFps) {
            return kTargetFpsOptions[(i + 1) % kTargetFpsOptionCount];
        }
    }
    return 60;
}

std::string targetFpsName(int fps) {
    return std::to_string(sanitiseTargetFps(fps)) + " FPS";
}

Preferences loadPreferencesWithMigration(PreferenceStore& store, bool defaultHudVisible,
                                         PreferenceMigration* migration) {
    const PreferenceMigration result = migratePreferenceSchema(store);
    if (migration) *migration = result;
    // A future or corrupt schema loads safe defaults and never trusts values
    // written by another schema version.
    if (result.futureVersion || result.corruptVersion) {
        return defaultPreferences(defaultHudVisible);
    }

    Preferences prefs;
    prefs.hudVisible = store.getBool(kKeyHudVisible, defaultHudVisible);
    prefs.hudAnchor = static_cast<HudAnchor>(store.getInt(kKeyHudAnchor, 0));
    prefs.showGraph = store.getBool(kKeyGraphVisible, true);
    prefs.showLevelDetails = store.getBool(kKeyLevelDetails, true);
    prefs.showEngineStatus = store.getBool(kKeyEngineStatus, true);
    prefs.refreshHz = store.getInt(kKeyRefreshHz, 2);
    prefs.particleBudgetEnabled =
        store.getBool(kKeyParticleBudgetEnabled, false);
    prefs.particleBudgetCap = store.getInt(
        kKeyParticleBudgetCap, static_cast<int>(kDefaultParticleBudget));
    prefs.benchmarkPreset = store.getInt(kKeyBenchmarkPreset, kDefaultBenchmarkPreset);
    prefs.targetFps = store.getInt(kKeyTargetFps, 60);
    // No saved mode is the Lightweight default. A missing key is not evidence
    // that the player ever selected a diagnostic mode.
    prefs.operatingMode = sanitiseOperatingMode(store.getInt(
        kKeyOperatingMode, static_cast<int>(kDefaultOperatingMode)));
    // The sprite fast-path consent is OFF unless it was explicitly granted.
    // A missing key is not consent.
    prefs.spriteFastPathEnabled = store.getBool(kKeySpriteFastPath, false);
    prefs.diagnosticsWorkloadReduction = store.getBool(kKeyDiagnosticsWorkload, true);
    prefs.dashboardSection = store.getInt(kKeyDashboardSection, 0);
    prefs.advancedDiagnostics = store.getBool(kKeyAdvancedDiagnostics, false);
    return sanitise(prefs);
}

Preferences loadPreferences(PreferenceStore& store, bool defaultHudVisible) {
    return loadPreferencesWithMigration(store, defaultHudVisible, nullptr);
}

PreferenceSaveResult savePreferences(PreferenceStore& store, const Preferences& prefs,
                                     bool particleBudgetExecutable) {
    // Refuse to overwrite a save from a newer schema. The stored values stay
    // exactly as they were; the caller learns why nothing was written.
    const int storedVersion = store.getInt(kKeySchemaVersion, 0);
    if (storedVersion > kPreferenceSchemaVersion) {
        return {false,
                "saved preferences use a newer schema; nothing was overwritten"};
    }
    Preferences clean = sanitise(prefs);
    // A build with no verified hook must not persist consent it cannot honour.
    if (!particleBudgetExecutable) clean.particleBudgetEnabled = false;
    store.setBool(kKeyHudVisible, clean.hudVisible);
    store.setInt(kKeyHudAnchor, static_cast<int>(clean.hudAnchor));
    store.setBool(kKeyGraphVisible, clean.showGraph);
    store.setBool(kKeyLevelDetails, clean.showLevelDetails);
    store.setBool(kKeyEngineStatus, clean.showEngineStatus);
    store.setInt(kKeyRefreshHz, clean.refreshHz);
    store.setBool(kKeyParticleBudgetEnabled, clean.particleBudgetEnabled);
    store.setInt(kKeyParticleBudgetCap, clean.particleBudgetCap);
    store.setInt(kKeyBenchmarkPreset, clean.benchmarkPreset);
    store.setInt(kKeyTargetFps, clean.targetFps);
    store.setInt(kKeyOperatingMode, operatingModeValue(clean.operatingMode));
    store.setBool(kKeySpriteFastPath, clean.spriteFastPathEnabled);
    store.setBool(kKeyDiagnosticsWorkload, clean.diagnosticsWorkloadReduction);
    store.setInt(kKeyDashboardSection, clean.dashboardSection);
    store.setBool(kKeyAdvancedDiagnostics, clean.advancedDiagnostics);
    store.setInt(kKeySchemaVersion, kPreferenceSchemaVersion);
    return {true, std::string()};
}

HudAnchor nextAnchor(HudAnchor anchor) {
    switch (anchor) {
        case HudAnchor::BottomLeft: return HudAnchor::BottomRight;
        case HudAnchor::BottomRight: return HudAnchor::TopLeft;
        case HudAnchor::TopLeft: return HudAnchor::TopRight;
        case HudAnchor::TopRight: return HudAnchor::BottomLeft;
    }
    return HudAnchor::BottomLeft;
}

int nextRefreshRate(int currentHz) {
    for (int i = 0; i < kRefreshOptionCount; ++i) {
        if (kRefreshOptions[i] == currentHz) {
            return kRefreshOptions[(i + 1) % kRefreshOptionCount];
        }
    }
    return 2;
}

OperatingMode nextMode(OperatingMode current) {
    return nextOperatingMode(current);
}

const char* modeName(OperatingMode mode) {
    return operatingModeName(mode);
}

const char* modeDescription(OperatingMode mode) {
    return operatingModeDescription(mode);
}

const char* anchorName(HudAnchor anchor) {
    switch (anchor) {
        case HudAnchor::BottomLeft: return "BOTTOM LEFT";
        case HudAnchor::BottomRight: return "BOTTOM RIGHT";
        case HudAnchor::TopLeft: return "TOP LEFT";
        case HudAnchor::TopRight: return "TOP RIGHT";
    }
    return "BOTTOM LEFT";
}

int nextParticleBudgetCap(int currentCap) {
    if (currentCap <= 0) return static_cast<int>(kDefaultParticleBudget);
    const size_t requested = static_cast<size_t>(currentCap);
    if (requested < kMinParticleBudgetCap || requested > kMaxParticleBudgetCap) {
        return static_cast<int>(kDefaultParticleBudget);
    }
    return static_cast<int>(fleetapex::nextParticleBudgetCap(requested));
}

int nextBenchmarkPreset(int currentIndex) {
    if (currentIndex < 0 || currentIndex >= kBenchmarkPresetCount) {
        return kDefaultBenchmarkPreset;
    }
    return (currentIndex + 1) % kBenchmarkPresetCount;
}

const char* benchmarkPresetLabel(int index) {
    if (index < 0 || index >= kBenchmarkPresetCount) {
        return kBenchmarkPresets[kDefaultBenchmarkPreset].label;
    }
    return kBenchmarkPresets[index].label;
}

const char* benchmarkPresetConditions(int index) {
    if (index < 0 || index >= kBenchmarkPresetCount) {
        return kBenchmarkPresets[kDefaultBenchmarkPreset].conditions;
    }
    return kBenchmarkPresets[index].conditions;
}

std::string refreshName(int hz) {
    return std::to_string(hz) + " Hz";
}

std::string particleCapName(int cap) {
    const int clean = cap <= 0
                          ? static_cast<int>(kDefaultParticleBudget)
                          : static_cast<int>(sanitiseParticleBudgetCap(
                                static_cast<size_t>(cap)));
    return std::to_string(clean) + " PARTICLES";
}

Preferences& current() {
    return g_current;
}

void setCurrent(const Preferences& prefs) {
    g_current = sanitise(prefs);
}

} // namespace ui
} // namespace fleetapex
