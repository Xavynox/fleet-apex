#pragma once

#include <Geode/Geode.hpp>
#include <common.hpp>

class DebugText : public cocos2d::CCLabelBMFont {
public:
    static DebugText* create();

    void setText(const std::string& text);
};
