#include "Engine/Renderer/CocosBatchAdapter.hpp"

#include "Engine/Renderer/GlesApi.h"

#include <cmath>
#include <cstring>

namespace fleetapex {
namespace renderer {
namespace {

/// GL_ZERO is the only factor this file needs that GlesApi does not name.
constexpr uint32_t kGlZeroFactor = 0x0000u;

bool finiteMatrix(const float m[16]) {
    for (int i = 0; i < 16; ++i) {
        if (!std::isfinite(m[i])) return false;
    }
    return true;
}

} // namespace

const char* batchCategoryId(BatchCategory category) {
    switch (category) {
        case BatchCategory::Unknown: return "UNKNOWN";
        case BatchCategory::PlayLayerObjects: return "PLAYLAYER_OBJECTS";
        case BatchCategory::PlayLayerBlending: return "PLAYLAYER_BLENDING";
        case BatchCategory::Particles: return "PARTICLES";
        case BatchCategory::HUD: return "HUD";
        case BatchCategory::PauseMenu: return "PAUSE_MENU";
        case BatchCategory::Editor: return "EDITOR";
        case BatchCategory::Menu: return "MENU";
        case BatchCategory::ModCreated: return "MOD_CREATED";
    }
    return "UNKNOWN";
}

const char* batchCategoryName(BatchCategory category) {
    switch (category) {
        case BatchCategory::Unknown: return "unknown";
        case BatchCategory::PlayLayerObjects: return "play layer objects";
        case BatchCategory::PlayLayerBlending: return "play layer blending";
        case BatchCategory::Particles: return "particles";
        case BatchCategory::HUD: return "hud";
        case BatchCategory::PauseMenu: return "pause menu";
        case BatchCategory::Editor: return "editor";
        case BatchCategory::Menu: return "menu";
        case BatchCategory::ModCreated: return "mod created";
    }
    return "unknown";
}

BatchCategory classifyBatch(const BatchIdentity& identity) {
    // Precedence is deliberate and documented in the header. A node created by
    // another mod is never treated as level geometry, and an overlay drawn over
    // a live PlayLayer is not level geometry either.
    if (identity.fleetHud) return BatchCategory::HUD;
    if (identity.modCreated) return BatchCategory::ModCreated;
    if (identity.underPauseMenu) return BatchCategory::PauseMenu;
    if (identity.underEditor) return BatchCategory::Editor;
    if (identity.underMenu) return BatchCategory::Menu;
    if (identity.particleBatch) return BatchCategory::Particles;
    if (identity.underPlayLayer) return BatchCategory::PlayLayerObjects;
    return BatchCategory::Unknown;
}

BatchCategory refineCategoryByBlend(BatchCategory category, BlendClass blendClass) {
    if (category == BatchCategory::PlayLayerObjects && blendClass == BlendClass::Additive) {
        return BatchCategory::PlayLayerBlending;
    }
    return category;
}

BlendClass classifyBlend(const CocosBlendState& blend, bool premultiplied) {
    // Only the two equations Cocos2d 2.2 actually uses for sprites are accepted:
    // FUNC_ADD, or an unset equation (0), which the driver treats as FUNC_ADD.
    if (blend.equation != 0 && blend.equation != kGlFuncAdd) return BlendClass::Unknown;

    const uint32_t src = blend.srcFactor;
    const uint32_t dst = blend.dstFactor;

    if (premultiplied && src == kGlOne && dst == kGlOneMinusSrcAlpha) {
        return BlendClass::Premultiplied;
    }
    if (src == kGlSrcAlpha && dst == kGlOneMinusSrcAlpha) return BlendClass::Alpha;
    if (src == kGlSrcAlpha && dst == kGlOne) return BlendClass::Additive;
    if (src == kGlOne && dst == kGlOne) return BlendClass::Additive;
    return BlendClass::Unknown;
}

bool CocosMaterial::sameForDraw(const CocosMaterial& other) const {
    return textureName == other.textureName && textureWidth == other.textureWidth &&
           textureHeight == other.textureHeight && premultiplied == other.premultiplied &&
           blend.srcFactor == other.blend.srcFactor &&
           blend.dstFactor == other.blend.dstFactor &&
           blend.equation == other.blend.equation && programName == other.programName &&
           contextGeneration == other.contextGeneration;
}

void CocosBatchSnapshot::reset() {
    header = CocosBatchHeader();
    quads.clear();
    localBounds = Rect();
    clipBounds = Rect();
    valid = false;
    boundsFinite = false;
    rejectReason.clear();
}

CocosBatchAdapter::CocosBatchAdapter(size_t maxQuads)
    : m_maxQuads(maxQuads == 0 ? kMaxCocosQuadsPerBatch : maxQuads) {}

bool CocosBatchAdapter::begin(const CocosBatchHeader& header, std::string* rejectReason) {
    m_open = false;
    m_snapshot.reset();

    auto reject = [&](const char* reason) {
        ++m_rejected;
        m_snapshot.rejectReason = reason;
        if (rejectReason) *rejectReason = reason;
        return false;
    };

    // The count is validated against the ADVERTISED capacity before a single
    // quad is read. An atlas that reports more active quads than it can hold is
    // not representable, and a batch above our own bound is not copied at all.
    if (header.activeQuads > header.atlasCapacity) {
        ++m_overflow;
        return reject("ACTIVE QUADS EXCEED ATLAS CAPACITY");
    }
    if (header.activeQuads > m_maxQuads) {
        ++m_overflow;
        return reject("BATCH EXCEEDS ADAPTER CAPACITY");
    }
    if (header.atlasCapacity == 0) return reject("ATLAS CAPACITY NOT REPORTED");
    if (header.space != GeometrySpace::BatchNodeLocal) {
        return reject("GEOMETRY SPACE NOT SUPPORTED");
    }
    if (header.material.textureName == 0) {
        ++m_invalidGeometry;
        return reject("NO TEXTURE BOUND");
    }
    if (!finiteMatrix(header.modelView) || !finiteMatrix(header.projection)) {
        ++m_invalidGeometry;
        return reject("NON-FINITE MATRIX");
    }

    m_target.resize(header.activeQuads);
    m_snapshot.header = header;
    m_open = true;
    if (rejectReason) rejectReason->clear();
    return true;
}

CocosQuad* CocosBatchAdapter::writableQuads() {
    return m_open ? m_target.data() : nullptr;
}

bool CocosBatchAdapter::commit(std::string* rejectReason) {
    if (!m_open) {
        if (rejectReason) *rejectReason = "NO COPY OPEN";
        return false;
    }
    m_open = false;

    const size_t count = m_target.size();
    // The copy is only as good as its worst quad: one non-finite value makes the
    // whole batch unusable, so the renderer cannot draw a broken subset.
    for (size_t i = 0; i < count; ++i) {
        if (!quadIsFinite(m_target[i])) {
            ++m_invalidGeometry;
            ++m_rejected;
            m_snapshot.quads.clear();
            m_snapshot.valid = false;
            m_snapshot.rejectReason = "NON-FINITE VERTEX";
            if (rejectReason) *rejectReason = m_snapshot.rejectReason;
            return false;
        }
    }

    // v0.7.8.1: swap instead of copy. The published snapshot owns this buffer
    // until the next begin(), and m_target receives the buffer the previous
    // snapshot used, so a steady-state capture allocates nothing at all.
    m_snapshot.quads.swap(m_target);
    m_snapshot.snapshotId = ++m_nextSnapshotId;
    m_snapshot.valid = true;
    m_snapshot.rejectReason.clear();

    if (count > 0) {
        m_snapshot.localBounds = boundsOf(m_snapshot.quads.data(), count);

        // Scene-space bounds: the four corners through the SAME matrix the draw
        // used. This is the extent a parity check and a clip test look at.
        float mvp[16];
        makeModelViewProjection(m_snapshot.header.modelView, m_snapshot.header.projection, mvp);
        float minX = 0.f, minY = 0.f, maxX = 0.f, maxY = 0.f;
        bool first = true;
        for (size_t i = 0; i < count; ++i) {
            const CocosVertex* corners[4] = {&m_snapshot.quads[i].tl, &m_snapshot.quads[i].bl,
                                             &m_snapshot.quads[i].tr, &m_snapshot.quads[i].br};
            for (const CocosVertex* vertex : corners) {
                float clip[4];
                transformMvp(mvp, *vertex, clip);
                if (clip[3] == 0.f) continue;
                const float ndcX = clip[0] / clip[3];
                const float ndcY = clip[1] / clip[3];
                if (!std::isfinite(ndcX) || !std::isfinite(ndcY)) {
                    m_snapshot.boundsFinite = false;
                    continue;
                }
                if (first) {
                    minX = maxX = ndcX;
                    minY = maxY = ndcY;
                    first = false;
                } else {
                    if (ndcX < minX) minX = ndcX;
                    if (ndcX > maxX) maxX = ndcX;
                    if (ndcY < minY) minY = ndcY;
                    if (ndcY > maxY) maxY = ndcY;
                }
            }
        }
        m_snapshot.clipBounds = Rect{minX, minY, maxX, maxY, !first};
        m_snapshot.boundsFinite = !first;
    }

    rememberTexture(m_snapshot.header.material.textureName);
    ++m_accepted;
    if (rejectReason) rejectReason->clear();
    return true;
}

void CocosBatchAdapter::abort() {
    m_open = false;
    m_target.clear();
    m_snapshot.reset();
}

void CocosBatchAdapter::onContextLost(uint32_t newGeneration) {
    // Every name the adapter has seen belongs to the old context generation.
    // The table is cleared, so `textureStillValid` refuses an old name instead of
    // letting it reach a new context.
    m_contextGeneration = newGeneration;
    m_textureCount = 0;
    for (auto& record : m_textures) record = TextureRecord();
    abort();
}

bool CocosBatchAdapter::textureStillValid(uint32_t textureName, uint32_t generation) const {
    if (textureName == 0) return false;
    if (generation != m_contextGeneration) return false;
    for (size_t i = 0; i < m_textureCount; ++i) {
        if (m_textures[i].name == textureName && m_textures[i].generation == generation) {
            return true;
        }
    }
    return false;
}

void CocosBatchAdapter::rememberTexture(uint32_t name) {
    for (size_t i = 0; i < m_textureCount; ++i) {
        if (m_textures[i].name == name) {
            m_textures[i].generation = m_contextGeneration;
            return;
        }
    }
    if (m_textureCount < kMaxTrackedTextures) {
        m_textures[m_textureCount].name = name;
        m_textures[m_textureCount].generation = m_contextGeneration;
        ++m_textureCount;
    }
}

bool CocosBatchAdapter::vertexIsFinite(const CocosVertex& vertex) {
    return std::isfinite(vertex.x) && std::isfinite(vertex.y) && std::isfinite(vertex.z) &&
           std::isfinite(vertex.u) && std::isfinite(vertex.v);
}

bool CocosBatchAdapter::quadIsFinite(const CocosQuad& quad) {
    return vertexIsFinite(quad.tl) && vertexIsFinite(quad.bl) &&
           vertexIsFinite(quad.tr) && vertexIsFinite(quad.br);
}

Rect CocosBatchAdapter::boundsOf(const CocosQuad* quads, size_t count) {
    if (quads == nullptr || count == 0) return Rect();
    float minX = quads[0].tl.x, minY = quads[0].tl.y;
    float maxX = minX, maxY = minY;
    for (size_t i = 0; i < count; ++i) {
        const CocosVertex* corners[4] = {&quads[i].tl, &quads[i].bl, &quads[i].tr, &quads[i].br};
        for (const CocosVertex* vertex : corners) {
            if (vertex->x < minX) minX = vertex->x;
            if (vertex->x > maxX) maxX = vertex->x;
            if (vertex->y < minY) minY = vertex->y;
            if (vertex->y > maxY) maxY = vertex->y;
        }
    }
    Rect rect;
    rect.minX = minX;
    rect.minY = minY;
    rect.maxX = maxX;
    rect.maxY = maxY;
    rect.valid = true;
    return rect;
}

void CocosBatchAdapter::transformMvp(const float mvp[16], const CocosVertex& vertex,
                                     float outClip[4]) {
    // Column-major GL layout: element (row r, column c) is mvp[c * 4 + r].
    outClip[0] = mvp[0] * vertex.x + mvp[4] * vertex.y + mvp[8] * vertex.z + mvp[12];
    outClip[1] = mvp[1] * vertex.x + mvp[5] * vertex.y + mvp[9] * vertex.z + mvp[13];
    outClip[2] = mvp[2] * vertex.x + mvp[6] * vertex.y + mvp[10] * vertex.z + mvp[14];
    outClip[3] = mvp[3] * vertex.x + mvp[7] * vertex.y + mvp[11] * vertex.z + mvp[15];
}

void CocosBatchAdapter::multiplyMat4(const float a[16], const float b[16], float out[16]) {
    float result[16];
    for (int column = 0; column < 4; ++column) {
        for (int row = 0; row < 4; ++row) {
            float sum = 0.f;
            for (int k = 0; k < 4; ++k) {
                sum += a[k * 4 + row] * b[column * 4 + k];
            }
            result[column * 4 + row] = sum;
        }
    }
    std::memcpy(out, result, sizeof(result));
}

void CocosBatchAdapter::makeModelViewProjection(const float modelView[16],
                                                const float projection[16], float out[16]) {
    multiplyMat4(projection, modelView, out);
}

bool CocosBatchAdapter::matricesAgree(const float a[16], const float b[16], float tolerance) {
    if (!finiteMatrix(a) || !finiteMatrix(b)) return false;
    for (int i = 0; i < 16; ++i) {
        if (std::fabs(a[i] - b[i]) > tolerance) return false;
    }
    return true;
}

} // namespace renderer
} // namespace fleetapex
