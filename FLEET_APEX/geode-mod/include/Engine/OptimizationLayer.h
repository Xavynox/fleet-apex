/**
 * FLEET APEX v0.6 - OptimizationLayer
 *
 * The actuation layer: it owns which optimisation is APPLIED, records why, and
 * rolls it back. It is deliberately free of Geode and Cocos2d so every rule is
 * unit-testable on a desktop compiler.
 *
 * ---------------------------------------------------------------------------
 * SEPARATION OF CONCERNS
 * ---------------------------------------------------------------------------
 *   measurement   Profiler (frame intervals, CPU callback duration, GPU time)
 *   analysis      BottleneckClassifier / AdaptiveEngine (interpretation)
 *   actuation     THIS layer (apply / rollback, history, limits)
 *
 * The layer never measures anything. It consumes measured Evidence and the
 * player's Policy, decides, and records the decision. A feature is only ever
 * reported as APPLIED when `apply()` actually ran and the capability check
 * passed.
 *
 * ---------------------------------------------------------------------------
 * SAFETY RULES
 * ---------------------------------------------------------------------------
 *   - Nothing is applied unless the player's policy permits it. Automatic
 *     optimisation is opt-in and OFF by default.
 *   - A capability check runs before every apply. A feature that is not
 *     implemented (GPU compute) can never be applied, and a rendering feature
 *     that needs device verification cannot be applied until that verification
 *     flag is set.
 *   - Automatic decisions require sustained, sufficient, measured evidence.
 *     Hysteresis, a cooldown, a per-session action limit and a rollback limit
 *     prevent acting on a single bad frame.
 *   - Every apply is recorded with an explanation and, when measured, the
 *     before value; every rollback records the after value. The history is
 *     what the dashboard reports, and it survives the session.
 *   - `endSession()` rolls every applied optimisation back, so nothing
 *     survives into the next level. The player's saved policy is never
 *     rewritten by an automatic decision.
 */

#ifndef FLEET_APEX_OPTIMIZATION_LAYER_H
#define FLEET_APEX_OPTIMIZATION_LAYER_H

#include "ThermalSource.h"

#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

namespace fleetapex {

/// Defined in ThermalProbe.h. Only referenced here, so the thermal probe can
/// depend on this layer without a circular include.
struct ThermalSnapshot;

enum class PerformanceProfile {
    /// Normal visual quality; only no-visual-change optimisations.
    Balanced = 0,
    /// Rendering optimisations and consented particle budgets.
    Performance,
    /// Individual feature controls, unchanged by presets.
    Custom,
    /// Pick supported actions from valid runtime evidence.
    Auto
};

enum class OptimizationFeature {
    CpuSpriteFastPath = 0,
    CpuParticleBudget,
    DiagnosticsWorkload,
    GpuBatchFilter,
    GpuTimer,
    GpuParticleRenderAssist,
    GpuCompute,
    Count
};

enum class ActionRisk {
    /// No visual change and no gameplay change.
    None = 0,
    /// Reduces visual density or rendering work.
    Low,
    /// Depends on a platform path that has not been device-verified.
    Medium
};

/**
 * What a capability IS. v0.7.7 phase 3 added this because the previous enum
 * mixed four different things behind one "optimisation" label:
 *
 *   GameWorkload  reduces work Geometry Dash actually performs in a frame.
 *   ModOverhead   reduces FLEET APEX's own work (analysis, diagnostics).
 *   Measurement   produces data. It never makes the game faster.
 *   Unsupported   no implementation exists on the supported platforms.
 *
 * A measurement or a mod-overhead control must never be presented, selected or
 * counted as a game-workload optimisation.
 */
enum class FeatureCategory {
    GameWorkload = 0,
    ModOverhead,
    Measurement,
    Unsupported
};

struct FeatureSpec {
    const char* id;
    const char* name;
    bool implemented;
    bool changesVisuals;
    bool requiresConsent;
    const char* limitation;
    FeatureCategory category;
};

/// One applied or rolled-back optimisation. Everything a report needs.
struct ActionRecord {
    /// Monotonic id, so a report can name the exact action.
    uint32_t id = 0;
    OptimizationFeature feature = OptimizationFeature::CpuSpriteFastPath;
    ActionRisk risk = ActionRisk::None;
    /// True for an applied record, false for a rolled-back one.
    bool applied = false;
    std::string explanation;

