#include "FleetCore.h"
#include "Profiler.h"
#include "LevelAnalyzer.h"
#include "AdaptiveEngine.h"
#include "CPULiberationEngine.h"
#include "GPUAssistEngine.h"
#include "ParticleBudget.h"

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
    applyOptimizationPolicy();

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
    m_callbackInFlight = false;
    m_callbackMeasurements = 0;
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
    // THIS core is the executor of the optimisation layer: the layer can only
    // record an action once this core confirms the real runtime change.
    m_adaptiveEngine->optimization().setExecutor(this);
    return true;
}

bool FleetCore::available(OptimizationFeature feature) const {
    switch (feature) {
        case OptimizationFeature::CpuSpriteFastPath:
            // The CCSprite::draw hook is compiled into the mod and fails open;
            // the switch itself is always switchable.
            return true;
        case OptimizationFeature::DiagnosticsWorkload:
            // FLEET APEX's own analysis work: always switchable.
            return true;
        case OptimizationFeature::GpuTimer:
            // Only when a real timer backend is installed and supported.
            return m_gpuTimer != nullptr && m_gpuTimer->available();
        case OptimizationFeature::CpuParticleBudget:
            // Verified on Apple platforms, where CCParticleSystemQuad::
            // initWithTotalParticles has a hookable address. The binding is
            // inlined on Android and Windows, so there is no safe interception
            // point there.
#if defined(__APPLE__)
            return true;
#else
            return false;
#endif
        case OptimizationFeature::GpuBatchFilter:
            // No verified CCSpriteBatchNode rendering path exists.
            return false;
        case OptimizationFeature::GpuParticleRenderAssist:
            // No verified particle draw path exists.
            return false;
        case OptimizationFeature::GpuCompute:
            // No verified compute-shader path exists.
            return false;
        case OptimizationFeature::Count:
            break;
    }
    return false;
}

bool FleetCore::apply(OptimizationFeature feature) {
    if (!available(feature)) return false;

    switch (feature) {
        case OptimizationFeature::CpuSpriteFastPath:
            if (m_spriteFastPathActive) return false;
            m_spriteFastPathActive = true;
            return true;
        case OptimizationFeature::DiagnosticsWorkload:
            if (m_diagnosticsWorkloadActive) return false;
            m_diagnosticsWorkloadActive = true;
            return true;
        case OptimizationFeature::GpuTimer:
            if (m_gpuTimer == nullptr || !m_gpuTimer->available()) return false;
            if (m_gpuTimer->recording()) return false;
            m_gpuTimer->setRecording(true);
            return true;
        case OptimizationFeature::CpuParticleBudget:
#if defined(__APPLE__)
            if (m_particleBudgetActive) return false;
            m_particleBudgetActive = true;
            // Keep the allocation cap in sync with the confirmed state.
            if (m_adaptiveEngine) {
                ParticleBudgetConfig budget;
                budget.enabled = true;
                budget.maxParticles = m_config.particleBudget;
                m_adaptiveEngine->cpuLiberation().setParticleBudget(budget);
            }
            return true;
#else
            return false;
#endif
        case OptimizationFeature::GpuBatchFilter:
        case OptimizationFeature::GpuParticleRenderAssist:
        case OptimizationFeature::GpuCompute:
        case OptimizationFeature::Count:
            return false;
    }
    return false;
}

bool FleetCore::rollback(OptimizationFeature feature) {
    switch (feature) {
        case OptimizationFeature::CpuSpriteFastPath:
            if (!m_spriteFastPathActive) return false;
            m_spriteFastPathActive = false;
            return true;
        case OptimizationFeature::DiagnosticsWorkload:
            if (!m_diagnosticsWorkloadActive) return false;
            m_diagnosticsWorkloadActive = false;
            return true;
        case OptimizationFeature::GpuTimer:
            if (m_gpuTimer == nullptr || !m_gpuTimer->recording()) return false;
            m_gpuTimer->setRecording(false);
            return true;
        case OptimizationFeature::CpuParticleBudget:
#if defined(__APPLE__)
            if (!m_particleBudgetActive) return false;
            m_particleBudgetActive = false;
            if (m_adaptiveEngine) {
                ParticleBudgetConfig budget;
                budget.enabled = false;
                budget.maxParticles = m_config.particleBudget;
                m_adaptiveEngine->cpuLiberation().setParticleBudget(budget);
            }
            return true;
#else
            return false;
#endif
        case OptimizationFeature::GpuBatchFilter:
        case OptimizationFeature::GpuParticleRenderAssist:
        case OptimizationFeature::GpuCompute:
        case OptimizationFeature::Count:
            return false;
    }
    return false;
}

