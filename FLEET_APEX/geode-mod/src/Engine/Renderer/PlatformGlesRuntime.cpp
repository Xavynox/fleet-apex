/**
 * Platform GL runtime for the FLEET APEX diagnostic.
 *
 * On Android this resolves the system GLES/EGL libraries with dlopen +
 * dlsym/eglGetProcAddress and asks libEGL which context is current. That is the
 * ONLY way to touch the game's context: nothing here creates, replaces or
 * shares a context, and nothing here loads a second GL library beside the one
 * the game already has mapped.
 *
 * On every other target the runtime reports itself unavailable. A desktop
 * build therefore produces an honest "PLATFORM LAYER NOT AVAILABLE" report
 * instead of a fabricated one.
 *
 * The file is compiled on all targets so the host syntax gate covers it; the
 * Android-only body is behind `__ANDROID__`.
 */

#include "Engine/Renderer/GlesDiagnostics.h"

#include <cstring>
#include <string>

#if defined(__ANDROID__)
#include <dlfcn.h>
#endif

namespace fleetapex {
namespace renderer {
namespace {

#if defined(__ANDROID__)

/// EGL constants used through dlopen, so this file needs no EGL header.
constexpr int kEglDrawSurface = 0x3059;

using EglGetCurrentContextFn = void* (*)();
using EglGetCurrentSurfaceFn = void* (*)(int);
using EglGetCurrentDisplayFn = void* (*)();

void* g_glesLibrary = nullptr;
void* g_eglLibrary = nullptr;

/// Copy a resolved symbol address into a function pointer. memcpy keeps this
/// free of the implementation-defined function/object pointer cast.
template <typename Fn>
bool assignFn(Fn& target, void* symbol) {
    if (symbol == nullptr) return false;
    static_assert(sizeof(Fn) == sizeof(void*), "function pointer size assumed");
    std::memcpy(&target, &symbol, sizeof(Fn));
    return true;
}

class AndroidGlesRuntime final : public IGlesRuntime {
public:
    AndroidGlesRuntime() { load(); }

    bool loaded() const override { return m_loaded; }
    const std::string& loadStatus() const override { return m_status; }
    const GlesApi& api() const override { return m_api; }

    GlContextIdentity currentContext() const override {
        GlContextIdentity identity;
        if (!m_loaded) return identity;

        // Primary identity: the EGL handles of the context that is current on
        // THIS thread. A different context or surface is a different identity,
        // so the cached report cannot survive a context change.
        void* display = m_eglDisplay != nullptr ? m_eglDisplay() : nullptr;
        void* context = m_eglContext != nullptr ? m_eglContext() : nullptr;
        if (context != nullptr) {
            identity.eglDisplay = display;
            identity.eglContext = context;
            identity.eglSurface = m_eglSurface != nullptr
                                      ? m_eglSurface(kEglDrawSurface)
                                      : nullptr;
            identity.valid = true;
            return identity;
        }

        // Fallback for a loader that cannot reach libEGL: a context is current
        // when the driver answers a version query. The identity is then a
        // fingerprint of the driver strings, which is weaker than the EGL
        // handles and is labelled as such in the report.
        if (m_api.GetString != nullptr) {
            const GlChar* version = m_api.GetString(kGlVersion);
            const GlChar* renderer = m_api.GetString(kGlRenderer);
            if (version != nullptr && *version != '\0') {
                identity.eglDisplay = reinterpret_cast<void*>(0x1);
                identity.eglContext = reinterpret_cast<void*>(0x1);
                identity.eglSurface = const_cast<GlChar*>(renderer);
                identity.valid = true;
            }
        }
        return identity;
    }

