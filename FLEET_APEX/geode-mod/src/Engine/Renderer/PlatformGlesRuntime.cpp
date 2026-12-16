/**
 * Platform GL runtime for the FLEET APEX diagnostic.
 *
 * On Android this resolves the system GLES/EGL libraries with dlopen +
 * dlsym/eglGetProcAddress and asks libEGL which context is current. That is the
 * ONLY way to touch the game's context: nothing here creates, replaces or
 * shares a context, and nothing here loads a second GL library beside the one
 * the game already has mapped.
 *
 * v0.7.10: context identification is EGL-only. When `eglGetCurrentContext`
 * answers "no context" or cannot be resolved, this adapter reports that exact
 * answer and never calls a GL function as a substitute. `EglContextQuery.h`
 * holds that logic, so the host tests run the same code.
 *
 * The library lookup is an injected table of three functions (open, symbol,
 * error). The Android build supplies dlopen/dlsym/dlerror through the default
 * factory; host tests supply fakes, so the missing-library and missing-symbol
 * branches run the same adapter code. Each instance owns its handles.
 *
 * On every other target the default factory reports itself unavailable. A
 * desktop build therefore produces an honest "PLATFORM LAYER NOT AVAILABLE"
 * report instead of a fabricated one.
 *
 * The file is compiled on all targets so the host syntax gate covers it; the
 * Android-only dlopen/dlsym body is behind `__ANDROID__`.
 */

#include "Engine/Renderer/EglContextQuery.h"
#include "Engine/Renderer/GlesDiagnostics.h"

#include <cstring>
#include <string>

#if defined(__ANDROID__)
#include <dlfcn.h>
#endif

namespace fleetapex {
namespace renderer {
namespace {

using EglGetCurrentContextFn = void* (*)();
using EglGetCurrentSurfaceFn = void* (*)(int);
using EglGetCurrentDisplayFn = void* (*)();
using EglGetProcAddressFn = void* (*)(const char*);

/// Copy a resolved symbol address into a function pointer. memcpy keeps this
/// free of the implementation-defined function/object pointer cast.
template <typename Fn>
bool assignFn(Fn& target, void* symbol) {
    if (symbol == nullptr) return false;
    static_assert(sizeof(Fn) == sizeof(void*), "function pointer size assumed");
    std::memcpy(&target, &symbol, sizeof(Fn));
    return true;
}

/// The loader adapter. The lookup table is injected: Android passes
/// dlopen/dlsym/dlerror/dlclose, host tests pass fakes. Every instance owns its
/// own handles, so two runtimes never share loader state, and every handle is
/// closed when the instance is destroyed or loading fails.
class LoadedGlesRuntime final : public IGlesRuntime {
public:
    explicit LoadedGlesRuntime(const GlesLibraryLookup& lookup)
        : m_lookup(lookup) {
        load();
    }

    ~LoadedGlesRuntime() override { releaseLibraries(); }

    bool loaded() const override { return m_loaded; }
    const std::string& loadStatus() const override { return m_status; }
    const GlesApi& api() const override { return m_api; }

    GlContextIdentity currentContext() const override {
        if (!m_loaded) return GlContextIdentity();

        // EGL handles of the context that is current on THIS thread. A
        // different context or surface is a different identity, so the cached
        // report cannot survive a context change. No GL call happens here, in
        // any branch: a GL string is not proof that a context exists.
        EglContextEntryPoints egl;
        egl.getCurrentContext = m_eglContext;
        egl.getCurrentSurface = m_eglSurface;
        egl.getCurrentDisplay = m_eglDisplay;
        return queryCurrentEglContext(egl).identity;
    }

    /// True when `eglGetCurrentContext` was resolved. A loader without it
    /// cannot identify the context, and the runner reports that at once.
    GlContextQueryState contextQueryState() const override {
        return m_eglContext != nullptr ? GlContextQueryState::Valid
                                       : GlContextQueryState::Unsupported;
    }

