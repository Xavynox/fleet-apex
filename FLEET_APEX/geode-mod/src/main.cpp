/**
 * FLEET APEX v0.6 - Geode Mod Entry Point
 *
 * Runtime instrumentation, passive analysis and the user-facing interface.
 *
 * One real game-workload action has a live path in this file: the CCSprite::draw
 * fast-path, which skips only sprites that provably cannot produce a pixel. It
 * is OFF by default, requires Experimental mode plus its own consent, and is
 * gated by the executor-confirmed state. The particle budget hook exists on
 * Apple platforms only (the binding is inlined elsewhere). Every other
 * capability in the table is either measurement, FLEET APEX overhead, or
 * unavailable; nothing here presents those as game optimizations.
 *
 * UI composition:
 *   - The compact HUD is a child of the PlayLayer, created once per level.
 *   - The dashboard is opened from an APEX button added to the pause menu.
 *   - Both read FleetCore through public accessors; neither is required for the
 *     engine to measure or analyse.
 *
 * ---------------------------------------------------------------------------
 * STAGE 4A - RUNTIME VISIBILITY
 * ---------------------------------------------------------------------------
 * The first runtime test reported that the mod loaded but neither the pause-menu
 * entry nor the HUD was visible. Three defects were found in this file and are
 * fixed here:
 *
 *   1. HUD visibility defaulted to OFF (`Config::enablePerformanceHUD` is false),
 *      so a fresh install rendered a hidden node. The presentation default is now
 *      visible; a saved preference still wins, so a player who turned it off
 *      keeps it off.
 *   2. Both UI paths returned early when the engine was not READY, so any engine
 *      failure silently removed the entire interface. The HUD is now attached and
 *      the dashboard can now be opened for any live FleetCore: an incomplete
 *      engine shows UNAVAILABLE values, which is information, not nothing.
 *   3. The pause entry is attached from PauseLayer::customSetup. A second hook on
 *      PauseLayer::setupProgressBars was added by that revision and has been
 *      REMOVED again: it corrupted PauseLayer::create on Android arm64 and made
 *      every pause crash with SIGILL. See the pause menu section below for the
 *      byte-level evidence. (PauseLayer::init is not hooked either: Geode's
 *      bindings define it inline on Windows and Geode refuses to hook inline
 *      functions.)
 *
 * Every stage of the chain now logs one line with the [APEX-UI] prefix. Nothing
 * is logged per frame.
 */

#include <Geode/DefaultInclude.hpp>

#include <Geode/modify/CCDirector.hpp>
#include <Geode/modify/CCSprite.hpp>
#include <Geode/modify/CCSpriteBatchNode.hpp>
#include <Geode/modify/CCTextureAtlas.hpp>
#include <Geode/binding/LevelEditorLayer.hpp>
#include <Geode/modify/GJBaseGameLayer.hpp>
#include <Geode/modify/PauseLayer.hpp>
#include <Geode/modify/PlayLayer.hpp>
#include <Geode/modify/CCParticleSystemQuad.hpp>
#include <Geode/binding/GameObject.hpp>
#include <Geode/loader/Loader.hpp>
#include <chrono>
#include <cstdint>
#include <cstring>
#include <string>

#include "FleetCore.h"
#include "GpuTimer.h"
#include "PerformanceHUD.h"
#include "ProcessMemorySource.h"
#include "ThermalSource.h"
#include "ParticleBudget.h"
#include "CPULiberationEngine.h"
#include "RenderFilter.h"
#include "UI/GeodePreferences.h"
#include "UI/PerformanceDashboard.h"
#include "UI/UIPreferences.h"

using namespace geode::prelude;
using namespace cocos2d;
using namespace fleetapex;

// Global state
static std::unique_ptr<FleetCore> g_core = nullptr;

namespace {

/// Shared per-frame processing budget for the sprite fast-path. Reset on each
/// observed frame; once spent, the hook fails open for the rest of that frame.
fleetapex::RenderFilterBudget g_renderBudget;
fleetapex::RenderFilterStats g_renderStats;

/// Asynchronous GPU timer ring. It has no backend until a platform one is
/// installed, so GPU time is reported unavailable rather than invented.
fleetapex::GpuTimerRing g_gpuTimer;

/// Process resident-set source. This IS the platform implementation, so the
/// "process memory" metric is a real measurement on Android, Windows and
/// macOS, and stays unavailable on a target with no supported API.
fleetapex::ProcessMemorySource g_memorySource;

/// Device thermal source. It reports unsupported wherever this build has no
/// dependable, non-invasive thermal API; it never invents a temperature.
fleetapex::PlatformThermalSource g_thermalSource;

} // namespace

namespace {

/// Stage 4A diagnostic prefix. One grep finds the whole UI chain in the log.
constexpr const char* kUiLog = "[APEX-UI]";

/// The HUD is the primary interface, so a fresh install must show it. A saved
/// preference (fleet-apex.hud.visible) still takes precedence once it exists.
constexpr bool kHudVisibleOnFreshInstall = true;

bool coreReady() {
    return g_core != nullptr && g_core->isReady();
}

/// Stage C: one line per lifecycle transition, never per frame. A device log
/// that ends in an unexpected return to the start of a level then shows the
/// exact ordering of load, completion, pause, resume and exit that preceded it.
void logLifecycle(const char* transition) {
    if (!g_core) {
        log::info("{} lifecycle: {} - no engine instance", kUiLog, transition);
        return;
    }
    log::info("{} lifecycle: {} - state={} gen={} paused={} hud={}", kUiLog, transition,
              FleetCore::sessionStateName(g_core->getSessionState()),
              g_core->getSessionGeneration(), g_core->isPaused(),
              PerformanceHUD::get() != nullptr);
}

} // namespace

