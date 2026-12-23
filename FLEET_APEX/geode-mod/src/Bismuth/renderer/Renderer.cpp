#include "Renderer.hpp"
#include "Geode/cocos/CCDirector.h"
#include "Geode/cocos/kazmath/include/kazmath/mat4.h"
#ifdef GEODE_IS_ANDROID
#include <Geode/cocos/platform/android/CCGL.h>
#else
#include <Geode/cocos/platform/win32/CCGL.h>
#endif
#include "Geode/cocos/robtop/keyboard_dispatcher/CCKeyboardDelegate.h"
#include "Geode/cocos/sprite_nodes/CCSpriteBatchNode.h"
#include "GroupManager.hpp"
#include "HotKey.hpp"
#include "ObjectBatchNode.hpp"
#include "SpriteMeshDictionary.hpp"
#include "ccTypes.h"
#include "common.hpp"
#include "glm/fwd.hpp"
#include <Geode/Enums.hpp>
#include <Geode/binding/GJBaseGameLayer.hpp>
#include <Geode/binding/GameObject.hpp>
#include <Geode/binding/RingObject.hpp>
#include "profiler.hpp"
#include "ObjectSorter.hpp"

using namespace geode::prelude;

static Renderer* currentRenderer;

// Helper to convert ccColor3B to ccHSVValue
static cocos2d::ccHSVValue color3BToHSV(const cocos2d::ccColor3B& color) {
    float r = color.r / 255.0f;
    float g = color.g / 255.0f;
    float b = color.b / 255.0f;
    
    float maxVal = std::max({r, g, b});
    float minVal = std::min({r, g, b});
    float delta = maxVal - minVal;
    
    cocos2d::ccHSVValue hsv;
    hsv.v = maxVal;
    
    if (delta == 0) {
        hsv.h = 0;
        hsv.s = 0;
    } else {
        hsv.s = delta / maxVal;
        
        if (maxVal == r) {
            hsv.h = 60.0f * fmodf((g - b) / delta, 6.0f);
        } else if (maxVal == g) {
            hsv.h = 60.0f * ((b - r) / delta + 2.0f);
        } else {
            hsv.h = 60.0f * ((r - g) / delta + 4.0f);
        }
        
        if (hsv.h < 0) hsv.h += 360.0f;
    }
    
    return hsv;
}

PackedHSV packHSV(const cocos2d::ccHSVValue& hsv) {
    PackedHSV ret;

    ret.hueAndFlags = glm::packHalf2x16({hsv.h, 0}) & 0xffff;

    if (hsv.absoluteSaturation) ret.hueAndFlags |= HSV_SAT_ADD;
    if (hsv.absoluteBrightness) ret.hueAndFlags |= HSV_VAL_ADD;

    ret.satAndVal = glm::packHalf2x16({hsv.s, hsv.v});

    return ret;
}

Renderer::~Renderer() { terminate(); }

class FinishNode : public CCNode {
public:
    void draw() {
        if (currentRenderer)
            currentRenderer->finish();
    }
};

Ref<Renderer> Renderer::create(PlayLayer* layer, cocos2d::CCArray* objects) {
    auto ren = new Renderer();
    ren->autorelease();

    if (!ren->init(layer, objects)) {
        delete ren;
        return nullptr;
    }

    return ren;
}

