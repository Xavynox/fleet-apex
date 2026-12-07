/**
 * FLEET APEX v0.6 - UI presentation model
 *
 * Turns the engine's REAL state into display-ready text. This translation layer
 * is deliberately free of Geode and Cocos2d so that every presentation rule can
 * be unit-tested on a desktop compiler against the production engine types.
 *
 * ---------------------------------------------------------------------------
 * HONESTY CONTRACT
 * ---------------------------------------------------------------------------
 * Every value here comes from a production data source:
 *
 *   FPS / frame intervals / median / P99 / worst  <- Profiler snapshot
 *   ordered-statistics freshness                  <- Profiler snapshot flags
 *   level object counts / regions / weights       <- LevelAnalyzer profile
 *   classification, validity, reason              <- AdaptiveEngine analysis
 *   session identity                              <- FleetCore session state
 *
 * A metric that has no source is rendered with ValueState::Unavailable and an
 * explicit "UNAVAILABLE"/"NOT IMPLEMENTED" label. Zero samples is a real count
 * and is reported as a real count, but the derived FPS is NOT reported as 0.
 *
 * Nothing in this file computes new measurements. It formats and labels what
 * the engine already produced; the only arithmetic is converting a reported
 * millisecond value into a string, and normalising graph points for drawing.
 *
 * ---------------------------------------------------------------------------
 * STRUCTURAL STABILITY
 * ---------------------------------------------------------------------------
 * buildDashboard() always emits the same metric labels for the same options,
 * regardless of whether data exists. That lets the renderer reuse its nodes and
 * only rewrite strings. Section presence changes only with PresentationOptions,
 * which the player controls explicitly.
 */

#ifndef FLEET_APEX_UI_PRESENTATION_H
#define FLEET_APEX_UI_PRESENTATION_H

#include "Profiler.h"
#include "LevelAnalyzer.h"
#include "AdaptiveEngine.h"

#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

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

/// Machine-readable name (used by tests and logs).
const char* valueStateName(ValueState state);

struct Metric {
    std::string label;
    std::string value;
    ValueState state = ValueState::Unavailable;
    /// Optional wrapped explanation lines. Empty when nothing needs saying.
    /// This is DYNAMIC presentation: it changes with freshness and evidence.
    std::vector<std::string> noteLines;
    /// Reserved explanation slots for this row's fixed layout schema. Assigned
    /// by the builder from the row identity, never from noteLines.size(), so a
    /// FRESH/STALE/INSUFFICIENT transition can never change the row's height
    /// or the dashboard's content height (v0.7.6 emergency hotfix).
    size_t noteSlots = 0;
};

/// Reserved explanation slots for an ordinary metric row. 2 x 58 wrapped
/// characters covers every fixed explanatory sentence this build emits; a note
/// is clamped to these slots so it can never overflow into the next row.
constexpr size_t kNoteSlotsStandard = 2;
/// Reserved slots for a row whose note is free-form engine text (the classifier's
/// reason), which is longer and less predictable than a fixed sentence.
constexpr size_t kNoteSlotsWide = 3;

/// Fixed row geometry. A row is always the same height for the same schema:
/// base line plus one line per RESERVED slot. Dynamic notes never change it.
constexpr float kRowBaseHeight = 13.f;
constexpr float kRowNoteLineHeight = 9.f;

/// Height of a metric row with `noteSlots` reserved explanation slots.
float rowHeightForSlots(size_t noteSlots);

struct Section {
    std::string title;
    std::vector<Metric> metrics;
};

/// One frame-interval sample, normalised for drawing.
struct GraphPoint {
    /// 0.0 at the top of the scale, 1.0 at the bottom (screen-space friendly).
    float normalised = 0.0f;
    /// The real interval this point represents, in milliseconds.
    float ms = 0.0f;
    /// Derived from the retained window itself (>= kGraphSpikeFactor x mean).
    bool spike = false;
};

struct GraphModel {
    bool available = false;
    /// Number of retained samples the graph represents.
    size_t sampleCount = 0;
    /// Samples older than the graph budget that were not drawn.
    size_t droppedSamples = 0;
    std::vector<GraphPoint> points;
    double minMs = 0.0;
    double maxMs = 0.0;
    /// Top of the drawn scale (>= maxMs, never 0 so labels cannot divide by 0).
    double scaleMaxMs = 0.0;
    double meanMs = 0.0;
    size_t spikeCount = 0;
    /// Short caption for the graph container (real values only).
    std::string caption;
    /// Why the graph is empty, when it is.
    std::string emptyReason;
};

/// Compact overlay content. Fixed line set so the HUD can reuse its labels.
struct HudModel {
    std::string title;
    std::vector<Metric> lines;
    /// Worst state across the lines, for a single status accent.
    ValueState overall = ValueState::Inactive;
};