// Mod lifecycle handlers using Geode's documented pattern
// Geode v5.11.1 defines: $on_mod(Loaded) - called when mod is loaded
// Geode v5.11.1 has NO $on_mod(Unload) - use RAII pattern for cleanup
$on_mod(Loaded) {
    log::info("{} mod: Loaded event entered", kUiLog);

    try {
        // Presentation preferences are stored separately from engine config.
        // Load them first so a saved, explicit particle-budget consent is part
        // of the engine's initial configuration. On a fresh install they are
        // OFF and the default cap, never an implicit opt-in.
        ui::loadPreferencesFromMod(kHudVisibleOnFreshInstall);

        // Initialize core with the v0.5 defaults: measurement on, automatic
        // optimisation opt-in and therefore off, and only the switches that
        // cannot change the visible frame enabled by default.
        auto config = FleetCore::Config();
        config.enableProfiling = true;
        // The saved mode decides the workload. A fresh install has no saved
        // mode, which is Lightweight: frame measurement only. The structural
        // scan and the position sweep are only switched on by Diagnostic or
        // Experimental, and only because the player selected them.
        config.operatingMode = ui::current().operatingMode;
        const ModePolicy startupMode = modePolicyOf(config.operatingMode);
        config.enableLevelAnalysis = startupMode.levelAnalysis;
        config.enableAutoOptimization = false;  // opt-in, OFF on a fresh install

        config.defaultMode = AdaptiveEngine::PerformanceMode::SAFE;
        config.enableCPULiberation = false;
        config.enableGPUAssist = false;
        config.enableDebugLogging = false;
        // The safe switches are on; every visible or verification-dependent
        // switch starts off (the Config defaults say so). The sprite fast-path
        // is experimental: its per-draw hook added CPU work to every eligible
        // sprite without a measured benefit on the batched level path, so it is
        // off on a fresh install and in every profile.
        // The player's saved consent is honoured only inside a mode that can
        // execute the hook; the engine enforces the same rule again.
        config.enableSpriteFastPath =
            ui::current().spriteFastPathEnabled && startupMode.experimentalActions;
        config.enableDiagnosticsWorkload = ui::current().diagnosticsWorkloadReduction;
        config.enableGpuTimer = true;
        config.enableParticleBudget = ui::current().particleBudgetEnabled;
        config.particleBudget =
            sanitiseParticleBudgetCap(static_cast<size_t>(ui::current().particleBudgetCap));
        config.enableGpuBatchFilter = false;
        config.enableGpuParticleRenderAssist = false;

        g_core = std::make_unique<FleetCore>();
        g_core->setConfig(config);
        // The GPU timer is measurement only: it never applies an optimisation
        // and reports unavailable until a verified platform backend exists.
        g_core->setGpuTimerRing(&g_gpuTimer);
        // Process memory is read from the OS; it is never labelled game heap
        // memory and never filled in with a fabricated value.
        g_core->setMemorySource(&g_memorySource);
        // Thermal condition is a device measurement: the source reports
        // unsupported rather than a guessed state when the platform has no API.
        g_core->setThermalSource(&g_thermalSource);
        // Descriptive game version for benchmark environment metadata only.
        // Loader::getGameVersion() is a member of the loader singleton in
        // Geode 5.11.1 and returns a plain string.
        if (auto* loader = Loader::get()) {
            g_core->setGameVersion(loader->getGameVersion());
        }

        if (!g_core->initialize()) {
            log::error("{} mod: engine failed to initialize", kUiLog);
            g_core.reset();
            // The interface is now unreachable, so say so loudly rather than
            // disappearing silently.
            log::error("{} mod: engine not ready - HUD and dashboard are unavailable", kUiLog);
            return;
        }

        // The GL diagnostic report is written next to the mod's other exports,
        // so a player can copy one file out of the save folder.
        g_core->setGlDiagnosticExportDirectory(
            (geode::Mod::get()->getSaveDir() / "gl-diagnostics").string());

        // The HUD starts visible on a fresh install (kHudVisibleOnFreshInstall);
        // a saved value always wins, so player choices are never reset.
        log::info("{} mod: engine ready; initial UI state hud={} anchor={} graph={} level={} engine={} rate={}Hz",
                  kUiLog, ui::current().hudVisible, static_cast<int>(ui::current().hudAnchor),
                  ui::current().showGraph, ui::current().showLevelDetails,
                  ui::current().showEngineStatus, ui::current().refreshHz);
        log::info("{} mod: operating mode={} ({}); analysis={} rescan={} automation-permitted={}",
                  kUiLog, operatingModeName(g_core->getOperatingMode()),
                  operatingModeDescription(g_core->getOperatingMode()),
                  g_core->levelAnalysisEnabled() ? "on" : "off",
                  g_core->modePolicy().positionRescan ? "on" : "off",
                  g_core->automationPermitted() ? "yes" : "no");
        log::info("{} mod: particle budget consent={} cap={} supported={}",
                  kUiLog, ui::current().particleBudgetEnabled,
                  ui::current().particleBudgetCap,
                  g_core->particleBudgetSupported());
        // v0.7.8: state the renderer's real position once at load. It is a
        // SUBSYSTEM in this build: no Geometry Dash sprite is collected into a
        // descriptor and no frame is submitted, so the owner is VANILLA. The
        // log says exactly that instead of implying a GPU renderer is running.
        log::info("{} mod: renderer consent gpu={} cpu={}; owner={}; context={}; scene-binding=DISABLED",
                  kUiLog, g_core->getConfig().enableGpuObjectRenderer ? "on" : "off",
                  g_core->getConfig().enableCpuObjectRenderer ? "on" : "off",
                  fleetapex::renderer::ownershipId(g_core->renderer().ownership()),
                  g_core->renderer().capabilityProbed() ? "PROBED" : "NOT PROBED");
        log::info("{} mod: GL diagnostic log directory={}", kUiLog,
                  g_core->glDiagnosticExportDirectory());
        // v0.7.8 phases 2-6: state the backend and the gates ONCE at load. The
        // capability probe runs automatically on the first render thread frame;
        // these flags decide what may happen after it answers.
        log::info("{} renderer: backend={} batch-observation={} shadow={} "
                  "first-batch-replacement={}",
                  kUiLog, g_core->rendererBackendLine(),
                  g_core->cocosBatchCaptureEnabled() ? "on" : "off",
                  g_core->getConfig().enableShadowRendering ? "on" : "off",
                  g_core->firstBatchReplacementEnabled() ? "on" : "off");
        log::info("{} mod: engine initialized successfully", kUiLog);
        log::info("{} mod: thermal source supported={}", kUiLog,
                  g_thermalSource.supported());

    #if defined(ANDROID)
        log::info("Running on Android platform");
    #elif defined(FLEET_APEX_IOS)
        log::info("Running on iOS platform");
    #elif defined(_WIN32)
        log::info("Running on Windows platform");
    #elif defined(__linux__)
        log::info("Running on Linux platform");
    #elif defined(__APPLE__)
        log::info("Running on macOS platform");
    #endif

    } catch (const std::exception& e) {
        log::error("{} mod: exception during load: {}", kUiLog, e.what());
        log::error("{} mod: load aborted - UI will not be created", kUiLog);
    }
}

// Geode v5.11.1 has NO $on_mod(Unload) - cleanup via RAII pattern for cleanup
// g_core unique_ptr destructor handles cleanup automatically when unloaded.

// Frame timing hooks - using Geode's $modify hooking system
// Hook: CCDirector::drawScene() - called every frame by Cocos2d-x

// Frame-timing state (static, lives for mod lifetime)
namespace {
    bool s_frameHookRegistered = false;
    long long s_lastLogMs = 0;
}

