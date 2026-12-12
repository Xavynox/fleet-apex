#include "BenchmarkComparison.h"

#include "BenchmarkJson.h"

#include <algorithm>
#include <cmath>
#include <sstream>

namespace fleetapex {

namespace {

std::string quoted(const std::string& text) {
    return "\"" + json::escape(text) + "\"";
}

bool nearEqual(double a, double b, double tolerance) {
    return std::fabs(a - b) <= tolerance;
}

/// Median of a non-empty vector (copied, because the caller's order matters).
double medianOf(std::vector<double> values) {
    if (values.empty()) return 0.0;
    std::sort(values.begin(), values.end());
    const size_t n = values.size();
    if (n % 2 == 1) return values[n / 2];
    return (values[n / 2 - 1] + values[n / 2]) * 0.5;
}

double spreadOf(const std::vector<double>& values, double mean) {
    if (values.size() < 2) return 0.0;
    double sum = 0.0;
    for (const double value : values) {
        const double difference = value - mean;
        sum += difference * difference;
    }
    return std::sqrt(sum / static_cast<double>(values.size()));
}

double meanOf(const std::vector<double>& values) {
    if (values.empty()) return 0.0;
    double sum = 0.0;
    for (const double value : values) sum += value;
    return sum / static_cast<double>(values.size());
}

std::vector<const RunRecord*> usableOf(const std::vector<RunRecord>& runs) {
    std::vector<const RunRecord*> usable;
    for (const RunRecord& run : runs) {
        if (run.usable()) usable.push_back(&run);
    }
    return usable;
}

void addCheck(std::vector<CompatibilityCheck>& checks, const char* field,
              const std::string& a, const std::string& b, bool required) {
    CompatibilityCheck check;
    check.field = field;
    check.aValue = a;
    check.bValue = b;
    check.required = required;
    if (a.empty() && b.empty()) {
        // Neither side recorded this field: there is nothing to compare, and an
        // absent optional value is not evidence of a difference.
        check.passed = true;
        check.unknown = true;
        check.detail = "both sides unknown (not checked)";
        checks.push_back(check);
        return;
    }
    if (a.empty() || b.empty()) {
        check.passed = false;
        check.unknown = true;
        check.detail = "one side unknown";
        checks.push_back(check);
        return;
    }
    check.passed = a == b;
    check.detail = check.passed ? "match" : "differs";
    checks.push_back(check);
}

void addNumericCheck(std::vector<CompatibilityCheck>& checks, const char* field,
                     bool aAvailable, double a, bool bAvailable, double b,
                     double tolerance, bool required) {
    CompatibilityCheck check;
    check.field = field;
    check.required = required;
    check.aValue = aAvailable ? json::number(a, 2) : std::string();
    check.bValue = bAvailable ? json::number(b, 2) : std::string();
    if (!aAvailable || !bAvailable) {
        check.passed = false;
        check.unknown = true;
        check.detail = "target frame rate not recorded on both sides";
        checks.push_back(check);
        return;
    }
    check.passed = nearEqual(a, b, tolerance);
    check.detail = check.passed ? "match" : "different frame-rate target";
    checks.push_back(check);
}

/// One run-level value per run, for a metric that is meaningful only when the
/// frame statistics exist.
struct Series {
    bool available = false;
    std::vector<double> values;