    std::string platformLine() const override {
        if (!m_loaded) return std::string(platformLabel()) + " - " + m_status;
        return buildGlesRuntimePlatformLine(
            platformLabel(), glesRuntimeArchitectureLabel(), m_eglLibrary != nullptr,
            m_eglContext != nullptr, m_eglDisplay != nullptr, m_eglSurface != nullptr,
            m_notes);
    }

private:
    static const char* platformLabel() {
#if defined(__ANDROID__)
        return "android";
#else
        return "host";
#endif
    }

    void releaseLibraries() {
        if (m_lookup.close != nullptr) {
            if (m_glesLibrary != nullptr) m_lookup.close(m_glesLibrary);
            if (m_eglLibrary != nullptr) m_lookup.close(m_eglLibrary);
        }
        m_glesLibrary = nullptr;
        m_eglLibrary = nullptr;
    }

    void* symbol(void* handle, const char* name) const {
        if (handle == nullptr || m_lookup.symbol == nullptr) return nullptr;
        return m_lookup.symbol(handle, name);
    }

    void load() {
        if (m_lookup.open == nullptr) {
            m_status = "LIBNOTFOUND: no library lookup provided";
            m_loaded = false;
            return;
        }

        m_glesLibrary = m_lookup.open("libGLESv2.so");
        m_eglLibrary = m_lookup.open("libEGL.so");
        if (m_glesLibrary == nullptr) {
            const char* reason = m_lookup.error != nullptr ? m_lookup.error() : nullptr;
            m_status = std::string("LIBNOTFOUND: could not dlopen libGLESv2.so") +
                       (reason != nullptr ? std::string(" (") + reason + ")" : "");
            m_loaded = false;
            releaseLibraries();
            return;
        }

        if (m_eglLibrary != nullptr) {
            assignFn(m_eglContext, symbol(m_eglLibrary, "eglGetCurrentContext"));
            assignFn(m_eglSurface, symbol(m_eglLibrary, "eglGetCurrentSurface"));
            assignFn(m_eglDisplay, symbol(m_eglLibrary, "eglGetCurrentDisplay"));
        }

        assignAll();
        const bool queryOk = m_api.GetString != nullptr && m_api.GetIntegerv != nullptr;
        m_loaded = queryOk;
        m_status = queryOk ? "LOADED"
                           : "ENTRY POINTS MISSING: glGetString or glGetIntegerv unresolved";
        if (!queryOk) releaseLibraries();
    }

    void* resolve(const char* name) const {
        if (m_glesLibrary != nullptr) {
            void* resolved = symbol(m_glesLibrary, name);
            if (resolved != nullptr) return resolved;
        }
        if (m_eglProcAddress != nullptr) {
            return m_eglProcAddress(name);
        }
        return nullptr;
    }