// Hook CCDirector::drawScene() to observe one frame per call.
//
// MEASUREMENT POINT: the entry of CCDirector::drawScene(), the per-frame
// Cocos2d-x callback. The interval derived here is the elapsed time between two
// consecutive frame observations. It is NOT the duration of this hook, and NOT
// GPU execution time.
//
// The Profiler owns the only frame-interval producer (onFrameObserved): this
// hook keeps no timestamp state of its own, so there is exactly one recorder.
//
// The UI is deliberately NOT updated here: the HUD schedules its own update and
// the dashboard schedules its own, so display work is independent of this hook.
class $modify(APEXDirector, CCDirector) {
    void drawScene() {
        // A new frame: the per-frame processing budgets start fresh.
        g_renderBudget.beginFrame();
        // Detect a GL context replacement or loss before any captured batch
        // resource is used. One EGL query per frame, no GL call, no allocation.
        if (g_core && g_core->isReady()) {
            try {
                g_core->pollGlContextChange();
            } catch (...) {
                log::warn("FLEET APEX: GL context check failed; continuing on vanilla");
            }
        }
        // v0.7.8: one record buffer per frame. A no-op unless batch observation
        // is enabled, so the default installation pays one branch.
        if (g_core && g_core->isReady()) g_core->beginBatchFrame();

        // Observe the frame before doing any other work, so the interval is not
        // inflated by this hook's own bookkeeping.
        if (g_core && g_core->isReady() && g_core->getConfig().enableProfiling) {
            try {
                // FleetCore owns the frame-observation entry point: it attributes
                // the interval to the active level session and drives passive
                // analysis. Frames outside an active session are ignored there.
                g_core->onFrameObserved();
                // Benchmark sample. It is a copy of the frame interval the
                // profiler just measured, kept only when a renderer benchmark
                // capture is enabled.
                g_core->recordRendererFrame(
                    g_core->getProfiler().getSnapshot().current.frameTimeMs);
            } catch (...) {
                // A measurement failure must never break the game loop.
                log::warn("FLEET APEX: frame observation failed; continuing");
            }

            // Rate-limited diagnostic logging (at most once per second)
            if (g_core->getConfig().enableDebugLogging) {
                auto nowMs = std::chrono::duration_cast<std::chrono::milliseconds>(
                    std::chrono::steady_clock::now().time_since_epoch()).count();
                if (s_lastLogMs == 0 || nowMs - s_lastLogMs >= 1000) {
                    s_lastLogMs = nowMs;
                    auto& snap = g_core->getProfiler().getSnapshot();
                    log::info("FLEET APEX: FPS={:.1f} frame={:.2f}ms samples={} valid={}",
                        snap.current.fps, snap.current.frameTimeMs, snap.frameSamples, snap.hasValidData);
                }
            }
        }

        // One asynchronous GPU query bracket per frame. It never blocks: a
        // pending or disjoint query is simply not committed.
        if (g_core && g_core->isReady() && g_gpuTimer.available()) {
            g_gpuTimer.beginFrame();
        }

        // Invoke original method exactly once per intercepted call
        // This preserves original behavior and prevents infinite recursion
        CCDirector::drawScene();

        if (g_core && g_core->isReady() && g_gpuTimer.available()) {
            g_gpuTimer.endFrame();
        }

        // Close the frame's batch records. This only counts what the hooks
        // already recorded; it never draws, allocates or waits.
        if (g_core && g_core->isReady()) g_core->endBatchFrame();

        // v0.7.8 device diagnostic. This hook runs on the Cocos2d render
        // thread, immediately after the game finished its own drawing, so the
        // game's GL context is current HERE and nowhere the UI can reach.
        // A pending request is executed once and logged; normal play pays one
        // bool check per frame and never runs the probe.
        if (g_core && g_core->isReady() && g_core->glDiagnosticPending()) {
            try {
                if (g_core->serviceGlDiagnosticProbe()) {
                    const auto& outcome = g_core->glDiagnostics().outcome();
                    const auto& report = outcome.report;
                    log::info("{} gl-probe: {} - version='{}' renderer='{}'", kUiLog,
                              fleetapex::renderer::glProbeStateId(outcome.state),
                              report.strings.version, report.strings.renderer);
                    log::info("{} gl-probe: compute={} tier={} failure='{}'", kUiLog,
                              report.capability.computeUsable() ? "USABLE" : "UNAVAILABLE",
                              fleetapex::renderer::tierId(report.capability.tier()),
                              outcome.failureReason);
                    log::info("{} renderer: backend={} shadow-selftest={}", kUiLog,
                              g_core->rendererBackendLine(),
                              g_core->shadowVerified()
                                  ? std::string("VERIFIED")
                                  : (g_core->shadowSelfTestReason().empty()
                                         ? std::string("NOT RUN")
                                         : g_core->shadowSelfTestReason()));
                    log::info("{} gl-probe: dispatch={} programs={} log={}", kUiLog,
                              report.dispatch.passed ? "PASSED"
                                                     : (report.dispatch.attempted ? "FAILED"
                                                                                  : "SKIPPED"),
                              report.shaders.size(),
                              outcome.savedPath.empty() ? std::string("not saved")
                                                        : outcome.savedPath);
                }
            } catch (...) {
                log::warn("FLEET APEX: GL diagnostic failed; continuing on vanilla");
            }
        }
    }
};

// ---------------------------------------------------------------------------
// CPU Liberation: safe sprite draw fast-path (v0.5)
// ---------------------------------------------------------------------------
// MEASUREMENT POINT: CCDirector::drawScene() above.
// OPTIMISATION POINT: CCSprite::draw(). A sprite whose draw provably cannot
// produce a pixel is not drawn: its drawable is empty, one of its axes is
// scaled to zero, or its output is fully transparent.
//
// THIS IS DELIBERATELY NARROW.
//   - Only sprites that reach CCSprite::draw are affected. Level objects
//     drawn by a CCSpriteBatchNode are drawn by the batch node, not by this
//     hook,
//     so the batched level-object path is untouched and not claimed as
//     optimised.
//   - visit() is never intercepted, so children still visit, update and
//     render exactly as before.
//   - Object state is never written: the hook only decides whether to call the
//     original draw.
//   - Every uncertain case (NaN/infinity, an unreadable state) fails open and
//     calls the original draw.
//   - A strict per-frame budget bounds the work: past it, the hook falls back
//     to the stock path for the rest of that frame.
//   - The EFFECTIVE state wins: the hook consults the confirmed applied state
//     of the CpuSpriteFastPath capability. A manual setting, an automatic
//     apply and a rollback therefore all take effect here, and a switch that
//     was never confirmed applied leaves the stock path in charge.
class $modify(APEXSprite, cocos2d::CCSprite) {
    void draw() {
        // Disabled-state cost, v0.7.7 phase 3: two cheap predicates run before
        // anything else, both of which the compiler can keep in registers.
        //  1. `spriteFastPathActive()` is a confirmed executor flag read, so a
        //     player who never enabled the feature pays one predictable branch
        //     and never reaches the layer query or the budget.
        //  2. The actuation layer's applied state is still the authoritative
        //     gate: a pre-gate that could diverge would run the action when the
        //     layer says it is off.
        if (!g_core || !g_core->isReady() || !g_core->spriteFastPathActive()) {
            cocos2d::CCSprite::draw();
            return;
        }
        if (!g_core->optimization().isApplied(
                fleetapex::OptimizationFeature::CpuSpriteFastPath)) {
            cocos2d::CCSprite::draw();
            return;
        }

        // Budget first, so a pathological frame cannot turn this into a stall.
        if (!g_renderBudget.tryAcquire()) {
            cocos2d::CCSprite::draw();
            return;
        }
        ++g_renderStats.spritesExamined;

        const cocos2d::CCSize size = getContentSize();
        fleetapex::SpriteDrawState state;
        state.width = size.width;
        state.height = size.height;
        state.scaleX = getScaleX();
        state.scaleY = getScaleY();
        // Displayed (cascaded) opacity, not the node's own opacity: a sprite
        // whose parent has faded to zero renders nothing, and CCNodeRGBA keeps
        // this value current during visit(). Using the own-opacity value left
        // those sprites on the stock draw path.
        const GLubyte displayedOpacity = getDisplayedOpacity();
        state.opacity = static_cast<float>(displayedOpacity) / 255.f;

        if (fleetapex::spriteDrawCanSkip(state)) {
            ++g_renderStats.spritesSkipped;
            g_renderBudget.recordSkipped();
            return;   // no pixels can be produced; nothing else is changed
        }

        cocos2d::CCSprite::draw();
    }
};