bool FleetCore::active(OptimizationFeature feature) const {
    switch (feature) {
        case OptimizationFeature::CpuSpriteFastPath:
            return m_spriteFastPathActive;
        case OptimizationFeature::DiagnosticsWorkload:
            return m_diagnosticsWorkloadActive;
        case OptimizationFeature::GpuTimer:
            return m_gpuTimer != nullptr && m_gpuTimer->available() &&
                   m_gpuTimer->recording();
        case OptimizationFeature::CpuParticleBudget:
#if defined(__APPLE__)
            return m_particleBudgetActive;
#else
            return false;
#endif
        case OptimizationFeature::GpuBatchFilter:
        case OptimizationFeature::GpuParticleRenderAssist:
        case OptimizationFeature::GpuCompute:
        case OptimizationFeature::Count:
            return false;
    }
    return false;
}

void FleetCore::updatePlatform() {
#if defined(__ANDROID__)
    m_platform = Platform::Android;
#elif defined(FLEET_APEX_IOS)
    m_platform = Platform::IOS;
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
        case Platform::IOS: return "iOS";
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
        applyOptimizationPolicy();
    }
}

void FleetCore::applyOptimizationPolicy() {
    if (!m_adaptiveEngine) return;

    OptimizationLayer::Policy policy = m_adaptiveEngine->optimization().policy();

    // Config flags drive the policy. Nothing is applied by setting a flag:
    // every action still passes the capability check in the layer.
    policy.automationEnabled = m_config.enableAutoOptimization;
    policy.cpuSpriteFastPath = m_config.enableSpriteFastPath;
    policy.cpuParticleBudget = m_config.enableParticleBudget;
    policy.diagnosticsWorkload = m_config.enableDiagnosticsWorkload;
    policy.gpuBatchFilter = m_config.enableGpuBatchFilter;
    policy.gpuTimer = m_config.enableGpuTimer;
    policy.gpuParticleRenderAssist = m_config.enableGpuParticleRenderAssist;

    switch (m_config.defaultMode) {
        case AdaptiveEngine::PerformanceMode::SAFE:
        case AdaptiveEngine::PerformanceMode::BALANCED:
            policy.profile = PerformanceProfile::Balanced;
            break;
        case AdaptiveEngine::PerformanceMode::PERFORMANCE:
        case AdaptiveEngine::PerformanceMode::TURBO:
            policy.profile = PerformanceProfile::Performance;
            break;
        case AdaptiveEngine::PerformanceMode::CUSTOM:
            policy.profile = PerformanceProfile::Custom;
            break;
    }

    m_adaptiveEngine->optimization().setPolicy(policy);

    // Particle budget is applied before buffers are allocated by the creation
    // hook, so the configuration lives on the CPU engine.
    ParticleBudgetConfig budget;
    budget.enabled = m_config.enableParticleBudget;
    budget.maxParticles = m_config.particleBudget;
    m_adaptiveEngine->cpuLiberation().setParticleBudget(budget);

    // A manual setting is a real switch, not a wish: reconcile the confirmed
    // runtime state with it. Nothing is recorded unless the executor confirms
    // the change, so a capability that is unavailable stays off.
    struct Wanted {
        OptimizationFeature feature;
        bool want;
    };
    const Wanted wanted[] = {
        {OptimizationFeature::CpuSpriteFastPath, m_config.enableSpriteFastPath},
        {OptimizationFeature::DiagnosticsWorkload, m_config.enableDiagnosticsWorkload},
        {OptimizationFeature::GpuTimer, m_config.enableGpuTimer},
        {OptimizationFeature::CpuParticleBudget, m_config.enableParticleBudget},
    };

    OptimizationLayer& layer = m_adaptiveEngine->optimization();
    for (const Wanted& entry : wanted) {
        const bool isApplied = layer.isApplied(entry.feature);
        if (entry.want && !isApplied) {
            layer.apply(entry.feature, "enabled by the player's setting");
        } else if (!entry.want && isApplied) {
            layer.rollback(entry.feature);
        }
    }
}

