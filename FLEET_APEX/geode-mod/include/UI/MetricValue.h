/**
 * FLEET APEX v0.8 - One shared metric value type
 *
 * Every display layer (HUD, dashboard rows, shell summaries and feature status
 * rows) describes a value with this type. It keeps the value's text, its state
 * and the short reason when no source produced it together, so missing data can
 * never be shown as zero and a reason can never be lost between layers.
 *
 * Header-only and Geode-free so every host test and production target shares
 * the same definition.
 */

#ifndef FLEET_APEX_UI_METRIC_VALUE_H
#define FLEET_APEX_UI_METRIC_VALUE_H

#include <string>
#include <utility>

namespace fleetapex {
namespace ui {

/// How a displayed value should be read. The renderer maps this to colour, and
/// tests assert it, so an unavailable value can never be styled like a healthy
/// measurement.
enum class ValueState {
    /// A real, measured value.
    Measured,
    /// No source produced this metric. The value text says why.
    Unavailable,
    /// A cached value that is behind the current window (see note).
    Stale,
    /// A measurement is being collected; too few samples to report.
    Collecting,
    /// A real value exists but rests on too few samples to report a stable
    /// figure (for example an ordered statistic below the classifier minimum).
    /// Distinct from Stale (it describes the current window) and from Missing
    /// (it is a real number, just not yet a sufficient basis).
    Insufficient,
    /// Nothing is being measured in this state (no session, or paused).
    Inactive,
    /// Real data that deserves attention but is not a failure.
    Warning,
    /// Real data indicating a genuine problem.
    Problem
};

/// A single displayed value. `text` is already formatted for the player;
/// `reason` explains an unavailable value or a blocked action in one short
/// sentence. Missing data never carries a numeric text.
struct MetricValue {
    std::string text;
    ValueState state = ValueState::Unavailable;
    std::string reason;
};

inline MetricValue measuredMetricValue(std::string text, std::string reason = std::string()) {
    MetricValue value;
    value.text = std::move(text);
    value.state = ValueState::Measured;
    value.reason = std::move(reason);
    return value;
}

inline MetricValue unavailableMetricValue(std::string reason = std::string(),
                                          std::string text = "UNAVAILABLE") {
    MetricValue value;
    value.text = std::move(text);
    value.state = ValueState::Unavailable;
    value.reason = std::move(reason);
    return value;
}

inline MetricValue metricValueWithState(ValueState state, std::string text,
                                        std::string reason = std::string()) {
    MetricValue value;
    value.text = std::move(text);
    value.state = state;
    value.reason = std::move(reason);
    return value;
}

} // namespace ui
} // namespace fleetapex

#endif // FLEET_APEX_UI_METRIC_VALUE_H
