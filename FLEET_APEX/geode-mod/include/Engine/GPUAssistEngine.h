/**
 * FLEET APEX v0.5 - GPU Assist Engine
 *
 * IMPLEMENTED, conservatively:
 *
 *   1. Batch render filter (GpuBatchFilter). A pure, independently testable
 *      predicate over quad bounds and the clipped viewport, with a strict
 *      per-frame processing budget. Counting candidates never mutates the
 *      atlas. ACTIVATING it against a live CCSpriteBatchNode needs a verified
 *      vertex-buffer path, which this build does not have, so activation is
 *      refused until `gpuRenderingVerified` is set after device testing.
 *   2. GPU timer queries (GpuTimer). An asynchronous query ring over a
 *      pluggable backend. Reports unavailable when the platform has no timer
 *      support, and never blocks on the GPU.
 *   3. Particle render assist (GpuParticleRenderAssist). A render-only skip
 *      predicate for particle systems whose bounds cannot reach the viewport.
 *      Simulation, emission and motion continue; activation needs device
 *      verification.
 *
 * ---------------------------------------------------------------------------
 * NOT IMPLEMENTED
 * ---------------------------------------------------------------------------
 *   - GPU compute filtering: no verified compute-shader path exists on the
 *     supported platforms, so `GpuCompute` can never be applied.
 *   - Any dynamic-resolution or render-target replacement: there is no verified
 *     safe engine interface for it.
 *
 * `analyze()` still returns no offload candidate: an offload requires a real
 * GPU-side path that has been verified, and this build has none.
 */

#ifndef FLEET_APEX_GPU_ASSIST_ENGINE_H
#define FLEET_APEX_GPU_ASSIST_ENGINE_H

#include <cstdint>
#include <string>
#include <vector>

#include "GpuTimer.h"
#include "OptimizationLayer.h"
#include "RenderFilter.h"

namespace fleetapex {

class Profiler;
class LevelAnalyzer;

class GPUAssistEngine {
public:
    enum class GPUAssistAction {
        NONE, STATIC_BATCHING, INSTANCING, GPU_PARTICLES, SHADER_EFFECTS,
        BACKGROUND_ANIMATION, VISUAL_TRANSFORMATIONS, REDUCE_CPU_SUBMISSION,
        STATIC_SCENE_REPRESENTATION
    };

    struct GPUOffloadCandidate {
        std::vector<int32_t> objectIds;
        GPUAssistAction action = GPUAssistAction::NONE;
        double estimatedCpuReductionMs = 0.0;
        double estimatedGpuIncreaseMs = 0.0;
        double riskLevel = 0.0;
        bool safetyPassed = false;
        std::string description;
    };

    struct Capability {
        OptimizationFeature feature = OptimizationFeature::GpuBatchFilter;
        /// The fixed-table category. GPU timing is Measurement, compute is
        /// Unsupported, and neither is ever presented as an optimisation.
        FeatureCategory category = FeatureCategory::Unsupported;
        bool implemented = false;
        bool permitted = false;
        bool applied = false;
        std::string reason;
    };

    /// The result of one bounded filter pass. Counts only; the atlas is never
    /// modified by this build.
    struct FilterResult {
        uint64_t examined = 0;
        uint64_t skippable = 0;
        /// True when the per-frame budget stopped the pass early.
        bool budgetLimited = false;
    };

    /// What the running game context can actually do, as opposed to what the
    /// device might advertise in a data sheet. Nothing here is probed at
    /// runtime yet: an unprobed backend is reported as unavailable, never as
    /// "probably supported".
    struct ComputeBackendStatus {
        /// True only when a compute-capable backend is reachable from the
        /// game's own render context and a program has been compiled. Always
        /// false in this build.
        bool computeAvailable = false;
        /// True when the game context was actually queried for compute
        /// support. Also false: no probe exists, so nothing may be claimed.
        bool backendProbed = false;
        /// True when a workload has been identified and offloaded. There is no
        /// verified CPU workload here, so this stays false.
        bool workloadOffloaded = false;
        /// One of the v0.7.7 phase-3 conclusions.
        const char* conclusion = "GPU COMPUTE UNSUPPORTED BY ACTIVE GAME CONTEXT";
        /// The exact source-level reason, so the dashboard does not paraphrase.
        const char* reason = nullptr;
    };

    /// Read-only report of the compute backend. Pure and static, so the
    /// capability claim is unit-testable on a host compiler.
    static ComputeBackendStatus computeBackendStatus();

private:
    Profiler& m_profiler;
    LevelAnalyzer& m_analyzer;
    OptimizationLayer* m_optimization = nullptr;   // not owned
    GpuTimerRing* m_timerRing = nullptr;          // not owned
    bool m_isActive = false;
    std::vector<std::string> m_history;

public:
    GPUAssistEngine(Profiler& profiler, LevelAnalyzer& analyzer);
    ~GPUAssistEngine() = default;

    void enable();
    void disable();
    bool isActive() const;

    void setOptimizationLayer(OptimizationLayer* layer) { m_optimization = layer; }
    OptimizationLayer* optimizationLayer() const { return m_optimization; }

    /// The timer ring is NOT owned and must outlive this engine.
    void setTimerRing(GpuTimerRing* ring) { m_timerRing = ring; }
    GpuTimerRing* timerRing() const { return m_timerRing; }

    /// True: the batch filter and the GPU timer are implemented.
    bool isImplemented() const { return true; }
    static const char* implementationStatus() {
        return "BATCH FILTER PREDICATE + GPU TIMER RING IMPLEMENTED (no live "
               "render path, no timer backend); GPU COMPUTE NOT IMPLEMENTED "
               "(GPU COMPUTE UNSUPPORTED BY ACTIVE GAME CONTEXT)";
    }

    // --- Batch render filter ----------------------------------------------
    /// Count skippable quads within a strict per-frame budget. Never mutates
    /// the atlas and never writes to a node.
    FilterResult filterBatch(const std::vector<Bounds2D>& quads,
                             const Viewport& viewport, RenderFilterBudget& budget,
                             float clipMargin) const;

    /// True only when the filter may actually replace the draw path: the
    /// actuation layer must permit it, which requires the device-verification
    /// flag.
    bool filterActivationAllowed() const;

    // --- GPU timing --------------------------------------------------------
    /// True only when a connected ring has real timer support.
    bool gpuTimeAvailable() const;

    // --- Capability reporting ---------------------------------------------
    std::vector<Capability> capabilities() const;
    bool applyFeature(OptimizationFeature feature, const std::string& reason,
                      double beforeValueMs = 0.0, bool hasBefore = false);
    bool rollbackFeature(OptimizationFeature feature, double afterValueMs = 0.0,
                         bool hasAfter = false);

    // --- Legacy API --------------------------------------------------------
    /// Empty by construction: an offload candidate requires a verified
    /// GPU-side path, and this build has none.
    std::vector<GPUOffloadCandidate> analyze();
    bool executeCandidate(GPUOffloadCandidate candidate);
    std::vector<std::string> getHistory() const;
    std::string getStatus() const;
    void clearHistory();
};

} // namespace fleetapex

#endif // FLEET_APEX_GPU_ASSIST_ENGINE_H
