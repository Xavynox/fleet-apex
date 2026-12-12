#include "PerformanceHUD.h"

#include "UI/EngineView.h"
#include "UI/UIInteraction.h"
#include "UI/UITheme.h"
#include "UI/UIPreferences.h"

#include <algorithm>
#include <cstdio>

using namespace geode::prelude;

namespace fleetapex {

namespace {
PerformanceHUD* g_attached = nullptr;
constexpr const char* kHudKey = "fleet-apex-hud";
/// Stage 4A diagnostic prefix: one grep finds the whole UI chain in the log.
constexpr const char* kUiLog = "[APEX-UI]";

/// Modal (dashboard) suppression. A file-scope flag, not a member, so a HUD
/// rebuilt or re-attached while the dashboard is open inherits it: the panel
/// must never pop back into view behind an open popup.
bool g_modalSuppressed = false;
} // namespace

void PerformanceHUD::setModalSuppressed(bool suppressed) {
    if (g_modalSuppressed == suppressed) return;
    g_modalSuppressed = suppressed;
    log::info("{} hud: modal suppression {} (saved preference untouched, visible={})", kUiLog,
              suppressed ? "on" : "off", ui::current().hudVisible);
    if (g_attached) g_attached->applyPreferences();
}

bool PerformanceHUD::isModalSuppressed() {
    return g_modalSuppressed;
}

PerformanceHUD* PerformanceHUD::create(FleetCore* core) {
    auto* hud = new PerformanceHUD();
    if (hud && hud->init(core)) {
        hud->autorelease();
        return hud;
    }
    CC_SAFE_DELETE(hud);
    return nullptr;
}

PerformanceHUD* PerformanceHUD::attachTo(cocos2d::CCNode* parent, FleetCore* core) {
    if (!parent || !core) {
        log::error("{} hud: attach refused (parent={} core={})", kUiLog,
                   parent != nullptr, core != nullptr);
        return nullptr;
    }
    if (g_attached) {
        log::info("{} hud: attach skipped, a HUD is already attached", kUiLog);
        return g_attached;
    }

    auto* hud = PerformanceHUD::create(core);
    if (!hud) {
        log::error("{} hud: PerformanceHUD::create failed", kUiLog);
        return nullptr;
    }
    parent->addChild(hud, 1000);
    log::info("{} hud: attached to parent {}x{} at z=1000", kUiLog,
              parent->getContentSize().width, parent->getContentSize().height);
    return hud;
}

PerformanceHUD* PerformanceHUD::get() {
    return g_attached;
}

void PerformanceHUD::detach() {
    if (!g_attached) return;
    PerformanceHUD* hud = g_attached;
    g_attached = nullptr;
    if (hud->getParent()) {
        hud->removeFromParentAndCleanup(true);
    }
    log::info("{} hud: detached", kUiLog);
}

bool PerformanceHUD::init(FleetCore* core) {
    if (!CCNode::init()) return false;

    m_core = core;
    setID(kHudKey);
    setAnchorPoint({0.f, 0.f});
    ignoreAnchorPointForPosition(false);

    // Build once from the current model so the node set is stable from the
    // first frame on: later refreshes only rewrite strings.
    ui::EngineView view;
    if (m_core && m_core->isReady()) {
        view = ui::makeEngineView(*m_core);
    }
    buildNodes(ui::buildHud(view));

    // The update callback is armed in onEnter() and re-armed on every
    // re-entry. Scheduling here as well would give the callback a second owner,
    // and init() runs before the node is in a running scene.
    applyPreferences();
    refresh();

    log::info("{} hud: built {} rows, panel {:.0f}x{:.0f}px", kUiLog, m_lines.size(),
              kWidth, panelHeight());
    return true;
}

void PerformanceHUD::buildNodes(const ui::HudModel& model) {
    // Size the panel for the rows this model actually contains. panelHeight()
    // reads m_lines, which is still empty here (the rows are built below), so
    // calling it at this point produced a 40px panel under a full-size row
    // block: the background and the title collapsed to the bottom of the HUD
    // while the rows floated outside it.
    const float height =
        26.f + kRowHeight * static_cast<float>(model.lines.size()) + 14.f;

    m_panel = cocos2d::CCLayerColor::create(ui::colorPanel(), kWidth, height);
    if (m_panel) {
        m_panel->setPosition({0.f, 0.f});
        addChild(m_panel, 0);
    }

    m_title = ui::makeLabel(model.title, 0.40f);
    if (m_title) {
        m_title->setColor(ui::colorAccent());
        m_title->setPosition({kPadding, height - 9.f});
        addChild(m_title, 2);
    }

    m_lines.clear();
    m_lines.reserve(model.lines.size());
    // The nodes were replaced, so the rows must be filled once with values from a
    // completed refresh even if the measured state has not moved.
    m_hasRendered = false;
    for (const auto& metric : model.lines) {
        Line line;
        line.label = metric.label;
        line.labelNode = ui::makeLabel(metric.label, 0.33f);
        line.valueNode = ui::makeRightLabel("", 0.37f);
        if (line.labelNode) {
            line.labelNode->setColor(ui::colorDim());
            addChild(line.labelNode, 2);
        }
        if (line.valueNode) {
            addChild(line.valueNode, 2);
        }
        m_lines.push_back(std::move(line));
    }

    // Name the version that is actually running, from the single build-time
    // definition: a hard-coded footer would claim an older release than the
    // package the player installed.
    m_footerDefault = std::string("FLEET APEX V") + FLEET_APEX_VERSION +
                       " - PASSIVE ANALYSIS";
    m_footer = ui::makeLabel(m_footerDefault, 0.26f);
    if (m_footer) {
        m_footer->setColor(ui::colorDim());
        m_footer->setPosition({kPadding, 7.f});
        addChild(m_footer, 2);
    }

    setContentSize({kWidth, height});
    layoutRows();
    m_built = true;
}

void PerformanceHUD::layoutRows() {
    const float height = panelHeight();
    for (size_t i = 0; i < m_lines.size(); ++i) {
        const float y = height - 26.f - static_cast<float>(i) * kRowHeight;
        if (m_lines[i].labelNode) {
            m_lines[i].labelNode->setPosition({kPadding, y});
        }
        if (m_lines[i].valueNode) {
            m_lines[i].valueNode->setPosition({kWidth - kPadding, y});
        }
    }
}

float PerformanceHUD::panelHeight() const {
    return 26.f + kRowHeight * static_cast<float>(m_lines.size()) + 14.f;
}

void PerformanceHUD::onEnter() {
    CCNode::onEnter();
    g_attached = this;

    // Cocos2d stops an update callback in onExit() and does not restore it on
    // re-entry. v0.7.5 Beta 1 armed the callback only in init() and stopped
    // it in onExit(), so a level restart, a new level or any detach/attach
    // cycle left a visible HUD with no callback: it froze on its last values
    // while gameplay continued (the user recording shows one frozen readout).
    // Re-arm exactly one callback here. enter() is idempotent, so a duplicate
    // onEnter cannot request a second registration.
    if (m_lifecycle.enter()) {
        unscheduleUpdate();
        scheduleUpdate();
    }

    // A fresh entry starts a fresh refresh interval, never the remainder of
    // the previous scene's accumulator.
    m_sinceRefresh = 0.f;

    // Re-apply on every entry: the window size may differ from the one that was
    // current when the node was built (scene change, orientation change), and a
    // preference may have changed while this scene was not running.
    applyPreferences();
    refresh();

    log::info("{} hud: enter - update scheduled, refresh #{}", kUiLog,
              static_cast<unsigned long long>(m_refreshCount));
}

void PerformanceHUD::onExit() {
    // The scene may be going away without an explicit detach(). Drop the global
    // handle here so nothing can reference a destroyed node.
    if (g_attached == this) g_attached = nullptr;

    if (m_lifecycle.exit()) unscheduleUpdate();

    log::info("{} hud: exit - update stopped, refresh #{} accepted={} since-sample={:.1f}s",
              kUiLog, static_cast<unsigned long long>(m_refreshCount),
              static_cast<unsigned long long>(m_freshness.acceptedSamples()),
              m_freshness.secondsSinceSample());
    CCNode::onExit();
}

void PerformanceHUD::applyPreferences() {
    const auto& prefs = ui::current();

    // Position is computed even while hidden, so toggling visibility never needs
    // a second layout pass and a size change cannot leave the panel off-screen.
    const auto winSize = cocos2d::CCDirector::sharedDirector()->getWinSize();
    const float width = kWidth;
    const float height = panelHeight();
    const float margin = 8.f;

    cocos2d::CCPoint origin{ margin, margin };
    switch (prefs.hudAnchor) {
        case ui::HudAnchor::BottomLeft:
            origin = cocos2d::CCPoint(margin, margin);
            break;
        case ui::HudAnchor::BottomRight:
            origin = cocos2d::CCPoint(winSize.width - width - margin, margin);
            break;
        case ui::HudAnchor::TopLeft:
            origin = cocos2d::CCPoint(margin, winSize.height - height - margin);
            break;
        case ui::HudAnchor::TopRight:
            origin = cocos2d::CCPoint(
                winSize.width - width - margin, winSize.height - height - margin);
            break;
    }
    setPosition(origin);

    // Visibility is a function of the saved preference AND the transient modal
    // state. The preference itself is never overwritten by suppression, so
    // closing the dashboard restores exactly what the player chose.
    const bool visible = ui::hudShouldBeVisible(prefs.hudVisible, g_modalSuppressed);
    setVisible(visible);

    if (visible) {
        log::info("{} hud: visible at ({:.1f},{:.1f}) anchor={} in {:.0f}x{:.0f}", kUiLog,
                  origin.x, origin.y, ui::anchorName(prefs.hudAnchor),
                  winSize.width, winSize.height);
        m_suppressionLogged = false;
    } else if (g_modalSuppressed) {
        if (!m_suppressionLogged) {
            m_suppressionLogged = true;
            log::info("{} hud: hidden for the open dashboard; preference stays {}", kUiLog,
                      prefs.hudVisible ? "visible" : "hidden");
        }
    } else {
        log::info("{} hud: hidden by saved preference fleet-apex.hud.visible=false", kUiLog);
    }
}

void PerformanceHUD::update(float dt) {
    // Visibility is re-read every frame so the dashboard can toggle it live and
    // so suppression is released the moment the popup closes.
    if (isVisible() != ui::hudShouldBeVisible(ui::current().hudVisible, g_modalSuppressed)) {
        applyPreferences();
    }
    if (!isVisible()) return;

    const int hz = ui::current().refreshHz > 0 ? ui::current().refreshHz : 4;
    const float interval = 1.f / static_cast<float>(hz);
    m_sinceRefresh += dt;
    if (m_sinceRefresh < interval) return;
    m_sinceRefresh = 0.f;
    refresh();
}

void PerformanceHUD::refresh() {
    if (!m_built || !m_core) return;

    ++m_refreshCount;

    ui::EngineView view;
    if (m_core->isReady()) {
        view = ui::makeEngineView(*m_core);
    }

    // Everything a row shows is derived from the accepted sample count, the
    // session generation, the pause state and engine readiness. When none of
    // them moved since the last completed refresh there is nothing new to draw,
    // so the presentation model is not rebuilt (v0.7.6). This is the case that
    // dominates a pause, a loading screen or a stale session - exactly where the
    // HUD was doing full model work for identical output. Freshness is still
    // evaluated first, so a stale panel is never silently skipped.
    const bool ready = m_core->isReady();
    const uint64_t accepted = view.snapshot ? view.snapshot->acceptedSamples : 0;
    const uint64_t generation = m_core->getSessionGeneration();
    const bool paused = m_core->isPaused();

    // Freshness is independent of the row set: evaluate it before the
    // structural early return below, so a row-set change cannot skip it.
    {
        const int hz = ui::current().refreshHz > 0 ? ui::current().refreshHz : 4;
        const double interval = 1.0 / static_cast<double>(hz);
        if (m_freshness.observe(accepted, interval, m_core->hasActiveSession())) {
            updateFooterFreshness();
        }
    }

    const bool unchanged = m_hasRendered && m_renderedReady == ready &&
                           m_renderedAccepted == accepted &&
                           m_renderedGeneration == generation &&
                           m_renderedPaused == paused;
    if (unchanged && !m_freshness.stale()) {
        return;
    }

    const auto model = ui::buildHud(view);

    // The row set is fixed when the nodes are built, but the engine state can
    // change afterwards: a HUD attached before the engine was ready, or a
    // section that only exists once analysis runs, has a different row set.
    // Writing new values into the old rows would silently drop or mislabel
    // metrics, so the node set is rebuilt when the labels differ.
    bool sameRows = model.lines.size() == m_lines.size();
    if (sameRows) {
        for (size_t i = 0; i < model.lines.size(); ++i) {
            if (model.lines[i].label != m_lines[i].label) {
                sameRows = false;
                break;
            }
        }
    }
    if (!sameRows) {
        log::info("{} hud: row set changed ({} -> {}), rebuilding nodes", kUiLog,
                  m_lines.size(), model.lines.size());
        removeAllChildrenWithCleanup(true);
        m_panel = nullptr;
        m_title = nullptr;
        m_footer = nullptr;
        m_lines.clear();
        m_built = false;
        buildNodes(model);
        return;
    }

    const size_t count = std::min(model.lines.size(), m_lines.size());
    for (size_t i = 0; i < count; ++i) {
        Line& line = m_lines[i];
        const auto& metric = model.lines[i];
        // The line set is fixed, but never write a metric into the wrong row.
        if (metric.label != line.label) continue;

        if (metric.value != line.value && line.valueNode) {
            line.valueNode->setString(metric.value.c_str());
            line.value = metric.value;
        }
        if (metric.state != line.state && line.valueNode) {
            line.valueNode->setColor(ui::stateColor(metric.state));
            line.state = metric.state;
        }
    }

    if (m_title && model.overall != ui::ValueState::Inactive) {
        m_title->setColor(model.overall == ui::ValueState::Problem ? ui::colorProblem()
                                                                  : ui::colorAccent());
    }

    // Publish the state these rows now describe, so the next refresh can skip
    // rebuilding an identical model.
    m_renderedReady = ready;
    m_renderedAccepted = accepted;
    m_renderedGeneration = generation;
    m_renderedPaused = paused;
    m_hasRendered = true;
}

void PerformanceHUD::updateFooterFreshness() {
    if (!m_footer) return;

    if (m_freshness.stale()) {
        // An explicit stale state is better than last night's numbers looking
        // live: the footer says how long nothing new has arrived.
        char text[128];
        std::snprintf(text, sizeof(text), "FLEET APEX V%s - NO NEW SAMPLES %.1FS",
                      FLEET_APEX_VERSION, m_freshness.secondsSinceSample());
        if (m_footer->getString() == nullptr ||
            text != std::string(m_footer->getString())) {
            m_footer->setString(text);
        }
        m_footer->setColor(ui::colorWarning());
        if (!m_staleLogged) {
            m_staleLogged = true;
            log::warn("{} hud: no new frame sample for {:.1f}s - the panel says so instead "
                      "of presenting the last sample as live",
                      kUiLog, m_freshness.secondsSinceSample());
        }
        return;
    }

    if (m_staleLogged) {
        m_staleLogged = false;
        log::info("{} hud: fresh samples resumed (accepted={})", kUiLog,
                  static_cast<unsigned long long>(m_freshness.acceptedSamples()));
    }
    if (m_footer->getString() == nullptr ||
        m_footerDefault != std::string(m_footer->getString())) {
        m_footer->setString(m_footerDefault.c_str());
    }
    m_footer->setColor(ui::colorDim());
}

} // namespace fleetapex