    /// Measured frame time before the action, when one was available.
    double beforeValue = 0.0;
    bool hasBefore = false;
    /// Measured frame time after rollback, when one was available.
    double afterValue = 0.0;
    bool hasAfter = false;
    /// The session this record belongs to.
    uint32_t session = 0;
};

/**
 * The measured cause of an over-target frame time. A slow frame on its own is
 * NOT evidence of a CPU bottleneck, so a decision that names a cause must cite
 * one of these values.
 */
enum class BottleneckEvidence {
    /// No valid classification: the cause is not identified.
    None = 0,
    CpuBound,
    GpuBound,
    /// Both are measured, so either kind of action is supported.
    Hybrid,
    /// Frame time is measurably over target, but no valid cause was found.
    FrameTimeUnstable
};

/// Measured evidence. Missing values arrive as `has* == false`, never as 0.
struct Evidence {
    /// Which cause the measured evidence identifies. Without a confident
    /// classification an automatic CPU/GPU decision would be a guess.
    bool hasBottleneckEvidence = false;
    bool bottleneckConfident = false;
    BottleneckEvidence bottleneck = BottleneckEvidence::None;

    bool hasFrameData = false;
    size_t sampleCount = 0;
    bool sufficient = false;
    double averageFrameTimeMs = 0.0;
    double targetFrameTimeMs = 0.0;
    bool orderedFresh = false;

    /// Device thermal evidence. `thermalKnown` is false when no fresh reading
    /// exists, so unknown telemetry can never justify a thermal decision.
    bool thermalKnown = false;
    bool thermalConstrained = false;
    ThermalState thermalState = ThermalState::Unavailable;
    double worstFrameTimeMs = 0.0;
    bool hasWorst = false;
    double p99FrameTimeMs = 0.0;
    bool hasP99 = false;
};

/**
 * The real executor for one capability.
 *
 * The layer owns the DECISION and the RECORD; the executor owns the RUNTIME
 * change. `apply()` must return true only when it really changed the runtime,
 * and `active()` must return true only when that change is confirmed present.
 * A bookkeeping flag alone is therefore never reported as APPLIED.
 */
class OptimizationExecutor {
public:
    virtual ~OptimizationExecutor() = default;
    /// True only when this capability can really be switched on right now
    /// (platform support, hook installed, measurement backend present).
    virtual bool available(OptimizationFeature feature) const = 0;
    /// Perform the runtime change, or confirm a capability that the runtime
    /// already has active (the GPU timer records by default when a backend is
    /// installed). False means nothing may be recorded; a true result is only
    /// ever accepted after active() confirms the state.
    virtual bool apply(OptimizationFeature feature) = 0;
    /// Restore the previous runtime behaviour. False means it is still on.
    virtual bool rollback(OptimizationFeature feature) = 0;
    /// True only when the runtime change is confirmed present now.
    virtual bool active(OptimizationFeature feature) const = 0;
};

struct Decision {
    /// True when the caller should apply or roll back `feature`.
    bool act = false;
    /// True when `act` means roll back rather than apply.
    bool rollback = false;
    OptimizationFeature feature = OptimizationFeature::CpuSpriteFastPath;
    /// Why. Human-readable, and always reflects the evidence used.
    std::string reason;
};

class OptimizationLayer {
public:
    struct Policy {
        PerformanceProfile profile = PerformanceProfile::Balanced;

        /// Opt-in. Automatic optimisation is OFF on a fresh install.
        bool automationEnabled = false;

        // Per-feature player controls. Defaults enable only the optimisations
        // that cannot change the visible frame and do not need device
        // verification.
        //
        // CpuSpriteFastPath is EXPERIMENTAL and OFF BY DEFAULT. Its hook adds
        // CPU work to every eligible CCSprite::draw() (budget, content size,
        // scale, opacity, skip decision) while the batched level-object path it
        // cannot affect draws most of a level, so the Beta 1 default could make
        // Geometry Dash slower. Only a player's explicit setting enables it.
        bool cpuSpriteFastPath = false;
        bool cpuParticleBudget = false;
        bool diagnosticsWorkload = true;
        bool gpuBatchFilter = false;
        bool gpuTimer = true;
        bool gpuParticleRenderAssist = false;

