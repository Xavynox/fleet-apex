#include "Engine/Renderer/BatchOwnership.hpp"

namespace fleetapex {
namespace renderer {

const char* batchOwnerId(BatchOwner owner) {
    switch (owner) {
        case BatchOwner::VanillaOwned: return "VANILLA_OWNED";
        case BatchOwner::ShadowOwned: return "SHADOW_OWNED";
        case BatchOwner::CustomOwned: return "CUSTOM_OWNED";
    }
    return "VANILLA_OWNED";
}

const char* batchOwnerName(BatchOwner owner) {
    switch (owner) {
        case BatchOwner::VanillaOwned: return "vanilla owned";
        case BatchOwner::ShadowOwned: return "shadow owned";
        case BatchOwner::CustomOwned: return "custom owned";
    }
    return "vanilla owned";
}

std::string describeRejectReasons(BatchRejectReason reasons) {
    if (reasons == BatchRejectReason::None) return std::string();
    struct Named {
        BatchRejectReason bit;
        const char* text;
    };
    static const Named kNames[] = {
        {BatchRejectReason::UnknownShader, "UNKNOWN SHADER"},
        {BatchRejectReason::UnknownTransform, "UNKNOWN TRANSFORM"},
        {BatchRejectReason::ClipOrStencil, "CLIPPING OR STENCIL"},
        {BatchRejectReason::InvalidTexture, "INVALID TEXTURE"},
        {BatchRejectReason::InvalidGeometry, "INVALID GEOMETRY"},
        {BatchRejectReason::UnsupportedBlend, "UNSUPPORTED BLEND"},
        {BatchRejectReason::ResourcesBusy, "RESOURCES BUSY"},
        {BatchRejectReason::MissingCapability, "MISSING CAPABILITY"},
        {BatchRejectReason::ContextLost, "CONTEXT LOST"},
        {BatchRejectReason::NotLevelGeometry, "NOT LEVEL GEOMETRY"},
        {BatchRejectReason::BatchTooLarge, "BATCH TOO LARGE"},
        {BatchRejectReason::ExperimentalGateOff, "EXPERIMENTAL GATE OFF"},
        {BatchRejectReason::AlreadyOwned, "ALREADY OWNED"},
        {BatchRejectReason::ShadowNotVerified, "SHADOW NOT VERIFIED"},
    };
    std::string out;
    for (const Named& named : kNames) {
        if (!hasReason(reasons, named.bit)) continue;
        if (!out.empty()) out += ", ";
        out += named.text;
    }
    return out;
}

BatchOwnershipDecision decideBatchOwnership(const BatchEligibility& eligibility) {
    BatchOwnershipDecision decision;
    BatchRejectReason reasons = BatchRejectReason::None;

    // Structural gates apply to BOTH non-vanilla owners: shadow and custom.
    if (eligibility.contextLost) reasons |= BatchRejectReason::ContextLost;
    if (!eligibility.capabilityProbed) reasons |= BatchRejectReason::MissingCapability;
    if (!eligibility.geometryValid) reasons |= BatchRejectReason::InvalidGeometry;
    if (!eligibility.transformKnown) reasons |= BatchRejectReason::UnknownTransform;
    if (!eligibility.textureValid) reasons |= BatchRejectReason::InvalidTexture;
    if (!eligibility.programKnown) reasons |= BatchRejectReason::UnknownShader;
    if (eligibility.clippingOrStencil) reasons |= BatchRejectReason::ClipOrStencil;
    if (eligibility.blendClass == BlendClass::Unknown) {
        reasons |= BatchRejectReason::UnsupportedBlend;
    }
    if (eligibility.quadCount == 0) reasons |= BatchRejectReason::InvalidGeometry;
    if (eligibility.quadCount > eligibility.maxQuads) reasons |= BatchRejectReason::BatchTooLarge;
    if (eligibility.category != BatchCategory::PlayLayerObjects &&
        eligibility.category != BatchCategory::PlayLayerBlending) {
        reasons |= BatchRejectReason::NotLevelGeometry;
    }

    if (reasons != BatchRejectReason::None) {
        decision.owner = BatchOwner::VanillaOwned;
        decision.reasons = reasons;
        return decision;
    }

    // Shadow rendering cannot change the visible frame, so it does not need the
    // custom gate. It does need a ready pipeline and free resources.
    if (!eligibility.shadowVerified && eligibility.resourceBusy) {
        decision.reasons = BatchRejectReason::ResourcesBusy;
        return decision;
    }
    if (!eligibility.pipelineReady) {
        decision.reasons = BatchRejectReason::ResourcesBusy;
        return decision;
    }

    // A custom draw replaces the visible submission, so it needs every gate,
    // including a PASSED shadow verification for this batch.
    if (!eligibility.shadowVerified) {
        decision.owner = BatchOwner::ShadowOwned;
        decision.reasons = BatchRejectReason::None;
        return decision;
    }
    if (!eligibility.customGateEnabled) {
        decision.owner = BatchOwner::ShadowOwned;
        decision.reasons = BatchRejectReason::ExperimentalGateOff;
        return decision;
    }

    decision.owner = BatchOwner::CustomOwned;
    decision.reasons = BatchRejectReason::None;
    return decision;
}

bool BatchOwnershipTable::claim(uint64_t batchId, uint64_t generation, BatchOwner owner,
                               BatchRejectReason* reason) {
    if (batchId == 0) {
        if (reason) *reason = BatchRejectReason::InvalidGeometry;
        ++m_refusals;
        return false;
    }

    Entry* free = nullptr;
    for (Entry& entry : m_entries) {
        if (entry.used && entry.batchId == batchId && entry.generation == generation) {
            // Exactly one owner. A second claim for the same batch is refused,
            // including a claim that repeats the current owner: the caller must
            // release first, so a double draw cannot be expressed.
            if (reason) *reason = BatchRejectReason::AlreadyOwned;
            ++m_refusals;
            return false;
        }
        if (!entry.used && free == nullptr) free = &entry;
    }
    if (free == nullptr) {
        if (reason) *reason = BatchRejectReason::ResourcesBusy;
        ++m_refusals;
        return false;
    }

    free->used = true;
    free->batchId = batchId;
    free->generation = generation;
    free->owner = owner;
    if (owner == BatchOwner::CustomOwned) ++m_customOwned;
    ++m_claims;
    if (reason) *reason = BatchRejectReason::None;
    return true;
}

void BatchOwnershipTable::release(uint64_t batchId, uint64_t generation) {
    for (Entry& entry : m_entries) {
        if (!entry.used || entry.batchId != batchId || entry.generation != generation) continue;
        if (entry.owner == BatchOwner::CustomOwned && m_customOwned > 0) --m_customOwned;
        entry = Entry();
        return;
    }
}

BatchOwner BatchOwnershipTable::ownerOf(uint64_t batchId, uint64_t generation) const {
    for (const Entry& entry : m_entries) {
        if (entry.used && entry.batchId == batchId && entry.generation == generation) {
            return entry.owner;
        }
    }
    return BatchOwner::VanillaOwned;
}

bool BatchOwnershipTable::exclusivelyOwned(uint64_t batchId, uint64_t generation) const {
    uint32_t matches = 0;
    BatchOwner owner = BatchOwner::VanillaOwned;
    for (const Entry& entry : m_entries) {
        if (!entry.used || entry.batchId != batchId || entry.generation != generation) continue;
        ++matches;
        owner = entry.owner;
    }
    return matches == 1 && owner != BatchOwner::VanillaOwned;
}

void BatchOwnershipTable::reset() {
    for (Entry& entry : m_entries) entry = Entry();
    m_customOwned = 0;
}

uint32_t BatchOwnershipTable::releaseStale(uint64_t currentGeneration) {
    uint32_t released = 0;
    for (Entry& entry : m_entries) {
        if (!entry.used || entry.generation == currentGeneration) continue;
        if (entry.owner == BatchOwner::CustomOwned && m_customOwned > 0) --m_customOwned;
        entry = Entry();
        ++released;
    }
    m_staleReleased += released;
    return released;
}

void BatchOwnershipTable::noteDraw(BatchOwner owner) {
    if (owner == BatchOwner::CustomOwned) {
        ++m_customDraws;
    } else if (owner == BatchOwner::ShadowOwned) {
        ++m_shadowDraws;
    }
}

} // namespace renderer
} // namespace fleetapex
