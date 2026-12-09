#include "FleetCore.h"
#include "Profiler.h"
#include "LevelAnalyzer.h"
#include "AdaptiveEngine.h"
#include "CPULiberationEngine.h"
#include "GPUAssistEngine.h"
#include "ParticleBudget.h"

#include <chrono>
#include <cmath>
#include <string>

namespace fleetapex {

FleetCore::FleetCore()
    : m_profiler(std::make_unique<Profiler>())
    , m_analyzer(std::make_unique<LevelAnalyzer>())
    , m_adaptiveEngine(std::make_unique<AdaptiveEngine>(*m_profiler, *m_analyzer))
    , m_benchmarkRecorder(std::make_unique<BenchmarkRecorder>())
    , m_renderer(std::make_unique<renderer::RendererCoordinator>()) {
}

// The destructor deliberately touches no externally owned object: the timer
// ring and the memory/thermal sources must outlive this core (see their
// contracts). Static destruction order cannot guarantee that at process exit,
// so shutdown() is the ONE place that releases the runtime switches.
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
    m_policyMode = m_config.defaultMode;
    // Recompute the workload gates from the selected mode before the policy is
    // applied, so the first frame already sees the Lightweight defaults.
    m_modePolicy = modePolicyOf(m_config.operatingMode);
    applyOptimizationPolicy();
    applyRendererConfig();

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

    // Restore every runtime switch before tearing the subsystems down, so a
    // shutdown cannot leave the particle cap (or the sprite fast-path) active.
    if (m_adaptiveEngine) {
        m_adaptiveEngine->endSession();
        ParticleBudgetConfig budget;
        budget.enabled = false;
        budget.maxParticles = m_config.particleBudget;
        m_adaptiveEngine->cpuLiberation().setParticleBudget(budget);
        m_adaptiveEngine->optimization().reset();
    }
    // Release the asynchronous GPU timer's recording state and free every
    // ring slot. Otherwise the next session starts with `recording` still
    // set: apply() refuses to re-enable it (so the GpuTimer capability would
    // report "not applied" while queries keep flowing), and unpolled ready
    // slots would quietly consume the ring until no free slot remains.
    if (m_gpuTimer != nullptr) {
        m_gpuTimer->setRecording(false);
        m_gpuTimer->reset();
    }
    m_spriteFastPathActive = false;
    m_diagnosticsWorkloadActive = false;
    m_particleBudgetActive = false;

