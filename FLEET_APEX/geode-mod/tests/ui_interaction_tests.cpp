/**
 * FLEET APEX v0.4 - Interaction geometry tests
 *
 * Exercises the REAL production rules in src/UI/UIInteraction.cpp:
 *
 *   - dragging the pause-menu APEX entry (threshold, clamping, persistence)
 *   - preserving the dashboard scroll offset across a rebuild
 *   - the dashboard rebuild signature (and which component changed)
 *   - fitting the dashboard's cycle controls inside the popup
 *   - transient HUD suppression while a modal is open
 *
 * What this proves: the arithmetic the renderer uses is correct and
 * resolution-independent. What it does NOT prove: that Geode delivers touches as
 * expected, that ScrollLayer's content layer behaves as documented on the device,
 * or that the popup clips exactly at these numbers. Those are runtime concerns
 * and are reported as unverified.
 *
 * Build and run (from FLEET_APEX/geode-mod):
 *
 *   g++ -std=c++17 -Wall -Wextra -Werror -Iinclude -Iinclude/Engine \
 *       src/UI/UIInteraction.cpp tests/ui_interaction_tests.cpp \
 *       -o ui_interaction_tests && ./ui_interaction_tests
 */

#include "UI/UIInteraction.h"
#include "UI/UIPreferences.h"

#include <cmath>
#include <cstdio>
#include <map>
#include <string>

