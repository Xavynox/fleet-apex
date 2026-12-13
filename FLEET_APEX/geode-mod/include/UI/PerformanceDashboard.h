/**
 * FLEET APEX v0.4 - Performance dashboard
 *
 * A scrollable, read-only performance panel opened from the in-game pause menu.
 *
 * It is a consumer of the engine: it reads FleetCore through public accessors,
 * builds a presentation model, and renders that model. It never mutates engine
 * state, never starts an optimisation, and closing it does not disturb the
 * running session.
 *
 * ---------------------------------------------------------------------------
 * LIFETIME
 * ---------------------------------------------------------------------------
 * The panel is a geode::Popup (an FLAlertLayer), so it is owned by its parent
 * scene by autorelease: it disappears with the scene, cannot outlive the level,
 * and holds no Geometry Dash object pointer. The only reference kept is the
 * mod-global FleetCore.
 *
 * ---------------------------------------------------------------------------
 * COST AND GEOMETRY (v0.7.6 emergency hotfix)
 * ---------------------------------------------------------------------------
 * Nodes are created when the panel opens and are rebuilt ONLY for a genuine
 * structural change: a section or the graph shown/hidden, or a preference that
 * moves a control caption. Ordinary metric refreshes - including FRESH/STALE
 * transitions, warning colours and benchmark frame counts - rewrite strings on
 * the existing nodes. Every metric row reserves a fixed number of explanation
 * slots from its own layout schema (ui::Metric::noteSlots), so dynamic text can
 * never change a row's height, the content height or the scroll geometry.
 *
 * A data refresh rewrites changed strings only, at the configured rate (2/4 Hz;
 * 8 Hz was removed as a phone default - see ui::kRefreshOptions), and redraws
 * the graph into a single CCDrawNode only when the plotted content actually
 * changed (ui::graphNeedsRedraw). The graph is capped at kGraphPointBudget
 * points, so drawing work cannot grow with session length.
 */

#ifndef FLEET_APEX_UI_DASHBOARD_H
#define FLEET_APEX_UI_DASHBOARD_H

#include <Geode/Geode.hpp>

#include <memory>
#include <string>
#include <vector>

#include "FleetCore.h"
#include "Engine/BenchmarkCampaign.h"
#include "Engine/BenchmarkComparison.h"
#include "UI/GraphRedraw.h"
#include "UI/Presentation.h"
#include "UI/UIInteraction.h"
#include "UI/UIPreferences.h"

namespace fleetapex {

class PerformanceDashboard : public geode::Popup {
public:
    /// Create and show the dashboard. Returns nullptr if it could not be built.
    static PerformanceDashboard* create(FleetCore* core);
    /// The open dashboard, or nullptr.
    static PerformanceDashboard* get();
    static bool isOpen();

    /// Diagnostics for the ANR investigation. Counters are process-lifetime for
    /// this panel instance and never drive behaviour.
    size_t structuralRebuildCount() const { return m_structuralRebuilds; }
    size_t graphRedrawCount() const { return m_graphRedraws; }
    double lastRefreshMs() const { return m_lastRefreshMs; }
    double maxRefreshMs() const { return m_maxRefreshMs; }

protected:
    /// Clears the static handle even if the scene is destroyed without an
    /// explicit close, so no dangling panel pointer can survive.
    ~PerformanceDashboard() override;

    bool init(FleetCore* core);
    void update(float dt) override;
    void onEnter() override;
    void onExit() override;
    void onClose(cocos2d::CCObject* sender) override;

private:
    struct Row {
        std::string label;
        cocos2d::CCLabelBMFont* labelNode = nullptr;
        cocos2d::CCLabelBMFont* valueNode = nullptr;
        std::vector<cocos2d::CCLabelBMFont*> noteNodes;
        /// The value state last written into valueNode. A refresh whose state is
        /// unchanged does not touch the label's colour (v0.7.6): setColor walks
        /// the label's glyph quads, and re-applying an identical colour at every
        /// refresh tick was pure per-refresh work.
        ui::ValueState state = ui::ValueState::Inactive;
        bool hasState = false;
    };

