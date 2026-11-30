/**
 * FLEET APEX v0.4 - FleetCore Header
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

#include <cstdint>
#include <functional>
#include <memory>
#include <string>

namespace fleetapex {

class FleetCore {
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

        // Analysis
        bool enableLevelAnalysis = true;

        // Adaptive optimization (ACTUATION gate - never gates passive analysis)
        bool enableAutoOptimization = true;

        // Performance mode (diagnostic-only for first release)
        AdaptiveEngine::PerformanceMode defaultMode = AdaptiveEngine::PerformanceMode::SAFE;

        // Debug/Developer settings
        bool enableDebugLogging = false;
        bool enablePerformanceHUD = false;
        bool enablePerformanceMap = false;
        bool enableLevelReport = false;

        // Engine control (v0.2) - not implemented in this stage
        bool enableCPULiberation = false;
        bool enableGPUAssist = false;
    };

private:
    InitStatus m_status = InitStatus::NOT_INITIALIZED;
    Platform m_platform = Platform::UNKNOWN;

    std::unique_ptr<Profiler> m_profiler;
    std::unique_ptr<LevelAnalyzer> m_analyzer;
    std::unique_ptr<AdaptiveEngine> m_adaptiveEngine;

    Config m_config;
    std::string m_version = "0.2.0";

    // --- Session lifecycle state ---
    SessionState m_sessionState = SessionState::NONE;
    uint64_t m_sessionGeneration = 0;
    int32_t m_sessionLevelId = 0;
    std::string m_sessionLevelName;
    bool m_paused = false;
    bool m_objectCountPublished = false;

    // Lifecycle callbacks
    std::function<void()> m_onInitComplete;
    std::function<void(const std::string&)> m_onError;

    // Internal helpers
    bool initializeProfiler();
    bool initializeAnalyzer();
    bool initializeAdaptiveEngine();
    void updatePlatform();
    void endSessionInternal();

public:
    FleetCore();
    ~FleetCore();

    // Core lifecycle
    bool initialize();
    void shutdown();
    InitStatus getStatus() const { return m_status; }

    // Configuration
    void setConfig(const Config& config);
    const Config& getConfig() const { return m_config; }
    Config& getConfig() { return m_config; }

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

    void onFrameStart();
    void onFrameEnd();
    void onObjectMoved(int32_t objectId, int32_t newX, int32_t newY);

    // Update loop (manual analysis tick; passive analysis only)
    void update();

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
