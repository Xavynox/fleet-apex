#pragma once

#include <common.hpp>

class ConvexPolygon {
public:
    void addLine(const Line& line) {
        lines.push_back(line);
    }

    void addPolygon(const ConvexPolygon& polygon) {
        lines.insert(lines.end(), polygon.lines.begin(), polygon.lines.end());
    }

    const std::vector<Line>& getLines() const { return lines; }

private:
    std::vector<Line> lines;
};
