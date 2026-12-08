/**
 * FLEET APEX v0.7.7 - HOST MICROBENCHMARKS
 *
 * A separate host-only executable. It is NOT part of the mod, is never started
 * by the game, and its numbers are never presented as device performance.
 *
 * Every result is prefixed "HOST MICROBENCHMARK" and reports the iteration
 * count, median, P95, minimum and maximum, the input size, the harness version
 * and the build configuration. Warm-up iterations are timed separately and
 * excluded from every statistic.
 *
 * What is measured: the pure C++ components that can run without Geode or
 * Cocos2d — profiler publication/snapshot, analyzer object add/remove,
 * dashboard model construction, structural signature, graph signature,
 * recorder append, incident insertion, summary computation, JSON/CSV
 * serialization, comparison and mode transitions.
 *
 * What is NOT measured, and why:
 *   - Dashboard node creation, label updates, scroll geometry and graph
 *     drawing: they call Cocos2d, which needs the game's renderer.
 *   - Any gameplay hook, sprite draw, particle creation or GPU query: those
 *     need Geometry Dash and a real GPU.
 *   - Frame pacing and FPS: a host process has no game frame loop, so any such
 *     number would be fiction.
 *
 * This binary also runs deterministic assertions on its own harness and output
 * schema. It never fails CI because a wall-clock duration crossed a threshold:
 * host timing is noisy and is not a correctness property.
 */

#include "BenchmarkCampaign.h"
#include "BenchmarkComparison.h"
#include "BenchmarkJson.h"
#include "BenchmarkRecorder.h"
#include "UI/DashboardStructure.h"
#include "UI/GraphRedraw.h"
#include "FleetCore.h"
#include "LevelAnalyzer.h"
#include "Profiler.h"
#include "UI/EngineView.h"
#include "UI/Presentation.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <string>
#include <vector>

