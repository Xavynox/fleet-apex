#include "ObjectBatch.hpp"
#include "Renderer.hpp"
#include "SpriteMeshDictionary.hpp"
#include "common.hpp"
#include "glm/fwd.hpp"
#include "math/ConvexList.hpp"
#include "math/ConvexPolygon.hpp"
#include "../profiler.hpp"

using namespace geode::prelude;

SpriteVertexTransforms ObjectBatch::getSpriteVertexTransform(
    cocos2d::CCSprite* sprite,
    const cocos2d::CCAffineTransform& transform,
    SpriteSheet spriteSheet
) {
    CCRect crop = sprite->getTextureRect();
    
    CCTexture2D* texture = renderer.getSpriteSheetTexture(spriteSheet);
    if (texture == nullptr) return {};

    glm::vec2 posBottomLeft  = ccPointToGLM(CCPointApplyAffineTransform(sprite->getOffsetPosition(), transform));
    glm::vec2 posRightVector = glm::vec2(transform.a, transform.b) * crop.size.width;
    glm::vec2 posUpVector    = glm::vec2(transform.c, transform.d) * crop.size.height;

    glm::vec2 texBottomLeft;
    glm::vec2 texRightVector;
    glm::vec2 texUpVector;

    if (!sprite->isTextureRectRotated()) {
        texBottomLeft  = { crop.origin.x, crop.origin.y + crop.size.height };
        texRightVector = { crop.size.width, 0 };
        texUpVector    = { 0, -crop.size.height };
    } else {
        texBottomLeft  = { crop.origin.x, crop.origin.y };
        texRightVector = { 0, crop.size.width };
        texUpVector    = { crop.size.height, 0 };
    }
    
    if (sprite->isFlipX()) {
        posBottomLeft += posRightVector;
        posRightVector = -posRightVector;
    }
    if (sprite->isFlipY()) {
        posBottomLeft += posUpVector;
        posUpVector = -posUpVector;
    }

    float contentScaleFactor = CCDirector::get()->getContentScaleFactor();
    glm::vec2 texCoordFactor = glm::vec2(
        contentScaleFactor / texture->getPixelsWide(),
        contentScaleFactor / texture->getPixelsHigh()
    );

    texBottomLeft *= texCoordFactor;
    texRightVector *= texCoordFactor;
    texUpVector *= texCoordFactor;

    return {
        posBottomLeft,
        posRightVector,
        posUpVector,
        texBottomLeft,
        texRightVector,
        texUpVector
    };
}

void ObjectBatch::prepareSpriteMeshWrite(
    GameObject* parentObject,
    cocos2d::CCSprite* sprite,
    SpriteType type,
    const cocos2d::CCAffineTransform& transform
) {
    auto convexList = SpriteMeshDictionary::getSpriteMeshForSprite(sprite);
    if (!convexList) return;

    writeSpriteMeshFromConvexList(*convexList);
}

void ObjectBatch::writeSpriteVertex(glm::vec2 pos) {
    if (vertexCount >= verticies.size()) return;

    verticies[vertexCount++] = ObjectVertex{pos};
}

void ObjectBatch::writeSpriteMeshFromConvexList(const ConvexList& list) {
    // Implementation would write convex hull vertices to the vertex buffer
    // This is simplified for integration
}

void ObjectBatch::addSprite(
    GameObject* parentObject,
    cocos2d::CCSprite* sprite,
    SpriteType type,
    const cocos2d::CCAffineTransform& transform
) {
    auto transforms = getSpriteVertexTransform(sprite, transform, SpriteSheet::GAME_1);
    
    // Write quad vertices using transforms
    writeSpriteVertex(transforms.positionBottomLeft);
    writeSpriteVertex(transforms.positionBottomLeft + transforms.positionRight);
    writeSpriteVertex(transforms.positionBottomLeft + transforms.positionRight + transforms.positionUp);
    writeSpriteVertex(transforms.positionBottomLeft + transforms.positionUp);
}

void ObjectBatch::addSpriteWithCustomVanillaMesh(cocos2d::CCSprite* sprite) {
    // Fallback to vanilla mesh rendering
}

void ObjectBatch::writeGameObject(GameObject* object) {
    // Implementation to write game object to batch
}

void ObjectBatch::finishWriting() {
    // Finalize vertex buffer
}

void ObjectBatch::draw(const LayerKey& layer) {
    if (!shouldDraw(layer)) return;

    ccGLBindTexture2D(renderer.getSpriteSheetTexture(layer.spriteSheet)->getName());

    if (layer.blending || layer.spriteSheet == SpriteSheet::GLOW)
        ccGLBlendFunc(GL_SRC_ALPHA, GL_ONE);
    else
        ccGLBlendFunc(GL_ONE, GL_ONE_MINUS_SRC_ALPHA);

    if (glMultiDrawArraysIndirect) {
        // Draw using indirect buffer - implementation depends on sorted batch data
    }

    glMemoryBarrier(GL_ALL_BARRIER_BITS);
}

void ObjectBatch::predraw() {
    PROFILER_SCOPE("ObjectBatch::predraw");
    cullingComputeShaderTimer.start();

    const auto& blendStates = renderer.getColorChannelBlendStates();

    auto newSortedBatch = workGroupScheduler.fetchSortedBatchForBlendStates(blendStates);
    if (newSortedBatch)
        sortedBatch = newSortedBatch;
    else if (!sortedBatch) {
        workGroupScheduler.waitForJobs();
        sortedBatch = workGroupScheduler.fetchSortedBatchForBlendStates(blendStates);
        if (!sortedBatch)
            return;
    }

    Shader* computeShader = renderer.getCullingComputeShader();

    computeShader->use();

    prepareCullingComputeShader();
    renderer.bindCullingComputeShaderBuffers();
    sortedBatch->bindBuffers();

    if (glDispatchCompute) {
        glDispatchCompute(sortedBatch->workGroupCount, 1, 1);
    }

    cullingComputeShaderTimer.stop();
}

void ObjectBatch::prepareCullingComputeShader() {
    inputSpriteBuffer->bindAsStorageBuffer(INPUT_SPRITE_BUFFER_BINDING);
    rawSpriteBuffer->bind();
}
