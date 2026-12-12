#include "Profiler.h"
#include <cmath>
#include <numeric>
#include <algorithm>
#include <sstream>

namespace fleetapex {

namespace {
    // Default production clock. Function-local static: thread-safe
    // initialisation, no dynamic allocation, no static-init-order dependency.
    const SteadyFrameClock& defaultFrameClock() {
        static const SteadyFrameClock clock;
        return clock;
    }

    bool isAcceptableInterval(double ms) {
        // Non-finite is checked first: NaN compares false against both
        // bounds below, so a plain range check would let NaN through.
        if (!std::isfinite(ms)) return false;
        return ms > Profiler::kMinIntervalMs && ms <= Profiler::kMaxIntervalMs;
    }
}

Profiler::Profiler() {
    m_frameHistory.reserve(m_historySize);
    m_snapshot.frameHistory.reserve(m_historySize);
    m_sortedScratch.reserve(m_historySize);
    m_snapshot.hasValidData = false;
    m_snapshot.frameSamples = 0;
    m_snapshot.current.cpuTimeValid = false;
    m_snapshot.current.gpuTimeValid = false;
    m_snapshot.current.memoryValid = false;
    m_snapshot.current.objectCountValid = false;
    m_snapshot.current.particleCountValid = false;
    m_snapshot.current.frameTimeMs = 0.0;
    m_snapshot.current.fps = 0.0;
    m_snapshot.current.fpsValid = false;
}

const FrameClock& Profiler::frameClock() const {
    return m_clock ? *m_clock : defaultFrameClock();
}

// ---------------------------------------------------------------------------
// Authoritative frame-interval path
// ---------------------------------------------------------------------------

double Profiler::onFrameObserved() {
    if (!m_profilingEnabled) return 0.0;

    const FrameClock::TimePoint now = frameClock().now();

    // First observation establishes the baseline: no interval exists yet.
    if (!m_hasLastTimestamp) {
        m_lastTimestamp = now;
        m_hasLastTimestamp = true;
        return 0.0;
    }

    const double intervalMs =
        std::chrono::duration<double, std::milli>(now - m_lastTimestamp).count();

    // Always advance the baseline, even for a rejected delta. Otherwise a
    // single backwards clock jump would corrupt every later interval by
    // measuring from a stale timestamp.
    m_lastTimestamp = now;

    if (!isAcceptableInterval(intervalMs)) return 0.0;

    commitInterval(intervalMs);
    return intervalMs;
}

void Profiler::recordGpuTime(double ms) {
    // A GPU sample is only accepted when a real timer produced it, and only
    // when it is finite, non-negative and plausible. It never writes
    // frame-interval history.
    if (!std::isfinite(ms) || ms < 0.0 || ms > kMaxIntervalMs) return;
    m_snapshot.current.gpuTimeMs = ms;
    m_snapshot.current.gpuTimeValid = true;
}

void Profiler::recordFrameInterval(double frameTimeMs) {
    if (!m_profilingEnabled) return;
    if (!isAcceptableInterval(frameTimeMs)) return;
    commitInterval(frameTimeMs);
}

void Profiler::evictOldest() {
    if (m_frameHistory.empty()) return;

    const double evicted = m_frameHistory.front();
    m_sampleSum -= evicted;
    m_sampleSumSq -= evicted * evicted;
    if (evicted > m_spikeThresholdMs && m_windowSpikeCount > 0) {
        --m_windowSpikeCount;
    }
    // Contiguous memmove of at most m_historySize doubles: no allocation, no
    // sorting. Chosen over a ring buffer to keep the sample store in
    // observation order for a single-pass snapshot synchronisation.
    m_frameHistory.erase(m_frameHistory.begin());

    // recentSpikeIndex is an index into the retained window, so it shifts
    // with it: dropping the oldest sample moves every later index down by
    // one. If the dropped sample *was* the recorded spike, that spike has
    // left the window, and publishing the old index would point a consumer
    // at a frame that is not a spike at all.
    if (m_snapshot.recentSpikeIndex > 0) {
        --m_snapshot.recentSpikeIndex;
    } else if (m_snapshot.recentSpikeIndex == 0) {
        m_snapshot.recentSpikeIndex = -1;
    }
}

void Profiler::commitInterval(double frameTimeMs) {
    // --- Bounded insert ---------------------------------------------------
    m_frameHistory.push_back(frameTimeMs);
    m_sampleSum += frameTimeMs;
    m_sampleSumSq += frameTimeMs * frameTimeMs;
    if (frameTimeMs > m_spikeThresholdMs) {
        ++m_windowSpikeCount;
    }

    if (m_frameHistory.size() > m_historySize) {
        evictOldest();
    }

    auto& frame = m_snapshot.current;
    frame.frameTimeMs = frameTimeMs;
    frame.fps = 1000.0 / frameTimeMs;   // interval is validated > 0
    frame.fpsValid = true;

    m_snapshot.hasValidData = true;
    // frameSamples is the number of retained valid samples. The sample was
    // already committed above, so this is the window size - never size + 1.
    m_snapshot.frameSamples = m_frameHistory.size();
    // Monotonic accepted-sample count: unlike frameSamples this keeps
    // growing while the window is at capacity.
    ++m_snapshot.acceptedSamples;

    // --- Exact O(1) statistics -------------------------------------------
    const double n = static_cast<double>(m_frameHistory.size());
    const double mean = m_sampleSum / n;
    frame.averageFrameTimeMs = mean;

    double variance = (m_sampleSumSq / n) - (mean * mean);
    if (variance < 0.0) variance = 0.0;   // guard against float cancellation
    frame.frameTimeVariance = variance;

    // --- Ordered statistics ----------------------------------------------
    // A growing window must never publish an earlier window's statistics: any
    // change in size invalidates the cached values, so growth recomputes
    // immediately. Once the window is full its size is stable and the bounded
    // cadence applies, never a sort per frame. The cadence is capped by the
    // window capacity so a full window traversal always includes a recompute.
    const size_t cadence = std::min(kRecomputeInterval, m_historySize);
    ++m_samplesSinceRecompute;
    if (m_frameHistory.size() != m_cachedWindowSize) {
        recomputeOrderedStatistics();
    } else if (m_samplesSinceRecompute >= cadence) {
        recomputeOrderedStatistics();
    }

    frame.medianFrameTimeMs = m_cachedMedian;
    frame.worstFrameTimeMs = m_cachedWorst;
    frame.p99FrameTimeMs = m_cachedP99;
    // Only the three ordered statistics above are cadence-bound; everything
    // else in this snapshot is exact for the current window. Freshness is the
    // age counter, not the size: a full window keeps its size while eviction
    // replaces its contents, so equal sizes can still be stale.
    frame.orderedStatisticsFresh = (m_samplesSinceRecompute == 0);
    frame.orderedStatisticsSamples = m_cachedWindowSize;
    frame.samplesSinceOrderedRecompute = m_samplesSinceRecompute;
    // Exact: maintained incrementally on insert and eviction.
    frame.spikeCount = m_windowSpikeCount;

    if (frameTimeMs > m_spikeThresholdMs) {
        m_snapshot.recentSpikeIndex = static_cast<int>(m_frameHistory.size()) - 1;
        m_spikeCount++;
    }

    // --- Snapshot synchronisation ----------------------------------------
    // Copied on every committed sample so the published history can never
    // disagree with the statistics computed from it. Capacity was reserved in
    // the constructor, so this reuses storage and does not allocate.
    m_snapshot.frameHistory = m_frameHistory;

    frame.objectCount = m_actualObjectCount;
    frame.objectCountValid = m_objectCountValid;
    frame.visibleObjectCount = m_actualVisibleCount;
    frame.visibleObjectCountValid = m_visibleCountValid;
    frame.particleCount = m_actualParticleCount;
    frame.particleCountValid = m_particleCountValid;

    // GPU time and process memory are produced asynchronously by their own
    // sources (recordGpuTime / setMemoryUsage) and invalidated explicitly
    // when a source disappears. A frame commit must NOT clear them: otherwise
    // the single GPU sample a ring ever committed would be discarded by the
    // very next frame. Both stay invalid until a validated source sets them,
    // so an unavailable metric is never shown as a measured zero.
}

void Profiler::recomputeOrderedStatistics() {
    const size_t count = m_frameHistory.size();
    if (count == 0) {
        clearOrderedStatistics();
        return;
    }

    m_sortedScratch.assign(m_frameHistory.begin(), m_frameHistory.end());
    std::sort(m_sortedScratch.begin(), m_sortedScratch.end());

    // Median: mean of the two middle values for an even-sized window.
    if (count % 2 == 1) {
        m_cachedMedian = m_sortedScratch[count / 2];
    } else {
        m_cachedMedian = 0.5 * (m_sortedScratch[count / 2 - 1] + m_sortedScratch[count / 2]);
    }

    // P99 by nearest rank: ceil(0.99 * n) - 1, clamped into range.
    size_t p99Idx = static_cast<size_t>(std::ceil(0.99 * static_cast<double>(count)));
    if (p99Idx > 0) p99Idx -= 1;
    if (p99Idx >= count) p99Idx = count - 1;
    m_cachedP99 = m_sortedScratch[p99Idx];

    m_cachedWorst = m_sortedScratch.back();

    // The cached values now describe exactly this window, and the cadence
    // counter restarts from it. Both are updated only here, so a published
    // statistic can never claim freshness it does not have.
    m_cachedWindowSize = count;
    m_samplesSinceRecompute = 0;
}

void Profiler::clearOrderedStatistics() {
    m_cachedMedian = 0.0;
    m_cachedP99 = 0.0;
    m_cachedWorst = 0.0;
    m_cachedWindowSize = 0;
    m_samplesSinceRecompute = 0;
}

// ---------------------------------------------------------------------------
// CPU callback duration (never writes frame-interval history)
// ---------------------------------------------------------------------------

void Profiler::beginFrame() {
    if (!m_profilingEnabled) return;
    m_callbackStart = frameClock().now();
    m_hasCallbackStart = true;
}

void Profiler::endFrame() {
    if (!m_profilingEnabled) return;
    if (!m_hasCallbackStart) return;

    const FrameClock::TimePoint now = frameClock().now();
    const double durationMs =
        std::chrono::duration<double, std::milli>(now - m_callbackStart).count();

    m_hasCallbackStart = false;

    if (!std::isfinite(durationMs) || durationMs < 0.0) return;
    recordCallbackDuration(durationMs);
}

void Profiler::recordCallbackDuration(double ms) {
    // This records the CPU-side time spent inside a particular instrumented
    // callback function (e.g., GameScene update). It is NOT total frame time
    // and NOT GPU execution time.
    if (!std::isfinite(ms) || ms < 0.0) return;
    m_snapshot.current.cpuTimeMs = ms;
    m_snapshot.current.cpuTimeValid = true;
    ++m_snapshot.current.callbackMeasurements;
}

// ---------------------------------------------------------------------------
// Classification
// ---------------------------------------------------------------------------

Profiler::BottleneckType Profiler::classifyBottleneck() {
    auto& current = m_snapshot.current;

    // Only classify when genuine observations exist
    if (!m_snapshot.hasValidData || m_frameHistory.size() < 5) {
        m_snapshot.bottleneck = BottleneckType::UNKNOWN;
        m_snapshot.confidence = 0.0;
        m_snapshot.historicalAvg = current;
        return m_snapshot.bottleneck;
    }

    if (current.fps < 30.0) {
        double cpuRatio = 0.0;
        double gpuRatio = 0.0;
        if (current.frameTimeMs > 0.0) {
            cpuRatio = current.cpuTimeMs / current.frameTimeMs;
            gpuRatio = current.gpuTimeMs / current.frameTimeMs;
        }

        // Only label CPU-bound when we have valid CPU evidence
        if (cpuRatio > 0.7 && current.cpuTimeValid) {
            m_snapshot.bottleneck = BottleneckType::CPU_BOUND;
            m_snapshot.confidence = 0.7;
        } else if (gpuRatio > 0.7 && current.gpuTimeValid) {
            // GPU-bound requires a verified GPU measurement; without the
            // timer this branch is unreachable.
            m_snapshot.bottleneck = BottleneckType::GPU_BOUND;
            m_snapshot.confidence = 0.3; // Low confidence
        } else if (current.memoryUsageMb > 1000 && current.memoryValid) {
            m_snapshot.bottleneck = BottleneckType::MEMORY_BOUND;
            m_snapshot.confidence = 0.6;
        } else {
            m_snapshot.bottleneck = BottleneckType::UNKNOWN;
            m_snapshot.confidence = 0.3;
        }
    } else if (current.fps < 50.0) {
        m_snapshot.bottleneck = BottleneckType::UNKNOWN;
        m_snapshot.confidence = 0.4;
    } else if (current.frameTimeMs > 0 && current.frameTimeMs < 16.7) {
        m_snapshot.bottleneck = BottleneckType::STABLE;
        m_snapshot.confidence = 0.85;
    } else {
        m_snapshot.bottleneck = BottleneckType::STABLE;
        m_snapshot.confidence = 0.7;
    }

    m_snapshot.historicalAvg = current;
    return m_snapshot.bottleneck;
}

std::string Profiler::getBottleneckDescription() const {
    switch (m_snapshot.bottleneck) {
        case BottleneckType::CPU_BOUND: return "CPU-bound";
        case BottleneckType::GPU_BOUND: return "GPU-bound";
        case BottleneckType::MEMORY_BOUND: return "Memory-bound";
        case BottleneckType::LOADING_BOUND: return "Loading-bound";
        case BottleneckType::THERMAL_CONSTRAINED: return "Thermally constrained";
        case BottleneckType::STABLE: return "Stable";
        case BottleneckType::UNKNOWN: return "Unknown / insufficient data";
        default: return "Unknown";
    }
}

// ---------------------------------------------------------------------------
// Statistics accessors
// ---------------------------------------------------------------------------

double Profiler::getAverageFrameTime() const {
    if (m_frameHistory.empty()) return 0.0;
    return m_sampleSum / static_cast<double>(m_frameHistory.size());
}

double Profiler::getFrameTimeVariance() const {
    if (m_frameHistory.empty()) return 0.0;
    const double n = static_cast<double>(m_frameHistory.size());
    const double mean = m_sampleSum / n;
    double variance = (m_sampleSumSq / n) - (mean * mean);
    if (variance < 0.0) variance = 0.0;
    return variance;
}

double Profiler::getMinFrameTime() const {
    if (m_frameHistory.empty()) return 0.0;
    return *std::min_element(m_frameHistory.begin(), m_frameHistory.end());
}

double Profiler::getMaxFrameTime() const {
    if (m_frameHistory.empty()) return 0.0;
    return *std::max_element(m_frameHistory.begin(), m_frameHistory.end());
}

int Profiler::countSpikes(double thresholdMs) const {
    int count = 0;
    for (double frameTime : m_frameHistory) {
        if (frameTime > thresholdMs) {
            count++;
        }
    }
    return count;
}

// ---------------------------------------------------------------------------
// Lifecycle
// ---------------------------------------------------------------------------

void Profiler::resetFrameStatistics() {
    m_frameHistory.clear();
    m_sortedScratch.clear();
    m_sampleSum = 0.0;
    m_sampleSumSq = 0.0;

    m_snapshot.frameHistory.clear();
    m_snapshot.current = FrameMetrics();
    m_snapshot.frameSamples = 0;
    m_snapshot.acceptedSamples = 0;
    m_snapshot.hasValidData = false;
    m_snapshot.recentSpikeIndex = -1;
    m_snapshot.bottleneck = BottleneckType::UNKNOWN;
    m_snapshot.confidence = 0.0;
    m_snapshot.historicalAvg = FrameMetrics();

    clearOrderedStatistics();

    m_spikeCount = 0;
    m_windowSpikeCount = 0;

    // Drop the timestamp baseline: the next observation starts a new window and
    // must not report the gap across the session boundary as a frame interval.
    m_hasLastTimestamp = false;
    m_hasCallbackStart = false;

    // Keep m_historySize, m_clock and profiling settings intact.
}

void Profiler::setHistorySize(size_t size) {
    if (size < 1) size = 1;   // a zero-capacity window is meaningless
    m_historySize = size;

    while (m_frameHistory.size() > m_historySize) {
        evictOldest();
    }

    // Keep published history in step with the (possibly trimmed) store.
    m_snapshot.frameHistory = m_frameHistory;
    m_snapshot.frameSamples = m_frameHistory.size();
    if (m_frameHistory.empty()) {
        m_snapshot.hasValidData = false;
        clearOrderedStatistics();
    } else {
        recomputeOrderedStatistics();
        m_samplesSinceRecompute = 0;

        // Trimming changed the retained window, so the exact statistics that
        // describe it are republished here. Without this, the published mean,
        // variance and spike count would still describe the larger window
        // that was dropped.
        const double n = static_cast<double>(m_frameHistory.size());
        const double mean = m_sampleSum / n;
        double variance = (m_sampleSumSq / n) - (mean * mean);
        if (variance < 0.0) variance = 0.0;
        m_snapshot.current.averageFrameTimeMs = mean;
        m_snapshot.current.frameTimeVariance = variance;

        int spikes = 0;
        for (double v : m_frameHistory) {
            if (v > m_spikeThresholdMs) ++spikes;
        }
        m_windowSpikeCount = spikes;
        m_snapshot.current.spikeCount = spikes;

        // The ordered statistics now describe exactly the retained window.
        m_snapshot.current.orderedStatisticsFresh = true;
        m_snapshot.current.orderedStatisticsSamples = m_frameHistory.size();
        m_snapshot.current.samplesSinceOrderedRecompute = 0;
    }
}

void Profiler::setSpikeThreshold(double ms) {
    // A non-finite threshold is rejected instead of stored: NaN compares false
    // against every sample, so it would classify no frame as a spike for the
    // rest of the session and publish a permanent zero spike count. The
    // previous threshold and the retained classification are kept.
    if (!std::isfinite(ms)) return;
    m_spikeThresholdMs = ms;
    // Reclassify the retained window against the new threshold, and recompute
    // the recorded spike index as part of the same pass. Re-thresholding can
    // make the recorded spike no longer count as a spike, or uncover an
    // earlier one; keeping the old index would report a frame that the new
    // threshold does not classify as a spike.
    m_windowSpikeCount = 0;
    int mostRecentSpike = -1;
    for (size_t i = 0; i < m_frameHistory.size(); ++i) {
        if (m_frameHistory[i] > m_spikeThresholdMs) {
            ++m_windowSpikeCount;
            mostRecentSpike = static_cast<int>(i);
        }
    }
    m_snapshot.current.spikeCount = m_windowSpikeCount;
    m_snapshot.recentSpikeIndex = mostRecentSpike;
}

void Profiler::reset() {
    resetFrameStatistics();
    m_snapshot.bottleneck = BottleneckType::UNKNOWN;
    m_counterValues.clear();
    m_actualObjectCount = 0;
    m_actualVisibleCount = 0;
    m_actualParticleCount = 0;
    m_objectCountValid = false;
    m_visibleCountValid = false;
    m_particleCountValid = false;
}

std::map<std::string, double> Profiler::getMetricsMap() const {
    std::map<std::string, double> metrics;
    auto& c = m_snapshot.current;
    metrics["fps"] = c.fps;
    // Frame interval and CPU callback duration are distinct measurements and
    // must never be substituted for one another.
    metrics["frame_time_ms"] = c.frameTimeMs;
    metrics["cpu_time_ms"] = c.cpuTimeValid ? c.cpuTimeMs : 0.0;
    // Only valid when a verified timer produced it; otherwise unavailable.
    metrics["gpu_time_ms"] = c.gpuTimeValid ? c.gpuTimeMs : 0.0;
    metrics["objects"] = c.objectCountValid ? static_cast<double>(c.objectCount) : 0.0;
    metrics["visible_objects"] = c.visibleObjectCountValid ? static_cast<double>(c.visibleObjectCount) : 0.0;
    metrics["particles"] = c.particleCountValid ? static_cast<double>(c.particleCount) : 0.0;
    metrics["draw_calls"] = c.drawCallCountValid ? static_cast<double>(c.drawCalls) : 0.0;
    metrics["memory_mb"] = c.memoryValid ? static_cast<double>(c.memoryUsageMb) : 0.0;
    metrics["frame_time_variance"] = c.frameTimeVariance;
    metrics["worst_frame_time"] = c.worstFrameTimeMs;
    metrics["median_frame_time"] = c.medianFrameTimeMs;
    metrics["p99_frame_time"] = c.p99FrameTimeMs;
    // Freshness of the three ordered statistics above (1.0 = they describe the
    // current window exactly, 0.0 = they are cadence-bound and stale).
    metrics["ordered_statistics_fresh"] = c.orderedStatisticsFresh ? 1.0 : 0.0;
    metrics["ordered_statistics_samples"] = static_cast<double>(c.orderedStatisticsSamples);
    metrics["frame_samples"] = static_cast<double>(m_snapshot.frameSamples);
    return metrics;
}

} // namespace fleetapex