namespace {

constexpr const char* kHarnessVersion = "fleet-apex-host-bench-1";
constexpr int kWarmupIterations = 20;

int g_checks = 0;
int g_failures = 0;

void check(bool condition, const char* what) {
    ++g_checks;
    if (!condition) {
        ++g_failures;
        std::printf("  FAIL %s\n", what);
    }
}

struct Result {
    std::string name;
    int iterations = 0;
    size_t inputSize = 0;
    double medianUs = 0.0;
    double p95Us = 0.0;
    double minUs = 0.0;
    double maxUs = 0.0;
    double perSecond = 0.0;
};

double nowUs() {
    return std::chrono::duration<double, std::micro>(
               std::chrono::steady_clock::now().time_since_epoch())
        .count();
}

/// Time one operation `iterations` times. Warm-up runs the same callable and is
/// never included in the statistics.
template <typename Operation>
Result measure(const std::string& name, int iterations, size_t inputSize,
               Operation operation) {
    for (int i = 0; i < kWarmupIterations; ++i) operation();

    std::vector<double> samples;
    samples.reserve(static_cast<size_t>(iterations));
    for (int i = 0; i < iterations; ++i) {
        const double start = nowUs();
        operation();
        samples.push_back(nowUs() - start);
    }
    std::sort(samples.begin(), samples.end());

    Result result;
    result.name = name;
    result.iterations = iterations;
    result.inputSize = inputSize;
    auto at = [&samples](double q) {
        if (samples.empty()) return 0.0;
        size_t index = static_cast<size_t>(std::ceil(q * static_cast<double>(samples.size())));
        if (index == 0) index = 1;
        if (index > samples.size()) index = samples.size();
        return samples[index - 1];
    };
    result.medianUs = at(0.50);
    result.p95Us = at(0.95);
    result.minUs = samples.empty() ? 0.0 : samples.front();
    result.maxUs = samples.empty() ? 0.0 : samples.back();
    result.perSecond = result.medianUs > 0.0 ? 1000000.0 / result.medianUs : 0.0;
    return result;
}

const char* architecture() {
#if defined(__aarch64__) || defined(_M_ARM64)
    return "arm64";
#elif defined(__arm__) || defined(_M_ARM)
    return "arm32";
#elif defined(__x86_64__) || defined(_M_X64)
    return "x86_64";
#else
    return "unknown";
#endif
}

const char* compiler() {
#if defined(__clang__)
    return "clang " __clang_version__;
#elif defined(__GNUC__)
    return "gcc " __VERSION__;
#elif defined(_MSC_VER)
    return "msvc";
#else
    return "unknown";
#endif
}

std::vector<fleetapex::SpikeIncident> makeIncidents() {
    std::vector<fleetapex::SpikeIncident> incidents;
    for (int i = 0; i < 32; ++i) {
        fleetapex::SpikeIncident incident;
        incident.incidentId = static_cast<uint64_t>(i + 1);
        incident.frameIndex = static_cast<uint64_t>(i * 30);
        incident.elapsedMs = static_cast<double>(i) * 500.0;
        incident.frameMs = 55.0 + static_cast<double>(i);
        incident.frameBudgetMs = 1000.0 / 60.0;
        incident.type = fleetapex::IncidentType::FrameTimeSpike;
        incident.severity = fleetapex::IncidentSeverity::Warning;
        incident.subsystem = fleetapex::Subsystem::CpuCallback;
        incident.attribution = fleetapex::IncidentAttribution::Correlated;
        incident.measuredAvailable = true;
        incident.measuredMs = 4.0;
        incident.thresholdMs = 50.0;
        incidents.push_back(incident);
    }
    return incidents;
}

fleetapex::RunRecord makeRecord(const std::string& id, double averageMs,
                                const std::vector<fleetapex::SpikeIncident>& incidents) {
    fleetapex::RunRecord record;
    record.metadata.runId = id;
    record.metadata.apexVersion = "0.7.7";
    record.metadata.gameVersion = "2.2081";
    record.metadata.geodeVersion = "5.11.1";
    record.metadata.osName = "Android";
    record.metadata.osVersion = "13";
    record.metadata.deviceModel = "benchmark fixture";
    record.metadata.architecture = architecture();
    record.metadata.operatingMode = "lightweight";
    record.metadata.scenarioLabel = "host fixture";
    record.metadata.targetFpsAvailable = true;
    record.metadata.targetFps = 60.0;
    record.metadata.complete = true;
    record.metadata.sealed = true;
    record.hasFrameStatistics = true;
    record.hasOrderedStatistics = true;
    record.hasIncidentCounts = true;
    record.frames = 10000;
    record.durationMs = 166700.0;
    record.averageMs = averageMs;
    record.medianMs = averageMs - 0.2;
    record.p90Ms = averageMs + 0.4;
    record.p95Ms = averageMs + 1.0;
    record.p99Ms = averageMs + 3.0;
    record.p999Ms = averageMs + 8.0;
    record.p999Reliable = true;
    record.minMs = averageMs - 2.0;
    record.maxMs = averageMs + 30.0;
    record.standardDeviationMs = 1.2;
    record.averageFps = 1000.0 / averageMs;
    record.thresholdCounts = {100, 30, 15, 6, 1, 0};
    record.incidentTypeCounts[static_cast<size_t>(
        fleetapex::IncidentType::FrameTimeSpike)] = 10;
    record.incidents = incidents;
    return record;
}

std::string resultJson(const std::vector<Result>& results) {
    std::string out = "{\n  \"harness\": \"" + std::string(kHarnessVersion) + "\",\n";
    out += "  \"kind\": \"host_microbenchmark\",\n";
    out += "  \"build\": \"" + std::string(compiler()) + "\",\n";
    out += "  \"architecture\": \"" + std::string(architecture()) + "\",\n";
    out += "  \"warmup_iterations\": " + std::to_string(kWarmupIterations) + ",\n";
    out += "  \"results\": [";
    for (size_t i = 0; i < results.size(); ++i) {
        const Result& result = results[i];
        if (i) out += ",";
        out += "\n    {\"name\": \"" + result.name + "\", \"iterations\": " +
               std::to_string(result.iterations) + ", \"input_size\": " +
               std::to_string(result.inputSize) + ", \"median_us\": " +
               fleetapex::json::number(result.medianUs, 4) + ", \"p95_us\": " +
               fleetapex::json::number(result.p95Us, 4) + ", \"min_us\": " +
               fleetapex::json::number(result.minUs, 4) + ", \"max_us\": " +
               fleetapex::json::number(result.maxUs, 4) + ", \"per_second\": " +
               fleetapex::json::number(result.perSecond, 2) + "}";
    }
    out += "\n  ]\n}\n";
    return out;
}

} // namespace

