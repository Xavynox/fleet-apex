/**
 * FLEET APEX v0.4 - Interaction geometry
 *
 * The arithmetic behind three runtime behaviours that are otherwise only
 * testable on a device:
 *
 *   - dragging the pause-menu APEX entry (threshold, clamping, persistence)
 *   - preserving the dashboard's scroll offset across a structural rebuild
 *   - fitting the dashboard's cycle controls inside the popup
 *
 * All of it is deliberately free of Geode and Cocos2d: the renderer converts
 * these plain values into node positions, so the rules themselves are unit
 * tested against the production code on a desktop compiler.
 *
 * Nothing here measures, optimises or stores engine state. The only persistence
 * is the APEX button position, written through the same PreferenceStore the
 * presentation preferences use.
 */

#ifndef FLEET_APEX_UI_INTERACTION_H
#define FLEET_APEX_UI_INTERACTION_H

#include <string>

#include "UI/UIPreferences.h"

namespace fleetapex {
namespace ui {

// ---------------------------------------------------------------------------
// Plain geometry
// ---------------------------------------------------------------------------

struct Point {
    float x = 0.f;
    float y = 0.f;
};

struct Size {
    float width = 0.f;
    float height = 0.f;
};

struct Rect {
    Point origin;
    Size size;

    bool contains(const Point& point) const;
    bool intersects(const Rect& other) const;
};

// ---------------------------------------------------------------------------
// Pause-menu APEX entry: dragging
// ---------------------------------------------------------------------------

/// Touch travel (in points) before a touch counts as a drag rather than a tap.
/// A tap that wobbles a few pixels still opens the dashboard; a deliberate drag
/// never does.
constexpr float kApexDragThreshold = 12.f;

/// Distance the button keeps from every screen edge.
constexpr float kApexEdgeMargin = 4.f;

/// Saved-value keys for the button position, stored in per-mille units so the
/// value is independent of resolution and of the device's aspect ratio.
constexpr char kKeyApexPosX[] = "fleet-apex.ui.apexButtonX";
constexpr char kKeyApexPosY[] = "fleet-apex.ui.apexButtonY";

constexpr int kApexPositionScale = 1000;

/// The button's visual rectangle in window coordinates.
Rect apexButtonRect(const Point& centre, const Size& button);

/// The pause menu's own control column, which the entry must not cover. The
/// buttons of Geometry Dash's pause menu are stacked in the middle of the
/// screen, so this is a centred rectangle proportional to the window.
Rect pauseMenuControlArea(float windowWidth, float windowHeight);

/// The shipped placement: top-right corner, clear of the pause menu's centre
/// grid and of the top-centre progress bar. Expressed as a button centre.
Point defaultApexCentre(float windowWidth, float windowHeight);

/// Keep the whole button inside the window, `margin` away from each edge.
Point clampApexCentre(const Point& centre, float windowWidth, float windowHeight,
                      const Size& button, float margin);

/// Clamp to the window and, if the button would cover the pause menu's own
/// controls, move it out of that area along the shorter axis.
Point placeApexCentre(const Point& centre, float windowWidth, float windowHeight,
                      const Size& button, float margin);

/// Window-independent form of a button centre (0..1 of width/height).
Point normalisePoint(const Point& centre, float windowWidth, float windowHeight);

/// Inverse of normalisePoint().
Point denormalisePoint(const Point& normalised, float windowWidth, float windowHeight);

/// One touch-move sample. `alreadyDragging` carries the state across samples so
/// the threshold is crossed once and the button never drifts away from the
/// finger afterwards.
struct DragUpdate {
    Point centre;
    bool dragging = false;
};

DragUpdate updateApexDrag(const Point& startCentre, const Point& touchStart,
                          const Point& touchNow, bool alreadyDragging, float windowWidth,
                          float windowHeight, const Size& button, float margin);

/// Saved position for this window size, or the shipped default when nothing has
/// been saved. Always returns a position that is inside the window.
Point loadApexCentre(PreferenceStore& store, float windowWidth, float windowHeight,
                     const Size& button);

/// Persist a centre as a resolution-independent position.
void saveApexCentre(PreferenceStore& store, const Point& centre, float windowWidth,
                    float windowHeight);

// ---------------------------------------------------------------------------
// Dashboard scroll position
// ---------------------------------------------------------------------------
//
// Geode's ScrollLayer is a CCScrollLayerExt: the content layer's anchor is
// (0, 0), content y == 0 is the *bottom* of the scroll range and
// y == viewport - contentHeight is the top. There is no accessor for "distance
// scrolled from the top" in Geode 5.11.1 / GD 2.2081 (the class offers
// moveToTop, moveToTopWithOffset, scrollLayer, getMinY and getMaxY), so the
// conversion lives here and is unit tested.

/// Usable scroll distance; 0 when the content already fits.
float scrollRange(float contentHeight, float viewportHeight);

/// Clamp a distance-from-top into [0, scrollRange].
float clampScrollFromTop(float offset, float contentHeight, float viewportHeight);

/// Content-layer y for a distance-from-top.
float contentYFromScrollFromTop(float offset, float contentHeight, float viewportHeight);

/// Distance-from-top for a content-layer y.
float scrollFromTopFromContentY(float contentY, float contentHeight, float viewportHeight);

// ---------------------------------------------------------------------------
// Dashboard rebuild signature
// ---------------------------------------------------------------------------
//
// The dashboard rebuilds its node tree when the model's *structure* changes (a
// note line appears, a section is shown, a preference moved a caption). Keeping
// the components separate means a rebuild can report which one changed, instead
// of a single opaque hash.

struct DashboardSignature {
    std::string title;
    std::string context;
    std::string footer;
    std::string structure;
    std::string graph;
    std::string planned;
    std::string controls;

    bool operator==(const DashboardSignature& other) const;
    bool operator!=(const DashboardSignature& other) const { return !(*this == other); }

    /// Comma-separated names of the components that differ from `previous`.
    /// Empty when the signatures are equal.
    std::string changedFields(const DashboardSignature& previous) const;

    /// One-line description, used by the rebuild diagnostic.
    std::string summary() const;
};

// ---------------------------------------------------------------------------
// Dashboard control layout
// ---------------------------------------------------------------------------

struct CycleControlLayout {
    /// Scale to apply to the button sprite.
    float scale = 0.f;
    /// Visual width after that scale.
    float width = 0.f;
    /// CCMenu x position (the menu holds the item centred on its origin).
    float centreX = 0.f;
    /// Visual right edge in content coordinates.
    float rightEdge = 0.f;
    /// False when the control had to shrink below its requested scale.
    bool requestedScale = true;
    /// True when the label and the button would touch even at the minimum scale.
    bool overlapsLabel = false;
};

/// Right-align a cycle button inside `contentWidth`, shrinking it only as far as
/// needed to keep `gap` clear of its label and `inset` clear of both borders.
CycleControlLayout layoutCycleControl(float contentWidth, float inset, float labelWidth,
                                      float rawButtonWidth, float desiredScale, float gap,
                                      float minScale);

// ---------------------------------------------------------------------------
// HUD / modal interaction
// ---------------------------------------------------------------------------

/// The HUD is visible only when the player's saved preference says so AND no
/// modal (the dashboard) is currently suppressing it. Suppression is transient:
/// it never touches the saved preference.
bool hudShouldBeVisible(bool preferenceVisible, bool modalSuppressed);

} // namespace ui
} // namespace fleetapex

#endif // FLEET_APEX_UI_INTERACTION_H
