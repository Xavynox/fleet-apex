#include "UI/PerformanceDashboard.h"

#include <Geode/ui/Popup.hpp>
#include <Geode/ui/ScrollLayer.hpp>

#include <algorithm>
#include <string>

#include "UI/EngineView.h"
#include "UI/GeodePreferences.h"
#include "UI/UITheme.h"
#include "UI/UIPreferences.h"
#include "PerformanceHUD.h"

using namespace geode::prelude;

namespace fleetapex {

namespace {

PerformanceDashboard* g_open = nullptr;

/// Stage 4A diagnostic prefix: one grep finds the whole UI chain in the log.
constexpr const char* kUiLog = "[APEX-UI]";

constexpr float kRowLineInset = 6.f;
constexpr float kGraphHeight = 84.f;
constexpr float kScaleColumnWidth = 44.f;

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

std::string signatureOf(const ui::DashboardModel& model) {
    std::string signature;
    signature.reserve(4096);
    signature += model.title;
    signature += '|';
    signature += model.context;
    signature += '|';
    signature += model.footer;
    signature += '|';
    signature += model.showGraph ? 'G' : 'g';
    for (const auto& section : model.sections) {
        signature += section.title;
        signature += '|';
        for (const auto& metric : section.metrics) {
            signature += metric.label;
            signature += ':';
            signature += static_cast<char>('0' + (metric.noteLines.size() % 10));
            signature += ';';
        }
    }
    signature += model.planned.title;
    signature += '|';
    for (const auto& metric : model.planned.metrics) {
        signature += metric.label;
        signature += ':';
        signature += static_cast<char>('0' + (metric.noteLines.size() % 10));
        signature += ';';
    }
    signature += '|';
    signature += std::to_string(static_cast<int>(ui::current().hudAnchor));
    signature += std::to_string(ui::current().refreshHz);
    signature += ui::current().hudVisible ? 'H' : 'h';
    return signature;
}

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

    m_signature.clear();
    refresh();
    scheduleUpdate();

