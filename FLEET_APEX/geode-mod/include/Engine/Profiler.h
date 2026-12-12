/**
 * FLEET APEX v0.4 - Profiler Header
 *
 * Core measurement and observability layer.
 *
 * Every metric carries an explicit validity flag so that an unavailable
 * measurement can never masquerade as a measured value of zero.
 *
 * ---------------------------------------------------------------------------
 * AUTHORITATIVE TIMING PATH
 * ---------------------------------------------------------------------------
 * There is exactly ONE producer of frame-interval measurements:
 *
 *     Profiler::onFrameObserved()   (production: called once per drawScene)
 *
 * It reads the injected FrameClock, computes the delta from the previously
 * observed frame timestamp, validates it, and commits it through the single
 * private sink commitInterval(). All frame statistics are derived from that
 * one sample store.
 *
 * Profiler::recordFrameInterval(ms) is the same sink for callers that already
 * measured an interval themselves. It is not a second producer: it commits to
 * the identical store and therefore cannot create competing statistics.
 *
 * Profiler::beginFrame() / endFrame() measure CPU-side callback execution
 * duration ONLY. They never write frame-interval history.
 *
 * Metric semantics (deliberately distinct, never interchangeable):
 *   Frame interval - wall-clock time between two consecutive frame
 *                    observations (i.e. between consecutive drawScene calls).
 *   CPU callback   - time spent executing an instrumented callback bracketed
 *                    by beginFrame()/endFrame(). Reported via cpuTimeMs and
 *                    flagged by cpuTimeValid. Not total frame time.
 *   FPS            - 1000.0 / frame interval, derived from a valid interval
 *                    only, and flagged by fpsValid.
 *   GPU time       - not measured on any platform here. Always invalid.
 *
 * ---------------------------------------------------------------------------
 * THREADING
 * ---------------------------------------------------------------------------
 * Profiler is NOT thread-safe and must not be made so: it is driven from the
 * Cocos2d-x render thread (CCDirector::drawScene) and read from the same
 * thread. The injected FrameClock is therefore only ever called from that
 * thread. Do not share a Profiler instance across threads.
 */

#ifndef FLEET_APEX_PROFILER_H
#define FLEET_APEX_PROFILER_H

#include <chrono>
#include <vector>
#include <string>
#include <map>
#include <cstdint>
#include <cstddef>

namespace fleetapex {

/**
 * Monotonic frame timestamp source.
 *
 * Production uses SteadyFrameClock (std::chrono::steady_clock). Tests inject a
 * deterministic implementation so frame timing can be exercised with synthetic
 * timestamps and no sleeping.
 *
 * Overhead: one virtual call per observed frame (~nanoseconds). This is the
 * entire cost of the seam and is negligible against a multi-microsecond frame.
 */
class FrameClock {
public:
    using TimePoint = std::chrono::steady_clock::time_point;

    virtual ~FrameClock() = default;

    /// Current monotonic timestamp. Must be non-decreasing for best results;
    /// a backwards jump is handled by rejecting the resulting interval.
    virtual TimePoint now() const = 0;
};

/// Default production clock. Trivial wrapper, no state, no allocation.
class SteadyFrameClock final : public FrameClock {
public:
    TimePoint now() const override { return std::chrono::steady_clock::now(); }
};

class Profiler {
public:
    struct FrameMetrics {
        // --- Frame interval (measured between consecutive frame observations) ---
        double fps = 0.0;
        bool fpsValid = false;
        double frameTimeMs = 0.0;

        // --- CPU-side callback execution duration ---
        double cpuTimeMs = 0.0;
        bool cpuTimeValid = false;
        // Callback durations committed in this session. A COUNT of measurements,
        // not a duration: it makes "one measurement per callback" observable
        // without inventing a second timing source.
        uint64_t callbackMeasurements = 0;

        // --- GPU execution time (unavailable unless a validated timer exists) ---
        double gpuTimeMs = 0.0;
        bool gpuTimeValid = false;

        // --- Counters (only valid when a verified collector updates them) ---
        uint64_t objectCount = 0;
        bool objectCountValid = false;
        uint64_t visibleObjectCount = 0;
        bool visibleObjectCountValid = false;
        uint64_t particleCount = 0;
        bool particleCountValid = false;
        uint64_t drawCalls = 0;
        bool drawCallCountValid = false;

        // --- Process memory ---
        uint64_t memoryUsageMb = 0;
        bool memoryValid = false;

