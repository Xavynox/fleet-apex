/**
 * FLEET APEX v0.6 - FleetCore Header
 *
 * Orchestration and SESSION LIFECYCLE.
 *
 * ---------------------------------------------------------------------------
 * SESSION MODEL
 * ---------------------------------------------------------------------------
 * A "session" is one continuous gameplay visit to one level. The core owns the
 * session identity so that no measurement or structural profile can leak from
 * one level into the next:
 *
 *   NONE  --onLevelLoadStarted-->  LOADING  --onLevelLoadComplete-->  ACTIVE
 *     ^                                                                  |
 *     +--------------------------- onLevelExit --------------------------+
 *
 * Generation: a monotonically increasing counter, bumped once per new session.
 * It is the only identity used to decide "is this reading current?", because the
 * game exposes no stable cross-session level identifier that is safe to rely on.
 * The level id/name are recorded for diagnostics only.
 *
 * Idempotency: Geometry Dash can emit the same lifecycle transition more than
 * once. A repeated onLevelLoadStarted() for the session that is already LOADING is
 * ignored, and onLevelLoadComplete()/onLevelExit() are no-ops outside the state
 * they transition from.
 *
 * Pause policy: on pause the retained frame window and the timestamp baseline are
 * discarded, and they are discarded again on resume. A pause therefore cannot
 * contribute a multi-second "frame interval" or a permanent percentile to the
 * session, at the cost of restarting the window. This is the conservative choice:
 * a contaminated window is worse than a short one.
 *
 * ---------------------------------------------------------------------------
 * CONFIGURATION HONESTY
 * ---------------------------------------------------------------------------
 * `enableAutoOptimization` governs whether optimizations may ever be *applied*.
 * It does NOT gate passive analysis: profiling, structural analysis and
 * classification run whenever their subsystems are enabled. `enableCPULiberation`
 * and `enableGPUAssist` do not imply their implementations exist; the optimization
 * layer is not implemented in this stage.
 */

#ifndef FLEET_APEX_FLEET_CORE_H
#define FLEET_APEX_FLEET_CORE_H

#include "Profiler.h"
#include "LevelAnalyzer.h"
#include "AdaptiveEngine.h"
#include "OperatingMode.h"
#include "ParticleBudget.h"
#include "BenchmarkRecorder.h"
#include "BenchmarkMetadata.h"
#include "Renderer/BatchObservation.hpp"
#include "Renderer/BatchOwnership.hpp"
#include "Renderer/CocosBatchAdapter.hpp"
#include "Renderer/GlesDiagnostics.h"
#include "Renderer/RendererBackendSelection.hpp"
#include "Renderer/RendererBenchmark.hpp"
#include "Renderer/RendererCoordinator.h"
#include "Renderer/ShadowRenderer.hpp"

#include <chrono>
#include <cstdint>
#include <functional>
#include <memory>
#include <string>

// The single authoritative version of the engine. CMake defines this from the
// project() version, which is also what the package metadata is generated from,
// so the internal string and mod.json cannot drift apart. The fallback keeps a
// host-only test build (no CMake) compiling with the same value.
#ifndef FLEET_APEX_VERSION
#define FLEET_APEX_VERSION "0.7.10"
#endif

namespace fleetapex {

/// The core IS the executor: it owns the runtime switches and their confirmed
/// state, so the optimisation layer can never record an action that did not
/// actually change the game.
class FleetCore : public OptimizationExecutor {
public:
    enum class InitStatus {
        NOT_INITIALIZED,
        INITIALIZING,
        READY,
        FAILED
    };

    enum class Platform {
        Android,
        DESKTOP_WINDOWS,
        DESKTOP_LINUX,
        DESKTOP_MACOS,
        /// iOS device build (arm64).
        IOS,
        UNKNOWN
    };

    enum class SessionState {
        /// No gameplay session: menu, loading screen, or after level exit.
        NONE,
        /// Level load in progress; frames are not attributed to the level yet.
        LOADING,
        /// Gameplay active: frame observations belong to this session.
        ACTIVE
    };

