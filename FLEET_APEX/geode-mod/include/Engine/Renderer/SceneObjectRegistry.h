/**
 * FLEET APEX v0.7.8 - SceneObjectRegistry
 *
 * Maps a game-side object identity to a stable handle. The handle encodes a
 * slot index AND a generation, so a slot that is freed and reused for a new
 * object produces a DIFFERENT handle. Code that kept the old handle therefore
 * gets a failed lookup instead of silently reading the new object's data.
 *
 * There are no game pointers here: the caller supplies plain numeric ids.
 */

#ifndef FLEET_APEX_SCENE_OBJECT_REGISTRY_H
#define FLEET_APEX_SCENE_OBJECT_REGISTRY_H

#include "RenderTypes.h"

#include <cstdint>
#include <unordered_map>
#include <vector>

namespace fleetapex {
namespace renderer {

class SceneObjectRegistry {
public:
    struct Slot {
        uint32_t externalId = 0;
        uint32_t spriteId = 0;
        uint32_t generation = 0;
        bool live = false;
    };

    explicit SceneObjectRegistry(size_t capacity = kMaxRegisteredObjects) {
        m_capacity = capacity == 0 ? kMaxRegisteredObjects : capacity;
        // A handle carries 20 bits of index, so a larger capacity could never
        // be addressed and is clamped instead of silently aliasing slots.
        if (m_capacity > static_cast<size_t>(kHandleIndexMask) + 1u) {
            m_capacity = static_cast<size_t>(kHandleIndexMask) + 1u;
        }
        m_slots.resize(m_capacity);
        m_free.reserve(64);
    }

    /// Register an object. Returns 0 for a rejected request: a zero external id
    /// has no identity, a duplicate must not replace the first registration,
    /// and a full registry must not evict a live object.
    uint32_t add(uint32_t externalId, uint32_t spriteId) {
        if (externalId == 0) {
            ++m_rejectedInvalid;
            return kInvalidHandle;
        }
        if (m_externalToIndex.find(externalId) != m_externalToIndex.end()) {
            ++m_rejectedDuplicate;
            return kInvalidHandle;
        }

        size_t index = 0;
        if (!m_free.empty()) {
            index = m_free.back();
            m_free.pop_back();
        } else if (m_nextIndex < m_capacity) {
            index = m_nextIndex++;
        } else {
            ++m_rejectedFull;
            return kInvalidHandle;
        }

        Slot& slot = m_slots[index];
        // A reused slot always gets a new generation. The parity of the flip is
        // irrelevant; the requirement is that it changes.
        if (slot.generation == 0) slot.generation = 1;
        slot.externalId = externalId;
        slot.spriteId = spriteId;
        slot.live = true;
        m_externalToIndex.emplace(externalId, static_cast<uint32_t>(index));
        ++m_live;

        return static_cast<uint32_t>(index) |
               ((slot.generation & kHandleGenerationMask) << kHandleGenerationShift);
    }

    /// True only when the handle names a live slot with the same generation.
    bool contains(uint32_t handle) const { return lookup(handle) != nullptr; }

    /// The live slot for this handle, or nullptr. Never returns a stale slot.
    const Slot* lookup(uint32_t handle) const {
        const uint32_t index = handle & kHandleIndexMask;
        const uint32_t generation = (handle >> kHandleGenerationShift) & kHandleGenerationMask;
        if (handle == kInvalidHandle || index >= m_slots.size()) return nullptr;
        const Slot& slot = m_slots[index];
        if (!slot.live || slot.generation != generation) return nullptr;
        return &slot;
    }

    /// Remove by handle. A stale handle is refused, so it cannot delete the new
    /// object that happens to occupy the same slot.
    bool remove(uint32_t handle) {
        const uint32_t index = handle & kHandleIndexMask;
        const uint32_t generation = (handle >> kHandleGenerationShift) & kHandleGenerationMask;
        if (handle == kInvalidHandle || index >= m_slots.size()) return false;
        Slot& slot = m_slots[index];
        if (!slot.live || slot.generation != generation) {
            ++m_rejectedStale;
            return false;
        }
        m_externalToIndex.erase(slot.externalId);
        slot.live = false;
        slot.externalId = 0;
        slot.spriteId = 0;
        slot.generation = (slot.generation + 1) & kHandleGenerationMask;
        if (slot.generation == 0) slot.generation = 1;
        m_free.push_back(index);
        --m_live;
        return true;
    }

    /// Find the current handle for an external id, or 0.
    uint32_t handleFor(uint32_t externalId) const {
        const auto it = m_externalToIndex.find(externalId);
        if (it == m_externalToIndex.end()) return kInvalidHandle;
        const Slot& slot = m_slots[it->second];
        if (!slot.live) return kInvalidHandle;
        return it->second |
               ((slot.generation & kHandleGenerationMask) << kHandleGenerationShift);
    }

    /// A new level generation: every handle becomes invalid at once, and slot
    /// generations advance so a handle from the old level can never match.
    void invalidateAll() {
        for (Slot& slot : m_slots) {
            if (slot.live) {
                slot.live = false;
                slot.externalId = 0;
                slot.spriteId = 0;
            }
            slot.generation = (slot.generation + 1) & kHandleGenerationMask;
            if (slot.generation == 0) slot.generation = 1;
        }
        m_externalToIndex.clear();
        m_free.clear();
        m_nextIndex = 0;
        m_live = 0;
        ++m_epoch;
    }

    size_t liveCount() const { return m_live; }
    size_t capacity() const { return m_capacity; }
    uint32_t epoch() const { return m_epoch; }
    uint64_t duplicateRejections() const { return m_rejectedDuplicate; }
    uint64_t invalidRejections() const { return m_rejectedInvalid; }
    uint64_t fullRejections() const { return m_rejectedFull; }
    uint64_t staleRejections() const { return m_rejectedStale; }

private:
    size_t m_capacity = 0;
    std::vector<Slot> m_slots;
    std::unordered_map<uint32_t, uint32_t> m_externalToIndex;
    std::vector<size_t> m_free;
    size_t m_nextIndex = 0;
    size_t m_live = 0;
    uint32_t m_epoch = 0;
    uint64_t m_rejectedDuplicate = 0;
    uint64_t m_rejectedInvalid = 0;
    uint64_t m_rejectedFull = 0;
    uint64_t m_rejectedStale = 0;
};

} // namespace renderer
} // namespace fleetapex

#endif // FLEET_APEX_SCENE_OBJECT_REGISTRY_H
