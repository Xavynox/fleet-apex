/**
 * FLEET APEX v0.7.8 - FLEET Render Core: shared types
 *
 * Everything in `fleetapex::renderer` is deliberately free of Geode, Cocos2d,
 * OpenGL headers and OS APIs. The render core therefore compiles and runs on a
 * host compiler with -Wall -Wextra -Werror, and every rule in it can be tested
 * without a phone, a GPU or a game context.
 *
 * ---------------------------------------------------------------------------
 * DATA MODEL CONTRACT
 * ---------------------------------------------------------------------------
 * A descriptor is compact, explicitly serialized numeric data. It never holds
 * a GameObject pointer, a texture pointer or a GL name. A stable sprite id plus
 * an object generation identifies the source object, so a recycled pointer can
 * never be mistaken for the same object.
 *
 * All render math here is FLEET APEX's own 2D affine model. It is used to build
 * the CPU reference and to verify GPU output against it. It is NOT a claim that
 * this model reproduces Geometry Dash's trigger composition; that parity is a
 * separate gate (docs/V0.7.8_RENDER_PARITY_MATRIX.md) and is not verified in
 * this build.
 *
 * Every predicate FAILS OPEN: a non-finite value, an unset record or a
 * degenerate viewport makes the sprite visible / the transform unmodified, so
 * an uncertain case keeps the vanilla path and can never hide an object.
 */

#ifndef FLEET_APEX_RENDER_TYPES_H
#define FLEET_APEX_RENDER_TYPES_H

#include <cmath>
#include <cstddef>
#include <cstdint>

