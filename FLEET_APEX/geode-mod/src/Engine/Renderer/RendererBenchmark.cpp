#include "Engine/Renderer/RendererBenchmark.hpp"

#include <algorithm>
#include <cmath>
#include <cstdio>

namespace fleetapex {
namespace renderer {
namespace {

const char* percent(float value, char* buffer, size_t size) {
    std::snprintf(buffer, size, "%.3f", static_cast<double>(value));
    return buffer;
}

} // namespace

const char* benchmarkScenarioId(BenchmarkScenario scenario) {
    switch (scenario) {
        case BenchmarkScenario::VanillaBaseline: return "VANILLA_BASELINE";
        case BenchmarkScenario::ObservationHooks: return "OBSERVATION_HOOKS";
        case BenchmarkScenario::ShadowRendering: return "SHADOW_RENDERING";
        case BenchmarkScenario::CpuCustom: return "CPU_CUSTOM";
        case BenchmarkScenario::GpuCustomCompute: return "GPU_CUSTOM_COMPUTE";
        case BenchmarkScenario::Hybrid: return "HYBRID";
    }
    return "VANILLA_BASELINE";
}

const char* benchmarkScenarioName(BenchmarkScenario scenario) {
    switch (scenario) {
        case BenchmarkScenario::VanillaBaseline: return "vanilla baseline";
        case BenchmarkScenario::ObservationHooks: return "vanilla + observation hooks";
        case BenchmarkScenario::ShadowRendering: return "vanilla + shadow rendering";
        case BenchmarkScenario::CpuCustom: return "cpu custom rendering";
        case BenchmarkScenario::GpuCustomCompute: return "gpu custom rendering";
        case BenchmarkScenario::Hybrid: return "hybrid rendering";
    }
    return "vanilla baseline";
}

void FrameTimeRing::clear() {
    m_count = 0;
    m_next = 0;
    m_rejected = 0;
    m_evicted = 0;
}

bool FrameTimeRing::add(float millisecondsMs) {
    if (!std::isfinite(millisecondsMs) || millisecondsMs <= 0.f) {
        ++m_rejected;
        return false;
    }
    m_samples[m_next] = millisecondsMs;
    m_next = (m_next + 1) % kMaxBenchmarkSamples;
    if (m_count < kMaxBenchmarkSamples) {
        ++m_count;
    } else {
        ++m_evicted;
    }
    return true;
}

FrameTimeStats FrameTimeRing::stats() const {
    FrameTimeStats out;
    if (m_count == 0) return out;

    // A sorted copy is the only allocation, and it happens when the report is
    // built, never on a frame.
    std::vector<float> sorted(m_samples, m_samples + m_count);
    std::sort(sorted.begin(), sorted.end());

    double sum = 0.0;
    for (float value : sorted) sum += value;

    auto percentile = [&sorted](float fraction) {
        const size_t count = sorted.size();
        // Nearest-rank with proper rounding: truncation would quietly report the
        // median as the 95th percentile on a short sample set.
        long rounded = std::lround(static_cast<double>(fraction) *
                                   static_cast<double>(count - 1));
        size_t index = rounded < 0 ? 0 : static_cast<size_t>(rounded);
        if (index >= count) index = count - 1;
        return sorted[index];
    };

    out.samples = static_cast<uint32_t>(sorted.size());
    out.mean = static_cast<float>(sum / static_cast<double>(sorted.size()));
    out.p50 = percentile(0.50f);
    out.p95 = percentile(0.95f);
    out.p99 = percentile(0.99f);
    out.max = sorted.back();
    return out;
}

BenchmarkVerdict compareScenarios(const RendererBenchmarkReport& baseline,
                                  const RendererBenchmarkReport& candidate) {
    BenchmarkVerdict verdict;
    if (!baseline.usable() || !candidate.usable()) {
        verdict.reason = "SCENARIO NOT USABLE";
        return verdict;
    }
    // Visual parity and stability outrank any timing gain.
    if (candidate.parityChecked && !candidate.parityPassed) {
        verdict.reason = "VISUAL PARITY FAILED";
        return verdict;
    }
    if (baseline.frame.p50 <= 0.f) {
        verdict.reason = "BASELINE P50 NOT MEASURABLE";
        return verdict;
    }

    verdict.evaluated = true;
    verdict.p50GainPercent =
        (baseline.frame.p50 - candidate.frame.p50) / baseline.frame.p50 * 100.f;
    verdict.p95ChangePercent =
        (candidate.frame.p95 - baseline.frame.p95) / baseline.frame.p95 * 100.f;
    verdict.p99ChangePercent =
        (candidate.frame.p99 - baseline.frame.p99) / baseline.frame.p99 * 100.f;

    const float gain = verdict.p50GainPercent / 100.f;
    const float p95Change = verdict.p95ChangePercent / 100.f;
    const float p99Change = verdict.p99ChangePercent / 100.f;

    if (gain < kAcceptanceP50Improvement) {
        verdict.reason = "P50 IMPROVEMENT BELOW THRESHOLD";
        return verdict;
    }
    if (p95Change > kAcceptanceP95Regression) {
        verdict.reason = "P95 REGRESSION";
        return verdict;
    }
    if (p99Change > kAcceptanceMaxP99Regression) {
        verdict.reason = "P99 REGRESSION";
        return verdict;
    }
    if (candidate.counters.fallbacks > baseline.counters.fallbacks) {
        // More fallbacks means the custom path is not actually carrying the
        // workload, so a frame-time gain would be measuring vanilla.
        verdict.reason = "MORE FALLBACKS THAN BASELINE";
        return verdict;
    }

    verdict.improved = true;
    verdict.acceptable = true;
    verdict.reason = "MEASURABLE IMPROVEMENT WITH STABLE TAIL";
    return verdict;
}

std::string rendererBenchmarkText(const RendererBenchmarkReport& report,
                                  const RendererBenchmarkReport* baseline) {
    std::string text;
    char buffer[64];
    text += "scenario: ";
    text += benchmarkScenarioId(report.scenario);
    text += "\ndevice: ";
    text += report.deviceLine.empty() ? "not recorded" : report.deviceLine;
    text += "\nbuild: ";
    text += report.buildLine.empty() ? "not recorded" : report.buildLine;
    text += "\nsamples: " + std::to_string(report.frame.samples);
    text += "\nframe ms mean: ";
    text += percent(report.frame.mean, buffer, sizeof(buffer));
    text += "\nframe ms p50: ";
    text += percent(report.frame.p50, buffer, sizeof(buffer));
    text += "\nframe ms p95: ";
    text += percent(report.frame.p95, buffer, sizeof(buffer));
    text += "\nframe ms p99: ";
    text += percent(report.frame.p99, buffer, sizeof(buffer));
    text += "\nframe ms max: ";
    text += percent(report.frame.max, buffer, sizeof(buffer));
    text += "\nbatches: " + std::to_string(report.counters.batches);
    text += "\nquads: " + std::to_string(report.counters.quads);
    text += "\nupload bytes: " + std::to_string(report.counters.uploadBytes);
    text += "\ndispatches: " + std::to_string(report.counters.dispatches);
    text += "\ndraw calls: " + std::to_string(report.counters.drawCalls);
    text += "\npeak memory bytes: " +
            (report.counters.peakMemoryBytes == 0 ? std::string("not measured")
                                                  : std::to_string(report.counters.peakMemoryBytes));
    text += "\nfailures: " + std::to_string(report.counters.failures);
    text += "\nfallbacks: " + std::to_string(report.counters.fallbacks);
    text += "\nthermal fallbacks: " + std::to_string(report.counters.thermalFallbacks);
    if (report.counters.hasGpuTime) {
        text += "\ngpu ms: ";
        text += percent(report.counters.gpuMs, buffer, sizeof(buffer));
    } else {
        text += "\ngpu ms: unavailable (no timer source)";
    }
    text += "\nparity: ";
    text += report.parityChecked ? (report.parityPassed ? "passed" : "FAILED") : "not checked";
    text += "\nstatus: ";
    text += report.failureReason.empty() ? "completed" : report.failureReason;

    if (baseline != nullptr) {
        const BenchmarkVerdict verdict = compareScenarios(*baseline, report);
        text += "\nverdict: ";
        text += verdict.reason;
        if (verdict.evaluated) {
            text += "\np50 gain percent: ";
            text += percent(verdict.p50GainPercent, buffer, sizeof(buffer));
            text += "\np95 change percent: ";
            text += percent(verdict.p95ChangePercent, buffer, sizeof(buffer));
            text += "\np99 change percent: ";
            text += percent(verdict.p99ChangePercent, buffer, sizeof(buffer));
        }
        text += "\nenabled by default: ";
        text += verdict.acceptable ? "yes" : "no";
    }
    text += "\n";
    return text;
}

std::string rendererBenchmarkJson(const RendererBenchmarkReport& report,
                                  const RendererBenchmarkReport* baseline) {
    std::string json = "{";
    json += "\"scenario\":\"" + std::string(benchmarkScenarioId(report.scenario)) + "\",";
    json += "\"samples\":" + std::to_string(report.frame.samples) + ",";
    json += "\"frame_ms_mean\":" + std::to_string(report.frame.mean) + ",";
    json += "\"frame_ms_p50\":" + std::to_string(report.frame.p50) + ",";
    json += "\"frame_ms_p95\":" + std::to_string(report.frame.p95) + ",";
    json += "\"frame_ms_p99\":" + std::to_string(report.frame.p99) + ",";
    json += "\"frame_ms_max\":" + std::to_string(report.frame.max) + ",";
    json += "\"batches\":" + std::to_string(report.counters.batches) + ",";
    json += "\"quads\":" + std::to_string(report.counters.quads) + ",";
    json += "\"upload_bytes\":" + std::to_string(report.counters.uploadBytes) + ",";
    json += "\"dispatches\":" + std::to_string(report.counters.dispatches) + ",";
    json += "\"draw_calls\":" + std::to_string(report.counters.drawCalls) + ",";
    json += "\"peak_memory_bytes\":" + std::to_string(report.counters.peakMemoryBytes) + ",";
    json += "\"failures\":" + std::to_string(report.counters.failures) + ",";
    json += "\"fallbacks\":" + std::to_string(report.counters.fallbacks) + ",";
    json += "\"thermal_fallbacks\":" + std::to_string(report.counters.thermalFallbacks) + ",";
    json += "\"parity_checked\":";
    json += report.parityChecked ? "true" : "false";
    json += ",\"parity_passed\":";
    json += report.parityPassed ? "true" : "false";
    if (baseline != nullptr) {
        const BenchmarkVerdict verdict = compareScenarios(*baseline, report);
        json += ",\"verdict\":\"" + verdict.reason + "\"";
        json += ",\"accepted_by_default\":";
        json += verdict.acceptable ? "true" : "false";
    }
    json += "}";
    return json;
}

} // namespace renderer
} // namespace fleetapex