// ---------------------------------------------------------------------------
// CPU particle allocation budget (v0.7)
// ---------------------------------------------------------------------------
// MEASUREMENT POINT: CCParticleSystemQuad::initWithTotalParticles, the
// virtual entry that runs before allocMemory(). The requested count is
// clamped here, so the engine never allocates a larger buffer than it uses.
//
// This hook exists only on platforms where the binding exposes a real,
// non-inlined address (macOS and iOS in Geode 5.11.1). On Android and
// Windows the binding is inlined, so there is no safe interception point and
// the capability reports unavailable there instead of guessing.
//
// Safety:
//   - OFF by default; the hook only acts when the confirmed applied state is
//     on, so a manual setting, an apply and a rollback all take effect here.
//   - Never raises the request; applyParticleBudget returns min(request, cap)
//     and fails open on a zero cap.
//   - Simulation is untouched: only the allocated count changes.
//   - Only newly created systems are affected.
//   - No per-frame work: this runs at creation time only.
#if defined(__APPLE__)
class $modify(APEXParticleSystemQuad, cocos2d::CCParticleSystemQuad) {
    bool initWithTotalParticles(unsigned int numberOfParticles, bool doNotCreateArray) {
        unsigned int effective = numberOfParticles;
        if (g_core && g_core->isReady() &&
            g_core->optimization().isApplied(
                fleetapex::OptimizationFeature::CpuParticleBudget)) {
            try {
                auto& liberation = g_core->getAdaptiveEngine().cpuLiberation();
                const auto requested = numberOfParticles;
                effective = static_cast<unsigned int>(
                    fleetapex::applyParticleBudget(requested, liberation.particleBudget()));
                if (effective != requested) {
                    // Counted once per clamped system creation, never per frame.
                    g_core->recordParticleBudget(requested, effective);
                }
            } catch (...) {
                // Fail open: never break particle creation.
                effective = numberOfParticles;
            }
        }
        return cocos2d::CCParticleSystemQuad::initWithTotalParticles(
            effective, doNotCreateArray);
    }
};
#endif

// ---------------------------------------------------------------------------
// CPU callback measurement (Stage 4B)
// ---------------------------------------------------------------------------
// MEASUREMENT POINT: GJBaseGameLayer::update(float), the per-frame gameplay
// callback. PlayLayer does not declare update(float) in the GD 2.2081 bindings;
// the gameplay update is inherited from GJBaseGameLayer, so that is the function
// hooked here. This brackets the gameplay callback only - it is NOT the frame
// interval (that stays CCDirector::drawScene) and NOT total frame time.
//
// The bracket is owned by FleetCore (beginCallbackMeasurement /
// endCallbackMeasurement): it starts at most one measurement at a time and ends
// exactly the one it started, so a nested entry or a duplicated end cannot
// double-count. The local RAII guard only guarantees that a started measurement
// is always ended, even if the game's own update throws.
//
// REPORTED AS: "callback duration". Never as total CPU usage.

namespace {
/// Objects whose positions are re-read per gameplay frame. A full sweep of a
/// large level is therefore spread over several frames instead of costing a scan
/// on every frame.
///
/// Beta 1 re-read up to 192 objects on EVERY gameplay frame, which on a large
/// level was unbounded derived-analysis work on the render thread. The live
/// slice and cadence come from the actuation layer, so the diagnostics
/// workload switch really reduces them; these constants are only the fallback
/// used when no engine exists.
constexpr size_t kPositionRescanSliceFallback = 48;
constexpr int kPositionRescanCadenceFallback = 4;

size_t s_rescanCursor = 0;
int s_rescanFrame = 0;
uint64_t s_rescanGeneration = 0;
}

/// RAII bracket for one gameplay callback.
struct CallbackScope {
    bool active = false;
    CallbackScope() {
        if (g_core) active = g_core->beginCallbackMeasurement();
    }
    ~CallbackScope() {
        if (active) g_core->endCallbackMeasurement();
    }
    CallbackScope(const CallbackScope&) = delete;
    CallbackScope& operator=(const CallbackScope&) = delete;
};

// ---------------------------------------------------------------------------
// Level session lifecycle and object lifecycle
// ---------------------------------------------------------------------------
// Geode 5.11.1 / GD 2.2081 hooks used here:
//   PlayLayer::init(GJGameLevel*, bool useReplay, bool dontCreateObjects)
//       A level session begins. The level's objects already exist when the
//       original returns, so this is the one place they are all enumerated.
//   PlayLayer::addObject(GameObject*)  an object is added to the level.
//   GJBaseGameLayer::destroyObject(GameObject*)  an object is destroyed.
//   GJBaseGameLayer::update(float)  one gameplay frame (see above).
//   PlayLayer::onQuit()          the session ends and returns to the menu.
//   PlayLayer::pauseGame(bool)   gameplay pauses/resumes.
//   PlayLayer::resume()
//
// OWNERSHIP: these hooks retain NO Geometry Dash pointer. The object sweep
// happens inside PlayLayer::init while `this` is guaranteed alive, and only
// plain values (the object's own unique id, position, object type id) are handed
// to FleetCore. destroyObject reads the id before calling the original, so the
// id - never the pointer - crosses into the engine, and nothing from the game
// outlives the call. The analyzer can therefore never hold a dangling object
// reference across a level transition.
//
// IDENTITY: the stable, session-scoped key is GameObject::m_uniqueID, which GD
// assigns per object. It is used for the initial scan AND for later additions,
// so a repeated notification for the same object updates it instead of counting
// it twice. Objects reporting a non-positive id have no stable identity and are
// not tracked individually; that is a stated limitation, not a measurement.
//
// MOVEMENT: GD 2.2081 exposes no hookable per-object movement callback
// (GameObject::update is inline on Windows and positions are committed by
// direct field writes). Positions are therefore re-read from the live object
// list in bounded slices inside the gameplay callback, so a moved object's
// spatial bucket is refreshed within a fraction of a second rather than every
// frame. MOVEMENT IS SAMPLED, NOT CONTINUOUS - and this is deliberate, not a
// limitation to be papered over.
//
// The HUD is attached as a child of this layer, so it dies with the scene. The
// global handle is cleared by PerformanceHUD::onExit().
class $modify(APEXBaseGameLayer, GJBaseGameLayer) {
    void update(float dt) {
        // Constructed before the game's work, destroyed after it: the guard
        // ends the measurement even if the callback throws.
        CallbackScope scope;

        GJBaseGameLayer::update(dt);

        if (!g_core || !g_core->hasActiveSession()) return;

        const uint64_t generation = g_core->getSessionGeneration();
        if (generation != s_rescanGeneration) {
            // A new session generation on a gameplay frame. Emitted once per
            // change, never per frame: it is the ordering a level-reset report
            // needs, and it makes an unexpected restart traceable.
            s_rescanGeneration = generation;
            s_rescanCursor = 0;
            s_rescanFrame = 0;
            logLifecycle("session generation changed during gameplay");
        }

        // The position sweep is optional derived analysis, not a frame
        // measurement. Lightweight never walks the level object list, so the
        // default installation pays nothing for it. The frame interval keeps
        // being recorded on every frame by the profiler regardless.
        if (!g_core->positionRescanEnabled()) return;

        if (!this->m_objects) return;
        const unsigned int total = this->m_objects->count();
        if (total == 0) return;

        // The position sweep is derived analysis, not a frame measurement:
        // refresh it on every N-th gameplay frame in a bounded slice. Frame
        // intervals keep being recorded on every frame by the profiler.
        const int cadence = g_core
            ? g_core->optimization().diagnosticsRescanCadence()
            : kPositionRescanCadenceFallback;
        ++s_rescanFrame;
        if (cadence > 1 && s_rescanFrame < cadence) return;
        s_rescanFrame = 0;

        const size_t sliceBudget = g_core
            ? g_core->optimization().diagnosticsRescanSlice()
            : kPositionRescanSliceFallback;
        // The scan's duration is measured around the ACTUAL loop, and only
        // while a benchmark capture is running, so a normal play session pays a
        // single branch and reads no clock. The value describes this sweep, not
        // the frame interval.
        const bool measureScan = g_core->benchmarkCaptureActive();
        const auto scanStarted = measureScan ? std::chrono::steady_clock::now()
                                             : std::chrono::steady_clock::time_point();
        size_t processed = 0;
        for (size_t i = 0; i < sliceBudget && s_rescanCursor < total;
             ++i, ++s_rescanCursor) {
            auto* object =
                static_cast<GameObject*>(this->m_objects->objectAtIndex(s_rescanCursor));
            ++processed;
            if (!object || object->m_uniqueID <= 0) continue;
            g_core->onObjectMoved(static_cast<int32_t>(object->m_uniqueID),
                                  static_cast<int32_t>(object->m_positionX),
                                  static_cast<int32_t>(object->m_positionY));
        }
        // Reported cursor is the position the sweep reached, captured before
        // the wrap so a completed sweep is not reported as "at the start".
        const size_t reached = s_rescanCursor;
        if (s_rescanCursor >= total) s_rescanCursor = 0;
        if (measureScan) {
            const double scanMs = std::chrono::duration<double, std::milli>(
                std::chrono::steady_clock::now() - scanStarted).count();
            g_core->recordObjectScanTiming(scanMs, static_cast<uint32_t>(reached),
                                           static_cast<uint32_t>(processed));
        }
    }

