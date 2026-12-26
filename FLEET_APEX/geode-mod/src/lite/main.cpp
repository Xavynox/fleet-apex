// FLEET APEX 0.9: a few cuts that remove real drawing and simulation work,
// plus a frame meter so the difference can be measured.
//
//  * A feature that is switched off leaves its hook disabled.
//  * Every hook also checks its own option, so a hook that stays on does nothing extra.
//  * Nothing here touches physics, hitboxes or level data.

#include <Geode/Geode.hpp>
#include <Geode/loader/SettingV3.hpp>
#include <Geode/modify/CCParticleSystem.hpp>
#include <Geode/modify/CCParticleSystemQuad.hpp>
#include <Geode/modify/GJBaseGameLayer.hpp>
#include <Geode/modify/PauseLayer.hpp>
#include <Geode/modify/PlayLayer.hpp>
#include <Geode/ui/GeodeUI.hpp>

#include <algorithm>
#include <chrono>

using namespace geode::prelude;

namespace {

// ------------------------------------------------------------------ settings

struct Options {
    int particlePercent;
    bool noGlow;
    bool noShaders;
    bool showFps;
};

Options readOptions() {
    auto mod = Mod::get();
    Options options{
        std::clamp(static_cast<int>(mod->getSettingValue<int64_t>("particle-density")), 0, 100),
        mod->getSettingValue<bool>("disable-glow"),
        mod->getSettingValue<bool>("disable-shaders"),
        mod->getSettingValue<bool>("show-fps"),
    };
    if (mod->getSettingValue<bool>("max-fps-mode")) {
        options.particlePercent = std::min(options.particlePercent, 25);
        options.noGlow = true;
        options.noShaders = true;
    }
    return options;
}

// A function-local static is valid no matter which static initialiser asks first.
Options& options() {
    static Options current = readOptions();
    return current;
}

// ------------------------------------------------------- hooks that follow settings

Hook* g_particleUpdate = nullptr;
Hook* g_particleDraw = nullptr;
Hook* g_glow = nullptr;
Hook* g_shaders = nullptr;

template <class Self>
void claimHook(Self& self, std::string_view name, Hook*& slot, bool enabled) {
    if (auto result = self.getHook(name)) {
        slot = result.unwrap();
        slot->setAutoEnable(enabled);
    }
    else {
        log::error("No hook named {}: {}", name, result.unwrapErr());
    }
}

void setHook(Hook* hook, bool enabled) {
    if (!hook) return;
    if (auto result = hook->toggle(enabled); !result) {
        log::error("Could not switch a hook: {}", result.unwrapErr());
    }
}

// ------------------------------------------------------------------ particles

// An effect is never thinned below this many particles, so it does not vanish or flicker.
constexpr float kFewest = 4.f;

// At 0% the draw hook hides particles. They still run at 25% so bursts finish
// and remove themselves.
float particleScale() {
    int const percent = options().particlePercent;
    return percent == 0 ? 0.25f : static_cast<float>(percent) / 100.f;
}

// Emission rate to use instead of `rate` to keep about `scale` times as many particles on screen.
float thinnedRate(float rate, float total, float life, float duration, float scale) {
    if (!(rate > 0.f) || scale >= 1.f) return rate;
    if (!(life > 0.f)) return rate * scale;
    // Time over which live particles pile up: one lifetime, or less for a short burst.
    float const window = duration < 0.f ? life : std::min(std::max(duration, 1.f / 60.f), life);
    // The pool caps the count, so scale from what can actually be seen. Scaling the
    // raw rate would change nothing for an effect that already fills its pool.
    float const visible = std::min(rate * window, total);
    if (visible <= kFewest) return rate;
    float const wanted = std::max(visible * scale, kFewest);
    return std::min(rate, (wanted + 0.5f) / window);
}

void setGlowVisible(GJBaseGameLayer* layer, bool visible) {
    for (auto* batch : {
        layer->m_glowLayerT1, layer->m_glowLayerT2, layer->m_glowLayerT3, layer->m_glowLayerT4,
        layer->m_glowLayerB1, layer->m_glowLayerB2, layer->m_glowLayerB3, layer->m_glowLayerB4,
        layer->m_glowLayerB5,
    }) {
        if (batch) batch->setVisible(visible);
    }
}

// ---------------------------------------------------------------- frame meter

// Frame rate and slowest frame of the last half second, timed with a real clock.
class FrameMeter : public CCNode {
    using Clock = std::chrono::steady_clock;

    CCLabelBMFont* m_label = nullptr;
    Clock::time_point m_last = Clock::now();
    double m_elapsed = 0.0;
    double m_slowest = 0.0;
    int m_frames = 0;

    bool init() override {
        if (!CCNode::init()) return false;
        m_label = CCLabelBMFont::create("...", "bigFont.fnt");
        m_label->setScale(0.3f);
        m_label->setOpacity(170);
        m_label->setAnchorPoint({ 0.f, 1.f });
        this->addChild(m_label);
        this->setPosition({ 4.f, CCDirector::get()->getWinSize().height - 4.f });
        this->scheduleUpdate();
        return true;
    }

    void reset() {
        m_elapsed = 0.0;
        m_slowest = 0.0;
        m_frames = 0;
    }

