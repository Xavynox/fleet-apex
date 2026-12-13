/**
 * Implementation of the EGL context identification boundary.
 *
 * Compiled on every target: on Android the adapter passes the entry points it
 * resolved with dlopen/dlsym, and the host tests pass counters, so both run
 * this exact function.
 */

#include "Engine/Renderer/EglContextQuery.h"

namespace fleetapex {
namespace renderer {

const char* glContextQueryStateName(GlContextQueryState state) {
    switch (state) {
        case GlContextQueryState::Valid:
            return "EGL REPORTS A CURRENT CONTEXT ON THIS THREAD";
        case GlContextQueryState::NoContext:
            return "EGL REPORTS NO CURRENT CONTEXT ON THIS THREAD";
        case GlContextQueryState::Unsupported:
            return "UNSUPPORTED - eglGetCurrentContext NOT RESOLVED (NO GL FALLBACK USED)";
    }
    return "UNKNOWN";
}

GlContextQueryResult queryCurrentEglContext(const EglContextEntryPoints& egl) {
    GlContextQueryResult result;

    // No EGL query means no verified answer. A GL string would be an
    // assumption, not evidence, so there is no fallback path at all.
    if (egl.getCurrentContext == nullptr) {
        result.state = GlContextQueryState::Unsupported;
        return result;
    }

    // One thread-local EGL query and nothing else. This is the check the
    // bounded wait runs once per frame.
    void* context = egl.getCurrentContext();
    if (context == nullptr) {
        result.state = GlContextQueryState::NoContext;
        return result;
    }

    result.identity.eglContext = context;
    result.identity.eglDisplay =
        egl.getCurrentDisplay != nullptr ? egl.getCurrentDisplay() : nullptr;
    result.identity.eglSurface = egl.getCurrentSurface != nullptr
                                     ? egl.getCurrentSurface(kEglDrawSurfaceToken)
                                     : nullptr;
    result.identity.valid = true;
    result.state = GlContextQueryState::Valid;
    return result;
}

} // namespace renderer
} // namespace fleetapex
