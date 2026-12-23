#pragma once

#include <Geode/binding/GameObject.hpp>
#include <common.hpp>
#include "shared.h"
#include "Geode/cocos/sprite_nodes/CCSpriteBatchNode.h"
#include "ObjectBatch.hpp"
#include "ObjectUtils.hpp"
#include "OverdrawView.hpp"
#include "Shader.hpp"
#include "DebugText.hpp"
#include "DifferenceMode.hpp"
#include "GroupManager.hpp"
#include "ObjectBatchNode.hpp"
#include "ObjectSorter.hpp"
#include <unordered_map>

using namespace geode;

PackedHSV packHSV(const cocos2d::ccHSVValue& hsv);

struct TriggerStatistics {
    usize moveTriggerApplyCount = 0;
    usize rotateTriggerApplyCount = 0;
    usize followTriggerApplyCount = 0;
};

class Renderer : public cocos2d::CCNode {
private:
    inline Renderer()
        : objectBatch(*this), groupManager(*this), differenceMode(*this) {}
    ~Renderer() override;

    bool init(PlayLayer* layer, cocos2d::CCArray* objects);

    void generateBatchNodes();

    void terminate();

    void prepareShaderUniforms();

    void prepareColorChannelBuffer();

    void generateObjectInfoBuffer(std::vector<GameObject*>& objects);

    ObjectInfo generateObjectInfoFromObject(GameObject* object);

    void draw() override;

    void finish();

    void updateDebugText();

    void bindCullingComputeShaderBuffers();

    void predictBlendingStates();

    void fetchBlendingStates();

    friend class FinishNode;
    friend class ObjectBatch;

public:
    void finish();

    void update(float dt) override;

    cocos2d::CCSpriteBatchNode* getSpriteBatchNodeWithLayerId(LayerKey id);

    inline bool isColorChannelBlending(i32 channel) {
        return colorChannelsIsBlending[channel];
    }

    inline cocos2d::CCTexture2D* getSpriteSheetTexture(SpriteSheet sheet) {
        if ((i32)sheet < 0 || (i32)sheet >= (i32)SpriteSheet::COUNT)
            return nullptr;
        return spriteSheets[(i32)sheet];
    }

    PlayLayer* getPlayLayer() { return layer; }

    GroupManager& getGroupManager() { return groupManager; }
    const GroupManager& getGroupManager() const { return groupManager; }

    ObjectBatch& getObjectBatch() { return objectBatch; }

    ColorChannelBlendStates& getColorChannelBlendStates() { return colorChannelsIsBlending; }
    Shader* getCullingComputeShader() { return cullingComputeShader.get(); }

    inline bool isEnabled() const { return enabled; }
    inline bool isDebugToolsEnabled() const { return debugToolsEnabled; }
    inline bool isDifferenceModeEnabled() const { return differenceModeEnabled; }
    inline bool useOptimizations() { return !isDebugToolsEnabled(); }
    inline bool isPaused() const { return false; }

    DifferenceMode& getDifferenceMode() { return differenceMode; }

    void setEnabled(bool enabled);

    void setDifferenceModeEnabled(bool enabled);

    void setDebugTextEntry(const std::string& name, const std::string& value);

    void toggleDebugText();

    void reset();

    static Ref<Renderer> create(PlayLayer* layer, cocos2d::CCArray* objects);

    static Ref<Renderer> get();

public:
    float audioScale;
    float gameTimer = 0.0;

private:
    PlayLayer* layer;

    bool enabled = false;
    bool debugTextEnabled = false;
    bool debugToolsEnabled = false;
    bool disableObjectPulse = false;

    std::set<i32> usedColorChannels;

    std::map<std::string, std::string> debugTextEntries;

    u64 rendererStartTime = 0;

    std::unordered_map<GameObject*, usize> objectIndicies;

    glm::vec2 cameraCenterPos;

    std::set<cocos2d::CCSpriteBatchNode*> vanillaBatchNodes;
    std::vector<ObjectBatchNode*> batchNodes;

    float fpsUpdateTimer = 0.0f;

    cocos2d::CCTexture2D* spriteSheets[(i32)SpriteSheet::COUNT] = { nullptr };

    std::set<ColorChannelBlendStates> predictedObjectBlendStates;

    ColorChannelBlendStates colorChannelsIsBlending;

    DebugText* debugText;

    std::optional<TriggerStatistics> triggerStatistics;

    GPUTimer renderingTimer { "Rendering time" };

    GroupManager groupManager;

    ObjectSorter sorter;

    ObjectBatch objectBatch;
    UPtr<Shader> shader = nullptr;
    UPtr<Shader> basicShader = nullptr;
    UPtr<Shader> cullingComputeShader = nullptr;

    ColorChannelBuffer* colorChannelBuffer;
    UPtr<Buffer> colorChannelBufferObject = nullptr;

    UPtr<Buffer> objectInfoBuffer = nullptr;

    GameStateBuffer gameState;
    UPtr<Buffer> gameStateBuffer = nullptr;

    bool differenceModeEnabled = false;
    DifferenceMode differenceMode;

    i64 renderedGameObjectCount;
};