        // --- Rolling statistics over the retained window ---
        // averageFrameTimeMs, frameTimeVariance and spikeCount are exact on
        // every frame (O(1) running sums / counters, maintained on insert and
        // eviction). medianFrameTimeMs, p99FrameTimeMs and worstFrameTimeMs
        // require an ordered window, so they follow two distinct rules:
        //
        //   WARM-UP (window still growing toward the configured capacity)
        //     Recomputed on EVERY accepted sample. Published statistics always
        //     describe exactly the retained window: median, P99 and worst are
        //     exact for every count from 1 up to and including the first full
        //     window.
        //
        //   STEADY STATE (window at capacity)
        //     Recomputed once per min(kRecomputeInterval, history capacity)
        //     committed samples, never on every frame. A published value can
        //     therefore be up to (cadence - 1) samples old while the window is
        //     full. The capacity cap guarantees at least one recompute per full
        //     window traversal.
        //
        // orderedStatisticsFresh / orderedStatisticsSamples /
        // samplesSinceOrderedRecompute make that age explicit, so a consumer
        // never has to infer from a number whether it is current.
        double frameTimeVariance = 0.0;
        double worstFrameTimeMs = 0.0;
        double medianFrameTimeMs = 0.0;
        double averageFrameTimeMs = 0.0;
        double p99FrameTimeMs = 0.0;
        int spikeCount = 0;

        // --- Ordered-statistics freshness (medianFrameTimeMs, p99FrameTimeMs,
        //     worstFrameTimeMs only; every other metric above is always exact) ---
        // True iff no accepted observation has been committed since those three
        // values were computed, i.e. they describe exactly the window currently
        // retained. False means they describe an earlier state of the window and
        // are missing samplesSinceOrderedRecompute of the newest accepted
        // observations. Consumers that need authoritative values must check this
        // flag rather than treating the numbers as current.
        bool orderedStatisticsFresh = false;
        // Number of samples the last ordered-statistics computation covered.
        // With orderedStatisticsFresh this identifies the exact window state
        // the published median/P99/worst describe.
        size_t orderedStatisticsSamples = 0;
        // Accepted samples committed since that computation (0 when fresh).
        size_t samplesSinceOrderedRecompute = 0;
    };

    enum class BottleneckType {
        CPU_BOUND,
        GPU_BOUND,
        MEMORY_BOUND,
        LOADING_BOUND,
        THERMAL_CONSTRAINED,
        UNKNOWN,
        STABLE
    };

    struct PerformanceSnapshot {
        FrameMetrics current;
        FrameMetrics historicalAvg;
        BottleneckType bottleneck = BottleneckType::UNKNOWN;
        std::string primaryCostSource;
        double confidence = 0.0;

        /// Retained frame intervals, oldest first. Always a faithful copy of
        /// the internal sample store (synchronised on every committed sample),
        /// so it can never lag behind the statistics derived from it.
        std::vector<double> frameHistory;

        int recentSpikeIndex = -1;

        // Number of valid frame-interval samples retained in the window.
        // Zero means "no measurements yet" - not "frame time was zero".
        // Bounded by the window capacity, so it stops growing on a full
        // window and is NOT a session sample counter.
        size_t frameSamples = 0;

        // Monotonic count of accepted frame-interval samples since the last
        // resetFrameStatistics(). Unlike frameSamples this keeps increasing
        // while the window is full, so a cadence consumer can still detect
        // new samples instead of stalling forever on a saturated window.
        uint64_t acceptedSamples = 0;

        // True once the profiler has received at least one valid sample.
        bool hasValidData = false;
    };

private:
    PerformanceSnapshot m_snapshot;

    // --- Authoritative frame-interval sample store -------------------------
    // Bounded by m_historySize. Insert is O(n) worst case on eviction (a
    // contiguous memmove of at most m_historySize doubles), with no allocation
    // after the first m_historySize inserts. Never sorted in place.
    std::vector<double> m_frameHistory;

    // Reusable sort buffer for the bounded recompute. Grown once, reused.
    std::vector<double> m_sortedScratch;

    // Exact O(1) running sums, maintained on every insert/eviction so mean and
    // variance never depend on the recompute cadence.
    double m_sampleSum = 0.0;
    double m_sampleSumSq = 0.0;

    std::map<std::string, double> m_counterValues;