    void destroyObject(GameObject* object) {
        // Read the identity while the pointer is still valid, then let the game
        // destroy the object; only the id is handed to the engine afterwards.
        const int32_t objectId = object ? object->m_uniqueID : -1;
        GJBaseGameLayer::destroyObject(object);
        if (objectId <= 0 || !g_core || !g_core->hasActiveSession()) return;
        g_core->onObjectRemoved(objectId);
    }
};

class $modify(APEXPlayLayer, PlayLayer) {
    bool init(GJGameLevel* level, bool useReplay, bool dontCreateObjects) {
        if (!PlayLayer::init(level, useReplay, dontCreateObjects)) return false;

        log::info("{} gameplay: PlayLayer::init reached (core={})", kUiLog, g_core != nullptr);
        if (!g_core) return true;

        try {
            // Engine work needs a ready engine; the interface below does not.
            if (g_core->isReady()) {
                const int32_t levelId =
                    level ? static_cast<int32_t>(level->m_levelID.value()) : 0;

                std::string levelName;
                if (level) levelName = std::string(level->m_levelName.c_str());

                g_core->onLevelLoadStarted(levelName, levelId);
                logLifecycle("level load started");

                if (g_core->getConfig().enableLevelAnalysis && this->m_objects) {
                    const unsigned int objectTotal = this->m_objects->count();
                    for (unsigned int index = 0; index < objectTotal; ++index) {
                        auto* object =
                            static_cast<GameObject*>(this->m_objects->objectAtIndex(index));
                        if (!object) continue;
                        // m_uniqueID identifies this instance inside this level,
                        // for the scan and for later additions alike. Using
                        // m_objectID (the shared object TYPE) as the key would
                        // make every object of the same type look like a
                        // duplicate. Ids <= 0 have no stable identity and are
                        // skipped rather than merged into one bucket.
                        if (object->m_uniqueID <= 0) continue;
                        g_core->onObjectAdded(static_cast<int32_t>(object->m_uniqueID),
                                              static_cast<int32_t>(object->m_positionX),
                                              static_cast<int32_t>(object->m_positionY),
                                              static_cast<int32_t>(object->m_objectID));
                    }

                    log::info("FLEET APEX: session '{}' (id={}) level objects={}",
                              levelName, levelId, objectTotal);
                }

                g_core->onLevelLoadComplete();
                logLifecycle("level load complete");
                log::info("{} renderer: level start backend={} batch-capture={}", kUiLog,
                          g_core->rendererBackendLine(),
                          g_core->cocosBatchCaptureEnabled() ? "on" : "off");
            } else {
                log::warn("{} gameplay: engine not ready; session analysis skipped for this level", kUiLog);
            }

            // Compact HUD for this level. One per PlayLayer: attachTo() refuses
            // to create a second while one is attached. The HUD reports
            // UNAVAILABLE rather than disappearing when the engine is incomplete,
            // so a player can always tell the mod is loaded and what it lacks.
            auto* hud = PerformanceHUD::attachTo(this, g_core.get());
            log::info("{} gameplay: HUD attach requested -> {} (visible={})", kUiLog,
                      hud ? "attached" : "not attached", hud != nullptr && hud->isVisible());
        } catch (...) {
            log::warn("FLEET APEX: level session setup failed; analysis skipped for this level");
        }

        return true;
    }

    /// A newly added object (spawned by a trigger or a spawner after the scan).
    /// The session must be ACTIVE: objects added while the level is still loading
    /// are part of the initial scan that follows, not of a second count.
    void addObject(GameObject* object) {
        PlayLayer::addObject(object);
        if (!object || object->m_uniqueID <= 0) return;
        if (!g_core || !g_core->hasActiveSession()) return;
        g_core->onObjectAdded(static_cast<int32_t>(object->m_uniqueID),
                               static_cast<int32_t>(object->m_positionX),
                               static_cast<int32_t>(object->m_positionY),
                               static_cast<int32_t>(object->m_objectID));
    }

    void onQuit() {
        log::info("{} gameplay: PlayLayer::onQuit (HUD detach)", kUiLog);
        PerformanceHUD::detach();
        if (g_core && g_core->isReady()) {
            logLifecycle("level exit requested");
            try {
                g_core->onLevelExit();
            } catch (...) {
                log::warn("FLEET APEX: level session teardown failed");
            }
            logLifecycle("level exit complete");
        }
        PlayLayer::onQuit();
    }

    void pauseGame(bool paused) {
        PlayLayer::pauseGame(paused);
        // The HUD follows the pause state through the engine; nothing to do here
        // besides keeping the session machine informed.
        if (!g_core || !g_core->isReady()) return;
        try {
            if (paused) {
                g_core->onGameplayPaused();
                logLifecycle("gameplay paused");
            } else {
                g_core->onGameplayResumed();
                logLifecycle("gameplay resumed");
            }
        } catch (...) {
            log::warn("FLEET APEX: pause transition handling failed");
        }
    }

    void resume() {
        PlayLayer::resume();
        if (!g_core || !g_core->isReady()) return;
        // Stage C: record whether this resume actually ended a pause. A resume
        // that was not preceded by a pause is inert (it changes no statistic),
        // and the log line says which of the two happened.
        const bool wasPaused = g_core->isPaused();
        try {
            g_core->onGameplayResumed();
        } catch (...) {
            log::warn("FLEET APEX: resume handling failed");
        }
        logLifecycle(wasPaused ? "resumed from pause" : "resume ignored (not paused)");
    }
};

// ---------------------------------------------------------------------------
// v0.7.8 Phases 2, 4 and 5: Cocos2d batch observation, shadow pass, replacement
// ---------------------------------------------------------------------------
// HOOKS USED, and the evidence for each (see docs/V0.7.8_EVIDENCE_LEDGER.md):
//   cocos2d::CCSpriteBatchNode::draw()   `virtual void draw(void);` - a real,
//       non-inline virtual in the 2.2081 cocos headers.
//   cocos2d::CCTextureAtlas::drawQuads() `void drawQuads();` - a real,
//       non-inline member, so a patched body is reached by the batch node's
//       direct call.
//   cocos2d::CCSpriteBatchNode::getTextureAtlas() is INLINE, so it is CALLED,
//       never hooked.
//
// WHY THE ATLAS AND NOT THE SPRITE: a level object drawn by a batch node never
// reaches CCSprite::draw(), so the sprite fast-path cannot see it. The atlas is
// the one place where the final, already-transformed quads are about to be
// submitted.
//
// COST WHEN DISABLED: one branch per batch draw. When enabled, one bounded copy
// of the active quads and one record. No allocation per draw beyond the
// adapter's reused buffer, no logging, no readback, no wait.
//
// OWNERSHIP: nothing here grants a custom draw. `finishCocosBatch` decides, and
// it starts every batch on VANILLA_OWNED. The original draw is called exactly
// once unless a claim was made and the custom submission succeeded.

