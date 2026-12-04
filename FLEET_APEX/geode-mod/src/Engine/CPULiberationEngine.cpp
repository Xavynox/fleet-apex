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

    size_t visible_objects = 0;
    for (const auto& obj : objects) {
        if (obj.effectCat == LevelAnalyzer::EffectCategory::UI_ELEMENT) {
            visible_objects++;
        }
    }

    auto high_cost_regions = m_analyzer.getHighCostRegions(15.0);
    bool memory_pressure = m_profiler.getSnapshot().current.memoryUsageMb > 800;

    report = {
        {"redundant_processing", (static_objects.size() > 0 && dynamic_objects.size() > 0)},
        {"visibility_checks", visible_objects > 1000},
        {"static_objects", static_objects.size() > 0},
        {"dynamic_objects", dynamic_objects.size() > 0},
        {"gameplay_critical", gameplay_critical > 0},
        {"memory_pressure", memory_pressure},
        {"high_cost_regions", high_cost_regions.size() > 0},
        {"can_pool_objects", static_objects.size() > 50},
        {"can_cache_static", static_objects.size() > 0},
        {"needs_processing_reduction", dynamic_objects.size() > 10000},
        {"can_preprocess", high_cost_regions.size() > 0},
        {"can_optimize_visibility", visible_objects > 500},
        {"can_optimize_triggers", std::count_if(objects.begin(), objects.end(),
                         [](const auto& obj) { return obj.type == LevelAnalyzer::ObjectType::TRIGGER; }) > 0}
    };

    return report;
}

std::vector<CPULiberationEngine::CPULiberationAction>
CPULiberationEngine::generateOptimizationActions() {
    std::vector<CPULiberationAction> actions;

    if (!m_isActive) return actions;

    auto analysis = analyze();

    if (analysis["can_pool_objects"]) {
        actions.push_back(CPULiberationAction::INCREASE_OBJECT_POOLING);
    }
    if (analysis["can_cache_static"]) {
        actions.push_back(CPULiberationAction::STATIC_CACHING);
    }
    if (analysis["needs_processing_reduction"]) {
        actions.push_back(CPULiberationAction::REDUCE_REDUNDANT_PROCESSING);
    }
    if (analysis["can_preprocess"]) {
        actions.push_back(CPULiberationAction::SAFE_PREPROCESSING);
    }
    if (analysis["can_optimize_visibility"]) {
        actions.push_back(CPULiberationAction::OPTIMIZE_VISIBILITY_CHECKS);
        actions.push_back(CPULiberationAction::OPTIMIZE_VISIBILITY_SCANS);
    }
    if (analysis["can_optimize_triggers"]) {
        actions.push_back(CPULiberationAction::OPTIMIZE_TRIGGER_PROCESSING);
    }

    return actions;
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

    status += "; legacy structural actions NOT IMPLEMENTED";
    return status;
}

} // namespace fleetapex
