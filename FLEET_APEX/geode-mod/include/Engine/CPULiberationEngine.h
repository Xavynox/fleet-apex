/**
 * FLEET APEX v0.5 - CPU Liberation Engine
 *
 * IMPLEMENTED: two real, reversible CPU-side optimisations, coordinated with
 * the shared OptimizationLayer:
 *
 *   1. Sprite draw fast-path (CpuSpriteFastPath). A sprite whose draw provably
 *      cannot produce a pixel is not drawn. No visual change, no object state
 *      change, enabled by default.
 *   2. Particle allocation budget (CpuParticleBudget). A newly created particle
 *      system may allocate at most the configured number of particles, applied
 *      BEFORE its buffers are allocated. Reduces visual density, so it is
 *      opt-in and reports its trade-off.
 *
 * Adaptive diagnostics workload (DiagnosticsWorkload) lives here too: it reduces
 * only FLEET APEX's own analysis cadence and position-rescan slice when frame
 * intervals deteriorate, and restores them when performance recovers. It is
 * labelled a diagnostics workload policy, never an FPS guarantee.
 *
 * ---------------------------------------------------------------------------
 * WHAT IS STILL NOT IMPLEMENTED
 * ---------------------------------------------------------------------------
 * The legacy structural actions (object pooling, static caching, reduced
 * processing, preprocessing, visibility/trigger "optimisation" of the game's own
 * objects) remain NOT IMPLEMENTED. `executeAction()` / `executeActions()` still
 * report failure and change nothing, and v0.7.7 phase 3 removed them from
 * `generateOptimizationActions()`: publishing a list of proposals the executor
 * refuses presented unavailable optimizations as candidates. The only
 * actionable entries are the capability-table features with a live runtime path.
 *
 * `analyze()` reports structural observations only. It measures no visibility,
 * so no visibility optimization is ever derived from it.
 *
 * The engine never skips a GameObject update, a trigger, input, physics,
 * collision, player movement or a gameplay-critical animation.
 *
 * ---------------------------------------------------------------------------
 * THREADING
 * ---------------------------------------------------------------------------
 * Engine thread only, matching Profiler / LevelAnalyzer.
 */

#ifndef FLEET_APEX_CPU_LIBERATION_ENGINE_H
#define FLEET_APEX_CPU_LIBERATION_ENGINE_H

#include "Profiler.h"
#include "LevelAnalyzer.h"
#include "OptimizationLayer.h"
#include "ParticleBudget.h"
#include "RenderFilter.h"

#include <cstdint>
#include <map>
#include <string>
#include <vector>

namespace fleetapex {

class CPULiberationEngine {
public:
    /// Object types for classification (legacy structural analysis).
    enum class ObjectType {
        PLAYER, CUBE, SPHERE, UFO, WALKER, SHIP, BALL, DIAMOND, ORB, TRIGGER, OTHER
    };

    /// Legacy structural proposals. NONE is retained for compatibility.
    enum class CPULiberationAction {
        NONE, INCREASE_OBJECT_POOLING, STATIC_CACHING, REDUCE_REDUNDANT_PROCESSING,
        SAFE_PREPROCESSING, OPTIMIZE_VISIBILITY_CHECKS, BATCH_SIMILAR_OPERATIONS,
        DELAY_NON_CRITICAL_UPDATES, OPTIMIZE_VISIBILITY_SCANS, OPTIMIZE_TRIGGER_PROCESSING
    };

    /// One feature's real status, read from the capability table, the player's
    /// policy and the actuation layer.
    struct Capability {
        OptimizationFeature feature = OptimizationFeature::CpuSpriteFastPath;
        /// What the capability is: a game-workload optimisation, a FLEET APEX
        /// overhead control, instrumentation, or unsupported. Never inferred
        /// from a config flag.
        FeatureCategory category = FeatureCategory::Unsupported;
        /// True when actuation code exists for the feature.
        bool implemented = false;
        /// True when the policy permits applying it now.
        bool permitted = false;
        /// True when the execution layer can really switch it on now (the
        /// executor exists and the capability is available on this build).
        /// Kept separate from `permitted`, because a policy may allow a
        /// feature that this build cannot execute, and reporting it as
        /// AVAILABLE would contradict the status rows.
        bool executable = false;
        /// True when the actuation layer reports it applied.
        bool applied = false;
        std::string reason;
    };

private:
    Profiler& m_profiler;
    LevelAnalyzer& m_analyzer;
    OptimizationLayer* m_optimization = nullptr;   // not owned