    struct Config {
        // Profiling
        bool enableProfiling = true;
        size_t frameHistorySize = 120;

        /// What the mod is allowed to run. Lightweight is the shipped default:
        /// structural analysis is OFF there, so this flag now starts false.
        /// Selecting Diagnostic or Experimental through setOperatingMode() is
        /// the only automatic path to a true value, and it is a player action.
        OperatingMode operatingMode = kDefaultOperatingMode;

        // Analysis. OFF by default: the default mode is Lightweight, which is
        // frame measurement only. An explicit configuration may still request
        // it, and Diagnostic/Experimental switch it on as part of the mode.
        bool enableLevelAnalysis = false;

        // Adaptive optimization (ACTUATION gate - never gates passive analysis).
        // Opt-in: automatic optimisation is OFF on a fresh install.
        bool enableAutoOptimization = false;

        // Performance mode (diagnostic-only for first release)
        AdaptiveEngine::PerformanceMode defaultMode = AdaptiveEngine::PerformanceMode::SAFE;

        // Debug/Developer settings
        bool enableDebugLogging = false;
        bool enablePerformanceHUD = false;
        bool enablePerformanceMap = false;
        bool enableLevelReport = false;

        // --- v0.5 performance engine (all opt-in, all reversible) -------
        // Config flags only: a flag permits an action, it never creates a
        // capability. The capability table (OptimizationLayer::spec) decides
        // what exists; the policy decides what is permitted.
        bool enableCPULiberation = false;
        bool enableGPUAssist = false;

        // Safe, no-visual-change optimisations.
        // CpuSpriteFastPath is EXPERIMENTAL and OFF BY DEFAULT: every eligible
        // CCSprite::draw() pays for a budget check, a content-size lookup, two
        // scale lookups, an opacity lookup and a skip decision, while the
        // batched level-object path it cannot touch draws most of a level. No
        // device benchmark showed a net win, so it is opt-in only.
        bool enableSpriteFastPath = false;
        bool enableDiagnosticsWorkload = true;
        bool enableGpuTimer = true;

        // Visible or verification-dependent optimisations. Opt-in: the particle
        // budget is OFF on a fresh install and this flag IS the player's
        // explicit consent, never a profile default.
        bool enableParticleBudget = false;
        /// Benchmark capture is a developer/diagnostics action: OFF by default, so
        /// an installed mod never reserves the recorder's buffers or touches the
        /// frame path with a capture. Nothing starts it implicitly.
        bool enableBenchmarkRecorder = false;
        bool enableGpuBatchFilter = false;
        bool enableGpuParticleRenderAssist = false;

        // --- v0.7.8 renderer consent (all opt-in, all OFF) ---------------
        // A flag permits the renderer to be PREPARED; it never grants render
        // ownership. Ownership also needs a probed compute context, a ready
        // pipeline, bound textures and a passing parity gate.
        bool enableGpuObjectRenderer = false;
        bool enableCpuObjectRenderer = false;
        /// Shows the FLEET GPU RENDERER section in the pause-menu dashboard.
        bool enableRendererDiagnostics = false;
        // --- v0.7.8 Cocos batch integration (Phases 2-6, all OFF) --------
        /// Observation hooks on CCTextureAtlas::drawQuads. Copies geometry into
        /// a bounded buffer and records one line per batch. OFF by default: a
        /// player who did not ask for it pays one branch per batch.
        bool enableBatchObservation = false;
        /// Offscreen shadow pass. Cannot change the visible frame, but it does
        /// cost a second draw, so it is opt-in.
        bool enableShadowRendering = false;
        /// The single-batch visible replacement. EXPERIMENTAL and OFF: it
        /// requires Experimental mode, a passed shadow self test and a batch that
        /// passes every eligibility gate.
        bool enableFirstBatchReplacement = false;
        /// Records renderer frame times for the benchmark scenarios. OFF: it
        /// reserves a sample ring and nothing starts it implicitly.
        bool enableRendererBenchmark = false;
        /// Cap used by the particle budget when it is enabled. Validated on
        /// every setConfig(); an invalid value falls back to the default.
        size_t particleBudget = kDefaultParticleBudget;
    };

private:
    InitStatus m_status = InitStatus::NOT_INITIALIZED;
    Platform m_platform = Platform::UNKNOWN;