    // --- Clock seam --------------------------------------------------------
    const FrameClock* m_clock = nullptr;   // null => SteadyFrameClock
    FrameClock::TimePoint m_lastTimestamp{};
    bool m_hasLastTimestamp = false;
    FrameClock::TimePoint m_callbackStart{};
    bool m_hasCallbackStart = false;

    size_t m_historySize = 120;
    bool m_profilingEnabled = true;

    double m_spikeThresholdMs = 33.3;   // Two frames at 60Hz
    int m_spikeCount = 0;               // lifetime counter
    int m_windowSpikeCount = 0;         // spikes inside the retained window

    // Cached rolling statistics requiring an ordered window, recomputed at a
    // bounded cadence rather than sorting the entire window on every frame.
    double m_cachedMedian = 0.0;
    double m_cachedP99 = 0.0;
    double m_cachedWorst = 0.0;
    size_t m_samplesSinceRecompute = 0;
    // Window size the cached ordered statistics were computed from. The window
    // growing means the cached values no longer describe the retained samples,
    // so growth forces an immediate recompute; a full window is the only state
    // in which the bounded cadence is allowed to apply.
    size_t m_cachedWindowSize = 0;
    static constexpr size_t kRecomputeInterval = 30;

    uint64_t m_actualObjectCount = 0;
    uint64_t m_actualVisibleCount = 0;
    uint64_t m_actualParticleCount = 0;
    bool m_objectCountValid = false;
    bool m_visibleCountValid = false;
    bool m_particleCountValid = false;

    // --- Single private sink for frame-interval measurements --------------
    void commitInterval(double frameTimeMs);
    void evictOldest();
    void recomputeOrderedStatistics();
    void clearOrderedStatistics();

public:
    // Sanity bounds for a single frame interval. A real frame is never
    // instantaneous and never takes five seconds; anything outside these bounds
    // (and any non-finite value) is rejected as an invalid observation rather
    // than folded into the statistics.
    static constexpr double kMinIntervalMs = 0.0;
    static constexpr double kMaxIntervalMs = 5000.0;

    Profiler();
    ~Profiler() = default;

    Profiler(const Profiler&) = delete;
    Profiler& operator=(const Profiler&) = delete;

    // --- Clock injection --------------------------------------------------
    /// Inject a frame clock. Pass nullptr to fall back to SteadyFrameClock.
    /// The clock is NOT owned and must outlive this Profiler.
    void setFrameClock(const FrameClock* clock) { m_clock = clock; }
    const FrameClock& frameClock() const;

    // --- AUTHORITATIVE frame-interval producer ----------------------------
    /// Observe one frame. Reads the injected clock, derives the interval from
    /// the previously observed timestamp, validates it and commits it.
    ///
    /// Returns the committed interval in milliseconds, or 0.0 when nothing was
    /// committed (first observation, disabled profiling, or invalid delta such
    /// as a non-monotonic or non-finite timestamp).
    ///
    /// This is the only frame-interval producer used in production.
    double onFrameObserved();

    /// Commit an externally measured frame interval (milliseconds).
    /// Same sink as onFrameObserved(). Invalid values (non-finite, <= 0,
    /// > 5000 ms) are rejected and change nothing.
    void recordFrameInterval(double frameTimeMs);

    // --- CPU callback duration (NOT frame interval) -----------------------
    /// Brackets an instrumented callback to measure its CPU execution time.
    /// Feeds cpuTimeMs only; never writes frame-interval history.
    void beginFrame();
    void endFrame();

    /// Records the CPU-side duration of an instrumented callback directly.
    /// This is the time spent inside the hooked function - it is NOT total
    /// frame time and NOT GPU time. Non-finite or negative values are rejected.
    void recordCallbackDuration(double ms);

    // --- Verified counter setters ---
    // These are only called by an actual collector. Until then the
    // corresponding metric stays marked unavailable.
    //
    // Each setter writes BOTH the internal value and the published snapshot, so a
    // collector's value is visible immediately instead of only after the next
    // frame commit. (Previously the published copy was only refreshed inside
    // commitInterval(), so a count set between frames stayed unreadable - and
    // marked invalid - until an unrelated frame arrived.)
    void setObjectCount(uint64_t count) {
        m_actualObjectCount = count;
        m_objectCountValid = true;
        m_snapshot.current.objectCount = count;
        m_snapshot.current.objectCountValid = true;
    }
    void setVisibleObjectCount(uint64_t count) {
        m_actualVisibleCount = count;
        m_visibleCountValid = true;
        m_snapshot.current.visibleObjectCount = count;
        m_snapshot.current.visibleObjectCountValid = true;
    }
    void setParticleCount(uint64_t count) {
        m_actualParticleCount = count;
        m_particleCountValid = true;
        m_snapshot.current.particleCount = count;
        m_snapshot.current.particleCountValid = true;
    }
    void setMemoryUsage(uint64_t mb) { m_snapshot.current.memoryUsageMb = mb; m_snapshot.current.memoryValid = true; }
    void setDrawCallCount(uint64_t calls) { m_snapshot.current.drawCalls = calls; m_snapshot.current.drawCallCountValid = true; }

