/**
 * FLEET APEX v0.4 - Geode Mod Entry Point
 *
 * Runtime instrumentation, passive analysis and the user-facing interface.
 *
 * CPU Liberation, GPU Assist and Active Auto Optimization remain UNIMPLEMENTED
 * and disabled; this stage only adds presentation. Nothing in the UI path can
 * apply an optimisation.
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
#include <Geode/modify/PauseLayer.hpp>
#include <Geode/modify/PlayLayer.hpp>
#include <Geode/binding/GameObject.hpp>
#include <chrono>
#include <string>

#include "FleetCore.h"
#include "PerformanceHUD.h"
#include "UI/GeodePreferences.h"
#include "UI/PerformanceDashboard.h"

using namespace geode::prelude;
using namespace cocos2d;
using namespace fleetapex;

// Global state
static std::unique_ptr<FleetCore> g_core = nullptr;

namespace {

/// Stage 4A diagnostic prefix. One grep finds the whole UI chain in the log.
constexpr const char* kUiLog = "[APEX-UI]";

/// The HUD is the primary interface, so a fresh install must show it. A saved
/// preference (fleet-apex.hud.visible) still takes precedence once it exists.
constexpr bool kHudVisibleOnFreshInstall = true;

bool coreReady() {
    return g_core != nullptr && g_core->isReady();
}

} // namespace

// Mod lifecycle handlers using Geode's documented pattern
// Geode v5.11.1 defines: $on_mod(Loaded) - called when mod is loaded
// Geode v5.11.1 has NO $on_mod(Unload) - use RAII pattern for cleanup
$on_mod(Loaded) {
    log::info("{} mod: Loaded event entered", kUiLog);

    try {
        // Initialize core with v0.4 diagnostic defaults. All optimisations
        // remain disabled: they are not implemented in this stage.
        auto config = FleetCore::Config();
        config.enableProfiling = true;
        config.enableLevelAnalysis = true;
        config.enableAutoOptimization = false;  // DISABLED by default for v0.4

        // v0.4 diagnostic mode: SAFE mode, all optimizations OFF
        config.defaultMode = AdaptiveEngine::PerformanceMode::SAFE;
        config.enableCPULiberation = false;   // DISABLED by default
        config.enableGPUAssist = false;       // DISABLED by default
        config.enableDebugLogging = false;    // Diagnostic output only when needed

        g_core = std::make_unique<FleetCore>();
        g_core->setConfig(config);

        if (!g_core->initialize()) {
            log::error("FLEET APEX v0.4 failed to initialize");
            g_core.reset();
            // The interface is now unreachable, so say so loudly rather than
            // disappearing silently.
            log::error("{} mod: engine not ready - HUD and dashboard are unavailable", kUiLog);
            return;
        }

        // Presentation preferences are stored separately from engine config.
        // The HUD starts visible on a fresh install (kHudVisibleOnFreshInstall);
        // a saved value always wins, so player choices are never reset.
        ui::loadPreferencesFromMod(kHudVisibleOnFreshInstall);

        log::info("{} mod: engine ready; initial UI state hud={} anchor={} graph={} level={} engine={} rate={}Hz",
                  kUiLog, ui::current().hudVisible, static_cast<int>(ui::current().hudAnchor),
                  ui::current().showGraph, ui::current().showLevelDetails,
                  ui::current().showEngineStatus, ui::current().refreshHz);
        log::info("FLEET APEX v0.4 initialized successfully (diagnostic mode)");

    #if defined(ANDROID)
        log::info("Running on Android platform");
    #elif defined(_WIN32)
        log::info("Running on Windows platform");
    #elif defined(__linux__)
        log::info("Running on Linux platform");
    #elif defined(__APPLE__)
        log::info("Running on macOS platform");
    #endif

    } catch (const std::exception& e) {
        log::error("FLEET APEX v0.4 exception during load: {}", e.what());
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
        // Observe the frame before doing any other work, so the interval is not
        // inflated by this hook's own bookkeeping.
        if (g_core && g_core->isReady() && g_core->getConfig().enableProfiling) {
            try {
                // FleetCore owns the frame-observation entry point: it attributes
                // the interval to the active level session and drives passive
                // analysis. Frames outside an active session are ignored there.
                g_core->onFrameObserved();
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

        // Invoke original method exactly once per intercepted call
        // This preserves original behavior and prevents infinite recursion
        CCDirector::drawScene();
    }
};

// ---------------------------------------------------------------------------
// Level session lifecycle
// ---------------------------------------------------------------------------
// Geode 5.11.1 / GD 2.2081 hooks used here:
//   PlayLayer::init(GJGameLevel*, bool useReplay, bool dontCreateObjects)
//       A level session begins. The level's objects already exist when the
//       original returns, so this is the one place they are enumerated.
//   PlayLayer::onQuit()          the session ends and returns to the menu.
//   PlayLayer::pauseGame(bool)   gameplay pauses/resumes.
//   PlayLayer::resume()
//
// OWNERSHIP: this hook retains NO Geometry Dash pointer. The object sweep happens
// inside PlayLayer::init while `this` is guaranteed alive, and only plain values
// (per-instance index, position, object type id) are handed to FleetCore. Nothing
// from the game outlives the call, so the analyzer can never hold a dangling
// object reference across a level transition.
//
// The HUD is attached as a child of this layer, so it dies with the scene. The
// global handle is cleared by PerformanceHUD::onExit().
//
// SCOPE/LIMITATION: objects are enumerated once, at init. Objects created later by
// triggers or spawners are not tracked, and no reliable object-removal callback is
// used, so the analyzer never claims to know about removals. The analyzer reports
// what it was actually given.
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

                if (g_core->getConfig().enableLevelAnalysis && this->m_objects) {
                    const unsigned int objectTotal = this->m_objects->count();
                    for (unsigned int index = 0; index < objectTotal; ++index) {
                        auto* object =
                            static_cast<GameObject*>(this->m_objects->objectAtIndex(index));
                        if (!object) continue;
                        // `index` identifies this instance inside this level. Using
                        // m_objectID (the shared object TYPE) as the key would make
                        // every object of the same type look like a duplicate.
                        g_core->onObjectAdded(static_cast<int32_t>(index),
                                              static_cast<int32_t>(object->getPositionX()),
                                              static_cast<int32_t>(object->getPositionY()),
                                              static_cast<int32_t>(object->m_objectID));
                    }

                    log::info("FLEET APEX: session '{}' (id={}) level objects={}",
                              levelName, levelId, objectTotal);
                }

                g_core->onLevelLoadComplete();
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

    void onQuit() {
        log::info("{} gameplay: PlayLayer::onQuit (HUD detach)", kUiLog);
        PerformanceHUD::detach();
        if (g_core && g_core->isReady()) {
            try {
                g_core->onLevelExit();
            } catch (...) {
                log::warn("FLEET APEX: level session teardown failed");
            }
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
            } else {
                g_core->onGameplayResumed();
            }
        } catch (...) {
            log::warn("FLEET APEX: pause transition handling failed");
        }
    }

    void resume() {
        PlayLayer::resume();
        if (!g_core || !g_core->isReady()) return;
        try {
            g_core->onGameplayResumed();
        } catch (...) {
            log::warn("FLEET APEX: resume handling failed");
        }
    }
};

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

        auto* menu = CCMenu::create();
        if (!menu) {
            log::error("{} pause {}: CCMenu::create returned null", kUiLog, stage);
            return;
        }
        menu->setTag(kApexMenuTag);

        auto* sprite = ButtonSprite::create("APEX", "bigFont.fnt", "GJ_button_01.png", 0.6f);
        if (!sprite) {
            log::error("{} pause {}: ButtonSprite::create returned null", kUiLog, stage);
            return;
        }
        auto* button = CCMenuItemSpriteExtra::create(
            sprite, this, menu_selector(APEXPauseLayer::onOpenApex));
        if (!button) {
            log::error("{} pause {}: CCMenuItemSpriteExtra::create returned null", kUiLog, stage);
            return;
        }

        menu->addChild(button);

        // Top-right corner: outside the pause menu's centred button grid and
        // outside the top-centre progress bar, so it cannot be covered by the
        // game's own interface on any aspect ratio.
        const cocos2d::CCPoint origin(winSize.width - 52.f, winSize.height - 26.f);
        menu->setPosition(origin);
        this->addChild(menu, 1000);

        log::info("{} pause {}: APEX entry attached at ({:.1f},{:.1f}) on layer {:.1f}x{:.1f}; button {:.1f}x{:.1f}",
                  kUiLog, stage, origin.x, origin.y,
                  this->getContentSize().width, this->getContentSize().height,
                  button->getContentSize().width, button->getContentSize().height);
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
