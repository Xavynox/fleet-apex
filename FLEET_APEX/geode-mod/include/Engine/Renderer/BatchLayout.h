/**
 * FLEET APEX v0.7.8 - BatchLayout
 *
 * The single source of draw order. It turns the static descriptor set into a
 * stable, ordered list of sprites plus contiguous batch ranges, grouped by
 * (z-layer, blending, sprite-sheet).
 *
 * ---------------------------------------------------------------------------
 * WHY THIS EXISTS
 * ---------------------------------------------------------------------------
 * Ordering must not be rebuilt every frame and must not depend on atomics.
 * Position, opacity, colour, rotation and camera changes cannot affect this
 * layout: they change values inside a fixed slot. Only a STRUCTURAL change
 * (sprite added/removed, z placement, blending category, sheet, geometry)
 * rebuilds it, and the rebuild is explicit (`structuralRevision`).
 *
 * The CPU reference and the GPU backend both consume this layout, so their
 * output orders are identical by construction, not by coincidence.
 */

#ifndef FLEET_APEX_BATCH_LAYOUT_H
#define FLEET_APEX_BATCH_LAYOUT_H

#include "Engine/Renderer/RenderDescriptorDatabase.h"
#include "Engine/Renderer/RenderTypes.h"

#include <cstdint>
#include <vector>

namespace fleetapex {
namespace renderer {

struct BatchKey {
    int16_t zLayer = 0;
    BlendKind blend = BlendKind::Alpha;
    uint16_t sheetId = 0;
};

struct BatchRange {
    BatchKey key;
    /// Total order key, so a consumer can verify the table is sorted.
    uint64_t sortKey = 0;
    /// Range into the ordered entry list.
    uint32_t first = 0;
    uint32_t count = 0;
    /// Highest z-order inside the batch (diagnostics only).
    int16_t maxZOrder = 0;
};

struct BatchOrderEntry {
    uint32_t spriteId = 0;
    /// Index of the descriptor in the database at build time. It is kept only
    /// for diagnostics; lookups go through the sprite id.
    uint32_t descriptorIndex = 0;
    uint32_t batchIndex = 0;
    /// Position in the total order. Must equal this entry's index.
    uint32_t order = 0;
};

struct BatchLayout {
    std::vector<BatchOrderEntry> entries;
    std::vector<BatchRange> batches;
    uint32_t structuralRevision = 0;
    /// Rebuilds performed, including rejected ones (diagnostics).
    uint32_t buildCount = 0;
    /// True when the sprite or batch bound was hit. The layout is then marked
    /// invalid and MUST NOT be drawn; a partial order is not acceptable.
    bool overflow = false;
    bool valid = false;

    void clear();
    uint64_t totalQuads() const { return static_cast<uint64_t>(entries.size()); }
};

/// Build the layout from the current descriptor set. Deterministic: identical
/// descriptors produce an identical layout regardless of insertion order.
BatchLayout buildBatchLayout(const RenderDescriptorDatabase& descriptors,
                             size_t maxBatches = kMaxBatches);

} // namespace renderer
} // namespace fleetapex

#endif // FLEET_APEX_BATCH_LAYOUT_H
