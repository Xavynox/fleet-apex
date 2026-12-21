#include "Geode/cocos/CCDirector.h"
#include "Renderer.hpp"
#include <decomp/PlayLayer.hpp>
#include <decomp/GJBaseGameLayer.hpp>
#include "../cl.hpp"
#include "OverdrawView.hpp"
#include "../HotKey.hpp"

using namespace geode::prelude;

static bool newPlayLayer = false;

#include <Geode/modify/PlayLayer.hpp>
class $modify(MyPlayLayer, PlayLayer) {
    void setupHasCompleted() {
        newPlayLayer = true;
        PlayLayer::setupHasCompleted();
        newPlayLayer = false;
    }

    bool init(GJGameLevel *level, bool useReplay, bool dontCreateObjects) {
        bool ret = PlayLayer::init(level, useReplay, dontCreateObjects);
        if (ret) {
            auto view = OverdrawView::create();
            if (view) {
                m_objectLayer->addChild(view->getPreDrawNode(), -10000);
                m_objectLayer->addChild(view, 10000);
                addChild(view->getText(), 10000);
            }
        }
        return ret;
    }

    void resetLevel() {
        if (newPlayLayer) {
            auto batchLayer = this->m_objectLayer;
            if (!batchLayer) {
                log::error("failed to attach renderer: batch layer not found");
                return;
            }

            auto renderer = Renderer::create(this, m_objects);
            if (renderer)
                batchLayer->addChild(renderer, -100000);
        }

        auto renderer = Renderer::get();
        if (renderer)
            renderer->reset();

        PlayLayer::resetLevel();
    }

    void updateVisibility(float dt) {
        auto renderer = Renderer::get();
        if (renderer)
            renderer->update(dt);

        if (renderer && renderer->useOptimizations()) {
            ((decomp_PlayLayer*)this)->optimized_updateVisibility(dt);
            return;
        }

        PlayLayer::updateVisibility(dt);

        if (renderer)
            renderer->finish();
    }
};

#include <Geode/modify/GJBaseGameLayer.hpp>
class $modify(RendererGJBaseGameLayer, GJBaseGameLayer) {
    void update(float dt) {
        GJBaseGameLayer::update(dt);
    }

    void processMoveActions() {
        auto renderer = Renderer::get();
        if (renderer == nullptr) {
            GJBaseGameLayer::processMoveActions();
            return;
        }

        if (renderer->useOptimizations()) {
            // Bismuth handles movement via group manager
            m_effectManager->processMoveCalculations();
        } else {
            GJBaseGameLayer::processMoveActions();
        }
    }

    void processFollowActions() {
        auto renderer = Renderer::get();
        if (!renderer) {
            GJBaseGameLayer::processFollowActions();
            return;
        }

        if (renderer->useOptimizations()) {
            // Bismuth handles follow actions via group manager
        } else {
            GJBaseGameLayer::processFollowActions();
        }
    }
};
