#include "Engine/Renderer/RenderParity.h"

#include <cmath>
#include <cstdio>

namespace fleetapex {
namespace renderer {
namespace {

float absDiff(float a, float b) {
    if (!std::isfinite(a) || !std::isfinite(b)) return 1e9f;
    return std::fabs(a - b);
}

float maxColorDiff(const Color& a, const Color& b) {
    return std::max(std::max(absDiff(a.r, b.r), absDiff(a.g, b.g)),
                    std::max(absDiff(a.b, b.b), absDiff(a.a, b.a)));
}

} // namespace

ParityResult RenderParityChecker::compare(const SceneOutput& reference,
                                          const SceneOutput& candidate,
                                          const ParityTolerance& tolerance) {
    ParityResult result;
    result.compared = true;
    result.referenceCount = static_cast<uint32_t>(reference.instances.size());
    result.candidateCount = static_cast<uint32_t>(candidate.instances.size());

    if (result.candidateCount > result.referenceCount) {
        result.extra = result.candidateCount - result.referenceCount;
    } else {
        result.missing = result.referenceCount - result.candidateCount;
    }
    if (result.missing != 0 || result.extra != 0) {
        char buffer[128];
        std::snprintf(buffer, sizeof(buffer),
                      "instance count differs: reference %u, candidate %u",
                      result.referenceCount, result.candidateCount);
        result.reason = buffer;
        result.identityOk = false;
        result.orderOk = false;
        result.valuesOk = false;
        return result;
    }

    result.identityOk = true;
    result.orderOk = true;
    result.valuesOk = true;

    for (uint32_t i = 0; i < result.referenceCount; ++i) {
        const RenderInstance& ref = reference.instances[i];
        const RenderInstance& got = candidate.instances[i];

        if (ref.spriteId != got.spriteId) {
            result.orderOk = false;
            ++result.orderMismatches;
            if (result.reason.empty()) {
                char buffer[128];
                std::snprintf(buffer, sizeof(buffer),
                              "order mismatch at %u: reference sprite %u, candidate %u", i,
                              ref.spriteId, got.spriteId);
                result.reason = buffer;
            }
        }
        if (ref.stableIndex != got.stableIndex || ref.batchIndex != got.batchIndex) {
            result.identityOk = false;
            if (result.reason.empty()) {
                char buffer[128];
                std::snprintf(buffer, sizeof(buffer),
                              "identity mismatch at %u (slot %u/%u, batch %u/%u)", i,
                              ref.stableIndex, got.stableIndex, ref.batchIndex,
                              got.batchIndex);
                result.reason = buffer;
            }
        }

        for (int c = 0; c < 4; ++c) {
            const float error = std::max(absDiff(ref.corners[c].x, got.corners[c].x),
                                         absDiff(ref.corners[c].y, got.corners[c].y));
            if (error > result.maxPositionError) result.maxPositionError = error;
        }
        const float boundsError =
            std::max(std::max(absDiff(ref.bounds.minX, got.bounds.minX),
                              absDiff(ref.bounds.minY, got.bounds.minY)),
                     std::max(absDiff(ref.bounds.maxX, got.bounds.maxX),
                              absDiff(ref.bounds.maxY, got.bounds.maxY)));
        if (boundsError > result.maxPositionError) result.maxPositionError = boundsError;

        const float colorError = maxColorDiff(ref.color, got.color);
        if (colorError > result.maxColorError) result.maxColorError = colorError;
    }

    if (result.maxPositionError > tolerance.position) {
        result.valuesOk = false;
        if (result.reason.empty()) {
            char buffer[128];
            std::snprintf(buffer, sizeof(buffer),
                          "position error %.4f exceeds %.4f", result.maxPositionError,
                          tolerance.position);
            result.reason = buffer;
        }
    }
    if (result.maxColorError > tolerance.color) {
        result.valuesOk = false;
        if (result.reason.empty()) {
            char buffer[128];
            std::snprintf(buffer, sizeof(buffer), "colour error %.4f exceeds %.4f",
                          result.maxColorError, tolerance.color);
            result.reason = buffer;
        }
    }

    return result;
}

} // namespace renderer
} // namespace fleetapex
