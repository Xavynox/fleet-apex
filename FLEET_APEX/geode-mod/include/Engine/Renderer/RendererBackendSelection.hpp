/**
 * FLEET APEX v0.7.8 - capability-based backend selection (Phase 6A)
 *
 * The renderer is not allowed to depend on one phone. This module turns the
 * MEASURED capability record plus the player's consent into one of four
 * backends, and it always has a vanilla answer:
 *
 *   Vanilla       the game's own renderer. The only answer when the context was
 *                 never probed. GLES 3.1 is never a load requirement, because
 *                 the mod loads and runs with this backend.
 *   CpuReference  FLEET's CPU pipeline, for a context that cannot compute.
 *   ShadowOnly    offscreen verification runs, the visible frame stays vanilla.
 *   GpuCompute    the compute pipeline, with the draw strategy the capability
 *                 record actually proved (indirect, or instanced collapse).
 *
 * Nothing is selected from a GPU marketing name. Every branch names the fact
 * that decided it.
 */

#ifndef FLEET_APEX_RENDERER_BACKEND_SELECTION_HPP
#define FLEET_APEX_RENDERER_BACKEND_SELECTION_HPP

#include "Engine/Renderer/GpuCapabilityProbe.h"

#include <cstdint>
#include <string>

namespace fleetapex {
namespace renderer {

enum class RendererBackend : uint8_t {
    Vanilla = 0,
    CpuReference,
    ShadowOnly,
    GpuCompute
};

const char* rendererBackendId(RendererBackend backend);
const char* rendererBackendName(RendererBackend backend);

struct BackendSelectionInput {
    bool capabilityProbed = false;
    bool computeUsable = false;
    bool instancedDraw = false;
    bool indirectDraw = false;
    bool pipelineReady = false;
    bool cpuPipelineReady = false;
    bool shadowReady = false;
    bool parityPassed = false;
    bool thermalConstrained = false;
    bool gpuConsent = false;
    bool cpuConsent = false;
    /// v0.7.8.1: the CPU pipeline in this build is a REFERENCE renderer: it
    /// computes descriptors and parity, it does not submit a visible frame. A
    /// caller may only select it as a visible backend when it really can draw.
    /// False keeps it out of the visible-frame decision.
    bool cpuCanDrawVisible = false;
    bool experimentalAllowed = false;
};

struct BackendSelection {
    RendererBackend backend = RendererBackend::Vanilla;
    /// Short reason. Always non-empty.
    const char* reason = "CONTEXT NOT PROBED";
    /// The driver's own words when it refused compute, otherwise empty.
    std::string detail;
    /// True when the visible frame comes from the game, whatever else runs.
    bool vanillaVisible = true;
    /// True when a custom path was refused on this device, so the report can say
    /// so instead of leaving it unexplained.
    bool customRefused = true;
};

BackendSelection selectBackend(const BackendSelectionInput& input);

/// Selection from a real capability record, so the caller cannot pass a
/// contradictory mix of booleans.
BackendSelection selectBackendForCapability(const GpuCapability& capability,
                                            const BackendSelectionInput& input);

} // namespace renderer
} // namespace fleetapex

#endif // FLEET_APEX_RENDERER_BACKEND_SELECTION_HPP