bool Renderer::init(PlayLayer* layer, CCArray* levelObjects) {
    if (currentRenderer)
        return false;
    currentRenderer = this;
    
#if defined(GEODE_IS_ANDROID)
    if (!isOpenGLAtLeastVersion(3, 1)) {
#else
    if (!isOpenGLAtLeastVersion(4, 3)) {
#endif
        Notification::create(
            "Your device doesn't support the required OpenGL version\nPlease update your drivers",
            NotificationIcon::Error,
            5.0f
        )->show();
        log::error("Device doesn't support the required OpenGL version. Version: {}", (const char*)glGetString(GL_VERSION));
        return false;
    }

    if (!hasLoadedNewerOpenGLFunctions())
        loadNewerOpenGLFunctions();

    this->layer = layer;
    
    auto size = CCDirector::get()->getWinSize();

    if (!Mod::get()->getSettingValue<bool>("bismuth_enabled"))
        return false;

    debugToolsEnabled = Mod::get()->getSettingValue<bool>("debug_tools");
    disableObjectPulse = Mod::get()->getSettingValue<bool>("disable_object_pulse");

    log::info("OpenGL Version: {}", (const char*)glGetString(GL_VERSION));

    i64 value = 0;
    glGetInteger64v(GL_MAX_SHADER_STORAGE_BLOCK_SIZE, &value);
    log::info("GL_MAX_SHADER_STORAGE_BLOCK_SIZE: {}", byteSizeToString(value));
    glGetInteger64v(GL_MAX_SHADER_STORAGE_BUFFER_BINDINGS, &value);
    log::info("GL_MAX_SHADER_STORAGE_BUFFER_BINDINGS: {}", value);

    const char* fontTexture = GameManager::get()->getFontTexture(GameManager::get()->m_loadedFont);

    auto tcache = cocos2d::CCTextureCache::get();
    spriteSheets[(i32)SpriteSheet::GAME_1]   = tcache->addImage("GJ_GameSheet.png", false);
    spriteSheets[(i32)SpriteSheet::GAME_2]   = tcache->addImage("GJ_GameSheet02.png", false);
    spriteSheets[(i32)SpriteSheet::PARTICLE] = tcache->addImage("GJ_ParticleSheet.png", false);
    spriteSheets[(i32)SpriteSheet::GLOW]     = tcache->addImage("GJ_GameSheetGlow.png", false);
    spriteSheets[(i32)SpriteSheet::FIRE]     = tcache->addImage("FireSheet_01.png", false);

    sorter.initForGameLayer(layer);

    for (auto object : CCArrayExt<GameObject*, false>(levelObjects)) {
        if (!object) continue;
        sorter.addGameObject(object);
    }
    sorter.finalizeSorting();

    std::vector<GameObject*> objects;
    for (auto it = sorter.iterator(); !it.isEnd(); it.next())
        objects.push_back(it.get());

    renderedGameObjectCount = objects.size();

    generateObjectInfoBuffer(objects);

    u32 groupCombCount = groupManager.getGroupCombinationCount();
    log::info("{} group combinations detected", groupCombCount);

    log::info("Generating vertex buffer...");

    for (auto& value : colorChannelsIsBlending)
        value = false;

    fetchBlendingStates();

    for (auto object : objects)
        objectBatch.writeGameObject(object);
    objectBatch.finishWriting();

    log::info("Sprite count: {}", objectBatch.getSpriteCount());

    std::map<std::string, std::string> shaderMacroVariables;

    log::info("Compiling shaders...");
    shader = Shader::create("objectDrawing.vert", "objectDrawing.frag", shaderMacroVariables);
    if (!shader)
        return false;

    log::info("Compiled objectDrawing shader");

    cullingComputeShader = Shader::createCompute("objectCulling.comp", shaderMacroVariables);
    if (!cullingComputeShader)
        return false;

    log::info("Compiled objectCulling shader");

    colorChannelBufferObject = Buffer::createDynamicDraw("ColorChannelBuffer", sizeof(ColorChannelBuffer));
    if (!colorChannelBufferObject)
        return false;
    colorChannelBuffer = (ColorChannelBuffer*)colorChannelBufferObject->mapWriteOnly();

    gameStateBuffer = Buffer::createDynamicDraw("GameStateBuffer", sizeof(GameStateBuffer));
    if (!gameStateBuffer)
        return false;

    debugText = DebugText::create();
    layer->addChild(debugText, 1000);

    if (useOptimizations()) {
        for (auto object : CCArrayExt<GameObject*, false>(layer->m_objects)) {
            if (object != layer->m_endPortal)
                object->deactivateObject(true);
        }
    }

    generateBatchNodes();

    setZOrder(-99999);
    setEnabled(true);

    rendererStartTime = getTime();

    layer->m_objectLayer->addChild(new FinishNode, 99999);

    reset();

    if (debugToolsEnabled) {
        Notification::create(
            "Debug tools removes ALL optimizations!\nDisable it for better performance",
            NotificationIcon::Error,
            5.0f
        )->show();
    }

    log::info("Bismuth renderer initialized");
    return true;
}

void Renderer::terminate() {
    currentRenderer = nullptr;
    shader = nullptr;
    basicShader = nullptr;
    cullingComputeShader = nullptr;
    objectInfoBuffer = nullptr;
    colorChannelBufferObject = nullptr;
    gameStateBuffer = nullptr;
}

void Renderer::generateBatchNodes() {
    for (auto& key : objectBatch.getUsedLayerIds()) {
        auto node = ObjectBatchNode::create(key);
        batchNodes.push_back(node);
        layer->m_objectLayer->addChild(node, -100000);
        vanillaBatchNodes.insert(node);
    }
}

void Renderer::prepareShaderUniforms() {
    // Prepare shader uniforms for the current frame
}

void Renderer::prepareColorChannelBuffer() {
    if (!colorChannelBuffer) return;

    std::memset(colorChannelBuffer, 0, sizeof(ColorChannelBuffer));

    for (auto channel : usedColorChannels) {
        if (channel >= 0 && channel < 1101) {
            bool blend = colorChannelsIsBlending[channel];
            u8 val = blend ? 255 : 0;
            colorChannelBuffer->u_channelColors[channel] = RGBA{val, val, val, 255};
        }
    }

    colorChannelBufferObject->flush(0, sizeof(ColorChannelBuffer));
}

void Renderer::generateObjectInfoBuffer(std::vector<GameObject*>& objects) {
    // Implementation for generating object info buffer
}

ObjectInfo Renderer::generateObjectInfoFromObject(GameObject* object) {
    ObjectInfo info;

    info.flags = 0;

    if (object->m_activeMainColorID > 0) {
        // Note: OBJECT_FLAG_HAS_BASE_HSV is used for base color
        info.flags |= OBJECT_FLAG_HAS_BASE_HSV;
        if (object->m_colorSprite)
            info.baseHSV = packHSV(color3BToHSV(object->m_colorSprite->getColor()));
    }

    if (object->m_detailColor && object->m_detailColor->m_usesHSV) {
        info.flags |= OBJECT_FLAG_HAS_DETAIL_HSV;
        info.detailHSV = packHSV(object->m_detailColor->m_hsv);
    }

    float opacity = (object->m_opacityMod2 > 0.0) ? object->m_opacityMod2 : 1.0;
    float glowOpacity = object->m_opacityMod;
    float blackChildOpacity = 1.0f;

    if (object->m_hasCustomChild && !object->m_blackChildOpacityLocked && object->m_blackChildOpacity > 0.0f)
        blackChildOpacity = object->m_blackChildOpacity;

    info.opacityValues = glm::packUnorm4x8({opacity, blackChildOpacity, glowOpacity, 0});

    if (object->m_cantColorGlow && object->m_glowSprite) {
        auto color = object->m_glowSprite->getColor();

        info.flags |= OBJECT_FLAG_HAS_STATIC_GLOW_COLOR;
        info.staticGlowColor = {color.r, color.g, color.b, 255};
    }

    if (object->m_isInvisibleBlock) info.flags |= OBJECT_FLAG_IS_INVISIBLE_BLOCK;
    if (object->m_customGlowColor)  info.flags |= OBJECT_FLAG_SPECIAL_GLOW_COLOR;
    if (object->m_glowColorIsLBG)   info.flags |= OBJECT_FLAG_IS_GLOW_COLOR_LBG;

    if (object->m_objectType == GameObjectType::Solid)
        info.flags |= OBJECT_FLAG_IS_STATIC_OBJECT;
    info.fadeMargin = object->m_fadeMargin;

    return info;
}

void Renderer::draw() {
    PROFILER_SCOPE("Renderer::draw");
    fetchBlendingStates();

    u64 prevTime = getTime();
    prepareShaderUniforms();
    if (!isPaused()) {
        prepareColorChannelBuffer();
        groupManager.updateGroupStateBuffer();

        objectBatch.predraw();
    }

    renderingTimer.start();
}

void Renderer::finish() {
    renderingTimer.stop();

    updateDebugText();
}

void Renderer::updateDebugText() {
    std::string text = "";

    if (differenceModeEnabled && !enabled) {
        debugText->setText(text);
        return;
    }
    
    if (differenceModeEnabled && enabled)
        text += "Difference mode is enabled (F9 to disable)\n";
    else if (!enabled)
        text += "Bismuth renderer is disabled (F8 to enable)\n";

    if (debugTextEnabled) {
        auto screenSize = CCDirector::get()->getWinSizeInPixels();

        text += fmt::format("Bismuth renderer {}\n", Mod::get()->getVersion().toVString());
        text += fmt::format("OpenGL {}\n", (const char*)glGetString(GL_VERSION));
        text += fmt::format("{}\n", (const char*)glGetString(GL_VENDOR));
        text += fmt::format("{}\n", (const char*)glGetString(GL_RENDERER));

        for (auto& [name, value] : debugTextEntries)
            text += name + ": " + value + "\n";

        text += "\n";
        if (debugToolsEnabled)
            text += "Debug tools enabled, all optimizations disabled\n";
        text += "Press F3 to hide this screen\n";
    }

    debugText->setText(text);
}

void Renderer::bindCullingComputeShaderBuffers() {
    gameStateBuffer->bindAsUniformBuffer(GAME_STATE_BUFFER_BINDING);
    objectInfoBuffer->bindAsStorageBuffer(OBJECT_INFO_BUFFER_BINDING);
    colorChannelBufferObject->bindAsStorageBuffer(COLOR_CHANNEL_BUFFER_BINDING);
    groupManager.bindGroupStateBuffers();
}

void Renderer::predictBlendingStates() {
    // Predict blending states for the current frame
}

void Renderer::fetchBlendingStates() {
    // Fetch blending states from the game
}

static const std::map<i32, i32> colorTriggerObjectIds = {
    { 29,  1000 },
    { 30,  1001 },
    { 104, 1002 },
    { 105, 1004 },
    { 221, 1 },
    { 717, 2 },
    { 718, 3 },
    { 743, 4 },
    { 744, 1003 },
    { 899, -1 },
    { 900, -1 },
    { 915, -1 },
};

Ref<Renderer> Renderer::get() {
    return currentRenderer;
}

void Renderer::setEnabled(bool enabled) {
    if (useOptimizations() && !enabled)
        return;

    this->enabled = enabled;
    setVisible(enabled);
    for (auto node : batchNodes)
        node->setVisible(enabled);
    for (auto batch : vanillaBatchNodes)
        batch->setVisible(!enabled);

    if (useOptimizations()) {
        layer->m_game2LayerT1->setVisible(true);
        layer->m_gameBlendingLayerT1->setVisible(true);
        layer->m_gameLayerT1->setVisible(true);
    }

    updateDebugText();
}

void Renderer::setDifferenceModeEnabled(bool enabled) {
    differenceModeEnabled = enabled;
    updateDebugText();
}

void Renderer::setDebugTextEntry(const std::string& name, const std::string& value) {
    debugTextEntries[name] = value;
}

void Renderer::reset() {
    groupManager.resetGroupStates();
}

void Renderer::toggleDebugText() {
    debugTextEnabled = !debugTextEnabled;
    updateDebugText();
}

DECLARE_HOTKEY(KEY_F3, {
    if (currentRenderer)
        currentRenderer->toggleDebugText();
})

DECLARE_HOTKEY(KEY_F8, {
    if (currentRenderer)
        currentRenderer->setEnabled(!currentRenderer->isEnabled());
})

DECLARE_HOTKEY(KEY_F9, {
    if (currentRenderer)
        currentRenderer->setDifferenceModeEnabled(!currentRenderer->isDifferenceModeEnabled());
})
