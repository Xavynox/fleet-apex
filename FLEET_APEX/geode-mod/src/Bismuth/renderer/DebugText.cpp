#include "DebugText.hpp"

using namespace geode::prelude;

DebugText* DebugText::create() {
    auto ret = new DebugText();
    if (ret && ret->init("", "bigFont.fnt")) {
        ret->autorelease();
        return ret;
    }
    CC_SAFE_DELETE(ret);
    return nullptr;
}

void DebugText::setText(const std::string& text) {
    setString(text.c_str());
}
