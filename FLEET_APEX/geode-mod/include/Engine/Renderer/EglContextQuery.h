/**
 * FLEET APEX v0.7.10 - EGL context identification boundary
 *
 * The diagnostic runner needs to know whether the calling thread has a GL
 * context current. On Android the ONLY authoritative answer comes from
 * libEGL: `eglGetCurrentContext()` is thread-local and returns EGL_NO_CONTEXT
 * when this thread has none.
 *
 * This file exists because context identification must never issue a GL call.
 * A `glGetString(GL_VERSION)` answer is NOT proof of a current context: with no
 * context current the call returns null at best and touches a NULL dispatch
 * table at worst. So the boundary takes EGL entry points only, and an EGL
 * answer of "no context" or "query not available" is reported as exactly that.
 *
 * The entry points are injected, so the Android adapter and the host tests run
 * the SAME logic instead of a stand-in that could drift from it.
 */

#ifndef FLEET_APEX_EGL_CONTEXT_QUERY_H
#define FLEET_APEX_EGL_CONTEXT_QUERY_H

#include "Engine/Renderer/GlesDiagnostics.h"

namespace fleetapex {
namespace renderer {

/// The EGL entry points the identity needs. There is deliberately no GL entry
/// point here: a GL query must not be part of context identification.
struct EglContextEntryPoints {
    void* (*getCurrentContext)() = nullptr;
    void* (*getCurrentSurface)(int) = nullptr;
    void* (*getCurrentDisplay)() = nullptr;
};

/// EGL_DRAW. Passed to `eglGetCurrentSurface`, so this file needs no EGL header.
constexpr int kEglDrawSurfaceToken = 0x3059;

/// The answer to "which context is current on this thread?".
struct GlContextQueryResult {
    /// The current context handles. `identity.valid` is true only for
    /// `GlContextQueryState::Valid`.
    GlContextIdentity identity;
    GlContextQueryState state = GlContextQueryState::Unsupported;
};

/// Ask libEGL for the context that is current on the calling thread.
///
/// - `getCurrentContext` missing: `Unsupported`. No GL call is made.
/// - `getCurrentContext` returns EGL_NO_CONTEXT: `NoContext`. No GL call is
///   made, and no GL string is treated as a substitute.
/// - a context is returned: `Valid`, with the display and draw surface handles
///   when the loader can supply them.
GlContextQueryResult queryCurrentEglContext(const EglContextEntryPoints& egl);

} // namespace renderer
} // namespace fleetapex

#endif // FLEET_APEX_EGL_CONTEXT_QUERY_H