namespace {

/// The batch node whose atlas draw is running. Set at draw() entry and restored
/// on every exit path, so an atlas draw outside a batch is never attributed to
/// one and a nested batch cannot leak its scope.
struct BatchScopeState {
    cocos2d::CCSpriteBatchNode* node = nullptr;
    uint64_t batchId = 0;
    uint64_t batchGeneration = 0;
    renderer::BatchCategory category = renderer::BatchCategory::Unknown;
    bool active = false;
};

BatchScopeState g_batchScope;

/// True when `ancestor` is `node` or one of its parents. Bounded to 64 levels so
/// a damaged parent chain cannot spin.
bool nodeHasAncestor(cocos2d::CCNode* node, cocos2d::CCNode* ancestor) {
    if (node == nullptr || ancestor == nullptr) return false;
    cocos2d::CCNode* current = node;
    for (int depth = 0; depth < 64 && current != nullptr; ++depth) {
        if (current == ancestor) return true;
        current = current->getParent();
    }
    return false;
}

/// What this node tree says the batch is. The classification rule itself is pure
/// and host-tested (`renderer::classifyBatch`); this only gathers the facts.
renderer::BatchIdentity identifyBatch(cocos2d::CCNode* node) {
    renderer::BatchIdentity identity;
    auto* play = PlayLayer::get();
    auto* editor = LevelEditorLayer::get();
    auto* hud = PerformanceHUD::get();

    identity.underPlayLayer = nodeHasAncestor(node, play);
    identity.underEditor = nodeHasAncestor(node, editor);
    identity.fleetHud = nodeHasAncestor(node, hud);

    // A pause overlay is not a descendant of the PlayLayer, so the ancestor
    // type is what identifies it. `typeinfo_cast` is Geode's runtime cast.
    cocos2d::CCNode* current = node;
    for (int depth = 0; depth < 64 && current != nullptr; ++depth) {
        if (typeinfo_cast<PauseLayer*>(current) != nullptr) {
            identity.underPauseMenu = true;
            break;
        }
        current = current->getParent();
    }

    identity.underMenu =
        !identity.underPlayLayer && !identity.underEditor && !identity.underPauseMenu;
    // CCParticleBatchNode is not a CCSpriteBatchNode, so a particle batch never
    // reaches these hooks. The flag stays false rather than guessing.
    identity.particleBatch = false;
    return identity;
}

} // namespace

/// Observation-only batch context. It records which node's atlas is about to be
/// drawn; it changes no state on the node.
class $modify(APEXBatchNode, cocos2d::CCSpriteBatchNode) {
    void draw() {
        auto* core = g_core.get();
        if (core == nullptr || !core->isReady() || !core->cocosBatchCaptureEnabled() ||
            g_batchScope.active) {
            cocos2d::CCSpriteBatchNode::draw();
            return;
        }

        const BatchScopeState previous = g_batchScope;
        g_batchScope.active = true;
        g_batchScope.node = this;
        // Node address + session generation is the batch identity: stable while
        // the node lives, and a recycled address in a new session is a new
        // batch. Nothing holds a pointer past the draw.
        g_batchScope.batchId = static_cast<uint64_t>(reinterpret_cast<uintptr_t>(this));
        g_batchScope.batchGeneration = core->getSessionGeneration();
        g_batchScope.category = renderer::classifyBatch(identifyBatch(this));

        cocos2d::CCSpriteBatchNode::draw();

        g_batchScope = previous;
    }
};

/// Captures the final atlas quads immediately before the vanilla submission, and
/// optionally runs the offscreen shadow pass immediately after it.
class $modify(APEXTextureAtlas, cocos2d::CCTextureAtlas) {
    void drawQuads() {
        auto* core = g_core.get();
        if (core == nullptr || !core->isReady() || !core->cocosBatchCaptureEnabled() ||
            !g_batchScope.active) {
            cocos2d::CCTextureAtlas::drawQuads();
            return;
        }

        renderer::CocosBatchHeader header;
        header.batchId = g_batchScope.batchId;
        header.batchGeneration = g_batchScope.batchGeneration;
        header.category = g_batchScope.category;
        // Count and capacity are read from the atlas itself, never assumed.
        header.atlasCapacity = this->getCapacity();
        header.activeQuads = this->getTotalQuads();
        header.space = renderer::GeometrySpace::BatchNodeLocal;

        if (auto* texture = this->getTexture()) {
            header.material.textureName = texture->getName();
            header.material.textureWidth = static_cast<int>(texture->getPixelsWide());
            header.material.textureHeight = static_cast<int>(texture->getPixelsHigh());
            header.material.premultiplied = texture->hasPremultipliedAlpha();
        }
        if (g_batchScope.node != nullptr) {
            const cocos2d::ccBlendFunc blend = g_batchScope.node->getBlendFunc();
            header.material.blend.srcFactor = blend.src;
            header.material.blend.dstFactor = blend.dst;
            header.material.blend.equation = 0x8006u;   // GL_FUNC_ADD
        }
        header.material.blendClass =
            renderer::classifyBlend(header.material.blend, header.material.premultiplied);
        // v0.7.8.1: second classification step. A level batch that the game draws
        // with additive blending is the level's blending batch. The split comes
        // from the GL blend the game set, not from a guessed node member.
        header.category =
            renderer::refineCategoryByBlend(header.category, header.material.blendClass);
        header.material.contextGeneration = core->glContextGeneration();

        // The matrices and the program come from the GL state the draw will use,
        // not from a node field that might disagree with it.
        if (const renderer::GlesApi* api = core->currentGlesApi()) {
            int program = 0;
            api->GetIntegerv(renderer::kGlCurrentProgram, &program);
            header.material.programName = static_cast<uint32_t>(program);
            api->GetFloatv(renderer::kGlModelViewMatrix, header.modelView);
            api->GetFloatv(renderer::kGlProjectionMatrix, header.projection);
        }
        // The 2.2081 COCOS HEADERS EXPOSE NO getNodeToWorldTransform(), so an
        // independent node-to-world matrix cannot be read. The capture says so
        // instead of inventing one; the modelview above is the transform the
        // draw actually uses.
        header.nodeToWorldValid = false;

        if (renderer::CocosQuad* destination = core->beginCocosBatch(header, nullptr)) {
            const cocos2d::ccV3F_C4B_T2F_Quad* source = this->getQuads();
            const uint32_t count = header.activeQuads;
            if (source != nullptr && count <= header.atlasCapacity &&
                count <= renderer::kMaxCocosQuadsPerBatch) {
                // The adapter's vertex struct mirrors ccV3F_C4B_T2F byte for
                // byte; this copy is the only read of the atlas memory, and it
                // happens before the game submits the draw.
                std::memcpy(destination, source,
                            static_cast<size_t>(count) * sizeof(renderer::CocosQuad));
            }
        }

        // Decide the owner BEFORE submitting anything.
        const bool claimed = core->finishCocosBatch(header);
        if (claimed && core->submitCustomBatch()) {
            // FLEET drew this batch. Vanilla is skipped exactly once, and the
            // offscreen pass is not run for a batch that was already drawn.
            return;
        }

        cocos2d::CCTextureAtlas::drawQuads();
        core->afterVanillaBatch();
    }
};