    std::unique_ptr<Profiler> m_profiler;
    std::unique_ptr<LevelAnalyzer> m_analyzer;
    std::unique_ptr<AdaptiveEngine> m_adaptiveEngine;

    Config m_config;
    // Version comes from the ONE build-time definition (FLEET_APEX_VERSION), not
    // from an independent literal that can silently disagree with the package.
    std::string m_version = FLEET_APEX_VERSION;

    // --- Session lifecycle state ---
    SessionState m_sessionState = SessionState::NONE;
    uint64_t m_sessionGeneration = 0;
    int32_t m_sessionLevelId = 0;
    std::string m_sessionLevelName;
    std::string m_gameVersion;
    bool m_paused = false;
    bool m_objectCountPublished = false;

    /// Optional asynchronous GPU timer. NOT owned and must outlive the core.
    GpuTimerRing* m_gpuTimer = nullptr;
    /// Frames between process-memory polls, so the read is bounded.
    uint32_t m_framesSinceMemoryPoll = 0;

    /// True while the CPU sprite fast-path switch is really on. Only a
    /// confirmed apply() sets it; rollback clears it.
    bool m_spriteFastPathActive = false;
    /// True while FLEET APEX's own diagnostics workload reduction is on.
    bool m_diagnosticsWorkloadActive = false;
    /// True while the particle allocation budget is really on.
    bool m_particleBudgetActive = false;
    /// The performance mode the current policy was built from, so a change is
    /// detected instead of re-applying a preset on every config write.
    AdaptiveEngine::PerformanceMode m_policyMode = AdaptiveEngine::PerformanceMode::SAFE;

    /// The workload gates of the selected operating mode. Recomputed only when
    /// the mode changes, so the frame path reads a bool, not a switch.
    ModePolicy m_modePolicy = modePolicyOf(kDefaultOperatingMode);
    /// Monotonic count of player-visible mode transitions (diagnostics only).
    uint64_t m_operatingModeChanges = 0;

    /// True between a successful beginCallbackMeasurement() and its matching
    /// endCallbackMeasurement(). Guarantees at most one callback measurement is
    /// in flight, so a repeated, nested or duplicated entry cannot bracket the
    /// same callback twice.
    bool m_callbackInFlight = false;
    /// Callback durations committed during this session.
    uint64_t m_callbackMeasurements = 0;
    /// The most recent COMPLETED gameplay-callback duration. It is offered to a
    /// running benchmark capture as the previous frame's callback cost, which is
    /// at most one frame old; a capture never invents a value when none exists.
    double m_lastCallbackMs = 0.0;
    bool m_lastCallbackValid = false;

    /// Explicit-start benchmark capture. Allocated once, empty until a capture
    /// begins, so it costs nothing while disabled.
    std::unique_ptr<BenchmarkRecorder> m_benchmarkRecorder;
    /// The v0.7.8 render core. Owned here so its lifecycle follows the engine;
    /// the GL backend is NOT owned (the host owns it).
    std::unique_ptr<renderer::RendererCoordinator> m_renderer;
    /// Platform GL loader for the diagnostic (dlopen on Android). Owned here so
    /// its lifetime is the engine's.
    std::unique_ptr<renderer::IGlesRuntime> m_glRuntime;
    /// The diagnostic runner and its per-context cache.
    renderer::GlDiagnosticRunner m_glDiagnostics;

