/**
 * FLEET APEX v0.4 - shared UI theme
 *
 * One definition of the palette and state colours, so the HUD and the dashboard
 * cannot drift into two slightly different visual languages.
 *
 * Colour is only ever a function of the presentation state, never of a value: a
 * number's colour says what kind of information it is (measured, stale,
 * unavailable, problem), not what the number happens to be.
 */

#ifndef FLEET_APEX_UI_THEME_H
#define FLEET_APEX_UI_THEME_H

#include <Geode/Geode.hpp>

#include "UI/Presentation.h"

namespace fleetapex {
namespace ui {

// Fonts already shipped with Geometry Dash. No new assets are introduced.
constexpr const char* kFontBody = "bigFont.fnt";
constexpr const char* kFontTitle = "goldFont.fnt";

inline cocos2d::ccColor3B colorText() { return {226, 236, 246}; }
inline cocos2d::ccColor3B colorDim() { return {140, 154, 172}; }
inline cocos2d::ccColor3B colorAccent() { return {112, 206, 246}; }
inline cocos2d::ccColor3B colorHealthy() { return {132, 222, 158}; }
inline cocos2d::ccColor3B colorWarning() { return {238, 184, 92}; }
inline cocos2d::ccColor3B colorProblem() { return {238, 108, 108}; }
inline cocos2d::ccColor4B colorPanel() { return {9, 13, 19, 214}; }
inline cocos2d::ccColor4B colorRowLine() { return {52, 66, 84, 150}; }

/// The single mapping from information state to colour.
inline cocos2d::ccColor3B stateColor(ValueState state) {
    switch (state) {
        case ValueState::Measured: return colorHealthy();
        case ValueState::Collecting: return colorAccent();
        // Real value, not yet enough evidence for a settled figure: shown as an
        // informational accent, distinct from measured/healthy.
        case ValueState::Insufficient: return colorAccent();
        case ValueState::Stale: return colorWarning();
        case ValueState::Warning: return colorWarning();
        case ValueState::Problem: return colorProblem();
        case ValueState::Unavailable: return colorDim();
        case ValueState::Inactive: return colorDim();
    }
    return colorDim();
}

/// Label helper: bitmap font, scaled, anchored on its left edge.
inline cocos2d::CCLabelBMFont* makeLabel(const std::string& text, float scale) {
    auto* label = cocos2d::CCLabelBMFont::create(text.c_str(), kFontBody);
    if (label) {
        label->setScale(scale);
        label->setAnchorPoint({0.f, 0.5f});
    }
    return label;
}

/// Same, but anchored on the right edge - used for metric values.
inline cocos2d::CCLabelBMFont* makeRightLabel(const std::string& text, float scale) {
    auto* label = cocos2d::CCLabelBMFont::create(text.c_str(), kFontBody);
    if (label) {
        label->setScale(scale);
        label->setAnchorPoint({1.f, 0.5f});
    }
    return label;
}

} // namespace ui
} // namespace fleetapex

#endif // FLEET_APEX_UI_THEME_H
