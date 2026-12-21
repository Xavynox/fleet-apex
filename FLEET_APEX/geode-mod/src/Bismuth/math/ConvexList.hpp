#pragma once

#include <common.hpp>
#include "Line.hpp"

class ConvexList {
public:
    void addLine(const Line& line) {
        lines.push_back(line);
    }

    const std::vector<Line>& getLines() const { return lines; }

private:
    std::vector<Line> lines;
};