    /// v0.7.8 Cocos integration. The adapter owns ONE snapshot at a time, so the
    /// shadow pass and the optional replacement always see the batch that was
    /// just captured and never a stale earlier one.
    renderer::CocosBatchAdapter m_batchAdapter;
    renderer::BatchObserver m_batchObserver;
    renderer::BatchOwnershipTable m_batchOwnership;
    renderer::ShadowRenderer m_shadow;
    renderer::BackendSelection m_backendSelection;
    renderer::FrameTimeRing m_rendererFrames;
    renderer::BenchmarkCounters m_rendererCounters;

    bool m_shadowSelfTestPassed = false;
    std::string m_shadowSelfTestReason = "NOT RUN";
    bool m_shadowReady = false;
    /// Batches this session has claimed for a visible custom draw. The
    /// expansion strategy stays at one until that batch is verified.
    uint64_t m_customClaimsTotal = 0;
    /// True while FLEET must draw the current batch instead of vanilla.
    bool m_customClaimedThisBatch = false;
    bool m_shadowDrawnThisFrame = false;
    uint32_t m_glContextGeneration = 1;
    uint64_t m_automaticProbeGeneration = 0;
    /// Last EGL context identity observed on the render thread. A different
    /// identity (or a lost context) invalidates every captured GL resource.
    renderer::GlContextIdentity m_lastGlContext;
    bool m_glContextSeen = false;
    bool m_glContextLost = false;

    /// Identity of the current (or last finished) capture. Replaced wholesale
    /// by every startBenchmarkCapture(), so a new capture can never inherit the
    /// previous run's device, mode or timestamps. Sealed when it stops.
    BenchmarkMetadata m_runMetadata;
    /// Monotonic capture clock. Only read while a capture is starting or
    /// stopping, never in a frame.
    std::chrono::steady_clock::time_point m_captureStartedSteady{};
    bool m_captureClockValid = false;

    /// Subsystem measurements waiting for the next recorded frame. Each carries
    /// its own availability flag, so an unavailable measurement is never
    /// published as a zero. `generation` ties a measurement to the session that
    /// produced it, and every entry is consumed by exactly one frame.
    struct PendingTimings {
        bool objectScan = false;
        double objectScanMs = 0.0;
        uint32_t rescanCursor = 0;
        uint32_t rescanObjects = 0;

        bool uiRefresh = false;
        double uiRefreshMs = 0.0;

        bool graphRedraw = false;
        bool graphRedrew = false;
        double graphRedrawMs = 0.0;

        bool levelAnalysis = false;
        double levelAnalysisMs = 0.0;

        uint64_t generation = 0;
    } m_pending;
    void clearPendingTimings() { m_pending = PendingTimings(); }

    // Lifecycle callbacks
    std::function<void()> m_onInitComplete;
    std::function<void(const std::string&)> m_onError;

    // Internal helpers
    bool initializeProfiler();
    bool initializeAnalyzer();
    bool initializeAdaptiveEngine();
    void updatePlatform();
    void endSessionInternal();
    /// Apply a profile preset and its disclosed consent rule. Only called when
    /// the player selects a mode; it never runs at session start.
    void applyProfileSelection(AdaptiveEngine::PerformanceMode mode);
    /// Push the saved consent and the mode gates into the render core. The
    /// renderer never activates itself from this call.
    void applyRendererConfig();
    /// Complete the capture's metadata from the recorder's final statistics and
    /// the current thermal reading, then seal it. Idempotent.
    void finalizeBenchmarkMetadata();

public:
    FleetCore();
    /// Testable constructor: injects the platform GL runtime. Production uses
    /// the default constructor, which creates the real platform runtime.
    explicit FleetCore(std::unique_ptr<renderer::IGlesRuntime> runtime);
    ~FleetCore();

    // Core lifecycle
    bool initialize();
    void shutdown();
    InitStatus getStatus() const { return m_status; }

    // Configuration
    void setConfig(const Config& config);
    const Config& getConfig() const { return m_config; }
    Config& getConfig() { return m_config; }

