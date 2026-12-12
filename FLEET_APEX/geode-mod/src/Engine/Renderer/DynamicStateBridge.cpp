#include "Engine/Renderer/DynamicStateBridge.h"

namespace fleetapex {
namespace renderer {
namespace {

bool same(const Mat2x3& a, const Mat2x3& b) {
    return a.a == b.a && a.b == b.b && a.c == b.c && a.d == b.d && a.tx == b.tx &&
           a.ty == b.ty;
}

bool same(const Color& a, const Color& b) {
    return a.r == b.r && a.g == b.g && a.b == b.b && a.a == b.a;
}

bool same(const GroupCombinationState& a, const GroupCombinationState& b) {
    return same(a.transform, b.transform) && a.opacity == b.opacity && same(a.tint, b.tint) &&
           a.visible == b.visible;
}

bool same(const ColorChannelState& a, const ColorChannelState& b) {
    return same(a.color, b.color) && a.opacity == b.opacity && a.hueShift == b.hueShift &&
           a.saturationMultiplier == b.saturationMultiplier &&
           a.brightnessMultiplier == b.brightnessMultiplier;
}

bool same(const ObjectDynamicState& a, const ObjectDynamicState& b) {
    return same(a.transform, b.transform) && a.opacity == b.opacity &&
           a.visible == b.visible && a.groupCombinationId == b.groupCombinationId &&
           a.baseColorChannel == b.baseColorChannel &&
           a.detailColorChannel == b.detailColorChannel;
}

} // namespace

void DynamicStateBridge::beginSession(uint64_t sessionGeneration) {
    m_sessionGeneration = sessionGeneration;
    m_sessionActive = true;
    m_groups.clear();
    m_colors.clear();
    m_objects.clear();
    m_pending.clear();
    m_needsResync = false;
    m_overflowCount = 0;
    m_staleEvents = 0;
    m_accepted = 0;
    m_rejected = 0;
    m_dynamicRevision = 0;
}

void DynamicStateBridge::endSession() {
    m_sessionActive = false;
    m_groups.clear();
    m_colors.clear();
    m_objects.clear();
    m_pending.clear();
    m_needsResync = false;
}

bool DynamicStateBridge::accepts(uint64_t eventGeneration) const {
    return m_sessionActive && eventGeneration == m_sessionGeneration;
}

bool DynamicStateBridge::append(UpdateKind kind, uint32_t key, uint32_t revision) {
    if (m_needsResync) {
        // A delta after an overflow cannot be trusted: the consumer has not
        // resynchronized yet. Report the change as rejected rather than
        // building a batch that would skip earlier lost changes.
        ++m_rejected;
        return false;
    }

    ++m_dynamicRevision;

    if (m_pending.size() >= m_journalCapacity) {
        ++m_overflowCount;
        m_pending.clear();
        m_needsResync = true;
        ++m_rejected;
        return false;
    }

    m_pending.push_back(JournalEntry{kind, key, revision});
    ++m_accepted;
    return true;
}

bool DynamicStateBridge::onGroupCombinationChanged(uint32_t combinationId,
                                                   const GroupCombinationState& state,
                                                   uint64_t eventGeneration) {
    if (!accepts(eventGeneration)) {
        ++m_staleEvents;
        return false;
    }
    if (combinationId == 0) {
        ++m_rejected;
        return false;
    }
    const auto it = m_groups.find(combinationId);
    if (it != m_groups.end() && same(it->second, state)) {
        return false;   // repeated value: no revision, no upload
    }
    if (it == m_groups.end() && m_groups.size() >= m_recordLimit) {
        ++m_rejected;
        return false;
    }

    const uint32_t nextRevision = m_dynamicRevision + 1;
    if (!append(UpdateKind::GroupCombination, combinationId, nextRevision)) return false;
    GroupCombinationState stored = state;
    stored.revision = nextRevision;
    m_groups[combinationId] = stored;
    return true;
}

bool DynamicStateBridge::onColorChannelChanged(uint16_t channel,
                                               const ColorChannelState& state,
                                               uint64_t eventGeneration) {
    if (!accepts(eventGeneration)) {
        ++m_staleEvents;
        return false;
    }
    const auto it = m_colors.find(channel);
    if (it != m_colors.end() && same(it->second, state)) {
        return false;
    }
    if (it == m_colors.end() && m_colors.size() >= m_recordLimit) {
        ++m_rejected;
        return false;
    }

    const uint32_t nextRevision = m_dynamicRevision + 1;
    if (!append(UpdateKind::ColorChannel, channel, nextRevision)) return false;
    ColorChannelState stored = state;
    stored.revision = nextRevision;
    m_colors[channel] = stored;
    return true;
}

bool DynamicStateBridge::onObjectChanged(uint32_t spriteId,
                                         const ObjectDynamicState& state,
                                         uint64_t eventGeneration) {
    if (!accepts(eventGeneration)) {
        ++m_staleEvents;
        return false;
    }
    if (spriteId == 0) {
        ++m_rejected;
        return false;
    }
    const auto it = m_objects.find(spriteId);
    if (it != m_objects.end() && same(it->second, state)) {
        return false;
    }
    if (it == m_objects.end() && m_objects.size() >= m_recordLimit) {
        ++m_rejected;
        return false;
    }

    const uint32_t nextRevision = m_dynamicRevision + 1;
    if (!append(UpdateKind::Object, spriteId, nextRevision)) return false;
    ObjectDynamicState stored = state;
    stored.revision = nextRevision;
    m_objects[spriteId] = stored;
    return true;
}

const GroupCombinationState* DynamicStateBridge::groupCombination(
    uint32_t combinationId) const {
    const auto it = m_groups.find(combinationId);
    return it == m_groups.end() ? nullptr : &it->second;
}

const ColorChannelState* DynamicStateBridge::colorChannel(uint16_t channel) const {
    const auto it = m_colors.find(channel);
    return it == m_colors.end() ? nullptr : &it->second;
}

const ObjectDynamicState* DynamicStateBridge::object(uint32_t spriteId) const {
    const auto it = m_objects.find(spriteId);
    return it == m_objects.end() ? nullptr : &it->second;
}

bool DynamicStateBridge::consumeUpdates(std::vector<JournalEntry>& out) {
    out.clear();
    if (m_needsResync) return false;
    out.swap(m_pending);
    return true;
}

void DynamicStateBridge::clearResync() {
    // The consumer uploaded the complete dynamic state, so later deltas are
    // valid again. The journal starts empty: nothing before this point is
    // still pending.
    m_needsResync = false;
    m_pending.clear();
}

} // namespace renderer
} // namespace fleetapex
