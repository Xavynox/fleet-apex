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
    return out;
}

Preferences loadPreferences(PreferenceStore& store, bool defaultHudVisible) {
    Preferences prefs;
    prefs.hudVisible = store.getBool(kKeyHudVisible, defaultHudVisible);
    prefs.hudAnchor = static_cast<HudAnchor>(store.getInt(kKeyHudAnchor, 0));
    prefs.showGraph = store.getBool(kKeyGraphVisible, true);
    prefs.showLevelDetails = store.getBool(kKeyLevelDetails, true);
    prefs.showEngineStatus = store.getBool(kKeyEngineStatus, true);
    prefs.refreshHz = store.getInt(kKeyRefreshHz, 4);
    return sanitise(prefs);
}

void savePreferences(PreferenceStore& store, const Preferences& prefs) {
    const Preferences clean = sanitise(prefs);
    store.setBool(kKeyHudVisible, clean.hudVisible);
    store.setInt(kKeyHudAnchor, static_cast<int>(clean.hudAnchor));
    store.setBool(kKeyGraphVisible, clean.showGraph);
    store.setBool(kKeyLevelDetails, clean.showLevelDetails);
    store.setBool(kKeyEngineStatus, clean.showEngineStatus);
    store.setInt(kKeyRefreshHz, clean.refreshHz);
}

bool loadParticleBudget(PreferenceStore& store, bool& enabled, size_t& cap) {
    enabled = store.getBool(kKeyParticleBudgetEnabled, false);
    const int storedCap = store.getInt(kKeyParticleBudgetCap, static_cast<int>(kDefaultParticleBudgetCap));
    if (storedCap < static_cast<int>(kMinParticleBudgetCap)) {
        cap = kMinParticleBudgetCap;
    } else if (storedCap > static_cast<int>(kMaxParticleBudgetCap)) {
        cap = kMaxParticleBudgetCap;
    } else {
        cap = static_cast<size_t>(storedCap);
    }
    return true;
}

void saveParticleBudget(PreferenceStore& store, bool enabled, size_t cap) {
    const size_t cleanCap = cap < kMinParticleBudgetCap ? kMinParticleBudgetCap
        : cap > kMaxParticleBudgetCap ? kMaxParticleBudgetCap : cap;
    store.setBool(kKeyParticleBudgetEnabled, enabled);
    store.setInt(kKeyParticleBudgetCap, static_cast<int>(cleanCap));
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
    return 4;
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

std::string refreshName(int hz) {
    return std::to_string(hz) + " Hz";
}

Preferences& current() {
    return g_current;
}

void setCurrent(const Preferences& prefs) {
    g_current = sanitise(prefs);
}

} // namespace ui
} // namespace fleetapex