    void assignAll() {
        if (m_eglLibrary != nullptr) {
            assignFn(m_eglProcAddress, symbol(m_eglLibrary, "eglGetProcAddress"));
        }

        int missing = 0;
        auto take = [this, &missing](auto& target, const char* name) {
            if (!assignFn(target, resolve(name))) ++missing;
        };

        take(m_api.GetString, "glGetString");
        take(m_api.GetStringi, "glGetStringi");
        take(m_api.GetIntegerv, "glGetIntegerv");
        take(m_api.GetError, "glGetError");
        take(m_api.GetBufferSubData, "glGetBufferSubData");
        take(m_api.GetIntegeri_v, "glGetIntegeri_v");
        take(m_api.MapBufferRange, "glMapBufferRange");
        take(m_api.UnmapBuffer, "glUnmapBuffer");

        take(m_api.CreateShader, "glCreateShader");
        take(m_api.ShaderSource, "glShaderSource");
        take(m_api.CompileShader, "glCompileShader");
        take(m_api.GetShaderiv, "glGetShaderiv");
        take(m_api.GetShaderInfoLog, "glGetShaderInfoLog");
        take(m_api.DeleteShader, "glDeleteShader");

        take(m_api.CreateProgram, "glCreateProgram");
        take(m_api.AttachShader, "glAttachShader");
        take(m_api.LinkProgram, "glLinkProgram");
        take(m_api.GetProgramiv, "glGetProgramiv");
        take(m_api.GetProgramInfoLog, "glGetProgramInfoLog");
        take(m_api.UseProgram, "glUseProgram");
        take(m_api.DeleteProgram, "glDeleteProgram");
        take(m_api.GetUniformLocation, "glGetUniformLocation");
        take(m_api.Uniform1i, "glUniform1i");
        take(m_api.Uniform1f, "glUniform1f");
        take(m_api.Uniform4f, "glUniform4f");
        take(m_api.UniformMatrix4fv, "glUniformMatrix4fv");

        take(m_api.GenBuffers, "glGenBuffers");
        take(m_api.BindBuffer, "glBindBuffer");
        take(m_api.BufferData, "glBufferData");
        take(m_api.BufferSubData, "glBufferSubData");
        take(m_api.DeleteBuffers, "glDeleteBuffers");
        take(m_api.BindBufferBase, "glBindBufferBase");

        take(m_api.DispatchCompute, "glDispatchCompute");
        take(m_api.MemoryBarrier, "glMemoryBarrier");

        take(m_api.FenceSync, "glFenceSync");
        take(m_api.ClientWaitSync, "glClientWaitSync");
        take(m_api.DeleteSync, "glDeleteSync");

        take(m_api.GenVertexArrays, "glGenVertexArrays");
        take(m_api.BindVertexArray, "glBindVertexArray");
        take(m_api.DeleteVertexArrays, "glDeleteVertexArrays");
        take(m_api.EnableVertexAttribArray, "glEnableVertexAttribArray");
        take(m_api.VertexAttribPointer, "glVertexAttribPointer");
        take(m_api.DrawArraysInstanced, "glDrawArraysInstanced");

        take(m_api.ActiveTexture, "glActiveTexture");
        take(m_api.BindTexture, "glBindTexture");
        take(m_api.BlendFunc, "glBlendFunc");
        take(m_api.BlendEquation, "glBlendEquation");
        take(m_api.Enable, "glEnable");
        take(m_api.Disable, "glDisable");
        take(m_api.IsEnabled, "glIsEnabled");

        // Shadow pass + geometry capture helpers (Phase 4). A symbol the loader
        // cannot resolve stays null, and the shadow renderer refuses to start
        // instead of calling an address it does not have.
        take(m_api.DrawArrays, "glDrawArrays");
        take(m_api.DrawElements, "glDrawElements");
        take(m_api.GetFloatv, "glGetFloatv");
        take(m_api.GenFramebuffers, "glGenFramebuffers");
        take(m_api.BindFramebuffer, "glBindFramebuffer");
        take(m_api.FramebufferTexture2D, "glFramebufferTexture2D");
        take(m_api.CheckFramebufferStatus, "glCheckFramebufferStatus");
        take(m_api.DeleteFramebuffers, "glDeleteFramebuffers");
        take(m_api.GenTextures, "glGenTextures");
        take(m_api.DeleteTextures, "glDeleteTextures");
        take(m_api.TexImage2D, "glTexImage2D");
        take(m_api.TexParameteri, "glTexParameteri");
        take(m_api.Viewport, "glViewport");
        take(m_api.Scissor, "glScissor");
        take(m_api.BlendFuncSeparate, "glBlendFuncSeparate");
        take(m_api.BlendEquationSeparate, "glBlendEquationSeparate");
        take(m_api.ReadPixels, "glReadPixels");
        take(m_api.Clear, "glClear");
        take(m_api.ClearColor, "glClearColor");

        if (missing > 0) {
            m_notes = std::to_string(missing) + " optional entry point(s) unresolved";
        }
    }