    // --- Operational modes (v0.7.7) -----------------------------------------
    /// Select the workload mode. This is the ONLY path into a more expensive
    /// mode, it takes effect immediately (the same call, not on the next
    /// frame), and leaving Experimental rolls its applied actions back through
    /// the executor before the new gates apply. Returns true when the mode
    /// actually changed; a repeated selection is a no-op so no callback or
    /// action is duplicated.
    bool setOperatingMode(OperatingMode mode);
    OperatingMode getOperatingMode() const { return m_config.operatingMode; }
    /// The gates the engine is reading right now.
    const ModePolicy& modePolicy() const { return m_modePolicy; }
    /// True when the selected mode allows the bounded structural scan. The
    /// explicit configuration flag is still authoritative, so a saved
    /// preference is never silently vetoed.
    bool levelAnalysisEnabled() const {
        return m_config.enableLevelAnalysis;
    }
    /// The object-position sweep is derived analysis, so the mode gates it:
    /// Lightweight never runs it, even when level analysis is otherwise on.
    bool positionRescanEnabled() const {
        return m_config.enableLevelAnalysis && m_modePolicy.positionRescan &&
               m_sessionState == SessionState::ACTIVE;
    }
    /// True when the player's automation consent is permitted by the mode.
    bool automationPermitted() const { return m_modePolicy.automation; }
    uint64_t operatingModeChanges() const { return m_operatingModeChanges; }

    // --- OptimizationExecutor -------------------------------------------------
    // The runtime switches behind the optimisation layer. `available()` says
    // whether the capability can really be switched on now, `apply()`/
    // `rollback()` perform the change and `active()` confirms its state.
    bool available(OptimizationFeature feature) const override;
    bool apply(OptimizationFeature feature) override;
    bool rollback(OptimizationFeature feature) override;
    bool active(OptimizationFeature feature) const override;

    /// True while the CPU sprite draw fast-path switch is really on.
    /// The v0.7.8 renderer core. It never draws by itself: the host must bind
    /// textures and submit frames, and ownership is refused until every gate
    /// passes. Read-only consumers use the coordinator's own accessors.
    renderer::RendererCoordinator& renderer() { return *m_renderer; }
    const renderer::RendererCoordinator& renderer() const { return *m_renderer; }

    // --- v0.7.8 GL runtime diagnostic --------------------------------------
    // A diagnostic ACTION, not a renderer switch. It asks the game's own GL
    // context what it supports, compiles the renderer's programs and runs one
    // bounded compute dispatch. It never grants ownership and never draws.

    /// Directory that receives the exported report. Empty disables the save.
    void setGlDiagnosticExportDirectory(const std::string& directory);
    const std::string& glDiagnosticExportDirectory() const;

    /// Request one probe. Safe from a dashboard callback: it only sets a flag,
    /// because the probe must run on the render thread. Returns false with a
    /// reason when the engine cannot accept it now.
    bool requestGlDiagnosticProbe(std::string* reason = nullptr);
    bool glDiagnosticPending() const { return m_glDiagnostics.pending(); }

    /// Execute the pending probe. MUST be called from the GL render thread with
    /// the game's context current (the CCDirector::drawScene hook does this).
    /// Returns true when a probe actually ran in this call.
    bool serviceGlDiagnosticProbe();

    /// The current state, last report and exported path.
    const renderer::GlDiagnosticRunner& glDiagnostics() const { return m_glDiagnostics; }
    renderer::GlDiagnosticRunner& glDiagnostics() { return m_glDiagnostics; }

    /// Re-write the last report to the export directory.
    bool exportGlDiagnosticLog(std::string* path, std::string* error = nullptr) const;

    // --- v0.7.8 Cocos batch integration (Phases 2-6) ----------------------
    // Every call below is a RENDER-THREAD call made from the Geode hooks in
    // main.cpp. None of them grants render ownership of the visible frame by
    // itself: the ownership table decides, and it starts every batch on vanilla.

