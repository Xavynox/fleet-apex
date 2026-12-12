#include "OptimizationLayer.h"
#include "ThermalProbe.h"

#include <algorithm>
#include <cmath>

namespace fleetapex {

namespace {

constexpr size_t kFeatureCount = static_cast<size_t>(OptimizationFeature::Count);

const FeatureSpec kSpecs[kFeatureCount] = {
    /* CpuSpriteFastPath */
    {"cpu.spriteFastPath", "CPU sprite draw fast-path", true, false, false,
     "OFF BY DEFAULT: skips only sprites that provably cannot produce a pixel, "
     "but adds a decision to every eligible CCSprite::draw(); batched level "
     "quads are not affected, and no speed-up is claimed",
     FeatureCategory::GameWorkload},
    /* CpuParticleBudget */
    {"cpu.particleBudget", "Particle allocation budget", true, true, true,
     "clamps the requested particle count in CCParticleSystemQuad::"
     "initWithTotalParticles before allocation; available on macOS and iOS "
     "(the binding is inlined on Android and Windows); requires explicit "
     "consent because it reduces visual density",
     FeatureCategory::GameWorkload},
    /* DiagnosticsWorkload */
    {"diag.workload", "Diagnostics workload reduction", true, false, false,
     "lowers only FLEET APEX's own analysis overhead; it changes neither game "
     "behaviour nor an authoritative frame measurement",
     FeatureCategory::ModOverhead},
    /* GpuBatchFilter */
    {"gpu.batchFilter", "Batch render filter", true, false, false,
     "the culling predicate is verified, but activation needs a verified "
     "vertex-buffer path and device verification",
     FeatureCategory::GameWorkload},
    /* GpuTimer */
    {"gpu.timer", "GPU timer queries", true, false, false,
     "requires GPU timer-query support; reports unavailable without it; this "
     "is instrumentation and never a game optimisation",
     FeatureCategory::Measurement},
    /* GpuParticleRenderAssist */
    {"gpu.particleCull", "Particle render assist", true, true, true,
     "render-only skip of off-screen particle systems; simulation continues and "
     "device verification is still required",
     FeatureCategory::GameWorkload},
    /* GpuCompute */
    {"gpu.compute", "GPU compute filtering", false, false, false,
     "no verified compute-shader path is available on the supported platforms",
     FeatureCategory::Unsupported},
};

} // namespace

const FeatureSpec& OptimizationLayer::spec(OptimizationFeature feature) {
    const size_t index = static_cast<size_t>(feature);
    if (index >= kFeatureCount) return kSpecs[static_cast<size_t>(OptimizationFeature::GpuCompute)];
    return kSpecs[index];
}

FeatureCategory OptimizationLayer::category(OptimizationFeature feature) {
    const size_t index = static_cast<size_t>(feature);
    if (index >= kFeatureCount) return FeatureCategory::Unsupported;
    return kSpecs[index].category;
}

const char* OptimizationLayer::categoryId(FeatureCategory category) {
    switch (category) {
        case FeatureCategory::GameWorkload: return "game.workload";
        case FeatureCategory::ModOverhead: return "mod.overhead";
        case FeatureCategory::Measurement: return "measurement";
        case FeatureCategory::Unsupported: return "unsupported";
    }
    return "unsupported";
}

const char* OptimizationLayer::categoryName(FeatureCategory category) {
    switch (category) {
        case FeatureCategory::GameWorkload: return "GAME WORKLOAD OPTIMISATION";
        case FeatureCategory::ModOverhead: return "MOD OVERHEAD CONTROL";
        case FeatureCategory::Measurement: return "MEASUREMENT CAPABILITY";
        case FeatureCategory::Unsupported: return "UNSUPPORTED";
    }
    return "UNSUPPORTED";
}

bool OptimizationLayer::reducesGameWorkload(OptimizationFeature feature) {
    return category(feature) == FeatureCategory::GameWorkload;
}

bool OptimizationLayer::hasLiveRuntimePath(OptimizationFeature feature) {
    switch (feature) {
        case OptimizationFeature::CpuSpriteFastPath:
            // APEXSprite::draw() consults the confirmed state on every call.
            return true;
        case OptimizationFeature::CpuParticleBudget:
            // APEXParticleSystemQuad::initWithTotalParticles exists on Apple
            // platforms only: the binding is inlined on Android and Windows.
#if defined(__APPLE__)
            return true;
#else
            return false;
#endif
        case OptimizationFeature::DiagnosticsWorkload:
            // Read by FleetCore's cadence/slice gates every analysis pass.
            return true;
        case OptimizationFeature::GpuBatchFilter:
        case OptimizationFeature::GpuParticleRenderAssist:
            // Predicate only. Nothing in a production path consumes it.
            return false;
        case OptimizationFeature::GpuTimer:
            // The ring has no platform backend, so no query is ever read.
            return false;
        case OptimizationFeature::GpuCompute:
        case OptimizationFeature::Count:
            return false;
    }
    return false;
}

namespace {

/// True only when the measured evidence supports this kind of action. A frame
/// time that is over target without a valid cause never justifies an invented
/// CPU or GPU optimisation: only FLEET APEX's own diagnostics workload may be
/// reduced, because that changes no game behaviour.
bool evidenceSupports(OptimizationFeature feature,
                      const Evidence& evidence) {
    switch (feature) {
        case OptimizationFeature::CpuSpriteFastPath:
            if (!evidence.hasBottleneckEvidence || !evidence.bottleneckConfident) {
                return false;
            }
            return evidence.bottleneck == BottleneckEvidence::CpuBound ||
                   evidence.bottleneck == BottleneckEvidence::Hybrid;
        case OptimizationFeature::GpuTimer:
            // Instrumentation is not an optimisation. Selecting a measurement
            // backend from a slow frame would let automation call collecting
            // data a performance action, so it is never an automatic choice.
            return false;
        case OptimizationFeature::GpuBatchFilter:
        case OptimizationFeature::GpuParticleRenderAssist:
            if (!evidence.hasBottleneckEvidence || !evidence.bottleneckConfident) {
                return false;
            }
            return evidence.bottleneck == BottleneckEvidence::GpuBound ||
                   evidence.bottleneck == BottleneckEvidence::Hybrid;
        case OptimizationFeature::DiagnosticsWorkload:
            // FLEET APEX's own analysis work: never touches game behaviour.
            return true;
        case OptimizationFeature::CpuParticleBudget:
        case OptimizationFeature::GpuCompute:
        case OptimizationFeature::Count:
            return false;
    }
    return false;
}

} // namespace

ActionRisk OptimizationLayer::riskOf(OptimizationFeature feature) const {
    const FeatureSpec& s = spec(feature);
    if (s.requiresConsent) return ActionRisk::Low;
    if (feature == OptimizationFeature::GpuBatchFilter ||
        feature == OptimizationFeature::GpuParticleRenderAssist) {
        return ActionRisk::Medium;
    }
    return ActionRisk::None;
}

void OptimizationLayer::applyProfileDefaults(PerformanceProfile profile) {
    m_policy.profile = profile;
    switch (profile) {
        case PerformanceProfile::Balanced:
            // BALANCED means no visual-density reduction. Choosing it is an
            // explicit profile action, and the dashboard discloses that it
            // clears a previously granted particle-budget consent.
            m_policy.automationEnabled = false;
            // Balanced never activates the experimental sprite fast-path: its
            // per-sprite cost was never benchmarked as a net win.
            m_policy.cpuSpriteFastPath = false;
            m_policy.cpuParticleBudget = false;
            m_policy.particleBudgetOffer = false;
            m_policy.diagnosticsWorkload = true;
            m_policy.gpuBatchFilter = false;
            m_policy.gpuTimer = true;
            m_policy.gpuParticleRenderAssist = false;
            break;
        case PerformanceProfile::Performance:
            // PERFORMANCE OFFERS the optional particle budget but never grants
            // it: enabling it stays an explicit player action with the visual
            // trade-off disclosed first. Rendering filters still need device
            // verification and are never enabled by a preset.
            m_policy.automationEnabled = false;
            // PERFORMANCE does not activate the sprite fast-path either: no
            // device benchmark showed it to be a net benefit, so only the
            // player's explicit setting enables it.
            m_policy.cpuSpriteFastPath = false;
            m_policy.cpuParticleBudget = false;
            m_policy.particleBudgetOffer = true;
            m_policy.diagnosticsWorkload = true;
            m_policy.gpuBatchFilter = m_policy.gpuRenderingVerified;
            m_policy.gpuTimer = true;
            m_policy.gpuParticleRenderAssist = m_policy.gpuRenderingVerified;
            break;
        case PerformanceProfile::Auto:
            // AUTO never enables the particle budget for any reason, including
            // thermal pressure.
            m_policy.automationEnabled = true;
            // AUTO never activates the experimental sprite fast-path: the hook
            // may add work to the level's frame, so automation may not choose
            // it on the player's behalf.
            m_policy.cpuSpriteFastPath = false;
            m_policy.cpuParticleBudget = false;
            m_policy.particleBudgetOffer = false;
            m_policy.diagnosticsWorkload = true;
            m_policy.gpuBatchFilter = false;
            m_policy.gpuTimer = true;
            m_policy.gpuParticleRenderAssist = false;
            break;
        case PerformanceProfile::Custom:
            // Individual controls, including an explicit particle-budget
            // consent, are the player's; never overwritten.
            break;
    }
}

void OptimizationLayer::setProfile(PerformanceProfile profile) {
    applyProfileDefaults(profile);
}

bool OptimizationLayer::canApply(OptimizationFeature feature) const {
    const size_t index = static_cast<size_t>(feature);
    if (index >= kFeatureCount) return false;

    const FeatureSpec& s = kSpecs[index];
    if (!s.implemented) return false;
    if (m_applied[index]) return false;

    switch (feature) {
        case OptimizationFeature::CpuSpriteFastPath:
            return m_policy.cpuSpriteFastPath;
        case OptimizationFeature::CpuParticleBudget:
            return m_policy.cpuParticleBudget;
        case OptimizationFeature::DiagnosticsWorkload:
            return m_policy.diagnosticsWorkload;
        case OptimizationFeature::GpuBatchFilter:
            return m_policy.gpuBatchFilter && m_policy.gpuRenderingVerified;
        case OptimizationFeature::GpuTimer:
            return m_policy.gpuTimer;
        case OptimizationFeature::GpuParticleRenderAssist:
            return m_policy.gpuParticleRenderAssist && m_policy.gpuRenderingVerified;
        case OptimizationFeature::GpuCompute:
            return false;
        case OptimizationFeature::Count:
            break;
    }
    return false;
}

std::string OptimizationLayer::whyNot(OptimizationFeature feature) const {
    const size_t index = static_cast<size_t>(feature);
    if (index >= kFeatureCount) return "unknown optimisation";
    const FeatureSpec& s = kSpecs[index];

    if (!s.implemented) {
        return std::string("not implemented: ") + s.limitation;
    }
    if (m_applied[index]) return "already applied";

    if (m_executor == nullptr) {
        return std::string("no executor is installed: ") + s.limitation;
    }
    if (!m_executor->available(feature)) {
        return std::string("unavailable on this build: ") + s.limitation;
    }

    if (feature == OptimizationFeature::GpuBatchFilter ||
        feature == OptimizationFeature::GpuParticleRenderAssist) {
        if (!m_policy.gpuRenderingVerified) {
            return std::string("requires device verification: ") + s.limitation;
        }
    }
    return std::string("disabled by the current profile or preference: ") + s.id;
}

bool OptimizationLayer::canExecute(OptimizationFeature feature) const {
    if (!canApply(feature)) return false;
    if (m_executor == nullptr) return false;
    return m_executor->available(feature);
}

bool OptimizationLayer::apply(OptimizationFeature feature, const std::string& explanation,
                              double beforeValue, bool hasBefore) {
    if (!canApply(feature)) return false;

    // Bookkeeping state alone is NOT an applied optimisation. The runtime
    // change has to be executed and then confirmed before anything is
    // recorded, otherwise the dashboard would report a change that never
    // happened.
    if (m_executor == nullptr || !m_executor->available(feature)) return false;
    if (!m_executor->apply(feature)) return false;
    if (!m_executor->active(feature)) {
        // The executor did not confirm the change: undo it and record nothing.
        m_executor->rollback(feature);
        return false;
    }

    const size_t index = static_cast<size_t>(feature);

    ActionRecord record;
    record.id = m_nextRecordId++;
    record.feature = feature;
    record.risk = riskOf(feature);
    record.applied = true;
    record.explanation = explanation.empty() ? std::string("applied by policy") : explanation;
    record.beforeValue = beforeValue;
    record.hasBefore = hasBefore && std::isfinite(beforeValue);
    record.session = m_session;

    m_applied[index] = true;
    m_recordIds[index] = record.id;
    ++m_actionsApplied;

    m_history.push_back(std::move(record));
    capHistory();
    return true;
}

bool OptimizationLayer::rollback(OptimizationFeature feature, double afterValue,
                                 bool hasAfter) {
    const size_t index = static_cast<size_t>(feature);
    if (index >= kFeatureCount) return false;
    if (!m_applied[index]) return false;

    // Restore the actual runtime behaviour first. If the executor cannot
    // restore it, or the capability is still active afterwards, the feature
    // stays recorded as applied because that is the truth.
    if (m_executor == nullptr) return false;
    if (!m_executor->rollback(feature)) return false;
    if (m_executor->active(feature)) return false;

    m_applied[index] = false;

    ActionRecord record;
    record.id = m_nextRecordId++;
    record.feature = feature;
    record.risk = riskOf(feature);
    record.applied = false;
    record.explanation = "rolled back";
    record.afterValue = afterValue;
    record.hasAfter = hasAfter && std::isfinite(afterValue);
    record.session = m_session;

    // Carry the before value of the action being undone, so a before/after
    // record exists for the pair.
    for (auto it = m_history.rbegin(); it != m_history.rend(); ++it) {
        if (it->feature == feature && it->applied) {
            record.beforeValue = it->beforeValue;
            record.hasBefore = it->hasBefore;
            break;
        }
    }

    m_recordIds[index] = 0;
    ++m_rollbacksPerformed;

    m_history.push_back(std::move(record));
    capHistory();
    return true;
}

size_t OptimizationLayer::rollbackAll(double afterValue, bool hasAfter) {
    size_t count = 0;
    for (size_t i = 0; i < kFeatureCount; ++i) {
        const auto feature = static_cast<OptimizationFeature>(i);
        if (rollback(feature, afterValue, hasAfter)) ++count;
    }
    return count;
}

bool OptimizationLayer::isApplied(OptimizationFeature feature) const {
    const size_t index = static_cast<size_t>(feature);
    if (index >= kFeatureCount) return false;
    return m_applied[index];
}

bool OptimizationLayer::anyApplied() const {
    for (size_t i = 0; i < kFeatureCount; ++i) {
        if (m_applied[i]) return true;
    }
    return false;
}

size_t OptimizationLayer::appliedCount() const {
    size_t count = 0;
    for (size_t i = 0; i < kFeatureCount; ++i) {
        if (m_applied[i]) ++count;
    }
    return count;
}

uint32_t OptimizationLayer::recordIdFor(OptimizationFeature feature) const {
    const size_t index = static_cast<size_t>(feature);
    if (index >= kFeatureCount) return 0;
    return m_applied[index] ? m_recordIds[index] : 0;
}

const ActionRecord* OptimizationLayer::lastRecord() const {
    return m_history.empty() ? nullptr : &m_history.back();
}

void OptimizationLayer::capHistory() {
    if (m_history.size() <= kMaxHistory) return;
    const size_t drop = m_history.size() - kMaxHistory;
    m_history.erase(m_history.begin(), m_history.begin() + static_cast<std::ptrdiff_t>(drop));
}

void OptimizationLayer::beginSession() {
    // A new level starts clean: restore every runtime change first, so an
    // applied optimisation cannot leak into the next level.
    // Restore every runtime change first. rollback() itself clears the applied
    // record only when the executor confirms the restore; a capability that
    // cannot be restored stays recorded as applied instead of being silently
    // dropped, so the dashboard and the runtime cannot disagree.
    for (size_t i = 0; i < kFeatureCount; ++i) {
        if (!m_applied[i]) continue;
        rollback(static_cast<OptimizationFeature>(i));
    }

    ++m_session;
    // Per-session counters restart with the new level. Applied records that
    // could not be rolled back are intentionally left in place above.
    m_actionsApplied = 0;
    m_rollbacksPerformed = 0;
    m_sustainedBadPasses = 0;
    m_cooldownPasses = 0;
    m_degradedFrames = 0;
    m_recoveredFrames = 0;
    m_workloadReduced = false;
}

void OptimizationLayer::endSession() {
    // Roll back silently: no measurement exists after the level ended, so the
    // record must not invent an after value. The runtime change is restored
    // first; a capability the executor cannot restore stays recorded as
    // applied.
    for (size_t i = 0; i < kFeatureCount; ++i) {
        if (!m_applied[i]) continue;
        const auto feature = static_cast<OptimizationFeature>(i);
        if (m_executor == nullptr || !m_executor->rollback(feature)) continue;
        if (m_executor->active(feature)) continue;
        m_applied[i] = false;
        m_recordIds[i] = 0;
        ActionRecord record;
        record.id = m_nextRecordId++;
        record.feature = static_cast<OptimizationFeature>(i);
        record.risk = riskOf(record.feature);
        record.applied = false;
        record.explanation = "rolled back at the end of the level session";
        record.session = m_session;
        m_history.push_back(std::move(record));
        ++m_rollbacksPerformed;
    }
    capHistory();

    m_sustainedBadPasses = 0;
    m_cooldownPasses = 0;
    m_degradedFrames = 0;
    m_recoveredFrames = 0;
    m_workloadReduced = false;
}

void OptimizationLayer::reset() {
    for (size_t i = 0; i < kFeatureCount; ++i) {
        m_applied[i] = false;
        m_recordIds[i] = 0;
    }
    m_history.clear();
    m_nextRecordId = 1;
    m_actionsApplied = 0;
    m_rollbacksPerformed = 0;
    m_session = 0;
    m_sustainedBadPasses = 0;
    m_cooldownPasses = 0;
    m_degradedFrames = 0;
    m_recoveredFrames = 0;
    m_workloadReduced = false;
}

Decision OptimizationLayer::evaluate(const Evidence& evidence) {
    Decision decision;

    if (!m_policy.automationEnabled) {
        decision.reason = "automatic optimisation is opt-in and currently off";
        return decision;
    }
    if (!evidence.hasFrameData) {
        decision.reason = "no measured frame data for this session";
        return decision;
    }
    if (!evidence.sufficient || evidence.sampleCount < kMinEvidenceSamples) {
        decision.reason = "not enough measured samples for an automatic decision";
        return decision;
    }
    if (!(evidence.targetFrameTimeMs > 0.0)) {
        decision.reason = "no valid frame-time target";
        return decision;
    }

    if (m_cooldownPasses > 0) {
        --m_cooldownPasses;
        decision.reason = "cooling down after the previous optimisation action";
        return decision;
    }

    const double average = evidence.averageFrameTimeMs;

    // Materially worse after our own action: undo it. Rollback takes
    // priority over applying anything new.
    if (anyApplied() && std::isfinite(average) &&
        average > evidence.targetFrameTimeMs * kRollbackFactor) {
        if (m_rollbacksPerformed >= kMaxRollbacksPerSession) {
            decision.reason = "frame time is worse, but the per-session rollback "
                              "limit is reached";
            return decision;
        }
        for (auto it = m_history.rbegin(); it != m_history.rend(); ++it) {
            if (!it->applied) continue;
            if (!isApplied(it->feature)) continue;
            decision.act = true;
            decision.rollback = true;
            decision.feature = it->feature;
            decision.reason = "frame time is materially worse than target after an "
                              "optimisation was applied; rolling it back";
            return decision;
        }
    }

    if (!std::isfinite(average) ||
        average <= evidence.targetFrameTimeMs * kOverTargetFactor) {
        m_sustainedBadPasses = 0;
        decision.reason = "frame time is within target; no automatic action";
        return decision;
    }

    // Sustained condition required: a single over-target pass never acts.
    // The pass that reaches the required streak is the one that may act.
    ++m_sustainedBadPasses;
    if (m_sustainedBadPasses < kSustainedPassesRequired) {
        decision.reason = "over target, but the condition is not yet sustained";
        return decision;
    }

    if (m_actionsApplied >= kMaxActionsPerSession) {
        decision.reason = "the per-session action limit is reached";
        return decision;
    }

    // Real thermal pressure with no measured CPU/GPU cause: throttling is a
    // real cause, but no optimisation experiment is attempted, because an
    // experiment would add work to a device that is already throttling.
    const bool thermalRestricted = m_policy.thermalAwareAutomation &&
                                   evidence.thermalKnown &&
                                   evidence.thermalConstrained;

    // Deterministic priority: the safest, most certain optimisation first.
    const OptimizationFeature priority[] = {
        // The sprite fast-path is not an automatic decision: automation may
        // only reduce FLEET APEX's own diagnostics work, never add a per-sprite
        // rendering hook on the player's behalf. The GPU timer is absent on
        // purpose: it is instrumentation, and collecting data is not a
        // performance optimisation.
        OptimizationFeature::DiagnosticsWorkload,
        OptimizationFeature::GpuBatchFilter,
        OptimizationFeature::CpuParticleBudget,
        OptimizationFeature::GpuParticleRenderAssist,
    };

    for (OptimizationFeature feature : priority) {
        // Under thermal pressure only the diagnostics workload may change: it
        // reduces FLEET APEX's own analysis work without adding a rendering
        // or gameplay experiment to a throttling device.
        if (thermalRestricted &&
            feature != OptimizationFeature::DiagnosticsWorkload) {
            continue;
        }
        if (!canExecute(feature)) continue;
        if (!evidenceSupports(feature, evidence)) continue;
        decision.act = true;
        decision.rollback = false;
        decision.feature = feature;
        decision.reason = std::string("frame time sustained above target; applying ") +
                          spec(feature).id;
        if (thermalRestricted) {
            decision.reason += std::string("; the device reports '") +
                               thermalStateName(evidence.thermalState) +
                               "' thermal pressure, so automation is limited to the "
                               "diagnostics workload and runs no rendering experiment";
        }
        m_sustainedBadPasses = 0;
        m_cooldownPasses = kCooldownPasses;
        return decision;
    }

    decision.reason = thermalRestricted
                          ? std::string("over target while the device reports '") +
                                thermalStateName(evidence.thermalState) +
                                "' thermal pressure; no permitted action remains, so "
                                "no experiment is run"
                          : std::string("over target, but no implemented and "
                                        "permitted action is available: NO SAFE, "
                                        "IMPLEMENTED AND SUPPORTED OPTIMIZATION "
                                        "AVAILABLE for the measured condition, so "
                                        "nothing is applied");
    return decision;
}

void OptimizationLayer::observeThermal(const ThermalSnapshot& thermal) {
    // The player's diagnosticsWorkload switch is a real switch: with it off no
    // analysis work is reduced for any reason.
    if (!m_policy.diagnosticsWorkload) return;
    if (!m_policy.thermalAwareAutomation) return;
    // No fresh reading is not evidence of pressure.
    if (!thermal.stateKnown || thermal.stale) return;

    if (isThermallyConstrained(thermal.state)) {
        m_workloadReduced = true;
        m_degradedFrames = 0;
        m_recoveredFrames = 0;
    }
    // Recovery is left to the frame-time rule: a single cool reading must not
    // flip the cadence back and forth while the device is still settling.
}

void OptimizationLayer::observeFrame(double frameTimeMs, double targetFrameTimeMs) {
    if (!std::isfinite(frameTimeMs) || !std::isfinite(targetFrameTimeMs)) return;
    if (!(targetFrameTimeMs > 0.0)) return;

    // The player's diagnosticsWorkload preference is a real switch: with it
    // cleared no analysis work is reduced, whatever the frame time does.
    if (!m_policy.diagnosticsWorkload) {
        m_workloadReduced = false;
        m_degradedFrames = 0;
        m_recoveredFrames = 0;
        return;
    }

    const bool overTarget = frameTimeMs > targetFrameTimeMs * kOverTargetFactor;

    if (!m_workloadReduced) {
        if (overTarget) {
            ++m_degradedFrames;
        } else {
            m_degradedFrames = 0;
        }
        if (m_degradedFrames >= kDegradedFramesForReducedWorkload) {
            m_workloadReduced = true;
            m_degradedFrames = 0;
            m_recoveredFrames = 0;
        }
    } else {
        if (!overTarget) {
            ++m_recoveredFrames;
        } else {
            m_recoveredFrames = 0;
        }
        if (m_recoveredFrames >= kRecoveredFramesForFullWorkload) {
            m_workloadReduced = false;
            m_degradedFrames = 0;
            m_recoveredFrames = 0;
        }
    }
}

} // namespace fleetapex
