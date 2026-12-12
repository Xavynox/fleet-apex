#include "Engine/Renderer/RendererBackendSelection.hpp"

namespace fleetapex {
namespace renderer {

const char* rendererBackendId(RendererBackend backend) {
    switch (backend) {
        case RendererBackend::Vanilla: return "BACKEND_VANILLA";
        case RendererBackend::CpuReference: return "BACKEND_CPU_REFERENCE";
        case RendererBackend::ShadowOnly: return "BACKEND_SHADOW_ONLY";
        case RendererBackend::GpuCompute: return "BACKEND_GPU_COMPUTE";
    }
    return "BACKEND_VANILLA";
}

const char* rendererBackendName(RendererBackend backend) {
    switch (backend) {
        case RendererBackend::Vanilla: return "vanilla renderer";
        case RendererBackend::CpuReference: return "cpu reference renderer";
        case RendererBackend::ShadowOnly: return "shadow verification only";
        case RendererBackend::GpuCompute: return "gpu compute renderer";
    }
    return "vanilla renderer";
}

BackendSelection selectBackend(const BackendSelectionInput& input) {
    BackendSelection selection;

    // 1. Without a probed context nothing about this device is known. This is
    //    also the path a GLES 2.0 phone takes, and the mod must still load.
    if (!input.capabilityProbed) {
        selection.backend = RendererBackend::Vanilla;
        selection.reason = "CONTEXT NOT PROBED";
        selection.vanillaVisible = true;
        selection.customRefused = true;
        return selection;
    }

    // 2. Thermal pressure outranks every custom path.
    if (input.thermalConstrained) {
        selection.backend = RendererBackend::Vanilla;
        selection.reason = "THERMAL CONSTRAINT";
        selection.vanillaVisible = true;
        selection.customRefused = true;
        return selection;
    }

    // 3. A visible custom draw needs consent, a ready pipeline, a draw strategy
    //    the driver really exposed, and a PASSED parity gate.
    if (input.gpuConsent) {
        if (!input.computeUsable) {
            selection.backend = input.shadowReady ? RendererBackend::ShadowOnly
                                                  : RendererBackend::Vanilla;
            selection.reason = "COMPUTE UNAVAILABLE";
            selection.vanillaVisible = true;
            selection.customRefused = true;
            return selection;
        }
        if (!input.pipelineReady) {
            selection.backend = input.shadowReady ? RendererBackend::ShadowOnly
                                                  : RendererBackend::Vanilla;
            selection.reason = "PIPELINE NOT READY";
            selection.vanillaVisible = true;
            selection.customRefused = true;
            return selection;
        }
        if (!input.instancedDraw) {
            // The pipeline draws one instanced call per batch and collapses the
            // instances the compute pass rejected. Without instanced draws there
            // is no readback-free draw, and a readback is not an option.
            selection.backend = input.shadowReady ? RendererBackend::ShadowOnly
                                                  : RendererBackend::Vanilla;
            selection.reason = "NO INSTANCED DRAW ENTRY POINT";
            selection.vanillaVisible = true;
            selection.customRefused = true;
            return selection;
        }
        if (!input.parityPassed) {
            selection.backend = input.shadowReady ? RendererBackend::ShadowOnly
                                                  : RendererBackend::Vanilla;
            selection.reason = "PARITY GATE NOT PASSED";
            selection.vanillaVisible = true;
            selection.customRefused = true;
            return selection;
        }
        selection.backend = RendererBackend::GpuCompute;
        selection.reason = input.indirectDraw ? "GLES 3.1 COMPUTE WITH INDIRECT DRAW"
                                              : "GLES 3.1 COMPUTE WITH INSTANCED COLLAPSE";
        selection.vanillaVisible = false;
        selection.customRefused = false;
        return selection;
    }

    // 4. CPU pipeline: consent plus a ready implementation that can really
    //    submit a visible frame. `CpuReference` is a reference implementation in
    //    this build, so selecting it for the visible frame would be a claim it
    //    cannot honour (v0.7.8.1).
    if (input.cpuConsent && input.cpuPipelineReady) {
        if (!input.cpuCanDrawVisible) {
            selection.backend = input.shadowReady ? RendererBackend::ShadowOnly
                                                  : RendererBackend::Vanilla;
            selection.reason = "CPU PIPELINE IS A REFERENCE ONLY";
            selection.vanillaVisible = true;
            selection.customRefused = true;
            return selection;
        }
        selection.backend = RendererBackend::CpuReference;
        selection.reason = "CPU PIPELINE READY";
        selection.vanillaVisible = false;
        selection.customRefused = false;
        return selection;
    }

    // 5. Shadow verification still runs when it can, but the visible frame stays
    //    the game's own.
    if (input.shadowReady) {
        selection.backend = RendererBackend::ShadowOnly;
        selection.reason = "SHADOW VERIFICATION ONLY";
        selection.vanillaVisible = true;
        selection.customRefused = true;
        return selection;
    }

    selection.backend = RendererBackend::Vanilla;
    selection.reason = "NO READY CUSTOM PATH";
    selection.vanillaVisible = true;
    selection.customRefused = true;
    return selection;
}

BackendSelection selectBackendForCapability(const GpuCapability& capability,
                                            const BackendSelectionInput& input) {
    BackendSelectionInput effective = input;
    effective.capabilityProbed = capability.probed;
    effective.computeUsable = capability.computeUsable();
    effective.instancedDraw = capability.instancedDraw;
    effective.indirectDraw = capability.indirectDraw;

    BackendSelection selection = selectBackend(effective);
    // The driver's exact refusal is carried through verbatim, never paraphrased.
    if (capability.probed && !capability.computeUsable() && !capability.blockedReason.empty()) {
        selection.detail = capability.blockedReason;
    }
    return selection;
}

} // namespace renderer
} // namespace fleetapex
