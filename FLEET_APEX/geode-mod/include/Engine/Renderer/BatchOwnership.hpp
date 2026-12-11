/**
 * FLEET APEX v0.7.8 - per-batch ownership (Phase 5B)
 *
 * The frame-level `RenderOwnership` machine says who owns a frame. This table
 * says who owns ONE batch, and it enforces the rule that matters most:
 *
 *     a batch has exactly one authoritative renderer for the whole draw.
 *
 * The owner is chosen BEFORE the submission, never during it:
 *
 *     VANILLA_OWNED  the game's own atlas draw. The default. Always allowed.
 *     SHADOW_OWNED   FLEET renders an offscreen copy for verification only.
 *                    Vanilla still draws the visible frame.
 *     CUSTOM_OWNED   FLEET submits the visible draw for this batch INSTEAD of
 *                    vanilla. Experimental, off by default.
 *
 * A claim is refused, with a reason, when any fail-safe condition holds. A
 * refused claim leaves vanilla in charge; the table never transfers ownership
 * silently and never permits two owners.
 */

#ifndef FLEET_APEX_BATCH_OWNERSHIP_HPP
#define FLEET_APEX_BATCH_OWNERSHIP_HPP

#include "Engine/Renderer/CocosBatchAdapter.hpp"

#include <cstdint>
#include <string>

namespace fleetapex {
namespace renderer {

enum class BatchOwner : uint8_t { VanillaOwned = 0, ShadowOwned = 1, CustomOwned = 2 };

const char* batchOwnerId(BatchOwner owner);
const char* batchOwnerName(BatchOwner owner);

/// Every reason a custom draw can be refused. Values are bits so one claim can
/// report all of them.
enum class BatchRejectReason : uint32_t {
    None = 0,
    UnknownShader = 1u << 0,
    UnknownTransform = 1u << 1,
    ClipOrStencil = 1u << 2,
    InvalidTexture = 1u << 3,
    InvalidGeometry = 1u << 4,
    UnsupportedBlend = 1u << 5,
    ResourcesBusy = 1u << 6,
    MissingCapability = 1u << 7,
    ContextLost = 1u << 8,
    NotLevelGeometry = 1u << 9,
    BatchTooLarge = 1u << 10,
    ExperimentalGateOff = 1u << 11,
    AlreadyOwned = 1u << 12,
    ShadowNotVerified = 1u << 13
};

inline BatchRejectReason operator|(BatchRejectReason a, BatchRejectReason b) {
    return static_cast<BatchRejectReason>(static_cast<uint32_t>(a) | static_cast<uint32_t>(b));
}
inline BatchRejectReason& operator|=(BatchRejectReason& a, BatchRejectReason b) {
    a = a | b;
    return a;
}
inline bool hasReason(BatchRejectReason set, BatchRejectReason bit) {
    return (static_cast<uint32_t>(set) & static_cast<uint32_t>(bit)) != 0;
}

/// Human-readable list of the reasons set, e.g. "UNKNOWN SHADER, INVALID TEXTURE".
std::string describeRejectReasons(BatchRejectReason reasons);

/// Inputs to the eligibility decision. The caller fills every field from a real
/// observation; nothing here is inferred from a GPU name.
struct BatchEligibility {
    BatchCategory category = BatchCategory::Unknown;
    bool shadowVerified = false;
    bool customGateEnabled = false;
    bool capabilityProbed = false;
    bool pipelineReady = false;
    bool resourceBusy = false;
    bool contextLost = false;
    bool geometryValid = false;
    bool transformKnown = false;
    bool textureValid = false;
    bool programKnown = false;
    bool clippingOrStencil = false;
    BlendClass blendClass = BlendClass::Unknown;
    uint32_t quadCount = 0;
    uint32_t maxQuads = kMaxCocosQuadsPerBatch;
};

/// Decide the owner for one batch. `CustomOwned` requires every gate; a single
/// missing input refuses it. `ShadowOwned` requires the same validity gates but
/// not the custom gate, because a shadow draw cannot change the visible frame.
struct BatchOwnershipDecision {
    BatchOwner owner = BatchOwner::VanillaOwned;
    BatchRejectReason reasons = BatchRejectReason::None;
    bool customAllowed() const { return owner == BatchOwner::CustomOwned; }
    bool shadowAllowed() const { return owner == BatchOwner::ShadowOwned; }
};

BatchOwnershipDecision decideBatchOwnership(const BatchEligibility& eligibility);

/// Bounded table of the batches this session has claimed. One slot per batch id
/// and generation; a recycled id with a new generation is a new batch.
class BatchOwnershipTable {
public:
    static constexpr size_t kMaxTrackedBatches = 32;

    /// Claim `batchId` for `owner`. Refused when another owner already holds
    /// this exact id+generation, or when the table is full.
    bool claim(uint64_t batchId, uint64_t generation, BatchOwner owner, BatchRejectReason* reason);

    /// Release a claim, returning the batch to vanilla.
    void release(uint64_t batchId, uint64_t generation);

    /// The current owner. A batch that was never claimed is VANILLA_OWNED.
    BatchOwner ownerOf(uint64_t batchId, uint64_t generation) const;

    /// True when exactly one non-vanilla owner holds the batch.
    bool exclusivelyOwned(uint64_t batchId, uint64_t generation) const;

    void reset();

    /// Release every claim whose generation is not `currentGeneration`
    /// (v0.7.8.1). A scene change, a level exit or a context change retires a
    /// whole generation of batches; without this the 32 slots would fill with
    /// claims that can never be drawn again, and a real claim would be refused
    /// as RESOURCES BUSY. Returns the number of entries released.
    uint32_t releaseStale(uint64_t currentGeneration);

    /// Entries released by `releaseStale()`.
    uint64_t staleReleased() const { return m_staleReleased; }

    uint64_t claims() const { return m_claims; }
    uint64_t refusals() const { return m_refusals; }
    uint64_t customDraws() const { return m_customDraws; }
    uint64_t shadowDraws() const { return m_shadowDraws; }
    /// Number of custom-owned batches. The expansion strategy uses it to stay at
    /// one batch until that batch is verified.
    uint32_t customOwnedCount() const { return m_customOwned; }

private:
    struct Entry {
        uint64_t batchId = 0;
        uint64_t generation = 0;
        BatchOwner owner = BatchOwner::VanillaOwned;
        bool used = false;
    };

    Entry m_entries[kMaxTrackedBatches] = {};
    uint32_t m_customOwned = 0;
    uint64_t m_claims = 0;
    uint64_t m_refusals = 0;
    uint64_t m_customDraws = 0;
    uint64_t m_shadowDraws = 0;
    uint64_t m_staleReleased = 0;

public:
    void noteDraw(BatchOwner owner);
};

} // namespace renderer
} // namespace fleetapex

#endif // FLEET_APEX_BATCH_OWNERSHIP_HPP
