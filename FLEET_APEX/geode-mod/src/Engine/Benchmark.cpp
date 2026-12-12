#include "Benchmark.h"
#include "ThermalProbe.h"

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

std::string measurementSourcesFor(bool hasCpu, bool hasGpu) {
    std::string sources = "frame interval";
    sources += hasCpu ? "; cpu callback" : "; cpu callback: unavailable";
    sources += hasGpu ? "; gpu timer" : "; gpu: unavailable";
    return sources;
}
} // namespace

void Benchmark::reserve() {
    m_frames.reserve(kCapacity);
    m_gpu.reserve(kCapacity);
    m_scratch.reserve(kCapacity);
}

void Benchmark::begin(const std::string& conditions, double targetFrameTimeMs) {
    Environment environment;
    environment.conditions = conditions;
    environment.targetFrameTimeMs = targetFrameTimeMs;
    begin(conditions, targetFrameTimeMs, environment);
}

void Benchmark::begin(const std::string& conditions, double targetFrameTimeMs,
                      const Environment& environment) {
    // Retain the run that is being replaced, so the dashboard can compare
    // against the immediately preceding run instead of a remembered one.
    writePrevious();

    m_conditions = conditions;
    m_target = (std::isfinite(targetFrameTimeMs) && targetFrameTimeMs > 0.0)
                   ? targetFrameTimeMs
                   : 16.67;

    m_environment = environment;
    m_environment.captured = true;
    m_environment.conditions = conditions;
    m_environment.targetFrameTimeMs = m_target;

    m_frames.clear();
    m_gpu.clear();
    m_callbackSum = 0.0;
    m_callbackCount = 0;
    m_appliedActions = 0;
    m_filterSkips = 0;
    m_recording = true;
}

void Benchmark::writePrevious() {
    if (m_frames.empty()) return;   // nothing worth retaining

    m_previous.summary = summary();
    m_previous.environment = m_environment;
    m_previous.environment.conditions = m_conditions;
    m_previous.environment.targetFrameTimeMs = m_target;
    m_previous.target = m_target;
    m_hasPrevious = true;
}

void Benchmark::stop() {
    if (!m_recording) return;
    m_recording = false;
    m_environment.measurementSources =
        measurementSourcesFor(m_callbackCount > 0, !m_gpu.empty());
}

void Benchmark::stop(const ThermalSnapshot& thermal) {
    if (!m_recording) return;
    stop();
    if (thermal.stateKnown && !thermal.stale && thermal.state != ThermalState::Unavailable) {
        m_environment.endThermalKnown = true;
        m_environment.endThermal = thermal.state;
    }
}

void Benchmark::reset() {
    m_recording = false;
    m_conditions.clear();
    m_environment = Environment();
    m_frames.clear();
    m_gpu.clear();
    m_callbackSum = 0.0;
    m_callbackCount = 0;
    m_appliedActions = 0;
    m_filterSkips = 0;
    m_previous = RunSummary();
    m_hasPrevious = false;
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
    RunSummary a;
    a.summary = before.summary();
    a.environment = before.m_environment;
    a.environment.conditions = before.m_conditions;
    a.target = before.m_target;

    RunSummary b;
    b.summary = after.summary();
    b.environment = after.m_environment;
    b.environment.conditions = after.m_conditions;
    b.target = after.m_target;

    return compareRuns(a, b);
}

