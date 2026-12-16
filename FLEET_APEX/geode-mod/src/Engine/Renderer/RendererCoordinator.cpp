#include "Engine/Renderer/RendererCoordinator.h"

#include <algorithm>
#include <cmath>

namespace fleetapex {
namespace renderer {

RendererCoordinator::RendererCoordinator() {
    m_ownership = RenderOwnership::VanillaOwned;
}

bool RendererCoordinator::transitionAllowed(RenderOwnership from, RenderOwnership to) {
    if (from == to) return true;
    // A new session or a lost context can invalidate anything at any time.
    if (to == RenderOwnership::InvalidGeneration) return true;
    if (to == RenderOwnership::VanillaOwned) return true;   // fallback is always allowed

    switch (from) {
        case RenderOwnership::VanillaOwned:
            return to == RenderOwnership::DescriptorPending ||
                   to == RenderOwnership::InvalidGeneration;
        case RenderOwnership::DescriptorPending:
            return to == RenderOwnership::ReferenceValidation;
        case RenderOwnership::ReferenceValidation:
            return to == RenderOwnership::GpuPreparing ||
                   to == RenderOwnership::CpuCustomOwned;
        case RenderOwnership::GpuPreparing:
            return to == RenderOwnership::GpuOwned ||
                   to == RenderOwnership::CpuCustomOwned;
        case RenderOwnership::GpuOwned:
            return to == RenderOwnership::FallbackThisFrame;
        case RenderOwnership::CpuCustomOwned:
            return to == RenderOwnership::FallbackThisFrame;
        case RenderOwnership::FallbackThisFrame:
            return to == RenderOwnership::DescriptorPending ||
                   to == RenderOwnership::ReferenceValidation;
        case RenderOwnership::InvalidGeneration:
            return to == RenderOwnership::DescriptorPending;
    }
    return false;
}

bool RendererCoordinator::transitionTo(RenderOwnership next) {
    if (next == m_ownership) return true;
    if (!transitionAllowed(m_ownership, next)) {
        ++m_stats.refusedTransitions;
        return false;
    }
    m_ownership = next;
    ++m_stats.ownershipTransitions;
    return true;
}

void RendererCoordinator::beginSession(uint64_t generation) {
    m_generation = generation;
    m_registry.invalidateAll();
    m_descriptors.clear();
    m_layout.clear();
    m_dynamic.beginSession(generation);
    m_scheduler.reset();
    m_scenePrepared = false;
    m_referenceOutput.reset();
    m_lastStaticRevision = 0;
    m_lastDynamicRevision = 0;
    m_stats = RendererStats();
    m_ownership = RenderOwnership::VanillaOwned;
    m_blocker = "RENDERER NOT PREPARED";
}

void RendererCoordinator::endSession() {
    m_dynamic.endSession();
    m_registry.invalidateAll();
    m_descriptors.clear();
    m_layout.clear();
    m_referenceOutput.reset();
    m_scenePrepared = false;
    m_ownership = RenderOwnership::VanillaOwned;
    m_blocker = "NO ACTIVE SESSION";
    m_scheduler.reset();
}

void RendererCoordinator::onContextLost() {
    // The old context no longer exists. Forget the old object names without
    // issuing GL deletes: those names are meaningless in a new context and
    // could collide with live objects the new context created.
    if (m_backend != nullptr) m_backend->abandon();
    m_capability = GpuCapability();
    m_scenePrepared = false;
    m_layout.clear();
    m_referenceOutput.reset();
    m_lastStaticRevision = 0;
    m_lastDynamicRevision = 0;
    if (m_dynamic.hasSession()) m_dynamic.requireResync();
    m_ownership = RenderOwnership::InvalidGeneration;
    m_blocker = "GL CONTEXT LOST - VANILLA RENDERER";
    m_scheduler.reset();
}

uint32_t RendererCoordinator::registerSprite(const SpriteDescriptor& descriptor) {
    if (!m_dynamic.hasSession()) {
        m_blocker = "NO ACTIVE SESSION";
        return kInvalidHandle;
    }
    const uint32_t handle = m_registry.add(descriptor.spriteId, descriptor.spriteId);
    if (handle == kInvalidHandle) return kInvalidHandle;

    std::string error;
    if (!m_descriptors.set(descriptor, &error)) {
        m_registry.remove(handle);
        ++m_stats.unsupportedSprites;
        return kInvalidHandle;
    }
    m_scenePrepared = false;
    m_stats.registeredSprites = static_cast<uint32_t>(m_registry.liveCount());
    return handle;
}

void RendererCoordinator::clearScene() {
    m_registry.invalidateAll();
    m_descriptors.clear();
    m_layout.clear();
    m_scenePrepared = false;
    m_referenceOutput.reset();
    m_stats.registeredSprites = 0;
}

bool RendererCoordinator::syncDynamicUploads(std::string* error) {
    if (m_backend == nullptr || !m_backend->ready()) return true;

    if (m_lastStaticRevision != m_descriptors.staticRevision() ||
        m_backend->spriteCount() != m_descriptors.size()) {
        if (!m_backend->uploadStatic(m_descriptors.descriptors(), m_layout, error)) return false;
        m_lastStaticRevision = m_descriptors.staticRevision();
        ++m_stats.staticRevision;
    }

    if (m_dynamic.needsResync()) {
        // Full resynchronization: the delta stream was invalidated by an
        // overflow, so every dynamic record is re-sent before any delta.
        m_groupScratch.assign(kMaxGroupSlots, GroupCombinationState());
        m_colorScratch.assign(kMaxColorSlots, ColorChannelState());
        for (uint32_t slot = 0; slot < kMaxGroupSlots; ++slot) {
            if (const GroupCombinationState* g = m_dynamic.groupCombination(slot)) {
                m_groupScratch[slot] = *g;
            }
        }
        for (uint32_t slot = 0; slot < kMaxColorSlots; ++slot) {
            if (const ColorChannelState* c = m_dynamic.colorChannel(static_cast<uint16_t>(slot))) {
                m_colorScratch[slot] = *c;
            }
        }
        if (!m_backend->uploadGroups(m_groupScratch.data(), m_groupScratch.size(), 0,
                                     m_groupScratch.size(), error)) {
            return false;
        }
        if (!m_backend->uploadColors(m_colorScratch.data(), m_colorScratch.size(), 0,
                                     m_colorScratch.size(), error)) {
            return false;
        }
        m_dynamic.clearResync();
        return true;
    }

    std::vector<DynamicStateBridge::JournalEntry> updates;
    if (!m_dynamic.consumeUpdates(updates)) return true;

    uint32_t groupFirst = kMaxGroupSlots;
    uint32_t groupLast = 0;
    uint32_t colorFirst = kMaxColorSlots;
    uint32_t colorLast = 0;
    bool hasGroup = false;
    bool hasColor = false;
    for (const DynamicStateBridge::JournalEntry& entry : updates) {
        if (entry.kind == DynamicStateBridge::UpdateKind::GroupCombination &&
            entry.key < kMaxGroupSlots) {
            groupFirst = std::min(groupFirst, entry.key);
            groupLast = std::max(groupLast, entry.key);
            hasGroup = true;
        } else if (entry.kind == DynamicStateBridge::UpdateKind::ColorChannel &&
                   entry.key < kMaxColorSlots) {
            colorFirst = std::min(colorFirst, entry.key);
            colorLast = std::max(colorLast, entry.key);
            hasColor = true;
        }
        // Object overrides are not part of the GPU state in this build; those
        // sprites stay on the reference/vanilla path and are reported by
        // unsupportedSprites.
    }

    if (hasGroup) {
        const uint32_t count = groupLast - groupFirst + 1;
        // The backend indexes the source array by absolute slot (`first + i`),
        // so the scratch buffer must cover the whole range up to `first + count`.
        m_groupScratch.assign(static_cast<size_t>(groupFirst) + count, GroupCombinationState());
        for (uint32_t i = 0; i < count; ++i) {
            const GroupCombinationState* g = m_dynamic.groupCombination(groupFirst + i);
            m_groupScratch[static_cast<size_t>(groupFirst) + i] =
                g != nullptr ? *g : GroupCombinationState();
        }
        if (!m_backend->uploadGroups(m_groupScratch.data(), groupFirst + count, groupFirst,
                                     count, error)) {
            return false;
        }
    }
    if (hasColor) {
        const uint32_t count = colorLast - colorFirst + 1;
        m_colorScratch.assign(static_cast<size_t>(colorFirst) + count, ColorChannelState());
        for (uint32_t i = 0; i < count; ++i) {
            const ColorChannelState* c =
                m_dynamic.colorChannel(static_cast<uint16_t>(colorFirst + i));
            m_colorScratch[static_cast<size_t>(colorFirst) + i] =
                c != nullptr ? *c : ColorChannelState();
        }
        if (!m_backend->uploadColors(m_colorScratch.data(), colorFirst + count, colorFirst,
                                     count, error)) {
            return false;
        }
    }
    m_lastDynamicRevision = m_dynamic.dynamicRevision();
    return true;
}

bool RendererCoordinator::prepareScene(std::string* error) {
    m_layout = buildBatchLayout(m_descriptors);
    if (!m_layout.valid) {
        m_blocker = "BATCH LAYOUT OVERFLOW - SCENE TOO COMPLEX";
        m_scenePrepared = false;
        return false;
    }
    // Re-preparing (a new backend, newly bound textures) must not require an
    // illegal transition out of a prepared state, so ownership is returned to
    // vanilla first. That is always allowed and always safe.
    if (m_ownership != RenderOwnership::ReferenceValidation) {
        if (m_ownership != RenderOwnership::DescriptorPending) {
            transitionTo(RenderOwnership::VanillaOwned);
        }
        if (!transitionTo(RenderOwnership::DescriptorPending) ||
            !transitionTo(RenderOwnership::ReferenceValidation)) {
            m_blocker = "OWNERSHIP TRANSITION REFUSED";
            m_scenePrepared = false;
            return false;
        }
    }

    if (!syncDynamicUploads(error)) {
        m_blocker = "GPU UPLOAD FAILED";
        return false;
    }

    m_scenePrepared = true;
    m_stats.layoutBatches = static_cast<uint32_t>(m_layout.batches.size());
    m_stats.registeredSprites = static_cast<uint32_t>(m_registry.liveCount());
    if (!m_capability.probed) {
        m_blocker = "GPU CONTEXT NOT PROBED - VANILLA RENDERER";
    } else if (m_backend == nullptr) {
        m_blocker = "GPU BACKEND NOT ATTACHED - VANILLA RENDERER";
    } else if (!m_backend->ready()) {
        m_blocker = m_backend->statusText();
    } else if (!m_backend->texturesReady()) {
        m_blocker = "SPRITE-SHEET TEXTURES NOT BOUND - VANILLA RENDERER";
    } else {
        m_blocker.clear();
    }
    return true;
}

bool RendererCoordinator::onGroupCombinationChanged(uint32_t combinationId,
                                                    const GroupCombinationState& state) {
    const bool changed =
        m_dynamic.onGroupCombinationChanged(combinationId, state, m_generation);
    if (changed && m_backend != nullptr && m_backend->ready()) {
        std::string error;
        if (!syncDynamicUploads(&error)) {
            m_blocker = error.empty() ? "GPU UPLOAD FAILED" : error;
            m_scheduler.reset();
        }
    }
    m_stats.dynamicRevision = m_dynamic.dynamicRevision();
    return changed;
}

bool RendererCoordinator::onColorChannelChanged(uint16_t channel,
                                                const ColorChannelState& state) {
    const bool changed = m_dynamic.onColorChannelChanged(channel, state, m_generation);
    if (changed && m_backend != nullptr && m_backend->ready()) {
        std::string error;
        if (!syncDynamicUploads(&error)) {
            m_blocker = error.empty() ? "GPU UPLOAD FAILED" : error;
            m_scheduler.reset();
        }
    }
    m_stats.dynamicRevision = m_dynamic.dynamicRevision();
    return changed;
}

bool RendererCoordinator::onObjectChanged(uint32_t spriteId,
                                          const ObjectDynamicState& state) {
    return m_dynamic.onObjectChanged(spriteId, state, m_generation);
}

void RendererCoordinator::setCapability(const GpuCapability& capability) {
    m_capability = capability;
    if (!capability.computeUsable()) {
        m_blocker = capability.blockedReason.empty() ? "GPU COMPUTE UNAVAILABLE"
                                                     : capability.blockedReason;
    } else {
        m_blocker.clear();
    }
}

void RendererCoordinator::attachBackend(GlesComputeBackend* backend) {
    m_backend = backend;
    m_scheduler.reset();
}

bool RendererCoordinator::backendReady() const {
    return m_backend != nullptr && m_backend->ready();
}

const char* RendererCoordinator::backendStatusText() const {
    return m_backend != nullptr ? m_backend->statusText() : "GPU BACKEND NOT ATTACHED";
}

bool RendererCoordinator::evaluateReference(const CameraState& camera, SceneOutput& out) const {
    m_reference.render(m_descriptors, m_layout, m_dynamic, camera, out);
    // The parity gate compares the GPU output against THIS reference, so the
    // reference must be retained for the frame it belongs to.
    m_referenceOutput = out;
    return out.usable();
}

ParityResult RendererCoordinator::validateGpuOutput(const SceneOutput& gpu) {
    const ParityResult result = RenderParityChecker::compare(m_referenceOutput, gpu);
    ++m_stats.parityChecks;
    m_stats.hasParityResult = true;
    m_stats.parityPositionError = result.maxPositionError;
    m_stats.parityColorError = result.maxColorError;
    if (!result.passed()) {
        ++m_stats.parityFailures;
        m_blocker = result.reason.empty() ? "RENDER PARITY FAILED" : result.reason;
    }
    return result;
}

RendererCoordinator::FramePlan RendererCoordinator::planFrame(bool thermalConstrained) {
    ++m_stats.framesPlanned;
    FramePlan plan;

    if (!m_scenePrepared || !m_layout.valid || !m_dynamic.hasSession()) {
        plan.path = ExecutionPath::Vanilla;
        plan.ownership = m_ownership;
        plan.reason = "SCENE NOT PREPARED";
        reportVanillaFrame(plan.reason);
        return plan;
    }

    const bool backendUsable = config().gpuRendererEnabled && m_capability.computeUsable() &&
                               backendReady() && m_backend->texturesReady();

    SchedulerInput input;
    input.eligibleQuads = m_layout.entries.size();
    input.cpuCustomImplemented = config().cpuRendererEnabled;
    input.gpuAvailable = backendUsable;
    input.gpuPipelineReady = backendUsable &&
                             (m_ownership == RenderOwnership::ReferenceValidation ||
                              m_ownership == RenderOwnership::GpuPreparing ||
                              m_ownership == RenderOwnership::GpuOwned);
    input.thermalConstrained = thermalConstrained;
    input.resyncRequired = m_dynamic.needsResync();

    const ExecutionPath path = m_scheduler.decide(input);
    plan.path = path;
    plan.requiresReference = path == ExecutionPath::CpuCustom ||
                             (path == ExecutionPath::GpuCompute && config().validationMode);

    switch (path) {
        case ExecutionPath::GpuCompute: {
            if (!transitionTo(RenderOwnership::GpuPreparing)) {
                plan.path = ExecutionPath::Vanilla;
                plan.reason = "GPU OWNERSHIP TRANSITION REFUSED";
                reportVanillaFrame(plan.reason);
                return plan;
            }
            plan.requiresGpu = true;
            plan.reason = "GPU PIPELINE PREPARED";
            break;
        }
        case ExecutionPath::CpuCustom: {
            if (!transitionTo(RenderOwnership::CpuCustomOwned)) {
                plan.path = ExecutionPath::Vanilla;
                plan.reason = "CPU OWNERSHIP TRANSITION REFUSED";
                reportVanillaFrame(plan.reason);
                return plan;
            }
            plan.reason = "CPU CUSTOM RENDERER";
            break;
        }
        case ExecutionPath::Vanilla:
        default: {
            plan.reason = m_blocker.empty() ? "VANILLA RENDERER" : m_blocker.c_str();
            reportVanillaFrame("VANILLA RENDERER");
            break;
        }
    }
    plan.ownership = m_ownership;
    return plan;
}

void RendererCoordinator::reportGpuFrame(bool succeeded, const char* reason) {
    if (succeeded) {
        if (transitionTo(RenderOwnership::GpuOwned)) {
            ++m_stats.gpuFrames;
            m_blocker.clear();
            return;
        }
        ++m_stats.gpuFrameFailures;
        return;
    }
    ++m_stats.gpuFrameFailures;
    ++m_stats.fallbackFrames;
    transitionTo(RenderOwnership::FallbackThisFrame);
    m_blocker = reason != nullptr ? reason : "GPU FRAME FAILED - CPU FALLBACK";
}

void RendererCoordinator::reportCpuFrame() {
    ++m_stats.cpuFrames;
    transitionTo(RenderOwnership::CpuCustomOwned);
}

void RendererCoordinator::reportVanillaFrame(const char* reason) {
    ++m_stats.vanillaFrames;
    transitionTo(RenderOwnership::VanillaOwned);
    if (reason != nullptr && *reason != '\0' && m_blocker.empty()) m_blocker = reason;
}

RendererTier RendererCoordinator::activeTier() const {
    if (m_ownership == RenderOwnership::GpuOwned && m_capability.computeUsable()) {
        return m_capability.tier();
    }
    if (m_ownership == RenderOwnership::CpuCustomOwned) return RendererTier::CpuCustom;
    return RendererTier::Vanilla;
}

const char* RendererCoordinator::gpuExecutionStatus() const {
    if (m_ownership == RenderOwnership::GpuOwned) return "GPU RENDERER ACTIVE";
    if (m_ownership == RenderOwnership::GpuPreparing) return "PARTIAL GPU OWNERSHIP";
    if (m_ownership == RenderOwnership::FallbackThisFrame) return "CPU FALLBACK";
    if (m_stats.parityFailures > 0) return "VALIDATION FAILED";
    if (m_ownership == RenderOwnership::CpuCustomOwned) return "CPU CUSTOM RENDERER";
    if (m_capability.probed && !m_capability.computeUsable()) return "CONTEXT UNSUPPORTED";
    return "VANILLA RENDERER";
}

std::string RendererCoordinator::statusLine() const {
    std::string line = ownershipName(m_ownership);
    line += " | ";
    line += gpuExecutionStatus();
    if (!m_blocker.empty()) {
        line += " | ";
        line += m_blocker;
    }
    return line;
}

} // namespace renderer
} // namespace fleetapex
