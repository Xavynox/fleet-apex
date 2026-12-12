#include "Engine/Renderer/CpuReferenceRenderer.h"

#include <cmath>

namespace fleetapex {
namespace renderer {
namespace {

float sanitize(float value, float fallback) {
    return std::isfinite(value) ? value : fallback;
}

float clamp01(float value) { return value < 0.f ? 0.f : (value > 1.f ? 1.f : value); }

/// Standard hue rotation about the luma axis, then a saturation scale and a
/// brightness scale. This is FLEET APEX's own documented colour model; it is
/// never presented as a verified reproduction of the game's shader.
Color applyHsv(const Color& in, float hueShift, float saturation, float brightness) {
    const float s = sanitize(saturation, 1.f);
    const float b = sanitize(brightness, 1.f);

    const float luma = 0.299f * in.r + 0.587f * in.g + 0.114f * in.b;
    float r = luma + (in.r - luma) * s;
    float g = luma + (in.g - luma) * s;
    float bl = luma + (in.b - luma) * s;

    const float hue = sanitize(hueShift, 0.f);
    if (hue != 0.f) {
        const float angle = hue * 6.2831853f;
        const float cosA = std::cos(angle);
        const float sinA = std::sin(angle);
        const float m00 = 0.213f + cosA * 0.787f - sinA * 0.213f;
        const float m01 = 0.715f - cosA * 0.715f - sinA * 0.715f;
        const float m02 = 0.072f - cosA * 0.072f + sinA * 0.928f;
        const float m10 = 0.213f - cosA * 0.213f + sinA * 0.143f;
        const float m11 = 0.715f + cosA * 0.285f + sinA * 0.140f;
        const float m12 = 0.072f - cosA * 0.072f - sinA * 0.283f;
        const float m20 = 0.213f - cosA * 0.213f - sinA * 0.787f;
        const float m21 = 0.715f - cosA * 0.715f + sinA * 0.715f;
        const float m22 = 0.072f + cosA * 0.928f + sinA * 0.072f;
        const float nr = m00 * r + m01 * g + m02 * bl;
        const float ng = m10 * r + m11 * g + m12 * bl;
        const float nb = m20 * r + m21 * g + m22 * bl;
        r = nr;
        g = ng;
        bl = nb;
    }

    Color out;
    out.r = clamp01(r * b);
    out.g = clamp01(g * b);
    out.b = clamp01(bl * b);
    out.a = clamp01(in.a);
    return out;
}

void buildCorners(const Mat2x3& world, const SpriteDescriptor& d, Vec2 corners[4]) {
    const float minX = d.quadOrigin.x - d.anchor.x * d.quadSize.x;
    const float minY = d.quadOrigin.y - d.anchor.y * d.quadSize.y;
    const float maxX = minX + d.quadSize.x;
    const float maxY = minY + d.quadSize.y;
    corners[0] = transformPoint(world, Vec2{minX, minY});
    corners[1] = transformPoint(world, Vec2{maxX, minY});
    corners[2] = transformPoint(world, Vec2{maxX, maxY});
    corners[3] = transformPoint(world, Vec2{minX, maxY});
}

Rect boundsOf(const Vec2 corners[4]) {
    Rect r;
    if (!isFinite(corners[0])) return r;
    float minX = corners[0].x;
    float maxX = corners[0].x;
    float minY = corners[0].y;
    float maxY = corners[0].y;
    for (int i = 1; i < 4; ++i) {
        if (!isFinite(corners[i])) return r;
        minX = std::min(minX, corners[i].x);
        maxX = std::max(maxX, corners[i].x);
        minY = std::min(minY, corners[i].y);
        maxY = std::max(maxY, corners[i].y);
    }
    if (!isFinite(minX) || !isFinite(minY) || !isFinite(maxX) || !isFinite(maxY)) return r;
    r.minX = minX;
    r.minY = minY;
    r.maxX = maxX;
    r.maxY = maxY;
    r.valid = true;
    return r;
}

} // namespace

void SceneOutput::reset() {
    instances.clear();
    batches.clear();
    candidates = 0;
    culled = 0;
    visible = 0;
    overflow = false;
    cullSkipped = false;
    batchOverflow = false;
}

bool CpuReferenceRenderer::isVisible(const Rect& worldBounds, const CameraState& camera) {
    if (!camera.valid) return true;            // no trustworthy camera: do not cull
    if (!worldBounds.valid) return true;      // unknown bounds: do not cull
    return intersects(worldBounds, expand(camera.visibleWorld, kCullMargin));
}

Mat2x3 CpuReferenceRenderer::worldTransform(const SpriteDescriptor& descriptor,
                                            const ObjectDynamicState* object,
                                            const GroupCombinationState* group,
                                            bool* outKnown) {
    const float sx = sanitize(descriptor.startScaleX, 1.f) *
                     (descriptor.mirroredX ? -1.f : 1.f);
    const float sy = sanitize(descriptor.startScaleY, 1.f) *
                     (descriptor.mirroredY ? -1.f : 1.f);
    const Mat2x3 local = multiply(
        translation(sanitize(descriptor.startPosition.x, 0.f),
                    sanitize(descriptor.startPosition.y, 0.f)),
        multiply(rotationRadians(sanitize(descriptor.startRotationRadians, 0.f)),
                 scaling(sx, sy)));

    Mat2x3 parent;
    if (object != nullptr) {
        parent = object->transform;
    } else if (group != nullptr) {
        parent = group->transform;
    }
    const Mat2x3 world = multiply(parent, local);

    if (outKnown) {
        *outKnown = isFinite(world) && isFinite(local);
    }
    return world;
}

Color CpuReferenceRenderer::resolveColor(const SpriteDescriptor& descriptor,
                                         const ObjectDynamicState* object,
                                         const ColorChannelState* baseChannel,
                                         const ColorChannelState* detailChannel) {
    const bool detail = descriptor.kind == SpriteKind::Detail;
    const ColorChannelState* channel = detail ? detailChannel : baseChannel;

    Color color;
    if (channel != nullptr) color = channel->color;
    color.r = sanitize(color.r, 1.f);
    color.g = sanitize(color.g, 1.f);
    color.b = sanitize(color.b, 1.f);
    color.a = sanitize(color.a, 1.f);

    if (descriptor.kind == SpriteKind::Black) {
        // A black sprite is an unlit silhouette: its colour channels do not
        // tint it, only its alpha participates.
        color.r = 0.f;
        color.g = 0.f;
        color.b = 0.f;
    } else if (channel != nullptr) {
        color = applyHsv(color, channel->hueShift, channel->saturationMultiplier,
                         channel->brightnessMultiplier);
    }

    float alpha = color.a;
    if (channel != nullptr) alpha *= clamp01(sanitize(channel->opacity, 1.f));
    const float objectOpacity = object ? sanitize(object->opacity, 1.f) : 1.f;
    color.a = clamp01(alpha * clamp01(objectOpacity));
    return color;
}

void CpuReferenceRenderer::render(const RenderDescriptorDatabase& descriptors,
                                  const BatchLayout& layout,
                                  const DynamicStateBridge& dynamic,
                                  const CameraState& camera, SceneOutput& out) const {
    out.reset();
    if (!camera.valid) out.cullSkipped = true;

    if (!layout.valid || layout.structuralRevision != descriptors.staticRevision()) {
        // The layout does not describe this descriptor set: drawing it would
        // use a stale order or stale sprites. Refuse to emit a draw list.
        out.overflow = true;
        return;
    }
    if (layout.batches.size() > m_maxBatches) {
        out.batchOverflow = true;
        return;
    }

    out.candidates = static_cast<uint32_t>(layout.entries.size());
    std::vector<uint32_t> counts(layout.batches.size(), 0);

    for (uint32_t i = 0; i < layout.entries.size(); ++i) {
        const BatchOrderEntry& entry = layout.entries[i];
        const SpriteDescriptor* d = descriptors.find(entry.spriteId);
        if (d == nullptr) {
            out.overflow = true;   // layout and database disagree
            out.instances.clear();
            out.batches.clear();
            return;
        }
        if (entry.batchIndex >= layout.batches.size()) {
            out.overflow = true;
            out.instances.clear();
            out.batches.clear();
            return;
        }

        const ObjectDynamicState* object = dynamic.object(d->spriteId);
        const GroupCombinationState* group =
            (object != nullptr && object->groupCombinationId != 0)
                ? dynamic.groupCombination(object->groupCombinationId)
                : (d->groupCombinationId != 0
                       ? dynamic.groupCombination(d->groupCombinationId)
                       : nullptr);

        bool known = false;
        const Mat2x3 world = worldTransform(*d, object, group, &known);
        if (!known) continue;   // non-finite: keep vanilla, do not emit

        const uint16_t baseChannelId =
            object ? object->baseColorChannel : d->baseColorChannel;
        const uint16_t detailChannelId =
            object ? object->detailColorChannel : d->detailColorChannel;
        const ColorChannelState* baseChannel = dynamic.colorChannel(baseChannelId);
        const ColorChannelState* detailChannel = dynamic.colorChannel(detailChannelId);

        RenderInstance instance;
        instance.spriteId = d->spriteId;
        instance.stableIndex = i;
        instance.batchIndex = entry.batchIndex;
        instance.kind = d->kind;
        instance.sheetId = d->sheetId;
        instance.blend = d->blend;
        instance.zLayer = d->zLayer;
        instance.zOrder = d->zOrder;
        instance.world = world;
        instance.color = resolveColor(*d, object, baseChannel, detailChannel);
        instance.descriptorRevision = d->revision;
        if (group != nullptr) {
            instance.color.r = clamp01(instance.color.r * sanitize(group->tint.r, 1.f));
            instance.color.g = clamp01(instance.color.g * sanitize(group->tint.g, 1.f));
            instance.color.b = clamp01(instance.color.b * sanitize(group->tint.b, 1.f));
            instance.color.a = clamp01(instance.color.a * clamp01(sanitize(group->opacity, 1.f)));
        }
        buildCorners(world, *d, instance.corners);
        instance.bounds = boundsOf(instance.corners);

        if (!isVisible(instance.bounds, camera)) {
            ++out.culled;
            continue;
        }
        if (out.instances.size() >= m_maxInstances) {
            out.overflow = true;
            out.instances.clear();
            out.batches.clear();
            return;
        }
        out.instances.push_back(instance);
        ++counts[entry.batchIndex];
    }

    const uint32_t visible = static_cast<uint32_t>(out.instances.size());
    out.visible = visible;

    uint32_t written = 0;
    for (uint32_t b = 0; b < layout.batches.size(); ++b) {
        if (counts[b] == 0) continue;
        RenderBatch batch;
        batch.sheetId = layout.batches[b].key.sheetId;
        batch.blend = layout.batches[b].key.blend;
        batch.zLayer = layout.batches[b].key.zLayer;
        batch.first = written;
        batch.count = counts[b];
        batch.key = layout.batches[b].sortKey;
        out.batches.push_back(batch);
        written += counts[b];
    }
}

} // namespace renderer
} // namespace fleetapex