Benchmark::Comparison Benchmark::compareRuns(const RunSummary& before,
                                             const RunSummary& after) {
    Comparison c;
    const Summary& a = before.summary;
    const Summary& b = after.summary;

    c.beforeSamples = a.samples;
    c.afterSamples = b.samples;

    // --- Thermal provenance is copied before any verdict is formed ----------
    const bool beforeThermalKnown = before.environment.startThermalKnown ||
                                    before.environment.endThermalKnown;
    const bool afterThermalKnown = after.environment.startThermalKnown ||
                                   after.environment.endThermalKnown;
    c.thermalKnown = beforeThermalKnown && afterThermalKnown;
    c.beforeThermal = before.environment.endThermalKnown
                          ? before.environment.endThermal
                          : before.environment.startThermal;
    c.afterThermal = after.environment.endThermalKnown
                         ? after.environment.endThermal
                         : after.environment.startThermal;

    if (!a.hasData || !b.hasData) {
        c.note = "a run has no recorded frames; nothing to compare";
        return c;
    }
    if (a.samples < kMinComparisonSamples || b.samples < kMinComparisonSamples) {
        c.note = "each run needs at least " + std::to_string(kMinComparisonSamples) +
                 " frames before a comparison is meaningful";
        return c;
    }
    if (before.target != after.target) {
        c.note = "the runs used different frame-time targets and are not comparable";
        return c;
    }

    // A material thermal difference invalidates the pair: the later run being
    // faster may be the device cooling, not the change under test.
    if (c.thermalKnown &&
        isThermallyConstrained(c.beforeThermal) !=
            isThermallyConstrained(c.afterThermal)) {
        c.thermalConditionsDiffer = true;
        {
            std::ostringstream oss;
            oss << "the runs were taken under different thermal conditions ('"
                << thermalStateName(c.beforeThermal) << "' then '"
                << thermalStateName(c.afterThermal)
                << "'), so the difference cannot be attributed to the change";
            c.thermalNote = oss.str();
        }
        c.note = c.thermalNote;
        return c;
    }

    c.comparable = true;
    c.averageFrameTimeDeltaMs = b.averageMs - a.averageMs;
    c.medianFrameTimeDeltaMs = b.medianMs - a.medianMs;
    c.p95FrameTimeDeltaMs = b.p95Ms - a.p95Ms;
    c.p99FrameTimeDeltaMs = b.p99Ms - a.p99Ms;
    c.worstFrameTimeDeltaMs = b.worstMs - a.worstMs;

    if (a.hasOnePercentLow && b.hasOnePercentLow) {
        c.hasOnePercentLowDelta = true;
        c.onePercentLowDeltaMs = b.onePercentLowMs - a.onePercentLowMs;
    }
    if (a.hasCpuCallback && b.hasCpuCallback) {
        c.hasCpuCallbackDelta = true;
        c.cpuCallbackDeltaMs = b.averageCpuCallbackMs - a.averageCpuCallbackMs;
    }

    // A real improvement has to move both the average and the tail in the right
    // direction. Anything smaller than ~0.3 ms is treated as noise at 60 Hz.
    constexpr double kNoiseMs = 0.3;
    c.frameTimeImproved =
        c.averageFrameTimeDeltaMs < -kNoiseMs && c.p99FrameTimeDeltaMs < -kNoiseMs;

    std::ostringstream oss;
    oss.setf(std::ios::fixed);
    oss.precision(2);
    oss << "before avg " << a.averageMs << " ms / p95 " << a.p95Ms
        << " ms / p99 " << a.p99Ms << " ms; after avg " << b.averageMs
        << " ms / p95 " << b.p95Ms << " ms / p99 " << b.p99Ms << " ms";
    if (c.hasOnePercentLowDelta) {
        oss << "; 1% low " << c.onePercentLowDeltaMs << " ms";
    }
    if (c.hasCpuCallbackDelta) {
        oss << "; cpu callback " << c.cpuCallbackDeltaMs << " ms";
    }
    if (c.frameTimeImproved) {
        oss << "; both average and P99 improved in this pair of runs - repeat the "
               "measurement to confirm it is not run-to-run variance";
    } else {
        oss << "; no reproducible improvement in this pair of runs";
    }

    if (c.thermalKnown) {
        std::ostringstream thermal;
        thermal << "thermal conditions: '" << thermalStateName(c.beforeThermal)
                << "' then '" << thermalStateName(c.afterThermal) << "'";
        if (isThermallyConstrained(c.beforeThermal)) {
            thermal << " (both runs were under thermal pressure, so absolute "
                       "frame times are already limited)";
        }
        c.thermalNote = thermal.str();
        oss << "; " << c.thermalNote;
    } else {
        c.thermalNote = "the thermal condition of at least one run is unknown, so "
                        "the comparison is qualified";
        oss << "; " << c.thermalNote;
    }

    c.note = oss.str();
    return c;
}

Benchmark::Comparison Benchmark::comparisonToPrevious() const {
    if (!m_hasPrevious) {
        Comparison c;
        c.note = "no previous completed run to compare against";
        return c;
    }
    RunSummary current;
    current.summary = summary();
    current.environment = m_environment;
    current.environment.conditions = m_conditions;
    current.target = m_target;
    return compareRuns(m_previous, current);
}

} // namespace fleetapex
