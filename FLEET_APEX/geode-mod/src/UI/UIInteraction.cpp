#include "UI/UIInteraction.h"

#include <algorithm>
#include <cmath>

namespace fleetapex {
namespace ui {

namespace {

float clampf(float value, float low, float high) {
    if (high < low) return low;
    return std::max(low, std::min(value, high));
}

bool nearlyEqual(const std::string& a, const std::string& b) {
    return a == b;
}

void appendField(std::string& out, const char* name) {
    if (!out.empty()) out += ',';
    out += name;
}

} // namespace

// ---------------------------------------------------------------------------
// Rect
// ---------------------------------------------------------------------------

bool Rect::contains(const Point& point) const {
    return point.x >= origin.x && point.x <= origin.x + size.width &&
           point.y >= origin.y && point.y <= origin.y + size.height;
}

bool Rect::intersects(const Rect& other) const {
    return origin.x < other.origin.x + other.size.width &&
           other.origin.x < origin.x + size.width &&
           origin.y < other.origin.y + other.size.height &&
           other.origin.y < origin.y + size.height;
}

// ---------------------------------------------------------------------------
// Pause-menu APEX entry: dragging
// ---------------------------------------------------------------------------

Rect apexButtonRect(const Point& centre, const Size& button) {
    return {{centre.x - button.width * 0.5f, centre.y - button.height * 0.5f}, button};
}

Rect pauseMenuControlArea(float windowWidth, float windowHeight) {
    // Geometry Dash stacks resume/restart/settings/exit in a centred column.
    // The area is capped so that on a wide desktop window it stays the central
    // column it is on a phone, and proportional so it scales with the window.
    const float width = std::max(0.f, std::min(windowWidth * 0.62f, 360.f));
    const float height = std::max(0.f, std::min(windowHeight * 0.58f, 320.f));
    return {{(windowWidth - width) * 0.5f, (windowHeight - height) * 0.5f},
            {width, height}};
}

Point defaultApexCentre(float windowWidth, float windowHeight) {
    // The shipped placement, unchanged: 52pt in from the right edge and 26pt
    // down from the top, which is where the entry appeared before it could be
    // dragged. Kept as an offset, not as a fraction, so a fresh install looks
    // exactly as it did in the build the player already tested.
    return {windowWidth - 52.f, windowHeight - 26.f};
}

Point clampApexCentre(const Point& centre, float windowWidth, float windowHeight,
                      const Size& button, float margin) {
    const float halfWidth = button.width * 0.5f;
    const float halfHeight = button.height * 0.5f;

    // A button larger than the window would make the range empty; centre it.
    const float minX = margin + halfWidth;
    const float maxX = windowWidth - margin - halfWidth;
    const float minY = margin + halfHeight;
    const float maxY = windowHeight - margin - halfHeight;

    Point out;
    out.x = minX > maxX ? windowWidth * 0.5f : clampf(centre.x, minX, maxX);
    out.y = minY > maxY ? windowHeight * 0.5f : clampf(centre.y, minY, maxY);
    return out;
}

Point placeApexCentre(const Point& centre, float windowWidth, float windowHeight,
                      const Size& button, float margin) {
    Point placed = clampApexCentre(centre, windowWidth, windowHeight, button, margin);

    const Rect reserved = pauseMenuControlArea(windowWidth, windowHeight);
    const Rect rect = apexButtonRect(placed, button);
    if (reserved.intersects(rect)) {
        // Move out along whichever side needs the smallest displacement, so the
        // button snaps to the nearest free edge instead of jumping across the
        // screen.
        const float toLeft = reserved.origin.x - (rect.origin.x + rect.size.width);
        const float toRight = (reserved.origin.x + reserved.size.width) - rect.origin.x;
        const float toBelow = reserved.origin.y - (rect.origin.y + rect.size.height);
        const float toAbove = (reserved.origin.y + reserved.size.height) - rect.origin.y;

        const float dx = std::abs(toLeft) <= std::abs(toRight) ? toLeft : toRight;
        const float dy = std::abs(toBelow) <= std::abs(toAbove) ? toBelow : toAbove;

        if (std::abs(dx) <= std::abs(dy)) {
            placed.x += dx;
        } else {
            placed.y += dy;
        }
        placed = clampApexCentre(placed, windowWidth, windowHeight, button, margin);
    }

    return placed;
}

Point normalisePoint(const Point& centre, float windowWidth, float windowHeight) {
    Point out;
    out.x = windowWidth > 0.f ? clampf(centre.x / windowWidth, 0.f, 1.f) : 0.f;
    out.y = windowHeight > 0.f ? clampf(centre.y / windowHeight, 0.f, 1.f) : 0.f;
    return out;
}

Point denormalisePoint(const Point& normalised, float windowWidth, float windowHeight) {
    return {clampf(normalised.x, 0.f, 1.f) * windowWidth,
            clampf(normalised.y, 0.f, 1.f) * windowHeight};
}

DragUpdate updateApexDrag(const Point& startCentre, const Point& touchStart,
                          const Point& touchNow, bool alreadyDragging, float windowWidth,
                          float windowHeight, const Size& button, float margin) {
    DragUpdate update;
    const float dx = touchNow.x - touchStart.x;
    const float dy = touchNow.y - touchStart.y;

    // Once a drag has started it stays a drag: releasing over the button must
    // not open the dashboard, even if the finger came back to where it started.
    update.dragging = alreadyDragging || (dx * dx + dy * dy) >=
                                            kApexDragThreshold * kApexDragThreshold;
    update.centre = clampApexCentre({startCentre.x + dx, startCentre.y + dy}, windowWidth,
                                    windowHeight, button, margin);
    if (!update.dragging) {
        // Below the threshold the button does not move at all, so a tap cannot
        // nudge it out of place.
        update.centre = startCentre;
    }
    return update;
}

Point loadApexCentre(PreferenceStore& store, float windowWidth, float windowHeight,
                     const Size& button) {
    const int storedX = store.getInt(kKeyApexPosX, -1);
    const int storedY = store.getInt(kKeyApexPosY, -1);

    if (storedX < 0 || storedY < 0 || windowWidth <= 0.f || windowHeight <= 0.f) {
        return placeApexCentre(defaultApexCentre(windowWidth, windowHeight), windowWidth,
                               windowHeight, button, kApexEdgeMargin);
    }

    const Point normalised{
        static_cast<float>(std::min(storedX, kApexPositionScale)) /
            static_cast<float>(kApexPositionScale),
        static_cast<float>(std::min(storedY, kApexPositionScale)) /
            static_cast<float>(kApexPositionScale)};

    // A different window size or aspect ratio re-derives the point from the same
    // fractions and re-clamps it, so a position saved in portrait cannot put the
    // button off-screen in landscape.
    return placeApexCentre(denormalisePoint(normalised, windowWidth, windowHeight),
                           windowWidth, windowHeight, button, kApexEdgeMargin);
}

void saveApexCentre(PreferenceStore& store, const Point& centre, float windowWidth,
                    float windowHeight) {
    if (windowWidth <= 0.f || windowHeight <= 0.f) return;
    const Point normalised = normalisePoint(centre, windowWidth, windowHeight);
    const int x = static_cast<int>(std::lround(normalised.x * kApexPositionScale));
    const int y = static_cast<int>(std::lround(normalised.y * kApexPositionScale));
    store.setInt(kKeyApexPosX, std::max(0, std::min(x, kApexPositionScale)));
    store.setInt(kKeyApexPosY, std::max(0, std::min(y, kApexPositionScale)));
}

// ---------------------------------------------------------------------------
// Dashboard scroll position
// ---------------------------------------------------------------------------

float scrollRange(float contentHeight, float viewportHeight) {
    return std::max(0.f, contentHeight - viewportHeight);
}

float clampScrollFromTop(float offset, float contentHeight, float viewportHeight) {
    return clampf(offset, 0.f, scrollRange(contentHeight, viewportHeight));
}

float contentYFromScrollFromTop(float offset, float contentHeight, float viewportHeight) {
    // Content taller than the viewport: the top of the content sits at
    // viewport - contentHeight and scrolling down moves towards 0. Content that
    // already fits never moves.
    const float range = scrollRange(contentHeight, viewportHeight);
    if (range <= 0.f) return 0.f;
    return -range + clampScrollFromTop(offset, contentHeight, viewportHeight);
}

float scrollFromTopFromContentY(float contentY, float contentHeight, float viewportHeight) {
    const float range = scrollRange(contentHeight, viewportHeight);
    if (range <= 0.f) return 0.f;
    return clampScrollFromTop(contentY + range, contentHeight, viewportHeight);
}

// ---------------------------------------------------------------------------
// Dashboard rebuild signature
// ---------------------------------------------------------------------------

bool DashboardSignature::operator==(const DashboardSignature& other) const {
    return nearlyEqual(title, other.title) && nearlyEqual(context, other.context) &&
           nearlyEqual(footer, other.footer) && nearlyEqual(structure, other.structure) &&
           nearlyEqual(graph, other.graph) && nearlyEqual(planned, other.planned) &&
           nearlyEqual(controls, other.controls);
}

std::string DashboardSignature::changedFields(const DashboardSignature& previous) const {
    std::string out;
    if (!nearlyEqual(title, previous.title)) appendField(out, "title");
    if (!nearlyEqual(context, previous.context)) appendField(out, "context");
    if (!nearlyEqual(footer, previous.footer)) appendField(out, "footer");
    if (!nearlyEqual(structure, previous.structure)) appendField(out, "structure");
    if (!nearlyEqual(graph, previous.graph)) appendField(out, "graph");
    if (!nearlyEqual(planned, previous.planned)) appendField(out, "planned");
    if (!nearlyEqual(controls, previous.controls)) appendField(out, "controls");
    return out;
}

std::string DashboardSignature::summary() const {
    // Only the components that can move during a session are echoed in full;
    // the structure block is long, so its length is reported instead.
    std::string out;
    out.reserve(180);
    out += "title=";
    out += title;
    out += " context=";
    out += context;
    out += " structure=";
    out += std::to_string(structure.size());
    out += "B graph=";
    out += graph;
    out += " planned=";
    out += std::to_string(planned.size());
    out += "B controls=";
    out += controls;
    return out;
}

// ---------------------------------------------------------------------------
// Dashboard control layout
// ---------------------------------------------------------------------------

CycleControlLayout layoutCycleControl(float contentWidth, float inset, float labelWidth,
                                      float rawButtonWidth, float desiredScale, float gap,
                                      float minScale) {
    CycleControlLayout layout;

    const float requested = std::max(0.f, desiredScale);
    const float floorScale = clampf(minScale, 0.f, requested);
    const float label = std::max(0.f, labelWidth);
    const float raw = std::max(0.f, rawButtonWidth);

    // The band the button may occupy: from the end of the label to the popup's
    // right border, keeping `inset` on both sides.
    const float available = contentWidth - 2.f * inset - label - gap;
    const float rightEdge = contentWidth - inset;

    float scale = requested;
    if (raw > 0.f && available > 0.f && raw * requested > available) {
        scale = available / raw;
    } else if (available <= 0.f) {
        // No room beside the label at all; the border inset still wins over the
        // label, so the button can never cross the popup edge.
        scale = raw > 0.f ? std::max(0.f, std::min(floorScale, (contentWidth - 2.f * inset) / raw))
                          : 0.f;
    }
    if (scale < floorScale) scale = floorScale;
    if (scale > requested) scale = requested;

    layout.scale = scale;
    layout.width = raw * scale;
    layout.rightEdge = rightEdge;
    layout.centreX = rightEdge - layout.width * 0.5f;
    layout.requestedScale = scale == requested;
    layout.overlapsLabel =
        contentWidth > 0.f && label > 0.f &&
        (layout.centreX - layout.width * 0.5f) < (inset + label + gap) - 0.5f;
    return layout;
}

// ---------------------------------------------------------------------------
// HUD / modal interaction
// ---------------------------------------------------------------------------

bool hudShouldBeVisible(bool preferenceVisible, bool modalSuppressed) {
    return preferenceVisible && !modalSuppressed;
}

} // namespace ui
} // namespace fleetapex