OptimizationLayer& FleetCore::optimization() {
    return m_adaptiveEngine->optimization();
}

const OptimizationLayer& FleetCore::optimization() const {
    return m_adaptiveEngine->optimization();
}

Benchmark& FleetCore::benchmark() {
    return m_adaptiveEngine->benchmark();
}

MemoryProbe& FleetCore::memoryProbe() {
    return m_adaptiveEngine->memoryProbe();
}

void FleetCore::setMemorySource(MemorySource* source) {
    if (m_adaptiveEngine) m_adaptiveEngine->setMemorySource(source);
}

namespace {
/// Compile-time architecture, descriptive only.
const char* architectureName() {
#if defined(__aarch64__) || defined(_M_ARM64)
    return "arm64";
#elif defined(__arm__) || defined(_M_ARM)
    return "arm32";
#elif defined(__x86_64__) || defined(_M_X64)
    return "x86_64";
#else
    return "unknown";
#endif
}
} // namespace

bool FleetCore::beginBenchmark(const std::string& conditions) {
    if (!m_adaptiveEngine) return false;

    // The environment is descriptive metadata about where the run was taken.
    // It never contains a serial number, account or other personal data.
    Benchmark::Environment environment;
    environment.platform = getPlatformString();
    environment.architecture = architectureName();
    environment.modVersion = m_version;
    environment.gameVersion = m_gameVersion;
    environment.measurementSources =
        std::string("frame interval; cpu callback; gpu: ") +
        ((m_gpuTimer != nullptr && m_gpuTimer->available()) ? "timer" : "unavailable");

    return m_adaptiveEngine->beginBenchmark(conditions, environment);
}

void FleetCore::setThermalSource(ThermalSource* source) {
    if (m_adaptiveEngine) m_adaptiveEngine->setThermalSource(source);
}

ThermalProbe& FleetCore::thermalProbe() {
    return m_adaptiveEngine->thermalProbe();
}

const ThermalProbe& FleetCore::thermalProbe() const {
    return m_adaptiveEngine->thermalProbe();
}

ThermalSnapshot FleetCore::thermalSnapshot() const {
    return m_adaptiveEngine->thermalSnapshot();
}

void FleetCore::stopBenchmark() {
    if (m_adaptiveEngine) m_adaptiveEngine->stopBenchmark();
}

bool FleetCore::benchmarkRecording() const {
    return m_adaptiveEngine && m_adaptiveEngine->benchmarkRecording();
}

void FleetCore::setGpuTimerRing(GpuTimerRing* ring) {
    m_gpuTimer = ring;
    if (m_adaptiveEngine) m_adaptiveEngine->setGpuTimerRing(ring);
    if (m_adaptiveEngine) m_adaptiveEngine->gpuAssist().setTimerRing(ring);
}

void FleetCore::onGpuTimeSample(double ms) {
    if (!m_profiler) return;
    m_profiler->recordGpuTime(ms);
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
    // A measurement open across a level transition would describe two levels.
    // Drop it; its end becomes a no-op.
    m_callbackInFlight = false;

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
    // The session start rolled the runtime back to a clean state (an
    // optimisation must never leak into the next level). The player's manual
    // switches are re-established here, and only if the executor confirms them.
    applyOptimizationPolicy();
}

void FleetCore::onObjectAdded(int32_t objectId, int32_t x, int32_t y, int32_t type) {
    if (m_status != InitStatus::READY) return;
    if (!m_config.enableLevelAnalysis) return;
    if (m_sessionState == SessionState::NONE) return;  // no session to attribute to

    m_analyzer->addObject(objectId, x, y, type);

    // A live addition changes the level's object count. Publish the count the
    // analyzer now holds, so the number shown is the current content rather than
    // the value captured at load.
    if (m_analyzer->hasProfile()) {
        m_profiler->setObjectCount(m_analyzer->getObjectCount());
        m_objectCountPublished = true;
    }
}