    log::info("{} dashboard: built {:.0f}x{:.0f} panel, {:.0f}x{:.0f} scroll, {} rows, {} controls",
              kUiLog, width, height, scrollWidth, scrollHeight, m_rows.size(), m_controls.size());
    return true;
}

void PerformanceDashboard::onEnter() {
    geode::Popup::onEnter();
    g_open = this;
    log::info("{} dashboard: opened", kUiLog);
}

void PerformanceDashboard::onExit() {
    unscheduleUpdate();
    if (g_open == this) g_open = nullptr;
    geode::Popup::onExit();
}

void PerformanceDashboard::onClose(cocos2d::CCObject* sender) {
    // Clear the static handle before the node is removed so nothing can reach a
    // panel that is no longer in the scene graph.
    log::info("{} dashboard: closed", kUiLog);
    if (g_open == this) g_open = nullptr;
    geode::Popup::onClose(sender);
}

void PerformanceDashboard::update(float dt) {
    const int hz = ui::current().refreshHz > 0 ? ui::current().refreshHz : 4;
    const float interval = 1.f / static_cast<float>(hz);
    m_sinceRefresh += dt;
    if (m_sinceRefresh < interval) return;
    m_sinceRefresh = 0.f;
    refresh();
}

float PerformanceDashboard::contentWidth() const {
    if (!m_scroll) return 300.f;
    return m_scroll->getContentSize().width;
}

float PerformanceDashboard::rowHeight(const ui::Metric& metric) const {
    return 15.f + 10.f * static_cast<float>(metric.noteLines.size());
}

void PerformanceDashboard::refresh() {
    ui::EngineView view;
    if (m_core && m_core->isReady()) {
        view = ui::makeEngineView(*m_core);
    }

    ui::PresentationOptions options;
    options.showGraph = ui::current().showGraph;
    options.showLevelDetails = ui::current().showLevelDetails;
    options.showEngineStatus = ui::current().showEngineStatus;

    const auto model = ui::buildDashboard(view, options);
    const std::string signature = signatureOf(model);
    if (signature != m_signature) {
        m_signature = signature;
        rebuild(model);
        return;
    }
    refreshRows(model);
    drawGraph(model.graph);
}

// ---------------------------------------------------------------------------
// Construction of the node tree
// ---------------------------------------------------------------------------

void PerformanceDashboard::rebuild(const ui::DashboardModel& model) {
    if (m_body) {
        // m_layout is a child of m_body and is removed with that subtree.
        m_body->removeFromParentAndCleanup(true);
        m_body = nullptr;
        m_layout = nullptr;
    }
    m_rows.clear();
    m_controls.clear();
    m_graph = GraphNodes();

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

    // Context line: which level and session these numbers belong to.
    auto* context = ui::makeLabel(model.context, 0.30f);
    if (context) {
        context->setColor(ui::colorDim());
        context->setPosition({kRowLineInset, -(m_cursor + 8.f)});
        m_layout->addChild(context, 2);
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

    addHeader(model.planned.title);
    for (const auto& metric : model.planned.metrics) {
        addRow(metric);
    }

    addFooter(model.footer);

    m_contentHeight = m_cursor + 10.f;

    // -----------------------------------------------------------------------
    // Stage 4A geometry, applied *before* the scroll layer touches its content
    // layer: setContentLayerSize() and moveToTop() both call the content
    // layer's setPosition(), and that is the call that culls.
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
    if (m_scroll) {
        m_scroll->setContentLayerSize({contentWidth(), m_contentHeight});
        m_scroll->moveToTop();
    }

    refreshRows(model);
    drawGraph(model.graph);

    // Stage 4A diagnostics: one line per structural rebuild, never per frame.
    size_t metricCount = 0;
    forEachMetric(model, [&](const ui::Metric&) { ++metricCount; });
    log::info("{} dashboard: rebuilt - {} sections, {} metrics, {} rows, {} controls, graph {}",
              kUiLog, model.sections.size(), metricCount, m_rows.size(), m_controls.size(),
              model.showGraph ? "on" : "off");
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

    for (size_t i = 0; i < metric.noteLines.size(); ++i) {
        auto* note = ui::makeLabel(metric.noteLines[i], 0.27f);
        if (!note) continue;
        note->setColor(ui::colorDim());
        note->setPosition({kRowLineInset + 6.f,
                           -(m_cursor + 8.f + 10.f * static_cast<float>(i + 1))});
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
            control.buttonSprite =
                ButtonSprite::create(value.c_str(), "bigFont.fnt", "GJ_button_05.png", 0.45f);
            if (control.buttonSprite) {
                control.button =
                    CCMenuItemSpriteExtra::create(control.buttonSprite, this, callback);
                if (control.button) {
                    const float halfWidth =
                        control.buttonSprite->getContentSize().width * 0.45f * 0.5f;
                    control.menu->setPosition({contentWidth() - kRowLineInset - halfWidth,
                                               -(m_cursor + 9.f)});
                    control.menu->addChild(control.button);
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
}

void PerformanceDashboard::addFooter(const std::string& text) {
    m_cursor += 8.f;
    auto* label = ui::makeLabel(text, 0.25f);
    if (label) {
        label->setColor(ui::colorDim());
        label->setPosition({kRowLineInset, -(m_cursor + 6.f)});
        m_layout->addChild(label, 2);
    }
    auto* version = ui::makeLabel(m_core && m_core->isReady() ? m_core->getFullVersion() : "", 0.25f);
    if (version) {
        version->setColor(ui::colorDim());
        version->setPosition({kRowLineInset, -(m_cursor + 16.f)});
        m_layout->addChild(version, 2);
    }
    m_cursor += 24.f;
}

// ---------------------------------------------------------------------------
// Data refresh (no node churn)
// ---------------------------------------------------------------------------

void PerformanceDashboard::refreshRows(const ui::DashboardModel& model) {
    size_t index = 0;
    forEachMetric(model, [&](const ui::Metric& metric) {
        if (index >= m_rows.size()) return;
        Row& row = m_rows[index];

        if (row.valueNode) {
            if (row.valueNode->getString() == nullptr ||
                metric.value != std::string(row.valueNode->getString())) {
                row.valueNode->setString(metric.value.c_str());
            }
            row.valueNode->setColor(ui::stateColor(metric.state));
        }

        for (size_t i = 0; i < row.noteNodes.size(); ++i) {
            auto* note = row.noteNodes[i];
            if (!note) continue;
            const std::string line = i < metric.noteLines.size() ? metric.noteLines[i] : std::string();
            if (note->getString() == nullptr || line != std::string(note->getString())) {
                note->setString(line.c_str());
            }
        }
        ++index;
    });
}

void PerformanceDashboard::drawGraph(const ui::GraphModel& graph) {
    if (!m_graph.data) return;

    m_graph.data->clear();

    if (m_graph.scaleTop) {
        m_graph.scaleTop->setString(
            graph.available ? (ui::formatMs(graph.scaleMaxMs, 1) + " ms").c_str() : "");
    }
    if (m_graph.scaleMid) {
        m_graph.scaleMid->setString(
            graph.available ? (ui::formatMs(graph.scaleMaxMs * 0.5, 1) + " ms").c_str() : "");
    }
    if (m_graph.caption) {
        m_graph.caption->setString(graph.available ? graph.caption.c_str() : "");
    }
    if (m_graph.empty) {
        m_graph.empty->setString(graph.available ? "" : graph.emptyReason.c_str());
    }
    if (!graph.available || graph.points.empty()) return;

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
        return;
    }

    for (size_t i = 1; i < count; ++i) {
        const auto color = graph.points[i].spike ? spikeColor : normalColor;
        m_graph.data->drawSegment(pointAt(i - 1), pointAt(i), graph.points[i].spike ? 1.8f : 1.2f,
                                  color);
    }
}

// ---------------------------------------------------------------------------
// Controls
// ---------------------------------------------------------------------------

void PerformanceDashboard::applyPreferences(const ui::Preferences& prefs) {
    ui::persistPreferences(prefs);

    if (auto* hud = PerformanceHUD::get()) {
        hud->applyPreferences();
    }

    // Structure or control captions may have changed: force a rebuild.
    m_signature.clear();
    m_sinceRefresh = 0.f;
    refresh();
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

void PerformanceDashboard::onCycleRate(cocos2d::CCObject* sender) {
    (void)sender;
    ui::Preferences prefs = ui::current();
    prefs.refreshHz = ui::nextRefreshRate(prefs.refreshHz);
    applyPreferences(prefs);
}

} // namespace fleetapex
