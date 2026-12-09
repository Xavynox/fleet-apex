/**
 * FLEET APEX v0.7.8 - Hybrid CPU/GPU scheduler
 *
 * A GPU dispatch is not free. This scheduler picks one execution path per frame
 * from measured inputs and a bounded, validated device profile:
 *
 *   Vanilla    the original game renderer. Always the safe answer.
 *   CpuCustom  FLEET's CPU reference pipeline.
 *   GpuCompute the GLES 3.1 compute pipeline.
 *
 * Rules:
 *   - a resynchronization requirement, a failed pipeline, a busy in-flight slot
 *     or thermal pressure sends the frame to a SAFE path, never to a partial one;
 *   - a tiny workload stays on the CPU (no dispatch merely because compute is
 *     available);
 *   - switching uses hysteresis and a minimum observation period, so a single
 *     slow frame cannot move ownership;
 *   - three consecutive GPU failures disable the GPU path until reset;
 *   - the GPU is never inferred to have "headroom" without a real timing source.
 *
 * The break-even value is a device-profile INPUT, not a hardcoded core count.
 */

#ifndef FLEET_APEX_COMPUTE_SCHEDULER_H
#define FLEET_APEX_COMPUTE_SCHEDULER_H

#include "RenderTypes.h"

#include <cstdint>

namespace fleetapex {
namespace renderer {

enum class ExecutionPath : uint8_t {
    Vanilla = 0,
    CpuCustom = 1,
    GpuCompute = 2
};

const char* executionPathName(ExecutionPath path);

struct SchedulerConfig {
    /// Quads below this count never pay for a dispatch. It is set from a device
    /// profile; the default is the conservative starting value for a low-end
    /// mobile GPU, not a measurement.
    size_t gpuBreakEvenQuads = 1200;
    /// Hysteresis: leave the GPU only below breakEven * this.
    float leaveGpuRatio = 0.75f;
    /// Hysteresis: enter the GPU only above breakEven * this.
    float enterGpuRatio = 1.20f;
    /// Frames to wait after a path change before considering another one.
    uint32_t minObservationFrames = 45;
    /// Consecutive failures that disable the GPU path.
    uint32_t failureLimit = 3;
};

struct SchedulerInput {
    size_t eligibleQuads = 0;
    bool cpuCustomImplemented = false;
    bool gpuAvailable = false;
    bool gpuPipelineReady = false;
    bool gpuFailedThisFrame = false;
    bool gpuSlotBusy = false;
    bool thermalConstrained = false;
    bool resyncRequired = false;
};

struct SchedulerStats {
    uint64_t framesConsidered = 0;
    uint64_t vanillaFrames = 0;
    uint64_t cpuFrames = 0;
    uint64_t gpuFrames = 0;
    uint64_t gpuFailures = 0;
    uint64_t thermalFallbacks = 0;
    uint64_t smallWorkloadFallbacks = 0;
    uint64_t pathChanges = 0;
};

class ComputeScheduler {
public:
    explicit ComputeScheduler(const SchedulerConfig& config = SchedulerConfig())
        : m_config(config) {}

    ExecutionPath decide(const SchedulerInput& input);

    /// A frame finished on `path`; cancels the observation hold.
    void observeFrameEnd() { m_framesSinceChange = 0; }

    void reset();
    void setConfig(const SchedulerConfig& config) { m_config = config; }
    const SchedulerConfig& config() const { return m_config; }

    ExecutionPath currentPath() const { return m_lastPath; }
    bool gpuDisabled() const { return m_gpuDisabled; }
    uint32_t consecutiveGpuFailures() const { return m_consecutiveGpuFailures; }
    const SchedulerStats& stats() const { return m_stats; }

private:
    void switchTo(ExecutionPath path);

    SchedulerConfig m_config;
    ExecutionPath m_lastPath = ExecutionPath::Vanilla;
    bool m_hasDecided = false;
    bool m_gpuDisabled = false;
    uint32_t m_consecutiveGpuFailures = 0;
    uint32_t m_framesSinceChange = 0;
    SchedulerStats m_stats;
};

} // namespace renderer
} // namespace fleetapex

#endif // FLEET_APEX_COMPUTE_SCHEDULER_H