    m_status = InitStatus::NOT_INITIALIZED;
    m_sessionState = SessionState::NONE;
    m_paused = false;
    m_callbackInFlight = false;
    m_callbackMeasurements = 0;
    m_lastCallbackValid = false;
    m_lastCallbackMs = 0.0;
    clearPendingTimings();
    if (m_benchmarkRecorder) m_benchmarkRecorder->reset();
    m_runMetadata = BenchmarkMetadata();
    m_captureClockValid = false;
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
            // The CCSprite::draw hook is compiled into the mod and fails open.
            // v0.7.7 adds a second gate: the hook is a real per-draw cost with
            // no demonstrated benefit, so it may only be executed after the
            // player has explicitly selected the Experimental mode. Selecting
            // that mode still does not enable it - the flag remains consent.
            return m_modePolicy.experimentalActions;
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
            // point there, and no guessed address is ever used. Like the sprite
            // fast-path, it additionally requires the Experimental mode; the
            // capability alone is not permission to run it.
#if defined(__APPLE__)
            return m_modePolicy.experimentalActions;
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
            // The timer is a measurement capability that records by default
            // once a backend is installed. If it is already recording, the
            // executor confirms that state instead of refusing it: refusing
            // left the actuation layer reporting "not applied" while timer
            // queries were in fact flowing, so the interface contradicted
            // the runtime. active() below still has to confirm it.
            if (m_gpuTimer == nullptr || !m_gpuTimer->available()) return false;
            if (m_gpuTimer->recording()) return true;
            m_gpuTimer->setRecording(true);
            return true;
        case OptimizationFeature::CpuParticleBudget:
#if defined(__APPLE__)
            if (m_particleBudgetActive) return false;
            // The capability exists on Apple platforms, but applying it still
            // requires the player's explicit consent. A capability is not
            // permission, and a profile is not consent.
            if (!m_config.enableParticleBudget) return false;
            if (!m_adaptiveEngine) return false;
            m_particleBudgetActive = true;
            // Keep the allocation cap in sync with the confirmed state.
            {
                ParticleBudgetConfig budget;
                budget.enabled = true;
                budget.maxParticles = particleBudgetCap();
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
                budget.maxParticles = particleBudgetCap();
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

bool FleetCore::particleBudgetSupported() const {
    return available(OptimizationFeature::CpuParticleBudget);
}

std::string FleetCore::particleBudgetSupportReason() const {
#if defined(__APPLE__)
#if defined(FLEET_APEX_IOS)
    return "available on iOS arm64 (hook installed); device verification pending";
#else
    return "available on macOS (hook installed); device verification pending";
#endif
#elif defined(__ANDROID__)
    return "unavailable on Android: the particle-creation binding is inlined, "
           "so there is no safe hookable address";
#elif defined(_WIN32)
    return "unavailable on Windows: the particle-creation binding is inlined, "
           "so there is no safe hookable address";
#else
    return "unavailable on this platform: no verified particle-creation hook";
#endif
}

size_t FleetCore::particleBudgetCap() const {
    return sanitiseParticleBudgetCap(m_config.particleBudget);
}

size_t FleetCore::particleBudgetEffectiveCap() const {
    if (!m_adaptiveEngine) return particleBudgetCap();
    return sanitiseParticleBudgetCap(
        m_adaptiveEngine->cpuLiberation().particleBudget().maxParticles);
}

uint64_t FleetCore::particleBudgetClampedSystems() const {
    if (!m_adaptiveEngine) return 0;
    return m_adaptiveEngine->cpuLiberation().particleBudgetApplications();
}

uint64_t FleetCore::particleBudgetRequestedTotal() const {
    if (!m_adaptiveEngine) return 0;
    return m_adaptiveEngine->cpuLiberation().particleBudgetRequestedTotal();
}

uint64_t FleetCore::particleBudgetEffectiveTotal() const {
    if (!m_adaptiveEngine) return 0;
    return m_adaptiveEngine->cpuLiberation().particleBudgetEffectiveTotal();
}

void FleetCore::recordParticleBudget(size_t requested, size_t effective) {
    if (!m_adaptiveEngine) return;
    m_adaptiveEngine->cpuLiberation().recordParticleBudget(requested, effective);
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
    const AdaptiveEngine::PerformanceMode previousMode = m_config.defaultMode;

    m_config = config;
    // The mode travels with the configuration, so a reloaded preference is the
    // user's saved selection and never a promotion. The gates are recomputed
    // here and the explicit feature flags are left exactly as supplied: a mode
    // is a ceiling on automatic work, not a veto of a saved preference.
    m_modePolicy = modePolicyOf(m_config.operatingMode);
    // Validate the saved/configured cap on the way in. An invalid value is
    // replaced with the default; it is never applied and never removes effects.
    m_config.particleBudget = sanitiseParticleBudgetCap(config.particleBudget);

    applyRendererConfig();

    if (m_status == InitStatus::READY) {
        m_profiler->setProfilingEnabled(m_config.enableProfiling);
        m_profiler->setHistorySize(m_config.frameHistorySize);
        m_adaptiveEngine->setPerformanceMode(m_config.defaultMode);

        // A profile *selection* is a real transition. A different mode applies
        // the preset's disclosed rules once; an unchanged mode is not
        // re-applied on every unrelated preference write.
        if (previousMode != m_config.defaultMode) {
            applyProfileSelection(m_config.defaultMode);
        }
        applyOptimizationPolicy();
    } else {
        m_policyMode = m_config.defaultMode;
    }
}

bool FleetCore::setOperatingMode(OperatingMode mode) {
    const OperatingMode selected = sanitiseOperatingMode(static_cast<int>(mode));
    if (selected == m_config.operatingMode) return false;

    m_config.operatingMode = selected;
    m_modePolicy = modePolicyOf(selected);
    ++m_operatingModeChanges;

    // A mode transition is a real configuration transition: the bounded work a
    // mode owns is switched on or off here, once, rather than by re-deriving the
    // configuration on every unrelated preference write. An explicit analysis
    // flag the player set while in Diagnostic is retained if they return to
    // Lightweight only as a saved preference, never as active work.
    m_config.enableLevelAnalysis = m_modePolicy.levelAnalysis;

    // A consent granted for an experimental action does not survive leaving the
    // mode that can execute it. Clearing it is the safe direction: the executor
    // is rolled back by applyOptimizationPolicy() below, and re-entering the
    // mode requires the player to grant consent again. Automation consent is
    // treated the same way for the same reason.
    if (!m_modePolicy.experimentalActions) {
        m_config.enableSpriteFastPath = false;
        m_config.enableParticleBudget = false;
        m_config.enableGpuBatchFilter = false;
        m_config.enableGpuParticleRenderAssist = false;
    }
    if (!m_modePolicy.automation) {
        m_config.enableAutoOptimization = false;
    }

    if (m_status == InitStatus::READY) {
        applyOptimizationPolicy();
        // The analyzer's derived work follows the mode immediately: a level
        // profile collected in Diagnostic is kept (it is measured data), but no
        // new sweep or scan runs until a mode that owns it is selected again.
        clearPendingTimings();
    }
    return true;
}

void FleetCore::applyProfileSelection(AdaptiveEngine::PerformanceMode mode) {
    if (!m_adaptiveEngine) return;

    PerformanceProfile profile = PerformanceProfile::Balanced;
    switch (mode) {
        case AdaptiveEngine::PerformanceMode::SAFE:
        case AdaptiveEngine::PerformanceMode::BALANCED:
            profile = PerformanceProfile::Balanced;
            break;
        case AdaptiveEngine::PerformanceMode::PERFORMANCE:
        case AdaptiveEngine::PerformanceMode::TURBO:
            profile = PerformanceProfile::Performance;
            break;
        case AdaptiveEngine::PerformanceMode::CUSTOM:
            profile = PerformanceProfile::Custom;
            break;
    }

    m_adaptiveEngine->optimization().setProfile(profile);
    m_policyMode = mode;

    // Disclosed profile rule: BALANCED means no visual-density reduction, so
    // selecting it clears a previously granted particle-budget consent. This is
    // an explicit profile action, not a silent override of an unrelated
    // preference, and the dashboard states it. PERFORMANCE only offers consent;
    // AUTO and CUSTOM never grant or clear it here.
    if (profile == PerformanceProfile::Balanced) {
        m_config.enableParticleBudget = false;
    }
}

void FleetCore::applyRendererConfig() {
    if (!m_renderer) return;
    renderer::RendererConfig config;
    // Consent is a player action AND the mode must permit an experimental
    // action. Neither one alone enables the renderer.
    const bool experimental = m_modePolicy.experimentalActions;
    config.gpuRendererEnabled = experimental && m_config.enableGpuObjectRenderer;
    config.cpuRendererEnabled = experimental && m_config.enableCpuObjectRenderer;
    config.validationMode = m_config.operatingMode != OperatingMode::Lightweight;
    config.diagnosticsVisible = m_config.enableRendererDiagnostics;
    m_renderer->setConfig(config);
}

void FleetCore::applyOptimizationPolicy() {
    if (!m_adaptiveEngine) return;

    OptimizationLayer::Policy policy = m_adaptiveEngine->optimization().policy();

    // Config flags drive the policy. Nothing is applied by setting a flag:
    // every action still passes the capability check in the layer. The profile
    // itself is only changed by setConfig()'s explicit transition path, so an
    // unrelated preference write cannot silently rewrite a profile.
    // Two independent gates: the player's automation consent, and the mode that
    // is allowed to honour it. Lightweight and Diagnostic never apply an
    // optimisation on their own, so a fresh installation cannot.
    policy.automationEnabled =
        m_config.enableAutoOptimization && m_modePolicy.automation;
    policy.cpuSpriteFastPath = m_config.enableSpriteFastPath;
    policy.cpuParticleBudget = m_config.enableParticleBudget;
    policy.diagnosticsWorkload = m_config.enableDiagnosticsWorkload;
    policy.gpuBatchFilter = m_config.enableGpuBatchFilter;
    policy.gpuTimer = m_config.enableGpuTimer;
    policy.gpuParticleRenderAssist = m_config.enableGpuParticleRenderAssist;

    m_adaptiveEngine->optimization().setPolicy(policy);

    // Particle budget is applied before buffers are allocated by the creation
    // hook, so the configuration lives on the CPU engine. The cap was
    // validated by setConfig() and is sanitised again here, so the runtime
    // cap can never differ from what the dashboard reports.
    const bool budgetWasApplied = m_adaptiveEngine->optimization().isApplied(
        OptimizationFeature::CpuParticleBudget);
    const size_t previousRuntimeCap =
        m_adaptiveEngine->cpuLiberation().particleBudget().maxParticles;
    ParticleBudgetConfig budget;
    budget.enabled = m_config.enableParticleBudget && particleBudgetSupported();
    budget.maxParticles = particleBudgetCap();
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
            layer.apply(entry.feature, "enabled by the player's explicit setting");
        } else if (!entry.want && isApplied) {
            layer.rollback(entry.feature);
        }
    }