        /// PERFORMANCE offers the particle budget but never grants it: the
        /// player must accept the visual trade-off explicitly. This flag only
        /// drives the disclosure; it is never consent.
        bool particleBudgetOffer = false;

        /// Set only after a real device verification showed visual equivalence
        /// for the rendering features. Never enabled by a preset.
        bool gpuRenderingVerified = false;

        /// Thermal-aware automation. On by default: a measured thermal
        /// constraint always wins over an experiment, because that is a safety
        /// rule rather than a taste. Switching it off only widens what
        /// automation may try; it can never enable an unimplemented feature.
        bool thermalAwareAutomation = true;
    };

    // --- Decision thresholds ----------------------------------------------
    /// Frame time above this multiple of the target counts as over target.
    static constexpr double kOverTargetFactor = 1.15;
    /// Frame time above this multiple after an apply forces a rollback.
    static constexpr double kRollbackFactor = 1.45;
    /// Minimum measured samples before automation may act at all.
    static constexpr size_t kMinEvidenceSamples = 30;
    /// Consecutive over-target analysis passes before acting.
    static constexpr int kSustainedPassesRequired = 3;
    /// Analysis passes to wait after an action before considering another.
    static constexpr int kCooldownPasses = 6;
    /// Per-session caps, so automation cannot act indefinitely.
    static constexpr uint32_t kMaxActionsPerSession = 8;
    static constexpr uint32_t kMaxRollbacksPerSession = 4;

    // --- Adaptive diagnostics workload ------------------------------------
    static constexpr int kDegradedFramesForReducedWorkload = 45;
    static constexpr int kRecoveredFramesForFullWorkload = 120;
    // The position sweep is derived analysis, not a frame measurement. A slice
    // of up to 192 objects *per frame* (Beta 1) was unbounded enough work on
    // a large level to show up as frame-time overhead, so the slice is smaller
    // and the sweep runs on a bounded frame cadence instead.
    static constexpr size_t kFullRescanSlice = 48;
    static constexpr size_t kReducedRescanSlice = 16;
    static constexpr int kFullRescanFrameCadence = 4;
    static constexpr int kReducedRescanFrameCadence = 12;
    static constexpr int kFullAnalysisCadence = 10;
    static constexpr int kReducedAnalysisCadence = 25;

    OptimizationLayer() = default;
    ~OptimizationLayer() = default;

    // --- Executor ----------------------------------------------------------
    /// The executor is NOT owned and must outlive the layer. Without one the
    /// layer never reports an optimisation as applied.
    void setExecutor(OptimizationExecutor* executor) { m_executor = executor; }
    OptimizationExecutor* executor() const { return m_executor; }

    // --- Policy -----------------------------------------------------------
    void setPolicy(const Policy& policy) { m_policy = policy; }
    const Policy& policy() const { return m_policy; }
    /// Apply a preset's defaults. Custom leaves the current flags untouched.
    void setProfile(PerformanceProfile profile);
    PerformanceProfile profile() const { return m_policy.profile; }

    /// The fixed capability table. Never derived from a config flag.
    static const FeatureSpec& spec(OptimizationFeature feature);

    /// The capability's category from the fixed table. An unknown feature is
    /// Unsupported rather than being optimistically labelled an optimisation.
    static FeatureCategory category(OptimizationFeature feature);
    static const char* categoryId(FeatureCategory category);
    static const char* categoryName(FeatureCategory category);
    /// True only for GameWorkload: the categories are not interchangeable.
    static bool reducesGameWorkload(OptimizationFeature feature);
    /// True only when a real production path exists for the action. A predicate,
    /// an interface or an installed hook without a live call site is not one.
    static bool hasLiveRuntimePath(OptimizationFeature feature);