/// Everything the dashboard renders.
struct DashboardModel {
    std::string title;
    std::string context;
    std::vector<Section> sections;
    GraphModel graph;
    bool showGraph = true;
    /// Planned/unimplemented optimisation features. Always explicitly disabled.
    Section planned;
    std::string footer;
};

/// One optimisation feature, as the engine's own capability table reports it.
struct OptimizationFeatureView {
    std::string id;
    std::string name;
    /// APPLIED / AVAILABLE / DISABLED BY POLICY / NOT IMPLEMENTED.
    std::string value;
    ValueState state = ValueState::Unavailable;
    std::string note;
};

/// The device thermal condition, read from the engine's thermal probe. Nothing
/// here invents a temperature or a state: an unsupported platform and a stale
/// reading are both shown explicitly.
struct ThermalView {
    bool supported = false;
    bool stateKnown = false;
    bool stale = true;
    uint64_t ageMs = 0;
    fleetapex::ThermalState state = fleetapex::ThermalState::Unavailable;
    /// nominal / fair / moderate / severe / critical / emergency / unknown.
    std::string stateName;
    bool hasTemperature = false;
    double celsius = 0.0;
    std::string source;
    /// True when that condition currently restricts automatic optimisation.
    bool automationRestricted = false;
    /// True when the diagnostics workload was reduced because of a reading.
    bool diagnosticsReducedByThermal = false;
};

/// The retained benchmark's environment, so a comparison can be qualified.
struct BenchmarkView {
    bool hasRun = false;
    bool recording = false;
    std::string platform;
    std::string architecture;
    std::string modVersion;
    std::string gameVersion;
    std::string conditions;
    std::string measurementSources;
    double targetMs = 0.0;
    bool thermalKnown = false;
    fleetapex::ThermalState startThermal = fleetapex::ThermalState::Unavailable;
    fleetapex::ThermalState endThermal = fleetapex::ThermalState::Unavailable;
    size_t samples = 0;
    std::string summary;

    bool hasComparison = false;
    bool comparisonComparable = false;
    bool comparisonImproved = false;
    bool comparisonThermalKnown = false;
    bool comparisonThermalDiffer = false;
    std::string comparisonNote;

    /// Percentile deltas (after - before), pre-formatted with a sign.
    std::string comparisonAverage;
    std::string comparisonP95;
    std::string comparisonP99;
    std::string comparisonWorst;
    bool comparisonHasOnePercentLow = false;
    std::string comparisonOnePercentLow;
    bool comparisonHasCpuCallback = false;
    std::string comparisonCpuCallback;

    /// Platform and version metadata, pre-formatted for one row.
    std::string environmentSummary;
};

/// The particle allocation budget, as the engine reports it. Every field has a
/// distinct meaning: platform support, explicit player consent, the confirmed
/// runtime state and the measured clamp counters are never collapsed into one
/// generic AVAILABLE/UNAVAILABLE label.
struct ParticleBudgetView {
    /// True when this build has a verified particle-creation hook.
    bool supported = false;
    /// Platform-specific reason, shown on every platform.
    std::string supportReason;
    /// The player's explicit saved consent. Not a profile default.
    bool consentEnabled = false;
    /// True only when the runtime executor confirmed the cap is active.
    bool applied = false;
    /// True when the active profile offers the feature but consent is still
    /// required; PERFORMANCE does not grant consent.
    bool offerFromProfile = false;
    size_t configuredCap = 0;
    size_t effectiveCap = 0;
    /// Particle systems whose creation was actually clamped.
    uint64_t clampedSystems = 0;
    uint64_t requestedTotal = 0;
    uint64_t effectiveTotal = 0;
    /// CI can compile the hook, but no device run has verified it here.
    bool unverifiedOnHardware = true;
};

/// The actuation layer's live state. Everything here comes from the engine,
/// never from a config flag, so ENABLED is never shown for missing code.
struct OptimizationView {
    bool available = false;
    /// BALANCED / PERFORMANCE / CUSTOM / AUTO.
    std::string profile;
    bool automationEnabled = false;
    /// Optimisations currently applied.
    uint32_t appliedNow = 0;
    /// Optimisations applied since this level began.
    uint32_t actionsThisSession = 0;
    uint32_t rollbacks = 0;
    bool diagnosticsReduced = false;
    /// The particle budget's platform/consent/runtime status.
    ParticleBudgetView particleBudget;
    bool gpuTimerAvailable = false;
    bool memoryAvailable = false;
    bool benchmarkRecording = false;
    bool benchmarkHasData = false;
    size_t benchmarkSamples = 0;
    std::string benchmarkSummary;
    std::string lastAction;
    std::vector<OptimizationFeatureView> features;

    /// Retained benchmark run and its comparison against the previous one.
    BenchmarkView benchmark;
};

