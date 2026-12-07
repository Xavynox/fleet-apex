/**
 * FLEET APEX v0.7.6 hotfix - Dashboard structural signature
 *
 * The dashboard used to rebuild its entire node tree whenever its signature
 * changed, and the signature included each metric's CURRENT note-line count.
 * Ordinary freshness transitions (FRESH -> STALE, STALE -> INSUFFICIENT) add or
 * remove an explanatory line, so they changed the signature, rebuilt the body,
 * recomputed the content height and moved every row below them. That is the
 * confirmed cause of the disappearing rows, the changing content height and the
 * whole panel shifting vertically in the device recording.
 *
 * This header is the single definition of what is genuinely STRUCTURAL:
 *
 *   - ordered section identifiers,
 *   - ordered metric identifiers,
 *   - each metric's RESERVED note-slot count (a layout descriptor, not text),
 *   - graph visibility,
 *   - user-controlled section visibility and control captions.
 *
 * It deliberately excludes everything that changes while the panel is open:
 * metric values, value state/colour, freshness, explanatory text, FPS readings,
 * benchmark frame counts and thermal readings. Those are rewritten in place on
 * nodes whose identity and position never change.
 *
 * Pure and Geode-free, so the rule is unit-tested against the production model.
 */

#ifndef FLEET_APEX_UI_DASHBOARD_STRUCTURE_H
#define FLEET_APEX_UI_DASHBOARD_STRUCTURE_H

#include <algorithm>
#include <string>
#include <vector>

#include "UI/Presentation.h"
#include "UI/UIInteraction.h"

namespace fleetapex {
namespace ui {

struct StructureOptions {
    /// Presentation option: is the graph part of this build at all.
    bool graphVisible = true;
    /// Control captions and positions. Only a preference change alters it.
    std::string controlsKey;
};

/// "LABEL:reservedSlots;" per metric. The RESERVED count is schema, so it is
/// stable across every value and freshness state of the same row.
inline void appendMetricSchema(std::string& out, const std::vector<Metric>& metrics) {
    for (const auto& metric : metrics) {
        out += metric.label;
        out += ':';
        out += std::to_string(metric.noteSlots);
        out += ';';
    }
}

/// Ordered sections and their metric schemas. Section presence is a structural
/// preference; section contents are identified by label only.
inline std::string sectionSchema(const DashboardModel& model) {
    std::string structure;
    for (const auto& section : model.sections) {
        structure += section.title;
        structure += '|';
        appendMetricSchema(structure, section.metrics);
    }
    return structure;
}

/// The structural signature. Context, footer and title text are NOT included:
/// they are rewritten in place in fixed slots (see equality note below), so a
/// new session id or level name can never rebuild the panel.
inline DashboardSignature dashboardSignatureOf(const DashboardModel& model,
                                               const StructureOptions& options) {
    DashboardSignature signature;
    signature.structure = sectionSchema(model);

    std::string planned = model.planned.title;
    planned += '|';
    appendMetricSchema(planned, model.planned.metrics);
    signature.planned = planned;

    signature.graph = (model.showGraph && options.graphVisible) ? "on" : "off";
    signature.controls = options.controlsKey;
    // title / context / footer stay empty on purpose: they are dynamic text in
    // fixed slots, and the signature is what decides whether to rebuild.
    return signature;
}

/// Height of the section headers, metric rows and graph blocks that the schema
/// describes. Row heights come from the RESERVED slots, so this value is
/// identical for every value/freshness state of the same model structure.
inline float structureHeightOf(const DashboardModel& model) {
    float height = 0.f;
    for (const auto& section : model.sections) {
        height += kSectionHeaderHeight;
        for (const auto& metric : section.metrics) {
            height += rowHeightForSlots(metric.noteSlots);
        }
        if (model.showGraph && section.title == "FRAME TIMING") {
            height += kGraphBlockHeight;
        }
    }
    height += kSectionHeaderHeight;  // planned
    for (const auto& metric : model.planned.metrics) {
        height += rowHeightForSlots(metric.noteSlots);
    }
    return height;
}

/// Offset of the frame-time graph block from the top of the content. Derived
/// from the same schema, so it cannot move while values change.
inline float graphBlockTopOf(const DashboardModel& model) {
    float top = 0.f;
    for (const auto& section : model.sections) {
        top += kSectionHeaderHeight;
        for (const auto& metric : section.metrics) {
            top += rowHeightForSlots(metric.noteSlots);
        }
        if (model.showGraph && section.title == "FRAME TIMING") return top;
    }
    return top;
}

/// Longest reserved note line count in the model (diagnostic/test helper).
inline size_t reservedNoteSlotsOf(const DashboardModel& model) {
    size_t slots = 0;
    for (const auto& section : model.sections) {
        for (const auto& metric : section.metrics) slots = std::max(slots, metric.noteSlots);
    }
    for (const auto& metric : model.planned.metrics) slots = std::max(slots, metric.noteSlots);
    return slots;
}

} // namespace ui
} // namespace fleetapex

#endif // FLEET_APEX_UI_DASHBOARD_STRUCTURE_H
