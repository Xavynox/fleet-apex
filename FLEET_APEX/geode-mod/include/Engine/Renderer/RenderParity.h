/**
 * FLEET APEX v0.7.8 - CPU/GPU parity checker
 *
 * Compares the GPU-produced scene output against the CPU reference for the same
 * frame and the same inputs. It checks, in order:
 *
 *   1. count and per-instance identity (same sprite, same batch, same slot),
 *   2. stable order (same sequence of sprite ids),
 *   3. numeric transforms, corners, bounds and colour within tolerance.
 *
 * Tolerances are documented here, not chosen per run. They are small relative to
 * a level unit (1.0 = one GD unit) and reflect float32 storage, nothing more.
 * A mismatch is reported with the first failing sprite and the measured error.
 */

#ifndef FLEET_APEX_RENDER_PARITY_H
#define FLEET_APEX_RENDER_PARITY_H

#include "Engine/Renderer/CpuReferenceRenderer.h"

#include <cstdint>
#include <string>

namespace fleetapex {
namespace renderer {

struct ParityTolerance {
    /// Position, corner and bounds error allowed in level units.
    float position = 0.05f;
    /// Per-channel colour error allowed in 0..1 space.
    float color = 0.004f;
};

struct ParityResult {
    bool compared = false;
    bool identityOk = false;
    bool orderOk = false;
    bool valuesOk = false;

    uint32_t referenceCount = 0;
    uint32_t candidateCount = 0;
    uint32_t missing = 0;
    uint32_t extra = 0;
    uint32_t orderMismatches = 0;
    float maxPositionError = 0.f;
    float maxColorError = 0.f;

    /// First failing sprite or reason. Empty when passed().
    std::string reason;

    bool passed() const {
        return compared && identityOk && orderOk && valuesOk && missing == 0 && extra == 0 &&
               orderMismatches == 0;
    }
};

class RenderParityChecker {
public:
    static ParityResult compare(const SceneOutput& reference, const SceneOutput& candidate,
                                const ParityTolerance& tolerance = ParityTolerance());
};

} // namespace renderer
} // namespace fleetapex

#endif // FLEET_APEX_RENDER_PARITY_H