    bool m_isActive = false;
    ParticleBudgetConfig m_particleBudget;
    /// Cumulative diagnostics. They are incremented once per particle-system
    /// creation that was actually clamped, never per frame. Saturating addition
    /// keeps a very long session from wrapping them.
    uint64_t m_particleBudgetApplications = 0;
    uint64_t m_particleBudgetRequestedTotal = 0;
    uint64_t m_particleBudgetEffectiveTotal = 0;
    float m_clipMargin = kDefaultClipMargin;
    std::vector<std::string> m_optimizationHistory;

public:
    /// Saturating addition for the cumulative diagnostics counters, so a very
    /// long session cannot wrap them. Exposed so the boundary is testable.
    static uint64_t saturatingAdd(uint64_t value, uint64_t add) {
        return (add > UINT64_MAX - value) ? UINT64_MAX : value + add;
    }

    CPULiberationEngine(Profiler& profiler, LevelAnalyzer& analyzer);
    ~CPULiberationEngine() = default;

    void enable();
    void disable();
    bool isActive() const;

    /// The actuation layer is NOT owned and must outlive this engine.
    void setOptimizationLayer(OptimizationLayer* layer) { m_optimization = layer; }
    OptimizationLayer* optimizationLayer() const { return m_optimization; }

    /// True: safe sprite draw fast-path and particle budget actuation exist.
    bool isImplemented() const { return true; }
    static const char* implementationStatus() {
        return "SAFE FAST-PATH IMPLEMENTED (particle budget optional, adaptive "
               "diagnostics workload included)";
    }

    // --- Capability reporting ---------------------------------------------
    std::vector<Capability> capabilities() const;
    bool applyFeature(OptimizationFeature feature, const std::string& reason,
                      double beforeValueMs = 0.0, bool hasBefore = false);
    bool rollbackFeature(OptimizationFeature feature, double afterValueMs = 0.0,
                         bool hasAfter = false);
    bool isFeatureApplied(OptimizationFeature feature) const;

    // --- Particle budget ---------------------------------------------------
    void setParticleBudget(const ParticleBudgetConfig& config) {
        m_particleBudget = config;
        m_particleBudget.maxParticles = sanitiseParticleBudgetCap(config.maxParticles);
    }
    const ParticleBudgetConfig& particleBudget() const { return m_particleBudget; }

    // Diagnostics: how often the budget actually clamped a request. Incremented
    // only when the effective count differs from the request, so it stays
    // bounded by the number of particle systems created, not by frames.
    void recordParticleBudget(size_t requested, size_t effective) {
        m_particleBudgetApplications = saturatingAdd(m_particleBudgetApplications, 1);
        m_particleBudgetRequestedTotal =
            saturatingAdd(m_particleBudgetRequestedTotal, static_cast<uint64_t>(requested));
        m_particleBudgetEffectiveTotal =
            saturatingAdd(m_particleBudgetEffectiveTotal, static_cast<uint64_t>(effective));
    }
    uint64_t particleBudgetApplications() const { return m_particleBudgetApplications; }
    uint64_t particleBudgetRequestedTotal() const { return m_particleBudgetRequestedTotal; }
    uint64_t particleBudgetEffectiveTotal() const { return m_particleBudgetEffectiveTotal; }
    /// The count the caller may allocate: the request after the budget. Applied
    /// before the particle buffers are allocated.
    size_t budgetParticleCount(size_t requested) const {
        return applyParticleBudget(requested, m_particleBudget);
    }
    bool particleBudgetChangesVisuals(size_t requested) const {
        return particleBudgetReducesDensity(requested, m_particleBudget);
    }

    // --- Batch clip margin (used by the GPU filter, stored here) ------------
    void setClipMargin(float margin) {
        m_clipMargin = (isFinite(margin) && margin >= 0.f) ? margin : kDefaultClipMargin;
    }
    float clipMargin() const { return m_clipMargin; }

    // --- Level analysis -----------------------------------------------------
    /// Bounded observations about the ingested level. Every entry is a
    /// DERIVED statistic, not a measurement of the running frame: e.g.
    /// `ui_element_objects` counts objects the analyzer classified as UI, and
    /// says nothing about what is on screen. `visibility_measured` is always
    /// false because no visibility measurement exists.
    std::map<std::string, bool> analyze();
    /// Empty: no structural action has an actuation path, and publishing a
    /// list of proposals the executor would refuse made the interface look as
    /// though those optimizations were available.
    std::vector<CPULiberationAction> generateOptimizationActions();
    /// Always false: the legacy structural actions have no actuation path.
    bool executeAction(CPULiberationAction action);
    bool executeActions(const std::vector<CPULiberationAction>& actions);

    /// True only when at least one real game-workload action is implemented AND
    /// its executor can switch it on now. Used by the dashboard to avoid
    /// offering a list that contains nothing actionable.
    bool actionableOptimizationAvailable() const;

    std::vector<std::string> getOptimizationHistory() const;
    std::string getStatus() const;
};

} // namespace fleetapex

#endif // FLEET_APEX_CPU_LIBERATION_ENGINE_H
