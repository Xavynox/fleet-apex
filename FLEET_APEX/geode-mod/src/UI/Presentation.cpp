#include "UI/Presentation.h"

// FLEET_APEX_VERSION: the single build-time version definition (CMake sets it
// for every target; FleetCore.h owns the host-test fallback).
#include "FleetCore.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <string>
#include <utility>
#include <vector>

namespace fleetapex {
namespace ui {

namespace {

constexpr size_t kNoteWrapChars = 58;

/// Write an explanation into a row's RESERVED slots. The slot count comes from
/// the row schema, so the text is what moves between refreshes, never the
/// geometry. A note longer than its slots is clipped to them with a trailing
/// marker: overflow is bounded instead of overlapping the next row.
void setNote(Metric& metric, const std::string& note) {
    if (metric.noteSlots == 0) return;
    metric.noteLines = wrapText(note, kNoteWrapChars);
    if (metric.noteLines.size() > metric.noteSlots) {
        metric.noteLines.resize(metric.noteSlots);
        std::string& last = metric.noteLines.back();
        if (last.size() > 3) {
            last.resize(last.size() - 3);
            last += "...";
        }
    }
}

Metric unavailable(const std::string& label, const std::string& value,
                   const std::string& note = std::string(), ValueState state = ValueState::Unavailable) {
    Metric m;
    m.label = label;
    m.value = value;
    m.state = state;
    m.noteSlots = kNoteSlotsStandard;
    if (!note.empty()) setNote(m, note);
    return m;
}

Metric measured(const std::string& label, const std::string& value,
                const std::string& note = std::string(), ValueState state = ValueState::Measured) {
    return unavailable(label, value, note, state);
}

bool hasSamples(const Profiler::PerformanceSnapshot& snap) {
    return snap.hasValidData && snap.frameSamples > 0;
}

/// Median / P99 / worst share one rule: they are ordered statistics that may be
/// behind the retained window, so freshness travels with the number.
Metric orderedStatistic(const std::string& label, double value,
                        const Profiler::PerformanceSnapshot& snap) {
    if (!hasSamples(snap)) {
        return unavailable(label, "NOT MEASURED", "no frame intervals recorded yet",
                           ValueState::Collecting);
    }
    if (!snap.current.orderedStatisticsFresh) {
        char note[160];
        std::snprintf(note, sizeof(note), "STALE - %zu samples since recompute (window %zu)",
                      snap.current.samplesSinceOrderedRecompute,
                      snap.current.orderedStatisticsSamples);
        return unavailable(label, formatMs(value), note, ValueState::Stale);
    }
    // The value is real, but the classifier would not issue a verdict on fewer
    // than its minimum sample basis. Report it as insufficient rather than as a
    // settled measurement.
    if (snap.frameSamples < BottleneckClassifier::kMinSamples) {
        char note[128];
        std::snprintf(note, sizeof(note), "INSUFFICIENT - %zu of %zu samples",
                      snap.frameSamples, BottleneckClassifier::kMinSamples);
        return unavailable(label, formatMs(value), note, ValueState::Insufficient);
    }
    return measured(label, formatMs(value));
}

std::string classificationName(const EngineView& view) {
    if (!view.analysis) return "NO ANALYSIS";
    return BottleneckClassifier::stateName(view.analysis->bottleneck);
}

/// Serialises the states that mean "this is a diagnostic outcome, not a fault".
bool isHealthyState(BottleneckClassifier::BottleneckState state) {
    return state == BottleneckClassifier::BottleneckState::STABLE;
}

ValueState classificationState(const EngineView& view) {
    if (!view.analysis || !view.hasAnalysis) return ValueState::Inactive;
    if (!view.analysis->classificationValid) {
        // Nothing measured can support a classification: insufficient evidence.
        // A valid classification that needs attention is a Warning instead.
        return ValueState::Insufficient;
    }
    if (isHealthyState(view.analysis->bottleneck)) return ValueState::Measured;
    if (view.analysis->bottleneck == BottleneckClassifier::BottleneckState::FRAME_TIME_UNSTABLE) {
        return ValueState::Warning;
    }
    return ValueState::Problem;
}

std::string speechSession(const EngineView& view) {
    const std::string state = view.sessionState ? view.sessionState : "none";
    if (state == "active") return view.paused ? "ACTIVE (PAUSED)" : "ACTIVE";
    if (state == "loading") return "LEVEL LOADING";
    return "NO ACTIVE SESSION";
}

/// A metric whose note is written by the caller directly. Kept here so every
/// direct Metric construction in this file reserves slots the same way.
Metric noteSlotsMetric(std::string label, std::string value, size_t slots) {
    Metric m;
    m.label = std::move(label);
    m.value = std::move(value);
    m.noteSlots = slots;
    return m;
}

Metric sessionMetric(const EngineView& view) {
    const std::string state = view.sessionState ? view.sessionState : "none";
    std::string note;
    if (!view.levelName.empty()) {
        note = "level: " + view.levelName;
    } else {
        note = "frame intervals are only recorded inside a level";
    }
    if (state == "active") {
        if (view.paused) {
            return unavailable("SESSION", "PAUSED", "frame window discarded on pause and resume",
                               ValueState::Inactive);
        }
        return measured("SESSION", "ACTIVE", note);
    }
    if (state == "loading") {
        return unavailable("SESSION", "LOADING", "waiting for the level to finish loading",
                           ValueState::Collecting);
    }
    return unavailable("SESSION", "NONE", note, ValueState::Inactive);
}

Metric classificationMetric(const EngineView& view) {
    if (!view.analysis || !view.hasAnalysis) {
        // Same reserved width as the analysed branches: the first analysis pass
        // must not change this row's height (that was a structural rebuild).
        Metric m = unavailable("CLASSIFICATION", "NO ANALYSIS YET",
                               "passive analysis has not run for this session",
                               ValueState::Inactive);
        m.noteSlots = kNoteSlotsWide;
        return m;
    }
    Metric m;
    m.label = "CLASSIFICATION";
    m.value = classificationName(view);
    m.state = classificationState(view);
    // Free-form engine text: three reserved slots, still a fixed row height.
    m.noteSlots = kNoteSlotsWide;
    std::string note = view.analysis->classificationReason;
    if (!view.analysis->classificationValid) {
        note = note.empty() ? "evidence does not support a source" : ("not established: " + note);
    }
    if (!note.empty()) setNote(m, note);
    return m;
}

Metric validityMetric(const EngineView& view) {
    if (!view.analysis || !view.hasAnalysis) {
        return unavailable("ANALYSIS VALIDITY", "NO ANALYSIS YET", "", ValueState::Inactive);
    }
    if (view.analysis->classificationValid) {
        return measured("ANALYSIS VALIDITY", "ESTABLISHED",
                        "a classification is supported by measured evidence");
    }
    return unavailable("ANALYSIS VALIDITY", "NOT ESTABLISHED",
                       "the source of the frame-time behaviour is not identified",
                       ValueState::Warning);
}

Metric freshnessMetric(const EngineView& view) {
    if (!view.snapshot || !hasSamples(*view.snapshot)) {
        return unavailable("ORDERED STATS", "NOT MEASURED", "no frame intervals yet",
                           ValueState::Collecting);
    }
    if (!view.snapshot->current.orderedStatisticsFresh) {
        char value[96];
        std::snprintf(value, sizeof(value), "STALE (+%zu)",
                      view.snapshot->current.samplesSinceOrderedRecompute);
        return unavailable("ORDERED STATS", value,
                           "median, P99 and worst describe an earlier window state",
                           ValueState::Stale);
    }
    return measured("ORDERED STATS", "FRESH", "median, P99 and worst describe the retained window");
}

void pushLevelSection(std::vector<Section>& sections, const EngineView& view) {
    Section level;
    level.title = "LEVEL ANALYSIS";

    if (!view.hasProfile || !view.profile) {
        const bool loading = view.sessionState && std::string(view.sessionState) == "loading";
        const std::string note = loading ? "level scan in progress"
                                        : "no completed level scan in this session";
        const ValueState state = loading ? ValueState::Collecting : ValueState::Inactive;
        for (const char* label : {"LEVEL OBJECTS", "STATIC OBJECTS", "DYNAMIC OBJECTS",
                                  "OCCUPIED REGIONS", "STRUCTURAL WEIGHT",
                                  "OBJECTS PER REGION", "COMPLEX TRIGGERS", "SPAWNERS",
                                  "PARTICLE SYSTEMS", "REALTIME GLOW",
                                  "STRUCTURAL HINT", "REGION GRID"}) {
            level.metrics.push_back(unavailable(label, "UNAVAILABLE", note, state));
        }
        sections.push_back(std::move(level));
        return;
    }

    const auto& p = *view.profile;

    level.metrics.push_back(measured("LEVEL OBJECTS", formatCount(p.totalObjectCount),
                                     "level content, not CPU time"));
    level.metrics.push_back(measured("STATIC OBJECTS", formatCount(p.staticObjectCount),
                                     "objects reported static by the analyzer"));
    level.metrics.push_back(measured("DYNAMIC OBJECTS", formatCount(p.dynamicObjectCount),
                                     "total minus static, derived"));
    level.metrics.push_back(measured("OCCUPIED REGIONS", formatCount(p.regions.size()),
                                     "occupied 1000-unit spatial buckets"));
    level.metrics.push_back(measured("STRUCTURAL WEIGHT", formatDouble(p.estimatedTotalCost, 2),
                                     "dimensionless structural cost, never milliseconds"));
    level.metrics.push_back(measured("OBJECTS PER REGION", formatDouble(p.overallDensity, 2),
                                     "mean objects per occupied region"));
    level.metrics.push_back(measured("COMPLEX TRIGGERS", p.hasComplexTriggers ? "YES" : "NO"));
    level.metrics.push_back(measured("SPAWNERS", p.hasSpawners ? "YES" : "NO"));
    level.metrics.push_back(measured("PARTICLE SYSTEMS", p.hasParticleSystems ? "YES" : "NO"));
    level.metrics.push_back(measured("REALTIME GLOW", p.realtimeGlow ? "YES" : "NO"));
    if (p.primaryBottleneck.empty()) {
        level.metrics.push_back(unavailable("STRUCTURAL HINT", "NONE",
                                            "level composition did not favour a category",
                                            ValueState::Inactive));
    } else {
        level.metrics.push_back(measured("STRUCTURAL HINT", p.primaryBottleneck,
                                         "hint from level content, not a measured bottleneck",
                                         ValueState::Warning));
    }
    if (p.regionsTruncated) {
        level.metrics.push_back(unavailable("REGION GRID", "TRUNCATED",
                                            "region cap reached; later objects share buckets",
                                            ValueState::Warning));
    } else {
        level.metrics.push_back(measured("REGION GRID", "COMPLETE"));
    }

    sections.push_back(std::move(level));
}

void pushBottleneckSection(std::vector<Section>& sections, const EngineView& view) {
    Section b;
    b.title = "BOTTLENECK ANALYSIS";

    b.metrics.push_back(classificationMetric(view));

    if (!view.analysis || !view.hasAnalysis) {
        b.metrics.push_back(unavailable("SOURCE IDENTIFIED", "NO", "", ValueState::Inactive));
    } else if (view.analysis->classificationValid) {
        b.metrics.push_back(measured("SOURCE IDENTIFIED", "YES"));
    } else {
        b.metrics.push_back(unavailable("SOURCE IDENTIFIED", "NO",
                                        "unidentified is not the same as healthy",
                                        ValueState::Warning));
    }

    // CPU evidence: only real when an instrumented callback was bracketed.
    if (view.analysis && view.hasAnalysis && view.analysis->cpuCallbackMeasured) {
        b.metrics.push_back(measured("CPU CALLBACK", formatMs(view.analysis->cpuCallbackMs) + " ms",
                                     "instrumented callback duration, not whole-frame CPU work"));
    } else {
        b.metrics.push_back(unavailable("CPU CALLBACK", "NOT INSTRUMENTED",
                                        "no callback is bracketed, so no CPU time exists",
                                        ValueState::Unavailable));
    }

    // How many callback durations exist for this session. A real count, so
    // "measured" can be distinguished from "nothing was ever bracketed".
    if (view.analysis && view.hasAnalysis) {
        b.metrics.push_back(measured("CALLBACK SAMPLES",
                                     formatCount(view.analysis->callbackMeasurementCount),
                                     view.analysis->callbackMeasurementCount == 0
                                         ? "no gameplay callback measured yet"
                                         : "one duration per instrumented callback"));
    } else {
        b.metrics.push_back(unavailable("CALLBACK SAMPLES", "NO ANALYSIS YET", "",
                                        ValueState::Inactive));
    }

    // GPU evidence: no validated timer exists on any supported platform.
    if (view.snapshot && view.snapshot->current.gpuTimeValid) {
        b.metrics.push_back(measured("GPU TIME", formatMs(view.snapshot->current.gpuTimeMs) + " ms"));
    } else {
        b.metrics.push_back(unavailable("GPU TIME", "UNAVAILABLE",
                                        "no GPU timer is implemented on this platform"));
    }

    // Measured interval against the classifier's own target. The target is the
    // classifier's real configured value, never assumed to be 60 FPS here.
    if (view.analysis && view.hasAnalysis && view.analysis->hasFrameData &&
        view.targetFrameTimeMs > 0.0) {
        const double ratio = view.analysis->averageFrameTimeMs / view.targetFrameTimeMs;
        char ratioText[64];
        std::snprintf(ratioText, sizeof(ratioText), "%.2fx target", ratio);
        b.metrics.push_back(measured("MEAN vs TARGET",
                                     formatMs(view.analysis->averageFrameTimeMs) + " / " +
                                         formatMs(view.targetFrameTimeMs) + " ms",
                                     std::string(ratioText) + " (" +
                                         formatMs(view.targetFrameTimeMs) + " ms)",
                                     ratio > 1.3 ? ValueState::Warning : ValueState::Measured));
    } else if (view.analysis && view.hasAnalysis && view.analysis->hasFrameData) {
        b.metrics.push_back(unavailable("MEAN vs TARGET",
                                        formatMs(view.analysis->averageFrameTimeMs) + " ms",
                                        "the classifier target is not available",
                                        ValueState::Insufficient));
    } else {
        b.metrics.push_back(unavailable("MEAN vs TARGET", "NOT MEASURED", "",
                                        ValueState::Collecting));
    }

    if (view.analysis && view.hasAnalysis && view.analysis->hasFrameData) {
        b.metrics.push_back(measured("STABILITY", formatDouble(view.analysis->stabilityScore, 2),
                                     "1.00 means perfectly even intervals"));
    } else {
        b.metrics.push_back(unavailable("STABILITY", "NOT MEASURED", "", ValueState::Collecting));
    }

    if (view.analysis && view.hasAnalysis) {
        b.metrics.push_back(measured("SAMPLE BASIS",
                                     formatCount(view.analysis->sampleCount) + " samples",
                                     view.analysis->sufficientSamples
                                         ? "meets the classifier minimum"
                                         : "below the classifier minimum of 5"));
    } else {
        b.metrics.push_back(unavailable("SAMPLE BASIS", "NO ANALYSIS YET", "",
                                        ValueState::Inactive));
    }

    b.metrics.push_back(freshnessMetric(view));

    if (view.analysis && view.hasAnalysis) {
        b.metrics.push_back(measured("DIAGNOSTIC", "AVAILABLE",
                                     view.analysis->diagnostic));
    } else {
        b.metrics.push_back(unavailable("DIAGNOSTIC", "NO ANALYSIS YET", "",
                                        ValueState::Inactive));
    }

    sections.push_back(std::move(b));
}

void pushEngineSection(std::vector<Section>& sections, const EngineView& view) {
    Section e;
    e.title = "ENGINE STATUS";

    e.metrics.push_back(view.modReady ? measured("CORE", "READY")
                                      : unavailable("CORE", "NOT READY", "", ValueState::Problem));
    e.metrics.push_back(view.profilingEnabled
                            ? measured("PROFILER", "ENABLED", "observes one interval per frame")
                            : unavailable("PROFILER", "DISABLED",
                                          "profiling is switched off in config",
                                          ValueState::Inactive));

    if (view.snapshot) {
        e.metrics.push_back(measured("FRAME SAMPLES", formatCount(view.snapshot->frameSamples),
                                     view.snapshot->hasValidData ? "valid intervals retained"
                                                                 : "no valid interval yet"));
    } else {
        e.metrics.push_back(unavailable("FRAME SAMPLES", "UNAVAILABLE", "", ValueState::Inactive));
    }

    e.metrics.push_back(measured("SESSION STATE", speechSession(view)));
    e.metrics.push_back(measured("SESSION ID", view.sessionGeneration == 0
                                                   ? std::string("NONE")
                                                   : formatCount(view.sessionGeneration),
                                 "monotonic session counter, not a level id"));

    if (view.levelAnalysisEnabled) {
        e.metrics.push_back(measured("LEVEL ANALYZER",
                                     (view.hasProfile ? "SCANNED" : "IDLE"),
                                     view.hasProfile ? "structural profile finalised"
                                                     : "no finalised profile yet"));
    } else {
        e.metrics.push_back(unavailable("LEVEL ANALYZER", "DISABLED",
                                        "level analysis is switched off in config",
                                        ValueState::Inactive));
    }

    e.metrics.push_back(view.hasAnalysis
                            ? measured("ADAPTIVE ENGINE", "ANALYSED",
                                       "passive analysis only; no optimisation is applied")
                            : unavailable("ADAPTIVE ENGINE", "IDLE",
                                          "no analysis has run for this session",
                                          ValueState::Inactive));

    // The actuation layer is implemented in v0.7: the row reports what the
    // engine's layer is actually doing instead of claiming that no optimiser
    // exists. When the layer is not exposed it is said to be unavailable,
    // which is a different fact from "not implemented".
    if (view.optimization.available) {
        if (view.optimization.appliedNow == 0) {
            e.metrics.push_back(unavailable(
                "OPTIMISATION LAYER", "IMPLEMENTED, NONE APPLIED",
                "the actuation layer is live and currently applies nothing",
                ValueState::Inactive));
        } else {
            e.metrics.push_back(measured(
                "OPTIMISATION LAYER", "IMPLEMENTED",
                formatCount(view.optimization.appliedNow) + " currently applied"));
        }
    } else {
        e.metrics.push_back(unavailable("OPTIMISATION LAYER", "UNAVAILABLE",
                                        "the engine did not expose its actuation layer",
                                        ValueState::Unavailable));
    }
    e.metrics.push_back(measured("AUTO OPTIMISATION FLAG",
                                 view.autoOptimizationEnabled ? "SET" : "CLEAR",
                                 "an actuation flag only; no optimiser exists to honour it",
                                 view.autoOptimizationEnabled ? ValueState::Warning
                                                              : ValueState::Measured));

    sections.push_back(std::move(e));
}

} // namespace

const char* valueStateName(ValueState state) {
    switch (state) {
        case ValueState::Measured: return "measured";
        case ValueState::Unavailable: return "unavailable";
        case ValueState::Stale: return "stale";
        case ValueState::Collecting: return "collecting";
        case ValueState::Insufficient: return "insufficient";
        case ValueState::Inactive: return "inactive";
        case ValueState::Warning: return "warning";
        case ValueState::Problem: return "problem";
    }
    return "unavailable";
}

std::string formatDelta(double ms) {
    char text[64];
    std::snprintf(text, sizeof(text), "%+.2f ms", ms);
    return text;
}

std::string formatDouble(double value, int decimals) {
    if (!std::isfinite(value)) return "UNAVAILABLE";
    if (decimals < 0) decimals = 0;
    if (decimals > 6) decimals = 6;
    char buffer[64];
    std::snprintf(buffer, sizeof(buffer), "%.*f", decimals, value);
    return std::string(buffer);
}

std::string formatMs(double ms, int decimals) {
    return formatDouble(ms, decimals);
}

std::string formatFps(double fps) {
    return formatDouble(fps, 1);
}

std::string formatCount(uint64_t value) {
    char buffer[32];
    std::snprintf(buffer, sizeof(buffer), "%llu",
                  static_cast<unsigned long long>(value));
    return std::string(buffer);
}

std::string formatPercent(double ratio) {
    if (!std::isfinite(ratio)) return std::string();
    if (ratio < 0.0) ratio = 0.0;
    if (ratio > 1.0) ratio = 1.0;
    char buffer[32];
    std::snprintf(buffer, sizeof(buffer), "%.0f %%", ratio * 100.0);
    return std::string(buffer);
}

float rowHeightForSlots(size_t noteSlots) {
    return kRowBaseHeight + kRowNoteLineHeight * static_cast<float>(noteSlots);
}

std::vector<std::string> wrapText(const std::string& text, size_t maxChars) {
    std::vector<std::string> lines;
    if (maxChars < 8) maxChars = 8;

    std::string current;
    size_t index = 0;
    while (index < text.size()) {
        while (index < text.size() && text[index] == ' ') ++index;
        if (index >= text.size()) break;

        size_t wordEnd = index;
        while (wordEnd < text.size() && text[wordEnd] != ' ') ++wordEnd;
        std::string word = text.substr(index, wordEnd - index);
        index = wordEnd;

        // A single word longer than the line is hard-split so nothing overflows.
        while (word.size() > maxChars) {
            if (!current.empty()) {
                lines.push_back(current);
                current.clear();
            }
            lines.push_back(word.substr(0, maxChars));
            word = word.substr(maxChars);
        }

        if (current.empty()) {
            current = word;
        } else if (current.size() + 1 + word.size() <= maxChars) {
            current += " ";
            current += word;
        } else {
            lines.push_back(current);
            current = word;
        }
    }
    if (!current.empty()) lines.push_back(current);
    return lines;
}

GraphModel buildGraph(const Profiler::PerformanceSnapshot& snapshot, size_t budget) {
    GraphModel graph;
    if (budget == 0) budget = 1;

    const auto& history = snapshot.frameHistory;
    if (history.empty()) {
        graph.available = false;
        graph.emptyReason = "NO FRAME INTERVALS RECORDED YET";
        return graph;
    }

    const size_t total = history.size();
    const size_t keep = std::min(total, budget);
    const size_t firstKept = total - keep;
    graph.droppedSamples = firstKept;
    graph.sampleCount = keep;

    double sum = 0.0;
    for (size_t i = firstKept; i < total; ++i) sum += history[i];
    const double mean = keep > 0 ? sum / static_cast<double>(keep) : 0.0;

    double minMs = history[firstKept];
    double maxMs = history[firstKept];
    for (size_t i = firstKept; i < total; ++i) {
        minMs = std::min(minMs, history[i]);
        maxMs = std::max(maxMs, history[i]);
    }

    double scaleMax = std::max(maxMs * 1.05, kGraphMinimumScaleMs);
    if (!std::isfinite(scaleMax) || scaleMax <= 0.0) scaleMax = kGraphMinimumScaleMs;

    graph.points.reserve(keep);
    for (size_t i = firstKept; i < total; ++i) {
        GraphPoint point;
        point.ms = static_cast<float>(history[i]);
        double ratio = history[i] / scaleMax;
        if (!std::isfinite(ratio)) ratio = 1.0;
        ratio = std::max(0.0, std::min(1.0, ratio));
        // 0 at the bottom of the plot, 1 at the top: a slower frame draws higher.
        point.normalised = static_cast<float>(ratio);
        point.spike = mean > 0.0 && history[i] >= kGraphSpikeFactor * mean;
        if (point.spike) ++graph.spikeCount;
        graph.points.push_back(point);
    }

    graph.available = true;
    graph.minMs = minMs;
    graph.maxMs = maxMs;
    graph.meanMs = mean;
    graph.scaleMaxMs = scaleMax;

    std::string caption = formatCount(keep) + " intervals | mean " + formatMs(mean) +
                          " ms | peak " + formatMs(maxMs) + " ms";
    if (graph.spikeCount > 0) {
        caption += " | " + formatCount(graph.spikeCount) + " spike";
        if (graph.spikeCount != 1) caption += "s";
    }
    if (graph.droppedSamples > 0) {
        caption += " | oldest " + formatCount(graph.droppedSamples) + " not drawn";
    }
    graph.caption = caption;
    return graph;
}

HudModel buildHud(const EngineView& view) {
    HudModel model;
    model.title = "FLEET APEX";

    // 1. FPS
    if (!view.snapshot) {
        model.lines.push_back(unavailable("FPS", "--", "", ValueState::Inactive));
    } else if (!hasSamples(*view.snapshot)) {
        model.lines.push_back(unavailable("FPS", "COLLECTING", "", ValueState::Collecting));
    } else if (!view.snapshot->current.fpsValid) {
        model.lines.push_back(unavailable("FPS", "UNAVAILABLE", "", ValueState::Unavailable));
    } else {
        model.lines.push_back(measured("FPS", formatFps(view.snapshot->current.fps)));
    }

    // 2. Frame interval
    if (!view.snapshot || !hasSamples(*view.snapshot)) {
        model.lines.push_back(unavailable("FRAME", "--", "", ValueState::Collecting));
    } else {
        model.lines.push_back(measured("FRAME",
                                       formatMs(view.snapshot->current.frameTimeMs) + " ms"));
    }

    // 3. Performance state (classifier output only)
    Metric state;
    state.label = "STATE";
    state.noteSlots = kNoteSlotsStandard;
    if (!view.hasAnalysis || !view.analysis) {
        state.value = "NO ANALYSIS";
        state.state = ValueState::Inactive;
    } else {
        state.value = classificationName(view);
        state.state = classificationState(view);
        if (!view.analysis->classificationValid) {
            state.value = "UNIDENTIFIED";
        }
    }
    model.lines.push_back(state);

    // 4. CPU callback evidence (never total CPU usage: the number is the
    // duration of one instrumented gameplay callback).
    if (view.analysis && view.analysis->cpuCallbackMeasured) {
        model.lines.push_back(measured("CPU CALLBACK", formatMs(view.analysis->cpuCallbackMs) + " ms",
                                      "callback duration, not frame time"));
    } else {
        model.lines.push_back(unavailable("CPU CALLBACK", "NOT INSTRUMENTED",
                                          "no gameplay callback is bracketed",
                                          ValueState::Unavailable));
    }

    // 5. GPU evidence: a measured sample when a validated timer produced one;
    //    otherwise say whether the timer exists at all, instead of reporting
    //    a measured value as unavailable.
    if (view.snapshot && view.snapshot->current.gpuTimeValid) {
        model.lines.push_back(measured("GPU", formatMs(view.snapshot->current.gpuTimeMs, 1) + " ms"));
    } else if (view.optimization.gpuTimerAvailable) {
        model.lines.push_back(unavailable("GPU", "WAITING",
                                          "the timer exists; no query has completed yet",
                                          ValueState::Collecting));
    } else {
        model.lines.push_back(unavailable("GPU", "UNAVAILABLE"));
    }

    // 6. Ordered-statistics freshness, so a stale figure is never implied fresh.
    if (!view.snapshot || !hasSamples(*view.snapshot)) {
        model.lines.push_back(unavailable("STATS", "WAITING", "", ValueState::Collecting));
    } else if (!view.snapshot->current.orderedStatisticsFresh) {
        model.lines.push_back(unavailable("STATS", "STALE", "", ValueState::Stale));
    } else {
        model.lines.push_back(measured("STATS", "FRESH"));
    }

    // Worst state wins, so a single problem is never hidden behind a good line.
    model.overall = ValueState::Measured;
    for (const auto& line : model.lines) {
        if (line.state == ValueState::Problem) {
            model.overall = ValueState::Problem;
            break;
        }
        if (line.state == ValueState::Warning && model.overall != ValueState::Problem) {
            model.overall = ValueState::Warning;
        }
        if (line.state == ValueState::Stale && model.overall == ValueState::Measured) {
            model.overall = ValueState::Stale;
        }
    }
    return model;
}

/// The thermal section. A platform without a source, a stale reading and a
/// missing temperature are each shown explicitly; nothing is invented.
void pushThermalSection(std::vector<Section>& sections, const EngineView& view) {
    Section t;
    t.title = "THERMAL INTELLIGENCE";

    const ThermalView& thermal = view.thermal;

    if (!thermal.supported) {
        t.metrics.push_back(unavailable(
            "THERMAL STATUS", "UNAVAILABLE",
            "no dependable, non-invasive thermal source is wired into this build",
            ValueState::Unavailable));
    } else if (thermal.stateKnown && !thermal.stale) {
        t.metrics.push_back(isThermallyConstrained(thermal.state)
                                ? measured("THERMAL STATUS", thermal.stateName,
                                           "the device reports thermal throttling",
                                           ValueState::Problem)
                                : measured("THERMAL STATUS", thermal.stateName,
                                           "the device reports normal thermal operation"));
    } else if (thermal.stale && thermal.ageMs > 0) {
        char value[96];
        std::snprintf(value, sizeof(value), "STALE (+%llu ms)",
                       static_cast<unsigned long long>(thermal.ageMs));
        t.metrics.push_back(unavailable("THERMAL STATUS", value,
                                        "the last reading is older than the staleness bound",
                                        ValueState::Stale));
    } else if (!thermal.stateKnown) {
        t.metrics.push_back(unavailable(
            "THERMAL STATUS", "UNKNOWN",
            "the platform returned no usable thermal condition yet",
            ValueState::Collecting));
    } else {
        t.metrics.push_back(unavailable(
            "THERMAL STATUS", "UNKNOWN",
            "the reading did not establish a condition",
            ValueState::Collecting));
    }

    // Availability and freshness are separate facts.
    if (!thermal.supported) {
        t.metrics.push_back(unavailable("DATA AVAILABILITY", "UNAVAILABLE", "",
                                        ValueState::Unavailable));
    } else if (thermal.stateKnown) {
        t.metrics.push_back(measured("DATA AVAILABILITY", "AVAILABLE",
                                    "a fresh reading was committed"));
    } else {
        t.metrics.push_back(unavailable("DATA AVAILABILITY", "NOT AVAILABLE YET", "",
                                        ValueState::Collecting));
    }

    if (!thermal.supported) {
        t.metrics.push_back(unavailable("DATA FRESHNESS", "UNAVAILABLE", "",
                                        ValueState::Unavailable));
    } else if (thermal.stale) {
        t.metrics.push_back(unavailable("DATA FRESHNESS", "STALE",
                                        "no reading inside the staleness bound",
                                        ValueState::Stale));
    } else {
        t.metrics.push_back(measured("DATA FRESHNESS", "FRESH",
                                    "read within the bounded polling cadence"));
    }

    // A temperature exists only where the platform reports one.
    if (thermal.hasTemperature) {
        char value[64];
        std::snprintf(value, sizeof(value), "%.1f C", thermal.celsius);
        t.metrics.push_back(measured("TEMPERATURE", value,
                                    "reported by the platform thermal API"));
    } else {
        t.metrics.push_back(unavailable(
            "TEMPERATURE", "N/A",
            "the platform reports a thermal condition, not a temperature",
            ValueState::Unavailable));
    }

    if (!thermal.source.empty() && thermal.source != "none") {
        t.metrics.push_back(measured("PLATFORM SOURCE", thermal.source));
    } else {
        t.metrics.push_back(unavailable("PLATFORM SOURCE", "NONE", "",
                                        ValueState::Unavailable));
    }

    // Thermal-aware policy: a real constraint restricts automation.
    if (thermal.automationRestricted) {
        t.metrics.push_back(measured(
            "AUTOMATION RESTRICTION", "RESTRICTED",
            "thermal pressure: only the diagnostics workload may be adjusted",
            ValueState::Warning));
    } else {
        t.metrics.push_back(measured("AUTOMATION RESTRICTION", "NOT RESTRICTED",
                                    "no fresh reading currently constrains automation"));
    }

    if (thermal.diagnosticsReducedByThermal) {
        t.metrics.push_back(measured(
            "THERMAL POLICY", "DIAGNOSTICS WORKLOAD REDUCED",
            "FLEET APEX's own analysis slows; no game work is touched"));
    } else {
        t.metrics.push_back(measured("THERMAL POLICY", "NO REDUCTION",
                                    "the diagnostics workload is at its normal cadence"));
    }

    sections.push_back(std::move(t));
}

/// Benchmark comparison section: baseline vs current, qualified.
///
/// FIXED SCHEMA. Earlier revisions returned early with 13 rows when no capture
/// existed, 16 while recording and a different set once a run was retained, so
/// starting or stopping a capture changed the section's metric list - a
/// structural change that rebuilt the whole panel. Every row below is now
/// emitted exactly once, in the same order, in every state; a capture rewrites
/// their values only.
void pushBenchmarkSection(std::vector<Section>& sections, const EngineView& view) {
    Section b;
    b.title = "BENCHMARK COMPARISON";

    const BenchmarkView& bench = view.optimization.benchmark;
    const bool idle = !bench.hasRun && !bench.recording;
    const bool hasComparison = bench.hasRun && bench.hasComparison && bench.comparisonComparable;

    // --- BASELINE -----------------------------------------------------------
    if (idle) {
        b.metrics.push_back(unavailable("BASELINE", "UNAVAILABLE",
                                        "no benchmark has been recorded in this session",
                                        ValueState::Inactive));
    } else if (bench.hasComparison) {
        b.metrics.push_back(measured("BASELINE", "RETAINED RUN"));
    } else {
        b.metrics.push_back(unavailable("BASELINE", "NONE",
                                        "the current run is the first one recorded",
                                        ValueState::Inactive));
    }

    // --- CURRENT RUN --------------------------------------------------------
    if (idle) {
        b.metrics.push_back(unavailable("CURRENT RUN", "IDLE",
                                        "press START in the capture block to record",
                                        ValueState::Inactive));
    } else {
        b.metrics.push_back(measured(
            "CURRENT RUN",
            bench.recording ? std::string("RECORDING")
                            : formatCount(static_cast<uint64_t>(bench.samples)) + " frames"));
    }

    // --- COMPARABLE ---------------------------------------------------------
    if (idle) {
        b.metrics.push_back(unavailable("COMPARABLE", "UNAVAILABLE",
                                        "no benchmark has been recorded in this session",
                                        ValueState::Inactive));
    } else if (!bench.hasComparison) {
        b.metrics.push_back(unavailable("COMPARABLE", "NO BASELINE",
                                        "record two comparable runs to compare",
                                        ValueState::Inactive));
    } else if (bench.comparisonComparable) {
        b.metrics.push_back(bench.comparisonThermalDiffer
                                ? unavailable("COMPARABLE", "NO", bench.comparisonNote,
                                              ValueState::Warning)
                                : measured("COMPARABLE", "YES", bench.comparisonNote));
    } else {
        b.metrics.push_back(unavailable("COMPARABLE", "NO", bench.comparisonNote,
                                        ValueState::Warning));
    }

    // --- Deltas -------------------------------------------------------------
    auto delta = [&](const char* label, const std::string& value, bool available,
                     bool sufficient) {
        if (!hasComparison || !available) {
            b.metrics.push_back(unavailable(label, sufficient ? "UNAVAILABLE" : "N/A",
                                            sufficient ? "no comparable pair in this session"
                                                       : "both runs need the same measurement",
                                            sufficient ? ValueState::Unavailable
                                                       : ValueState::Insufficient));
            return;
        }
        b.metrics.push_back(measured(label, value));
    };
    delta("AVERAGE DELTA", bench.comparisonAverage, true, true);
    delta("P95 DELTA", bench.comparisonP95, true, true);
    delta("P99 DELTA", bench.comparisonP99, true, true);
    delta("WORST FRAME DELTA", bench.comparisonWorst, true, true);
    delta("1% LOW DELTA", bench.comparisonOnePercentLow, bench.comparisonHasOnePercentLow,
          false);
    delta("CPU CALLBACK DELTA", bench.comparisonCpuCallback, bench.comparisonHasCpuCallback,
          false);

    // --- IMPROVEMENT --------------------------------------------------------
    if (idle) {
        b.metrics.push_back(unavailable("IMPROVEMENT", "UNAVAILABLE",
                                        "no benchmark has been recorded in this session",
                                        ValueState::Inactive));
    } else if (!hasComparison) {
        b.metrics.push_back(unavailable("IMPROVEMENT", "NOT ESTABLISHED",
                                        "a comparison is required before any claim",
                                        ValueState::Inactive));
    } else if (bench.comparisonImproved) {
        b.metrics.push_back(unavailable(
            "IMPROVEMENT", "MEASURED IN THIS PAIR",
            "repeat the measurement to confirm it is not run-to-run variance",
            ValueState::Insufficient));
    } else {
        b.metrics.push_back(measured("IMPROVEMENT", "NOT OBSERVED",
                                    "neither the average nor P99 improved beyond noise"));
    }

    // --- Run metadata -------------------------------------------------------
    if (!bench.hasRun) {
        b.metrics.push_back(unavailable("ENVIRONMENT", "UNAVAILABLE", "",
                                        ValueState::Inactive));
        b.metrics.push_back(unavailable(
            "THERMAL CONDITIONS", "UNAVAILABLE",
            "a run records the thermal condition at its start and end",
            ValueState::Inactive));
        b.metrics.push_back(unavailable("MEASUREMENT SOURCES", "UNAVAILABLE", "",
                                        ValueState::Inactive));
        b.metrics.push_back(unavailable("CONDITIONS", "UNAVAILABLE", "",
                                        ValueState::Inactive));
    } else {
        b.metrics.push_back(measured("ENVIRONMENT", bench.environmentSummary,
                                    "platform and version metadata of the retained run"));
        if (bench.thermalKnown) {
            b.metrics.push_back(measured(
                "THERMAL CONDITIONS",
                std::string(thermalStateName(bench.startThermal)) + " -> " +
                    thermalStateName(bench.endThermal),
                "thermal condition at the start and end of the run"));
        } else {
            b.metrics.push_back(unavailable(
                "THERMAL CONDITIONS", "UNKNOWN",
                "the run has no recorded thermal reading",
                ValueState::Insufficient));
        }
        b.metrics.push_back(measured("MEASUREMENT SOURCES", bench.measurementSources,
                                    "what actually produced the recorded values"));
        b.metrics.push_back(measured("CONDITIONS", bench.conditions,
                                    "the player's description of the test situation"));
    }

    sections.push_back(std::move(b));
}

DashboardModel buildDashboard(const EngineView& view, const PresentationOptions& options) {
    DashboardModel model;
    model.title = "FLEET APEX";
    model.showGraph = options.showGraph;

    std::string context;
    if (view.levelName.empty()) {
        context = "no level loaded";
    } else {
        context = view.levelName;
        if (!view.levelId.empty()) context += " (id " + view.levelId + ")";
    }
    context += " | session " + (view.sessionGeneration == 0
                                    ? std::string("none")
                                    : formatCount(view.sessionGeneration));
    model.context = context;

    // --- OVERVIEW -----------------------------------------------------------
    Section overview;
    overview.title = "OVERVIEW";

    const Profiler::PerformanceSnapshot* snap = view.snapshot;
    if (!snap) {
        overview.metrics.push_back(unavailable("FPS", "UNAVAILABLE", "", ValueState::Inactive));
    } else if (!hasSamples(*snap)) {
        overview.metrics.push_back(unavailable("FPS", "COLLECTING",
                                               "no valid frame interval yet",
                                               ValueState::Collecting));
    } else if (!snap->current.fpsValid) {
        overview.metrics.push_back(unavailable("FPS", "UNAVAILABLE",
                                               "the latest interval is not usable as FPS"));
    } else {
        overview.metrics.push_back(measured("FPS", formatFps(snap->current.fps)));
    }

    if (snap && hasSamples(*snap)) {
        overview.metrics.push_back(measured("FRAME TIME",
                                            formatMs(snap->current.frameTimeMs) + " ms",
                                            "most recent accepted frame interval"));
        overview.metrics.push_back(measured("MEAN FRAME TIME",
                                            formatMs(snap->current.averageFrameTimeMs) + " ms",
                                            "exact mean of the retained window"));
    } else {
        overview.metrics.push_back(unavailable("FRAME TIME", "NOT MEASURED", "",
                                               ValueState::Collecting));
        overview.metrics.push_back(unavailable("MEAN FRAME TIME", "NOT MEASURED", "",
                                               ValueState::Collecting));
    }

    if (snap) {
        overview.metrics.push_back(orderedStatistic("MEDIAN FRAME TIME",
                                                    snap->current.medianFrameTimeMs, *snap));
        overview.metrics.push_back(orderedStatistic("P99 FRAME TIME",
                                                    snap->current.p99FrameTimeMs, *snap));
        overview.metrics.push_back(orderedStatistic("WORST FRAME",
                                                    snap->current.worstFrameTimeMs, *snap));
        overview.metrics.push_back(measured("FRAME SAMPLES",
                                            formatCount(snap->frameSamples),
                                            snap->frameSamples == 0
                                                ? "zero samples is a count, not a measurement"
                                                : "valid intervals retained"));
    } else {
        for (const char* label : {"MEDIAN FRAME TIME", "P99 FRAME TIME", "WORST FRAME",
                                  "FRAME SAMPLES"}) {
            overview.metrics.push_back(unavailable(label, "UNAVAILABLE", "",
                                                   ValueState::Inactive));
        }
    }

    overview.metrics.push_back(sessionMetric(view));

    const Metric classification = classificationMetric(view);
    overview.metrics.push_back(classification);
    overview.metrics.push_back(validityMetric(view));

    model.sections.push_back(std::move(overview));

    // --- FRAME TIMING -------------------------------------------------------
    Section timing;
    timing.title = "FRAME TIMING";
    if (snap && hasSamples(*snap)) {
        timing.metrics.push_back(measured("CURRENT FPS", formatFps(snap->current.fps)));
        timing.metrics.push_back(measured("MEAN INTERVAL",
                                          formatMs(snap->current.averageFrameTimeMs) + " ms"));
    } else {
        timing.metrics.push_back(unavailable("CURRENT FPS", "NOT MEASURED", "",
                                             ValueState::Collecting));
        timing.metrics.push_back(unavailable("MEAN INTERVAL", "NOT MEASURED", "",
                                             ValueState::Collecting));
    }
    timing.metrics.push_back(unavailable("AVERAGE FPS", "NOT MEASURED",
                                         "the profiler publishes mean interval, not mean FPS",
                                         ValueState::Unavailable));
    if (snap) {
        timing.metrics.push_back(orderedStatistic("MEDIAN INTERVAL",
                                                  snap->current.medianFrameTimeMs, *snap));
        timing.metrics.push_back(orderedStatistic("P99 INTERVAL",
                                                  snap->current.p99FrameTimeMs, *snap));
        timing.metrics.push_back(orderedStatistic("WORST INTERVAL",
                                                  snap->current.worstFrameTimeMs, *snap));
    } else {
        for (const char* label : {"MEDIAN INTERVAL", "P99 INTERVAL", "WORST INTERVAL"}) {
            timing.metrics.push_back(unavailable(label, "UNAVAILABLE", "",
                                                 ValueState::Inactive));
        }
    }
    timing.metrics.push_back(unavailable("P95 INTERVAL", "NOT IMPLEMENTED",
                                         "the profiler publishes median, P99 and worst only",
                                         ValueState::Unavailable));
    timing.metrics.push_back(freshnessMetric(view));
    model.sections.push_back(std::move(timing));

    // --- FRAME-TIME HISTORY -------------------------------------------------
    if (snap) {
        model.graph = buildGraph(*snap);
    } else {
        model.graph.available = false;
        model.graph.emptyReason = "NO PROFILER DATA";
    }

    // --- LEVEL ANALYSIS -----------------------------------------------------
    if (options.showLevelDetails) {
        pushLevelSection(model.sections, view);
    }

    // --- BOTTLENECK ANALYSIS ------------------------------------------------
    pushBottleneckSection(model.sections, view);

    // --- ENGINE STATUS ------------------------------------------------------
    if (options.showEngineStatus) {
        pushEngineSection(model.sections, view);
    }

    // --- THERMAL INTELLIGENCE -----------------------------------------------
    pushThermalSection(model.sections, view);

    // --- BENCHMARK COMPARISON ------------------------------------------------
    pushBenchmarkSection(model.sections, view);

    // --- OPTIMISATION -------------------------------------------------------
    // Everything here is read from the engine's actuation layer. A feature is
    // only ever shown as APPLIED/AVAILABLE when the capability table says the
    // code exists and the policy permits it.
    Section optimisation;
    optimisation.title = "OPTIMISATION";

    const auto& o = view.optimization;
    if (!o.available) {
        optimisation.metrics.push_back(unavailable(
            "OPTIMISATION STATE", "UNAVAILABLE",
            "the engine did not expose its actuation layer",
            ValueState::Unavailable));
    } else {
        optimisation.metrics.push_back(
            measured("PROFILE", o.profile, "active performance profile"));

        optimisation.metrics.push_back(
            o.automationEnabled
                ? measured("AUTOMATIC OPTIMISATION", "ON (opt-in)",
                           "actions follow measured evidence with hysteresis")
                : unavailable("AUTOMATIC OPTIMISATION", "OFF",
                              "opt-in and disabled by default", ValueState::Inactive));

        optimisation.metrics.push_back(measured(
            "APPLIED NOW",
            o.appliedNow == 0 ? std::string("NONE") : formatCount(o.appliedNow),
            "optimisations the engine currently reports as applied"));

        optimisation.metrics.push_back(measured(
            "ACTIONS THIS SESSION", formatCount(o.actionsThisSession),
            "applied since this level began"));

        optimisation.metrics.push_back(measured(
            "ROLLBACKS THIS SESSION", formatCount(o.rollbacks),
            "optimisations restored after being undone"));

        optimisation.metrics.push_back(
            o.diagnosticsReduced
                ? measured("DIAGNOSTICS WORKLOAD", "REDUCED",
                           "FLEET APEX's own analysis slows while frames are slow")
                : measured("DIAGNOSTICS WORKLOAD", "FULL",
                           "analysis runs at its full cadence"));

        optimisation.metrics.push_back(
            o.gpuTimerAvailable
                ? measured("GPU TIMER", "AVAILABLE",
                           "asynchronous timer queries are supported")
                : unavailable("GPU TIMER", "UNAVAILABLE",
                              "the platform exposes no timer-query support",
                              ValueState::Unavailable));

        optimisation.metrics.push_back(
            o.memoryAvailable
                ? measured("PROCESS MEMORY", "AVAILABLE",
                           "resident set of the process, not the game heap")
                : unavailable("PROCESS MEMORY", "UNAVAILABLE",
                              "no supported resident-set source",
                              ValueState::Unavailable));

        if (o.benchmarkRecording) {
            optimisation.metrics.push_back(measured(
                "BENCHMARK", "RECORDING",
                "frames=" + formatCount(static_cast<uint64_t>(o.benchmarkSamples))));
        } else if (o.benchmarkHasData) {
            optimisation.metrics.push_back(measured(
                "BENCHMARK", o.benchmarkSummary,
                "frames=" + formatCount(static_cast<uint64_t>(o.benchmarkSamples))));
        } else {
            optimisation.metrics.push_back(unavailable(
                "BENCHMARK", "NOT RECORDED",
                "start a benchmark to compare two comparable runs",
                ValueState::Inactive));
        }

        // --- Particle allocation budget ------------------------------------
        // Platform support, explicit consent, confirmed application and the
        // measured clamp counters are distinct rows. No single generic
        // AVAILABLE/UNAVAILABLE label collapses them.
        {
            const auto& p = o.particleBudget;

            Metric budget = noteSlotsMetric("PARTICLE BUDGET", std::string(), kNoteSlotsStandard);
            if (!p.supported) {
                budget.value = "UNAVAILABLE";
                budget.state = ValueState::Unavailable;
                setNote(budget, p.supportReason);
            } else if (p.applied) {
                budget.value = "APPLIED";
                budget.state = ValueState::Measured;
                setNote(budget,
                        "confirmed by the runtime executor; newly created systems only");
            } else if (p.consentEnabled) {
                budget.value = "CONSENTED, NOT APPLIED";
                budget.state = ValueState::Warning;
                setNote(budget,
                        "the executor has not confirmed the runtime change; nothing "
                        "is reported as applied");
            } else if (p.offerFromProfile) {
                budget.value = "AVAILABLE - CONSENT REQUIRED";
                budget.state = ValueState::Inactive;
                setNote(budget,
                        "PERFORMANCE offers it, but enabling it is your explicit "
                        "action and lowers visual particle density");
            } else {
                budget.value = "AVAILABLE - DISABLED";
                budget.state = ValueState::Inactive;
                setNote(budget, "off by default; enabling it lowers visual particle density");
            }
            optimisation.metrics.push_back(std::move(budget));

            optimisation.metrics.push_back(measured(
                "BUDGET PLATFORM",
                p.supported ? std::string("SUPPORTED") : std::string("UNSUPPORTED"),
                p.supportReason));

            optimisation.metrics.push_back(measured(
                "BUDGET CAP", formatCount(static_cast<uint64_t>(p.configuredCap)),
                "configured cap, validated to a bounded range"));

            optimisation.metrics.push_back(measured(
                "BUDGET CAP IN RUNTIME",
                formatCount(static_cast<uint64_t>(p.effectiveCap)),
                p.applied ? "cap the executor is using now"
                          : "cap that would apply if you enabled it"));

            optimisation.metrics.push_back(measured(
                "BUDGET CLAMPS", formatCount(p.clampedSystems),
                "particle systems whose creation was clamped, not frames"));

            optimisation.metrics.push_back(measured(
                "PARTICLE REQUESTS",
                formatCount(p.requestedTotal) + " -> " + formatCount(p.effectiveTotal),
                "requested and effective particles on clamped systems"));

            if (p.supported && p.unverifiedOnHardware) {
                optimisation.metrics.push_back(unavailable(
                    "BUDGET DEVICE VERIFICATION", "PENDING",
                    "the hook compiles, but no device run has verified it here",
                    ValueState::Unavailable));
            }
        }

        for (const auto& feature : o.features) {
            // The particle budget has its dedicated rows above; the generic
            // capability row would only duplicate (and could contradict) them.
            if (feature.id == "cpu.particleBudget") continue;
            Metric metric = noteSlotsMetric(feature.name, feature.value, kNoteSlotsStandard);
            metric.state = feature.state;
            if (!feature.note.empty()) setNote(metric, feature.note);
            optimisation.metrics.push_back(std::move(metric));
        }

        // Always present: an action appearing or an action being recorded must
        // not add or remove a row (that would be a structural rebuild).
        if (!o.lastAction.empty()) {
            optimisation.metrics.push_back(measured(
                "LAST ACTION", o.lastAction, "most recent recorded action"));
        } else {
            optimisation.metrics.push_back(unavailable(
                "LAST ACTION", "NONE", "no optimisation action has been recorded",
                ValueState::Inactive));
        }
    }

    model.sections.push_back(std::move(optimisation));

    // --- NOT IMPLEMENTED ----------------------------------------------------
    // The heading names the build that is actually running. It is derived from
    // the same FLEET_APEX_VERSION the HUD footer and the package metadata use,
    // so a release bump can never leave the dashboard advertising an older
    // release than the one installed (it said v0.7.4 in the v0.7.5 build).
    model.planned.title = std::string("NOT IMPLEMENTED IN v") + FLEET_APEX_VERSION;
    model.planned.metrics.push_back(unavailable(
        "GPU COMPUTE FILTERING", "NOT IMPLEMENTED",
        "no verified compute-shader path exists on the supported platforms",
        ValueState::Unavailable));
    model.planned.metrics.push_back(unavailable(
        "GPU BATCH ACTIVATION", "NOT ACTIVATED",
        "needs a verified vertex-buffer path and device verification",
        ValueState::Unavailable));
    model.planned.metrics.push_back(unavailable(
        "DYNAMIC RESOLUTION", "NOT IMPLEMENTED",
        "no verified safe render-target interface", ValueState::Unavailable));
    model.planned.metrics.push_back(unavailable(
        "GAMEPLAY SKIPPING", "NEVER",
        "updates, triggers, physics, collision and input are never skipped",
        ValueState::Inactive));

    model.footer = "measurement, analysis and actuation stay separate | values without a source are marked unavailable";
    return model;
}

// ---------------------------------------------------------------------------
// Diagnostics benchmark capture state
// ---------------------------------------------------------------------------

BenchmarkCaptureState describeBenchmarkCapture(bool recording, bool hasResult,
                                               bool complete, bool truncated, size_t frames,
                                               size_t capacity) {
    BenchmarkCaptureState state;
    state.recording = recording;
    state.hasResult = hasResult;
    state.complete = complete;
    state.truncated = truncated;
    state.frames = frames;
    state.capacity = capacity;

    // A running capture with no frames yet is ARMED, not broken: the recorder
    // only accepts gameplay frames, so a capture started from the pause menu
    // collects nothing until the level resumes. Saying so is what stops a
    // player from guessing whether the recorder is working.
    if (!recording) {
        state.stateText = "IDLE";
    } else if (frames == 0) {
        state.stateText = "ARMED - WAITING FOR GAMEPLAY";
    } else {
        state.stateText = "RECORDING - " + formatCount(static_cast<uint64_t>(frames)) + " FRAMES";
    }
    // RECORDING is real but needs attention: it is an explicit diagnostic mode,
    // not a normal play state.
    state.state = recording ? ValueState::Warning : ValueState::Inactive;

    state.framesText = formatCount(static_cast<uint64_t>(frames)) + " / " +
                       formatCount(static_cast<uint64_t>(capacity));

    if (hasResult && frames == 0) {
        // A stopped capture with zero accepted gameplay frames is never a
        // benchmark. It is reported as its own state so it cannot be exported
        // or compared as a result.
        state.resultText = "EMPTY CAPTURE";
        state.resultState = ValueState::Warning;
    } else if (truncated) {
        state.resultText = "TRUNCATED";
        state.resultState = ValueState::Warning;
    } else if (!hasResult) {
        state.resultText = "NO CAPTURE";
        state.resultState = ValueState::Inactive;
    } else if (complete) {
        state.resultText = "COMPLETE";
        state.resultState = ValueState::Measured;
    } else {
        // Stopped, neither complete nor flagged truncated: samples were rejected
        // as invalid, which the export counts separately.
        state.resultText = "INCOMPLETE";
        state.resultState = ValueState::Warning;
    }
    return state;
}

} // namespace ui
} // namespace fleetapex