    std::string platformLine() const override {
        if (!m_loaded) return "android - " + m_status;
        std::string line = "android arm64/aarch64 - libGLESv2 via dlopen";
        line += g_eglLibrary != nullptr ? ", libEGL resolved" : ", libEGL NOT resolved";
        // Name each EGL entry point the probe needs, so a failure report says
        // which one the loader could not find instead of only "no context".
        line += ", eglGetCurrentContext=";
        line += m_eglContext != nullptr ? "RESOLVED" : "MISSING";
        line += ", eglGetCurrentDisplay=";
        line += m_eglDisplay != nullptr ? "RESOLVED" : "MISSING";
        line += ", eglGetCurrentSurface=";
        line += m_eglSurface != nullptr ? "RESOLVED" : "MISSING";
        if (m_eglContext == nullptr) line += " (context identity may fall back to GL strings)";
        if (!m_notes.empty()) line += " (" + m_notes + ")";
        return line;
    }

private:
    void load() {
        if (g_glesLibrary == nullptr) {
            g_glesLibrary = dlopen("libGLESv2.so", RTLD_NOW | RTLD_LOCAL);
        }
        if (g_eglLibrary == nullptr) {
            g_eglLibrary = dlopen("libEGL.so", RTLD_NOW | RTLD_LOCAL);
        }
        if (g_glesLibrary == nullptr) {
            const char* reason = dlerror();
            m_status = std::string("LIBNOTFOUND: could not dlopen libGLESv2.so") +
                       (reason != nullptr ? std::string(" (") + reason + ")" : "");
            m_loaded = false;
            return;
        }

        if (g_eglLibrary != nullptr) {
            assignFn(m_eglContext, dlsym(g_eglLibrary, "eglGetCurrentContext"));
            assignFn(m_eglSurface, dlsym(g_eglLibrary, "eglGetCurrentSurface"));
            assignFn(m_eglDisplay, dlsym(g_eglLibrary, "eglGetCurrentDisplay"));
        }

        assignAll();
        const bool queryOk = m_api.GetString != nullptr && m_api.GetIntegerv != nullptr;
        m_loaded = queryOk;
        m_status = queryOk ? "LOADED"
                           : "ENTRY POINTS MISSING: glGetString or glGetIntegerv unresolved";
    }

    void* resolve(const char* name) {
        if (g_glesLibrary != nullptr) {
            void* symbol = dlsym(g_glesLibrary, name);
            if (symbol != nullptr) return symbol;
        }
        if (m_eglProcAddress != nullptr) {
            return m_eglProcAddress(name);
        }
        return nullptr;
    }

    void assignAll() {
        if (g_eglLibrary != nullptr) {
            using EglGetProcAddressFn = void* (*)(const char*);
            assignFn(m_eglProcAddress, dlsym(g_eglLibrary, "eglGetProcAddress"));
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

    bool m_loaded = false;
    std::string m_status = "NOT LOADED";
    std::string m_notes;
    GlesApi m_api;
    void* (*m_eglProcAddress)(const char*) = nullptr;
    EglGetCurrentContextFn m_eglContext = nullptr;
    EglGetCurrentSurfaceFn m_eglSurface = nullptr;
    EglGetCurrentDisplayFn m_eglDisplay = nullptr;
};

#else

/// Every non-Android target. It is a real class, not a null pointer, so the
/// runner always has something to ask and can report the exact reason.
class UnavailableGlesRuntime final : public IGlesRuntime {
public:
    bool loaded() const override { return false; }
    const std::string& loadStatus() const override { return m_status; }
    const GlesApi& api() const override { return m_api; }
    GlContextIdentity currentContext() const override { return GlContextIdentity(); }
    std::string platformLine() const override {
        return "non-android target - no runtime GL loader in this build";
    }

private:
    std::string m_status = "PLATFORM LAYER NOT AVAILABLE ON THIS TARGET";
    GlesApi m_api;
};

#endif

} // namespace

std::unique_ptr<IGlesRuntime> createPlatformGlesRuntime() {
#if defined(__ANDROID__)
    return std::unique_ptr<IGlesRuntime>(new AndroidGlesRuntime());
#else
    return std::unique_ptr<IGlesRuntime>(new UnavailableGlesRuntime());
#endif
}

} // namespace renderer
} // namespace fleetapex
