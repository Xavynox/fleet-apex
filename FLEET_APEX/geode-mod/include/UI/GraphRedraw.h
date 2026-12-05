/**
 * FLEET APEX v0.7.5-beta.2 - Graph redraw decision
 *
 * The dashboard's frame-time plot is drawn into one CCDrawNode. Clearing and
 * rebuilding it on every refresh made the plot flash even when the plotted
 * pixels were identical. This header computes a bounded, allocation-free
 * signature of exactly what is drawn (the retained points and the scale), so a
 * refresh may skip the clear/draw when nothing changed.
 *
 * The signature is a 64-bit FNV-1a digest over each point's frame time and
 * spike flag, validated against the point count and the scale maximum. Every
 * redraw decision therefore depends only on data the plot draws: a new sample,
 * an evicted sample, a spike change or a scale change always changes the
 * signature, and identical history compares equal.
 */

#ifndef FLEET_APEX_UI_GRAPH_REDRAW_H
#define FLEET_APEX_UI_GRAPH_REDRAW_H

#include <cstddef>
#include <cstdint>
#include <cstring>
#include <vector>

#include "UI/Presentation.h"

namespace fleetapex {
namespace ui {

struct GraphFrameSignature {
    bool available = false;
    size_t points = 0;
    float scaleMaxMs = 0.f;
    uint64_t digest = 0;
};

/// FNV-1a over the plotted values. Bounded by the graph point budget.
inline uint64_t graphDigest(const std::vector<GraphPoint>& points) {
    uint64_t hash = 1469598103934665603ULL;
    for (const auto& point : points) {
        double ms = point.ms;
        uint64_t bits = 0;
        static_assert(sizeof(bits) == sizeof(ms), "double must be 64-bit");
        std::memcpy(&bits, &ms, sizeof(bits));
        hash ^= bits;
        hash *= 1099511628211ULL;
        hash ^= point.spike ? 1ULL : 0ULL;
        hash *= 1099511628211ULL;
    }
    return hash;
}

inline GraphFrameSignature graphSignatureOf(const std::vector<GraphPoint>& points,
                                            bool available, float scaleMaxMs) {
    GraphFrameSignature signature;
    signature.available = available;
    signature.points = points.size();
    signature.scaleMaxMs = scaleMaxMs;
    signature.digest = graphDigest(points);
    return signature;
}

/// True only when the plot must be redrawn.
///
///   - an availability change is a visible change (the plot or its "no data"
///     label appears/disappears);
///   - while unavailable nothing is drawn, so no redraw is needed;
///   - otherwise a redraw is needed when the retained points, their spike
///     flags or the scale changed.
inline bool graphNeedsRedraw(const GraphFrameSignature& previous,
                             const GraphFrameSignature& next) {
    if (previous.available != next.available) return true;
    if (!next.available) return false;
    if (previous.points != next.points) return true;
    if (previous.digest != next.digest) return true;
    if (previous.scaleMaxMs != next.scaleMaxMs) return true;
    return false;
}

} // namespace ui
} // namespace fleetapex

#endif // FLEET_APEX_UI_GRAPH_REDRAW_H
