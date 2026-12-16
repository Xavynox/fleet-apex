/**
 * FLEET APEX v0.7.8 - DynamicStateBridge
 *
 * Translates authoritative game state changes into compact render-state
 * updates. The game stays the source of truth: this class only records what it
 * was told, and never derives gameplay state.
 *
 * ---------------------------------------------------------------------------
 * INCREMENTAL UPDATES
 * ---------------------------------------------------------------------------
 * Every accepted change appends ONE journal entry and bumps that entry's
 * revision. A repeated value is a no-op: no revision, no entry, no upload.
 *
 * The journal is bounded. When it overflows, the bridge:
 *   1. reports the overflow,
 *   2. clears the journal and marks the whole dynamic state for resync,
 *   3. refuses to hand out a partial batch,
 * so a partially updated scene can never be uploaded or drawn. The caller must
 * keep the vanilla path until resynchronization completes.
 *
 * Stale events are rejected: every event carries the session generation it was
 * produced for, and an event from an older level can never modify the current
 * one.
 */

#ifndef FLEET_APEX_DYNAMIC_STATE_BRIDGE_H
#define FLEET_APEX_DYNAMIC_STATE_BRIDGE_H

#include "RenderTypes.h"

#include <cstdint>
#include <unordered_map>
#include <vector>

namespace fleetapex {
namespace renderer {

/// Visual state produced by a group combination (move/rotate/scale/colour
/// triggers already evaluated by the game). Geometry Dash's composition rules
/// are NOT reproduced here; the bridge consumes the result the game reports.
struct GroupCombinationState {
    Mat2x3 transform;
    float opacity = 1.f;
    Color tint;
    bool visible = true;
    uint32_t revision = 0;
};

struct ColorChannelState {
    Color color;
    float opacity = 1.f;
    /// 0 = unchanged. Values outside [-1, 1] are clamped by the consumer.
    float hueShift = 0.f;
    float saturationMultiplier = 1.f;
    float brightnessMultiplier = 1.f;
    uint32_t revision = 0;
};

struct ObjectDynamicState {
    Mat2x3 transform;
    float opacity = 1.f;
    bool visible = true;
    uint32_t groupCombinationId = 0;
    uint16_t baseColorChannel = 0;
    uint16_t detailColorChannel = 0;
    uint32_t revision = 0;
};

class DynamicStateBridge {
public:
    enum class UpdateKind : uint8_t {
        GroupCombination = 0,
        ColorChannel = 1,
        Object = 2
    };

    struct JournalEntry {
        UpdateKind kind = UpdateKind::GroupCombination;
        uint32_t key = 0;
        uint32_t revision = 0;
    };

    explicit DynamicStateBridge(size_t journalCapacity = kMaxUpdateJournal)
        : m_journalCapacity(journalCapacity == 0 ? kMaxUpdateJournal : journalCapacity) {}

    /// A new level session. Every previous value is dropped and a stale event
    /// from the old session can no longer be applied.
    void beginSession(uint64_t sessionGeneration);
    void endSession();

    uint64_t sessionGeneration() const { return m_sessionGeneration; }
    bool hasSession() const { return m_sessionActive; }

    /// Apply a group-combination change. Returns true only when the value
    /// actually changed and the event belongs to the current session.
    bool onGroupCombinationChanged(uint32_t combinationId, const GroupCombinationState& state,
                                   uint64_t eventGeneration);
    bool onColorChannelChanged(uint16_t channel, const ColorChannelState& state,
                               uint64_t eventGeneration);
    bool onObjectChanged(uint32_t spriteId, const ObjectDynamicState& state,
                         uint64_t eventGeneration);

    const GroupCombinationState* groupCombination(uint32_t combinationId) const;
    const ColorChannelState* colorChannel(uint16_t channel) const;
    const ObjectDynamicState* object(uint32_t spriteId) const;

    /// All journal entries since the last consume. Empty while a resync is
    /// pending, because a partial batch must never be uploaded.
    const std::vector<JournalEntry>& pendingUpdates() const { return m_pending; }
    bool hasPendingUpdates() const { return !m_pending.empty(); }

    /// Take the pending entries for an upload. The caller gets a copy, so the
    /// bridge is free to record new changes immediately afterwards.
    ///
    /// Returns false when a full resynchronization is required; the caller then
    /// uploads the complete dynamic state (or keeps vanilla) instead of a delta.
    bool consumeUpdates(std::vector<JournalEntry>& out);

    /// True when an overflow invalidated the delta stream. While set, the
    /// caller must resynchronize before trusting any delta.
    bool needsResync() const { return m_needsResync; }
    /// Force a full resynchronization, e.g. after a GL context replacement
    /// where the new backend has no dynamic buffers yet.
    void requireResync() {
        m_pending.clear();
        m_needsResync = true;
    }
    void clearResync();

    uint64_t overflowCount() const { return m_overflowCount; }
    uint64_t staleEventCount() const { return m_staleEvents; }
    uint64_t acceptedChanges() const { return m_accepted; }
    uint64_t rejectedChanges() const { return m_rejected; }
    size_t journalCapacity() const { return m_journalCapacity; }

    uint32_t dynamicRevision() const { return m_dynamicRevision; }
    size_t groupCount() const { return m_groups.size(); }
    size_t colorCount() const { return m_colors.size(); }
    size_t objectCount() const { return m_objects.size(); }

    /// Bounded storage guard: the number of tracked records cannot grow past
    /// the descriptor budget. A request past the budget is rejected, never
    /// silently dropped.
    void setRecordLimit(size_t limit) { m_recordLimit = limit == 0 ? kMaxDescriptors : limit; }
    size_t recordLimit() const { return m_recordLimit; }

private:
    bool append(UpdateKind kind, uint32_t key, uint32_t revision);
    bool accepts(uint64_t eventGeneration) const;

    uint64_t m_sessionGeneration = 0;
    bool m_sessionActive = false;
    size_t m_journalCapacity;
    size_t m_recordLimit = kMaxDescriptors;

    std::unordered_map<uint32_t, GroupCombinationState> m_groups;
    std::unordered_map<uint16_t, ColorChannelState> m_colors;
    std::unordered_map<uint32_t, ObjectDynamicState> m_objects;

    std::vector<JournalEntry> m_pending;
    bool m_needsResync = false;
    uint64_t m_overflowCount = 0;
    uint64_t m_staleEvents = 0;
    uint64_t m_accepted = 0;
    uint64_t m_rejected = 0;
    uint32_t m_dynamicRevision = 0;
};

} // namespace renderer
} // namespace fleetapex

#endif // FLEET_APEX_DYNAMIC_STATE_BRIDGE_H
