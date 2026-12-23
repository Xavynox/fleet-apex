#pragma once

#include <common.hpp>
#include "Line.hpp"
#include "ConvexPolygon.hpp"

class ConvexList {
public:
    void addLine(const Line& line) {
        lines.push_back(line);
    }

    void addPolygon(const ConvexPolygon& polygon) {
        polygons.push_back(polygon);
    }

    const std::vector<Line>& getLines() const { return lines; }
    const std::vector<ConvexPolygon>& getPolygons() const { return polygons; }

private:
    std::vector<Line> lines;
    std::vector<ConvexPolygon> polygons;
};
