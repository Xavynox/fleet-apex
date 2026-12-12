#include "Engine/Renderer/BatchLayout.h"

#include <algorithm>

namespace fleetapex {
namespace renderer {
namespace {

struct Candidate {
    uint32_t spriteId;
    uint32_t descriptorIndex;
    int16_t zLayer;
    int16_t zOrder;
    BlendKind blend;
    uint16_t sheetId;
};

uint64_t sortKeyOf(const BatchKey& key) {
    // Layer is the primary grouping, then blending (opaque work before blended
    // work inside a layer, as the game does), then the sheet. The id is packed
    // so a consumer can verify the table is sorted without re-deriving it.
    return (static_cast<uint64_t>(static_cast<uint16_t>(key.zLayer + 64)) << 40) |
           (static_cast<uint64_t>(static_cast<uint8_t>(key.blend)) << 32) |
           (static_cast<uint64_t>(key.sheetId) << 16);
}

} // namespace

void BatchLayout::clear() {
    entries.clear();
    batches.clear();
    overflow = false;
    valid = false;
}

BatchLayout buildBatchLayout(const RenderDescriptorDatabase& descriptors,
                             size_t maxBatches) {
    BatchLayout layout;
    layout.buildCount = 1;
    layout.structuralRevision = descriptors.staticRevision();

    std::vector<Candidate> candidates;
    candidates.reserve(descriptors.size());
    for (uint32_t i = 0; i < descriptors.descriptors().size(); ++i) {
        const SpriteDescriptor& d = descriptors.descriptors()[i];
        candidates.push_back(Candidate{d.spriteId, i, d.zLayer, d.zOrder, d.blend, d.sheetId});
    }

    std::sort(candidates.begin(), candidates.end(),
              [](const Candidate& a, const Candidate& b) {
                  const BatchKey ka{a.zLayer, a.blend, a.sheetId};
                  const BatchKey kb{b.zLayer, b.blend, b.sheetId};
                  const uint64_t sa = sortKeyOf(ka);
                  const uint64_t sb = sortKeyOf(kb);
                  if (sa != sb) return sa < sb;
                  if (a.zOrder != b.zOrder) return a.zOrder < b.zOrder;
                  return a.spriteId < b.spriteId;
              });

    layout.entries.reserve(candidates.size());
    for (uint32_t i = 0; i < candidates.size(); ++i) {
        const Candidate& c = candidates[i];
        if (layout.batches.empty() ||
            layout.batches.back().key.zLayer != c.zLayer ||
            layout.batches.back().key.blend != c.blend ||
            layout.batches.back().key.sheetId != c.sheetId) {
            if (layout.batches.size() >= maxBatches) {
                layout.overflow = true;
                layout.entries.clear();
                layout.batches.clear();
                return layout;
            }
            BatchRange range;
            range.key = BatchKey{c.zLayer, c.blend, c.sheetId};
            range.sortKey = sortKeyOf(range.key);
            range.first = i;
            range.count = 0;
            range.maxZOrder = c.zOrder;
            layout.batches.push_back(range);
        }
        BatchRange& batch = layout.batches.back();
        ++batch.count;
        if (c.zOrder > batch.maxZOrder) batch.maxZOrder = c.zOrder;
        layout.entries.push_back(
            BatchOrderEntry{c.spriteId, c.descriptorIndex,
                            static_cast<uint32_t>(layout.batches.size() - 1), i});
    }

    layout.valid = !layout.overflow;
    return layout;
}

} // namespace renderer
} // namespace fleetapex
