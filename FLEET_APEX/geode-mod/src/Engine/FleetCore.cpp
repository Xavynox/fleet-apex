#include "FleetCore.h"
#include "Profiler.h"
#include "LevelAnalyzer.h"
#include "AdaptiveEngine.h"

#include <string>

namespace fleetapex {

FleetCore::FleetCore()
    : m_profiler(std::make_unique<Profiler>())
    , m_analyzer(std::make_unique<LevelAnalyzer>())
    , m_adaptiveEngine(std::make_unique<AdaptiveEngine>(*m_profiler, *m_analyzer)) {
}

FleetCore::~FleetCore() = default;

bool FleetCore::initialize() {
    if (m_status != InitStatus::NOT_INITIALIZED) {
        return m_status == InitStatus::READY;
    }

    m_status = InitStatus::INITIALIZING;

    // Resolve the platform so getPlatform()/getFullVersion() report correctly
    updatePlatform();

    if (!initializeProfiler()) {
        m_status = InitStatus::FAILED;
        if (m_onError) m_onError("Failed to initialize profiler");
        return false;
    }

    if (!initializeAnalyzer()) {
        m_status = InitStatus::FAILED;
        if (m_onError) m_onError("Failed to initialize analyzer");
        return false;
    }

    if (!initializeAdaptiveEngine()) {
        m_status = InitStatus::FAILED;
        if (m_onError) m_onError("Failed to initialize adaptive engine");
        return false;
    }

    m_profiler->setProfilingEnabled(m_config.enableProfiling);
    m_profiler->setHistorySize(m_config.frameHistorySize);
    m_adaptiveEngine->setPerformanceMode(m_config.defaultMode);
    m_adaptiveEngine->setTargetFrameRate(60.0);

    m_sessionState = SessionState::NONE;
    m_paused = false;

    m_status = InitStatus::READY;

    if (m_onInitComplete) {
        m_onInitComplete();
    }

    return true;
}

void FleetCore::shutdown() {
    if (m_status == InitStatus::NOT_INITIALIZED) return;

    m_status = InitStatus::NOT_INITIALIZED;
    if (m_adaptiveEngine) m_adaptiveEngine->endSession();
    m_sessionState = SessionState::NONE;
    m_paused = false;
    m_sessionLevelName.clear();
    m_sessionLevelId = 0;
    m_profiler->reset();
    m_analyzer->reset();
}

bool FleetCore::initializeProfiler() {
    if (!m_profiler) return false;
    m_profiler->setProfilingEnabled(m_config.enableProfiling);
    return true;
}

bool FleetCore::initializeAnalyzer() {
    if (!m_analyzer) return false;
    m_analyzer->clear();
    return true;
}

bool FleetCore::initializeAdaptiveEngine() {
    if (!m_adaptiveEngine) return false;
    m_adaptiveEngine->initialize();
    return true;
}

void FleetCore::updatePlatform() {
#if defined(__ANDROID__)
    m_platform = Platform::Android;
#elif defined(_WIN32)
    m_platform = Platform::DESKTOP_WINDOWS;
#elif defined(__linux__)
    m_platform = Platform::DESKTOP_LINUX;
#elif defined(__APPLE__)
    m_platform = Platform::DESKTOP_MACOS;
#else
    m_platform = Platform::UNKNOWN;
#endif
}

std::string FleetCore::getPlatformString() const {
    switch (m_platform) {
        case Platform::Android: return "Android";
        case Platform::DESKTOP_WINDOWS: return "Windows";
        case Platform::DESKTOP_LINUX: return "Linux";
        case Platform::DESKTOP_MACOS: return "macOS";
        default: return "Unknown";
    }
}

const char* FleetCore::sessionStateName(SessionState state) {
    switch (state) {
        case SessionState::NONE: return "none";
        case SessionState::LOADING: return "loading";
        case SessionState::ACTIVE: return "active";
    }
    return "none";
}

void FleetCore::setConfig(const Config& config) {
    m_config = config;
    if (m_status == InitStatus::READY) {
        m_profiler->setProfilingEnabled(config.enableProfiling);
        m_profiler->setHistorySize(config.frameHistorySize);
        m_adaptiveEngine->setPerformanceMode(config.defaultMode);
    }
}

// ---------------------------------------------------------------------------
// Session lifecycle
// ---------------------------------------------------------------------------

void FleetCore::onLevelLoadStarted(const std::string& levelName, int32_t levelId) {
    if (m_status != InitStatus::READY) return;

    // Idempotent: a repeated notification for the load already in progress must
    // not reset the session or bump the generation again.
    if (m_sessionState == SessionState::LOADING &&
        m_sessionLevelId == levelId &&
        m_sessionLevelName == levelName) {
        return;
    }

    ++m_sessionGeneration;
    m_sessionState = SessionState::LOADING;
    m_sessionLevelId = levelId;
    m_sessionLevelName = levelName;
    m_paused = false;
    m_objectCountPublished = false;

    // Structural analysis starts from an empty profile for the new level.
    m_analyzer->beginLevelScan(levelName, levelId);

    // Frame statistics and the timestamp baseline belong to the previous level.
    // resetFrameStatistics() also clears the ordered-statistics cache and its
    // freshness state and drops the baseline, so the first frame of this session
    // cannot report the load gap as an interval.
    m_profiler->resetFrameStatistics();
    m_profiler->invalidateObjectCount();
    m_profiler->invalidateVisibleObjectCount();
    m_profiler->invalidateParticleCount();

    // No analysis result may survive into the new session.
    m_adaptiveEngine->beginSession(m_sessionGeneration);
}

void FleetCore::onObjectAdded(int32_t objectId, int32_t x, int32_t y, int32_t type) {
    if (m_status != InitStatus::READY) return;
    if (!m_config.enableLevelAnalysis) return;
    if (m_sessionState == SessionState::NONE) return;  // no session to attribute to

    m_analyzer->addObject(objectId, x, y, type);
}

void FleetCore::onLevelLoadComplete() {
    if (m_status != InitStatus::READY) return;
    // Only LOADING -> ACTIVE is a valid transition; repeats are ignored.
    if (m_sessionState != SessionState::LOADING) return;

    m_analyzer->endLevelScan();
    m_sessionState = SessionState::ACTIVE;

    // Publish the object count the analyzer actually observed. This is a
    // measured count of level content, not a rendering measurement.
    if (m_config.enableLevelAnalysis && m_analyzer->hasProfile()) {
        m_profiler->setObjectCount(m_analyzer->getProfile().totalObjectCount);
        m_objectCountPublished = true;
    }
}

void FleetCore::endSessionInternal() {
    m_sessionState = SessionState::NONE;
    m_paused = false;

    // Release all session-specific structural data: no object reference and no
    // profile may outlive the level.
    m_analyzer->clear();

    m_profiler->resetFrameStatistics();
    if (m_objectCountPublished) {
        m_profiler->invalidateObjectCount();
        m_objectCountPublished = false;
    }

    m_adaptiveEngine->endSession();
}

void FleetCore::onLevelExit() {
    if (m_status != InitStatus::READY) return;
    if (m_sessionState == SessionState::NONE) return;  // idempotent
    endSessionInternal();
}

void FleetCore::onGameplayPaused() {
    if (m_status != InitStatus::READY) return;
    if (m_sessionState != SessionState::ACTIVE) return;
    if (m_paused) return;  // idempotent

    m_paused = true;
    // Discard the in-flight interval and the retained window so the pause
    // duration can never be committed as a frame interval.
    m_profiler->resetFrameStatistics();
}

void FleetCore::onGameplayResumed() {
    if (m_status != InitStatus::READY) return;
    if (!m_paused) return;  // idempotent

    m_paused = false;
    // Re-establish the baseline: the first post-resume observation must not
    // measure from a timestamp captured before the pause.
    m_profiler->resetFrameStatistics();
}

// ---------------------------------------------------------------------------
// Per-frame observation
// ---------------------------------------------------------------------------

void FleetCore::onFrameObserved() {
    if (m_status != InitStatus::READY) return;
    if (!m_config.enableProfiling) return;
    // Frames outside an active level session are deliberately not measured:
    // menu and loading frames are not part of this level's session.
    if (m_sessionState != SessionState::ACTIVE) return;
    if (m_paused) return;

    m_profiler->onFrameObserved();

    // Passive analysis runs here, independent of enableAutoOptimization (which
    // only gates the actuation layer). update() is throttled internally.
    m_adaptiveEngine->update();
}

void FleetCore::onFrameStart() {
    if (m_status != InitStatus::READY || !m_config.enableProfiling) return;
    if (m_sessionState != SessionState::ACTIVE) return;
    // Brackets an explicitly instrumented callback. Never wired around a whole
    // frame: that would report an ~100% CPU share and be meaningless.
    m_profiler->beginFrame();
}

void FleetCore::onFrameEnd() {
    if (m_status != InitStatus::READY || !m_config.enableProfiling) return;
    if (m_sessionState != SessionState::ACTIVE) return;
    m_profiler->endFrame();
}

void FleetCore::onObjectMoved(int32_t objectId, int32_t newX, int32_t newY) {
    if (m_status != InitStatus::READY) return;
    if (!m_config.enableLevelAnalysis) return;
    m_analyzer->updateObjectPosition(objectId, newX, newY);
}

void FleetCore::update() {
    if (m_status != InitStatus::READY) return;
    // Passive analysis only; no optimization is applied here or anywhere else.
    m_adaptiveEngine->update();
}

std::string FleetCore::getFullVersion() const {
    return "FLEET APEX v" + m_version + " [" + getPlatformString() + "]";
}

std::string FleetCore::getStatusString() const {
    switch (m_status) {
        case InitStatus::NOT_INITIALIZED: return "Not Initialized";
        case InitStatus::INITIALIZING: return "Initializing";
        case InitStatus::READY: return "Ready";
        case InitStatus::FAILED: return "Error";
        default: return "Unknown";
    }
}

} // namespace fleetapex
