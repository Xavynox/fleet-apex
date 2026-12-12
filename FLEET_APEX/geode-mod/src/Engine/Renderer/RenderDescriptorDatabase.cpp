#include "Engine/Renderer/RenderDescriptorDatabase.h"

namespace fleetapex {
namespace renderer {

bool SpriteDescriptor::structurallyValid() const {
    return RenderDescriptorDatabase::validate(*this).empty();
}

std::string RenderDescriptorDatabase::validate(const SpriteDescriptor& d) {
    if (d.spriteId == 0) return "sprite id must be non-zero";
    if (d.parentObjectId == 0) return "parent object id must be non-zero";
    if (d.sheetId == 0) return "sprite-sheet id must be non-zero";
    if (!isFinite(d.quadOrigin) || !isFinite(d.quadSize) || !isFinite(d.offset) ||
        !isFinite(d.startPosition)) {
        return "geometry or position is not finite";
    }
    if (d.quadSize.x <= 0.f || d.quadSize.y <= 0.f) return "quad size must be positive";
    if (!isFinite(d.startRotationRadians) || !isFinite(d.startScaleX) ||
        !isFinite(d.startScaleY)) {
        return "starting transform is not finite";
    }
    if (d.startScaleX == 0.f || d.startScaleY == 0.f) return "starting scale must be non-zero";
    if (d.anchor.x < 0.f || d.anchor.x > 1.f || d.anchor.y < 0.f || d.anchor.y > 1.f) {
        return "anchor must be inside the quad";
    }
    if (d.textureRect.valid) {
        if (!isFinite(d.textureRect.minX) || !isFinite(d.textureRect.minY) ||
            !isFinite(d.textureRect.maxX) || !isFinite(d.textureRect.maxY)) {
            return "texture rectangle is not finite";
        }
        if (d.textureRect.maxX <= d.textureRect.minX ||
            d.textureRect.maxY <= d.textureRect.minY) {
            return "texture rectangle has no area";
        }
    }
    if (d.zLayer < -64 || d.zLayer > 64) return "z-layer outside the supported range";
    switch (d.kind) {
        case SpriteKind::Base:
        case SpriteKind::Detail:
        case SpriteKind::Glow:
        case SpriteKind::Black:
            break;
        default:
            return "unknown sprite kind";
    }
    switch (d.blend) {
        case BlendKind::Disabled:
        case BlendKind::Alpha:
        case BlendKind::Additive:
            break;
        default:
            return "unknown blending category";
    }
    return std::string();
}

RenderDescriptorDatabase::RenderDescriptorDatabase(size_t capacity)
    : m_capacity(capacity == 0 ? kMaxDescriptors : capacity) {
    if (m_capacity > kMaxDescriptors) m_capacity = kMaxDescriptors;
    m_records.reserve(1024);
}

bool RenderDescriptorDatabase::set(const SpriteDescriptor& descriptor, std::string* error) {
    const std::string reason = validate(descriptor);
    if (!reason.empty()) {
        ++m_rejections;
        if (error) *error = reason;
        return false;
    }

    const auto it = m_indexById.find(descriptor.spriteId);
    if (it != m_indexById.end()) {
        m_records[it->second] = descriptor;
        m_records[it->second].revision = ++m_staticRevision;
        ++m_writes;
        return true;
    }

    if (full()) {
        ++m_overflows;
        if (error) *error = "descriptor database is full";
        return false;
    }

    SpriteDescriptor stored = descriptor;
    stored.revision = ++m_staticRevision;
    m_indexById.emplace(stored.spriteId, m_records.size());
    m_records.push_back(stored);
    ++m_writes;
    return true;
}

const SpriteDescriptor* RenderDescriptorDatabase::find(uint32_t spriteId) const {
    const auto it = m_indexById.find(spriteId);
    if (it == m_indexById.end()) return nullptr;
    return &m_records[it->second];
}

bool RenderDescriptorDatabase::remove(uint32_t spriteId) {
    const auto it = m_indexById.find(spriteId);
    if (it == m_indexById.end()) return false;
    const size_t index = it->second;
    const size_t last = m_records.size() - 1;
    if (index != last) {
        m_records[index] = m_records[last];
        m_indexById[m_records[index].spriteId] = index;
    }
    m_records.pop_back();
    m_indexById.erase(it);
    ++m_staticRevision;
    return true;
}

void RenderDescriptorDatabase::clear() {
    m_records.clear();
    m_indexById.clear();
    ++m_staticRevision;
}

} // namespace renderer
} // namespace fleetapex
