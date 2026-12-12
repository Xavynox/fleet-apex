#include "CPULiberationEngine.h"

#include <algorithm>

namespace fleetapex {

CPULiberationEngine::CPULiberationEngine(Profiler& profiler, LevelAnalyzer& analyzer)
    : m_profiler(profiler), m_analyzer(analyzer) {
}

void CPULiberationEngine::enable() {
    m_isActive = true;
}

void CPULiberationEngine::disable() {
    m_isActive = false;
}

bool CPULiberationEngine::isActive() const {
    return m_isActive;
}

std::vector<CPULiberationEngine::Capability> CPULiberationEngine::capabilities() const {
    std::vector<Capability> list;

    const OptimizationFeature features[] = {
        OptimizationFeature::CpuSpriteFastPath,
        OptimizationFeature::CpuParticleBudget,
        OptimizationFeature::DiagnosticsWorkload,
        OptimizationFeature::GpuBatchFilter,
        OptimizationFeature::GpuTimer,
        OptimizationFeature::GpuParticleRenderAssist,
        OptimizationFeature::GpuCompute,
    };

    for (OptimizationFeature feature : features) {
        const FeatureSpec& spec = OptimizationLayer::spec(feature);
        Capability capability;
        capability.feature = feature;
        capability.category = spec.category;
        capability.implemented = spec.implemented;
        capability.applied = m_optimization && m_optimization->isApplied(feature);
        capability.permitted = m_optimization ? m_optimization->canApply(feature) : false;
        capability.executable = m_optimization ? m_optimization->canExecute(feature) : false;
        capability.reason = m_optimization
                                ? m_optimization->whyNot(feature)
                                : std::string("no actuation layer connected");
        list.push_back(std::move(capability));
    }

    return list;
}

bool CPULiberationEngine::applyFeature(OptimizationFeature feature,
                                       const std::string& reason,
                                       double beforeValueMs, bool hasBefore) {
    if (!m_optimization) return false;
    if (!m_optimization->apply(feature, reason, beforeValueMs, hasBefore)) return false;

    if (feature == OptimizationFeature::CpuParticleBudget) {
        m_particleBudget.enabled = true;
    }
    m_optimizationHistory.push_back(std::string("applied ") +
                                    OptimizationLayer::spec(feature).id);
    return true;
}

bool CPULiberationEngine::rollbackFeature(OptimizationFeature feature,
                                          double afterValueMs, bool hasAfter) {
    if (!m_optimization) return false;
    if (!m_optimization->rollback(feature, afterValueMs, hasAfter)) return false;

    if (feature == OptimizationFeature::CpuParticleBudget) {
        m_particleBudget.enabled = false;
    }
    m_optimizationHistory.push_back(std::string("rolled back ") +
                                    OptimizationLayer::spec(feature).id);
    return true;
}

bool CPULiberationEngine::isFeatureApplied(OptimizationFeature feature) const {
    return m_optimization && m_optimization->isApplied(feature);
}

// ---------------------------------------------------------------------------
// Legacy structural analysis
// ---------------------------------------------------------------------------

std::map<std::string, bool> CPULiberationEngine::analyze() {
    std::map<std::string, bool> report;

    const auto& objects = m_analyzer.getObjects();

    auto static_objects = m_analyzer.findStaticObjects();
    auto dynamic_objects = m_analyzer.findPotentiallyCullable();

    size_t gameplay_critical = 0;
    for (const auto& obj : objects) {
        if (obj.isGameplayCritical) gameplay_critical++;
    }

    // Objects the analyzer CLASSIFIED as UI elements. This is a structural
    // classification count, NOT the number of objects visible in the viewport:
    // nothing in this engine measures what is on screen. The old name
    // (`visible_objects`) claimed a measurement that does not exist, and it fed
    // a "visibility optimization available" recommendation.
    size_t ui_element_objects = 0;
    for (const auto& obj : objects) {
        if (obj.effectCat == LevelAnalyzer::EffectCategory::UI_ELEMENT) {
            ui_element_objects++;
        }
    }

    size_t trigger_objects = 0;
    for (const auto& obj : objects) {
        if (obj.type == LevelAnalyzer::ObjectType::TRIGGER) trigger_objects++;
    }

    auto high_cost_regions = m_analyzer.getHighCostRegions(15.0);
    bool memory_pressure = m_profiler.getSnapshot().current.memoryUsageMb > 800;

    report = {
        {"redundant_processing", (static_objects.size() > 0 && dynamic_objects.size() > 0)},
        {"ui_element_objects", ui_element_objects > 1000},
        {"trigger_objects", trigger_objects > 0},
        {"static_objects", static_objects.size() > 0},
        {"dynamic_objects", dynamic_objects.size() > 0},
        {"gameplay_critical", gameplay_critical > 0},
        {"memory_pressure", memory_pressure},
        {"high_cost_regions", high_cost_regions.size() > 0},
        // Structural derivations. These are observations about the ingested
        // level, not proof that a safe game-engine change exists.
        {"can_pool_objects", static_objects.size() > 50},
        {"can_cache_static", static_objects.size() > 0},
        {"needs_processing_reduction", dynamic_objects.size() > 10000},
        {"can_preprocess", high_cost_regions.size() > 0},
        // No visibility measurement exists in this build, so a classification
        // count can never justify a visibility optimization. Both stay false
        // until a real measurement source is verified -- inventing one from an
        // object classification is exactly the mistake this revision removes.
        {"visibility_measured", false},
        {"can_optimize_visibility", false},
        {"can_optimize_triggers", false},
        {"actionable_optimization", actionableOptimizationAvailable()}
    };

    return report;
}

std::vector<CPULiberationEngine::CPULiberationAction>
CPULiberationEngine::generateOptimizationActions() {
    // EMPTY BY CONSTRUCTION. The historical structural suggestions (pooling,
    // static caching, reduced processing, preprocessing, visibility and trigger
    // "optimisation") are heuristics over level structure. None of them has a
    // game-side executor, and several would change gameplay state. Returning
    // them made the interface list optimizations that executeAction() refuses,
    // which is a false representation of what the mod can do.
    //
    // The real actions are the capability-table entries with a GameWorkload
    // category and a live runtime path (see OptimizationLayer::spec /
    // hasLiveRuntimePath). They are applied through the executor, never through
    // this legacy list.
    return {};
}

bool CPULiberationEngine::actionableOptimizationAvailable() const {
    if (!m_optimization) return false;

    const OptimizationFeature features[] = {
        OptimizationFeature::CpuSpriteFastPath,
        OptimizationFeature::CpuParticleBudget,
    };
    for (OptimizationFeature feature : features) {
        if (!OptimizationLayer::reducesGameWorkload(feature)) continue;
        if (m_optimization->canExecute(feature)) return true;
    }
    return false;
}

bool CPULiberationEngine::executeAction(CPULiberationAction action) {
    (void)action;

    // NOT IMPLEMENTED. These are structural changes to the game's own object
    // processing; applying one needs game-specific proof this stage does not
    // have. Reporting false is honest: nothing was changed.
    return false;
}

bool CPULiberationEngine::executeActions(const std::vector<CPULiberationAction>& actions) {
    bool appliedAny = false;
    for (CPULiberationAction action : actions) {
        if (executeAction(action)) appliedAny = true;
    }
    // No legacy action is implemented, so this can only ever be false.
    return appliedAny;
}

std::vector<std::string> CPULiberationEngine::getOptimizationHistory() const {
    return m_optimizationHistory;
}

std::string CPULiberationEngine::getStatus() const {
    // States implemented features truthfully, and keeps the legacy structural
    // actions explicitly labelled NOT IMPLEMENTED.
    const FeatureSpec& fastPath = OptimizationLayer::spec(OptimizationFeature::CpuSpriteFastPath);
    std::string status = std::string("IMPLEMENTED: ") + fastPath.id;

    // Platform truth: the creation hook exists on macOS and iOS, where the
    // binding has a real address, and is unavailable on Android/Windows. Being
    // compiled is not the same as being applied; only the actuation layer's
    // executor-confirmed state is reported as APPLIED.
    const bool budgetApplied =
        m_optimization != nullptr &&
        m_optimization->isApplied(OptimizationFeature::CpuParticleBudget);
    status += budgetApplied
                  ? "; particle budget APPLIED (executor-confirmed)"
                  : "; particle budget NOT APPLIED (off by default, explicit "
                    "consent required; unavailable on Android and Windows)";

    if (m_optimization && m_optimization->diagnosticsReduced()) {
        status += "; diagnostics workload REDUCED";
    } else {
        status += "; diagnostics workload full";
    }

    status += "; legacy structural actions NOT IMPLEMENTED (removed from the "
              "actionable list: no game-side executor exists)";
    return status;
}

} // namespace fleetapex