// ---------------------------------------------------------------------------
// Draggable APEX entry
// ---------------------------------------------------------------------------
namespace {

/// Above CCMenu's -128: a touch that starts on the entry reaches the entry
/// before the pause menu's own buttons, so dragging cannot also press them.
constexpr int kApexTouchPriority = -500;

/**
 * The pause-menu APEX entry: a button that can be dragged, not only tapped.
 *
 * A CCMenuItemSpriteExtra cannot do this on its own. CCMenu hands an item a
 * touch and activates it on release, with no notion of movement, so every drag
 * would also open the dashboard - and its own touch handling is invisible from
 * outside. This layer owns the touch instead:
 *
 *   - it claims a touch only when the touch begins inside the button, so the
 *     rest of the pause menu keeps working unchanged;
 *   - it moves only after the movement threshold, so a tap that wobbles still
 *     opens the dashboard;
 *   - it swallows the release after a drag, so a drag never opens the panel;
 *   - it keeps the button inside the window and clear of the pause menu's own
 *     control column, and stores the result as a fraction of the screen.
 */
class ApexEntryButton : public cocos2d::CCLayer {
public:
    static ApexEntryButton* create(ButtonSprite* sprite, cocos2d::CCObject* target,
                                   cocos2d::SEL_MenuHandler handler) {
        auto* node = new ApexEntryButton();
        if (node && node->init(sprite, target, handler)) {
            node->autorelease();
            return node;
        }
        CC_SAFE_DELETE(node);
        return nullptr;
    }

    bool init(ButtonSprite* sprite, cocos2d::CCObject* target,
              cocos2d::SEL_MenuHandler handler) {
        if (!cocos2d::CCLayer::init()) return false;
        if (!sprite) return false;

        m_sprite = sprite;
        m_target = target;
        m_handler = handler;

        // The sprite's scaled bounding box is the button: ButtonSprite's content
        // size already reflects the scale it was created with, so this is the
        // true on-screen size regardless of how it scales itself.
        const cocos2d::CCSize size = sprite->boundingBox().size;
        setContentSize(size);
        // Anchor (0, 0) with the node position at the button's lower-left corner.
        // CCLayer ignores its anchor point for positioning, so an anchor-based
        // placement would put the sprite and the hit area half a button up and
        // to the right; anchoring at zero makes both agree whether or not the
        // anchor is ignored, and keeps convertTouchToNodeSpace exact.
        setAnchorPoint({0.f, 0.f});
        sprite->setAnchorPoint({0.5f, 0.5f});
        sprite->setPosition({size.width * 0.5f, size.height * 0.5f});
        addChild(sprite, 0);
        return true;
    }

    void onEnter() override {
        cocos2d::CCLayer::onEnter();
        // Registered directly rather than through CCLayer::setTouchEnabled so
        // this node never also installs a standard delegate: exactly one touch
        // listener, at a known priority.
        if (auto* dispatcher = touchDispatcher()) {
            dispatcher->addTargetedDelegate(this, kApexTouchPriority, true);
        } else {
            log::error("{} pause: no touch dispatcher; APEX entry cannot be dragged", kUiLog);
        }
    }

    void onExit() override {
        if (auto* dispatcher = touchDispatcher()) {
            dispatcher->removeDelegate(this);
        }
        m_tracking = false;
        m_dragging = false;
        // A deferred open must not fire after the pause layer is gone: the
        // callback target (the PauseLayer) would already be destroyed.
        m_openPending = false;
        // Geometry Dash 2.2081's CCNode has no unscheduleAllCallbacks(): the
        // binding is unscheduleAllSelectors(). The previous spelling did not
        // compile, so the v0.7.4 deferred-open build never produced a
        // package on any platform. This cancels the scheduled openDeferred call
        // exactly as intended.
        unscheduleAllSelectors();
        cocos2d::CCLayer::onExit();
    }

    bool ccTouchBegan(cocos2d::CCTouch* touch, cocos2d::CCEvent* event) override {
        (void)event;
        if (!touch || !isVisible() || !m_sprite) return false;
        // Already tracking a touch: a second finger inside the button must not
        // replace the gesture. Accepting it reset the drag origin and made
        // both releases dispatch the handler, so a two-finger tap could open
        // the dashboard twice.
        if (m_tracking) return false;

        const cocos2d::CCPoint local = convertTouchToNodeSpace(touch);
        const cocos2d::CCSize size = getContentSize();
        if (!cocos2d::CCRect(0.f, 0.f, size.width, size.height).containsPoint(local)) {
            return false;   // not on the button: leave the touch to the pause menu
        }

        m_tracking = true;
        m_dragging = false;
        m_touchStart = touch->getLocation();
        m_centreStart = centre();
        return true;        // claimed, so nothing underneath reacts to it either
    }

    void ccTouchMoved(cocos2d::CCTouch* touch, cocos2d::CCEvent* event) override {
        (void)event;
        if (!m_tracking || !touch) return;

        const cocos2d::CCSize winSize = cocos2d::CCDirector::sharedDirector()->getWinSize();
        const ui::DragUpdate update = ui::updateApexDrag(
            {m_centreStart.x, m_centreStart.y}, {m_touchStart.x, m_touchStart.y},
            {touch->getLocation().x, touch->getLocation().y}, m_dragging, winSize.width,
            winSize.height, buttonSize(), ui::kApexEdgeMargin);

        if (update.dragging && !m_dragging) {
            m_dragging = true;
            log::info("{} pause: APEX entry drag started", kUiLog);
        }
        if (update.dragging) {
            setCentre({update.centre.x, update.centre.y});
        }
    }

    void ccTouchEnded(cocos2d::CCTouch* touch, cocos2d::CCEvent* event) override {
        (void)touch;
        (void)event;
        if (!m_tracking) return;
        m_tracking = false;

        if (m_dragging) {
            // Released after moving: store the drop position and do NOT open the
            // dashboard. The fractions keep it in place across restarts and
            // resolutions.
            m_dragging = false;
            const cocos2d::CCSize winSize = cocos2d::CCDirector::sharedDirector()->getWinSize();
            const cocos2d::CCPoint dropped = centre();
            ui::persistApexButtonCentre({dropped.x, dropped.y}, winSize.width, winSize.height);
            log::info("{} pause: APEX entry dropped at ({:.1f},{:.1f}) in {:.0f}x{:.0f}", kUiLog,
                      dropped.x, dropped.y, winSize.width, winSize.height);
            return;
        }

        // Opening the dashboard here would create a geode::Popup (which
        // installs its own targeted touch delegate and keypad handler) while
        // the touch dispatcher is iterating the delegate list that is
        // dispatching this very touch. The list is reallocated under the
        // iteration, so another delegate can be skipped, re-entered or left
        // holding a claim after the layer goes away. The open is deferred to
        // the next tick instead.
        if (m_target && m_handler) {
            m_openPending = true;
            scheduleOnce(schedule_selector(ApexEntryButton::openDeferred), 0.f);
        }
    }

    /// Opens the dashboard outside the touch dispatch, on the next update tick.
    void openDeferred(float dt) {
        (void)dt;
        if (!m_openPending) return;
        m_openPending = false;
        if (m_target && m_handler) {
            (m_target->*m_handler)(nullptr);
        }
    }

    void ccTouchCancelled(cocos2d::CCTouch* touch, cocos2d::CCEvent* event) override {
        (void)touch;
        (void)event;
        // The system took the touch away; like a drag, it must not activate.
        m_tracking = false;
        m_dragging = false;
    }