    bool cocosBatchCaptureEnabled() const { return m_config.enableBatchObservation; }
    bool shadowRenderingEnabled() const {
        return m_config.enableShadowRendering && m_shadowReady;
    }
    /// The visible-replacement gate: consent AND the mode's experimental gate.
    bool firstBatchReplacementEnabled() const {
        return m_config.enableFirstBatchReplacement && m_modePolicy.experimentalActions;
    }

    /// Frame brackets for the observer. They reset per-frame records only.
    void beginBatchFrame();
    void endBatchFrame();

    /// Open one owned copy. Returns the destination buffer (owned by the
    /// adapter, valid until the next beginCocosBatch) or nullptr with a reason.
    renderer::CocosQuad* beginCocosBatch(const renderer::CocosBatchHeader& header,
                                         std::string* reason);

    /// Validate the copy, record the observation, then decide the batch owner.
    /// Returns true only when FLEET must submit the visible draw for this batch;
    /// the caller then calls submitCustomBatch() and skips vanilla on success.
    bool finishCocosBatch(const renderer::CocosBatchHeader& header);

    /// Draw the claimed batch to the currently bound framebuffer. False when the
    /// claim is gone or the pass failed; the caller must then draw vanilla.
    bool submitCustomBatch();

    /// After the vanilla atlas draw: run the offscreen shadow pass for a batch
    /// that owns SHADOW_OWNED. At most one batch per frame.
    void afterVanillaBatch();

    const renderer::BatchObserver& batchObserver() const { return m_batchObserver; }
    const renderer::CocosBatchAdapter& batchAdapter() const { return m_batchAdapter; }
    const renderer::BatchOwnershipTable& batchOwnership() const { return m_batchOwnership; }
    const renderer::ShadowRenderer& shadowRenderer() const { return m_shadow; }
    const renderer::BackendSelection& backendSelection() const { return m_backendSelection; }
    /// Entry points for the GL context current on THIS thread, or nullptr. The
    /// batch hooks use it to read the exact state the game is drawing with.
    const renderer::GlesApi* currentGlesApi() const;
    /// Bumped by onGlContextChanged(). A texture name is only reused while the
    /// generation it was observed under is current.
    uint32_t glContextGeneration() const { return m_glContextGeneration; }

    bool shadowVerified() const { return m_shadowSelfTestPassed; }
    const std::string& shadowSelfTestReason() const { return m_shadowSelfTestReason; }

    /// Run the shadow self test once per context, on the render thread, with the
    /// game's context current. Explicit diagnostic; a bounded fence waits first.
    bool runShadowSelfTest();

    /// One-shot automatic capability detection: requested when the engine
    /// starts, serviced by the render thread, cached per context. It means a
    /// player never has to press a probe button to get an honest answer.
    void requestAutomaticProbe();
    /// Poll the platform EGL context once on the render thread. When the
    /// current context differs from the last observed one, or the context is
    /// lost, this calls onGlContextChanged() and returns true. One EGL query
    /// per frame; no frame allocation and no GL call.
    bool pollGlContextChange();
    /// The game's GL context changed or was lost: every captured resource is
    /// dropped and re-detection is requested.
    void onGlContextChanged();

    /// One line naming the backend this device gets and why.
    std::string rendererBackendLine() const;

    void recordRendererFrame(double frameMs);
    renderer::RendererBenchmarkReport buildRendererBenchmarkReport(
        renderer::BenchmarkScenario scenario) const;
    const renderer::FrameTimeRing& rendererFrames() const { return m_rendererFrames; }
    renderer::BenchmarkCounters& rendererCounters() { return m_rendererCounters; }

    bool spriteFastPathActive() const { return m_spriteFastPathActive; }
    /// True while the diagnostics workload reduction is really on.
    bool diagnosticsWorkloadActive() const { return m_diagnosticsWorkloadActive; }
    bool particleBudgetActive() const { return m_particleBudgetActive; }

