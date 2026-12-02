/**
 * FLEET APEX v0.4 - Compact in-game performance HUD
 *
 * A CCNode that lives inside the PlayLayer, so its lifetime is the level's
 * lifetime. It keeps no Geometry Dash pointer of its own: the only reference it
 * holds is the mod-global FleetCore, which outlives every scene.
 *
 * ---------------------------------------------------------------------------
 * WHAT IT SHOWS
 * ---------------------------------------------------------------------------
 * Six lines, all read from the engine on a throttled cadence:
 *
 *   FPS     profiler FPS (or COLLECTING / UNAVAILABLE)
 *   FRAME   latest accepted frame interval in ms
 *   STATE   the classifier's own state name, or UNIDENTIFIED when the evidence
 *           does not support one
 *   CPU CALLBACK  instrumented gameplay callback duration (not frame time,
 *                 not total CPU usage), or NOT INSTRUMENTED
 *   GPU     always UNAVAILABLE until a validated timer exists
 *   STATS   ordered-statistics freshness (FRESH / STALE)
 *
 * ---------------------------------------------------------------------------
 * COST
 * ---------------------------------------------------------------------------
 * Nodes are created once. A refresh only rewrites strings whose text actually
 * changed and re-colours values whose state changed, at the configured rate
 * (2/4/8 Hz, 4 Hz default). When the HUD is hidden, update() returns after a
 * single boolean comparison.
 *
 * ---------------------------------------------------------------------------
 * LIFETIME
 * ---------------------------------------------------------------------------
 * attachTo() adds the HUD to a scene node and records it as the current HUD;
 * onExit() clears that record. If the scene is destroyed without an explicit
 * detach, cocos2d calls onExit() and the stale pointer is dropped - the mod never
 * keeps a dangling node reference across a scene transition.
 */

#ifndef FLEET_APEX_HUD_H
#define FLEET_APEX_HUD_H

#include <Geode/Geode.hpp>

#include <string>
#include <vector>

#include "FleetCore.h"
#include "UI/Presentation.h"

namespace fleetapex {

class PerformanceHUD : public cocos2d::CCNode {
public:
    static PerformanceHUD* create(FleetCore* core);

    /// Add a HUD to `parent` unless one is already attached. Returns the HUD.
    static PerformanceHUD* attachTo(cocos2d::CCNode* parent, FleetCore* core);

    /// The HUD currently attached to a scene, or nullptr.
    static PerformanceHUD* get();

    /// Remove and release the current HUD if it is still attached.
    static void detach();

    bool init(FleetCore* core);

    void update(float dt) override;
    void onEnter() override;
    void onExit() override;

    /// Re-read preferences (visibility, anchor, refresh rate) and apply them.
    void applyPreferences();

    /// Transient suppression for a modal panel (the dashboard). The saved
    /// `fleet-apex.hud.visible` preference is NOT touched: the HUD is hidden
    /// while a modal is open and restored from the preference when it closes.
    /// Static, so the state survives the HUD being rebuilt or re-attached.
    static void setModalSuppressed(bool suppressed);
    static bool isModalSuppressed();

    FleetCore* core() const { return m_core; }

private:
    struct Line {
        std::string label;
        cocos2d::CCLabelBMFont* labelNode = nullptr;
        cocos2d::CCLabelBMFont* valueNode = nullptr;
        std::string value;
        ui::ValueState state = ui::ValueState::Inactive;
    };

    static constexpr float kWidth = 178.f;
    static constexpr float kRowHeight = 13.f;
    static constexpr float kPadding = 8.f;

    FleetCore* m_core = nullptr;
    cocos2d::CCLayerColor* m_panel = nullptr;
    cocos2d::CCLabelBMFont* m_title = nullptr;
    cocos2d::CCLabelBMFont* m_footer = nullptr;
    std::vector<Line> m_lines;

    float m_sinceRefresh = 0.f;
    bool m_built = false;
    /// Whether the modal suppression was already logged, so hiding once does
    /// not repeat a line on every preference re-apply.
    bool m_suppressionLogged = false;

    void buildNodes(const ui::HudModel& model);
    void layoutRows();
    void refresh();
    float panelHeight() const;
};

} // namespace fleetapex

#endif // FLEET_APEX_HUD_H
