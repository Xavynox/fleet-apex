/**
 * FLEET APEX v0.7.8 - CPU reference renderer
 *
 * Consumes the descriptor set, the dynamic state and the frozen BatchLayout,
 * and produces the exact visible sprite sequence, batch ranges and colours that
 * the GPU pipeline must reproduce. It is the correctness anchor: every GPU pass
 * is compared against this output (docs/V0.7.8_RENDER_PARITY_MATRIX.md).
 *
 * ---------------------------------------------------------------------------
 * ORDERING CONTRACT
 * ---------------------------------------------------------------------------
 * Sprites are visited in BatchLayout order, which is a total order by
 * (z-layer, blending, sprite-sheet, z-order, sprite id). It does not depend on
 * insertion history, hash iteration or atomic execution. Compaction must
 * preserve this sequence exactly.
 *
 * ---------------------------------------------------------------------------
 * FAIL-OPEN RULES
 * ---------------------------------------------------------------------------
 * A sprite is culled only when its conservative world bounds are valid, finite
 * and provably outside the camera rectangle plus the margin. A missing dynamic
 * record, a non-finite transform, an unset camera or a stale layout keeps the
 * sprite visible / marks the output unusable. The renderer never writes gameplay
 * state and never culls uncertain bounds.
 */

#ifndef FLEET_APEX_CPU_REFERENCE_RENDERER_H
#define FLEET_APEX_CPU_REFERENCE_RENDERER_H

#include "Engine/Renderer/BatchLayout.h"
#include "Engine/Renderer/DynamicStateBridge.h"
#include "Engine/Renderer/RenderDescriptorDatabase.h"
#include "Engine/Renderer/RenderTypes.h"

#include <cstdint>
#include <vector>

namespace fleetapex {
namespace renderer {

struct RenderInstance {
    uint32_t spriteId = 0;
    /// Position of this sprite in the laid-out order, so a compaction parity
    /// check can prove the order survived.
    uint32_t stableIndex = 0;
    uint32_t batchIndex = 0;
    SpriteKind kind = SpriteKind::Base;
    uint16_t sheetId = 0;
    BlendKind blend = BlendKind::Alpha;
    int16_t zLayer = 0;
    int16_t zOrder = 0;
    Mat2x3 world;
    Vec2 corners[4]{};
    Rect bounds{};
    Color color;
    uint32_t descriptorRevision = 0;
};

struct RenderBatch {
    uint16_t sheetId = 0;
    BlendKind blend = BlendKind::Alpha;
    int16_t zLayer = 0;
    /// Range into the compacted instance array.
    uint32_t first = 0;
    uint32_t count = 0;
    uint64_t key = 0;
};

struct SceneOutput {
    std::vector<RenderInstance> instances;
    std::vector<RenderBatch> batches;

    uint32_t candidates = 0;
    uint32_t culled = 0;
    uint32_t visible = 0;
    /// True when the output could not represent the scene (instance bound,
    /// stale layout or a batch bound). The output is NOT a partial draw list.
    bool overflow = false;
    /// True when the camera record was unusable, so culling was skipped.
    bool cullSkipped = false;
    bool batchOverflow = false;

    bool usable() const { return !overflow && !batchOverflow; }
    void reset();
};

class CpuReferenceRenderer {
public:
    explicit CpuReferenceRenderer(size_t maxInstances = kMaxDescriptors,
                                  size_t maxBatches = kMaxBatches)
        : m_maxInstances(maxInstances == 0 ? kMaxDescriptors : maxInstances),
          m_maxBatches(maxBatches == 0 ? kMaxBatches : maxBatches) {}

    /// Evaluate the scene. Deterministic for identical input. A layout that is
    /// invalid or built from a different descriptor revision marks the output
    /// unusable instead of drawing a stale order.
    void render(const RenderDescriptorDatabase& descriptors, const BatchLayout& layout,
                const DynamicStateBridge& dynamic, const CameraState& camera,
                SceneOutput& out) const;

    /// Conservative visibility test. Fails open.
    static bool isVisible(const Rect& worldBounds, const CameraState& camera);

    /// The sprite's full world transform. `outKnown` is false when the result is
    /// not finite, in which case the caller must keep the vanilla path.
    static Mat2x3 worldTransform(const SpriteDescriptor& descriptor,
                                 const ObjectDynamicState* object,
                                 const GroupCombinationState* group, bool* outKnown);

    /// Final colour for one sprite before the group tint/opacity are applied.
    static Color resolveColor(const SpriteDescriptor& descriptor,
                              const ObjectDynamicState* object,
                              const ColorChannelState* baseChannel,
                              const ColorChannelState* detailChannel);

    size_t maxInstances() const { return m_maxInstances; }
    size_t maxBatches() const { return m_maxBatches; }

private:
    size_t m_maxInstances;
    size_t m_maxBatches;
};

} // namespace renderer
} // namespace fleetapex

#endif // FLEET_APEX_CPU_REFERENCE_RENDERER_H
