/**
 * FLEET APEX v0.5 - RenderFilter
 *
 * The pure decision logic behind the CPU sprite fast-path and the GPU batch
 * filter. It is deliberately free of Cocos2d and Geode so every rule can be
 * unit-tested on a desktop compiler.
 *
 * ---------------------------------------------------------------------------
 * SAFETY CONTRACT
 * ---------------------------------------------------------------------------
 * These predicates ONLY decide whether drawing one sprite / one quad can be
 * skipped because it provably cannot contribute a pixel. They never touch
 * visit(), object updates, triggers, physics, collision, input or animation.
 *
 * EVERY predicate fails open (returns false = "draw it") when anything is
 * uncertain:
 *
 *   - a non-finite value (NaN / infinity) in the transform, opacity or bounds;
 *   - a degenerate or inverted viewport;
 *   - a negative or non-finite clip margin;
 *   - an invalid (unset) bounds record.
 *
 * "False" therefore always means "keep the stock path". A skipped draw can
 * never change object state: the hook returns without calling the original
 * draw and without writing to the node.
 *
 * The batch filter is a *predicate* only. Activating it against a live
 * CCSpriteBatchNode needs a verified vertex-buffer path, which this build does
 * not have; see docs/DESIGN.md. Counting candidates is always safe.
 */

#ifndef FLEET_APEX_RENDER_FILTER_H
#define FLEET_APEX_RENDER_FILTER_H

#include <cmath>
#include <cstddef>
#include <cstdint>

namespace fleetapex {

/// True for finite, non-NaN values. Written once so the fail-open rules read
/// the same way everywhere.
inline bool isFinite(float value) { return std::isfinite(value); }

/// One sprite's draw-relevant state, in level units.
struct SpriteDrawState {
    /// Unscaled content width and height.
    float width = 0.f;
    float height = 0.f;
    /// Node scale on each axis (may legitimately be negative: a mirror).
    float scaleX = 1.f;
    float scaleY = 1.f;
    /// 0..1 effective opacity (Cocos2d stores 0..255; the hook normalises).
    float opacity = 1.f;
};

/// True only when this sprite provably cannot produce visible pixels:
///
///   - an empty drawable (zero or negative width / height);
///   - a zero scale on either axis;
///   - fully transparent output.
///
/// A negative scale is NOT a skip: a mirrored sprite is still drawn.
bool spriteDrawCanSkip(const SpriteDrawState& state);

/// A quad's axis-aligned bounds in level units.
struct Bounds2D {
    float minX = 0.f;
    float minY = 0.f;
    float maxX = 0.f;
    float maxY = 0.f;
    /// False until a caller has filled the bounds from real vertex data.
    bool valid = false;
};

/// The visible region in the same space, already conservatively clipped.
struct Viewport {
    float minX = 0.f;
    float minY = 0.f;
    float maxX = 0.f;
    float maxY = 0.f;
    bool valid = false;
};

/// Default conservative clip margin (level units) added around the viewport.
constexpr float kDefaultClipMargin = 96.f;

/// True only when the quad is entirely outside the viewport expanded by
/// `margin`, or when the quad itself has zero area.
///
/// Fails open for: invalid / non-finite bounds, invalid viewport, a viewport
/// with a non-positive extent, and a negative or non-finite margin.
bool batchQuadCanSkip(const Bounds2D& quad, const Viewport& viewport, float margin);

/**
 * Per-frame processing budget shared by both hooks.
 *
 * A pathological level must not be able to turn an optimisation into a stall:
 * once the budget for a frame is spent, tryAcquire() returns false and the
 * caller falls back to the stock path for the rest of that frame. The budget is
 * reset by beginFrame(), which the existing frame hook already drives.
 */
class RenderFilterBudget {
public:
    static constexpr uint64_t kDefaultMaxPerFrame = 50000;

    explicit RenderFilterBudget(uint64_t maxPerFrame = kDefaultMaxPerFrame)
        : m_max(maxPerFrame == 0 ? kDefaultMaxPerFrame : maxPerFrame) {}

    /// Start a new frame: clears the exhaustion flag and the counters.
    void beginFrame() {
        m_examined = 0;
        m_skipped = 0;
        m_exhausted = false;
    }

    /// Reserve one unit of processing budget. False once the budget is spent;
    /// the caller must then fail open (draw normally) for this frame.
    bool tryAcquire() {
        if (m_exhausted) return false;
        ++m_examined;
        if (m_examined >= m_max) {
            m_exhausted = true;
        }
        return true;
    }

    void recordSkipped() { ++m_skipped; }

    bool exhausted() const { return m_exhausted; }
    uint64_t examined() const { return m_examined; }
    uint64_t skipped() const { return m_skipped; }
    uint64_t maxPerFrame() const { return m_max; }

    /// Reconfigure. A zero cap keeps the default instead of disabling the
    /// budget entirely, so a bad value cannot remove the safety limit.
    void setMaxPerFrame(uint64_t maxPerFrame) {
        m_max = maxPerFrame == 0 ? kDefaultMaxPerFrame : maxPerFrame;
    }

private:
    uint64_t m_max;
    uint64_t m_examined = 0;
    uint64_t m_skipped = 0;
    bool m_exhausted = false;
};

/// Cumulative counters reported to the HUD and dashboard.
struct RenderFilterStats {
    uint64_t spritesExamined = 0;
    uint64_t spritesSkipped = 0;
    uint64_t quadsExamined = 0;
    uint64_t quadsSkipped = 0;
    /// Times a capped frame forced the stock path for the rest of that frame.
    uint64_t budgetFallbacks = 0;

    /// Skipped / examined, or 0.0 when nothing was examined.
    double spriteSkipRatio() const {
        return spritesExamined == 0
                   ? 0.0
                   : static_cast<double>(spritesSkipped) / static_cast<double>(spritesExamined);
    }
    double quadSkipRatio() const {
        return quadsExamined == 0
                   ? 0.0
                   : static_cast<double>(quadsSkipped) / static_cast<double>(quadsExamined);
    }
};

} // namespace fleetapex

#endif // FLEET_APEX_RENDER_FILTER_H
