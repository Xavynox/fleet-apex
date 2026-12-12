/**
 * FLEET APEX v0.7.7 - Operational modes
 *
 * The mod used to have one fixed workload: profiling, structural analysis,
 * adaptive analysis, position sampling, optimisation policy evaluation and the
 * diagnostics workload all existed at once, and every one of them was reachable
 * from the frame path whether or not the player wanted it. That is the opposite
 * of a lightweight performance mod.
 *
 * This header is the single definition of what each of the three modes actually
 * switches on. It is pure, Geode-free and constexpr so the rule is unit-tested
 * against the production engine instead of being described in a document.
 *
 *   Lightweight    the default. Essential frame measurement only: frame
 *                  interval, gameplay-callback timing and bounded runtime
 *                  state. No structural level scan, no object-position sweep,
 *                  no automation, no experimental action.
 *   Diagnostic     explicit opt-in. Adds bounded structural analysis, the
 *                  position sweep, diagnostic counters and incident capture.
 *                  Capture itself still has to be started explicitly, and the
 *                  extra work is disclosed as overhead.
 *   Experimental   explicit opt-in. Diagnostic plus permission to execute the
 *                  individually-consented experimental optimisation actions
 *                  (sprite fast-path, particle budget) and to let the player's
 *                  automation consent take effect. Every action still needs its
 *                  own consent flag, a capability check, a confirmed executor
 *                  state and rollback.
 *
 * IMPORTANT DISTINCTIONS
 *   - A mode grants *permission*, never consent. `Experimental` does not turn
 *     the sprite fast-path or the particle budget on; it only lets the player's
 *     own switch become effective.
 *   - A mode never activates because a measurement looked bad, the device got
 *     hot, a profile was selected, or the game restarted. The only path into a
 *     more expensive mode is the player's explicit selection, which is
 *     persisted as that explicit selection.
 *   - Diagnostics capture is never started by a mode.
 */

#ifndef FLEET_APEX_OPERATING_MODE_H
#define FLEET_APEX_OPERATING_MODE_H

namespace fleetapex {

enum class OperatingMode : int {
    Lightweight = 0,
    Diagnostic = 1,
    Experimental = 2
};

constexpr int kOperatingModeCount = 3;

/// What a mode really enables. Every field is a runtime gate the engine reads;
/// none of them is advisory.
struct ModePolicy {
    /// Frame interval and gameplay-callback timing. Always on: without it the
    /// mod measures nothing and has no reason to be installed.
    bool essentialFrameTiming = true;

    /// Bounded structural level scanning (object ingestion, spatial profile).
    /// This is the expensive optional analysis, so only Diagnostic/Experimental
    /// switch it on by default.
    bool levelAnalysis = false;

    /// The bounded object-position sweep driven from the gameplay callback.
    /// Derived analysis, never a frame measurement, and skipped entirely in
    /// Lightweight.
    bool positionRescan = false;

    /// Classification input for the HUD (bottleneck label, freshness). Bounded
    /// and cadence-limited, so it is available in every mode; its cost is part
    /// of the workload inventory rather than an opt-in.
    bool adaptiveAnalysis = true;

    /// Benchmark capture may be STARTED. The mode never starts it: the player
    /// presses the control and the recorder has its own explicit consent flag.
    bool benchmarkCapture = true;

    /// Incident (spike) capture and diagnostic counters. Diagnostic only.
    bool incidentRecording = false;

    /// Dashboard/engine diagnostic counters (rebuilds, refresh durations,
    /// subsystem cost counters). Diagnostic only.
    bool diagnosticCounters = false;

    /// The player's automation consent may take effect. Experimental only, so
    /// the default installation can never apply an optimisation on its own.
    bool automation = false;

    /// Experimentally consented actions may be executed at all.
    bool experimentalActions = false;

    /// Developer logging beyond the bounded lifecycle lines.
    bool debugLogging = false;
};

constexpr ModePolicy modePolicyOf(OperatingMode mode) {
    ModePolicy policy;
    switch (mode) {
        case OperatingMode::Lightweight:
            // Everything stays at the struct defaults: measurement on,
            // optional analysis off.
            break;
        case OperatingMode::Diagnostic:
            policy.levelAnalysis = true;
            policy.positionRescan = true;
            policy.incidentRecording = true;
            policy.diagnosticCounters = true;
            break;
        case OperatingMode::Experimental:
            policy.levelAnalysis = true;
            policy.positionRescan = true;
            policy.incidentRecording = true;
            policy.diagnosticCounters = true;
            policy.automation = true;
            policy.experimentalActions = true;
            policy.debugLogging = true;
            break;
    }
    return policy;
}

/// The mode the mod ships with and returns to when no valid selection exists.
constexpr OperatingMode kDefaultOperatingMode = OperatingMode::Lightweight;

inline const char* operatingModeId(OperatingMode mode) {
    switch (mode) {
        case OperatingMode::Lightweight: return "lightweight";
        case OperatingMode::Diagnostic: return "diagnostic";
        case OperatingMode::Experimental: return "experimental";
    }
    return "lightweight";
}

inline const char* operatingModeName(OperatingMode mode) {
    switch (mode) {
        case OperatingMode::Lightweight: return "LIGHTWEIGHT";
        case OperatingMode::Diagnostic: return "DIAGNOSTIC";
        case OperatingMode::Experimental: return "EXPERIMENTAL";
    }
    return "LIGHTWEIGHT";
}

/// One-line statement of what the mode runs. Used by the dashboard control and
/// by the engine status text, so the disclosure cannot drift from the gates.
inline const char* operatingModeDescription(OperatingMode mode) {
    switch (mode) {
        case OperatingMode::Lightweight:
            return "frame timing only; no scan, no sweep, no automation";
        case OperatingMode::Diagnostic:
            return "adds bounded scanning, position sweep and counters (overhead)";
        case OperatingMode::Experimental:
            return "diagnostics plus consented experimental actions";
    }
    return "frame timing only";
}

/// Any out-of-range value (a corrupt save, an unknown future mode) resolves to
/// the safe default rather than to the most expensive mode.
constexpr OperatingMode sanitiseOperatingMode(int value) {
    switch (value) {
        case static_cast<int>(OperatingMode::Lightweight):
        case static_cast<int>(OperatingMode::Diagnostic):
        case static_cast<int>(OperatingMode::Experimental):
            return static_cast<OperatingMode>(value);
        default:
            return kDefaultOperatingMode;
    }
}

inline int operatingModeValue(OperatingMode mode) {
    return static_cast<int>(sanitiseOperatingMode(static_cast<int>(mode)));
}

/// Cycles Lightweight -> Diagnostic -> Experimental -> Lightweight. Used by the
/// dashboard's single control; every step is a deliberate player action.
inline OperatingMode nextOperatingMode(OperatingMode mode) {
    switch (sanitiseOperatingMode(static_cast<int>(mode))) {
        case OperatingMode::Lightweight: return OperatingMode::Diagnostic;
        case OperatingMode::Diagnostic: return OperatingMode::Experimental;
        case OperatingMode::Experimental: return OperatingMode::Lightweight;
    }
    return kDefaultOperatingMode;
}

} // namespace fleetapex

#endif // FLEET_APEX_OPERATING_MODE_H