    struct Control {
        std::string id;
        cocos2d::CCMenu* menu = nullptr;
        CCMenuItemToggler* toggler = nullptr;
        CCMenuItemSpriteExtra* button = nullptr;
        ButtonSprite* buttonSprite = nullptr;
    };

    /// Nodes of the diagnostics-only benchmark capture block. They are built
    /// once per rebuild and updated in place, so a state change (recording
    /// started, a frame recorded) never rebuilds the dashboard.
    struct BenchmarkNodes {
        cocos2d::CCLabelBMFont* state = nullptr;
        cocos2d::CCLabelBMFont* frames = nullptr;
        cocos2d::CCLabelBMFont* result = nullptr;
        cocos2d::CCLabelBMFont* exportNote = nullptr;
        CCMenuItemSpriteExtra* startButton = nullptr;
        CCMenuItemSpriteExtra* stopButton = nullptr;
        CCMenuItemSpriteExtra* exportButton = nullptr;
    };

    /// Nodes of the v0.7.7 campaign block. Built once per structural rebuild and
    /// updated in place, so adding a run or comparing never rebuilds the panel.
    struct CampaignNodes {
        cocos2d::CCLabelBMFont* campaign = nullptr;
        cocos2d::CCLabelBMFont* runs = nullptr;
        cocos2d::CCLabelBMFont* comparison = nullptr;
        cocos2d::CCLabelBMFont* note = nullptr;
        CCMenuItemSpriteExtra* addButton = nullptr;
        CCMenuItemSpriteExtra* compareButton = nullptr;
        CCMenuItemSpriteExtra* exportButton = nullptr;
        CCMenuItemSpriteExtra* importButton = nullptr;
        CCMenuItemSpriteExtra* deleteButton = nullptr;
    };

    /// v0.7.8 runtime GL diagnostic block. Nodes are created once per rebuild
    /// and only their strings are rewritten, so a probe result cannot rebuild
    /// the panel.
    struct GlProbeNodes {
        cocos2d::CCLabelBMFont* state = nullptr;
        cocos2d::CCLabelBMFont* version = nullptr;
        cocos2d::CCLabelBMFont* renderer = nullptr;
        cocos2d::CCLabelBMFont* glsl = nullptr;
        cocos2d::CCLabelBMFont* dispatch = nullptr;
        cocos2d::CCLabelBMFont* failure = nullptr;
        cocos2d::CCLabelBMFont* logPath = nullptr;
        cocos2d::CCLabelBMFont* note = nullptr;
        CCMenuItemSpriteExtra* runButton = nullptr;
        CCMenuItemSpriteExtra* exportButton = nullptr;
    };

    struct GraphNodes {
        cocos2d::CCDrawNode* grid = nullptr;
        cocos2d::CCDrawNode* data = nullptr;
        cocos2d::CCLabelBMFont* scaleTop = nullptr;
        cocos2d::CCLabelBMFont* scaleMid = nullptr;
        cocos2d::CCLabelBMFont* scaleBottom = nullptr;
        cocos2d::CCLabelBMFont* caption = nullptr;
        cocos2d::CCLabelBMFont* empty = nullptr;
        float width = 0.f;
        float height = 0.f;
    };

    /// Why the node tree is being rebuilt. Only a structural or preference
    /// change reaches rebuild(); the scroll position is preserved either way.
    enum class RebuildReason { Initial, Model, Preference };

    FleetCore* m_core = nullptr;
    geode::ScrollLayer* m_scroll = nullptr;
    cocos2d::CCNode* m_content = nullptr;
    /// Cull shim: the only direct child of the scroll content layer, carrying
    /// the full content rectangle. Its origin is the bottom of the content.
    cocos2d::CCNode* m_body = nullptr;
    /// Layout space: child of m_body whose origin sits on the top edge of the
    /// content, so the add* helpers can lay out downwards with negative Y.
    cocos2d::CCNode* m_layout = nullptr;