void FleetCore::onObjectRemoved(int32_t objectId) {
    if (m_status != InitStatus::READY) return;
    if (!m_config.enableLevelAnalysis) return;
    if (m_sessionState == SessionState::NONE) return;  // no session to attribute to

    if (!m_analyzer->removeObject(objectId)) return;

    if (m_analyzer->hasProfile()) {
        m_profiler->setObjectCount(m_analyzer->getObjectCount());
        m_objectCountPublished = true;
    }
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
    // No callback measurement may survive the session it belongs to.
    m_callbackInFlight = false;
    m_callbackMeasurements = 0;

    // Release all session-specific structural data: no object reference and no
    // profile may outlive the level.
    m_analyzer->clear();

    m_profiler->resetFrameStatistics();
    if (m_objectCountPublished) {
        m_profiler->invalidateObjectCount();
        m_objectCountPublished = false;
    }

    m_adaptiveEngine->endSession();

    // A benchmark cannot describe a level that has ended.
    if (m_adaptiveEngine) m_adaptiveEngine->stopBenchmark();
    m_framesSinceMemoryPoll = 0;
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
    // A pause can be entered from inside the instrumented callback. Drop the open
    // measurement so its end cannot commit a duration that spans the pause.
    m_callbackInFlight = false;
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

    // A completed, validated GPU query commits a separate GPU metric. The ring
    // never blocks, and a pending or disjoint query commits nothing.
    if (m_gpuTimer) {
        double gpuMs = 0.0;
        if (m_gpuTimer->poll(gpuMs) == GpuTimerRing::Status::Sample) {
            onGpuTimeSample(gpuMs);
        }
    }

    // Process memory is polled on a bounded cadence, never every frame, and an
    // unavailable read invalidates the metric instead of keeping a stale value.
    ++m_framesSinceMemoryPoll;
    if (m_framesSinceMemoryPoll >= 60) {
        m_framesSinceMemoryPoll = 0;
        uint64_t memoryMb = 0;
        if (m_adaptiveEngine->memoryProbe().poll(memoryMb)) {
            m_profiler->setMemoryUsage(memoryMb);
        } else {
            m_profiler->invalidateMemoryUsage();
        }
    }

    // Passive analysis runs here, independent of enableAutoOptimization (which
    // only gates the actuation layer). update() is throttled internally.
    m_adaptiveEngine->update();
}

// ---------------------------------------------------------------------------
// CPU callback measurement
// ---------------------------------------------------------------------------
// Brackets an explicitly instrumented gameplay callback (the production hook is
// GJBaseGameLayer::update). It is never wired around a whole frame: that would
// report an ~100% CPU share and be meaningless.
//
// The pairing is owned here, not by the hook: begin gate-checks once and
// records that a measurement is open, end closes exactly that measurement and
// nothing else. A second begin while one is open, a duplicated end, and an end
// without a begin therefore cannot produce a nested, double-committed or
// never-started duration.

bool FleetCore::beginCallbackMeasurement() {
    if (m_status != InitStatus::READY) return false;
    if (!m_config.enableProfiling) return false;
    if (m_sessionState != SessionState::ACTIVE) return false;
    if (m_paused) return false;
    if (m_callbackInFlight) return false;   // never nested / never duplicated

    m_callbackInFlight = true;
    m_profiler->beginFrame();
    return true;
}

void FleetCore::endCallbackMeasurement() {
    if (!m_callbackInFlight) return;        // unbalanced end: nothing to commit
    m_callbackInFlight = false;
    ++m_callbackMeasurements;
    m_profiler->endFrame();
}

void FleetCore::onFrameStart() {
    // Compatibility entry point: identical to beginCallbackMeasurement().
    (void)beginCallbackMeasurement();
}

void FleetCore::onFrameEnd() {
    endCallbackMeasurement();
}

void FleetCore::onObjectMoved(int32_t objectId, int32_t newX, int32_t newY) {
    if (m_status != InitStatus::READY) return;
    if (!m_config.enableLevelAnalysis) return;
    if (m_sessionState == SessionState::NONE) return;
    m_analyzer->updateObjectPosition(objectId, newX, newY);
}

void FleetCore::update() {
    if (m_status != InitStatus::READY) return;

    // Positions are re-read from the live level object list at a bounded rate and
    // folded into the analyzer; rebuilding the spatial grid here (only when the
    // positions actually changed a bucket) keeps the distribution current without
    // a full scan per frame. O(1) when nothing moved.
    m_analyzer->refreshSpatialDistribution();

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