    GlesLibraryLookup m_lookup;
    void* m_glesLibrary = nullptr;
    void* m_eglLibrary = nullptr;
    bool m_loaded = false;
    std::string m_status = "NOT LOADED";
    std::string m_notes;
    GlesApi m_api;
    EglGetProcAddressFn m_eglProcAddress = nullptr;
    EglGetCurrentContextFn m_eglContext = nullptr;
    EglGetCurrentSurfaceFn m_eglSurface = nullptr;
    EglGetCurrentDisplayFn m_eglDisplay = nullptr;
};

#if defined(__ANDROID__)

void* androidOpenLibrary(const char* name) {
    return dlopen(name, RTLD_NOW | RTLD_LOCAL);
}

void* androidResolveSymbol(void* handle, const char* name) {
    return dlsym(handle, name);
}

const char* androidLoaderError() {
    return dlerror();
}

void androidCloseLibrary(void* handle) {
    if (handle != nullptr) dlclose(handle);
}

GlesLibraryLookup androidLibraryLookup() {
    GlesLibraryLookup lookup;
    lookup.open = androidOpenLibrary;
    lookup.symbol = androidResolveSymbol;
    lookup.error = androidLoaderError;
    lookup.close = androidCloseLibrary;
    return lookup;
}

#else

/// Every non-Android target. It is a real class, not a null pointer, so the
/// runner always has something to ask and can report the exact reason.
class UnavailableGlesRuntime final : public IGlesRuntime {
public:
    bool loaded() const override { return false; }
    const std::string& loadStatus() const override { return m_status; }
    const GlesApi& api() const override { return m_api; }
    GlContextIdentity currentContext() const override { return GlContextIdentity(); }
    GlContextQueryState contextQueryState() const override {
        return GlContextQueryState::Unsupported;
    }
    std::string platformLine() const override {
        return "non-android target - no runtime GL loader in this build";
    }

private:
    std::string m_status = "PLATFORM LAYER NOT AVAILABLE ON THIS TARGET";
    GlesApi m_api;
};

#endif

} // namespace

const char* glesRuntimeArchitectureLabel() {
#if defined(__aarch64__) || defined(_M_ARM64)
    return "arm64/aarch64";
#elif defined(__arm__) || defined(_M_ARM)
    return "arm32/armeabi-v7a";
#elif defined(__x86_64__) || defined(_M_X64)
    return "x86_64";
#elif defined(__i386__) || defined(_M_IX86)
    return "x86";
#else
    return "unknown-arch";
#endif
}

std::string buildGlesRuntimePlatformLine(const char* platform, const char* arch,
                                         bool eglLibraryResolved, bool eglContextResolved,
                                         bool eglDisplayResolved, bool eglSurfaceResolved,
                                         const std::string& notes) {
    std::string line = std::string(platform != nullptr ? platform : "unknown") + " " +
                       std::string(arch != nullptr ? arch : "unknown-arch") +
                       " - libGLESv2 via dlopen";
    line += eglLibraryResolved ? ", libEGL resolved" : ", libEGL NOT resolved";
    // Name each EGL entry point the probe needs, so a failure report says which
    // one the loader could not find instead of only "no context".
    line += ", eglGetCurrentContext=";
    line += eglContextResolved ? "RESOLVED" : "MISSING";
    line += ", eglGetCurrentDisplay=";
    line += eglDisplayResolved ? "RESOLVED" : "MISSING";
    line += ", eglGetCurrentSurface=";
    line += eglSurfaceResolved ? "RESOLVED" : "MISSING";
    if (!eglContextResolved) {
        line += " (context identity UNSUPPORTED: no GL query is used as a substitute)";
    }
    if (!notes.empty()) line += " (" + notes + ")";
    return line;
}

std::unique_ptr<IGlesRuntime> createPlatformGlesRuntime(const GlesLibraryLookup& lookup) {
    return std::unique_ptr<IGlesRuntime>(new LoadedGlesRuntime(lookup));
}

std::unique_ptr<IGlesRuntime> createPlatformGlesRuntime() {
#if defined(__ANDROID__)
    return createPlatformGlesRuntime(androidLibraryLookup());
#else
    return std::unique_ptr<IGlesRuntime>(new UnavailableGlesRuntime());
#endif
}

} // namespace renderer
} // namespace fleetapex
