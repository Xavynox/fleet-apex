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

// Mod lifecycle handlers using Geode's documented pattern
// Geode v5.11.1 defines: $on_mod(Loaded) - called when mod is loaded
// Geode v5.11.1 has NO $on_mod(Unload) - use RAII pattern for cleanup
$on_mod(Loaded) {
    log::info("FLEET APEX v0.4 loading...");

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
            return;
        }

        // Presentation preferences are stored separately from engine config.
        // The existing configuration default is used only when nothing has been
        // saved, so the HUD still starts hidden on a fresh install.
        ui::loadPreferencesFromMod(config.enablePerformanceHUD);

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

        if (!g_core || !g_core->isReady()) return true;

        try {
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

            // Compact HUD for this level. One per PlayLayer: attachTo() refuses
            // to create a second while one is attached.
            PerformanceHUD::attachTo(this, g_core.get());
        } catch (...) {
            log::warn("FLEET APEX: level session setup failed; analysis skipped for this level");
        }

        return true;
    }

    void onQuit() {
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
// PauseLayer::customSetup() is the Layer's own post-setup hook (virtual in GD
// 2.2081), so adding a button here cannot conflict with the layer's layout code.
//
// A tag guards against duplicate menus if customSetup() is ever called twice.
class $modify(APEXPauseLayer, PauseLayer) {
    static constexpr int kApexMenuTag = 987641;

    void customSetup() {
        PauseLayer::customSetup();

        if (!g_core || !g_core->isReady()) return;
        if (this->getChildByTag(kApexMenuTag)) return;

        auto* menu = CCMenu::create();
        if (!menu) return;
        menu->setTag(kApexMenuTag);

        auto* sprite = ButtonSprite::create("APEX", "bigFont.fnt", "GJ_button_05.png", 0.55f);
        if (!sprite) return;
        auto* button = CCMenuItemSpriteExtra::create(
            sprite, this, menu_selector(APEXPauseLayer::onOpenApex));
        if (!button) return;

        menu->addChild(button);
        // Bottom-left corner: clear of the pause menu's centred button grid, and
        // reachable on both touch and mouse layouts.
        menu->setPosition({46.f, 26.f});
        this->addChild(menu, 100);
    }

    void onOpenApex(CCObject* sender) {
        (void)sender;
        if (!g_core || !g_core->isReady()) return;
        if (PerformanceDashboard::isOpen()) return;
        PerformanceDashboard::create(g_core.get());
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
