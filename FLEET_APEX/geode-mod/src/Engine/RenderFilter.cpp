#include "RenderFilter.h"

namespace fleetapex {

bool spriteDrawCanSkip(const SpriteDrawState& state) {
    // Reject anything uncertain first: a NaN would slip through every
    // comparison below, so it must be handled explicitly.
    if (!isFinite(state.width) || !isFinite(state.height) ||
        !isFinite(state.scaleX) || !isFinite(state.scaleY) ||
        !isFinite(state.opacity)) {
        return false;
    }

    // Empty drawable: nothing can be rasterised.
    if (state.width <= 0.f || state.height <= 0.f) return true;

    // A collapsed axis: the quad has no area.
    if (state.scaleX == 0.f || state.scaleY == 0.f) return true;

    // Fully transparent output.
    if (state.opacity <= 0.f) return true;

    return false;
}

bool batchQuadCanSkip(const Bounds2D& quad, const Viewport& viewport, float margin) {
    // Fail open on an unset record, a non-finite value or a bad margin.
    if (!quad.valid || !viewport.valid) return false;
    if (!isFinite(margin) || margin < 0.f) return false;
    if (!isFinite(quad.minX) || !isFinite(quad.minY) ||
        !isFinite(quad.maxX) || !isFinite(quad.maxY)) {
        return false;
    }
    if (!isFinite(viewport.minX) || !isFinite(viewport.minY) ||
        !isFinite(viewport.maxX) || !isFinite(viewport.maxY)) {
        return false;
    }

    // An inverted quad is not understood; never skip it.
    if (quad.maxX < quad.minX || quad.maxY < quad.minY) return false;

    // An inverted or collapsed viewport cannot be trusted: fail open.
    if (viewport.maxX <= viewport.minX || viewport.maxY <= viewport.minY) return false;

    // A zero-area quad contributes nothing regardless of position.
    if (quad.maxX == quad.minX || quad.maxY == quad.minY) return true;

    // Conservative clip: expand the viewport, then test separation.
    const float minX = viewport.minX - margin;
    const float minY = viewport.minY - margin;
    const float maxX = viewport.maxX + margin;
    const float maxY = viewport.maxY + margin;

    if (quad.maxX < minX || quad.minX > maxX) return true;
    if (quad.maxY < minY || quad.minY > maxY) return true;

    return false;
}

} // namespace fleetapex