    /// Per-component model signature. Held as separate fields so a rebuild can
    /// say which component changed instead of just that something did.
    ui::DashboardSignature m_signature;
    RebuildReason m_pendingReason = RebuildReason::Initial;
    /// Whether this panel is currently suppressing the gameplay HUD.
    bool m_hudSuppressed = false;
    std::vector<Row> m_rows;
    std::vector<Control> m_controls;
    GraphNodes m_graph;

    /// Text that changes with the session. It lives in FIXED slots and is
    /// rewritten in place: a new level name or session id must never rebuild
    /// the panel (it used to be part of the structural signature).
    cocos2d::CCLabelBMFont* m_contextNode = nullptr;
    cocos2d::CCLabelBMFont* m_footerNode = nullptr;
    cocos2d::CCLabelBMFont* m_versionNode = nullptr;

    /// ANR/rebuild diagnostics: total structural rebuilds and graph redraws for
    /// this panel, and the refresh's own duration (measured once per refresh,
    /// never inside a gameplay callback).
    size_t m_structuralRebuilds = 0;
    size_t m_graphRedraws = 0;
    double m_lastRefreshMs = 0.0;
    double m_maxRefreshMs = 0.0;
    /// Rate limit for the slow-refresh diagnostic: at most one line per window.
    double m_sinceSlowLogMs = 0.0;
    /// What the plot currently draws. A refresh redraws only when this changes,
    /// so an unchanged graph is never cleared and rebuilt (that repeated clear
    /// is what made the plot flash).
    ui::GraphFrameSignature m_graphSignature;

    BenchmarkNodes m_benchmark;

    // --- v0.7.8 GL diagnostic -------------------------------------------
    GlProbeNodes m_gl;
    /// Short, player-facing result of the last probe or export action.
    std::string m_glNote;

    // --- v0.7.7 campaigns ------------------------------------------------
    std::unique_ptr<CampaignStore> m_campaignStore;
    std::string m_campaignPath;
    size_t m_campaignIndex = 0;
    CampaignNodes m_campaignNodes;
    ComparisonResult m_campaignComparison;
    bool m_hasComparison = false;
    std::string m_campaignNote;
    /// Import path: a file the user drops into benchmarks/import.json. There is
    /// no file picker on every platform, and this is documented in the UI note.
    std::string m_importPath;
    /// False when an existing store could not be read. Writes are refused then,
    /// so a corrupt file is never overwritten by an empty store.
    bool m_campaignWritable = true;
    /// Result of the last export attempt, shown under the benchmark block.
    std::string m_benchmarkExportNote;
    /// Duration of the last graph redraw, when a capture measured it. Reported
    /// with the refresh so the two are not conflated.
    double m_lastGraphRedrawMs = 0.0;
    bool m_lastGraphRedrew = false;
    /// Value state last written into the benchmark block's labels, so a state
    /// refresh does not re-colour unchanged text.
    ui::ValueState m_benchmarkStateShown = ui::ValueState::Inactive;
    bool m_benchmarkStateShownValid = false;
    ui::ValueState m_benchmarkResultShown = ui::ValueState::Inactive;
    bool m_benchmarkResultShownValid = false;

    float m_sinceRefresh = 0.f;
    /// A preference change was applied from inside a control's own callback.
    /// The node tree (including that control's CCMenu) must not be rebuilt
    /// there, so the rebuild is deferred to the next update tick.
    bool m_rebuildPending = false;
    float m_cursor = 0.f;
    float m_contentHeight = 0.f;

    // --- build / refresh ---------------------------------------------------
    void rebuild(const ui::DashboardModel& model, RebuildReason reason,
                 const ui::DashboardSignature& previous, const std::string& changedFields);
    ui::DashboardSignature signatureOf(const ui::DashboardModel& model) const;
    void refresh();
    void refreshRows(const ui::DashboardModel& model);
    void drawGraph(const ui::GraphModel& graph);