    void update(float) override {
        auto const now = Clock::now();
        double const frame = std::chrono::duration<double>(now - m_last).count();
        m_last = now;
        if (frame > 1.0) return this->reset();  // a pause or a load, not a frame
        m_elapsed += frame;
        m_slowest = std::max(m_slowest, frame);
        ++m_frames;
        if (m_elapsed < 0.5) return;
        auto const text = fmt::format(
            "{:.0f} FPS  slowest {:.0f} ms", m_frames / m_elapsed, m_slowest * 1000.0);
        m_label->setString(text.c_str());
        this->reset();
    }

public:
    static FrameMeter* create() {
        auto meter = new FrameMeter();
        if (meter->init()) {
            meter->autorelease();
            return meter;
        }
        delete meter;
        return nullptr;
    }
};

void syncFrameMeter(PlayLayer* layer) {
    auto existing = layer->getChildByID("frame-meter"_spr);
    if (options().showFps && !existing) {
        if (auto meter = FrameMeter::create()) {
            meter->setID("frame-meter"_spr);
            layer->addChild(meter, 1000);
        }
    }
    else if (!options().showFps && existing) {
        existing->removeFromParent();
    }
}

void applyOptions() {
    bool const hadNoGlow = options().noGlow;
    options() = readOptions();
    int const percent = options().particlePercent;

    // Once on, the particle hook stays on so it can restore rates at 100%.
    bool const particleHookOn = g_particleUpdate && g_particleUpdate->isEnabled();
    setHook(g_particleUpdate, percent < 100 || particleHookOn);
    setHook(g_particleDraw, percent == 0);
    setHook(g_glow, options().noGlow);
    setHook(g_shaders, options().noShaders);

    if (auto layer = PlayLayer::get()) {
        if (hadNoGlow && !options().noGlow) setGlowVisible(layer, true);
        syncFrameMeter(layer);
    }
}

}  // namespace

// ---------------------------------------------------------------------- hooks

class $modify(ApexParticles, CCParticleSystem) {
    struct Fields {
        float chosen = 0.f;    // the rate the game asked for
        float written = -1.f;  // the rate this mod last set
    };

    static void onModify(auto& self) {
        claimHook(self, "cocos2d::CCParticleSystem::update", g_particleUpdate,
            options().particlePercent < 100);
    }

    void update(float dt) {
        auto fields = m_fields.self();
        float const now = this->getEmissionRate();
        if (now > 0.f) {
            // Anything this mod did not write is a new request from the game.
            if (now != fields->written) fields->chosen = now;
            float const target = thinnedRate(
                fields->chosen, static_cast<float>(this->getTotalParticles()),
                this->getLife(), this->getDuration(), particleScale());
            if (target != now) {
                this->setEmissionRate(target);
                fields->written = target;
            }
        }
        CCParticleSystem::update(dt);
    }
};

class $modify(ApexParticleDraw, CCParticleSystemQuad) {
    static void onModify(auto& self) {
        claimHook(self, "cocos2d::CCParticleSystemQuad::draw", g_particleDraw,
            options().particlePercent == 0);
    }

    void draw() {
        if (options().particlePercent == 0) return;
        CCParticleSystemQuad::draw();
    }
};

class $modify(ApexGlow, PlayLayer) {
    static void onModify(auto& self) {
        claimHook(self, "PlayLayer::updateVisibility", g_glow, options().noGlow);
    }

    // Runs after the game's own visibility pass, so nothing can switch glow back on.
    void updateVisibility(float dt) {
        PlayLayer::updateVisibility(dt);
        if (options().noGlow) setGlowVisible(this, false);
    }
};

class $modify(ApexShaders, GJBaseGameLayer) {
    static void onModify(auto& self) {
        claimHook(self, "GJBaseGameLayer::triggerShaderCommand", g_shaders, options().noShaders);
    }

    void triggerShaderCommand(ShaderGameObject* object) {
        // Gameplay only: the editor keeps its shaders so levels can still be built.
        bool const playing = static_cast<GJBaseGameLayer*>(PlayLayer::get()) == this;
        if (playing && options().noShaders) return;
        GJBaseGameLayer::triggerShaderCommand(object);
    }
};

class $modify(ApexPlayLayer, PlayLayer) {
    bool init(GJGameLevel* level, bool useReplay, bool dontCreateObjects) {
        if (!PlayLayer::init(level, useReplay, dontCreateObjects)) return false;
        syncFrameMeter(this);
        return true;
    }
};

class $modify(ApexPauseLayer, PauseLayer) {
    void customSetup() {
        PauseLayer::customSetup();

        auto face = ButtonSprite::create("APEX");
        face->setScale(0.55f);
        auto button = CCMenuItemExt::createSpriteExtra(face, [](CCMenuItemSpriteExtra*) {
            openSettingsPopup(Mod::get());
        });
        button->setID("settings-button"_spr);

        // The right-hand menu has an ID when the Node IDs mod is installed.
        if (auto menu = this->getChildByID("right-button-menu")) {
            menu->addChild(button);
            menu->updateLayout();
            return;
        }
        auto menu = CCMenu::create();
        menu->setPosition({ CCDirector::get()->getWinSize().width - 32.f, 24.f });
        menu->addChild(button);
        this->addChild(menu, 10);
    }
};

$on_mod(Loaded) {
    listenForAllSettingChanges([](std::string_view, std::shared_ptr<SettingV3>) {
        applyOptions();
    });
}
