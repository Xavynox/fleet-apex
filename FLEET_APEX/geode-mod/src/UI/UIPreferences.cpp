#include "UI/UIPreferences.h"

#include <cmath>

namespace fleetapex {
namespace ui {

namespace {
Preferences g_current;
} // namespace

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

Preferences loadPreferences(PreferenceStore& store, bool defaultHudVisible) {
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
    return sanitise(prefs);
}

void savePreferences(PreferenceStore& store, const Preferences& prefs,
                     bool particleBudgetExecutable) {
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