    // --- Particle budget reporting ----------------------------------------
    /// True when this build has a safe, verified particle-creation hook. False
    /// on Android and Windows, where the binding is inlined.
    bool particleBudgetSupported() const;
    /// Platform-specific support/availability message. Never claims support on
    /// a platform where the hook does not exist.
    std::string particleBudgetSupportReason() const;
    /// The configured cap, already validated. Never zero.
    size_t particleBudgetCap() const;
    /// The cap the runtime budget is actually using now (the executor's state).
    size_t particleBudgetEffectiveCap() const;
    /// Particle systems whose creation request was actually clamped. Counted
    /// once per system creation, never per frame.
    uint64_t particleBudgetClampedSystems() const;
    uint64_t particleBudgetRequestedTotal() const;
    uint64_t particleBudgetEffectiveTotal() const;
    void recordParticleBudget(size_t requested, size_t effective);

    // Accessors
    Profiler& getProfiler() const { return *m_profiler; }
    LevelAnalyzer& getAnalyzer() const { return *m_analyzer; }
    AdaptiveEngine& getAdaptiveEngine() const { return *m_adaptiveEngine; }

    // Platform info
    Platform getPlatform() const { return m_platform; }
    std::string getPlatformString() const;
    const std::string& getVersion() const { return m_version; }

    // --- Session state ---
    SessionState getSessionState() const { return m_sessionState; }
    uint64_t getSessionGeneration() const { return m_sessionGeneration; }
    bool hasActiveSession() const { return m_sessionState == SessionState::ACTIVE; }
    int32_t getSessionLevelId() const { return m_sessionLevelId; }
    const std::string& getSessionLevelName() const { return m_sessionLevelName; }
    bool isPaused() const { return m_paused; }

    // --- Game lifecycle hooks ---
    void onLevelLoadStarted(const std::string& levelName, int32_t levelId);
    void onObjectAdded(int32_t objectId, int32_t x, int32_t y, int32_t type);
    void onLevelLoadComplete();
    /// An object was verifiably removed from the level. The id is the stable
    /// session-scoped identity supplied by the game hook; no game pointer is
    /// retained by the engine.
    void onObjectRemoved(int32_t objectId);

    /// Level exit / return to menu. Safe to call when no session exists.
    void onLevelExit();
    /// Gameplay paused. Discards the in-flight interval (see pause policy).
    void onGameplayPaused();
    /// Gameplay resumed. Re-establishes the frame-interval baseline.
    void onGameplayResumed();

    /// Authoritative per-frame entry point. Observes exactly one frame interval
    /// and runs passive analysis. Frames outside an ACTIVE session are ignored,
    /// so menu/loading frames are never attributed to a level.
    void onFrameObserved();

    /// Brackets ONE instrumented gameplay callback (see the hook on
    /// GJBaseGameLayer::update). The measured duration is the CPU execution
    /// time of that callback: it is NOT the frame interval and NOT total frame
    /// time. Callers that can observe the pairing themselves should use
    /// beginCallbackMeasurement()/endCallbackMeasurement() so an exception
    /// cannot leave a measurement open.
    void onFrameStart();
    void onFrameEnd();

    /// Begin instrumenting one gameplay callback. Returns true only when a
    /// measurement actually started (engine READY, session ACTIVE, not paused,
    /// profiling enabled, and nothing already in flight). Never nested: a
    /// second begin while one is in flight returns false.
    bool beginCallbackMeasurement();
    /// End the measurement begun by beginCallbackMeasurement(). A no-op when
    /// nothing is in flight, so an unbalanced or duplicated end cannot commit a
    /// duration that was never started, or commit the same one twice.
    void endCallbackMeasurement();
    bool isCallbackMeasurementInFlight() const { return m_callbackInFlight; }
    uint64_t getCallbackMeasurementCount() const { return m_callbackMeasurements; }
    void onObjectMoved(int32_t objectId, int32_t newX, int32_t newY);

