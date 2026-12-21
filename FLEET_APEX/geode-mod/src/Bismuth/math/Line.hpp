#pragma once

#include <common.hpp>

struct Line {
    glm::vec2 start;
    glm::vec2 normal; // clockwise normal

    Line() = default;
    Line(const glm::vec2& s, const glm::vec2& n) : start(s), normal(n) {}
};