    void push(bool has, double value) {
        if (!has) return;
        available = true;
        values.push_back(value);
    }
    bool allRunsContributed(size_t runCount) const {
        return available && values.size() == runCount && !values.empty();
    }
};

MetricComparison compareSeries(const std::string& id, const std::string& label,
                               const std::string& unit, const Series& a, const Series& b,
                               size_t aRuns, size_t bRuns, bool lowerIsBetter) {
    MetricComparison metric;
    metric.id = id;
    metric.label = label;
    metric.unit = unit;
    metric.lowerIsBetter = lowerIsBetter;

    if (!a.allRunsContributed(aRuns) || !b.allRunsContributed(bRuns)) {
        metric.direction = "unavailable";
        metric.note = "not measured on every run of both sides";
        return metric;
    }

    metric.available = true;
    metric.aValue = medianOf(a.values);
    metric.bValue = medianOf(b.values);
    metric.aSpread = spreadOf(a.values, meanOf(a.values));
    metric.bSpread = spreadOf(b.values, meanOf(b.values));
    metric.delta = metric.bValue - metric.aValue;
    metric.percentChange =
        std::fabs(metric.aValue) > 0.0 ? metric.delta * 100.0 / metric.aValue : 0.0;

    // Noise floor: the larger run-to-run spread, but never less than 1% of the
    // baseline, so sub-percent wobble on a tight distribution is still noise.
    const double floor = std::max(std::fabs(metric.aValue) * 0.01,
                                  std::max(metric.aSpread, metric.bSpread));
    metric.clear = std::fabs(metric.delta) > floor && std::fabs(metric.percentChange) >= 1.0;
    if (!metric.clear) {
        metric.direction = "within noise";
        metric.note = "delta " + json::number(metric.delta, 3) + " " + unit +
                      " is inside the run-to-run noise floor of " +
                      json::number(floor, 3) + " " + unit;
        return metric;
    }

    const bool lower = metric.delta < 0.0;
    const bool better = lowerIsBetter ? lower : !lower;
    metric.direction = better ? "better" : "worse";
    metric.note = better ? "outside the noise floor in the improving direction"
                         : "outside the noise floor in the worsening direction";
    return metric;
}

} // namespace

const char* compareCompatibilityId(CompareCompatibility value) {
    switch (value) {
        case CompareCompatibility::Compatible: return "compatible";
        case CompareCompatibility::ConditionallyCompatible: return "conditionally_compatible";
        case CompareCompatibility::Incompatible: return "incompatible";
        case CompareCompatibility::InsufficientData: return "insufficient_data";
    }
    return "insufficient_data";
}

const char* compareCompatibilityLabel(CompareCompatibility value) {
    switch (value) {
        case CompareCompatibility::Compatible: return "COMPATIBLE";
        case CompareCompatibility::ConditionallyCompatible: return "CONDITIONALLY COMPATIBLE";
        case CompareCompatibility::Incompatible: return "INCOMPATIBLE RUN";
        case CompareCompatibility::InsufficientData: return "INSUFFICIENT SAMPLES";
    }
    return "INSUFFICIENT SAMPLES";
}

const char* compareOutcomeId(CompareOutcome value) {
    switch (value) {
        case CompareOutcome::BenefitObserved: return "benefit_observed";
        case CompareOutcome::RegressionObserved: return "regression_observed";
        case CompareOutcome::NoClearDifference: return "no_clear_difference";
        case CompareOutcome::InsufficientEvidence: return "insufficient_evidence";
        case CompareOutcome::IncompatibleComparison: return "incompatible_comparison";
    }
    return "insufficient_evidence";
}

const char* compareOutcomeLabel(CompareOutcome value) {
    switch (value) {
        case CompareOutcome::BenefitObserved: return "BENEFIT OBSERVED";
        case CompareOutcome::RegressionObserved: return "REGRESSION OBSERVED";
        case CompareOutcome::NoClearDifference: return "NO CLEAR DIFFERENCE";
        case CompareOutcome::InsufficientEvidence: return "INSUFFICIENT EVIDENCE";
        case CompareOutcome::IncompatibleComparison: return "INCOMPATIBLE COMPARISON";
    }
    return "INSUFFICIENT EVIDENCE";
}

std::string ComparisonResult::summaryLine() const {
    std::ostringstream out;
    out << compareOutcomeLabel(outcome);
    if (compatibility != CompareCompatibility::Compatible &&
        compatibility != CompareCompatibility::ConditionallyCompatible) {
        out << " (" << compareCompatibilityLabel(compatibility) << ")";
    }
    if (const MetricComparison* average = metric("average_frame_ms")) {
        if (average->available) {
            out << " - mean frame ";
            out << (average->delta < 0.0 ? "" : "+") << json::number(average->delta, 2)
                << " ms (" << (average->percentChange < 0.0 ? "" : "+")
                << json::number(average->percentChange, 1) << "%)";
        }
    }
    return out.str();
}

const MetricComparison* ComparisonResult::metric(const std::string& id) const {
    for (const MetricComparison& entry : metrics) {
        if (entry.id == id) return &entry;
    }
    return nullptr;
}

ComparisonResult compareConfigurations(const ComparisonRequest& request) {
    ComparisonResult result;
    result.aLabel = request.aLabel;
    result.bLabel = request.bLabel;

    const std::vector<const RunRecord*> aRuns = usableOf(request.a);
    const std::vector<const RunRecord*> bRuns = usableOf(request.b);
    result.aRuns = aRuns.size();
    result.bRuns = bRuns.size();

    for (const RunRecord* run : aRuns) {
        if (provenanceIsExternal(run->metadata.provenance)) result.externalInvolved = true;
        if (run->metadata.provenance == RunProvenance::ExternalAggregate) {
            result.aggregateOnlyInvolved = true;
        }
    }
    for (const RunRecord* run : bRuns) {
        if (provenanceIsExternal(run->metadata.provenance)) result.externalInvolved = true;
        if (run->metadata.provenance == RunProvenance::ExternalAggregate) {
            result.aggregateOnlyInvolved = true;
        }
    }

    if (result.externalInvolved) {
        result.reasons.push_back(
            "one side contains imported EXTERNAL evidence; it is not an internal capture");
    }
    if (result.aggregateOnlyInvolved) {
        result.reasons.push_back(
            "an aggregate-only baseline cannot supply sample-derived metrics (percentiles, "
            "threshold counts, incidents); those stay unavailable");
    }

    // ---- eligibility -----------------------------------------------------
    if (aRuns.size() < kMinRunsForComparison || bRuns.size() < kMinRunsForComparison) {
        result.compatibility = CompareCompatibility::InsufficientData;
        result.outcome = CompareOutcome::InsufficientEvidence;
        std::ostringstream reason;
        reason << "needs at least " << kMinRunsForComparison
               << " usable independent runs per configuration; this comparison has "
               << aRuns.size() << " and " << bRuns.size();
        result.reasons.push_back(reason.str());
        // Nothing is computed from too few runs: a median of two runs is not a
        // distribution, and the caller must see why rather than a number.
        return result;
    }
    // With enough runs, the default is full compatibility; the checks below
    // downgrade it to CONDITIONALLY COMPATIBLE or INCOMPATIBLE with a reason.
    result.compatibility = CompareCompatibility::Compatible;

    // ---- compatibility checks -------------------------------------------
    // Use the first usable run of each side as the representative metadata.
    if (!aRuns.empty() && !bRuns.empty()) {
        const BenchmarkMetadata& a = aRuns.front()->metadata;
        const BenchmarkMetadata& b = bRuns.front()->metadata;

        addCheck(result.checks, "game_version", a.gameVersion, b.gameVersion, true);
        addCheck(result.checks, "architecture", a.architecture, b.architecture, true);
        addCheck(result.checks, "os_name", a.osName, b.osName, true);
        addCheck(result.checks, "scenario_label", a.scenarioLabel, b.scenarioLabel, true);
        addCheck(result.checks, "operating_mode", a.operatingMode, b.operatingMode, true);
        addNumericCheck(result.checks, "target_fps", a.targetFpsAvailable, a.targetFps,
                        b.targetFpsAvailable, b.targetFps, 1.0, true);
        addCheck(result.checks, "device_model", a.deviceModel, b.deviceModel, false);
        addCheck(result.checks, "os_version", a.osVersion, b.osVersion, false);
        addCheck(result.checks, "graphics_api", a.graphicsApi, b.graphicsApi, false);
        addCheck(result.checks, "thermal_start", a.thermalStart, b.thermalStart, false);
        addCheck(result.checks, "thermal_end", a.thermalEnd, b.thermalEnd, false);

        // A different schema means numbers may mean different things.
        CompatibilityCheck schema;
        schema.field = "schema_version";
        schema.aValue = std::to_string(a.schemaVersion);
        schema.bValue = std::to_string(b.schemaVersion);
        schema.required = true;
        schema.passed = a.schemaVersion == b.schemaVersion;
        schema.detail = schema.passed ? "match" : "benchmark schema differs";
        result.checks.push_back(schema);

        // A different build is incompatible: comparing two versions is the whole
        // point only when the versions are the configurations under test, which
        // is why the caller labels them A and B. The apex version therefore is a
        // QUALIFYING field, not a required one.
    }

    bool incompatible = false;
    bool qualified = false;
    for (const CompatibilityCheck& check : result.checks) {
        if (check.passed) continue;
        if (check.required) {
            incompatible = true;
            result.reasons.push_back(check.field + ": " + check.aValue + " vs " +
                                     check.bValue + " (" + check.detail + ")");
        } else {
            qualified = true;
            result.reasons.push_back(check.field + ": " + check.aValue + " vs " +
                                     check.bValue + " (" + check.detail +
                                     "); result is conditional");
        }
    }

    if (incompatible) {
        result.compatibility = CompareCompatibility::Incompatible;
        result.outcome = CompareOutcome::IncompatibleComparison;
        // A result computed from incompatible runs would be a fabrication.
        return result;
    }
    result.compatibility = (qualified || result.externalInvolved)
                               ? CompareCompatibility::ConditionallyCompatible
                               : CompareCompatibility::Compatible;

    // ---- metrics ---------------------------------------------------------
    // Each side contributes ONE value per run; the median across runs is the
    // configuration's value, and the spread is how much it moved between runs.
    struct Builders {
        Series average, median, p95, p99, p999, worst, fps, overBudget33, overBudget16,
            overBudget50, overBudget100, cpuCallback, recorderOverhead, spikeRate;
    } aSeries, bSeries;

    auto collect = [](const std::vector<const RunRecord*>& runs, Builders& series) {
        for (const RunRecord* run : runs) {
            const bool stats = run->hasFrameStatistics;
            series.average.push(stats, run->averageMs);
            series.median.push(stats, run->medianMs);
            // Ordered statistics come from the same sample window as the
            // percentiles; an aggregate-only baseline has the mean but not
            // these, and they must not be invented from it.
            const bool ordered = stats && run->hasOrderedStatistics;
            series.p95.push(ordered, run->p95Ms);
            series.p99.push(ordered, run->p99Ms);
            // A P99.9 from an inadequately small sample is not a tail: it is
            // excluded rather than compared as if it were one.
            series.p999.push(ordered && run->p999Reliable, run->p999Ms);
            series.worst.push(ordered, run->maxMs);
            series.fps.push(stats, run->averageFps);
            series.overBudget16.push(ordered, static_cast<double>(run->thresholdCounts[0]));
            series.overBudget33.push(ordered, static_cast<double>(run->thresholdCounts[2]));
            series.overBudget50.push(ordered, static_cast<double>(run->thresholdCounts[3]));
            series.overBudget100.push(ordered, static_cast<double>(run->thresholdCounts[4]));
            series.cpuCallback.push(run->hasCpuCallback, run->cpuCallbackAverageMs);
            series.recorderOverhead.push(run->hasRecorderOverhead,
                                         run->recorderOverheadAverageMs);
            series.spikeRate.push(
                run->hasIncidentCounts,
                run->incidentRatePerMinute(IncidentType::FrameTimeSpike));
        }
    };
    collect(aRuns, aSeries);
    collect(bRuns, bSeries);

    const size_t aCount = aRuns.size();
    const size_t bCount = bRuns.size();
    result.metrics.push_back(compareSeries("average_frame_ms", "mean frame time", "ms",
                                           aSeries.average, bSeries.average, aCount, bCount,
                                           true));
    result.metrics.push_back(compareSeries("median_frame_ms", "median frame time", "ms",
                                           aSeries.median, bSeries.median, aCount, bCount,
                                           true));
    result.metrics.push_back(compareSeries("p95_frame_ms", "p95 frame time", "ms",
                                           aSeries.p95, bSeries.p95, aCount, bCount, true));
    result.metrics.push_back(compareSeries("p99_frame_ms", "p99 frame time", "ms",
                                           aSeries.p99, bSeries.p99, aCount, bCount, true));
    result.metrics.push_back(compareSeries("p999_frame_ms", "p99.9 frame time", "ms",
                                           aSeries.p999, bSeries.p999, aCount, bCount, true));
    result.metrics.push_back(compareSeries("worst_frame_ms", "worst frame", "ms",
                                           aSeries.worst, bSeries.worst, aCount, bCount,
                                           true));
    result.metrics.push_back(compareSeries("average_fps", "mean FPS", "fps", aSeries.fps,
                                           bSeries.fps, aCount, bCount, false));
    result.metrics.push_back(compareSeries("frames_over_16_67ms", "frames >= 16.67 ms",
                                           "frames", aSeries.overBudget16,
                                           bSeries.overBudget16, aCount, bCount, true));
    result.metrics.push_back(compareSeries("frames_over_33_3ms", "frames >= 33.3 ms",
                                           "frames", aSeries.overBudget33,
                                           bSeries.overBudget33, aCount, bCount, true));
    result.metrics.push_back(compareSeries("frames_over_50ms", "frames >= 50 ms", "frames",
                                           aSeries.overBudget50, bSeries.overBudget50,
                                           aCount, bCount, true));
    result.metrics.push_back(compareSeries("frames_over_100ms", "frames >= 100 ms",
                                           "frames", aSeries.overBudget100,
                                           bSeries.overBudget100, aCount, bCount, true));
    result.metrics.push_back(compareSeries("cpu_callback_ms", "gameplay CPU callback",
                                           "ms", aSeries.cpuCallback, bSeries.cpuCallback,
                                           aCount, bCount, true));
    result.metrics.push_back(compareSeries("recorder_overhead_ms", "recorder overhead",
                                           "ms", aSeries.recorderOverhead,
                                           bSeries.recorderOverhead, aCount, bCount, true));
    result.metrics.push_back(compareSeries("frame_spikes_per_minute",
                                           "frame spikes per minute", "/min",
                                           aSeries.spikeRate, bSeries.spikeRate, aCount,
                                           bCount, true));

    // ---- outcome ---------------------------------------------------------
    // The primary metrics decide the verdict: mean frame time, the p95/p99
    // tail and severe-spike frequency. A higher mean FPS cannot hide a worse
    // tail, because both are reported and both count.
    const char* primary[] = {"average_frame_ms", "p95_frame_ms", "p99_frame_ms",
                             "frame_spikes_per_minute"};
    bool anyBetter = false;
    bool anyWorse = false;
    for (const char* id : primary) {
        const MetricComparison* entry = result.metric(id);
        if (entry == nullptr || !entry->available || !entry->clear) continue;
        if (entry->direction == "better") anyBetter = true;
        if (entry->direction == "worse") anyWorse = true;
    }

    if (anyBetter && anyWorse) {
        result.outcome = CompareOutcome::NoClearDifference;
        result.reasons.push_back(
            "mixed evidence: at least one primary metric improved while another worsened, "
            "so no single conclusion is supported");
    } else if (anyBetter) {
        result.outcome = CompareOutcome::BenefitObserved;
    } else if (anyWorse) {
        result.outcome = CompareOutcome::RegressionObserved;
    } else {
        result.outcome = CompareOutcome::NoClearDifference;
        result.reasons.push_back(
            "every primary metric sits inside the run-to-run noise floor");
    }

    result.reasons.push_back(
        "this is a measured difference over " + std::to_string(aCount) + " and " +
        std::to_string(bCount) +
        " independent runs, not a statistical proof and not permission to enable an "
        "optimisation");
    if (result.compatibility == CompareCompatibility::ConditionallyCompatible) {
        result.reasons.push_back(
            "conditions differ or are unknown; repeat both configurations under the same "
            "conditions before relying on this result");
    }
    return result;
}

std::string comparisonToJson(const ComparisonResult& result) {
    std::ostringstream out;
    out << "{\n";
    out << "  \"tool\": \"fleet-apex-benchmark-comparison\",\n";
    out << "  \"schema\": " << kBenchmarkSchemaVersion << ",\n";
    out << "  \"a_label\": " << quoted(result.aLabel) << ",\n";
    out << "  \"b_label\": " << quoted(result.bLabel) << ",\n";
    out << "  \"a_runs\": " << result.aRuns << ",\n";
    out << "  \"b_runs\": " << result.bRuns << ",\n";
    out << "  \"min_runs\": " << kMinRunsForComparison << ",\n";
    out << "  \"compatibility\": \"" << compareCompatibilityId(result.compatibility)
        << "\",\n";
    out << "  \"outcome\": \"" << compareOutcomeId(result.outcome) << "\",\n";
    out << "  \"external_involved\": " << json::boolean(result.externalInvolved) << ",\n";
    out << "  \"aggregate_only_involved\": " << json::boolean(result.aggregateOnlyInvolved)
        << ",\n";
    out << "  \"reasons\": [";
    for (size_t i = 0; i < result.reasons.size(); ++i) {
        if (i) out << ", ";
        out << quoted(result.reasons[i]);
    }
    out << "],\n";
    out << "  \"checks\": [";
    for (size_t i = 0; i < result.checks.size(); ++i) {
        const CompatibilityCheck& check = result.checks[i];
        if (i) out << ", ";
        out << "{\"field\": " << quoted(check.field) << ", \"required\": "
            << json::boolean(check.required) << ", \"passed\": "
            << json::boolean(check.passed) << ", \"unknown\": "
            << json::boolean(check.unknown) << ", \"a\": " << quoted(check.aValue)
            << ", \"b\": " << quoted(check.bValue) << ", \"detail\": "
            << quoted(check.detail) << "}";
    }
    out << "],\n";
    out << "  \"metrics\": [";
    for (size_t i = 0; i < result.metrics.size(); ++i) {
        const MetricComparison& metric = result.metrics[i];
        if (i) out << ", ";
        out << "{\"id\": " << quoted(metric.id) << ", \"label\": " << quoted(metric.label)
            << ", \"unit\": " << quoted(metric.unit) << ", \"available\": "
            << json::boolean(metric.available) << ", \"lower_is_better\": "
            << json::boolean(metric.lowerIsBetter) << ", \"a\": "
            << (metric.available ? json::number(metric.aValue, 4) : std::string("null"))
            << ", \"b\": "
            << (metric.available ? json::number(metric.bValue, 4) : std::string("null"))
            << ", \"a_spread\": "
            << (metric.available ? json::number(metric.aSpread, 4) : std::string("null"))
            << ", \"b_spread\": "
            << (metric.available ? json::number(metric.bSpread, 4) : std::string("null"))
            << ", \"delta\": "
            << (metric.available ? json::number(metric.delta, 4) : std::string("null"))
            << ", \"percent_change\": "
            << (metric.available ? json::number(metric.percentChange, 2)
                                 : std::string("null"))
            << ", \"clear\": " << json::boolean(metric.clear) << ", \"direction\": "
            << quoted(metric.direction) << ", \"note\": " << quoted(metric.note) << "}";
    }
    out << "]\n}\n";
    return out.str();
}

std::string comparisonToText(const ComparisonResult& result) {
    std::ostringstream out;
    out << "FLEET APEX comparison\n";
    out << "  A: " << result.aLabel << " (" << result.aRuns << " usable run(s))\n";
    out << "  B: " << result.bLabel << " (" << result.bRuns << " usable run(s))\n";
    out << "  eligibility: " << compareCompatibilityLabel(result.compatibility) << "\n";
    out << "  outcome: " << compareOutcomeLabel(result.outcome) << "\n";
    if (result.externalInvolved) out << "  note: EXTERNAL baseline involved\n";
    if (result.aggregateOnlyInvolved) {
        out << "  note: an aggregate-only baseline cannot supply sample-derived metrics\n";
    }

    out << "\nCHECKS\n";
    for (const CompatibilityCheck& check : result.checks) {
        out << "  " << (check.passed ? "PASS" : (check.required ? "FAIL" : "QUALIFY"))
            << "  " << check.field << ": " << check.aValue << " vs " << check.bValue
            << " (" << check.detail << ")\n";
    }

    out << "\nMETRICS (A -> B, medians over runs)\n";
    for (const MetricComparison& metric : result.metrics) {
        if (!metric.available) {
            out << "  " << metric.label << ": UNAVAILABLE (" << metric.note << ")\n";
            continue;
        }
        out << "  " << metric.label << ": " << json::number(metric.aValue, 3) << " -> "
            << json::number(metric.bValue, 3) << " " << metric.unit << "  ("
            << (metric.delta < 0.0 ? "" : "+") << json::number(metric.delta, 3) << ", "
            << (metric.percentChange < 0.0 ? "" : "+")
            << json::number(metric.percentChange, 2) << "%)  spread +/-"
            << json::number(std::max(metric.aSpread, metric.bSpread), 3) << "  "
            << metric.direction << "\n";
    }

    out << "\nREASONS\n";
    for (const std::string& reason : result.reasons) {
        out << "  - " << reason << "\n";
    }
    out << "\n  Lower frame time, lower spike frequency and lower callback time are better.\n"
           "  Higher FPS is only better at the same target and conditions.\n"
           "  A result is never a licence to enable an optimisation.\n";
    return out.str();
}

} // namespace fleetapex
