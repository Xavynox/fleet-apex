#include "UI/PerformanceDashboard.h"

#include <Geode/ui/Popup.hpp>
#include <Geode/ui/ScrollLayer.hpp>
#include <Geode/loader/Mod.hpp>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <filesystem>
#include <fstream>
#include <string>
#include <system_error>

#include "UI/DashboardStructure.h"
#include "UI/EngineView.h"
#include "UI/GeodePreferences.h"
#include "UI/UITheme.h"
#include "UI/UIPreferences.h"
#include "PerformanceHUD.h"
#include "GPUAssistEngine.h"

using namespace geode::prelude;

namespace fleetapex {

namespace {

PerformanceDashboard* g_open = nullptr;

/// Stage 4A diagnostic prefix: one grep finds the whole UI chain in the log.
constexpr const char* kUiLog = "[APEX-UI]";

constexpr float kRowLineInset = 6.f;
constexpr float kGraphHeight = 84.f;
constexpr float kScaleColumnWidth = 44.f;

/// Requested scale of a cycle button (HUD POSITION / REFRESH RATE).
constexpr float kCycleScale = 0.45f;
/// Smallest scale a cycle button may be squeezed to before it is reported.
constexpr float kMinCycleScale = 0.30f;
/// Clear space between a control's label and its button.
constexpr float kControlGap = 8.f;

cocos2d::ccColor4F toColor4F(cocos2d::ccColor4B color) {
    return {static_cast<float>(color.r) / 255.f, static_cast<float>(color.g) / 255.f,
            static_cast<float>(color.b) / 255.f, static_cast<float>(color.a) / 255.f};
}

cocos2d::ccColor4F toColor4F(cocos2d::ccColor3B color) {
    return {static_cast<float>(color.r) / 255.f, static_cast<float>(color.g) / 255.f,
            static_cast<float>(color.b) / 255.f, 1.f};
}

template <typename Callback>
void forEachMetric(const ui::DashboardModel& model, Callback callback) {
    for (const auto& section : model.sections) {
        for (const auto& metric : section.metrics) callback(metric);
    }
    for (const auto& metric : model.planned.metrics) callback(metric);
}

/// A refresh slower than this is logged (rate-limited), because it is real
/// main-thread work while the game is paused behind the panel.
constexpr double kSlowRefreshLogMs = 25.0;
/// At most one slow-refresh line per this window, so a stalled device cannot
/// turn the diagnostic into an I/O storm.
constexpr double kSlowRefreshLogWindowMs = 2000.0;

} // namespace

PerformanceDashboard::~PerformanceDashboard() {
    if (g_open == this) g_open = nullptr;
}

PerformanceDashboard* PerformanceDashboard::create(FleetCore* core) {
    auto* dashboard = new PerformanceDashboard();
    if (dashboard && dashboard->init(core)) {
        dashboard->autorelease();
        dashboard->show();
        return dashboard;
    }
    log::error("{} dashboard: init failed; panel not shown", kUiLog);
    CC_SAFE_DELETE(dashboard);
    return nullptr;
}

PerformanceDashboard* PerformanceDashboard::get() {
    return g_open;
}

bool PerformanceDashboard::isOpen() {
    return g_open != nullptr;
}

bool PerformanceDashboard::init(FleetCore* core) {
    m_core = core;

    const auto winSize = cocos2d::CCDirector::sharedDirector()->getWinSize();
    const float width = std::max(260.f, std::min(winSize.width - 24.f, 520.f));
    const float height = std::max(210.f, std::min(winSize.height - 24.f, 340.f));

    if (!geode::Popup::init(width, height)) return false;

    setTitle("FLEET APEX", "goldFont.fnt", 0.6f, 18.f);

    const float scrollWidth = width - 14.f;
    const float scrollHeight = height - 44.f;

    m_scroll = geode::ScrollLayer::create(cocos2d::CCSize(scrollWidth, scrollHeight));
    if (!m_scroll) return false;
    m_scroll->ignoreAnchorPointForPosition(true);
    m_scroll->setPosition({7.f, 12.f});
    m_mainLayer->addChild(m_scroll, 5);

    m_content = m_scroll->m_contentLayer;
    if (!m_content) return false;
    m_content->setAnchorPoint({0.f, 0.f});

    m_signature = ui::DashboardSignature();
    m_pendingReason = RebuildReason::Initial;
    refresh();
    // update() is armed in onEnter(). init() runs before the popup is in a
    // running scene, and onEnter() is the one hook that must also re-arm the
    // callback after every exit.

    log::info("{} dashboard: built {:.0f}x{:.0f} panel, {:.0f}x{:.0f} scroll, {} rows, {} controls",
              kUiLog, width, height, scrollWidth, scrollHeight, m_rows.size(), m_controls.size());
    return true;
}

void PerformanceDashboard::onEnter() {
    geode::Popup::onEnter();
    g_open = this;

    // Re-arm the refresh callback on every entry: onExit() stops it and
    // Cocos2d does not restore it, so a reopened panel would otherwise show
    // its first model and never refresh again.
    unscheduleUpdate();
    scheduleUpdate();
    m_sinceRefresh = 0.f;

    // Suppress the gameplay HUD while this modal is up. It is a transient
    // state: ui::current().hudVisible - what the player saved - is never
    // modified here, so closing the panel restores it exactly.
    m_hudSuppressed = true;
    PerformanceHUD::setModalSuppressed(true);

    log::info("{} dashboard: opened (HUD suppressed, saved preference {})", kUiLog,
              ui::current().hudVisible ? "visible" : "hidden");
}

void PerformanceDashboard::onExit() {
    unscheduleUpdate();
    if (g_open == this) g_open = nullptr;
    if (m_hudSuppressed) {
        m_hudSuppressed = false;
        PerformanceHUD::setModalSuppressed(false);
    }
    geode::Popup::onExit();
}

void PerformanceDashboard::onClose(cocos2d::CCObject* sender) {
    // Clear the static handle before the node is removed so nothing can reach a
    // panel that is no longer in the scene graph.
    log::info("{} dashboard: closed", kUiLog);
    if (g_open == this) g_open = nullptr;
    // Release the HUD before the node leaves the scene, so the overlay is back
    // the moment the popup closes rather than on the next update tick.
    if (m_hudSuppressed) {
        m_hudSuppressed = false;
        PerformanceHUD::setModalSuppressed(false);
    }
    geode::Popup::onClose(sender);
}

void PerformanceDashboard::update(float dt) {
    // Never touch the node tree once the panel has left the scene: a scheduled
    // callback that outlives the panel would rebuild nodes nobody can see.
    if (!isRunning() || getParent() == nullptr || m_body == nullptr) return;

    m_sinceSlowLogMs += static_cast<double>(dt) * 1000.0;

    // A preference control asked for a rebuild. It is performed here, on the
    // update tick, never inside the control's own touch callback: rebuilding
    // there would delete the CCMenu (and the CCMenuItem) that Cocos2d is still
    // executing, which is a use-after-free.
    if (m_rebuildPending) {
        m_rebuildPending = false;
        m_sinceRefresh = 0.f;
        refresh();
        refreshBenchmarkBlock();
        refreshCampaignBlock();
        refreshGlProbeBlock();
        return;
    }

    const int hz = ui::current().refreshHz > 0 ? ui::current().refreshHz
                                              : ui::kMinRefreshHz;
    const float interval = 1.f / static_cast<float>(hz);
    m_sinceRefresh += dt;
    if (m_sinceRefresh < interval) return;
    m_sinceRefresh = 0.f;
    refresh();
    // Part of the refresh tick, not of every update: the capture block's text
    // only needs to be current when the panel is, and rewriting it on all 60
    // ticks per second was pure main-thread work while recording.
    refreshBenchmarkBlock();
    refreshCampaignBlock();
    refreshGlProbeBlock();
}

float PerformanceDashboard::contentWidth() const {
    if (!m_scroll) return 300.f;
    return m_scroll->getContentSize().width;
}

float PerformanceDashboard::rowHeight(const ui::Metric& metric) const {
    // RESERVED slots, never the current note count: this is what makes ordinary
    // metric updates incapable of changing the content height.
    return ui::rowHeightForSlots(metric.noteSlots);
}

void PerformanceDashboard::refresh() {
    // The refresh's cost is measured around the work it performs. This is the
    // pause dashboard, not a gameplay callback: two clock reads at the configured
    // 2-4 Hz are negligible and they are what makes a main-thread stall visible
    // in the log instead of merely felt on the device. The capture timing below
    // stays gated on an active capture, so the ledger is unchanged.
    const bool measure = m_core != nullptr && m_core->benchmarkCaptureActive();
    const auto refreshStarted = std::chrono::steady_clock::now();
    m_lastGraphRedrawMs = 0.0;
    m_lastGraphRedrew = false;

    ui::EngineView view;
    if (m_core && m_core->isReady()) {
        view = ui::makeEngineView(*m_core);
    }

    ui::PresentationOptions options;
    options.showGraph = ui::current().showGraph;
    options.showLevelDetails = ui::current().showLevelDetails;
    options.showEngineStatus = ui::current().showEngineStatus;

    const auto model = ui::buildDashboard(view, options);
    const auto signature = signatureOf(model);
    if (signature != m_signature) {
        // Structural change. The scroll offset survives it; the diagnostic
        // names the component so a future position reset is traceable.
        const auto previous = m_signature;
        const std::string changed = signature.changedFields(previous);
        const RebuildReason reason = m_pendingReason;
        m_pendingReason = RebuildReason::Model;
        m_signature = signature;
        rebuild(model, reason, previous, changed);
    } else {
        refreshRows(model);
        drawGraph(model.graph);
    }

    const double elapsed = std::chrono::duration<double, std::milli>(
                               std::chrono::steady_clock::now() - refreshStarted)
                               .count();
    m_lastRefreshMs = elapsed;
    if (elapsed > m_maxRefreshMs) m_maxRefreshMs = elapsed;

    // Rate-limited main-thread stall diagnostic. It names the operation, its
    // duration, the rows/objects it processed and whether a structural rebuild
    // happened, so an ANR report can be matched against it. At most one line per
    // window; never per frame, never on disk.
    if (elapsed >= kSlowRefreshLogMs &&
        m_sinceSlowLogMs >= kSlowRefreshLogWindowMs) {
        m_sinceSlowLogMs = 0.0;
        log::warn("{} dashboard: slow refresh {:.1f} ms ({} rows, {} sections, graph redrew {}, "
                  "{} ms) structural rebuilds so far {}",
                  kUiLog, elapsed, m_rows.size(), model.sections.size(), m_lastGraphRedrew,
                  m_lastGraphRedrawMs, m_structuralRebuilds);
    }

    if (measure && m_core) {
        m_core->recordDashboardTiming(elapsed, m_lastGraphRedrew, m_lastGraphRedrawMs);
    }
}

ui::DashboardSignature PerformanceDashboard::signatureOf(const ui::DashboardModel& model) const {
    // The rule itself lives in ui::dashboardSignatureOf so it is unit-tested
    // against the production model: only section/metric identity, RESERVED note
    // slots, graph visibility and control captions are structural. Values,
    // colours, freshness, context, footer and benchmark counts are not.
    ui::StructureOptions options;
    options.graphVisible = model.showGraph;
    options.controlsKey =
        std::to_string(static_cast<int>(ui::current().hudAnchor)) + "/" +
        std::to_string(ui::current().refreshHz) + "/" +
        (ui::current().hudVisible ? "H" : "h") + "/P" +
        (ui::current().particleBudgetEnabled ? "1" : "0") + "/C" +
        std::to_string(ui::current().particleBudgetCap) + "/S" +
        (m_core && m_core->particleBudgetSupported() ? "1" : "0") + "/T" +
        std::to_string(ui::current().targetFps) + "/M" +
        operatingModeId(ui::current().operatingMode) + "/E" +
        (modePolicyOf(ui::current().operatingMode).experimentalActions ? "1" : "0");
    return ui::dashboardSignatureOf(model, options);
}

// ---------------------------------------------------------------------------
// Construction of the node tree
// ---------------------------------------------------------------------------

void PerformanceDashboard::rebuild(const ui::DashboardModel& model, RebuildReason reason,
                                   const ui::DashboardSignature& previous,
                                   const std::string& changedFields) {
    // ---- 1. Where is the player now? --------------------------------------
    // Captured before any node is replaced. The content layer's y *is* the
    // scroll position (anchor (0,0); 0 is the bottom, viewport - contentHeight
    // the top). The previous implementation called moveToTop() here, which is
    // exactly what threw the player back to OVERVIEW whenever the model changed
    // structure while they were reading the lower sections.
    const float viewportHeight = m_scroll ? m_scroll->getContentSize().height : 0.f;
    const float previousContentHeight = m_content ? m_content->getContentSize().height : 0.f;
    const float previousOffset =
        (m_content && previousContentHeight > 0.f)
            ? ui::scrollFromTopFromContentY(m_content->getPositionY(), previousContentHeight,
                                            viewportHeight)
            : 0.f;

    if (m_body) {
        // m_layout is a child of m_body and is removed with that subtree.
        m_body->removeFromParentAndCleanup(true);
        m_body = nullptr;
        m_layout = nullptr;
    }
    m_rows.clear();
    m_controls.clear();
    m_graph = GraphNodes();
    m_benchmark = BenchmarkNodes();
    m_campaignNodes = CampaignNodes();
    m_contextNode = nullptr;
    m_footerNode = nullptr;
    m_versionNode = nullptr;
    ++m_structuralRebuilds;
    // The nodes were replaced: the next draw must rebuild the plot even if the
    // model happens to look identical to the signature.
    m_graphSignature = ui::GraphFrameSignature();

    // Two nodes, two jobs:
    //  * m_body   - the cull shim, and the only direct child of the scroll
    //               content layer; it carries the whole content rectangle.
    //  * m_layout - the top-down layout space the dashboard children hang
    //               from; its origin is the top edge of the content.
    // See the geometry block at the end of rebuild() for the numbers.
    m_body = cocos2d::CCNode::create();
    if (!m_body) return;
    m_body->setAnchorPoint({0.f, 1.f});
    m_content->addChild(m_body, 1);

    m_layout = cocos2d::CCNode::create();
    if (!m_layout) return;
    // No rectangle of its own: this node exists only to place the origin of the
    // child coordinate space on the top edge of the body.
    m_layout->setContentSize({0.f, 0.f});
    m_layout->setAnchorPoint({0.f, 0.f});
    m_body->addChild(m_layout, 1);

    m_cursor = 0.f;

    // Context line: which level and session these numbers belong to. It is a
    // fixed slot updated in place, so a level change or a new session id can no
    // longer rebuild the panel.
    m_contextNode = ui::makeLabel(model.context, 0.30f);
    if (m_contextNode) {
        m_contextNode->setColor(ui::colorDim());
        m_contextNode->setPosition({kRowLineInset, -(m_cursor + 8.f)});
        m_layout->addChild(m_contextNode, 2);
    }
    m_cursor += 20.f;

    for (const auto& section : model.sections) {
        addHeader(section.title);
        for (const auto& metric : section.metrics) {
            addRow(metric);
        }
        if (model.showGraph && section.title == "FRAME TIMING") {
            addGraphBlock(model.graph);
        }
    }

    addHeader("DISPLAY");
    addControls();

    // The consent control's trade-off is stated next to it, not hidden in a
    // separate screen. Off by default; only the player's explicit action can
    // enable it, and no profile or thermal state does so for them.
    m_cursor += 2.f;
    {
        auto* note = ui::makeLabel(
            "Particle budget lowers visual particle density on newly created "
            "systems; it is off by default.", 0.25f);
        if (note) {
            note->setColor(ui::colorDim());
            note->setPosition({kRowLineInset, -(m_cursor + 6.f)});
            m_layout->addChild(note, 2);
        }
        m_cursor += 14.f;
    }

    addBenchmarkBlock();
    addCampaignBlock();
    addGpuComputeBlock();
    addGpuRendererBlock();

    addHeader(model.planned.title);
    for (const auto& metric : model.planned.metrics) {
        addRow(metric);
    }

    addFooter(model.footer);

    m_contentHeight = m_cursor + 10.f;

    // -----------------------------------------------------------------------
    // Stage 4A geometry, applied *before* the scroll layer touches its content
    // layer: setContentLayerSize() and the scroll restore below both reach the
    // content layer's setPosition(), and that is the call that culls.
    //
    // Reference space is the content layer. Its anchor is (0, 0), so content
    // y == 0 is the bottom of the content and y == m_contentHeight its top.
    //
    // m_body is the only direct child of the content layer, so it is the node
    // the cull sees. GenericContentLayer::Impl::setPosition() runs, for every
    // child of the content layer:
    //
    //     childY      = contentLayer.y + child.position.y
    //     childTop    = scaleY * (childY + (1 - anchor.y) * height)
    //     childBottom = scaleY * (childY - anchor.y * height)
    //     visible     = childTop > 0 && childBottom < viewportHeight
    //
    // With position (0, m_contentHeight), anchor (0, 1) and size (w, height)
    // the body's rectangle is [0, m_contentHeight], so childBottom is
    // contentLayer.y, which lies in [viewportHeight - m_contentHeight, 0] at
    // every scroll position and is therefore < viewportHeight, while childTop
    // > 0. The body stays drawn at the top, the middle and the bottom of the
    // scroll range. (A zero-sized body at the content top made childTop ==
    // childBottom == viewportHeight, so `viewportHeight < viewportHeight`
    // failed and the whole dashboard interior was switched off in one call.)
    //
    // That rectangle is only a cull shim, though. Cocos2d places a node's
    // children relative to that node's lower-left corner, i.e.
    // position - anchorPoint * contentSize, so the body's origin is the
    // *bottom* of the content: children positioned downwards from 0 with
    // negative y would land below the content area and inside no visible
    // pixel. m_layout is the space the add* helpers lay out in - a node with
    // no size of its own placed at body y == m_contentHeight - so its origin
    // is the top edge of the content and a child at y = -d is drawn at
    // m_contentHeight - d, exactly where it was meant to go.
    // -----------------------------------------------------------------------
    m_body->setContentSize({contentWidth(), m_contentHeight});
    m_body->setAnchorPoint({0.f, 1.f});
    m_body->setPosition({0.f, m_contentHeight});

    m_layout->setPosition({0.f, m_contentHeight});

    m_content->setContentSize({contentWidth(), m_contentHeight});

    // ---- 2. Put the player back where they were ---------------------------
    // moveToTop() is deliberately NOT called any more: the captured offset is
    // clamped against the new content height (shorter content pulls it in) and
    // converted back to a content-layer y. Only the initial build starts at the
    // top, because its captured offset is 0.
    float restoredOffset = previousOffset;
    if (m_scroll) {
        m_scroll->setContentLayerSize({contentWidth(), m_contentHeight});
        restoredOffset = ui::clampScrollFromTop(previousOffset, m_contentHeight, viewportHeight);
        m_content->setPositionY(
            ui::contentYFromScrollFromTop(restoredOffset, m_contentHeight, viewportHeight));
    }

    refreshRows(model);
    drawGraph(model.graph);

    // Stage 4A diagnostics: one line per structural rebuild, never per frame.
    size_t metricCount = 0;
    forEachMetric(model, [&](const ui::Metric&) { ++metricCount; });
    const char* reasonName = reason == RebuildReason::Preference ? "preference"
                            : reason == RebuildReason::Initial    ? "initial"
                                                                  : "model";
    log::info("{} dashboard: rebuilt - {} sections, {} metrics, {} rows, {} controls, graph {}",
              kUiLog, model.sections.size(), metricCount, m_rows.size(), m_controls.size(),
              model.showGraph ? "on" : "off");
    // Rate-limited by construction: one line per structural rebuild, and a
    // rebuild happens only when the signature actually changed (or the player
    // moved a preference). Never per frame.
    log::info("{} dashboard: rebuild reason={} changed [{}] scroll {:.0f} -> {:.0f} (max {:.0f}), "
              "content h {:.0f} -> {:.0f}",
              kUiLog, reasonName, changedFields.empty() ? "none" : changedFields.c_str(),
              previousOffset, restoredOffset, ui::scrollRange(m_contentHeight, viewportHeight),
              previousContentHeight, m_contentHeight);
    if (reason != RebuildReason::Initial) {
        log::info("{} dashboard: signature was [{}]", kUiLog, previous.summary());
        log::info("{} dashboard: signature now [{}]", kUiLog, m_signature.summary());
    }
    log::info("{} dashboard: layout - viewport {:.0f}x{:.0f}, content h {:.0f} at y {:.0f}, "
              "body y {:.0f} size {:.0f}x{:.0f} visible {}, layout y {:.0f}",
              kUiLog, m_scroll ? m_scroll->getContentSize().width : 0.f,
              m_scroll ? m_scroll->getContentSize().height : 0.f,
              m_content->getContentSize().height, m_content->getPositionY(),
              m_body->getPositionY(), m_body->getContentSize().width,
              m_body->getContentSize().height, m_body->isVisible() ? "yes" : "no",
              m_layout ? m_layout->getPositionY() : 0.f);
}

void PerformanceDashboard::addHeader(const std::string& title) {
    m_cursor += 6.f;

    auto* label = ui::makeLabel(title, 0.40f);
    if (label) {
        label->setColor(ui::colorAccent());
        label->setPosition({kRowLineInset, -(m_cursor + 8.f)});
        m_layout->addChild(label, 2);
    }

    auto* line = cocos2d::CCDrawNode::create();
    if (line) {
        const float y = -(m_cursor + 17.f);
        line->drawSegment({kRowLineInset, y}, {contentWidth() - kRowLineInset, y}, 0.6f,
                          toColor4F(ui::colorRowLine()));
        m_layout->addChild(line, 1);
    }

    m_cursor += 22.f;
}

void PerformanceDashboard::addRow(const ui::Metric& metric) {
    Row row;
    row.label = metric.label;

    row.labelNode = ui::makeLabel(metric.label, 0.33f);
    if (row.labelNode) {
        row.labelNode->setColor(ui::colorDim());
        row.labelNode->setPosition({kRowLineInset, -(m_cursor + 8.f)});
        m_layout->addChild(row.labelNode, 2);
    }

    row.valueNode = ui::makeRightLabel(metric.value, 0.35f);
    if (row.valueNode) {
        row.valueNode->setColor(ui::stateColor(metric.state));
        row.valueNode->setPosition({contentWidth() - kRowLineInset, -(m_cursor + 8.f)});
        m_layout->addChild(row.valueNode, 2);
    }

    // One node per RESERVED slot, created once. An empty slot keeps its space
    // and its node: text changes are setString() on an existing label, so a
    // note appearing or disappearing never creates, deletes or moves anything.
    for (size_t i = 0; i < metric.noteSlots; ++i) {
        auto* note = ui::makeLabel(i < metric.noteLines.size() ? metric.noteLines[i]
                                                              : std::string(),
                                   0.27f);
        if (!note) continue;
        note->setColor(ui::colorDim());
        note->setPosition({kRowLineInset + 6.f,
                           -(m_cursor + 8.f +
                             ui::kRowNoteLineHeight * static_cast<float>(i + 1))});
        m_layout->addChild(note, 2);
        row.noteNodes.push_back(note);
    }

    m_rows.push_back(row);
    m_cursor += rowHeight(metric);
}

void PerformanceDashboard::addGraphBlock(const ui::GraphModel& graph) {
    (void)graph;

    const float plotWidth = std::max(80.f, contentWidth() - 12.f - kScaleColumnWidth);
    const float plotHeight = kGraphHeight;
    const float boxBottom = -(m_cursor + 12.f + plotHeight);

    m_graph.width = plotWidth;
    m_graph.height = plotHeight;

    m_graph.grid = cocos2d::CCDrawNode::create();
    if (m_graph.grid) {
        const auto border = toColor4F(ui::colorRowLine());
        m_graph.grid->drawRect({0.f, 0.f}, {plotWidth, plotHeight}, toColor4F({16, 22, 30, 220}),
                               0.8f, border, cocos2d::BorderAlignment::Inside);
        for (int i = 1; i <= 3; ++i) {
            const float y = plotHeight * static_cast<float>(i) / 4.f;
            m_graph.grid->drawSegment({0.f, y}, {plotWidth, y}, 0.5f,
                                      toColor4F({40, 52, 66, 170}));
        }
        m_graph.grid->setPosition({kRowLineInset, boxBottom});
        m_layout->addChild(m_graph.grid, 1);
    }

    m_graph.data = cocos2d::CCDrawNode::create();
    if (m_graph.data) {
        m_graph.data->setPosition({kRowLineInset, boxBottom});
        m_layout->addChild(m_graph.data, 2);
    }

    const float scaleX = kRowLineInset + plotWidth + 4.f;
    m_graph.scaleTop = ui::makeLabel("", 0.25f);
    if (m_graph.scaleTop) {
        m_graph.scaleTop->setColor(ui::colorDim());
        m_graph.scaleTop->setPosition({scaleX, boxBottom + plotHeight - 4.f});
        m_layout->addChild(m_graph.scaleTop, 2);
    }
    m_graph.scaleMid = ui::makeLabel("", 0.25f);
    if (m_graph.scaleMid) {
        m_graph.scaleMid->setColor(ui::colorDim());
        m_graph.scaleMid->setPosition({scaleX, boxBottom + plotHeight * 0.5f});
        m_layout->addChild(m_graph.scaleMid, 2);
    }
    m_graph.scaleBottom = ui::makeLabel("0 ms", 0.25f);
    if (m_graph.scaleBottom) {
        m_graph.scaleBottom->setColor(ui::colorDim());
        m_graph.scaleBottom->setPosition({scaleX, boxBottom + 4.f});
        m_layout->addChild(m_graph.scaleBottom, 2);
    }

    m_graph.caption = ui::makeLabel("", 0.25f);
    if (m_graph.caption) {
        m_graph.caption->setColor(ui::colorDim());
        m_graph.caption->setPosition({kRowLineInset, boxBottom - 9.f});
        m_layout->addChild(m_graph.caption, 2);
    }

    m_graph.empty = ui::makeLabel("", 0.30f);
    if (m_graph.empty) {
        m_graph.empty->setColor(ui::colorDim());
        m_graph.empty->setAnchorPoint({0.5f, 0.5f});
        m_graph.empty->setPosition({kRowLineInset + plotWidth * 0.5f,
                                    boxBottom + plotHeight * 0.5f});
        m_layout->addChild(m_graph.empty, 3);
    }

    m_cursor += 12.f + plotHeight + 22.f;
}

void PerformanceDashboard::addControls() {
    const auto& prefs = ui::current();

    auto addToggle = [this](const char* label, bool on, cocos2d::SEL_MenuHandler callback) {
        auto* text = ui::makeLabel(label, 0.33f);
        if (text) {
            text->setColor(ui::colorText());
            text->setPosition({kRowLineInset, -(m_cursor + 9.f)});
            m_layout->addChild(text, 2);
        }

        Control control;
        control.id = label;
        control.menu = cocos2d::CCMenu::create();
        if (control.menu) {
            control.menu->setPosition({contentWidth() - 24.f, -(m_cursor + 9.f)});
            control.toggler = CCMenuItemToggler::createWithStandardSprites(this, callback, 0.7f);
            if (control.toggler) {
                control.toggler->toggle(on);
                control.menu->addChild(control.toggler);
            }
            m_layout->addChild(control.menu, 4);
        }
        m_controls.push_back(control);
        m_cursor += 20.f;
    };

    auto addCycle = [this](const char* label, const std::string& value,
                           cocos2d::SEL_MenuHandler callback) {
        float labelWidth = 0.f;
        auto* text = ui::makeLabel(label, 0.33f);
        if (text) {
            text->setColor(ui::colorText());
            text->setPosition({kRowLineInset, -(m_cursor + 9.f)});
            m_layout->addChild(text, 2);
            labelWidth = text->getContentSize().width * text->getScale();
        }

        Control control;
        control.id = label;
        control.menu = cocos2d::CCMenu::create();
        if (control.menu) {
            // Built at natural size and scaled here, so the width used for the
            // layout is exactly what is drawn. The old code created the sprite
            // at scale 0.45 and then multiplied its content size by 0.45 *again*
            // to place it; ButtonSprite's content size already accounts for the
            // scale it was created with, so the button was placed ~55% too far
            // right and its label ran over the popup's right border.
            control.buttonSprite =
                ButtonSprite::create(value.c_str(), "bigFont.fnt", "GJ_button_05.png", 1.f);
            if (control.buttonSprite) {
                const float rawWidth = control.buttonSprite->getContentSize().width;
                const auto layout =
                    ui::layoutCycleControl(contentWidth(), kRowLineInset, labelWidth, rawWidth,
                                           kCycleScale, kControlGap, kMinCycleScale);
                control.buttonSprite->setScale(layout.scale);
                control.button =
                    CCMenuItemSpriteExtra::create(control.buttonSprite, this, callback);
                if (control.button) {
                    control.menu->setPosition({layout.centreX, -(m_cursor + 9.f)});
                    control.menu->addChild(control.button);
                    if (!layout.requestedScale) {
                        log::info("{} dashboard: '{}' button scaled to {:.2f} to fit {:.0f}px "
                                  "content (right edge {:.1f})",
                                  kUiLog, label, layout.scale, contentWidth(), layout.rightEdge);
                    }
                    if (layout.overlapsLabel) {
                        log::warn("{} dashboard: '{}' button is tight against its label at "
                                  "{:.0f}px content width",
                                  kUiLog, label, contentWidth());
                    }
                }
            }
            m_layout->addChild(control.menu, 4);
        }
        m_controls.push_back(control);
        m_cursor += 20.f;
    };

    addToggle("HUD OVERLAY", prefs.hudVisible,
              menu_selector(PerformanceDashboard::onToggleHud));
    addToggle("FRAME-TIME GRAPH", prefs.showGraph,
              menu_selector(PerformanceDashboard::onToggleGraph));
    addToggle("LEVEL DETAILS", prefs.showLevelDetails,
              menu_selector(PerformanceDashboard::onToggleLevelDetails));
    addToggle("ENGINE STATUS", prefs.showEngineStatus,
              menu_selector(PerformanceDashboard::onToggleEngineStatus));
    addCycle("HUD POSITION", ui::anchorName(prefs.hudAnchor),
             menu_selector(PerformanceDashboard::onCycleAnchor));
    addCycle("REFRESH RATE", ui::refreshName(prefs.refreshHz),
             menu_selector(PerformanceDashboard::onCycleRate));

    // --- Operational mode ------------------------------------------------
    // The caption is the current mode, so the disclosure is visible without a
    // separate screen. Cycling it is the only way into a more expensive mode;
    // nothing in the engine promotes it, and the choice is persisted as the
    // player's explicit selection.
    addCycle("OPERATING MODE", ui::modeName(prefs.operatingMode),
             menu_selector(PerformanceDashboard::onCycleOperatingMode));

    // --- GAME WORKLOAD OPTIMISATIONS --------------------------------------
    // Only features that can change Geometry Dash's own work appear here. A
    // control is disabled with a stated reason when the capability cannot run;
    // none of them silently accepts input.
    addHeader("GAME WORKLOAD OPTIMISATIONS");

    auto addNote = [this](const char* text) {
        auto* note = ui::makeLabel(text, 0.24f);
        if (note) {
            note->setColor(ui::colorDim());
            note->setPosition({kRowLineInset, -(m_cursor + 6.f)});
            m_layout->addChild(note, 2);
        }
        m_cursor += 14.f;
    };

    // CPU sprite draw fast-path. The toggle shows the CONFIRMED runtime state,
    // not the saved preference: a consent the executor could not apply shows
    // off, and the note under it says why.
    const bool experimental = modePolicyOf(prefs.operatingMode).experimentalActions;
    const bool fastPathActive = m_core != nullptr && m_core->spriteFastPathActive();
    addToggle("CPU SPRITE FAST-PATH", fastPathActive,
              menu_selector(PerformanceDashboard::onToggleSpriteFastPath));
    if (!m_controls.empty() && !experimental && m_controls.back().toggler) {
        m_controls.back().toggler->setEnabled(false);
    }
    addNote(experimental
                ? "EXPERIMENTAL, UNMEASURED: skips only sprites that cannot draw a pixel"
                : "UNAVAILABLE: REQUIRES EXPERIMENTAL MODE");

    // Particle allocation budget. On a platform with no verified hook BOTH the
    // toggle and the cap selector are disabled: changing a cap that cannot be
    // applied would be a misleading control.
    const bool supported = m_core && m_core->particleBudgetSupported();
    addToggle("PARTICLE BUDGET", supported && prefs.particleBudgetEnabled,
              menu_selector(PerformanceDashboard::onToggleParticleBudget));
    if (!m_controls.empty() && !supported && m_controls.back().toggler) {
        // Never draw an unsupported consent as switched on: the saved value
        // may have come from a platform where the hook does exist.
        m_controls.back().toggler->toggle(false);
        m_controls.back().toggler->setEnabled(false);
    }
    addCycle("PARTICLE CAP", ui::particleCapName(prefs.particleBudgetCap),
             menu_selector(PerformanceDashboard::onCycleParticleCap));
    if (!m_controls.empty() && !supported && m_controls.back().button) {
        m_controls.back().button->setEnabled(false);
    }
    addNote(supported ? "Applies to newly created particle systems (creation time only)"
                      : "UNAVAILABLE ON THIS PLATFORM: no verified particle hook");

    // --- FLEET APEX OVERHEAD ----------------------------------------------
    // These reduce the MOD's analysis work. They are never presented as a game
    // optimisation, because Geometry Dash's workload does not change.
    addHeader("FLEET APEX OVERHEAD (NOT A GAME OPTIMISATION)");
    addToggle("DIAGNOSTICS WORKLOAD", prefs.diagnosticsWorkloadReduction,
              menu_selector(PerformanceDashboard::onToggleDiagnosticsWorkload));
    addNote("Reduces the mod's own analysis cadence and slice size; game work is unchanged");
}

void PerformanceDashboard::addFooter(const std::string& text) {
    m_cursor += 8.f;
    m_footerNode = ui::makeLabel(text, 0.25f);
    if (m_footerNode) {
        m_footerNode->setColor(ui::colorDim());
        m_footerNode->setPosition({kRowLineInset, -(m_cursor + 6.f)});
        m_layout->addChild(m_footerNode, 2);
    }
    m_versionNode = ui::makeLabel(
        m_core && m_core->isReady() ? m_core->getFullVersion() : "", 0.25f);
    if (m_versionNode) {
        m_versionNode->setColor(ui::colorDim());
        m_versionNode->setPosition({kRowLineInset, -(m_cursor + 16.f)});
        m_layout->addChild(m_versionNode, 2);
    }
    m_cursor += 24.f;
}

// ---------------------------------------------------------------------------
// Data refresh (no node churn)
// ---------------------------------------------------------------------------

void PerformanceDashboard::refreshRows(const ui::DashboardModel& model) {
    auto setText = [](cocos2d::CCLabelBMFont* label, const std::string& text) {
        if (!label) return;
        if (label->getString() != nullptr && text == std::string(label->getString())) return;
        label->setString(text.c_str());
    };

    // Dynamic text in fixed slots: rewritten when the text changes, never a
    // reason to rebuild (and never a reason to move anything).
    setText(m_contextNode, model.context);
    setText(m_footerNode, model.footer);
    if (m_versionNode && m_core) {
        setText(m_versionNode, m_core->isReady() ? m_core->getFullVersion() : std::string());
    }

    size_t index = 0;
    forEachMetric(model, [&](const ui::Metric& metric) {
        if (index >= m_rows.size()) return;
        Row& row = m_rows[index];

        if (row.valueNode) {
            if (row.valueNode->getString() == nullptr ||
                metric.value != std::string(row.valueNode->getString())) {
                row.valueNode->setString(metric.value.c_str());
            }
            // setColor walks the label's quads, so it is applied only when the
            // state really changed (v0.7.6). Re-applying an identical colour on
            // every 4 Hz refresh was per-refresh work with no visible effect.
            if (!row.hasState || row.state != metric.state) {
                row.valueNode->setColor(ui::stateColor(metric.state));
                row.state = metric.state;
                row.hasState = true;
            }
        }

        // Every reserved slot is updated; a slot with no text is cleared in
        // place and keeps its layout space, so the rows below never move.
        for (size_t i = 0; i < row.noteNodes.size(); ++i) {
            const std::string line =
                i < metric.noteLines.size() ? metric.noteLines[i] : std::string();
            setText(row.noteNodes[i], line);
        }
        ++index;
    });
}

void PerformanceDashboard::drawGraph(const ui::GraphModel& graph) {
    if (!m_graph.data) return;

    // What is actually plotted. A refresh redraws only when this changes:
    // v0.7.5 Beta 1 cleared and rebuilt the plot on every refresh (4 Hz by
    // default), so identical history was redrawn repeatedly and the plot
    // flashed. The labels below are likewise rewritten only when their text
    // changes, because CCLabelBMFont::setString rebuilds the label texture.
    const auto next = ui::graphSignatureOf(graph.points, graph.available, graph.scaleMaxMs);
    const bool redraw = ui::graphNeedsRedraw(m_graphSignature, next);
    m_graphSignature = next;

    auto setText = [](cocos2d::CCLabelBMFont* label, const std::string& text) {
        if (!label) return;
        if (label->getString() != nullptr && text == std::string(label->getString())) return;
        label->setString(text.c_str());
    };

    setText(m_graph.scaleTop,
            graph.available ? (ui::formatMs(graph.scaleMaxMs, 1) + " ms") : std::string());
    setText(m_graph.scaleMid,
            graph.available ? (ui::formatMs(graph.scaleMaxMs * 0.5, 1) + " ms")
                            : std::string());
    setText(m_graph.caption, graph.available ? graph.caption : std::string());
    setText(m_graph.empty, graph.available ? std::string() : graph.emptyReason);

    if (!redraw) return;

    // Recorded so the dashboard refresh can report the plot's own cost rather
    // than attributing the whole refresh to the graph. Only timed while a
    // capture is running.
    const bool measure = m_core != nullptr && m_core->benchmarkCaptureActive();
    const auto redrawStart =
        measure ? std::chrono::steady_clock::now() : std::chrono::steady_clock::time_point();
    m_lastGraphRedrew = true;

    ++m_graphRedraws;
    m_graph.data->clear();
    if (!next.available) {
        if (measure) {
            m_lastGraphRedrawMs = std::chrono::duration<double, std::milli>(
                                      std::chrono::steady_clock::now() - redrawStart)
                                      .count();
        }
        return;
    }

    const float width = m_graph.width;
    const float height = m_graph.height;
    const size_t count = graph.points.size();

    const auto normalColor = toColor4F(ui::colorAccent());
    const auto spikeColor = toColor4F(ui::colorWarning());

    auto pointAt = [&](size_t i) {
        const float x = count > 1
                            ? width * static_cast<float>(i) / static_cast<float>(count - 1)
                            : width * 0.5f;
        const float y = std::max(0.f, std::min(1.f, graph.points[i].normalised)) * height;
        return cocos2d::CCPoint{x, y};
    };

    if (count == 1) {
        m_graph.data->drawDot(pointAt(0), 1.6f,
                              graph.points[0].spike ? spikeColor : normalColor);
        if (measure) {
            m_lastGraphRedrawMs = std::chrono::duration<double, std::milli>(
                                      std::chrono::steady_clock::now() - redrawStart)
                                      .count();
        }
        return;
    }

    for (size_t i = 1; i < count; ++i) {
        const auto color = graph.points[i].spike ? spikeColor : normalColor;
        m_graph.data->drawSegment(pointAt(i - 1), pointAt(i), graph.points[i].spike ? 1.8f : 1.2f,
                                  color);
    }

    if (measure) {
        m_lastGraphRedrawMs = std::chrono::duration<double, std::milli>(
                                  std::chrono::steady_clock::now() - redrawStart)
                                  .count();
    }
}

// ---------------------------------------------------------------------------
// Diagnostics benchmark capture
// ---------------------------------------------------------------------------

void PerformanceDashboard::addBenchmarkBlock() {
    addHeader("BENCHMARK CAPTURE (DIAGNOSTIC)");

    // Preset cycle: the run label and the conditions string both come from it,
    // so a capture taken on a phone is identifiable without a keyboard. It never
    // starts a capture; START does that.
    {
        const auto& prefs = ui::current();
        const std::string value = ui::benchmarkPresetLabel(prefs.benchmarkPreset);

        float labelWidth = 0.f;
        auto* text = ui::makeLabel("RUN PRESET", 0.33f);
        if (text) {
            text->setColor(ui::colorText());
            text->setPosition({kRowLineInset, -(m_cursor + 9.f)});
            m_layout->addChild(text, 2);
            labelWidth = text->getContentSize().width * text->getScale();
        }

        auto* menu = cocos2d::CCMenu::create();
        if (menu) {
            auto* sprite = ButtonSprite::create(value.c_str(), "bigFont.fnt", "GJ_button_05.png", 1.f);
            if (sprite) {
                const float rawWidth = sprite->getContentSize().width;
                const auto layout = ui::layoutCycleControl(contentWidth(), kRowLineInset,
                                                           labelWidth, rawWidth, kCycleScale,
                                                           kControlGap, kMinCycleScale);
                sprite->setScale(layout.scale);
                auto* button = CCMenuItemSpriteExtra::create(
                    sprite, this, menu_selector(PerformanceDashboard::onCycleBenchmarkPreset));
                if (button) {
                    menu->setPosition({layout.centreX, -(m_cursor + 9.f)});
                    menu->addChild(button);
                }
            }
            m_layout->addChild(menu, 4);
        }
        m_cursor += 20.f;
    }

    // Explicit frame-rate target. The capture path prefers the engine's own
    // configured target and falls back to this selection; it is never silently
    // assumed to be 60 FPS.
    {
        const auto& prefs = ui::current();
        const std::string value = ui::targetFpsName(prefs.targetFps);

        float labelWidth = 0.f;
        auto* text = ui::makeLabel("TARGET FPS", 0.33f);
        if (text) {
            text->setColor(ui::colorText());
            text->setPosition({kRowLineInset, -(m_cursor + 9.f)});
            m_layout->addChild(text, 2);
            labelWidth = text->getContentSize().width * text->getScale();
        }

        auto* menu = cocos2d::CCMenu::create();
        if (menu) {
            auto* sprite = ButtonSprite::create(value.c_str(), "bigFont.fnt", "GJ_button_05.png", 1.f);
            if (sprite) {
                const float rawWidth = sprite->getContentSize().width;
                const auto layout = ui::layoutCycleControl(contentWidth(), kRowLineInset,
                                                           labelWidth, rawWidth, kCycleScale,
                                                           kControlGap, kMinCycleScale);
                sprite->setScale(layout.scale);
                auto* button = CCMenuItemSpriteExtra::create(
                    sprite, this, menu_selector(PerformanceDashboard::onCycleTargetFps));
                if (button) {
                    menu->setPosition({layout.centreX, -(m_cursor + 9.f)});
                    menu->addChild(button);
                }
            }
            m_layout->addChild(menu, 4);
        }
        m_cursor += 20.f;
    }

    // Truthfulness: the preset is a label, not a mode. A capture always runs
    // with FLEET APEX active, so it can never be presented as a game-only
    // baseline.
    {
        auto* note = ui::makeLabel(
            "NO MOD (EXTERNAL) is a label, not a mode: every capture runs with FLEET APEX "
            "active. A game-only baseline needs the mod disabled.",
            0.24f);
        if (note) {
            note->setColor(ui::colorDim());
            note->setPosition({kRowLineInset, -(m_cursor + 6.f)});
            m_layout->addChild(note, 2);
        }
        m_cursor += 14.f;
    }

    auto addStatusRow = [this](const char* label, cocos2d::CCLabelBMFont*& valueNode) {
        auto* text = ui::makeLabel(label, 0.33f);
        if (text) {
            text->setColor(ui::colorText());
            text->setPosition({kRowLineInset, -(m_cursor + 9.f)});
            m_layout->addChild(text, 2);
        }
        valueNode = ui::makeRightLabel("-", 0.35f);
        if (valueNode) {
            valueNode->setColor(ui::colorDim());
            valueNode->setPosition({contentWidth() - kRowLineInset, -(m_cursor + 9.f)});
            m_layout->addChild(valueNode, 2);
        }
        m_cursor += 20.f;
    };

    // New labels: the colour cache must be dropped with the old nodes.
    m_benchmarkStateShownValid = false;
    m_benchmarkResultShownValid = false;

    addStatusRow("CAPTURE STATE", m_benchmark.state);
    addStatusRow("FRAMES RECORDED", m_benchmark.frames);
    addStatusRow("LAST CAPTURE", m_benchmark.result);

    // START / STOP / EXPORT. Explicit developer actions only; a fresh install
    // never starts a capture and the recorder's buffers stay unallocated.
    auto* menu = cocos2d::CCMenu::create();
    if (menu) {
        auto makeButton = [this](const char* label, cocos2d::SEL_MenuHandler callback) {
            auto* sprite = ButtonSprite::create(label, "bigFont.fnt", "GJ_button_01.png", 1.f);
            if (!sprite) return static_cast<CCMenuItemSpriteExtra*>(nullptr);
            sprite->setScale(0.42f);
            return CCMenuItemSpriteExtra::create(sprite, this, callback);
        };

        m_benchmark.startButton =
            makeButton("START", menu_selector(PerformanceDashboard::onStartBenchmark));
        m_benchmark.stopButton =
            makeButton("STOP", menu_selector(PerformanceDashboard::onStopBenchmark));
        m_benchmark.exportButton =
            makeButton("EXPORT", menu_selector(PerformanceDashboard::onExportBenchmark));
        if (m_benchmark.startButton) menu->addChild(m_benchmark.startButton);
        if (m_benchmark.stopButton) menu->addChild(m_benchmark.stopButton);
        if (m_benchmark.exportButton) menu->addChild(m_benchmark.exportButton);
        menu->alignItemsHorizontallyWithPadding(4.f);
        menu->setPosition({contentWidth() * 0.5f, -(m_cursor + 10.f)});
        m_layout->addChild(menu, 4);
    }
    m_cursor += 22.f;

    m_benchmark.exportNote = ui::makeLabel("recording is off by default; capture is a diagnostic action",
                                          0.25f);
    if (m_benchmark.exportNote) {
        m_benchmark.exportNote->setColor(ui::colorDim());
        m_benchmark.exportNote->setPosition({kRowLineInset, -(m_cursor + 6.f)});
        m_layout->addChild(m_benchmark.exportNote, 2);
    }
    m_cursor += 14.f;

    refreshBenchmarkBlock();
}

void PerformanceDashboard::refreshBenchmarkBlock() {
    if (!m_core) return;
    const auto& recorder = m_core->benchmarkRecorder();
    const auto& stats = recorder.stats();
    const ui::BenchmarkCaptureState state = ui::describeBenchmarkCapture(
        recorder.isRecording(), recorder.hasResult(), stats.complete, stats.truncated,
        recorder.frameCount(), BenchmarkRecorder::kFrameCapacity);

    // Strings and colours are rewritten only when they changed, so a running
    // capture does not rebuild label textures (or the panel) every tick.
    auto setText = [](cocos2d::CCLabelBMFont* label, const std::string& text) {
        if (!label) return;
        if (label->getString() == nullptr || text != std::string(label->getString())) {
            label->setString(text.c_str());
        }
    };
    auto setColor = [](cocos2d::CCLabelBMFont* label, ui::ValueState valueState,
                       ui::ValueState& lastState, bool& hasState) {
        if (!label) return;
        if (!hasState || lastState != valueState) {
            label->setColor(ui::stateColor(valueState));
            lastState = valueState;
            hasState = true;
        }
    };

    setText(m_benchmark.state, state.stateText);
    setColor(m_benchmark.state, state.state, m_benchmarkStateShown,
             m_benchmarkStateShownValid);
    setText(m_benchmark.frames, state.framesText);
    setText(m_benchmark.result, state.resultText);
    setColor(m_benchmark.result, state.resultState, m_benchmarkResultShown,
             m_benchmarkResultShownValid);

    if (m_benchmark.exportNote && !m_benchmarkExportNote.empty()) {
        if (m_benchmark.exportNote->getString() == nullptr ||
            m_benchmarkExportNote != std::string(m_benchmark.exportNote->getString())) {
            m_benchmark.exportNote->setString(m_benchmarkExportNote.c_str());
        }
    }

    if (m_benchmark.startButton) m_benchmark.startButton->setEnabled(!recorder.isRecording());
    if (m_benchmark.stopButton) m_benchmark.stopButton->setEnabled(recorder.isRecording());
    if (m_benchmark.exportButton) {
        // A stopped capture with zero accepted gameplay frames is an EMPTY
        // CAPTURE, not a benchmark: it can never be exported as a result.
        const bool exportable = recorder.hasResult() && stats.hasData && stats.frames > 0 &&
                                !recorder.isRecording();
        m_benchmark.exportButton->setEnabled(exportable);
    }
}

void PerformanceDashboard::onCycleBenchmarkPreset(cocos2d::CCObject* sender) {
    (void)sender;
    ui::Preferences prefs = ui::current();
    prefs.benchmarkPreset = ui::nextBenchmarkPreset(prefs.benchmarkPreset);
    // A preference write, not a capture action: this only changes the identity a
    // later capture will carry.
    applyPreferences(prefs);
    log::info("{} dashboard: benchmark preset -> {} ({})", kUiLog,
              ui::benchmarkPresetLabel(prefs.benchmarkPreset),
              ui::benchmarkPresetConditions(prefs.benchmarkPreset));
}

void PerformanceDashboard::onCycleTargetFps(cocos2d::CCObject* sender) {
    (void)sender;
    ui::Preferences prefs = ui::current();
    prefs.targetFps = ui::nextTargetFps(prefs.targetFps);
    applyPreferences(prefs);
    log::info("{} dashboard: benchmark target -> {} fps", kUiLog, prefs.targetFps);
}

void PerformanceDashboard::onStartBenchmark(cocos2d::CCObject* sender) {
    (void)sender;
    if (!m_core) return;

    // The capture gate is a configuration flag that is OFF on a fresh install.
    // Pressing START is the explicit developer action that grants it, and it is
    // never persisted, so a restart returns to the disabled default.
    auto config = m_core->getConfig();
    config.enableBenchmarkRecorder = true;
    m_core->setConfig(config);

    const ui::Preferences prefs = ui::current();
    BenchmarkRecorder::Config capture;
    capture.label = ui::benchmarkPresetLabel(prefs.benchmarkPreset);
    capture.conditions = ui::benchmarkPresetConditions(prefs.benchmarkPreset);

    // Frame-budget statistics need the ACTUAL configured target. The engine's
    // animation interval is the configured frame rate; when it cannot be read,
    // the tester's explicit selection is used. 60 is never assumed silently.
    const double animationInterval =
        cocos2d::CCDirector::sharedDirector()->getAnimationInterval();
    const double detected = animationInterval > 0.0 ? 1.0 / animationInterval : 0.0;
    const bool detectedValid = std::isfinite(detected) && detected >= 1.0 && detected <= 1000.0;
    capture.targetFps = detectedValid ? detected : static_cast<double>(prefs.targetFps);

    const bool started = m_core->startBenchmarkCapture(capture);
    log::info("{} dashboard: benchmark capture start -> {} (label '{}', conditions '{}', "
              "target {:.2f} fps from {})",
              kUiLog, started ? "recording" : "refused", capture.label.c_str(),
              capture.conditions.c_str(), capture.targetFps,
              detectedValid ? "engine animation interval" : "explicit selection");
    if (prefs.benchmarkPreset == 0) {
        log::warn("{} dashboard: NO MOD (EXTERNAL) selected - the capture still runs with "
                  "FLEET APEX active, so it is not a mod-off baseline", kUiLog);
    }
    m_benchmarkExportNote = started ? "recording - press STOP, then EXPORT"
                                    : "capture refused (already running or unusable config)";
    refreshBenchmarkBlock();
}

void PerformanceDashboard::onStopBenchmark(cocos2d::CCObject* sender) {
    (void)sender;
    if (!m_core) return;
    const bool stopped = m_core->stopBenchmarkCapture();
    const auto& stats = m_core->benchmarkRecorder().stats();
    log::info("{} dashboard: benchmark capture stop -> {} (frames={} complete={} truncated={})",
              kUiLog, stopped ? "stopped" : "was not recording", stats.frames,
              stats.complete, stats.truncated);
    m_benchmarkExportNote = stopped ? "capture stopped - press EXPORT"
                                    : "no capture was running";
    refreshBenchmarkBlock();
}

void PerformanceDashboard::onExportBenchmark(cocos2d::CCObject* sender) {
    (void)sender;
    if (!m_core) return;
    const auto& recorder = m_core->benchmarkRecorder();
    const auto& stats = recorder.stats();
    if (!recorder.hasResult()) {
        m_benchmarkExportNote = "nothing to export - stop a capture first";
        refreshBenchmarkBlock();
        return;
    }
    if (!stats.hasData || stats.frames == 0) {
        // Zero accepted gameplay frames: a capture that was armed but never saw
        // a frame. It is refused rather than exported as a benchmark.
        m_benchmarkExportNote =
            "EMPTY CAPTURE - no gameplay frames were recorded; resume the level and retry";
        log::warn("{} dashboard: benchmark export refused - empty capture", kUiLog);
        refreshBenchmarkBlock();
        return;
    }

    const std::string json = recorder.toJson();
    const std::string summary = recorder.toSummaryText();
    if (json.empty() || summary.empty()) {
        m_benchmarkExportNote = "export failed: the recorder produced no report";
        refreshBenchmarkBlock();
        return;
    }

    // Export happens here, on a button press in the pause menu - never inside a
    // gameplay callback. Both files go into the mod's own save container.
    const std::filesystem::path directory =
        geode::Mod::get()->getSaveDir() / "benchmarks";
    std::error_code ec;
    std::filesystem::create_directories(directory, ec);

    const std::string base = recorder.runId();
    const std::filesystem::path jsonPath = directory / (base + ".json");
    const std::filesystem::path textPath = directory / (base + ".txt");

    bool wroteJson = false;
    {
        std::ofstream file(jsonPath, std::ios::binary | std::ios::trunc);
        if (file) {
            file << json;
            wroteJson = static_cast<bool>(file);
        }
    }
    bool wroteText = false;
    {
        std::ofstream file(textPath, std::ios::binary | std::ios::trunc);
        if (file) {
            file << summary;
            wroteText = static_cast<bool>(file);
        }
    }

    if (wroteJson && wroteText) {
        m_benchmarkExportNote = "saved " + base + ".json and " + base + ".txt (benchmarks/)";
        log::info("{} dashboard: benchmark exported to {} and {}", kUiLog,
                  jsonPath.string(), textPath.string());
    } else {
        m_benchmarkExportNote = "export failed: could not write into benchmarks/";
        log::warn("{} dashboard: benchmark export failed (json={} text={}, error={})", kUiLog,
                  wroteJson, wroteText, ec ? ec.message() : std::string("write failed"));
    }
    refreshBenchmarkBlock();
}

// ---------------------------------------------------------------------------
// Campaigns, comparison, import and export (v0.7.7)
// ---------------------------------------------------------------------------
//
// Everything below is a pause-menu action. No campaign work runs on a frame
// path: the store is read once when the block is built, and written only on an
// explicit button press. Storage is bounded by the store itself (24 campaigns,
// 64 runs each, 4 MiB) and a save goes through a temporary file + rename.
//
// Nothing here uploads anything. There is no network path in this file.

namespace {

/// Long notes are clipped: a status label is one line and must not push the
/// layout. The full text goes to the log.
std::string campaignClip(const std::string& text, size_t limit = 74) {
    if (text.size() <= limit) return text;
    if (limit <= 3) return text.substr(0, limit);
    return text.substr(0, limit - 3) + "...";
}

} // namespace

void PerformanceDashboard::ensureCampaignStore() {
    if (m_campaignStore) return;

    const std::filesystem::path directory =
        geode::Mod::get()->getSaveDir() / "benchmarks";
    std::error_code ec;
    std::filesystem::create_directories(directory, ec);
    m_campaignPath = (directory / "campaigns.json").string();
    m_importPath = (directory / "import.json").string();

    m_campaignStore = std::make_unique<CampaignStore>();
    if (std::filesystem::exists(m_campaignPath, ec)) {
        std::string error;
        if (!m_campaignStore->load(m_campaignPath, error)) {
            // A store that cannot be read is NOT replaced by an empty one: the
            // user's runs are more valuable than a working button.
            m_campaignWritable = false;
            m_campaignNote = "store unreadable - writes disabled: " + campaignClip(error, 40);
            log::warn("{} dashboard: campaign store load failed at {} ({})", kUiLog,
                      m_campaignPath, error);
        }
    }
}

bool PerformanceDashboard::saveCampaignStore() {
    if (!m_campaignStore) return false;
    if (!m_campaignWritable) {
        m_campaignNote = "not saved: the existing store could not be read";
        return false;
    }
    std::string error;
    if (!m_campaignStore->save(m_campaignPath, error)) {
        m_campaignNote = "not saved: " + campaignClip(error, 50);
        log::warn("{} dashboard: campaign save failed ({})", kUiLog, error);
        return false;
    }
    return true;
}

Campaign* PerformanceDashboard::selectedCampaign() {
    if (!m_campaignStore || m_campaignStore->empty()) return nullptr;
    if (m_campaignIndex >= m_campaignStore->count()) m_campaignIndex = 0;
    return m_campaignStore->at(m_campaignIndex);
}

void PerformanceDashboard::addCampaignBlock() {
    addHeader("BENCHMARK CAMPAIGN (DIAGNOSTIC)");
    ensureCampaignStore();

    m_campaignNodes = CampaignNodes();

    // Campaign selector. Its caption is structural: selecting another campaign
    // rebuilds once on the next update tick, so the block itself is never
    // restructured inside a touch callback.
    {
        float labelWidth = 0.f;
        auto* text = ui::makeLabel("CAMPAIGN", 0.33f);
        if (text) {
            text->setColor(ui::colorText());
            text->setPosition({kRowLineInset, -(m_cursor + 9.f)});
            m_layout->addChild(text, 2);
            labelWidth = text->getContentSize().width * text->getScale();
        }

        const size_t count = m_campaignStore ? m_campaignStore->count() : 0;
        const Campaign* selected = selectedCampaign();
        const std::string value =
            count == 0 ? std::string("CREATE") : (selected ? selected->label : std::string("?"));

        auto* menu = cocos2d::CCMenu::create();
        if (menu) {
            auto* sprite = ButtonSprite::create(value.c_str(), "bigFont.fnt", "GJ_button_05.png", 1.f);
            if (sprite) {
                const float rawWidth = sprite->getContentSize().width;
                const auto layout = ui::layoutCycleControl(contentWidth(), kRowLineInset,
                                                           labelWidth, rawWidth, kCycleScale,
                                                           kControlGap, kMinCycleScale);
                sprite->setScale(layout.scale);
                auto* button = CCMenuItemSpriteExtra::create(
                    sprite, this, menu_selector(PerformanceDashboard::onCycleCampaign));
                if (button) {
                    menu->setPosition({layout.centreX, -(m_cursor + 9.f)});
                    menu->addChild(button);
                }
            }
            m_layout->addChild(menu, 4);
        }
        m_cursor += 20.f;
    }

    auto addStatusRow = [this](const char* label, cocos2d::CCLabelBMFont*& valueNode) {
        auto* text = ui::makeLabel(label, 0.33f);
        if (text) {
            text->setColor(ui::colorText());
            text->setPosition({kRowLineInset, -(m_cursor + 9.f)});
            m_layout->addChild(text, 2);
        }
        valueNode = ui::makeRightLabel("-", 0.35f);
        if (valueNode) {
            valueNode->setColor(ui::colorDim());
            valueNode->setPosition({contentWidth() - kRowLineInset, -(m_cursor + 9.f)});
            m_layout->addChild(valueNode, 2);
        }
        m_cursor += 20.f;
    };

    addStatusRow("RUNS IN CAMPAIGN", m_campaignNodes.runs);
    addStatusRow("COMPARISON", m_campaignNodes.comparison);

    // Two rows of real actions. EXPORT writes files, IMPORT reads one, COMPARE
    // runs the engine, DELETE removes the selected campaign from the store.
    {
        auto* menu = cocos2d::CCMenu::create();
        if (menu) {
            auto makeButton = [this](const char* label, cocos2d::SEL_MenuHandler callback) {
                auto* sprite = ButtonSprite::create(label, "bigFont.fnt", "GJ_button_01.png", 1.f);
                if (!sprite) return static_cast<CCMenuItemSpriteExtra*>(nullptr);
                sprite->setScale(0.42f);
                return CCMenuItemSpriteExtra::create(sprite, this, callback);
            };
            m_campaignNodes.addButton =
                makeButton("ADD RUN", menu_selector(PerformanceDashboard::onAddRunToCampaign));
            m_campaignNodes.compareButton = makeButton(
                "COMPARE", menu_selector(PerformanceDashboard::onCompareCampaigns));
            if (m_campaignNodes.addButton) menu->addChild(m_campaignNodes.addButton);
            if (m_campaignNodes.compareButton) menu->addChild(m_campaignNodes.compareButton);
            menu->alignItemsHorizontallyWithPadding(4.f);
            menu->setPosition({contentWidth() * 0.5f, -(m_cursor + 10.f)});
            m_layout->addChild(menu, 4);
        }
        m_cursor += 22.f;
    }
    {
        auto* menu = cocos2d::CCMenu::create();
        if (menu) {
            auto makeButton = [this](const char* label, cocos2d::SEL_MenuHandler callback) {
                auto* sprite = ButtonSprite::create(label, "bigFont.fnt", "GJ_button_01.png", 1.f);
                if (!sprite) return static_cast<CCMenuItemSpriteExtra*>(nullptr);
                sprite->setScale(0.42f);
                return CCMenuItemSpriteExtra::create(sprite, this, callback);
            };
            m_campaignNodes.exportButton =
                makeButton("EXPORT", menu_selector(PerformanceDashboard::onExportCampaign));
            m_campaignNodes.importButton =
                makeButton("IMPORT", menu_selector(PerformanceDashboard::onImportBaseline));
            m_campaignNodes.deleteButton =
                makeButton("DELETE", menu_selector(PerformanceDashboard::onDeleteCampaign));
            if (m_campaignNodes.exportButton) menu->addChild(m_campaignNodes.exportButton);
            if (m_campaignNodes.importButton) menu->addChild(m_campaignNodes.importButton);
            if (m_campaignNodes.deleteButton) menu->addChild(m_campaignNodes.deleteButton);
            menu->alignItemsHorizontallyWithPadding(4.f);
            menu->setPosition({contentWidth() * 0.5f, -(m_cursor + 10.f)});
            m_layout->addChild(menu, 4);
        }
        m_cursor += 22.f;
    }

    // IMPORT and COMPARE both need a file/label explanation; one note slot, one
    // line, updated in place.
    m_campaignNodes.note = ui::makeLabel(
        "COMPARE needs 2 campaigns or imported external runs; IMPORT reads "
        "benchmarks/import.json", 0.25f);
    if (m_campaignNodes.note) {
        m_campaignNodes.note->setColor(ui::colorDim());
        m_campaignNodes.note->setPosition({kRowLineInset, -(m_cursor + 6.f)});
        m_layout->addChild(m_campaignNodes.note, 2);
    }
    m_cursor += 14.f;

    refreshCampaignBlock();
}

void PerformanceDashboard::refreshCampaignBlock() {
    auto setText = [](cocos2d::CCLabelBMFont* node, const std::string& text) {
        if (!node) return;
        if (node->getString() == nullptr || text != std::string(node->getString())) {
            node->setString(text.c_str());
        }
    };

    ensureCampaignStore();
    Campaign* selected = selectedCampaign();
    const size_t count = m_campaignStore ? m_campaignStore->count() : 0;

    if (!selected) {
        setText(m_campaignNodes.runs, "none");
    } else {
        size_t internal = 0;
        size_t external = 0;
        for (const auto& run : selected->runs) {
            if (provenanceIsExternal(run.metadata.provenance)) {
                ++external;
            } else {
                ++internal;
            }
        }
        std::string runs = std::to_string(selected->runs.size()) + "/" +
                           std::to_string(kMaxRunsPerCampaign);
        if (external > 0) {
            runs += " (" + std::to_string(internal) + " int, " + std::to_string(external) + " ext)";
        }
        setText(m_campaignNodes.runs, runs);
    }

    if (m_hasComparison) {
        setText(m_campaignNodes.comparison, campaignClip(m_campaignComparison.summaryLine(), 52));
    } else {
        setText(m_campaignNodes.comparison, count == 0 ? "no campaign yet" : "press COMPARE");
    }

    if (!m_campaignNote.empty()) {
        setText(m_campaignNodes.note, campaignClip(m_campaignNote, 74));
    }

    bool hasRun = false;
    if (m_core) {
        const auto& recorder = m_core->benchmarkRecorder();
        hasRun = recorder.hasResult() && !recorder.isRecording();
    }
    if (m_campaignNodes.addButton) m_campaignNodes.addButton->setEnabled(hasRun);
    if (m_campaignNodes.compareButton) m_campaignNodes.compareButton->setEnabled(count > 0);
    if (m_campaignNodes.exportButton) m_campaignNodes.exportButton->setEnabled(count > 0);
    if (m_campaignNodes.deleteButton) m_campaignNodes.deleteButton->setEnabled(count > 0);
    if (m_campaignNodes.importButton) m_campaignNodes.importButton->setEnabled(true);
}

void PerformanceDashboard::onCycleCampaign(cocos2d::CCObject* sender) {
    (void)sender;
    ensureCampaignStore();
    if (m_campaignStore->empty()) {
        std::string error;
        Campaign* created = m_campaignStore->createCampaign("campaign 1", std::string(), error);
        if (!created) {
            m_campaignNote = "could not create: " + campaignClip(error, 40);
        } else {
            m_campaignIndex = m_campaignStore->count() - 1;
            m_campaignNote = "created '" + created->label + "'";
            saveCampaignStore();
        }
    } else {
        m_campaignIndex = (m_campaignIndex + 1) % m_campaignStore->count();
        m_campaignNote = "selected '" + m_campaignStore->at(m_campaignIndex)->label + "'";
    }
    // The selector caption and the button enabled states are structural.
    m_rebuildPending = true;
    refreshCampaignBlock();
}

void PerformanceDashboard::onAddRunToCampaign(cocos2d::CCObject* sender) {
    (void)sender;
    if (!m_core) return;
    ensureCampaignStore();

    const auto& recorder = m_core->benchmarkRecorder();
    if (!recorder.hasResult() || recorder.isRecording()) {
        m_campaignNote = "stop a capture before adding it";
        refreshCampaignBlock();
        return;
    }

    Campaign* selected = selectedCampaign();
    if (!selected) {
        std::string error;
        selected = m_campaignStore->createCampaign("campaign 1", std::string(), error);
        if (!selected) {
            m_campaignNote = "could not create: " + campaignClip(error, 40);
            refreshCampaignBlock();
            return;
        }
        m_campaignIndex = m_campaignStore->count() - 1;
        m_rebuildPending = true;
    }

    RunRecord record = RunRecord::fromRecorder(recorder, m_core->benchmarkRunMetadata());
    const std::string recordId = record.metadata.runId;
    std::string error;
    if (!m_campaignStore->addRun(selected->id, std::move(record), error)) {
        m_campaignNote = "not added: " + campaignClip(error, 46);
        log::info("{} dashboard: campaign add refused ({})", kUiLog, error);
        refreshCampaignBlock();
        return;
    }
    m_campaignNote = "added " + recordId + " to '" + selected->label + "'";
    log::info("{} dashboard: campaign '{}' now has {} run(s)", kUiLog, selected->label,
              selected->runs.size());
    saveCampaignStore();
    // Adding a run invalidates the previous comparison; nothing is recomputed
    // with a stale label.
    m_hasComparison = false;
    refreshCampaignBlock();
}

void PerformanceDashboard::onCompareCampaigns(cocos2d::CCObject* sender) {
    (void)sender;
    ensureCampaignStore();
    Campaign* selected = selectedCampaign();
    if (!selected) {
        m_campaignNote = "create a campaign first";
        refreshCampaignBlock();
        return;
    }

    ComparisonRequest request;
    std::vector<RunRecord> internal;
    std::vector<RunRecord> external;
    for (const auto& run : selected->runs) {
        if (provenanceIsExternal(run.metadata.provenance)) {
            external.push_back(run);
        } else {
            internal.push_back(run);
        }
    }

    if (m_campaignStore->count() >= 2) {
        // Baseline A is the previous campaign in the store, B is the selected
        // one. The order is shown in the note; nothing is silently swapped.
        const size_t previousIndex =
            (m_campaignIndex + m_campaignStore->count() - 1) % m_campaignStore->count();
        const Campaign* previous = m_campaignStore->at(previousIndex);
        request.a = previous->runs;
        request.b = selected->runs;
        request.aLabel = previous->label;
        request.bLabel = selected->label;
    } else if (!external.empty() && !internal.empty()) {
        request.a = external;
        request.b = internal;
        request.aLabel = "imported external baseline";
        request.bLabel = selected->label;
    } else {
        m_hasComparison = false;
        m_campaignNote = external.empty()
                             ? "COMPARE needs a 2nd campaign or imported external runs"
                             : "COMPARE needs internal runs too";
        refreshCampaignBlock();
        return;
    }

    m_campaignComparison = compareConfigurations(request);
    m_hasComparison = true;
    m_campaignNote = "A=" + request.aLabel + " B=" + request.bLabel + " (" +
                     std::to_string(request.a.size()) + "/" +
                     std::to_string(request.b.size()) + " runs)";
    log::info("{} dashboard: campaign comparison A='{}' B='{}' -> {} ({})", kUiLog,
              request.aLabel, request.bLabel,
              compareOutcomeId(m_campaignComparison.outcome),
              compareCompatibilityId(m_campaignComparison.compatibility));
    refreshCampaignBlock();
}

void PerformanceDashboard::onExportCampaign(cocos2d::CCObject* sender) {
    (void)sender;
    ensureCampaignStore();
    const Campaign* selected = selectedCampaign();
    if (!selected) {
        m_campaignNote = "nothing to export";
        refreshCampaignBlock();
        return;
    }

    const std::filesystem::path directory =
        geode::Mod::get()->getSaveDir() / "benchmarks";
    std::error_code ec;
    std::filesystem::create_directories(directory, ec);
    const std::string base = "campaign-" + selected->id;

    struct Output {
        std::string suffix;
        std::string content;
    };
    std::vector<Output> outputs;
    outputs.push_back({".json", campaignToJson(*selected)});
    outputs.push_back({".csv", campaignToCsv(*selected)});
    outputs.push_back({".txt", campaignToText(*selected)});
    if (m_hasComparison) {
        outputs.push_back({"-comparison.json", comparisonToJson(m_campaignComparison)});
        outputs.push_back({"-comparison.txt", comparisonToText(m_campaignComparison)});
    }

    size_t written = 0;
    for (const auto& output : outputs) {
        const std::filesystem::path path = directory / (base + output.suffix);
        std::ofstream file(path, std::ios::binary | std::ios::trunc);
        if (file) {
            file << output.content;
            if (file) ++written;
        }
    }
    if (written == outputs.size()) {
        m_campaignNote = "saved " + std::to_string(written) + " file(s) as " + base + ".*";
        log::info("{} dashboard: campaign '{}' exported ({} files) into {}", kUiLog,
                  selected->label, written, directory.string());
    } else {
        m_campaignNote = "export incomplete: " + std::to_string(written) + "/" +
                         std::to_string(outputs.size()) + " files written";
        log::warn("{} dashboard: campaign export wrote {}/{} files", kUiLog, written,
                  outputs.size());
    }
    refreshCampaignBlock();
}

void PerformanceDashboard::onImportBaseline(cocos2d::CCObject* sender) {
    (void)sender;
    ensureCampaignStore();
    std::error_code ec;
    if (!std::filesystem::exists(m_importPath, ec)) {
        m_campaignNote = "no file at benchmarks/import.json";
        refreshCampaignBlock();
        return;
    }

    std::string text;
    {
        std::ifstream file(m_importPath, std::ios::binary);
        if (!file) {
            m_campaignNote = "import failed: could not open benchmarks/import.json";
            refreshCampaignBlock();
            return;
        }
        std::string chunk(4096, '\0');
        while (file.read(&chunk[0], static_cast<std::streamsize>(chunk.size())) ||
               file.gcount() > 0) {
            text.append(chunk.data(), static_cast<size_t>(file.gcount()));
            if (text.size() > kMaxStoreBytes) {
                m_campaignNote = "import rejected: file is larger than 4 MiB";
                refreshCampaignBlock();
                return;
            }
        }
    }

    RunRecord record;
    std::string error;
    if (!runRecordFromJson(text, record, error)) {
        Campaign imported;
        std::string campaignError;
        if (campaignFromJson(text, imported, campaignError) && !imported.runs.empty()) {
            record = imported.runs.front();
            error.clear();
        } else {
            m_campaignNote = "import rejected: " +
                             campaignClip(error.empty() ? campaignError : error, 44);
            log::warn("{} dashboard: import at {} rejected ({})", kUiLog, m_importPath,
                      error.empty() ? campaignError : error);
            refreshCampaignBlock();
            return;
        }
    }

    // An imported run is EXTERNAL evidence, whatever the file claimed: it was
    // not captured by this installation. Aggregate-only imports stay labelled
    // as such and cannot supply percentiles.
    if (!provenanceIsExternal(record.metadata.provenance)) {
        record.metadata.provenance = record.hasOrderedStatistics
                                         ? RunProvenance::ExternalRawSamples
                                         : RunProvenance::ExternalAggregate;
    }
    record.metadata.description += " (imported from benchmarks/import.json)";

    Campaign* selected = selectedCampaign();
    if (!selected) {
        std::string createError;
        selected = m_campaignStore->createCampaign("campaign 1", std::string(), createError);
        if (!selected) {
            m_campaignNote = "import failed: " + campaignClip(createError, 44);
            refreshCampaignBlock();
            return;
        }
        m_campaignIndex = m_campaignStore->count() - 1;
        m_rebuildPending = true;
    }

    const std::string runId = record.metadata.runId;
    const bool aggregateOnly = record.metadata.provenance == RunProvenance::ExternalAggregate;
    std::string addError;
    if (!m_campaignStore->addRun(selected->id, std::move(record), addError)) {
        m_campaignNote = "import not added: " + campaignClip(addError, 44);
        refreshCampaignBlock();
        return;
    }
    m_hasComparison = false;
    m_campaignNote = "imported " + runId +
                     (aggregateOnly ? " (aggregate only)" : " (raw samples)");
    log::info("{} dashboard: imported external run '{}' into campaign '{}'", kUiLog, runId,
              selected->label);
    saveCampaignStore();
    refreshCampaignBlock();
}

void PerformanceDashboard::onDeleteCampaign(cocos2d::CCObject* sender) {
    (void)sender;
    ensureCampaignStore();
    Campaign* selected = selectedCampaign();
    if (!selected) {
        m_campaignNote = "no campaign to delete";
        refreshCampaignBlock();
        return;
    }
    const std::string id = selected->id;
    const std::string label = selected->label;
    if (!m_campaignStore->deleteCampaign(id)) {
        m_campaignNote = "delete failed: campaign not found";
        refreshCampaignBlock();
        return;
    }
    m_hasComparison = false;
    m_campaignIndex = 0;
    m_campaignNote = "deleted '" + label + "'";
    log::info("{} dashboard: deleted campaign '{}'", kUiLog, label);
    saveCampaignStore();
    m_rebuildPending = true;
    refreshCampaignBlock();
}

// ---------------------------------------------------------------------------
// Controls
// ---------------------------------------------------------------------------

void PerformanceDashboard::applyPreferences(const ui::Preferences& prefs) {
    const ui::Preferences clean = ui::sanitise(prefs);

    // Persist the player's explicit choices first, then push the same values
    // into the engine. The engine validates them again and only reports the
    // feature as applied after its executor confirms the runtime change.
    // A platform with no verified particle hook cannot persist that consent.
    ui::persistPreferences(clean, m_core != nullptr && m_core->particleBudgetSupported());
    applyOptimizationPreferences(clean);

    if (auto* hud = PerformanceHUD::get()) {
        hud->applyPreferences();
    }

    // Structure or control captions may have changed: force a rebuild. The
    // scroll offset is preserved by rebuild(); only the reason is recorded.
    // This method runs from a control's own callback, so the rebuild itself
    // is deferred to update(): deleting the menu that is dispatching this
    // callback would leave Cocos2d using freed nodes.
    m_pendingReason = RebuildReason::Preference;
    m_signature = ui::DashboardSignature();
    m_sinceRefresh = 0.f;
    m_rebuildPending = true;
    scheduleUpdate();
}

void PerformanceDashboard::applyOptimizationPreferences(const ui::Preferences& prefs) {
    if (!m_core) return;
    auto config = m_core->getConfig();
    config.enableSpriteFastPath = prefs.spriteFastPathEnabled;
    config.enableDiagnosticsWorkload = prefs.diagnosticsWorkloadReduction;
    config.enableParticleBudget = prefs.particleBudgetEnabled;
    config.particleBudget = static_cast<size_t>(prefs.particleBudgetCap);
    m_core->setConfig(config);
    // setConfig() only stores the wish. The policy pass is what asks the
    // executor for the real runtime change and rolls back what it refuses, so
    // the confirmed state below is the only state the UI reports.
    m_core->applyOptimizationPolicy();
}

void PerformanceDashboard::onToggleSpriteFastPath(cocos2d::CCObject* sender) {
    (void)sender;
    if (!m_core) return;
    ui::Preferences prefs = ui::current();
    if (!modePolicyOf(prefs.operatingMode).experimentalActions) {
        log::warn("{} dashboard: cpu sprite fast-path ignored - requires Experimental mode",
                  kUiLog);
        return;
    }
    prefs.spriteFastPathEnabled = !prefs.spriteFastPathEnabled;
    log::info("{} dashboard: cpu sprite fast-path consent -> {}", kUiLog,
              prefs.spriteFastPathEnabled ? "granted" : "cleared");
    applyPreferences(prefs);

    // Report the CONFIRMED runtime state, never the checkbox.
    const bool active = m_core->spriteFastPathActive();
    if (prefs.spriteFastPathEnabled == active) {
        log::info("{} dashboard: cpu sprite fast-path {} (confirmed runtime state {})", kUiLog,
                  active ? "APPLIED" : "ROLLED BACK", active ? "ON" : "OFF");
    } else {
        log::warn("{} dashboard: cpu sprite fast-path requested={} but the runtime state is {}",
                  kUiLog, prefs.spriteFastPathEnabled, active);
    }
}

void PerformanceDashboard::onToggleDiagnosticsWorkload(cocos2d::CCObject* sender) {
    (void)sender;
    if (!m_core) return;
    ui::Preferences prefs = ui::current();
    prefs.diagnosticsWorkloadReduction = !prefs.diagnosticsWorkloadReduction;
    log::info("{} dashboard: diagnostics workload reduction -> {}", kUiLog,
              prefs.diagnosticsWorkloadReduction ? "on" : "off");
    applyPreferences(prefs);
    // This switch never touches game work: say so in the log too.
    log::info("{} dashboard: diagnostics workload {} (FLEET APEX analysis only; game work "
              "unchanged)",
              kUiLog, m_core->diagnosticsWorkloadActive() ? "APPLIED" : "ROLLED BACK");
}

void PerformanceDashboard::onToggleParticleBudget(cocos2d::CCObject* sender) {
    (void)sender;
    // On a platform with no verified creation hook the control is disabled;
    // it still must not silently accept a setting that cannot execute.
    if (!m_core || !m_core->particleBudgetSupported()) {
        log::warn("{} dashboard: particle budget toggle ignored - {}", kUiLog,
                  m_core ? m_core->particleBudgetSupportReason()
                         : std::string("no engine"));
        return;
    }

    ui::Preferences prefs = ui::current();
    prefs.particleBudgetEnabled = !prefs.particleBudgetEnabled;
    log::info("{} dashboard: particle budget consent -> {}", kUiLog,
              prefs.particleBudgetEnabled ? "granted" : "cleared");
    applyPreferences(prefs);
}

void PerformanceDashboard::onCycleParticleCap(cocos2d::CCObject* sender) {
    (void)sender;
    ui::Preferences prefs = ui::current();
    prefs.particleBudgetCap = ui::nextParticleBudgetCap(prefs.particleBudgetCap);
    log::info("{} dashboard: particle cap -> {}", kUiLog, prefs.particleBudgetCap);
    applyPreferences(prefs);
}

void PerformanceDashboard::onToggleHud(cocos2d::CCObject* sender) {
    (void)sender;
    ui::Preferences prefs = ui::current();
    prefs.hudVisible = !prefs.hudVisible;
    applyPreferences(prefs);
}

void PerformanceDashboard::onToggleGraph(cocos2d::CCObject* sender) {
    (void)sender;
    ui::Preferences prefs = ui::current();
    prefs.showGraph = !prefs.showGraph;
    applyPreferences(prefs);
}

void PerformanceDashboard::onToggleLevelDetails(cocos2d::CCObject* sender) {
    (void)sender;
    ui::Preferences prefs = ui::current();
    prefs.showLevelDetails = !prefs.showLevelDetails;
    applyPreferences(prefs);
}

void PerformanceDashboard::onToggleEngineStatus(cocos2d::CCObject* sender) {
    (void)sender;
    ui::Preferences prefs = ui::current();
    prefs.showEngineStatus = !prefs.showEngineStatus;
    applyPreferences(prefs);
}

void PerformanceDashboard::onCycleAnchor(cocos2d::CCObject* sender) {
    (void)sender;
    ui::Preferences prefs = ui::current();
    prefs.hudAnchor = ui::nextAnchor(prefs.hudAnchor);
    applyPreferences(prefs);
}

// ---------------------------------------------------------------------------
// GPU compute offloading (read-only)
// ---------------------------------------------------------------------------
// This block exists so the panel cannot imply a CPU-to-GPU migration that does
// not exist. Every value comes from the capability report, and every "unprobed"
// state is printed as such instead of being guessed from frame timings. There
// is deliberately no button here: a control would imply the backend could be
// turned on.
void PerformanceDashboard::addGpuComputeBlock() {
    addHeader("GPU COMPUTE OFFLOADING");

    const auto backend = fleetapex::GPUAssistEngine::computeBackendStatus();

    auto addTruthRow = [this](const char* label, const char* value) {
        auto* text = ui::makeLabel(label, 0.33f);
        if (text) {
            text->setColor(ui::colorText());
            text->setPosition({kRowLineInset, -(m_cursor + 9.f)});
            m_layout->addChild(text, 2);
        }
        auto* right = ui::makeRightLabel(value, 0.35f);
        if (right) {
            right->setColor(ui::colorDim());
            right->setPosition({contentWidth() - kRowLineInset, -(m_cursor + 9.f)});
            m_layout->addChild(right, 2);
        }
        m_cursor += 20.f;
    };

    // A capability is only claimed when it was actually verified. Neither the
    // device's advertised extensions nor the presence of this block implies
    // that the game's own context can run a compute program.
    addTruthRow("BACKEND", backend.computeAvailable ? "AVAILABLE" : "UNAVAILABLE");
    addTruthRow("GRAPHICS API", backend.backendProbed ? "PROBED" : "NOT PROBED");
    addTruthRow("COMPUTE SUPPORT", backend.computeAvailable ? "YES" : "UNVERIFIED");
    addTruthRow("WORKLOAD", backend.workloadOffloaded ? "OFFLOADED" : "NONE IDENTIFIED");
    addTruthRow("EXECUTION PATH", "CPU ONLY");
    addTruthRow("STATE", "BACKEND UNAVAILABLE");

    {
        auto* note = ui::makeLabel(
            "No compute-capable backend is reachable from the game's own render "
            "context; nothing is offloaded and no GPU time is claimed.",
            0.24f);
        if (note) {
            note->setColor(ui::colorDim());
            note->setPosition({kRowLineInset, -(m_cursor + 6.f)});
            m_layout->addChild(note, 2);
        }
        m_cursor += 14.f;
    }
}

void PerformanceDashboard::addGpuRendererBlock() {
    addHeader("FLEET GPU RENDERER");

    if (!m_core) {
        addHeader("RENDERER UNAVAILABLE");
        return;
    }
    const auto& renderer = m_core->renderer();
    const auto& stats = renderer.stats();
    const auto& capability = renderer.capability();

    auto addTruthRow = [this](const char* label, const std::string& value) {
        auto* text = ui::makeLabel(label, 0.33f);
        if (text) {
            text->setColor(ui::colorText());
            text->setPosition({kRowLineInset, -(m_cursor + 9.f)});
            m_layout->addChild(text, 2);
        }
        auto* right = ui::makeRightLabel(value.c_str(), 0.35f);
        if (right) {
            right->setColor(ui::colorDim());
            right->setPosition({contentWidth() - kRowLineInset, -(m_cursor + 9.f)});
            m_layout->addChild(right, 2);
        }
        m_cursor += 20.f;
    };

    addTruthRow("OWNER", fleetapex::renderer::ownershipId(renderer.ownership()));
    addTruthRow("EXECUTION", renderer.gpuExecutionStatus());
    addTruthRow("TIER", fleetapex::renderer::tierId(renderer.activeTier()));
    addTruthRow("CONTEXT", capability.probed ? (capability.strings.version.empty()
                                                   ? std::string("PROBED")
                                                   : capability.strings.version)
                                             : std::string("NOT PROBED"));
    addTruthRow("COMPUTE", capability.computeUsable() ? "USABLE" : "UNAVAILABLE");
    addTruthRow("PIPELINE", renderer.backendStatusText());
    addTruthRow("GPU SPRITES", "NOT MEASURED");
    addTruthRow("PARITY", stats.hasParityResult
                              ? (stats.parityFailures > 0 ? "FAILED" : "PASSED")
                              : "NOT RUN");
    addTruthRow("BLOCKER", renderer.activationBlocker().empty()
                               ? std::string("NONE")
                               : renderer.activationBlocker());

    // -----------------------------------------------------------------------
    // v0.7.8 device diagnostic: the ONE action in this block.
    // -----------------------------------------------------------------------
    // RUN PROBE queues a request. The probe itself runs on the render thread
    // after the next frame, because only that thread has the game's GL context
    // current. It reads the driver, compiles the renderer's real programs and
    // runs one bounded compute dispatch, then writes a text report.
    //
    // It grants NOTHING: ownership stays VANILLA_OWNED whether the probe passes
    // or fails, and no draw call is added to the frame.
    addTruthRow("DRIVER PROBE", renderer.capability().probed
                                    ? std::string("PROBED")
                                    : std::string("NOT PROBED ON THIS DEVICE"));

    auto addStatusRow = [this](const char* label, cocos2d::CCLabelBMFont*& valueNode) {
        auto* text = ui::makeLabel(label, 0.33f);
        if (text) {
            text->setColor(ui::colorText());
            text->setPosition({kRowLineInset, -(m_cursor + 9.f)});
            m_layout->addChild(text, 2);
        }
        valueNode = ui::makeRightLabel("-", 0.35f);
        if (valueNode) {
            valueNode->setColor(ui::colorDim());
            valueNode->setPosition({contentWidth() - kRowLineInset, -(m_cursor + 9.f)});
            m_layout->addChild(valueNode, 2);
        }
        m_cursor += 20.f;
    };

    addStatusRow("GL PROBE", m_gl.state);
    addStatusRow("GL_VERSION", m_gl.version);
    addStatusRow("GL_RENDERER", m_gl.renderer);
    addStatusRow("GLSL", m_gl.glsl);
    addStatusRow("COMPUTE TEST", m_gl.dispatch);
    addStatusRow("PROBE FAILURE", m_gl.failure);
    addStatusRow("REPORT FILE", m_gl.logPath);

    {
        auto* menu = cocos2d::CCMenu::create();
        if (menu) {
            auto makeButton = [this](const char* label, cocos2d::SEL_MenuHandler callback) {
                auto* sprite = ButtonSprite::create(label, "bigFont.fnt", "GJ_button_01.png", 1.f);
                if (!sprite) return static_cast<CCMenuItemSpriteExtra*>(nullptr);
                sprite->setScale(0.42f);
                return CCMenuItemSpriteExtra::create(sprite, this, callback);
            };
            m_gl.runButton = makeButton("RUN GL PROBE",
                                        menu_selector(PerformanceDashboard::onRunGlProbe));
            m_gl.exportButton =
                makeButton("EXPORT LOG", menu_selector(PerformanceDashboard::onExportGlDiagnostic));
            if (m_gl.runButton) menu->addChild(m_gl.runButton);
            if (m_gl.exportButton) menu->addChild(m_gl.exportButton);
            menu->alignItemsHorizontallyWithPadding(4.f);
            menu->setPosition({contentWidth() * 0.5f, -(m_cursor + 10.f)});
            m_layout->addChild(menu, 4);
        }
        m_cursor += 22.f;
    }

    m_gl.note = ui::makeLabel(
        "The probe runs on the game's render thread after the next frame, reads "
        "the driver, compiles the renderer programs and runs one small compute "
        "test. It never grants ownership and never draws.",
        0.24f);
    if (m_gl.note) {
        m_gl.note->setColor(ui::colorDim());
        m_gl.note->setPosition({kRowLineInset, -(m_cursor + 6.f)});
        m_layout->addChild(m_gl.note, 2);
    }
    m_cursor += 14.f;

    refreshGlProbeBlock();
}

namespace {

/// Trim a driver string for a small dashboard label. This is display only; the
/// exported report always keeps the full value.
std::string glClip(const std::string& text, size_t limit) {
    if (text.size() <= limit) return text;
    return text.substr(0, limit > 3 ? limit - 3 : 0) + "...";
}

} // namespace

void PerformanceDashboard::refreshGlProbeBlock() {
    auto setText = [](cocos2d::CCLabelBMFont* label, const std::string& text) {
        if (label == nullptr) return;
        if (label->getString() == nullptr || text != std::string(label->getString())) {
            label->setString(text.c_str());
        }
    };

    if (!m_core) return;
    const auto& runner = m_core->glDiagnostics();
    const auto& outcome = runner.outcome();
    const auto& report = outcome.report;

    setText(m_gl.state, fleetapex::renderer::glProbeStateId(outcome.state));

    const bool measured = report.contextValid;
    setText(m_gl.version, measured ? glClip(report.strings.version, 42)
                                   : std::string("NOT MEASURED"));
    setText(m_gl.renderer, measured ? glClip(report.strings.renderer, 42) : std::string("-"));
    setText(m_gl.glsl, measured ? glClip(report.strings.shadingLanguage, 42) : std::string("-"));

    std::string dispatch = "NOT RUN";
    if (report.dispatch.passed) {
        dispatch = "PASSED " + std::to_string(report.dispatch.elements) + " VALUES";
    } else if (report.dispatch.attempted) {
        dispatch = "FAILED";
    } else if (!report.dispatch.failure.empty()) {
        dispatch = "SKIPPED";
    }
    setText(m_gl.dispatch, dispatch);

    setText(m_gl.failure, outcome.failureReason.empty()
                              ? std::string("NONE")
                              : glClip(outcome.failureReason, 48));

    if (!outcome.savedPath.empty()) {
        setText(m_gl.logPath, "SAVED");
    } else if (!outcome.exportError.empty()) {
        setText(m_gl.logPath, glClip(outcome.exportError, 40));
    } else {
        setText(m_gl.logPath, "NOT SAVED");
    }

    if (m_gl.note) {
        if (!m_glNote.empty()) {
            setText(m_gl.note, glClip(m_glNote, 100));
        } else if (!outcome.savedPath.empty()) {
            setText(m_gl.note, "report written to " + glClip(outcome.savedPath, 80));
        }
    }

    if (m_gl.runButton) m_gl.runButton->setEnabled(!m_core->glDiagnosticPending());
    if (m_gl.exportButton) m_gl.exportButton->setEnabled(!runner.logText().empty());
}

void PerformanceDashboard::onRunGlProbe(cocos2d::CCObject* sender) {
    (void)sender;
    if (!m_core) return;
    std::string reason;
    const bool queued = m_core->requestGlDiagnosticProbe(&reason);
    m_glNote = queued ? "probe queued for the next rendered frame"
                      : ("refused: " + (reason.empty() ? std::string("unknown") : reason));
    log::info("{} dashboard: GL probe request -> {}", kUiLog,
              queued ? "pending on the render thread" : m_glNote);
    refreshGlProbeBlock();
}

void PerformanceDashboard::onExportGlDiagnostic(cocos2d::CCObject* sender) {
    (void)sender;
    if (!m_core) return;
    std::string path;
    std::string error;
    if (m_core->exportGlDiagnosticLog(&path, &error)) {
        m_glNote = "report exported to " + path;
        log::info("{} dashboard: GL report exported to {}", kUiLog, path);
    } else {
        m_glNote = "export failed: " + (error.empty() ? std::string("unknown") : error);
        log::warn("{} dashboard: GL report export failed - {}", kUiLog,
                  error.empty() ? std::string("unknown") : error);
    }
    refreshGlProbeBlock();
}

void PerformanceDashboard::onCycleRate(cocos2d::CCObject* sender) {
    (void)sender;
    ui::Preferences prefs = ui::current();
    prefs.refreshHz = ui::nextRefreshRate(prefs.refreshHz);
    applyPreferences(prefs);
}

void PerformanceDashboard::onCycleOperatingMode(cocos2d::CCObject* sender) {
    (void)sender;
    ui::Preferences prefs = ui::current();
    prefs.operatingMode = ui::nextMode(prefs.operatingMode);

    // Leaving Experimental forbids execution of the experimental actions, so
    // the saved consent is cleared instead of remaining visibly on for a
    // capability the mode will refuse. The engine rolls the action back as
    // part of the same transition.
    if (!modePolicyOf(prefs.operatingMode).experimentalActions) {
        prefs.particleBudgetEnabled = false;
        prefs.spriteFastPathEnabled = false;
    }

    if (m_core) m_core->setOperatingMode(prefs.operatingMode);
    log::info("{} dashboard: operating mode -> {} ({})", kUiLog,
              ui::modeName(prefs.operatingMode),
              ui::modeDescription(prefs.operatingMode));
    applyPreferences(prefs);
}

} // namespace fleetapex
