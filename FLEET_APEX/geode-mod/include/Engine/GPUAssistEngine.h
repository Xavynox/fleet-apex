/**
 * FLEET APEX v0.4 - GPU Assist Engine Header
 *
 * STATUS: NOT IMPLEMENTED. No GPU-side optimization exists in this stage, and
 * none can exist until a platform / rendering-pipeline feasibility audit has been
 * done (see docs/DESIGN.md, Stage 6).
 *
 * The engine therefore reports its status explicitly instead of returning an
 * empty analysis that could be mistaken for a working, "nothing to do" result:
 * `isImplemented()` is false, `implementationStatus()` says why, and `analyze()`
 * returns no candidates because no candidate can currently be verified - not
 * because level content was found to be safe to offload.
 */

#ifndef FLEET_APEX_GPU_ASSIST_ENGINE_H
#define FLEET_APEX_GPU_ASSIST_ENGINE_H

#include <cstdint>
#include <memory>
#include <vector>
#include <string>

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

private:
    Profiler& m_profiler;
    LevelAnalyzer& m_analyzer;
    bool m_isActive = false;
    std::vector<std::string> m_history;

public:
    GPUAssistEngine(Profiler& profiler, LevelAnalyzer& analyzer);
    ~GPUAssistEngine() = default;

    void enable();
    void disable();
    bool isActive() const;

    /// False: no GPU-side feature is implemented. Enabling the engine records a
    /// configuration flag; it does not create a capability.
    bool isImplemented() const { return false; }
    static const char* implementationStatus() {
        return "NOT IMPLEMENTED (no platform/API feasibility audit yet)";
    }

    /// Empty by construction: candidates are only produced by a real offload
    /// path, which does not exist in this stage.
    std::vector<GPUOffloadCandidate> analyze();
    bool executeCandidate(GPUOffloadCandidate candidate);
    std::vector<std::string> getHistory() const;
    std::string getStatus() const;
    void clearHistory();
};

} // namespace fleetapex

#endif // FLEET_APEX_GPU_ASSIST_ENGINE_H