    void addHeader(const std::string& title);
    void addRow(const ui::Metric& metric);
    void addGraphBlock(const ui::GraphModel& graph);
    void addControls();
    /// Diagnostics-only capture block: preset, state, frame count, result and
    /// the start/stop/export controls. Off by default and never started
    /// implicitly.
    void addBenchmarkBlock();
    void refreshBenchmarkBlock();
    /// Campaign block: create/select, add the last run, compare, export,
    /// import an external baseline and delete. Every control performs a real
    /// file or store action; none is decorative.
    void addCampaignBlock();
    /// Read-only truth block for CPU/GPU offloading. It contains no control
    /// because there is nothing to switch on: no compute backend is reachable
    /// from the game's render context.
    void addGpuComputeBlock();
    /// v0.7.8: read-only FLEET GPU RENDERER section. It reports the actual
    /// owner and the exact blocker; it never shows GPU ACTIVE while the CPU
    /// still draws the objects.
    void addGpuRendererBlock();
    /// Rewrites the GL diagnostic rows in place. Never rebuilds.
    void refreshGlProbeBlock();
    void onRunGlProbe(cocos2d::CCObject* sender);
    void onExportGlDiagnostic(cocos2d::CCObject* sender);
    void refreshCampaignBlock();
    void ensureCampaignStore();
    Campaign* selectedCampaign();
    void onCycleCampaign(cocos2d::CCObject* sender);
    void onAddRunToCampaign(cocos2d::CCObject* sender);
    void onCompareCampaigns(cocos2d::CCObject* sender);
    void onExportCampaign(cocos2d::CCObject* sender);
    void onImportBaseline(cocos2d::CCObject* sender);
    void onDeleteCampaign(cocos2d::CCObject* sender);
    /// Persist the store after a mutation. Returns false and fills the note on
    /// failure; the in-memory store is unchanged by a failed write.
    bool saveCampaignStore();
    void onCycleBenchmarkPreset(cocos2d::CCObject* sender);
    /// Explicit frame-rate target for a capture, used when the engine does not
    /// report its own configured target.
    void onCycleTargetFps(cocos2d::CCObject* sender);
    void onStartBenchmark(cocos2d::CCObject* sender);
    void onStopBenchmark(cocos2d::CCObject* sender);
    void onExportBenchmark(cocos2d::CCObject* sender);
    void addFooter(const std::string& text);

    float rowHeight(const ui::Metric& metric) const;
    float contentWidth() const;

    // --- settings actions --------------------------------------------------
    void applyPreferences(const ui::Preferences& prefs);
    void onToggleHud(cocos2d::CCObject* sender);
    void onToggleGraph(cocos2d::CCObject* sender);
    void onToggleLevelDetails(cocos2d::CCObject* sender);
    void onToggleEngineStatus(cocos2d::CCObject* sender);
    void onCycleAnchor(cocos2d::CCObject* sender);
    void onCycleRate(cocos2d::CCObject* sender);
    /// Cycle Lightweight -> Diagnostic -> Experimental. The selection is pushed
    /// into the engine in the same call, so the gates change immediately.
    void onCycleOperatingMode(cocos2d::CCObject* sender);
    /// Explicit consent toggle for the particle allocation budget. The control
    /// is disabled on a platform with no verified creation hook.
    void onToggleParticleBudget(cocos2d::CCObject* sender);
    void onCycleParticleCap(cocos2d::CCObject* sender);
    /// Explicit consent toggle for the CPU sprite draw fast-path. The control
    /// is disabled unless the selected mode can execute it.
    void onToggleSpriteFastPath(cocos2d::CCObject* sender);
    /// Toggle FLEET APEX's own analysis workload. Never a game optimisation.
    void onToggleDiagnosticsWorkload(cocos2d::CCObject* sender);
    /// Push the optimisation preferences into the engine configuration, then
    /// reconcile the confirmed runtime state through the executor.
    void applyOptimizationPreferences(const ui::Preferences& prefs);
};

} // namespace fleetapex

#endif // FLEET_APEX_UI_DASHBOARD_H