int main() {
    std::printf("HOST MICROBENCHMARK - FLEET APEX v0.7.7\n");
    std::printf("harness %s | %s | %s\n", kHarnessVersion, compiler(), architecture());
    std::printf("Warm-up: %d iterations per benchmark, excluded from every statistic.\n",
                kWarmupIterations);
    std::printf("These are HOST timings of pure C++ components. They are NOT Android or\n"
                "Geometry Dash gameplay performance and never replace a device run.\n\n");

    std::vector<Result> results;

    // 1 - Profiler publication: one observed frame updates the window.
    {
        fleetapex::Profiler profiler;
        profiler.setHistorySize(120);
        profiler.setProfilingEnabled(true);
        results.push_back(measure("profiler_publish_frame", 2000, 120, [&profiler]() {
            profiler.onFrameObserved();
        }));
        results.push_back(measure("profiler_snapshot", 2000, 120, [&profiler]() {
            const auto& snapshot = profiler.getSnapshot();
            (void)snapshot.current.frameTimeMs;
        }));
    }

    // 2 - Analyzer object lifecycle.
    {
        fleetapex::LevelAnalyzer analyzer;
        analyzer.beginLevelScan("host", 1);
        int nextId = 0;
        results.push_back(measure("analyzer_add_object", 2000, 256, [&analyzer, &nextId]() {
            analyzer.addObject(nextId++, 100, 200, 1);
            if (nextId > 4000) nextId = 0;   // bounded set
        }));
        analyzer.endLevelScan();
        results.push_back(measure("analyzer_remove_object", 1000, 256,
                                  [&analyzer, &nextId]() {
                                      analyzer.removeObject(nextId - 1);
                                  }));
        analyzer.clear();
    }

    // 3 - Engine + dashboard model construction.
    {
        fleetapex::FleetCore core;
        fleetapex::FleetCore::Config config;
        config.enableLevelAnalysis = true;
        config.enableBenchmarkRecorder = true;
        core.setConfig(config);
        if (core.initialize()) {
            core.onLevelLoadStarted("benchmark fixture", 99);
            for (int i = 0; i < 200; ++i) core.onObjectAdded(i, i * 10, 200, 1);
            core.onLevelLoadComplete();
            for (int i = 0; i < 60; ++i) core.onFrameObserved();

            fleetapex::ui::PresentationOptions options;
            options.showGraph = true;
            results.push_back(measure("engine_view_build", 1000, 200,
                                      [&core]() { (void)fleetapex::ui::makeEngineView(core); }));
            results.push_back(measure(
                "dashboard_model_build", 500, 200, [&core, &options]() {
                    const auto view = fleetapex::ui::makeEngineView(core);
                    const auto model = fleetapex::ui::buildDashboard(view, options);
                    (void)model.sections.size();
                }));
            {
                const auto view = fleetapex::ui::makeEngineView(core);
                const auto model = fleetapex::ui::buildDashboard(view, options);
                fleetapex::ui::StructureOptions structure;
                structure.graphVisible = true;
                structure.controlsKey = "Mlightweight/E0";
                results.push_back(measure(
                    "dashboard_signature", 2000, 200, [&model, &structure]() {
                        (void)fleetapex::ui::dashboardSignatureOf(model, structure);
                    }));
                std::vector<fleetapex::ui::GraphPoint> points;
                for (int i = 0; i < 120; ++i) {
                    fleetapex::ui::GraphPoint point;
                    point.normalised = static_cast<float>(i % 20) / 20.f;
                    point.spike = (i % 17) == 0;
                    points.push_back(point);
                }
                results.push_back(measure("graph_signature", 2000, points.size(),
                                          [&points]() {
                                              (void)fleetapex::ui::graphSignatureOf(
                                                  points, true, 40.0);
                                          }));
            }

            // Mode transitions: the whole gate + policy reconciliation path.
            results.push_back(measure("mode_transition", 1000, 0, [&core]() {
                core.setOperatingMode(fleetapex::OperatingMode::Diagnostic);
                core.setOperatingMode(fleetapex::OperatingMode::Lightweight);
            }));
            core.shutdown();
        } else {
            check(false, "engine fixtures initialise");
        }
    }

    // 4 - Recorder: append, incident insertion, summary computation.
    {
        fleetapex::BenchmarkRecorder recorder;
        fleetapex::BenchmarkRecorder::Config config;
        config.label = "host fixture";
        config.targetFps = 60.0;
        config.hitchThresholdMs = 1000.0;   // no incidents in the append benchmark
        if (recorder.begin(config)) {
            fleetapex::FrameSampleDetails details;
            details.cpuCallbackAvailable = true;
            details.cpuCallbackMs = 6.0;
            details.analysisAvailable = true;
            details.analysisMs = 0.2;
            results.push_back(measure("recorder_append_frame", 8000, 8,
                                      [&recorder, &details]() {
                                          recorder.addFrame(16.7, details);
                                      }));
            if (recorder.stop()) {
                fleetapex::BenchmarkMetadata metadata;
                metadata.runId = recorder.runId();
                const fleetapex::RunRecord run =
                    fleetapex::RunRecord::fromRecorder(recorder, metadata);
                check(run.hasFrameStatistics, "recorder record has frame statistics");
                results.push_back(measure("recorder_summary_stop", 5, 8000, [&recorder]() {
                    recorder.stop();
                    recorder.begin(fleetapex::BenchmarkRecorder::Config());
                }));
            }
        } else {
            check(false, "recorder fixture begins");
        }

        // Incident insertion: every frame is a hitch, with a measured cause.
        fleetapex::BenchmarkRecorder incidents;
        fleetapex::BenchmarkRecorder::Config hitchy;
        hitchy.targetFps = 60.0;
        hitchy.hitchThresholdMs = 1.0;
        if (incidents.begin(hitchy)) {
            fleetapex::FrameSampleDetails details;
            details.cpuCallbackAvailable = true;
            details.cpuCallbackMs = 60.0;
            results.push_back(measure("recorder_incident_insert", 4000, 1,
                                      [&incidents, &details]() {
                                          incidents.addFrame(70.0, details);
                                      }));
            incidents.stop();
        }
    }

    // 5 - Serialization and comparison.
    {
        const std::vector<fleetapex::SpikeIncident> incidentList = makeIncidents();
        const fleetapex::RunRecord record = makeRecord("bench-run", 17.0, incidentList);
        results.push_back(measure("run_record_json", 300, incidentList.size(),
                                  [&record]() { (void)fleetapex::runRecordToJson(record); }));

        fleetapex::Campaign campaign;
        campaign.id = "bench-campaign";
        campaign.label = "host fixture campaign";
        campaign.scenario = "host fixture";
        for (int i = 0; i < 9; ++i) {
            campaign.runs.push_back(
                makeRecord("bench-run-" + std::to_string(i), 17.0 + i * 0.1, incidentList));
        }
        results.push_back(measure("campaign_csv", 200, campaign.runs.size(),
                                  [&campaign]() { (void)fleetapex::campaignToCsv(campaign); }));
        results.push_back(measure("campaign_text", 200, campaign.runs.size(),
                                  [&campaign]() { (void)fleetapex::campaignToText(campaign); }));

        fleetapex::ComparisonRequest request;
        request.a.resize(3);
        request.b.resize(3);
        for (size_t i = 0; i < 3; ++i) {
            request.a[i] = makeRecord("a" + std::to_string(i), 17.0, incidentList);
            request.b[i] = makeRecord("b" + std::to_string(i), 16.5, incidentList);
        }
        results.push_back(measure("comparison_engine", 200, 6, [&request]() {
            (void)fleetapex::compareConfigurations(request);
        }));
    }

    // -----------------------------------------------------------------------
    // Print the report
    // -----------------------------------------------------------------------
    std::printf("%-28s %10s %10s %10s %10s %10s %12s\n", "HOST MICROBENCHMARK", "iters",
                "input", "median_us", "p95_us", "min_us", "per_sec");
    for (const Result& result : results) {
        std::printf("%-28s %10d %10zu %10.3f %10.3f %10.3f %12.0f\n", result.name.c_str(),
                    result.iterations, result.inputSize, result.medianUs, result.p95Us,
                    result.minUs, result.perSecond);
    }

    // -----------------------------------------------------------------------
    // Deterministic harness checks: never a timing threshold.
    // -----------------------------------------------------------------------
    check(!results.empty(), "at least one benchmark ran");
    check(results.size() >= 14, "every included component has a benchmark");
    for (const Result& result : results) {
        check(result.iterations > 0, "iteration count is reported");
        check(result.medianUs > 0.0, "median is positive");
        check(result.minUs <= result.medianUs + 1e-9, "min <= median");
        check(result.medianUs <= result.maxUs + 1e-9, "median <= max");
        check(result.p95Us >= result.medianUs - 1e-9, "p95 >= median");
        check(result.inputSize > 0 || result.name == "mode_transition",
              "input size is reported");
    }
    const std::string json = resultJson(results);
    check(json.find("\"kind\": \"host_microbenchmark\"") != std::string::npos,
          "output schema marks the result kind");
    check(json.find("\"warmup_iterations\": 20") != std::string::npos,
          "warmup is stated and excluded");
    check(json.find("\"harness\": \"" + std::string(kHarnessVersion) + "\"") !=
              std::string::npos,
          "harness version is recorded");

    std::printf("\nHOST MICROBENCHMARK JSON (save this to compare across commits):\n%s",
                json.c_str());
    std::printf("\nchecks: %d, failures: %d\n", g_checks, g_failures);
    std::printf("RESULT: %s\n", g_failures == 0 ? "PASSED" : "FAILED");
    return g_failures == 0 ? 0 : 1;
}
