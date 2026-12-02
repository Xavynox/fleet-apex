/**
 * FLEET APEX v0.4 - EngineView builder
 *
 * One place that turns a live FleetCore into the read-only EngineView the
 * presentation layer consumes, so the HUD and the dashboard cannot disagree
 * about what the engine is reporting.
 *
 * Geode-free by design: it only reads the engine through its public accessors.
 */

#ifndef FLEET_APEX_UI_ENGINE_VIEW_H
#define FLEET_APEX_UI_ENGINE_VIEW_H

#include "FleetCore.h"
#include "UI/Presentation.h"

namespace fleetapex {
namespace ui {

/// Snapshot the current engine state for display. The returned view points into
/// `core`, which must outlive the presentation build call; the resulting models
/// copy everything they display.
EngineView makeEngineView(FleetCore& core);

/// Build the live optimisation view. Exposed so any display that composes its
/// own EngineView reads the actuation layer through exactly one path.
OptimizationView makeOptimizationView(FleetCore& core);

} // namespace ui
} // namespace fleetapex

#endif // FLEET_APEX_UI_ENGINE_VIEW_H
