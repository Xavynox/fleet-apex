#include "Benchmark.h"

#include <algorithm>
#include <cmath>
#include <sstream>

namespace fleetapex {

namespace {
bool acceptableFrame(double ms) {
    if (!std::isfinite(ms)) return false;
    return ms > Benchmark::kMinFrameMs && ms <= Benchmark::kMaxFrameMs;
}

/// Nearest-rank percentile over an ascending sorted range.
double percentile(const std::vector<double>& sorted, double q) {
    if (sorted.empty()) return 0.0;
    if (q <= 0.0) return sorted.front();
    if (q >= 1.0) return sorted.back();
    const size_t n = sorted.size();
    size_t rank = static_cast<size_t>(std::ceil(q * static_cast<double>(n)));
    if (rank == 0) rank = 1;
    if (rank > n) rank = n;
    return sorted[rank - 1];
}
}

void Benchmark::reserve() {
    m_frames.reserve(kCapacity);
    m_gpu.reserve(kCapacity);
    m_scratch.reserve(kCapacity);
}

void Benchmark::begin(const std::string& conditions, double targetFrameTimeMs) {
    m_conditions = conditions;
    m_target = (std::isfinite(targetFrameTimeMs) && targetFrameTimeMs > 0.0)
                   ? targetFrameTimeMs
                   : 16.67;
    m_frames.clear();
    m_gpu.clear();
    m_callbackSum = 0.0;
    m_callbackCount = 0;
    m_appliedActions = 0;
    m_filterSkips = 0;
    m_recording = true;
}

void Benchmark::stop() {
    m_recording = false;
}

void Benchmark::reset() {
    m_recording = false;
    m_conditions.clear();
    m_frames.clear();
    m_gpu.clear();
    m_callbackSum = 0.0;
    m_callbackCount = 0;
    m_appliedActions = 0;
    m_filterSkips = 0;
}

void Benchmark::addFrame(double ms) {
    if (!m_recording) return;
    if (!acceptableFrame(ms)) return;
    if (m_frames.size() >= kCapacity) return;   // bounded; no growth
    m_frames.push_back(ms);
}

void Benchmark::addGpu(double ms) {
    if (!m_recording) return;
    if (!std::isfinite(ms) || ms < 0.0 || ms > kMaxFrameMs) return;
    if (m_gpu.size() >= kCapacity) return;
    m_gpu.push_back(ms);
}

void Benchmark::addCpuCallback(double ms) {
    if (!m_recording) return;
    if (!std::isfinite(ms) || ms < 0.0 || ms > kMaxFrameMs) return;
    m_callbackSum += ms;
    ++m_callbackCount;
}

Benchmark::Summary Benchmark::summary() const {
    Summary s;
    s.appliedActions = m_appliedActions;
    s.filterSkips = m_filterSkips;

    s.hasCpuCallback = m_callbackCount > 0;
    if (s.hasCpuCallback) {
        s.cpuCallbackSamples = m_callbackCount;
        s.averageCpuCallbackMs = m_callbackSum / static_cast<double>(m_callbackCount);
    }

    s.gpuSamples = m_gpu.size();
    s.hasGpuTime = !m_gpu.empty();
    if (s.hasGpuTime) {
        double sum = 0.0;
        for (double v : m_gpu) sum += v;
        s.averageGpuMs = sum / static_cast<double>(m_gpu.size());
    }

    if (m_frames.empty()) return s;

    s.hasData = true;
    s.samples = m_frames.size();

    double sum = 0.0;
    for (double v : m_frames) sum += v;
    s.averageMs = sum / static_cast<double>(m_frames.size());

    m_scratch.clear();
    m_scratch.insert(m_scratch.end(), m_frames.begin(), m_frames.end());
    std::sort(m_scratch.begin(), m_scratch.end());

    s.medianMs = percentile(m_scratch, 0.50);
    s.p95Ms = percentile(m_scratch, 0.95);
    s.p99Ms = percentile(m_scratch, 0.99);
    s.worstMs = m_scratch.back();

    if (s.samples >= 100) {
        size_t count = s.samples / 100;
        if (count == 0) count = 1;
        double worstSum = 0.0;
        for (size_t i = 0; i < count; ++i) {
            worstSum += m_scratch[m_scratch.size() - 1 - i];
        }
        s.onePercentLowMs = worstSum / static_cast<double>(count);
        s.hasOnePercentLow = true;
    }

    return s;
}

Benchmark::Comparison Benchmark::compare(const Benchmark& before, const Benchmark& after) {
    Comparison c;
    const Summary a = before.summary();
    const Summary b = after.summary();

    c.beforeSamples = a.samples;
    c.afterSamples = b.samples;

    if (!a.hasData || !b.hasData) {
        c.note = "a run has no recorded frames; nothing to compare";
        return c;
    }
    if (a.samples < kMinComparisonSamples || b.samples < kMinComparisonSamples) {
        c.note = "each run needs at least " + std::to_string(kMinComparisonSamples) +
                 " frames before a comparison is meaningful";
        return c;
    }
    if (before.targetFrameTimeMs() != after.targetFrameTimeMs()) {
        c.note = "the runs used different frame-time targets and are not comparable";
        return c;
    }

    c.comparable = true;
    c.averageFrameTimeDeltaMs = b.averageMs - a.averageMs;
    c.p99FrameTimeDeltaMs = b.p99Ms - a.p99Ms;

    // A real improvement has to move both the average and the tail in the right
    // direction. Anything smaller than ~0.3 ms is treated as noise at 60 Hz.
    constexpr double kNoiseMs = 0.3;
    c.frameTimeImproved =
        c.averageFrameTimeDeltaMs < -kNoiseMs && c.p99FrameTimeDeltaMs < -kNoiseMs;

    std::ostringstream oss;
    oss.setf(std::ios::fixed);
    oss.precision(2);
    oss << "before avg " << a.averageMs << " ms / p99 " << a.p99Ms
        << " ms; after avg " << b.averageMs << " ms / p99 " << b.p99Ms << " ms";
    if (c.frameTimeImproved) {
        oss << "; both average and P99 improved in this pair of runs - repeat the "
               "measurement to confirm it is not run-to-run variance";
    } else {
        oss << "; no reproducible improvement in this pair of runs";
    }
    c.note = oss.str();
    return c;
}

} // namespace fleetapex