/// Read-only view of engine state. Pointers are NOT owned and must outlive the
/// build call; the resulting models own their strings and never point back into
/// the engine, so no game object can be retained across a scene transition.
struct EngineView {
    const Profiler::PerformanceSnapshot* snapshot = nullptr;
    const LevelAnalyzer::LevelProfile* profile = nullptr;
    bool hasProfile = false;
    const AdaptiveEngine::AnalysisResult* analysis = nullptr;
    bool hasAnalysis = false;

    /// FleetCore::sessionStateName() value: "none" | "loading" | "active".
    const char* sessionState = "none";
    bool paused = false;
    std::string levelName;
    std::string levelId;      // "" when not applicable
    uint64_t sessionGeneration = 0;

    /// Classifier's configured frame-time target in ms. 0 means "not available",
    /// in which case the dashboard does not invent one.
    double targetFrameTimeMs = 0.0;

    bool modReady = true;
    bool profilingEnabled = true;
    bool levelAnalysisEnabled = true;
    /// Config flags only. They do not imply an implementation exists.
    bool autoOptimizationEnabled = false;
    bool cpuLiberationEnabled = false;
    bool gpuAssistEnabled = false;

    /// Implementation status reported by the engine itself. NOT config flags:
    /// false means the subsystem has no actuation code at all, so the interface
    /// can say NOT IMPLEMENTED from the engine instead of assuming it.
    bool cpuLiberationImplemented = false;
    bool gpuAssistImplemented = false;

    /// Live actuation state, built from the engine's OptimizationLayer.
    OptimizationView optimization;

    /// Device thermal condition, built from the engine's ThermalProbe.
    ThermalView thermal;

    std::string version;
    std::string platform;
};

/// Live state of the diagnostics-only benchmark capture, formatted from the
/// recorder's own flags. Nothing here is inferred: a capture that has not run
/// says so, and a truncated capture is named as truncated.
struct BenchmarkCaptureState {
    bool recording = false;
    bool hasResult = false;
    bool complete = false;
    bool truncated = false;
    size_t frames = 0;
    size_t capacity = 0;
    /// RECORDING / IDLE.
    std::string stateText;
    /// "<frames> / <capacity>".
    std::string framesText;
    /// COMPLETE / TRUNCATED / NO CAPTURE.
    std::string resultText;
    ValueState state = ValueState::Inactive;
    ValueState resultState = ValueState::Inactive;
};

/// Format the capture state. Pure: the caller supplies the recorder's values.
BenchmarkCaptureState describeBenchmarkCapture(bool recording, bool hasResult,
                                               bool complete, bool truncated, size_t frames,
                                               size_t capacity);

struct PresentationOptions {
    bool showGraph = true;
    bool showLevelDetails = true;
    bool showEngineStatus = true;
};

/// Hard cap on graph points derived from retained history. Keeps drawing work
/// bounded no matter how the profiler window is configured.
constexpr size_t kGraphPointBudget = 120;

/// Fixed layout metrics shared by the renderer and the structural signature, so
/// the two cannot disagree about the height a row or the graph block occupies.
constexpr float kSectionHeaderHeight = 28.f;
constexpr float kGraphPlotHeight = 84.f;
constexpr float kGraphBlockHeight = 12.f + kGraphPlotHeight + 22.f;

/// A retained interval at or above this multiple of the window mean is drawn as
/// a spike. Purely a display heuristic derived from the same samples it marks.
constexpr double kGraphSpikeFactor = 2.0;

/// Graph floor, so a window of very even frames still has a readable scale.
constexpr double kGraphMinimumScaleMs = 8.0;

// --- Builders --------------------------------------------------------------

HudModel buildHud(const EngineView& view);

DashboardModel buildDashboard(const EngineView& view, const PresentationOptions& options);

GraphModel buildGraph(const Profiler::PerformanceSnapshot& snapshot,
                      size_t budget = kGraphPointBudget);

/// Greedy word wrap. Deterministic, no allocation growth beyond the lines it
/// returns, and it never splits a word that already fits.
std::vector<std::string> wrapText(const std::string& text, size_t maxChars);

// --- Formatting helpers ----------------------------------------------------

/// "16.67" (no unit). Deterministic, locale-independent decimal point.
std::string formatMs(double ms, int decimals = 2);
/// "-1.20 ms". A delta is always signed, so its direction is explicit.
std::string formatDelta(double ms);
/// "59.9" (no unit).
std::string formatFps(double fps);
std::string formatDouble(double value, int decimals);
/// "12,431" style grouping is deliberately NOT used: raw digits, no locale.
std::string formatCount(uint64_t value);
/// "62 %" for a 0..1 ratio, or empty when the ratio is not real.
std::string formatPercent(double ratio);

} // namespace ui
} // namespace fleetapex

#endif // FLEET_APEX_UI_PRESENTATION_H