    /// Place the entry from the saved fraction of the screen, or from the
    /// shipped top-right default on a fresh install.
    void applyStoredPosition(float winWidth, float winHeight) {
        const ui::Point placed = ui::loadApexButtonCentre(winWidth, winHeight, buttonSize());
        setCentre({placed.x, placed.y});
    }

    /// Centre of the button in the parent's coordinates. The node itself is
    /// positioned by its lower-left corner (anchor 0), so every placement rule
    /// works on the centre and this is the only conversion.
    /// Not const: cocos2d-x 2.2 declares CCNode::getPosition() as a
    /// non-const member (`virtual const CCPoint& getPosition()`).
    cocos2d::CCPoint centre() {
        const cocos2d::CCSize size = getContentSize();
        const cocos2d::CCPoint& position = getPosition();
        return {position.x + size.width * 0.5f, position.y + size.height * 0.5f};
    }

    void setCentre(const cocos2d::CCPoint& centrePoint) {
        const cocos2d::CCSize size = getContentSize();
        setPosition({centrePoint.x - size.width * 0.5f, centrePoint.y - size.height * 0.5f});
    }

private:
    static cocos2d::CCTouchDispatcher* touchDispatcher() {
        auto* director = cocos2d::CCDirector::sharedDirector();
        return director ? director->getTouchDispatcher() : nullptr;
    }

    ui::Size buttonSize() const {
        const cocos2d::CCSize size = getContentSize();
        return {size.width, size.height};
    }

    ButtonSprite* m_sprite = nullptr;
    cocos2d::CCObject* m_target = nullptr;
    cocos2d::SEL_MenuHandler m_handler = nullptr;
    cocos2d::CCPoint m_touchStart{};
    cocos2d::CCPoint m_centreStart{};
    bool m_tracking = false;
    bool m_dragging = false;
    /// A tap asked for the dashboard; the open runs on the next tick.
    bool m_openPending = false;
};

} // namespace

// ---------------------------------------------------------------------------
// Pause menu entry point
// ---------------------------------------------------------------------------
// The APEX entry is attached from PauseLayer::customSetup(), the documented
// post-setup hook, and from nothing else.
//
// STAGE 4A CRASH - 2026-12-01 03:54:18, Android 13 arm64-v8a
// ---------------------------------------------------------
// The previous revision also hooked PauseLayer::setupProgressBars() as a second
// entry point. That hook crashed the game every time the pause menu was created:
//
//   SIGILL at libcocos2dcpp.so + 0x6c6bd4  =  PauseLayer::create(bool) + 0x4
//   bytes around pc: 00 02 1F D6 | 78 76 64 5F | [74 00 00 00] | F3 53 01 A9
//
// `00 02 1F D6` decodes as `br x16`, the last instruction of the inline-hook
// stub that was installed for setupProgressBars(). In that stub the 8 bytes
// after `br x16` are its target pointer - and in the Android arm64 image those
// 8 bytes are the first 8 bytes of PauseLayer::create: setupProgressBars() is a
// tail-call thunk there, 8 bytes long, sitting directly in front of create().
// Patching 16 bytes at its entry therefore overwrote create()'s prologue with
// the stub's pointer. Every later pause called the damaged create(), executed
// the pointer's bytes, and died on the illegal instruction at create + 0x4
// (`74 00 00 00`), which is why the crash reported no faulty mod: the game's own
// function had been altered.
//
// This is a hook-length hazard, not a Cocos2d ownership problem - it requires a
// function shorter than the patch, which is why it appeared on arm64 only and
// only once that second hook was added. customSetup() has a full-size body and
// was already hooked in the revision that opened the pause menu without
// crashing, so it is the single entry point.
//
// PauseLayer::init() deliberately is NOT hooked: Geode's bindings define it as an
// inline function on Windows, and Geode refuses to hook inline functions with a
// static_assert, which broke the Windows build.
//
// A node tag guards against duplicate menus if customSetup() is ever called
// twice for the same layer.
class $modify(APEXPauseLayer, PauseLayer) {
    static constexpr int kApexMenuTag = 987641;

    void customSetup() {
        PauseLayer::customSetup();
        ensureApexEntry("customSetup");
    }

    /// Create the APEX menu if this pause layer does not already have one.
    /// Idempotent: the tag makes a second call a no-op.
    void ensureApexEntry(const char* stage) {
        if (this->getChildByTag(kApexMenuTag)) {
            log::info("{} pause {}: APEX entry already attached", kUiLog, stage);
            return;
        }

        auto* director = CCDirector::sharedDirector();
        if (!director) {
            log::error("{} pause {}: no director; APEX entry not created", kUiLog, stage);
            return;
        }

        const auto winSize = director->getWinSize();
        if (winSize.width <= 0.f || winSize.height <= 0.f) {
            log::error("{} pause {}: unusable win size {:.1f}x{:.1f}", kUiLog, stage,
                       winSize.width, winSize.height);
            return;
        }

        auto* sprite = ButtonSprite::create("APEX", "bigFont.fnt", "GJ_button_01.png", 0.6f);
        if (!sprite) {
            log::error("{} pause {}: ButtonSprite::create returned null", kUiLog, stage);
            return;
        }

        // A draggable entry, not a CCMenu item: the menu would activate the item
        // on release whatever the finger did, so a drag would also open the
        // dashboard. The entry claims its own touch instead (see
        // ApexEntryButton) and activates the same handler on a genuine tap.
        auto* entry = ApexEntryButton::create(sprite, this,
                                              menu_selector(APEXPauseLayer::onOpenApex));
        if (!entry) {
            log::error("{} pause {}: APEX entry could not be created", kUiLog, stage);
            return;
        }
        entry->setTag(kApexMenuTag);
        // Top-right on a fresh install; the player's saved position afterwards.
        // Both are re-derived for this window size, so a different resolution or
        // aspect ratio cannot leave the button off-screen.
        entry->applyStoredPosition(winSize.width, winSize.height);
        this->addChild(entry, 1000);

        const cocos2d::CCPoint centre = entry->centre();
        const cocos2d::CCSize buttonSize = entry->getContentSize();
        log::info("{} pause {}: APEX entry attached at ({:.1f},{:.1f}) on layer {:.1f}x{:.1f}; "
                  "button {:.1f}x{:.1f}, draggable",
                  kUiLog, stage, centre.x, centre.y,
                  this->getContentSize().width, this->getContentSize().height,
                  buttonSize.width, buttonSize.height);
    }

    void onOpenApex(CCObject* sender) {
        (void)sender;
        log::info("{} pause: APEX entry activated (core={} ready={})", kUiLog,
                  g_core != nullptr, coreReady());
        if (!g_core) {
            log::error("{} pause: no engine instance; dashboard cannot be created", kUiLog);
            return;
        }
        if (PerformanceDashboard::isOpen()) {
            log::info("{} dashboard: already open", kUiLog);
            return;
        }
        auto* dashboard = PerformanceDashboard::create(g_core.get());
        log::info("{} dashboard: create returned {}", kUiLog, dashboard != nullptr ? "a panel" : "null");
    }
};

// FrameHooks registration helper - kept for compatibility with existing code
class FrameHooks {
public:
    FrameHooks() {
        m_frameCallbackRegistered = false;
    }

    void registerFrameCallback() {
        if (m_frameCallbackRegistered) return;
        s_frameHookRegistered = true;
        m_frameCallbackRegistered = true;
    }

    void unregisterFrameCallback() {
        m_frameCallbackRegistered = false;
        s_frameHookRegistered = false;
    }

private:
    bool m_frameCallbackRegistered = false;
};