namespace fleetapex {
namespace renderer {

/// Bumped whenever a persisted or GPU-uploaded layout changes. A schema
/// mismatch is a hard rejection, never a silent reinterpretation.
constexpr uint32_t kDescriptorSchemaVersion = 1;
constexpr uint32_t kDynamicStateSchemaVersion = 1;

/// Conservative extra world-space margin around the camera rectangle, in level
/// units. A sprite is culled only when it is outside this expanded rectangle,
/// so an imprecise camera or a large sprite near the edge cannot pop.
constexpr float kCullMargin = 128.f;

/// Storage bounds. They are explicit because the primary target is a phone with
/// a small memory budget, and a level must not be able to allocate without
/// limit.
constexpr size_t kMaxDescriptors = 1u << 18;      // 262,144 sprites
constexpr size_t kMaxRegisteredObjects = 1u << 18;
constexpr size_t kMaxUpdateJournal = 1u << 14;    // 16,384 pending changes
constexpr size_t kMaxBatches = 4096;

/// Handle layout: 20 bits of slot index, 12 bits of generation. `0` is never a
/// valid handle, so an unset handle can be tested with one comparison.
constexpr uint32_t kHandleIndexBits = 20;
constexpr uint32_t kHandleIndexMask = (1u << kHandleIndexBits) - 1u;
constexpr uint32_t kHandleGenerationShift = kHandleIndexBits;
constexpr uint32_t kHandleGenerationMask = 0xFFFu;
constexpr uint32_t kInvalidHandle = 0;

struct Vec2 {
    float x = 0.f;
    float y = 0.f;
};

struct Rect {
    float minX = 0.f;
    float minY = 0.f;
    float maxX = 0.f;
    float maxY = 0.f;
    /// False until a caller filled the rectangle from real data.
    bool valid = false;
};

/// Straight (non-premultiplied) linear 0..1 channels, as FLEET APEX's reference
/// model uses them. Geometry Dash's own colour pipeline is not assumed here.
struct Color {
    float r = 1.f;
    float g = 1.f;
    float b = 1.f;
    float a = 1.f;
};

/// 2D affine transform:
///   x' = a*x + c*y + tx
///   y' = b*x + d*y + ty
struct Mat2x3 {
    float a = 1.f;
    float b = 0.f;
    float c = 0.f;
    float d = 1.f;
    float tx = 0.f;
    float ty = 0.f;
};

inline bool isFinite(float v) { return std::isfinite(v); }

inline bool isFinite(const Vec2& v) { return isFinite(v.x) && isFinite(v.y); }

inline bool isFinite(const Mat2x3& m) {
    return isFinite(m.a) && isFinite(m.b) && isFinite(m.c) && isFinite(m.d) &&
           isFinite(m.tx) && isFinite(m.ty);
}

inline bool isFinite(const Color& c) {
    return isFinite(c.r) && isFinite(c.g) && isFinite(c.b) && isFinite(c.a);
}

inline Vec2 transformPoint(const Mat2x3& m, const Vec2& p) {
    return Vec2{m.a * p.x + m.c * p.y + m.tx, m.b * p.x + m.d * p.y + m.ty};
}

inline Vec2 transformVector(const Mat2x3& m, const Vec2& v) {
    return Vec2{m.a * v.x + m.c * v.y, m.b * v.x + m.d * v.y};
}

/// `lhs * rhs`: apply rhs first, then lhs.
inline Mat2x3 multiply(const Mat2x3& l, const Mat2x3& r) {
    Mat2x3 out;
    out.a = l.a * r.a + l.c * r.b;
    out.b = l.b * r.a + l.d * r.b;
    out.c = l.a * r.c + l.c * r.d;
    out.d = l.b * r.c + l.d * r.d;
    out.tx = l.a * r.tx + l.c * r.ty + l.tx;
    out.ty = l.b * r.tx + l.d * r.ty + l.ty;
    return out;
}

inline Mat2x3 translation(float x, float y) {
    Mat2x3 m;
    m.tx = x;
    m.ty = y;
    return m;
}

inline Mat2x3 scaling(float x, float y) {
    Mat2x3 m;
    m.a = x;
    m.d = y;
    return m;
}

inline Mat2x3 rotationRadians(float radians) {
    Mat2x3 m;
    const float c = std::cos(radians);
    const float s = std::sin(radians);
    m.a = c;
    m.b = s;
    m.c = -s;
    m.d = c;
    return m;
}

inline Vec2 add(const Vec2& a, const Vec2& b) { return Vec2{a.x + b.x, a.y + b.y}; }
inline Vec2 sub(const Vec2& a, const Vec2& b) { return Vec2{a.x - b.x, a.y - b.y}; }
inline Vec2 mul(const Vec2& a, float s) { return Vec2{a.x * s, a.y * s}; }

/// Expand a rectangle in every direction. A negative margin is ignored.
inline Rect expand(const Rect& r, float margin) {
    if (!r.valid || !isFinite(margin) || margin < 0.f) return r;
    Rect out;
    out.minX = r.minX - margin;
    out.minY = r.minY - margin;
    out.maxX = r.maxX + margin;
    out.maxY = r.maxY + margin;
    out.valid = true;
    return out;
}

/// Conservative rectangle intersection. Fails open (returns true) for an unset
/// or degenerate record, so an unknown rectangle is never treated as culled.
inline bool intersects(const Rect& a, const Rect& b) {
    if (!a.valid || !b.valid) return true;
    if (!isFinite(a.minX) || !isFinite(a.minY) || !isFinite(a.maxX) || !isFinite(a.maxY)) {
        return true;
    }
    if (!isFinite(b.minX) || !isFinite(b.minY) || !isFinite(b.maxX) || !isFinite(b.maxY)) {
        return true;
    }
    if (a.maxX < a.minX || a.maxY < a.minY || b.maxX < b.minX || b.maxY < b.minY) {
        return true;
    }
    return !(a.maxX < b.minX || a.minX > b.maxX || a.maxY < b.minY || a.minY > b.maxY);
}

/// The camera's visible world rectangle plus the cull margin.
struct CameraState {
    Mat2x3 worldToView;
    Rect visibleWorld{};
    /// True only when the rectangle came from a real camera projection.
    bool valid = false;
};

enum class SpriteKind : uint8_t {
    Base = 0,
    Detail = 1,
    Glow = 2,
    Black = 3
};

/// Blending category. The exact GL blend equation is applied by the backend;
/// this enum is what the batching and ordering rules group on.
enum class BlendKind : uint8_t {
    Disabled = 0,
    Alpha = 1,
    Additive = 2
};

/// Which renderer owns the objects, from least to most invasive. A tier is only
/// ever reported after its requirements were verified at runtime.
enum class RendererTier : uint8_t {
    Vanilla = 0,
    CpuCustom = 1,
    Gles31Compute = 2,
    Extended = 3
};

/// Formal ownership state. Exactly one state applies to a validated render
/// scope; the transition table in RendererCoordinator is the only writer.
enum class RenderOwnership : uint8_t {
    VanillaOwned = 0,
    DescriptorPending,
    ReferenceValidation,
    GpuPreparing,
    GpuOwned,
    CpuCustomOwned,
    FallbackThisFrame,
    InvalidGeneration
};

const char* spriteKindName(SpriteKind kind);
const char* blendKindName(BlendKind blend);
const char* tierName(RendererTier tier);
const char* tierId(RendererTier tier);
const char* ownershipName(RenderOwnership ownership);
const char* ownershipId(RenderOwnership ownership);

} // namespace renderer
} // namespace fleetapex

#endif // FLEET_APEX_RENDER_TYPES_H