namespace {

int g_checks = 0;
int g_failures = 0;
const char* g_currentTest = "";

void fail(const char* file, int line, const std::string& message) {
    ++g_failures;
    std::printf("  FAIL %s:%d [%s] %s\n", file, line, g_currentTest, message.c_str());
}

#define CHECK(cond)                                                          \
    do {                                                                     \
        ++g_checks;                                                          \
        if (!(cond)) fail(__FILE__, __LINE__, "expected: " #cond);           \
    } while (0)

#define REQUIRE(cond)                                                        \
    do {                                                                     \
        ++g_checks;                                                          \
        if (!(cond)) {                                                       \
            fail(__FILE__, __LINE__, "required: " #cond);                    \
            return;                                                          \
        }                                                                    \
    } while (0)

void beginTest(const char* name) {
    g_currentTest = name;
    std::printf("- %s\n", name);
}

bool nearly(float a, float b, float epsilon = 0.02f) {
    return std::fabs(a - b) <= epsilon;
}

using fleetapex::ui::CycleControlLayout;
using fleetapex::ui::DashboardSignature;
using fleetapex::ui::DragUpdate;
using fleetapex::ui::Point;
using fleetapex::ui::Rect;
using fleetapex::ui::Size;

/// In-memory PreferenceStore: the same interface the Geode adapter implements.
class MapStore final : public fleetapex::ui::PreferenceStore {
public:
    bool getBool(const std::string& key, bool fallback) override {
        auto it = m_bools.find(key);
        return it == m_bools.end() ? fallback : it->second;
    }
    void setBool(const std::string& key, bool value) override { m_bools[key] = value; }
    int getInt(const std::string& key, int fallback) override {
        auto it = m_ints.find(key);
        return it == m_ints.end() ? fallback : it->second;
    }
    void setInt(const std::string& key, int value) override { m_ints[key] = value; }

private:
    std::map<std::string, bool> m_bools;
    std::map<std::string, int> m_ints;
};

// ---------------------------------------------------------------------------
// APEX entry: dragging
// ---------------------------------------------------------------------------

void testDefaultAndTap() {
    beginTest("APEX entry: default placement and tap");

    const Size button{70.f, 34.f};
    const float width = 1280.f;
    const float height = 720.f;

    const Point defaultCentre = fleetapex::ui::defaultApexCentre(width, height);
    CHECK(nearly(defaultCentre.x, width - 52.f));
    CHECK(nearly(defaultCentre.y, height - 26.f));

    // The shipped placement must not be pushed anywhere by the safeguards.
    const Point placed = fleetapex::ui::placeApexCentre(defaultCentre, width, height, button,
                                                        fleetapex::ui::kApexEdgeMargin);
    CHECK(nearly(placed.x, defaultCentre.x));
    CHECK(nearly(placed.y, defaultCentre.y));

    // A wobbling tap: below the threshold the button does not move at all.
    const Point touchStart{1000.f, 600.f};
    const DragUpdate wobble = fleetapex::ui::updateApexDrag(
        placed, touchStart, {touchStart.x + 5.f, touchStart.y + 4.f}, false, width, height,
        button, fleetapex::ui::kApexEdgeMargin);
    CHECK(!wobble.dragging);
    CHECK(nearly(wobble.centre.x, placed.x));
    CHECK(nearly(wobble.centre.y, placed.y));

    // Just under the threshold: still a tap.
    const DragUpdate under = fleetapex::ui::updateApexDrag(
        placed, touchStart, {touchStart.x + 6.9f, touchStart.y}, false, width, height, button,
        fleetapex::ui::kApexEdgeMargin);
    CHECK(!under.dragging);
    CHECK(nearly(under.centre.x, placed.x));
}

void testDragMovesAndClamps() {
    beginTest("APEX entry: drag moves the button and clamps to the window");

    const Size button{70.f, 34.f};
    const float width = 1280.f;
    const float height = 720.f;
    const Point start = fleetapex::ui::defaultApexCentre(width, height);
    const Point touchStart{1000.f, 600.f};

    const DragUpdate drag = fleetapex::ui::updateApexDrag(
        start, touchStart, {touchStart.x - 300.f, touchStart.y - 120.f}, false, width, height,
        button, fleetapex::ui::kApexEdgeMargin);
    CHECK(drag.dragging);
    CHECK(nearly(drag.centre.x, start.x - 300.f));
    CHECK(nearly(drag.centre.y, start.y - 120.f));

    // Once dragging, returning the finger to the start keeps it a drag: the
    // release after that must not open the dashboard.
    const DragUpdate returned = fleetapex::ui::updateApexDrag(
        start, touchStart, touchStart, true, width, height, button,
        fleetapex::ui::kApexEdgeMargin);
    CHECK(returned.dragging);

    // Far outside the screen in every direction.
    const DragUpdate topRight = fleetapex::ui::updateApexDrag(
        start, touchStart, {5000.f, 5000.f}, true, width, height, button,
        fleetapex::ui::kApexEdgeMargin);
    CHECK(topRight.dragging);
    CHECK(nearly(topRight.centre.x, width - fleetapex::ui::kApexEdgeMargin - button.width * 0.5f));
    CHECK(nearly(topRight.centre.y,
                 height - fleetapex::ui::kApexEdgeMargin - button.height * 0.5f));

    const DragUpdate bottomLeft = fleetapex::ui::updateApexDrag(
        start, touchStart, {-5000.f, -5000.f}, true, width, height, button,
        fleetapex::ui::kApexEdgeMargin);
    CHECK(nearly(bottomLeft.centre.x,
                 fleetapex::ui::kApexEdgeMargin + button.width * 0.5f));
    CHECK(nearly(bottomLeft.centre.y,
                 fleetapex::ui::kApexEdgeMargin + button.height * 0.5f));

    // The whole button stays inside the window at every clamp.
    const Rect rect = fleetapex::ui::apexButtonRect(bottomLeft.centre, button);
    CHECK(rect.origin.x >= 0.f);
    CHECK(rect.origin.y >= 0.f);
    CHECK(rect.origin.x + rect.size.width <= width);
    CHECK(rect.origin.y + rect.size.height <= height);
}

void testPauseMenuAreaIsAvoided() {
    beginTest("APEX entry: does not cover the pause menu's own controls");

    const Size button{70.f, 34.f};
    const float width = 1280.f;
    const float height = 720.f;
    const Rect reserved = fleetapex::ui::pauseMenuControlArea(width, height);
    CHECK(reserved.size.width > 0.f);
    CHECK(reserved.size.height > 0.f);

    // Dropped in the middle of the pause menu: it must be pushed clear.
    const Point dropped = fleetapex::ui::placeApexCentre({width * 0.5f, height * 0.5f}, width,
                                                         height, button,
                                                         fleetapex::ui::kApexEdgeMargin);
    const Rect placed = fleetapex::ui::apexButtonRect(dropped, button);
    CHECK(!placed.intersects(reserved));
    CHECK(placed.origin.x >= 0.f);
    CHECK(placed.origin.x + placed.size.width <= width);

    // Same on a phone-sized landscape window.
    const float phoneWidth = 800.f;
    const float phoneHeight = 360.f;
    const Point phone = fleetapex::ui::placeApexCentre({400.f, 180.f}, phoneWidth, phoneHeight,
                                                       button, fleetapex::ui::kApexEdgeMargin);
    const Rect phoneRect = fleetapex::ui::apexButtonRect(phone, button);
    CHECK(!phoneRect.intersects(fleetapex::ui::pauseMenuControlArea(phoneWidth, phoneHeight)));
    CHECK(phoneRect.origin.y >= 0.f);
    CHECK(phoneRect.origin.y + phoneRect.size.height <= phoneHeight);
}

void testCloseWindowStillClearsPauseColumn() {
    beginTest("APEX entry: a narrow window drop still clears the pause column");

    const Size button{88.f, 40.f};
    const float width = 240.f;
    const float height = 400.f;

    // A feasible window that the old single-escape placement could not solve:
    // the one escape it tried was clamped straight back into the column, so the
    // entry stayed on top of RESUME with its priority -500 touch. The drop at
    // the window centre reproduces it.
    const Rect reserved = fleetapex::ui::pauseMenuControlArea(width, height);
    const Point dropped = fleetapex::ui::placeApexCentre(
        {width * 0.5f, height * 0.5f}, width, height, button,
        fleetapex::ui::kApexEdgeMargin);
    const Rect placed = fleetapex::ui::apexButtonRect(dropped, button);
    CHECK(!placed.intersects(reserved));
    CHECK(placed.origin.x >= 0.f);
    CHECK(placed.origin.y >= 0.f);
    CHECK(placed.origin.x + placed.size.width <= width);
    CHECK(placed.origin.y + placed.size.height <= height);

    // A drag that ends inside the pause column is placed out of it too, so the
    // save that follows cannot leave the entry covering the pause buttons.
    const Point start{width - 52.f, height - 26.f};
    const DragUpdate ontoColumn = fleetapex::ui::updateApexDrag(
        start, {start.x, start.y}, {width * 0.5f, height * 0.5f}, false, width, height,
        button, fleetapex::ui::kApexEdgeMargin);
    CHECK(ontoColumn.dragging);
    CHECK(!fleetapex::ui::apexButtonRect(ontoColumn.centre, button).intersects(reserved));
}

void testPersistenceAcrossResolutions() {
    beginTest("APEX entry: position persists and follows the window size");

    const Size button{70.f, 34.f};
    MapStore store;

    // Fresh install: the shipped top-right placement.
    const Point fresh = fleetapex::ui::loadApexCentre(store, 1280.f, 720.f, button);
    CHECK(nearly(fresh.x, 1280.f - 52.f));
    CHECK(nearly(fresh.y, 720.f - 26.f));

    // Drag it to the bottom-left quadrant and save.
    const Point moved{300.f, 200.f};
    fleetapex::ui::saveApexCentre(store, moved, 1280.f, 720.f);

    const Point sameSize = fleetapex::ui::loadApexCentre(store, 1280.f, 720.f, button);
    CHECK(nearly(sameSize.x, moved.x, 2.f));
    CHECK(nearly(sameSize.y, moved.y, 2.f));

    // Same fractions on a larger window.
    const Point larger = fleetapex::ui::loadApexCentre(store, 1920.f, 1080.f, button);
    CHECK(nearly(larger.x, moved.x / 1280.f * 1920.f, 3.f));
    CHECK(nearly(larger.y, moved.y / 720.f * 1080.f, 3.f));
    CHECK(larger.x >= fleetapex::ui::kApexEdgeMargin + button.width * 0.5f);
    CHECK(larger.x <= 1920.f - fleetapex::ui::kApexEdgeMargin - button.width * 0.5f);

    // A different aspect ratio (portrait) still yields an on-screen position.
    const Point portrait = fleetapex::ui::loadApexCentre(store, 480.f, 800.f, button);
    CHECK(portrait.x >= fleetapex::ui::kApexEdgeMargin + button.width * 0.5f);
    CHECK(portrait.x <= 480.f - fleetapex::ui::kApexEdgeMargin - button.width * 0.5f);
    CHECK(portrait.y >= fleetapex::ui::kApexEdgeMargin + button.height * 0.5f);
    CHECK(portrait.y <= 800.f - fleetapex::ui::kApexEdgeMargin - button.height * 0.5f);

    // A corrupt save cannot put the button outside the window.
    store.setInt(fleetapex::ui::kKeyApexPosX, 999999);
    store.setInt(fleetapex::ui::kKeyApexPosY, -7);
    const Point corrupt = fleetapex::ui::loadApexCentre(store, 1280.f, 720.f, button);
    CHECK(corrupt.x <= 1280.f - fleetapex::ui::kApexEdgeMargin - button.width * 0.5f);
    CHECK(corrupt.y >= fleetapex::ui::kApexEdgeMargin + button.height * 0.5f);

    // Nothing is written when the window size is unusable.
    MapStore blank;
    fleetapex::ui::saveApexCentre(blank, moved, 0.f, 0.f);
    CHECK(blank.getInt(fleetapex::ui::kKeyApexPosX, -1) == -1);
}

// ---------------------------------------------------------------------------
// Dashboard scroll preservation
// ---------------------------------------------------------------------------

void testScrollMath() {
    beginTest("dashboard scroll: offset <-> content y");

    const float viewport = 296.f;
    const float content = 700.f;

    CHECK(nearly(fleetapex::ui::scrollRange(content, viewport), 404.f));
    CHECK(nearly(fleetapex::ui::scrollRange(200.f, viewport), 0.f));

    // Top of the scroll range is the top of the content.
    CHECK(nearly(fleetapex::ui::contentYFromScrollFromTop(0.f, content, viewport), -404.f));
    // Bottom of the scroll range is content y == 0.
    CHECK(nearly(fleetapex::ui::contentYFromScrollFromTop(404.f, content, viewport), 0.f));

    for (float offset = 0.f; offset <= 404.f; offset += 37.f) {
        const float y = fleetapex::ui::contentYFromScrollFromTop(offset, content, viewport);
        const float back = fleetapex::ui::scrollFromTopFromContentY(y, content, viewport);
        CHECK(nearly(back, offset));
    }

    CHECK(nearly(fleetapex::ui::clampScrollFromTop(-50.f, content, viewport), 0.f));
    CHECK(nearly(fleetapex::ui::clampScrollFromTop(1000.f, content, viewport), 404.f));
}

void testScrollSurvivesRebuild() {
    beginTest("dashboard scroll: preserved across a structural rebuild");

    const float viewport = 296.f;

    // Initial construction: the captured offset of an empty panel is 0, so the
    // first build opens at the top.
    const float initial = fleetapex::ui::scrollFromTopFromContentY(0.f, 0.f, viewport);
    CHECK(nearly(initial, 0.f));

    // The player scrolls to the middle, then a note line appears and the panel
    // rebuilds with exactly the same height.
    const float content = 700.f;
    const float middle = 150.f;
    const float contentY = fleetapex::ui::contentYFromScrollFromTop(middle, content, viewport);
    CHECK(nearly(contentY, -254.f));

    const float captured = fleetapex::ui::scrollFromTopFromContentY(contentY, content, viewport);
    CHECK(nearly(captured, middle));
    const float restored = fleetapex::ui::clampScrollFromTop(captured, content, viewport);
    CHECK(nearly(restored, middle));
    CHECK(nearly(fleetapex::ui::contentYFromScrollFromTop(restored, content, viewport), -254.f));

    // A preference rebuild (graph toggled) changes the height; the offset is
    // kept, not reset.
    const float taller = 900.f;
    CHECK(nearly(fleetapex::ui::clampScrollFromTop(captured, taller, viewport), middle));

    // Reading the bottom and rebuilding must not jump to the top.
    const float bottom = fleetapex::ui::scrollRange(content, viewport);
    const float bottomY = fleetapex::ui::contentYFromScrollFromTop(bottom, content, viewport);
    CHECK(nearly(bottomY, 0.f));
    const float bottomCaptured = fleetapex::ui::scrollFromTopFromContentY(bottomY, content, viewport);
    CHECK(nearly(bottomCaptured, bottom));
    CHECK(nearly(fleetapex::ui::clampScrollFromTop(bottomCaptured, content, viewport), bottom));
}

void testScrollClampsWhenContentShrinks() {
    beginTest("dashboard scroll: clamped when the content gets shorter");

    const float viewport = 296.f;
    const float before = 1000.f;
    const float after = 600.f;

    // Reading near the bottom of the longer panel.
    const float offset = 650.f;
    const float contentY = fleetapex::ui::contentYFromScrollFromTop(offset, before, viewport);
    const float captured = fleetapex::ui::scrollFromTopFromContentY(contentY, before, viewport);
    CHECK(nearly(captured, offset));

    const float newRange = fleetapex::ui::scrollRange(after, viewport);
    CHECK(nearly(newRange, 304.f));

    const float restored = fleetapex::ui::clampScrollFromTop(captured, after, viewport);
    CHECK(nearly(restored, newRange));
    CHECK(nearly(fleetapex::ui::contentYFromScrollFromTop(restored, after, viewport), 0.f));

    // Content shorter than the viewport never scrolls past the top.
    const float noScroll = fleetapex::ui::clampScrollFromTop(120.f, 200.f, viewport);
    CHECK(nearly(noScroll, 0.f));
    CHECK(nearly(fleetapex::ui::contentYFromScrollFromTop(0.f, 200.f, viewport), 0.f));
}

// ---------------------------------------------------------------------------
// Rebuild signature
// ---------------------------------------------------------------------------

void testSignature() {
    beginTest("dashboard signature: components and change reporting");

    DashboardSignature base;
    base.title = "FLEET APEX";
    base.context = "Stereo Madness (id 1) | session 3";
    base.footer = "passive analysis only";
    base.structure = "OVERVIEW|FPS:0;STATE:1;FRAME TIMING|...";
    base.graph = "on";
    base.planned = "NOT IMPLEMENTED|CPU:1;GPU:1;";
    base.controls = "0/4/H";

    DashboardSignature same = base;
    CHECK(same == base);
    CHECK(base.changedFields(same).empty());

    DashboardSignature context = base;
    context.context = "Stereo Madness (id 1) | session 4";
    CHECK(context != base);
    CHECK(context.changedFields(base) == "context");

    DashboardSignature structure = base;
    structure.structure = "OVERVIEW|FPS:0;STATE:2;FRAME TIMING|...";
    CHECK(structure.changedFields(base) == "structure");

    DashboardSignature controls = base;
    controls.controls = "2/8/h";
    CHECK(controls.changedFields(base) == "controls");

    DashboardSignature graph = base;
    graph.graph = "off";
    CHECK(graph.changedFields(base) == "graph");

    // Several components at once are all named.
    DashboardSignature many = controls;
    many.context = "other";
    const std::string fields = many.changedFields(base);
    CHECK(fields.find("context") != std::string::npos);
    CHECK(fields.find("controls") != std::string::npos);

    CHECK(!base.summary().empty());
    CHECK(base.summary().find("FLEET APEX") != std::string::npos);
}

// ---------------------------------------------------------------------------
// Control layout
// ---------------------------------------------------------------------------

void testControlLayout() {
    beginTest("dashboard controls: fit inside the popup at every width");

    const float inset = 6.f;
    const float gap = 8.f;
    const float desired = 0.45f;
    const float minScale = 0.30f;
    const float rawWidth = 200.f;
    const float labelWidth = 90.f;

    // Wide (520pt popup): the requested scale fits comfortably.
    const CycleControlLayout wide = fleetapex::ui::layoutCycleControl(
        506.f, inset, labelWidth, rawWidth, desired, gap, minScale);
    CHECK(wide.requestedScale);
    CHECK(nearly(wide.scale, desired));
    CHECK(nearly(wide.width, rawWidth * desired));
    CHECK(nearly(wide.rightEdge, 506.f - inset));
    CHECK(nearly(wide.centreX, 506.f - inset - wide.width * 0.5f));
    CHECK(!wide.overlapsLabel);
    CHECK(wide.centreX + wide.width * 0.5f <= 506.f);

    // Narrow: the button shrinks rather than crossing the border, and still
    // clears its label.
    const CycleControlLayout narrow = fleetapex::ui::layoutCycleControl(
        260.f, inset, 120.f, 300.f, desired, gap, minScale);
    CHECK(!narrow.requestedScale);
    CHECK(narrow.scale < desired);
    CHECK(narrow.rightEdge <= 260.f);
    CHECK(narrow.centreX + narrow.width * 0.5f <= 260.f - inset + 0.01f);
    CHECK(!narrow.overlapsLabel);

    // Too small for both: the border wins, and the squeeze is reported.
    const CycleControlLayout tiny = fleetapex::ui::layoutCycleControl(
        180.f, inset, 120.f, 300.f, desired, gap, minScale);
    CHECK(!tiny.requestedScale);
    CHECK(tiny.scale >= minScale - 0.001f);
    CHECK(tiny.centreX + tiny.width * 0.5f <= 180.f - inset + 0.01f);
    CHECK(tiny.overlapsLabel);

    // The minimum scale is never exceeded downwards.
    const CycleControlLayout floorCase = fleetapex::ui::layoutCycleControl(
        150.f, inset, 120.f, 900.f, desired, gap, minScale);
    CHECK(floorCase.scale >= minScale - 0.001f);

    // Zero-width content cannot produce a negative or NaN geometry.
    const CycleControlLayout degenerate =
        fleetapex::ui::layoutCycleControl(0.f, inset, 0.f, 0.f, desired, gap, minScale);
    CHECK(degenerate.width >= 0.f);
    CHECK(degenerate.scale >= 0.f);
    CHECK(std::isfinite(degenerate.centreX));
}

// ---------------------------------------------------------------------------
// HUD / modal interaction
// ---------------------------------------------------------------------------

void testHudSuppression() {
    beginTest("HUD: transient suppression never changes the saved preference");

    // Dashboard open: hidden regardless of the preference.
    CHECK(!fleetapex::ui::hudShouldBeVisible(true, true));
    CHECK(!fleetapex::ui::hudShouldBeVisible(false, true));

    // Dashboard closed: exactly the saved preference, nothing else.
    CHECK(fleetapex::ui::hudShouldBeVisible(true, false));
    CHECK(!fleetapex::ui::hudShouldBeVisible(false, false));

    // The preference value itself is not part of the suppression rule: toggling
    // it inside the dashboard still persists the new value and is what the HUD
    // returns to on close.
    fleetapex::ui::Preferences prefs;
    prefs.hudVisible = true;
    const bool before = prefs.hudVisible;
    const bool suppressed = fleetapex::ui::hudShouldBeVisible(prefs.hudVisible, true);
    CHECK(prefs.hudVisible == before);
    CHECK(!suppressed);
    CHECK(fleetapex::ui::hudShouldBeVisible(prefs.hudVisible, false));

    prefs.hudVisible = false;   // the player turned it off in the dashboard
    CHECK(!fleetapex::ui::hudShouldBeVisible(prefs.hudVisible, false));
}

void run() {
    std::printf("FLEET APEX UI interaction tests\n");
    testDefaultAndTap();
    testDragMovesAndClamps();
    testPauseMenuAreaIsAvoided();
    testCloseWindowStillClearsPauseColumn();
    testPersistenceAcrossResolutions();
    testScrollMath();
    testScrollSurvivesRebuild();
    testScrollClampsWhenContentShrinks();
    testSignature();
    testControlLayout();
    testHudSuppression();
}

} // namespace

int main() {
    run();
    std::printf("\n%d checks, %d failures\n", g_checks, g_failures);
    return g_failures == 0 ? 0 : 1;
}