    // Configured and active caps must never drift apart. A cap change while
    // the feature is applied is reconciled through rollback and re-apply, so
    // the new cap is only reported after the executor confirmed it.
    if (budgetWasApplied &&
        layer.isApplied(OptimizationFeature::CpuParticleBudget) &&
        previousRuntimeCap != particleBudgetCap()) {
        if (layer.rollback(OptimizationFeature::CpuParticleBudget)) {
            layer.apply(OptimizationFeature::CpuParticleBudget,
                        "particle cap changed by the player", 0.0, false);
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
/// Milliseconds elapsed since a steady-clock mark. Only ever called on a path
/// that already decided to measure, so a disabled capture reads no clock.
inline double deltaMs(std::chrono::steady_clock::time_point start) {
    return std::chrono::duration<double, std::milli>(
               std::chrono::steady_clock::now() - start)
        .count();
}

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

    // A benchmark measures ONE level's gameplay. A new level load - including
    // a restart that never went through onLevelExit() - ends the previous run
    // here, so another level's frames can never be appended to the retained
    // run. stopBenchmark() is a no-op when nothing is recording.
    if (m_adaptiveEngine) m_adaptiveEngine->stopBenchmark();
    // The v0.7.6 recorder follows the same rule: one capture describes one level
    // session. A restart or a different level ends it rather than appending two
    // sessions' frames to one report.
    if (m_benchmarkRecorder) {
        m_benchmarkRecorder->stop();
        finalizeBenchmarkMetadata();
    }
    clearPendingTimings();

    ++m_sessionGeneration;
    if (m_renderer) m_renderer->beginSession(m_sessionGeneration);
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

    // Level analysis is measured on its own path: the analyzer work a frame
    // actually performed, not an estimate derived from the frame interval.
    const bool measure = benchmarkCaptureActive();
    const auto started = measure ? std::chrono::steady_clock::now()
                                 : std::chrono::steady_clock::time_point();
    m_analyzer->addObject(objectId, x, y, type);
    if (measure) {
        m_pending.levelAnalysisMs += deltaMs(started);
        m_pending.levelAnalysis = true;
        m_pending.generation = m_sessionGeneration;
    }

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

    const bool measure = benchmarkCaptureActive();
    const auto started = measure ? std::chrono::steady_clock::now()
                                 : std::chrono::steady_clock::time_point();
    const bool removed = m_analyzer->removeObject(objectId);
    if (measure) {
        m_pending.levelAnalysisMs += deltaMs(started);
        m_pending.levelAnalysis = true;
        m_pending.generation = m_sessionGeneration;
    }
    if (!removed) return;

    if (m_analyzer->hasProfile()) {
        m_profiler->setObjectCount(m_analyzer->getObjectCount());
        m_objectCountPublished = true;
    }
}

void FleetCore::onLevelLoadComplete() {
    if (m_status != InitStatus::READY) return;
    // Only LOADING -> ACTIVE is a valid transition; repeats are ignored.
    if (m_sessionState != SessionState::LOADING) return;

    const bool measure = benchmarkCaptureActive();
    const auto started = measure ? std::chrono::steady_clock::now()
                                 : std::chrono::steady_clock::time_point();
    m_analyzer->endLevelScan();
    if (measure) {
        m_pending.levelAnalysisMs += deltaMs(started);
        m_pending.levelAnalysis = true;
        m_pending.generation = m_sessionGeneration;
    }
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
    // The render core keeps no descriptor, layout or dynamic state across a
    // level boundary; its own generation check makes a stale event harmless.
    if (m_renderer) m_renderer->endSession();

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

    // Subsystem timers are paid for only while a capture is running: with it
    // disabled these are two branches and no clock reads.
    const bool capture = benchmarkCaptureActive();
    const auto profilerStart = capture ? std::chrono::steady_clock::now()
                                       : std::chrono::steady_clock::time_point();
    m_profiler->onFrameObserved();
    const double profilerMs = capture ? deltaMs(profilerStart) : 0.0;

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
    const auto analysisStart = capture ? std::chrono::steady_clock::now()
                                       : std::chrono::steady_clock::time_point();
    m_adaptiveEngine->update();
    const double analysisMs = capture ? deltaMs(analysisStart) : 0.0;

    // Benchmark capture: one branch and a fixed-size append while disabled or
    // stopped. The recorder's own commit cost is measured around the append so a
    // report can state what the instrumentation added.
    if (m_benchmarkRecorder && m_benchmarkRecorder->isRecording()) {
        const auto started = std::chrono::steady_clock::now();
        const auto& snapshot = m_profiler->getSnapshot();

        FrameSampleDetails details;
        // Timings measured on this frame, from the work actually performed.
        details.profilerAvailable = true;
        details.profilerMs = profilerMs;
        details.analysisAvailable = true;
        details.analysisMs = analysisMs;

        // Timings reported since the previous recorded frame. They belong to
        // this session only, and each is consumed by exactly one frame.
        if (m_pending.generation == m_sessionGeneration) {
            if (m_pending.objectScan) {
                details.objectScanAvailable = true;
                details.objectScanMs = m_pending.objectScanMs;
                details.rescanAvailable = true;
                details.rescanCursor = m_pending.rescanCursor;
                details.rescanObjects = m_pending.rescanObjects;
            }
            if (m_pending.uiRefresh) {
                details.uiRefreshAvailable = true;
                details.uiRefreshMs = m_pending.uiRefreshMs;
            }
            if (m_pending.graphRedraw) {
                details.graphRedrawAvailable = true;
                details.graphRedrew = m_pending.graphRedrew;
                details.graphRedrawMs = m_pending.graphRedrawMs;
            }
            if (m_pending.levelAnalysis) {
                details.levelAnalysisAvailable = true;
                details.levelAnalysisMs = m_pending.levelAnalysisMs;
            }
        }
        clearPendingTimings();

        // Thermal condition, only when a real source produced a current
        // reading. An unsupported platform or a stale reading stays
        // unavailable rather than being filled in.
        const ThermalSnapshot thermal = thermalSnapshot();
        if (thermal.supported && thermal.stateKnown && !thermal.stale) {
            details.thermalAvailable = true;
            details.thermal = thermal.state;
        }
        // The most recent COMPLETED gameplay-callback measurement (at most one
        // frame old); unavailable rather than zero when none was taken.
        details.cpuCallbackAvailable = m_lastCallbackValid;
        details.cpuCallbackMs = m_lastCallbackMs;
        details.memoryAvailable = snapshot.current.memoryValid;
        details.memoryMb = snapshot.current.memoryUsageMb;
        details.sessionGeneration = m_sessionGeneration;
        details.policyAvailable = true;
        if (m_config.enableAutoOptimization) details.policyFlags |= 1u << 0;
        if (m_spriteFastPathActive) details.policyFlags |= 1u << 1;
        if (m_diagnosticsWorkloadActive) details.policyFlags |= 1u << 2;
        if (m_particleBudgetActive) details.policyFlags |= 1u << 3;

        m_benchmarkRecorder->addFrame(snapshot.current.frameTimeMs, details);

        const auto finished = std::chrono::steady_clock::now();
        m_benchmarkRecorder->recordOwnOverhead(
            std::chrono::duration<double, std::milli>(finished - started).count());
    }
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
    // Offer the completed duration to a running capture. This is the SAME
    // measurement the profiler just committed, so the benchmark cannot report a
    // callback cost the profiler disagrees with, and an unavailable measurement
    // stays unavailable.
    const auto& current = m_profiler->getSnapshot().current;
    m_lastCallbackValid = current.cpuTimeValid;
    m_lastCallbackMs = current.cpuTimeValid ? current.cpuTimeMs : 0.0;
}

// ---------------------------------------------------------------------------
// Benchmark capture identity (v0.7.7)
// ---------------------------------------------------------------------------
// A run's metadata is assembled here from what the engine really knows. It is
// never guessed: a value the platform does not expose stays empty, which every
// export renders as UNKNOWN/UNAVAILABLE.

namespace {

const char* profileName(AdaptiveEngine::PerformanceMode mode) {
    switch (mode) {
        case AdaptiveEngine::PerformanceMode::SAFE:
        case AdaptiveEngine::PerformanceMode::BALANCED: return "BALANCED";
        case AdaptiveEngine::PerformanceMode::PERFORMANCE:
        case AdaptiveEngine::PerformanceMode::TURBO: return "PERFORMANCE";
        case AdaptiveEngine::PerformanceMode::CUSTOM: return "CUSTOM";
    }
    return "BALANCED";
}

const char* featureName(OptimizationFeature feature) {
    switch (feature) {
        case OptimizationFeature::CpuSpriteFastPath: return "cpu_sprite_fast_path";
        case OptimizationFeature::DiagnosticsWorkload: return "diagnostics_workload";
        case OptimizationFeature::GpuTimer: return "gpu_timer";
        case OptimizationFeature::CpuParticleBudget: return "cpu_particle_budget";
        case OptimizationFeature::GpuBatchFilter: return "gpu_batch_filter";
        case OptimizationFeature::GpuParticleRenderAssist:
            return "gpu_particle_render_assist";
        case OptimizationFeature::GpuCompute: return "gpu_compute";
        case OptimizationFeature::Count: break;
    }
    return "unknown";
}

} // namespace

bool FleetCore::startBenchmarkCapture(const BenchmarkRecorder::Config& config) {
    if (!m_benchmarkRecorder) return false;
    // Capture is gated by the explicit configuration consent, so nothing in the
    // mod can start recording on its own.
    if (!m_config.enableBenchmarkRecorder) return false;
    if (m_benchmarkRecorder->isRecording()) return false;

    BenchmarkRecorder::Config resolved = config;
    if (resolved.gameVersion.empty()) resolved.gameVersion = m_gameVersion;
    if (resolved.os.empty()) resolved.os = getPlatformString();
    // The mode is part of the capture's conditions, because the same build can
    // produce very different numbers in Diagnostic and Lightweight. Appending a
    // descriptive suffix keeps the run self-identifying without adding a field
    // the recorder's own contract does not have.
    resolved.conditions += std::string(resolved.conditions.empty() ? "" : "; ") +
                           "mode=" + operatingModeId(m_config.operatingMode);
    if (!m_benchmarkRecorder->begin(resolved)) return false;
    // A new capture starts with no carry-over measurement from before it.
    clearPendingTimings();

    // --- capture identity -------------------------------------------------
    // Built AFTER begin(), because the recorder owns the run id. The whole
    // record is replaced, so nothing is inherited from the previous capture.
    BenchmarkMetadata metadata;
    metadata.schemaVersion = kBenchmarkSchemaVersion;
    metadata.provenance = RunProvenance::InternalCapture;
    metadata.apexVersion = m_version;
    metadata.packageSha256 = resolved.packageSha256;
    metadata.commitSha = resolved.commitSha;
    metadata.gameVersion = resolved.gameVersion;
    metadata.geodeVersion = resolved.geodeVersion;
    metadata.osName = getPlatformString();
    metadata.osVersion = resolved.os;
    metadata.deviceModel = resolved.device;
    metadata.architecture = architectureName();
    // No verified graphics-API detection path exists, so it stays unavailable.
    metadata.graphicsApi.clear();
    metadata.targetFpsAvailable = true;
    metadata.targetFps = resolved.targetFps;
    metadata.operatingMode = operatingModeId(m_config.operatingMode);
    metadata.profile = profileName(m_config.defaultMode);

    // The EFFECTIVE gates, not the saved preferences: a mode that switched
    // analysis off is described honestly here.
    metadata.workload = std::string("profiling=") +
                        (m_config.enableProfiling ? "on" : "off") +
                        " level_analysis=" +
                        (levelAnalysisEnabled() ? "on" : "off") +
                        " position_sweep=" +
                        (positionRescanEnabled() ? "on" : "off") +
                        " automation=" + (automationPermitted() ? "on" : "off") +
                        " incident_recording=" +
                        (m_modePolicy.incidentRecording ? "on" : "off");

    for (int i = 0; i < static_cast<int>(OptimizationFeature::Count); ++i) {
        const auto feature = static_cast<OptimizationFeature>(i);
        if (active(feature)) metadata.activeOptimizations.emplace_back(featureName(feature));
    }
    metadata.benchmarkRecordingEnabled = true;
    metadata.capabilities =
        std::string("gpu_timer=") +
        ((m_gpuTimer != nullptr && m_gpuTimer->available()) ? "available" : "unavailable") +
        " particle_budget=" + (particleBudgetSupported() ? "available" : "unavailable") +
        " recorder=" + "available";

    metadata.runId = m_benchmarkRecorder->runId();
    metadata.startedAtUtc =
        formatUtcTimestamp(std::chrono::system_clock::to_time_t(std::chrono::system_clock::now()));
    metadata.endedAtUtc.clear();
    m_captureStartedSteady = std::chrono::steady_clock::now();
    m_captureClockValid = true;
    metadata.monotonicDurationAvailable = false;
    metadata.monotonicDurationMs = 0.0;

    const ThermalSnapshot thermal = thermalSnapshot();
    metadata.thermalStart =
        (thermal.supported && thermal.stateKnown && !thermal.stale)
            ? thermalStateId(thermal.state)
            : "unavailable";
    metadata.thermalEnd = "unavailable";

    metadata.scenarioLabel = resolved.label;
    metadata.description = resolved.conditions;
    if (m_sessionLevelId > 0) {
        // The cache id is not personal data; a level name is never recorded
        // here because the player did not supply it as the scenario label.
        metadata.levelFingerprint = "level_id:" + std::to_string(m_sessionLevelId);
    }
    metadata.startPosition = -1;   // not supplied
    metadata.backgroundApps.clear();
    metadata.powerMode.clear();
    metadata.sealed = false;

    m_runMetadata = std::move(metadata);
    return true;
}

void FleetCore::finalizeBenchmarkMetadata() {
    if (!m_benchmarkRecorder) return;
    if (m_runMetadata.runId.empty() || m_runMetadata.sealed) return;
    if (!m_benchmarkRecorder->hasResult()) return;

    const BenchmarkRecorder::Stats& stats = m_benchmarkRecorder->stats();
    m_runMetadata.endedAtUtc =
        formatUtcTimestamp(std::chrono::system_clock::to_time_t(std::chrono::system_clock::now()));
    if (m_captureClockValid) {
        m_runMetadata.monotonicDurationAvailable = true;
        m_runMetadata.monotonicDurationMs =
            std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() -
                                                      m_captureStartedSteady)
                .count();
    }
    const ThermalSnapshot thermal = thermalSnapshot();
    m_runMetadata.thermalEnd =
        (thermal.supported && thermal.stateKnown && !thermal.stale)
            ? thermalStateId(thermal.state)
            : "unavailable";

    m_runMetadata.frames = stats.frames;
    m_runMetadata.offeredFrames = stats.offeredFrames;
    m_runMetadata.overflowDroppedFrames = stats.overflowDroppedFrames;
    m_runMetadata.invalidSamples = stats.rejectedInvalidFrames;
    m_runMetadata.incidentsDropped = stats.incidentsDropped;
    m_runMetadata.complete = stats.complete;
    m_runMetadata.truncated = stats.truncated;
    m_runMetadata.sealed = true;
}

bool FleetCore::stopBenchmarkCapture() {
    if (!m_benchmarkRecorder) return false;
    // Measurements that arrived after the last recorded frame no longer belong
    // to a capture, so they are dropped with it.
    clearPendingTimings();
    const bool stopped = m_benchmarkRecorder->stop();
    if (stopped) finalizeBenchmarkMetadata();
    return stopped;
}

void FleetCore::recordObjectScanTiming(double ms, uint32_t cursor, uint32_t objects) {
    if (!benchmarkCaptureActive()) return;
    if (!std::isfinite(ms) || ms < 0.0) return;
    m_pending.objectScan = true;
    m_pending.objectScanMs += ms;
    m_pending.rescanCursor = cursor;
    m_pending.rescanObjects += objects;
    m_pending.generation = m_sessionGeneration;
}

void FleetCore::recordDashboardTiming(double refreshMs, bool graphRedrew,
                                      double graphRedrawMs) {
    if (!benchmarkCaptureActive()) return;
    if (std::isfinite(refreshMs) && refreshMs >= 0.0) {
        m_pending.uiRefresh = true;
        m_pending.uiRefreshMs += refreshMs;
    }
    if (std::isfinite(graphRedrawMs) && graphRedrawMs >= 0.0) {
        m_pending.graphRedraw = true;
        m_pending.graphRedrew = graphRedrew;
        m_pending.graphRedrawMs += graphRedrawMs;
    }
    m_pending.generation = m_sessionGeneration;

    // Independent channel: dashboard work happens while the game is paused, so
    // it must not need a gameplay frame to be retained. This is what keeps the
    // full-run dashboard cost in the report even when a capture is stopped while
    // the panel is open, and it is never attributed to an unrelated frame.
    if (m_benchmarkRecorder) {
        m_benchmarkRecorder->addUiSample(refreshMs, graphRedrew, graphRedrawMs);

        // Incident capture is a Diagnostic/Experimental feature: Lightweight
        // records no incident at all, so the default installation stays cheap.
        // These are measured on the pause dashboard, never in a gameplay frame,
        // and they are attributed CONFIRMED to the operation that was timed.
        if (m_modePolicy.incidentRecording) {
            constexpr double kSlowRefreshMs = 8.0;
            constexpr double kSlowRedrawMs = 4.0;
            if (std::isfinite(refreshMs) && refreshMs >= kSlowRefreshMs) {
                m_benchmarkRecorder->recordIncident(
                    IncidentType::SlowDashboardRefresh,
                    refreshMs >= kSlowRefreshMs * 3.0 ? IncidentSeverity::Severe
                                                      : IncidentSeverity::Warning,
                    refreshMs, kSlowRefreshMs, Subsystem::DashboardRefresh,
                    IncidentAttribution::Confirmed);
            }
            if (graphRedrew && std::isfinite(graphRedrawMs) &&
                graphRedrawMs >= kSlowRedrawMs) {
                m_benchmarkRecorder->recordIncident(
                    IncidentType::SlowGraphRedraw,
                    graphRedrawMs >= kSlowRedrawMs * 3.0 ? IncidentSeverity::Severe
                                                         : IncidentSeverity::Warning,
                    graphRedrawMs, kSlowRedrawMs, Subsystem::GraphRedraw,
                    IncidentAttribution::Confirmed);
            }
        }
    }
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
