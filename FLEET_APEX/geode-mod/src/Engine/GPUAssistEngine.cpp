#include "GPUAssistEngine.h"

namespace fleetapex {

GPUAssistEngine::GPUAssistEngine(Profiler& profiler, LevelAnalyzer& analyzer)
    : m_profiler(profiler), m_analyzer(analyzer) {
}

void GPUAssistEngine::enable() {
    m_isActive = true;
    // Enabling records a configuration flag. Every actuation still goes
    // through the capability check, so this cannot create a capability.
}

void GPUAssistEngine::disable() {
    m_isActive = false;
}

bool GPUAssistEngine::isActive() const {
    return m_isActive;
}

GPUAssistEngine::FilterResult GPUAssistEngine::filterBatch(
    const std::vector<Bounds2D>& quads, const Viewport& viewport,
    RenderFilterBudget& budget, float clipMargin) const {
    FilterResult result;

    if (!viewport.valid) return result;

    for (const Bounds2D& quad : quads) {
        // Strict per-frame budget: once spent, the caller must fall back to the
        // stock path for the rest of the frame.
        if (!budget.tryAcquire()) {
            result.budgetLimited = true;
            break;
        }
        ++result.examined;
        if (batchQuadCanSkip(quad, viewport, clipMargin)) {
            ++result.skippable;
            budget.recordSkipped();
        }
    }

    return result;
}

bool GPUAssistEngine::filterActivationAllowed() const {
    return m_optimization != nullptr &&
           m_optimization->canApply(OptimizationFeature::GpuBatchFilter);
}

bool GPUAssistEngine::gpuTimeAvailable() const {
    return m_timerRing != nullptr && m_timerRing->available();
}

std::vector<GPUAssistEngine::Capability> GPUAssistEngine::capabilities() const {
    std::vector<Capability> list;

    const OptimizationFeature features[] = {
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
        capability.reason = m_optimization
                                ? m_optimization->whyNot(feature)
                                : std::string("no actuation layer connected");
        list.push_back(std::move(capability));
    }

    return list;
}

bool GPUAssistEngine::applyFeature(OptimizationFeature feature,
                                    const std::string& reason,
                                    double beforeValueMs, bool hasBefore) {
    if (!m_optimization) return false;
    if (!m_optimization->apply(feature, reason, beforeValueMs, hasBefore)) return false;
    m_history.push_back(std::string("applied ") + OptimizationLayer::spec(feature).id);
    return true;
}

bool GPUAssistEngine::rollbackFeature(OptimizationFeature feature,
                                       double afterValueMs, bool hasAfter) {
    if (!m_optimization) return false;
    if (!m_optimization->rollback(feature, afterValueMs, hasAfter)) return false;
    m_history.push_back(std::string("rolled back ") + OptimizationLayer::spec(feature).id);
    return true;
}

GPUAssistEngine::ComputeBackendStatus GPUAssistEngine::computeBackendStatus() {
    ComputeBackendStatus status;

    // Why no compute backend exists, stated as source-level fact rather than as
    // a hardware capability claim:
    //
    //  1. Geometry Dash 2.2081 renders through cocos2d-x's GLES2-class path. A
    //     GLES2 context has no compute shaders at all, so "the GPU supports
    //     compute" would say nothing about the context the game actually owns.
    //  2. Reaching a compute-capable API would mean either changing the game's
    //     renderer or creating a second GL/Vulkan context. Both are forbidden
    //     here: no verified interop, ownership and synchronisation path exists
    //     in the Geode 5.11.1 binding, and a second context on a 2021 mobile GPU
    //     can cost more than the work it offloads.
    //  3. Even with a backend, no CPU workload in this tree has been proven
    //     parallel, GPU-shaped and safe to move off the gameplay thread.
    //
    // Therefore: no probe, no program, no dispatch, and no performance claim.
    // The v0.7.7 report uses the matching conclusion string verbatim.
    status.computeAvailable = false;
    status.backendProbed = false;
    status.workloadOffloaded = false;
    status.conclusion = "GPU COMPUTE UNSUPPORTED BY ACTIVE GAME CONTEXT";
    status.reason =
        "the game renders through a GLES2-class cocos2d-x context, which has no "
        "compute shaders; switching backends or adding a second context would "
        "need verified interop that this binding does not provide, and no CPU "
        "workload here has been proven safe to offload";
    return status;
}

std::vector<GPUAssistEngine::GPUOffloadCandidate> GPUAssistEngine::analyze() {
    // No candidate: an offload needs a verified GPU-side path, which this
    // build does not have. The empty result means "no verifiable candidate",
    // not "nothing to optimise".
    return {};
}

bool GPUAssistEngine::executeCandidate(GPUOffloadCandidate) {
    return false;
}

std::vector<std::string> GPUAssistEngine::getHistory() const {
    return m_history;
}

std::string GPUAssistEngine::getStatus() const {
    std::string status = implementationStatus();

    const bool batchApplied =
        m_optimization && m_optimization->isApplied(OptimizationFeature::GpuBatchFilter);
    const bool timerApplied =
        m_optimization && m_optimization->isApplied(OptimizationFeature::GpuTimer);

    status += "; batch filter ";
    status += batchApplied ? "APPLIED" : "not active (no live render path)";
    status += "; GPU timer ";
    status += timerApplied && gpuTimeAvailable() ? "ACTIVE" : "unavailable";
    status += "; GPU compute ";
    status += computeBackendStatus().conclusion;
    return status;
}

void GPUAssistEngine::clearHistory() {
    m_history.clear();
}

} // namespace fleetapex
