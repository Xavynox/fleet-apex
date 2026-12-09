/**
 * FLEET APEX v0.7.8 - RenderDescriptorDatabase
 *
 * Immutable or slowly changing per-sprite rendering data: geometry, texture
 * rectangle, sprite-sheet id, Z placement, blending, colour-channel ids and the
 * starting transform. It never contains a CPU pointer, so the same record can be
 * serialized into an SSBO without translation.
 *
 * A write validates first and rejects the record together with a reason. A
 * rejected record is never stored partially, so the GPU can never be fed a
 * descriptor that was only half accepted.
 */

#ifndef FLEET_APEX_RENDER_DESCRIPTOR_DATABASE_H
#define FLEET_APEX_RENDER_DESCRIPTOR_DATABASE_H

#include "RenderTypes.h"

#include <cstdint>
#include <string>
#include <unordered_map>
#include <vector>

namespace fleetapex {
namespace renderer {

struct SpriteDescriptor {
    uint32_t spriteId = 0;
    uint32_t parentObjectId = 0;
    /// Bumped when a game object with the same numeric id is recreated.
    uint32_t objectGeneration = 0;
    SpriteKind kind = SpriteKind::Base;

    /// Sprite-sheet slot, not a texture name. 0 is reserved for "unknown".
    uint16_t sheetId = 0;
    /// Atlas rectangle in texels.
    Rect textureRect{};
    /// Base quad in object space: corner plus size.
    Vec2 quadOrigin{0.f, 0.f};
    Vec2 quadSize{0.f, 0.f};
    /// Extra offset applied after the quad is built, in object space.
    Vec2 offset{0.f, 0.f};
    /// Anchor inside the quad, 0..1.
    Vec2 anchor{0.5f, 0.5f};
    /// Position of the sprite inside the parent object.
    Vec2 startPosition{0.f, 0.f};
    float startRotationRadians = 0.f;
    float startScaleX = 1.f;
    float startScaleY = 1.f;
    bool mirroredX = false;
    bool mirroredY = false;

    uint16_t baseColorChannel = 0;
    uint16_t detailColorChannel = 0;
    /// Key into the group-combination table. 0 means "no groups": a static
    /// sprite that is never transformed by a trigger.
    uint32_t groupCombinationId = 0;

    int16_t zLayer = 0;
    int16_t zOrder = 0;
    BlendKind blend = BlendKind::Alpha;

    /// Set by the database on every accepted write.
    uint32_t revision = 0;

    /// True when every field is inside the documented range and finite.
    bool structurallyValid() const;
};

class RenderDescriptorDatabase {
public:
    explicit RenderDescriptorDatabase(size_t capacity = kMaxDescriptors);

    /// Validate and store. Returns false and leaves the database unchanged when
    /// the descriptor is invalid or the database is full.
    bool set(const SpriteDescriptor& descriptor, std::string* error = nullptr);

    const SpriteDescriptor* find(uint32_t spriteId) const;
    bool remove(uint32_t spriteId);
    void clear();

    size_t size() const { return m_records.size(); }
    size_t capacity() const { return m_capacity; }
    bool full() const { return m_records.size() >= m_capacity; }

    /// Monotonic revision of the static data set. The backend uploads static
    /// data only when this value changed.
    uint32_t staticRevision() const { return m_staticRevision; }
    uint64_t writesAccepted() const { return m_writes; }
    uint64_t writesRejected() const { return m_rejections; }
    uint64_t overflowRejections() const { return m_overflows; }

    /// Empty when the descriptor is acceptable; otherwise a short reason.
    static std::string validate(const SpriteDescriptor& descriptor);

    /// A stable, explicit copy for the reference renderer and for uploads.
    const std::vector<SpriteDescriptor>& descriptors() const { return m_records; }

    static uint32_t schemaVersion() { return kDescriptorSchemaVersion; }

private:
    size_t m_capacity;
    std::vector<SpriteDescriptor> m_records;
    std::unordered_map<uint32_t, size_t> m_indexById;
    uint32_t m_staticRevision = 0;
    uint64_t m_writes = 0;
    uint64_t m_rejections = 0;
    uint64_t m_overflows = 0;
};

} // namespace renderer
} // namespace fleetapex

#endif // FLEET_APEX_RENDER_DESCRIPTOR_DATABASE_H
