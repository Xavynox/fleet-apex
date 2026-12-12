/**
 * FLEET APEX v0.7.7 - A/B comparison engine
 *
 * Compares two groups of independent runs and reports what the data supports,
 * including "not enough evidence". This header is Geode-free and host-testable.
 *
 * ---------------------------------------------------------------------------
 * WHY IT REFUSES SO MUCH
 * ---------------------------------------------------------------------------
 * Most "performance improvements" in a mod come from comparing one run against
 * one run, on different levels, at different frame-rate targets, on a device
 * that was hot for the second one. This engine refuses that:
 *
 *   - Both sides need at least kMinRunsForComparison usable runs. One run is
 *     an anecdote, not a distribution.
 *   - Required metadata must match: game version, architecture, OS name, frame
 *     budget target, scenario label and operating mode. A mismatch is
 *     INCOMPATIBLE with the field named.
 *   - Qualifying metadata (device model, OS version, graphics API, thermal
 *     state which is usually unknown) downgrades the result to
 *     CONDITIONALLY COMPATIBLE instead of silently passing.
 *   - An external baseline is allowed, is labelled EXTERNAL, and makes the
 *     result conditional. Metrics it did not measure are reported unavailable,
 *     never as zero.
 *   - A difference is only called clear when it exceeds the run-to-run spread of
 *     both sides and a 1% resolution floor. Otherwise it is "within noise".
 *   - A clear difference is called BENEFIT or REGRESSION, never "proven". The
 *     engine does not enable an optimisation: measured evidence is not consent.
 *
 * Statistics are computed over RUN-LEVEL values (each run contributes one
 * number), so a long run cannot dominate a short one. That is deliberate: it
 * measures the configuration, not the frame count.
 */

#ifndef FLEET_APEX_BENCHMARK_COMPARISON_H
#define FLEET_APEX_BENCHMARK_COMPARISON_H

#include "BenchmarkCampaign.h"

#include <string>
#include <vector>

namespace fleetapex {

/// Three independent runs is the minimum for any statement about a
/// configuration. Two runs cannot distinguish a difference from run-to-run
/// variance, and the engine says so.
constexpr size_t kMinRunsForComparison = 3;

enum class CompareCompatibility : int {
    Compatible = 0,
    /// Comparable, but something a reader must know about differs or is
    /// unknown (device, OS build, thermal state, external provenance).
    ConditionallyCompatible,
    /// A required field differs. The engine refuses to compute a result.
    Incompatible,
    /// Not enough usable runs on one or both sides.
    InsufficientData
};

enum class CompareOutcome : int {
    BenefitObserved = 0,
    RegressionObserved,
    NoClearDifference,
    InsufficientEvidence,
    IncompatibleComparison
};

const char* compareCompatibilityId(CompareCompatibility value);
const char* compareCompatibilityLabel(CompareCompatibility value);
const char* compareOutcomeId(CompareOutcome value);
const char* compareOutcomeLabel(CompareOutcome value);

struct CompatibilityCheck {
    std::string field;
    std::string aValue;
    std::string bValue;
    /// A required check makes a mismatch INCOMPATIBLE; an optional one only
    /// qualifies the result.
    bool required = true;
    bool passed = true;
    /// The values were not both available, so equality could not be checked.
    bool unknown = false;
    std::string detail;
};

struct MetricComparison {
    std::string id;
    std::string label;
    std::string unit;
    bool available = false;
    bool lowerIsBetter = true;

    /// Run-level median of each side, and the spread of the run-level values
    /// (population standard deviation).
    double aValue = 0.0;
    double bValue = 0.0;
    double aSpread = 0.0;
    double bSpread = 0.0;

    /// b - a and its percentage of a.
    double delta = 0.0;
    double percentChange = 0.0;

    /// The difference exceeded the noise floor of both sides.
    bool clear = false;
    /// "better", "worse", "within noise" or "unavailable".
    std::string direction;
    std::string note;
};

struct ComparisonRequest {
    /// Human-readable configuration names, e.g. "v0.7.7 LIGHTWEIGHT".
    std::string aLabel = "A";
    std::string bLabel = "B";
    std::vector<RunRecord> a;
    std::vector<RunRecord> b;
};

struct ComparisonResult {
    CompareCompatibility compatibility = CompareCompatibility::InsufficientData;
    CompareOutcome outcome = CompareOutcome::InsufficientEvidence;

    std::string aLabel;
    std::string bLabel;
    size_t aRuns = 0;
    size_t bRuns = 0;
    /// True when either side contains imported external evidence.
    bool externalInvolved = false;
    /// True when a side only carries aggregates (no frame samples).
    bool aggregateOnlyInvolved = false;

    std::vector<std::string> reasons;
    std::vector<CompatibilityCheck> checks;
    std::vector<MetricComparison> metrics;

    /// One line for the dashboard: outcome plus the headline metric.
    std::string summaryLine() const;
    /// The metric with this id, or nullptr.
    const MetricComparison* metric(const std::string& id) const;
};

/// Compare two configurations. Never throws, never touches files, never
/// changes an optimisation.
ComparisonResult compareConfigurations(const ComparisonRequest& request);

/// Full comparison document: eligibility, checks, metrics, outcome, caveats.
std::string comparisonToJson(const ComparisonResult& result);
std::string comparisonToText(const ComparisonResult& result);

} // namespace fleetapex

#endif // FLEET_APEX_BENCHMARK_COMPARISON_H
