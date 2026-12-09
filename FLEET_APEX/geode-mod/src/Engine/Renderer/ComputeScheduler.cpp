#include "Engine/Renderer/ComputeScheduler.h"

namespace fleetapex {
namespace renderer {

const char* executionPathName(ExecutionPath path) {
    switch (path) {
        case ExecutionPath::Vanilla: return "VANILLA RENDERER";
        case ExecutionPath::CpuCustom: return "CPU CUSTOM RENDERER";
        case ExecutionPath::GpuCompute: return "GPU COMPUTE RENDERER";
    }
    return "VANILLA RENDERER";
}

void ComputeScheduler::reset() {
    m_lastPath = ExecutionPath::Vanilla;
    m_hasDecided = false;
    m_gpuDisabled = false;
    m_consecutiveGpuFailures = 0;
    m_framesSinceChange = 0;
    m_stats = SchedulerStats();
}

void ComputeScheduler::switchTo(ExecutionPath path) {
    if (m_hasDecided && path == m_lastPath) return;
    if (m_hasDecided) {
        ++m_stats.pathChanges;
        m_framesSinceChange = 0;
    }
    m_lastPath = path;
    m_hasDecided = true;
}

ExecutionPath ComputeScheduler::decide(const SchedulerInput& input) {
    ++m_stats.framesConsidered;
    ++m_framesSinceChange;

    if (input.gpuFailedThisFrame) {
        ++m_stats.gpuFailures;
        ++m_consecutiveGpuFailures;
        if (m_consecutiveGpuFailures >= m_config.failureLimit) {
            // Repeated failure is evidence the path is unhealthy on this device,
            // so it stays off until an explicit reset.
            m_gpuDisabled = true;
        }
    } else if (m_lastPath == ExecutionPath::GpuCompute) {
        m_consecutiveGpuFailures = 0;
    }

    const ExecutionPath safePath =
        input.cpuCustomImplemented ? ExecutionPath::CpuCustom : ExecutionPath::Vanilla;

    // 1. A correctness or lifecycle hazard outranks performance, always.
    if (m_gpuDisabled || !input.gpuAvailable || !input.gpuPipelineReady ||
        input.gpuFailedThisFrame || input.gpuSlotBusy || input.resyncRequired) {
        switchTo(safePath);
        return m_lastPath;
    }

    // 2. Thermal pressure: prefer the path that is verified to be safe. The CPU
    //    custom path is not yet device-verified, so vanilla is the answer.
    if (input.thermalConstrained) {
        // The GPU was available and eligible, so this frame is a thermal
        // fallback even when the previous path was already the CPU.
        ++m_stats.thermalFallbacks;
        switchTo(ExecutionPath::Vanilla);
        return m_lastPath;
    }

    // 3. Workload gate with hysteresis. A change is also held for the minimum
    //    observation period so one frame cannot flip ownership.
    const float ratio = m_lastPath == ExecutionPath::GpuCompute ? m_config.leaveGpuRatio
                                                               : m_config.enterGpuRatio;
    const double threshold = static_cast<double>(m_config.gpuBreakEvenQuads) * ratio;
    const bool largeEnough = static_cast<double>(input.eligibleQuads) >= threshold;

    if (!largeEnough) {
        if (input.eligibleQuads > 0 && m_lastPath != ExecutionPath::GpuCompute) {
            ++m_stats.smallWorkloadFallbacks;
        }
        switchTo(safePath);
        return m_lastPath;
    }

    const bool mayUpgrade = m_lastPath == ExecutionPath::GpuCompute ||
                            m_framesSinceChange >= m_config.minObservationFrames ||
                            !m_hasDecided;
    if (!mayUpgrade) {
        return m_lastPath;
    }

    switchTo(ExecutionPath::GpuCompute);
    return m_lastPath;
}

} // namespace renderer
} // namespace fleetapex