    // --- Session ----------------------------------------------------------
    /// A new level session. Drops any applied state and per-session counters;
    /// keeps the player's policy and the action history.
    void beginSession();
    /// Roll every applied optimisation back and close the session.
    void endSession();
    /// Roll back and forget everything (mod shutdown / test reset).
    void reset();

    // --- Capability checks ------------------------------------------------
    /// True when this feature is implemented AND permitted by the policy.
    bool canApply(OptimizationFeature feature) const;
    /// True when this feature is implemented, permitted by the policy AND has a
    /// real executor that can switch it on right now.
    bool canExecute(OptimizationFeature feature) const;

    /// Human-readable reason "canApply()" is false. Empty when it is true.
    std::string whyNot(OptimizationFeature feature) const;

    // --- Actuation --------------------------------------------------------
    bool apply(OptimizationFeature feature, const std::string& explanation,
               double beforeValue = 0.0, bool hasBefore = false);
    bool rollback(OptimizationFeature feature, double afterValue = 0.0,
                  bool hasAfter = false);
    /// Roll back every applied feature. Returns the number rolled back.
    size_t rollbackAll(double afterValue = 0.0, bool hasAfter = false);

    bool isApplied(OptimizationFeature feature) const;
    bool anyApplied() const;
    size_t appliedCount() const;
    /// Record id of the currently applied action for this feature, or 0.
    uint32_t recordIdFor(OptimizationFeature feature) const;

    const std::vector<ActionRecord>& history() const { return m_history; }
    const ActionRecord* lastRecord() const;

    // --- Automatic decision ----------------------------------------------
    /// Decide from measured evidence only. Applying is the caller's job: it
    /// calls apply()/rollback() with the returned feature, so the measured
    /// before/after value is recorded by the caller that has it.
    Decision evaluate(const Evidence& evidence);

    // --- Diagnostics workload --------------------------------------------
    /// Feed one observed frame interval so the workload policy can adapt.
    void observeFrame(double frameTimeMs, double targetFrameTimeMs);
    /// Feed the device thermal condition. Under real thermal pressure the
    /// diagnostics workload is reduced (it lowers only FLEET APEX's own work).
    /// Recovery follows the frame-time rule, so a single cool reading does not
    /// oscillate the cadence back and forth. No game work is touched.
    void observeThermal(const ThermalSnapshot& thermal);

    size_t diagnosticsRescanSlice() const {
        return m_workloadReduced ? kReducedRescanSlice : kFullRescanSlice;
    }
    int diagnosticsAnalysisCadence() const {
        return m_workloadReduced ? kReducedAnalysisCadence : kFullAnalysisCadence;
    }
    /// Gameplay frames between two position-sweep slices. Always >= 1.
    int diagnosticsRescanCadence() const {
        return m_workloadReduced ? kReducedRescanFrameCadence : kFullRescanFrameCadence;
    }
    bool diagnosticsReduced() const { return m_workloadReduced; }

    // --- Reporting counters ----------------------------------------------
    uint32_t actionsApplied() const { return m_actionsApplied; }
    uint32_t rollbacksPerformed() const { return m_rollbacksPerformed; }
    uint32_t sessionId() const { return m_session; }

private:
    void applyProfileDefaults(PerformanceProfile profile);
    ActionRisk riskOf(OptimizationFeature feature) const;
    void capHistory();

    Policy m_policy;
    OptimizationExecutor* m_executor = nullptr;

    bool m_applied[static_cast<size_t>(OptimizationFeature::Count)] = {};
    uint32_t m_recordIds[static_cast<size_t>(OptimizationFeature::Count)] = {};

    std::vector<ActionRecord> m_history;
    uint32_t m_nextRecordId = 1;
    uint32_t m_actionsApplied = 0;
    uint32_t m_rollbacksPerformed = 0;
    uint32_t m_session = 0;

    int m_sustainedBadPasses = 0;
    int m_cooldownPasses = 0;

    int m_degradedFrames = 0;
    int m_recoveredFrames = 0;
    bool m_workloadReduced = false;

    /// Bound on retained history, so a long session cannot grow memory.
    static constexpr size_t kMaxHistory = 64;
};

} // namespace fleetapex

#endif // FLEET_APEX_OPTIMIZATION_LAYER_H
