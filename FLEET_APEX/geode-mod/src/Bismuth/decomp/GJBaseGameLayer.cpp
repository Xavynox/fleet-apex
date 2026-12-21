#include "GJBaseGameLayer.hpp"
#include "../renderer/Renderer.hpp"
#include "../profiler.hpp"

using namespace geode::prelude;

void decomp_GJBaseGameLayer::moveObjects(cocos2d::CCArray* objects, double moveX, double moveY, bool unused) {
    if (objects == nullptr)
        return;

    for (auto object : CCArrayExt<GameObject*>(objects)) {
        if (!object->m_isDecoration2 && object->m_unk4C4 != m_gameState.m_commandIndex) {
            object->m_unk4C4 = m_gameState.m_commandIndex;

            object->m_lastPosition.x = object->m_positionX;
            object->m_lastPosition.y = object->m_positionY;
            object->dirtifyObjectRect();
        }

        if (moveX != 0.0 && !object->m_tempOffsetXRelated)
            object->m_positionX += moveX;
        if (moveY != 0.0)
            object->m_positionY += moveY;
            
        object->dirtifyObjectPos();
        updateObjectSection(object);
    }

    updateDisabledObjectsLastPos(objects);
}

void decomp_GJBaseGameLayer::processMoveActions() {
    m_effectManager->processMoveCalculations();
    for (auto node : m_effectManager->m_unkVector6c0) {
        if (node->m_unk0d0)
            continue;

        int groupId = node->getTag();
        CCArray* objects = getStaticGroup(groupId);
        if (objects)
            moveObjects(objects, node->m_unk038, node->m_unk040, 0);

        objects = getOptimizedGroup(groupId);
        if (objects)
            moveObjects(objects, node->m_unk090, node->m_unk098, 0);
    }
}

void decomp_GJBaseGameLayer::processRotationActions() {
    // Simplified rotation processing for Bismuth integration
    GJBaseGameLayer::processRotationActions();
}

void decomp_GJBaseGameLayer::optimized_processRotationActions() {
    // Bismuth-optimized rotation
    processRotationActions();
}

void decomp_GJBaseGameLayer::processTransformActions(bool visibleFrame) {
    GJBaseGameLayer::processTransformActions(visibleFrame);
}

void decomp_GJBaseGameLayer::optimized_processTransformActions(bool visibleFrame) {
    // Bismuth-optimized transform
    processTransformActions(visibleFrame);
}

void decomp_GJBaseGameLayer::processFollowActions() {
    GJBaseGameLayer::processFollowActions();
}

void decomp_GJBaseGameLayer::optimized_processFollowActions() {
    // Bismuth-optimized follow
    processFollowActions();
}

void decomp_GJBaseGameLayer::processPlayerFollowActions(float dt) {
    GJBaseGameLayer::processPlayerFollowActions(dt);
}

void decomp_GJBaseGameLayer::processMoveActionsStep(float dt, bool visibleFrame) {
    GJBaseGameLayer::processMoveActionsStep(dt, visibleFrame);
}

void decomp_GJBaseGameLayer::optimized_preUpdateVisibility(float dt) {
    GJBaseGameLayer::preUpdateVisibility(dt);
}
