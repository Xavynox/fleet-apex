/**
 * FLEET APEX v0.7.8 - renderer benchmark model (Phase 6B/6C)
 *
 * A repeatable comparison of six scenarios on the same workload:
 *
 *   VanillaBaseline   the game alone
 *   ObservationHooks  vanilla plus the batch observation hooks
 *   ShadowRendering   vanilla plus the offscreen shadow pass
 *   CpuCustom         FLEET's CPU pipeline
 *   GpuCustomCompute  FLEET's compute pipeline
 *   Hybrid            compute for large batches, CPU for small ones
 *
 * Frame times are recorded as raw samples, and p50/p95/p99 are computed from
 * those samples. FPS alone is never used as evidence, because a capped 60 Hz
 * frame interval shows nothing about headroom.
 *
 * No measurement here calls glFinish or does a synchronous readback: the ring
 * is filled from timestamps the caller already took around a frame. GPU time is
 * only reported when a real timer source produced it.
 */

#ifndef FLEET_APEX_RENDERER_BENCHMARK_HPP
#define FLEET_APEX_RENDERER_BENCHMARK_HPP

#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

namespace fleetapex {
namespace renderer {

enum class BenchmarkScenario : uint8_t {
    VanillaBaseline = 0,
    ObservationHooks,
    ShadowRendering,
    CpuCustom,
    GpuCustomCompute,
    Hybrid
};

const char* benchmarkScenarioId(BenchmarkScenario scenario);
const char* benchmarkScenarioName(BenchmarkScenario scenario);

/// Raw sample capacity per scenario. 2,048 frames is ~34 s at 60 Hz, which is
/// long enough for a stable p99 and short enough to stay in a few KiB.
constexpr size_t kMaxBenchmarkSamples = 2048;

struct FrameTimeStats {
    uint32_t samples = 0;
    float mean = 0.f;
    float p50 = 0.f;
    float p95 = 0.f;
    float p99 = 0.f;
    float max = 0.f;
    bool valid() const { return samples > 0; }
};

/// Fixed-capacity sample ring. Adding a sample never allocates.
class FrameTimeRing {
public:
    void clear();
    /// Add one frame duration in milliseconds. A non-finite or negative value is
    /// counted as rejected and does not enter the statistics.
    bool add(float millisecondsMs);
    FrameTimeStats stats() const;

    size_t count() const { return m_count; }
    size_t capacity() const { return kMaxBenchmarkSamples; }
    uint64_t rejected() const { return m_rejected; }
    /// Drops the oldest samples, so a long run keeps the most recent window.
    uint64_t evicted() const { return m_evicted; }

private:
    float m_samples[kMaxBenchmarkSamples] = {};
    size_t m_count = 0;
    size_t m_next = 0;
    uint64_t m_rejected = 0;
    uint64_t m_evicted = 0;
};

/// Everything a comparison needs beyond frame time.
struct BenchmarkCounters {
    uint64_t batches = 0;
    uint64_t quads = 0;
    /// Bytes the renderer uploaded this scenario (vertex + index + uniform).
    uint64_t uploadBytes = 0;
    uint64_t dispatches = 0;
    uint64_t drawCalls = 0;
    /// Peak bytes known to be owned by the renderer, when the caller can measure
    /// it. 0 means "not measured", never "zero bytes".
    uint64_t peakMemoryBytes = 0;
    uint64_t failures = 0;
    uint64_t fallbacks = 0;
    uint64_t thermalFallbacks = 0;
    /// GPU time from a real timer source. `hasGpuTime` false means unavailable.
    bool hasGpuTime = false;
    float gpuMs = 0.f;
};

struct RendererBenchmarkReport {
    BenchmarkScenario scenario = BenchmarkScenario::VanillaBaseline;
    std::string deviceLine;
    std::string buildLine;
    FrameTimeStats frame;
    BenchmarkCounters counters;
    bool parityChecked = false;
    bool parityPassed = false;
    /// Empty when the scenario ran to completion.
    std::string failureReason;

    bool usable() const { return frame.valid() && failureReason.empty(); }
};

/// Acceptance thresholds. They are constants of the build, not per-run choices.
constexpr float kAcceptanceP50Improvement = 0.05f;   // 5 % lower p50
constexpr float kAcceptanceP95Regression = 0.02f;    // 2 % higher p95 is a fail
constexpr float kAcceptanceMaxP99Regression = 0.05f; // 5 % higher p99 is a fail

struct BenchmarkVerdict {
    bool evaluated = false;
    /// True only when the candidate is measurably faster AND not less stable.
    bool improved = false;
    /// True when the candidate may be enabled by default.
    bool acceptable = false;
    float p50GainPercent = 0.f;
    float p95ChangePercent = 0.f;
    float p99ChangePercent = 0.f;
    /// Exact reason, never a summary that hides a failed gate.
    std::string reason;
};

/// Compare a candidate scenario with the vanilla baseline of the SAME workload.
/// Visual parity and stability outrank any frame-time gain.
BenchmarkVerdict compareScenarios(const RendererBenchmarkReport& baseline,
                                  const RendererBenchmarkReport& candidate);

/// Portable text block for the benchmark report.
std::string rendererBenchmarkText(const RendererBenchmarkReport& report,
                                  const RendererBenchmarkReport* baseline);
/// Machine-readable object. Deterministic key order.
std::string rendererBenchmarkJson(const RendererBenchmarkReport& report,
                                  const RendererBenchmarkReport* baseline);

} // namespace renderer
} // namespace fleetapex

#endif // FLEET_APEX_RENDERER_BENCHMARK_HPP