    // Explicitly invalidate a counter so a stale value cannot be read as current.
    void invalidateObjectCount() {
        m_objectCountValid = false;
        m_actualObjectCount = 0;
        m_snapshot.current.objectCount = 0;
        m_snapshot.current.objectCountValid = false;
    }
    void invalidateVisibleObjectCount() {
        m_visibleCountValid = false;
        m_actualVisibleCount = 0;
        m_snapshot.current.visibleObjectCount = 0;
        m_snapshot.current.visibleObjectCountValid = false;
    }
    void invalidateParticleCount() {
        m_particleCountValid = false;
        m_actualParticleCount = 0;
        m_snapshot.current.particleCount = 0;
        m_snapshot.current.particleCountValid = false;
    }
    void invalidateMemoryUsage() { m_snapshot.current.memoryValid = false; m_snapshot.current.memoryUsageMb = 0; }

    /// Commit a validated GPU execution-time sample produced by an
    /// asynchronous timer-query backend. This is a SEPARATE metric: it never
    /// touches the frame interval, the CPU callback duration or FPS, and it never
    /// blocks on the GPU. Invalid or implausible values are rejected.
    void recordGpuTime(double ms);

    // --- GPU time: intentionally not settable without a validated timer ---
    void markGpuTimeUnavailable() { m_snapshot.current.gpuTimeValid = false; m_snapshot.current.gpuTimeMs = 0.0; }

    const PerformanceSnapshot& getSnapshot() const { return m_snapshot; }
    PerformanceSnapshot& getSnapshot() { return m_snapshot; }
    bool isProfilingEnabled() const { return m_profilingEnabled; }

    void setProfilingEnabled(bool enabled) { m_profilingEnabled = enabled; }
    /// Set retained-window capacity. Values below 1 are clamped to 1.
    /// Existing samples are trimmed oldest-first; stored window shrinks. The
    /// published mean, variance, spike count, spike index and ordered-statistics
    /// freshness are recomputed for the window that remains.
    void setHistorySize(size_t size);
    size_t getHistorySize() const { return m_historySize; }
    /// Changing the threshold reclassifies the retained window (O(n), rare).
    /// The published spike count AND the recorded spike index are recomputed,
    /// so neither describes the previous threshold's classification.
    /// A non-finite value is rejected and the previous threshold is kept:
    /// NaN compares false against every sample, so storing it would silently
    /// classify no frame as a spike for the rest of the session.
    void setSpikeThreshold(double ms);
    double getSpikeThreshold() const { return m_spikeThresholdMs; }

    BottleneckType classifyBottleneck();
    std::string getBottleneckDescription() const;

    /// Exact mean of the retained window (0.0 when empty).
    double getAverageFrameTime() const;
    double getMinFrameTime() const;
    double getMaxFrameTime() const;
    /// Exact population variance of the retained window (0.0 when empty).
    double getFrameTimeVariance() const;
    /// Ordered statistics. Exact on every sample while the window grows; at a
    /// full window up to (cadence - 1) samples old. Read
    /// getSnapshot().current.orderedStatisticsFresh before treating them as
    /// current (see FrameMetrics comment).
    double getMedianFrameTime() const { return m_cachedMedian; }
    double getP99FrameTime() const { return m_cachedP99; }
    int countSpikes(double thresholdMs) const;

    size_t getSampleCount() const { return m_snapshot.frameSamples; }
    bool hasValidData() const { return m_snapshot.hasValidData; }

    // Clears frame-interval statistics but keeps the profiler usable and keeps
    // the injected clock. The next observation re-establishes the baseline, so
    // a session boundary cannot contribute an artificial interval.
    // Used at level boundaries so session-wide monitoring is not destroyed.
    void resetFrameStatistics();

    void reset();
    std::map<std::string, double> getMetricsMap() const;
};

} // namespace fleetapex

#endif // FLEET_APEX_PROFILER_H