    // --- Benchmark capture (v0.7.6) -----------------------------------------
    /// The recorder. Disabled until startBenchmark() is called explicitly; its
    /// buffers are reserved by begin() and released by reset().
    BenchmarkRecorder& benchmarkRecorder() const { return *m_benchmarkRecorder; }
    /// Start a capture. Refused while a capture is already running or when the
    /// supplied configuration is unusable. Game/platform metadata the core owns
    /// is filled in here; nothing is invented.
    bool startBenchmarkCapture(const BenchmarkRecorder::Config& config);
    /// Stop the running capture. A no-op when nothing is recording.
    bool stopBenchmarkCapture();

    /// Metadata of the running capture, or of the last finished one. Immutable
    /// once `sealed` is true; a new capture replaces the whole record.
    const BenchmarkMetadata& benchmarkRunMetadata() const { return m_runMetadata; }

    /// True while a capture is running. This is the ONE gate the hook layer and
    /// the dashboard consult before paying for a subsystem timer, so a build
    /// with capture disabled takes a single branch and reads no clock.
    bool benchmarkCaptureActive() const {
        return m_benchmarkRecorder && m_benchmarkRecorder->isRecording();
    }

    /// Measured duration of one bounded object-position rescan slice, with the
    /// cursor to resume from and the number of objects it processed. Ignored
    /// unless a capture is running; consumed by the next recorded frame.
    void recordObjectScanTiming(double ms, uint32_t cursor, uint32_t objects);

    /// Measured dashboard refresh, including the graph redraw it performed. The
    /// panel calls this, never a gameplay callback; the values are consumed by
    /// the next recorded frame of the same session.
    void recordDashboardTiming(double refreshMs, bool graphRedrew, double graphRedrawMs);

    // Update loop (manual analysis tick; passive analysis only)
    void update();

    // --- Thermal intelligence (v0.6) ---------------------------------------
    /// The source is NOT owned and must outlive the core. A platform without a
    /// dependable source simply reports unsupported; nothing is invented.
    void setThermalSource(ThermalSource* source);
    ThermalProbe& thermalProbe();
    const ThermalProbe& thermalProbe() const;
    /// Current thermal snapshot from the engine's bounded probe. O(1).
    ThermalSnapshot thermalSnapshot() const;

    /// Descriptive game version for benchmark environment metadata (recorded by
    /// the entry point when the loader exposes it). Empty means unavailable.
    void setGameVersion(const std::string& version) { m_gameVersion = version; }
    const std::string& getGameVersion() const { return m_gameVersion; }

    // --- Performance engine (v0.5) ----------------------------------------
    /// Re-apply the configuration to the actuation policy. Called after init
    /// and after any configuration change.
    void applyOptimizationPolicy();
    OptimizationLayer& optimization();
    const OptimizationLayer& optimization() const;
    Benchmark& benchmark();
    MemoryProbe& memoryProbe();
    void setMemorySource(MemorySource* source);

    /// Explicit benchmark control (never started implicitly).
    bool beginBenchmark(const std::string& conditions);
    void stopBenchmark();
    bool benchmarkRecording() const;

    /// The timer ring is NOT owned and must outlive the core.
    void setGpuTimerRing(GpuTimerRing* ring);
    GpuTimerRing* gpuTimerRing() const { return m_gpuTimer; }
    /// Commit a validated GPU timing sample. Separate from the frame interval.
    void onGpuTimeSample(double ms);

    // Callbacks
    void setOnInitComplete(std::function<void()> callback) { m_onInitComplete = callback; }
    void setOnError(std::function<void(const std::string&)> callback) { m_onError = callback; }

    // Utility
    std::string getFullVersion() const;
    bool isReady() const { return m_status == InitStatus::READY; }
    std::string getStatusString() const;
    static const char* sessionStateName(SessionState state);
};

} // namespace fleetapex

#endif // FLEET_APEX_FLEET_CORE_H
