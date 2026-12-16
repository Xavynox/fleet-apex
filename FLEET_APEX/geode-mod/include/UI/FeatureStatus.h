/**
 * FLEET APEX v0.8 - One shared feature status model
 *
 * Every feature has exactly one of five states. The UI label, the control
 * behaviour and the refusal text all come from this type, so the HUD, the
 * dashboard, About and Help and the tests cannot disagree.
 *
 * Rules:
 *   - ACTIVE needs a confirmed runtime effect, never a saved preference.
 *   - AVAILABLE is never shown as ACTIVE.
 *   - DISABLED and UNAVAILABLE always carry the exact reason.
 *   - A preset never grants consent: consent-gated features stay NEEDS CONSENT
 *     until the player grants it explicitly.
 *   - Missing data is UNAVAILABLE with a reason, never zero.
 *
 * Header-only and Geode-free, so host tests and every target share one model.
 */

#ifndef FLEET_APEX_UI_FEATURE_STATUS_H
#define FLEET_APEX_UI_FEATURE_STATUS_H

#include <string>
#include <utility>

#include "UI/MetricValue.h"

namespace fleetapex {
namespace ui {

enum class FeatureState {
    /// The runtime effect is confirmed present now.
    Active,
    /// Supported on this device and not active.
    Available,
    /// The player or policy blocks it.
    Disabled,
    /// This build or platform cannot do it.
    Unavailable,
    /// Supported, but waits for the player's explicit consent.
    NeedsConsent
};

constexpr int kFeatureStateCount = 5;

struct FeatureStatus {
    FeatureState state = FeatureState::Unavailable;
    std::string reason;
    /// True only when a runtime path confirmed the effect is present now.
    bool runtimeConfirmed = false;
};

/// Player-facing label. These five strings are the only status labels.
inline const char* featureStateLabel(FeatureState state) {
    switch (state) {
        case FeatureState::Active: return "ACTIVE";
        case FeatureState::Available: return "AVAILABLE";
        case FeatureState::Disabled: return "DISABLED";
        case FeatureState::Unavailable: return "UNAVAILABLE";
        case FeatureState::NeedsConsent: return "NEEDS CONSENT";
    }
    return "UNAVAILABLE";
}

/// Machine-readable name for tests and logs.
inline const char* featureStateName(FeatureState state) {
    switch (state) {
        case FeatureState::Active: return "active";
        case FeatureState::Available: return "available";
        case FeatureState::Disabled: return "disabled";
        case FeatureState::Unavailable: return "unavailable";
        case FeatureState::NeedsConsent: return "needsConsent";
    }
    return "unavailable";
}

/// Map the status onto the shared value state used for colour and styling.
inline ValueState featureValueState(FeatureState state) {
    switch (state) {
        case FeatureState::Active: return ValueState::Measured;
        case FeatureState::Available: return ValueState::Measured;
        case FeatureState::Disabled: return ValueState::Inactive;
        case FeatureState::Unavailable: return ValueState::Unavailable;
        case FeatureState::NeedsConsent: return ValueState::Inactive;
    }
    return ValueState::Unavailable;
}

inline const char* featureStatusLabel(const FeatureStatus& status) {
    return featureStateLabel(status.state);
}

/// Enforce the ACTIVE rule. A caller that asks for ACTIVE without runtime
/// confirmation gets UNAVAILABLE with an explicit reason instead.
inline FeatureStatus normaliseFeatureStatus(FeatureStatus status) {
    if (status.state == FeatureState::Active && !status.runtimeConfirmed) {
        status.state = FeatureState::Unavailable;
        status.reason = "runtime confirmation is missing";
    }
    return status;
}

inline FeatureStatus confirmedActiveStatus(bool runtimeConfirmed, std::string reason) {
    FeatureStatus status;
    status.runtimeConfirmed = runtimeConfirmed;
    if (!runtimeConfirmed) {
        status.state = FeatureState::Unavailable;
        status.reason = "runtime confirmation is missing";
        return status;
    }
    status.state = FeatureState::Active;
    status.reason = std::move(reason);
    return status;
}

/// Build a status from the engine capability facts. The preset/profile decides
/// only whether the feature is offered; it never turns consent into ACTIVE.
inline FeatureStatus featureStatusFromCapability(bool implemented, bool permitted,
                                                 bool executable, bool applied,
                                                 bool consentRequired,
                                                 std::string reason) {
    FeatureStatus status;
    status.reason = std::move(reason);
    if (applied) {
        status.runtimeConfirmed = true;
        status.state = FeatureState::Active;
        return status;
    }
    if (!implemented) {
        status.state = FeatureState::Unavailable;
        return status;
    }
    // A player or policy decision is the blocking cause even when the build
    // also lacks a runtime path: the reason is what the player can change.
    if (!permitted) {
        status.state = FeatureState::Disabled;
        return status;
    }
    if (!executable) {
        status.state = FeatureState::Unavailable;
        return status;
    }
    if (consentRequired) {
        status.state = FeatureState::NeedsConsent;
        return status;
    }
    status.state = FeatureState::Available;
    return status;
}

/// Particle allocation budget status from the platform, consent and runtime
/// facts. Kept here so the label and the reason have one source.
inline FeatureStatus particleBudgetFeatureStatus(bool supported, bool applied,
                                                 bool consentEnabled,
                                                 bool offerFromProfile,
                                                 const std::string& supportReason) {
    FeatureStatus status;
    if (!supported) {
        status.state = FeatureState::Unavailable;
        status.reason = supportReason;
        return status;
    }
    if (applied) {
        status.state = FeatureState::Active;
        status.runtimeConfirmed = true;
        status.reason =
            "confirmed by the runtime executor; newly created systems only";
        return status;
    }
    if (consentEnabled) {
        status.state = FeatureState::Disabled;
        status.reason =
            "consent is saved, but the executor has not confirmed the runtime "
            "change; nothing is reported as applied";
        return status;
    }
    if (offerFromProfile) {
        status.state = FeatureState::NeedsConsent;
        status.reason =
            "PERFORMANCE offers it, but enabling it is your explicit action and "
            "lowers visual particle density";
        return status;
    }
    status.state = FeatureState::Available;
    status.reason = "off by default; enabling it lowers visual particle density";
    return status;
}

/// Turn a feature status into the shared metric value type.
inline MetricValue featureStatusValue(const FeatureStatus& status) {
    MetricValue value;
    value.text = featureStateLabel(status.state);
    value.state = featureValueState(status.state);
    value.reason = status.reason;
    return value;
}

} // namespace ui
} // namespace fleetapex

#endif // FLEET_APEX_UI_FEATURE_STATUS_H
