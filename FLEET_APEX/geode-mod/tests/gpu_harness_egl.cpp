/**
 * FLEET APEX v0.7.8.1 - real GLES graphics harness (host only)
 *
 * ---------------------------------------------------------------------------
 * WHAT THIS IS
 * ---------------------------------------------------------------------------
 * An independent executable that creates a REAL OpenGL ES context through EGL
 * and then runs the project's own renderer code against a real driver:
 *
 *   1. a real context, real driver strings and real limits;
 *   2. the project's capability rules applied to those real values;
 *   3. the project's own runtime diagnostic (`runGlesContextDiagnostics`), which
 *      compiles the renderer's three actual compute/draw programs and runs one
 *      bounded dispatch;
 *   4. the shadow renderer's real shaders, framebuffer, draw and self test;
 *   5. GL state isolation, checked by snapshotting the whole state around a
 *      deliberately unusual incoming state;
 *   6. pixel parity between the GPU result and a CPU reference, using a
 *      controlled readback that is ALLOWED here and never in gameplay;
 *   7. context recreation, so a stale name or program cannot survive;
 *   8. the compute backend's real shader compilation and smoke dispatch.
 *
 * ---------------------------------------------------------------------------
 * WHAT THIS IS NOT
 * ---------------------------------------------------------------------------
 * It is NOT device verification. The driver here is a software rasteriser
 * (Mesa llvmpipe) or whatever else the host offers. A pass proves that the
 * shaders are valid GLSL ES, that the API usage is legal, that the state
 * machine is restored and that the pixels match the CPU reference on THIS
 * driver. It says nothing about a Mali-G52, an Adreno or the reference phone.
 *
 * Exit code 0 means every check passed on the host driver. Any failure is
 * printed with the exact check name.
 */

#include "Engine/Renderer/CocosBatchAdapter.hpp"
#include "Engine/Renderer/GlesApi.h"
#include "Engine/Renderer/GlesComputeBackend.h"
#include "Engine/Renderer/GlesDiagnostics.h"
#include "Engine/Renderer/GpuCapabilityProbe.h"
#include "Engine/Renderer/ShadowRenderer.hpp"

#include <EGL/egl.h>
#include <EGL/eglext.h>
#include <GLES3/gl31.h>

#include <cmath>
#include <cstdio>
#include <cstring>
#include <dlfcn.h>
#include <string>
#include <vector>

namespace {

int g_checks = 0;
int g_failures = 0;

void check(bool passed, const std::string& what, const std::string& detail = std::string()) {
    ++g_checks;
    if (passed) {
        std::printf("PASS %s\n", what.c_str());
    } else {
        ++g_failures;
        std::printf("FAIL %s%s%s\n", what.c_str(), detail.empty() ? "" : " - ",
                    detail.c_str());
    }
}

/// Everything that identifies one EGL context.
struct Context {
    EGLDisplay display = EGL_NO_DISPLAY;
    EGLConfig config = nullptr;
    EGLContext context = EGL_NO_CONTEXT;
    bool ok = false;
    std::string error;

    bool create(std::string* why) {
        PFNEGLGETPLATFORMDISPLAYEXTPROC getPlatformDisplay =
            reinterpret_cast<PFNEGLGETPLATFORMDISPLAYEXTPROC>(
                eglGetProcAddress("eglGetPlatformDisplayEXT"));
        if (getPlatformDisplay != nullptr) {
            display = getPlatformDisplay(EGL_PLATFORM_SURFACELESS_MESA, EGL_DEFAULT_DISPLAY,
                                         nullptr);
        }
        if (display == EGL_NO_DISPLAY) display = eglGetDisplay(EGL_DEFAULT_DISPLAY);
        if (display == EGL_NO_DISPLAY) {
            if (why) *why = "eglGetDisplay returned EGL_NO_DISPLAY";
            return false;
        }
        EGLint major = 0;
        EGLint minor = 0;
        if (!eglInitialize(display, &major, &minor)) {
            if (why) *why = "eglInitialize failed";
            return false;
        }
        const EGLint configAttributes[] = {
            EGL_SURFACE_TYPE, EGL_PBUFFER_BIT,
            EGL_RENDERABLE_TYPE, EGL_OPENGL_ES3_BIT,
            EGL_RED_SIZE, 8, EGL_GREEN_SIZE, 8, EGL_BLUE_SIZE, 8, EGL_ALPHA_SIZE, 8,
            EGL_NONE};
        EGLint configCount = 0;
        if (!eglChooseConfig(display, configAttributes, &config, 1, &configCount) ||
            configCount < 1) {
            if (why) *why = "no GLES3 config";
            return false;
        }
        if (!eglBindAPI(EGL_OPENGL_ES_API)) {
            if (why) *why = "eglBindAPI failed";
            return false;
        }
        const EGLint contextAttributes[] = {EGL_CONTEXT_MAJOR_VERSION, 3,
                                            EGL_CONTEXT_MINOR_VERSION, 2, EGL_NONE};
        context = eglCreateContext(display, config, EGL_NO_CONTEXT, contextAttributes);
        if (context == EGL_NO_CONTEXT) {
            if (why) *why = "eglCreateContext failed";
            return false;
        }
        if (!makeCurrent()) {
            if (why) *why = "eglMakeCurrent failed";
            return false;
        }
        ok = true;
        return true;
    }

    bool makeCurrent() {
        return eglMakeCurrent(display, EGL_NO_SURFACE, EGL_NO_SURFACE, context) == EGL_TRUE;
    }

    void destroy() {
        if (display == EGL_NO_DISPLAY) return;
        eglMakeCurrent(display, EGL_NO_SURFACE, EGL_NO_SURFACE, EGL_NO_CONTEXT);
        if (context != EGL_NO_CONTEXT) eglDestroyContext(display, context);
        eglTerminate(display);
        display = EGL_NO_DISPLAY;
        context = EGL_NO_CONTEXT;
        ok = false;
    }
};

void* g_gles = nullptr;

/// Resolve one GLES entry point. The library first, then eglGetProcAddress: the
/// same order the Android layer uses.
template <typename Fn>
void fill(Fn& target, const char* name) {
    void* symbol = g_gles != nullptr ? dlsym(g_gles, name) : nullptr;
    if (symbol == nullptr) symbol = reinterpret_cast<void*>(eglGetProcAddress(name));
    if (symbol == nullptr) {
        target = nullptr;
        return;
    }
    std::memcpy(&target, &symbol, sizeof(Fn));
}

fleetapex::renderer::GlesApi buildApi() {
    using fleetapex::renderer::GlesApi;
    GlesApi api;
    fill(api.GetString, "glGetString");
    fill(api.GetStringi, "glGetStringi");
    fill(api.GetIntegerv, "glGetIntegerv");
    fill(api.GetError, "glGetError");
    fill(api.GetBufferSubData, "glGetBufferSubData");
    fill(api.GetIntegeri_v, "glGetIntegeri_v");
    fill(api.MapBufferRange, "glMapBufferRange");
    fill(api.UnmapBuffer, "glUnmapBuffer");
    fill(api.CreateShader, "glCreateShader");
    fill(api.ShaderSource, "glShaderSource");
    fill(api.CompileShader, "glCompileShader");
    fill(api.GetShaderiv, "glGetShaderiv");
    fill(api.GetShaderInfoLog, "glGetShaderInfoLog");
    fill(api.DeleteShader, "glDeleteShader");
    fill(api.CreateProgram, "glCreateProgram");
    fill(api.AttachShader, "glAttachShader");
    fill(api.LinkProgram, "glLinkProgram");
    fill(api.GetProgramiv, "glGetProgramiv");
    fill(api.GetProgramInfoLog, "glGetProgramInfoLog");
    fill(api.UseProgram, "glUseProgram");
    fill(api.DeleteProgram, "glDeleteProgram");
    fill(api.GetUniformLocation, "glGetUniformLocation");
    fill(api.Uniform1i, "glUniform1i");
    fill(api.Uniform1f, "glUniform1f");
    fill(api.Uniform4f, "glUniform4f");
    fill(api.UniformMatrix4fv, "glUniformMatrix4fv");
    fill(api.GenBuffers, "glGenBuffers");
    fill(api.BindBuffer, "glBindBuffer");
    fill(api.BufferData, "glBufferData");
    fill(api.BufferSubData, "glBufferSubData");
    fill(api.DeleteBuffers, "glDeleteBuffers");
    fill(api.BindBufferBase, "glBindBufferBase");
    fill(api.DispatchCompute, "glDispatchCompute");
    fill(api.MemoryBarrier, "glMemoryBarrier");
    fill(api.FenceSync, "glFenceSync");
    fill(api.ClientWaitSync, "glClientWaitSync");
    fill(api.DeleteSync, "glDeleteSync");
    fill(api.GenVertexArrays, "glGenVertexArrays");
    fill(api.BindVertexArray, "glBindVertexArray");
    fill(api.DeleteVertexArrays, "glDeleteVertexArrays");
    fill(api.EnableVertexAttribArray, "glEnableVertexAttribArray");
    fill(api.DisableVertexAttribArray, "glDisableVertexAttribArray");
    fill(api.VertexAttribPointer, "glVertexAttribPointer");
    fill(api.VertexAttribDivisor, "glVertexAttribDivisor");
    fill(api.DrawArraysInstanced, "glDrawArraysInstanced");
    fill(api.DrawArrays, "glDrawArrays");
    fill(api.DrawElements, "glDrawElements");
    fill(api.GetFloatv, "glGetFloatv");
    fill(api.GenFramebuffers, "glGenFramebuffers");
    fill(api.BindFramebuffer, "glBindFramebuffer");
    fill(api.FramebufferTexture2D, "glFramebufferTexture2D");
    fill(api.CheckFramebufferStatus, "glCheckFramebufferStatus");
    fill(api.DeleteFramebuffers, "glDeleteFramebuffers");
    fill(api.GenTextures, "glGenTextures");
    fill(api.DeleteTextures, "glDeleteTextures");
    fill(api.TexImage2D, "glTexImage2D");
    fill(api.TexParameteri, "glTexParameteri");
    fill(api.Viewport, "glViewport");
    fill(api.Scissor, "glScissor");
    fill(api.BlendFuncSeparate, "glBlendFuncSeparate");
    fill(api.BlendEquationSeparate, "glBlendEquationSeparate");
    fill(api.ReadPixels, "glReadPixels");
    fill(api.Clear, "glClear");
    fill(api.ClearColor, "glClearColor");
    fill(api.ActiveTexture, "glActiveTexture");
    fill(api.BindTexture, "glBindTexture");
    fill(api.BlendFunc, "glBlendFunc");
    fill(api.BlendEquation, "glBlendEquation");
    fill(api.Enable, "glEnable");
    fill(api.Disable, "glDisable");
    fill(api.IsEnabled, "glIsEnabled");
    return api;
}

std::string glesString(GLuint name) {
    const GLubyte* value = glGetString(name);
    return value != nullptr ? std::string(reinterpret_cast<const char*>(value)) : std::string();
}

/// A complete snapshot of every piece of state the shadow pass may touch.
struct GlStateSnapshot {
    GLint framebuffer = 0;
    GLint viewport[4] = {0, 0, 0, 0};
    GLint scissorBox[4] = {0, 0, 0, 0};
    GLint program = 0;
    GLint activeTexture = 0;
    GLint bindingOnActiveUnit = 0;
    GLint bindingUnit0 = 0;
    GLint arrayBuffer = 0;
    GLint vertexArray = 0;
    GLint blendSrcRgb = 0;
    GLint blendDstRgb = 0;
    GLint blendSrcAlpha = 0;
    GLint blendDstAlpha = 0;
    GLint blendEquationRgb = 0;
    GLint blendEquationAlpha = 0;
    GLboolean blend = 0;
    GLboolean depthTest = 0;
    GLboolean cullFace = 0;
    GLboolean scissorTest = 0;
};

GlStateSnapshot snapshotState() {
    GlStateSnapshot state;
    glGetIntegerv(GL_FRAMEBUFFER_BINDING, &state.framebuffer);
    glGetIntegerv(GL_VIEWPORT, state.viewport);
    glGetIntegerv(GL_SCISSOR_BOX, state.scissorBox);
    glGetIntegerv(GL_CURRENT_PROGRAM, &state.program);
    glGetIntegerv(GL_ACTIVE_TEXTURE, &state.activeTexture);
    glGetIntegerv(GL_TEXTURE_BINDING_2D, &state.bindingOnActiveUnit);
    glActiveTexture(GL_TEXTURE0);
    glGetIntegerv(GL_TEXTURE_BINDING_2D, &state.bindingUnit0);
    glActiveTexture(static_cast<GLenum>(state.activeTexture));
    glGetIntegerv(GL_ARRAY_BUFFER_BINDING, &state.arrayBuffer);
    glGetIntegerv(GL_VERTEX_ARRAY_BINDING, &state.vertexArray);
    glGetIntegerv(GL_BLEND_SRC_RGB, &state.blendSrcRgb);
    glGetIntegerv(GL_BLEND_DST_RGB, &state.blendDstRgb);
    glGetIntegerv(GL_BLEND_SRC_ALPHA, &state.blendSrcAlpha);
    glGetIntegerv(GL_BLEND_DST_ALPHA, &state.blendDstAlpha);
    glGetIntegerv(GL_BLEND_EQUATION_RGB, &state.blendEquationRgb);
    glGetIntegerv(GL_BLEND_EQUATION_ALPHA, &state.blendEquationAlpha);
    state.blend = glIsEnabled(GL_BLEND);
    state.depthTest = glIsEnabled(GL_DEPTH_TEST);
    state.cullFace = glIsEnabled(GL_CULL_FACE);
    state.scissorTest = glIsEnabled(GL_SCISSOR_TEST);
    return state;
}

/// Field-by-field comparison, so a failure names the field that changed.
void compareState(const GlStateSnapshot& before, const GlStateSnapshot& after,
                  const std::string& label) {
    check(before.framebuffer == after.framebuffer, label + ": framebuffer restored");
    check(before.viewport[0] == after.viewport[0] && before.viewport[1] == after.viewport[1] &&
              before.viewport[2] == after.viewport[2] && before.viewport[3] == after.viewport[3],
          label + ": viewport restored");
    check(before.scissorBox[0] == after.scissorBox[0] &&
              before.scissorBox[1] == after.scissorBox[1] &&
              before.scissorBox[2] == after.scissorBox[2] &&
              before.scissorBox[3] == after.scissorBox[3],
          label + ": scissor box restored");
    check(before.program == after.program, label + ": program restored");
    check(before.activeTexture == after.activeTexture, label + ": active texture unit restored");
    check(before.bindingOnActiveUnit == after.bindingOnActiveUnit,
          label + ": active-unit texture binding restored");
    check(before.bindingUnit0 == after.bindingUnit0, label + ": unit-0 texture binding restored");
    check(before.arrayBuffer == after.arrayBuffer, label + ": array buffer restored");
    check(before.vertexArray == after.vertexArray, label + ": vertex array restored");
    check(before.blendSrcRgb == after.blendSrcRgb && before.blendDstRgb == after.blendDstRgb &&
              before.blendSrcAlpha == after.blendSrcAlpha &&
              before.blendDstAlpha == after.blendDstAlpha,
          label + ": blend function restored");
    check(before.blendEquationRgb == after.blendEquationRgb &&
              before.blendEquationAlpha == after.blendEquationAlpha,
          label + ": blend equation restored");
    check(before.blend == after.blend, label + ": blend enable restored");
    check(before.depthTest == after.depthTest, label + ": depth test restored");
    check(before.cullFace == after.cullFace, label + ": cull face restored");
    check(before.scissorTest == after.scissorTest, label + ": scissor test restored");
}

/// The vertex-fed state the compute draw touches: the array buffer binding,
/// the vertex array binding, and the four attribute slots it writes through.
struct VertexStateSnapshot {
    GLint arrayBuffer = 0;
    GLint vertexArray = 0;
    struct Attrib {
        GLint enabled = 0;
        GLint divisor = 0;
        GLint buffer = 0;
        GLint size = 0;
        GLint stride = 0;
        GLint type = 0;
        void* pointer = nullptr;
    } attribs[4];
};

VertexStateSnapshot snapshotVertexState() {
    VertexStateSnapshot state;
    glGetIntegerv(GL_ARRAY_BUFFER_BINDING, &state.arrayBuffer);
    glGetIntegerv(GL_VERTEX_ARRAY_BINDING, &state.vertexArray);
    for (GLuint i = 0; i < 4; ++i) {
        VertexStateSnapshot::Attrib& a = state.attribs[i];
        glGetVertexAttribiv(i, GL_VERTEX_ATTRIB_ARRAY_ENABLED, &a.enabled);
        glGetVertexAttribiv(i, GL_VERTEX_ATTRIB_ARRAY_DIVISOR, &a.divisor);
        glGetVertexAttribiv(i, GL_VERTEX_ATTRIB_ARRAY_BUFFER_BINDING, &a.buffer);
        glGetVertexAttribiv(i, GL_VERTEX_ATTRIB_ARRAY_SIZE, &a.size);
        glGetVertexAttribiv(i, GL_VERTEX_ATTRIB_ARRAY_STRIDE, &a.stride);
        glGetVertexAttribiv(i, GL_VERTEX_ATTRIB_ARRAY_TYPE, &a.type);
        glGetVertexAttribPointerv(i, GL_VERTEX_ATTRIB_ARRAY_POINTER, &a.pointer);
    }
    return state;
}

/// Field-by-field, so a leak names the attribute and the field that moved.
void compareVertexState(const VertexStateSnapshot& before, const VertexStateSnapshot& after,
                        const std::string& label) {
    check(before.arrayBuffer == after.arrayBuffer, label + ": array buffer binding unchanged");
    check(before.vertexArray == after.vertexArray, label + ": vertex array binding unchanged");
    for (GLuint i = 0; i < 4; ++i) {
        const std::string name = label + ": attribute " + std::to_string(i);
        const VertexStateSnapshot::Attrib& b = before.attribs[i];
        const VertexStateSnapshot::Attrib& a = after.attribs[i];
        check(b.enabled == a.enabled, name + " enable unchanged");
        check(b.divisor == a.divisor, name + " divisor unchanged");
        check(b.buffer == a.buffer, name + " buffer binding unchanged");
        check(b.pointer == a.pointer && b.size == a.size && b.stride == a.stride &&
                  b.type == a.type,
              name + " pointer unchanged");
    }
}

/// Read the whole shadow target back. Offline only: this never runs in a frame.
std::vector<unsigned char> readTarget(const fleetapex::renderer::GlesApi& api,
                                      GLuint framebuffer, int width, int height) {
    std::vector<unsigned char> pixels(static_cast<size_t>(width) * height * 4, 0);
    api.BindFramebuffer(fleetapex::renderer::kGlFramebuffer, framebuffer);
    api.ReadPixels(0, 0, width, height, fleetapex::renderer::kGlRgba,
                   fleetapex::renderer::kGlUnsignedByte, pixels.data());
    api.BindFramebuffer(fleetapex::renderer::kGlFramebuffer, 0);
    return pixels;
}

const unsigned char* pixelAt(const std::vector<unsigned char>& pixels, int width, int x, int y) {
    const size_t index = (static_cast<size_t>(y) * static_cast<size_t>(width) +
                          static_cast<size_t>(x)) * 4;
    return pixels.data() + index;
}

/// Drain and REPORT pending GL errors, so a failure names the step that raised
/// it instead of the step that happened to check next.
int drainErrors(const std::string& where) {
    int count = 0;
    GLenum error = GL_NO_ERROR;
    while ((error = glGetError()) != GL_NO_ERROR) {
        ++count;
        std::printf("GL ERROR 0x%04X after %s\n", error, where.c_str());
    }
    return count;
}

bool closeTo(int actual, int expected, int tolerance = 2) {
    return std::abs(actual - expected) <= tolerance;
}

/// A 1x1 texture with one known colour, created through the project's own API.
GLuint makeSolidTexture(const fleetapex::renderer::GlesApi& api, unsigned char r,
                        unsigned char g, unsigned char b, unsigned char a) {
    GLuint texture = 0;
    const unsigned char texel[4] = {r, g, b, a};
    api.GenTextures(1, &texture);
    api.ActiveTexture(fleetapex::renderer::kGlTexture0);
    api.BindTexture(fleetapex::renderer::kGlTexture2D, texture);
    api.TexParameteri(fleetapex::renderer::kGlTexture2D,
                      fleetapex::renderer::kGlTextureMinFilter,
                      static_cast<int>(fleetapex::renderer::kGlNearest));
    api.TexParameteri(fleetapex::renderer::kGlTexture2D,
                      fleetapex::renderer::kGlTextureMagFilter,
                      static_cast<int>(fleetapex::renderer::kGlNearest));
    api.TexParameteri(fleetapex::renderer::kGlTexture2D, fleetapex::renderer::kGlTextureWrapS,
                      static_cast<int>(fleetapex::renderer::kGlClampToEdge));
    api.TexParameteri(fleetapex::renderer::kGlTexture2D, fleetapex::renderer::kGlTextureWrapT,
                      static_cast<int>(fleetapex::renderer::kGlClampToEdge));
    api.TexImage2D(fleetapex::renderer::kGlTexture2D, 0,
                   static_cast<int>(fleetapex::renderer::kGlRgba), 1, 1, 0,
                   fleetapex::renderer::kGlRgba, fleetapex::renderer::kGlUnsignedByte, texel);
    api.BindTexture(fleetapex::renderer::kGlTexture2D, 0);
    return texture;
}

using namespace fleetapex::renderer;

/// Clear the shadow target, so each pixel check starts from a known state. The
/// production pass deliberately does not clear: it continues the frame it was
/// given. A test must, or it reads the previous case's pixels.
void clearTarget(const GlesApi& api, const ShadowRenderer& shadow) {
    api.BindFramebuffer(kGlFramebuffer, shadow.targetFramebuffer());
    api.Viewport(0, 0, shadow.targetWidth(), shadow.targetHeight());
    api.ClearColor(0.f, 0.f, 0.f, 0.f);
    api.Clear(kGlColorBufferBit);
    api.BindFramebuffer(kGlFramebuffer, 0);
}

/// One quad covering `left..right` x `bottom..top` in NDC, with full UVs.
CocosQuad makeQuad(float left, float bottom, float right, float top, unsigned char alpha) {
    CocosQuad quad;
    quad.tl = CocosVertex{left, top, 0.f, 255, 255, 255, alpha, 0.f, 0.f};
    quad.bl = CocosVertex{left, bottom, 0.f, 255, 255, 255, alpha, 0.f, 1.f};
    quad.tr = CocosVertex{right, top, 0.f, 255, 255, 255, alpha, 1.f, 0.f};
    quad.br = CocosVertex{right, bottom, 0.f, 255, 255, 255, alpha, 1.f, 1.f};
    return quad;
}

/// Build a snapshot the way the adapter would, with an identity model-view and
/// projection so the vertex positions are already NDC.
CocosBatchSnapshot makeSnapshot(const CocosQuad* quads, size_t count, GLuint texture,
                               unsigned int srcFactor, unsigned int dstFactor) {
    CocosBatchSnapshot snapshot;
    snapshot.header.activeQuads = static_cast<uint32_t>(count);
    snapshot.header.atlasCapacity = static_cast<uint32_t>(count);
    snapshot.header.material.textureName = texture;
    snapshot.header.material.textureWidth = 1;
    snapshot.header.material.textureHeight = 1;
    snapshot.header.material.blend = CocosBlendState{srcFactor, dstFactor,
                                                     static_cast<uint32_t>(kGlFuncAdd)};
    snapshot.quads.assign(quads, quads + count);
    snapshot.valid = true;
    snapshot.boundsFinite = true;
    snapshot.snapshotId = 1;
    return snapshot;
}

} // namespace

int main() {
    std::printf("=== FLEET APEX v0.7.8.1 GLES graphics harness ===\n");

    g_gles = dlopen("libGLESv2.so.2", RTLD_NOW | RTLD_LOCAL);
    if (g_gles == nullptr) g_gles = dlopen("libGLESv2.so", RTLD_NOW | RTLD_LOCAL);
    check(g_gles != nullptr, "libGLESv2 loaded", g_gles == nullptr ? "dlopen failed" : "");

    Context context;
    std::string why;
    if (!context.create(&why)) {
        std::printf("FAIL no GLES context: %s\n", why.c_str());
        std::printf("checks: 1 failures: 1\n");
        return 2;
    }

    const std::string version = glesString(GL_VERSION);
    const std::string renderer = glesString(GL_RENDERER);
    const std::string vendor = glesString(GL_VENDOR);
    const std::string shadingLanguage = glesString(GL_SHADING_LANGUAGE_VERSION);
    std::printf("driver: version='%s' renderer='%s' vendor='%s' glsl='%s'\n", version.c_str(),
                renderer.c_str(), vendor.c_str(), shadingLanguage.c_str());

    // The extension string must be read through glGetStringi on ES 3.x: the
    // monolithic GL_EXTENSIONS query is not valid there.
    std::string extensions;
    GLint extensionCount = 0;
    glGetIntegerv(GL_NUM_EXTENSIONS, &extensionCount);
    for (GLint i = 0; i < extensionCount; ++i) {
        const GLubyte* name = glGetStringi(GL_EXTENSIONS, static_cast<GLuint>(i));
        if (name == nullptr) continue;
        if (!extensions.empty()) extensions.push_back(' ');
        extensions += reinterpret_cast<const char*>(name);
    }

    const GlesApi api = buildApi();
    check(api.completeForShadow(), "shadow entry points resolved");
    check(api.completeForCompute(), "compute entry points resolved");
    check(api.completeForVertexAttributeDraw(), "instanced-attribute draw entry points resolved");

    // ---- 1. Real capability record -----------------------------------------
    GlesContextStrings strings;
    strings.vendor = vendor;
    strings.renderer = renderer;
    strings.version = version;
    strings.shadingLanguage = shadingLanguage;
    strings.extensions = extensions;

    GlesComputeLimits limits;
    // Indexed queries: GL_MAX_COMPUTE_WORK_GROUP_COUNT and _SIZE are indexed
    // enums, and asking for them with the plain query is GL_INVALID_ENUM.
    for (GLuint i = 0; i < 3; ++i) {
        glGetIntegeri_v(GL_MAX_COMPUTE_WORK_GROUP_COUNT, i, &limits.maxWorkGroupCount[i]);
        glGetIntegeri_v(GL_MAX_COMPUTE_WORK_GROUP_SIZE, i, &limits.maxWorkGroupSize[i]);
    }
    glGetIntegerv(GL_MAX_COMPUTE_WORK_GROUP_INVOCATIONS, &limits.maxWorkGroupInvocations);
    glGetIntegerv(GL_MAX_SHADER_STORAGE_BUFFER_BINDINGS, &limits.maxShaderStorageBufferBindings);
    glGetIntegerv(GL_MAX_SHADER_STORAGE_BLOCK_SIZE, &limits.maxShaderStorageBlockSize);
    glGetIntegerv(GL_MAX_COMPUTE_SHADER_STORAGE_BLOCKS, &limits.maxComputeShaderStorageBlocks);
    glGetIntegerv(GL_MAX_COMBINED_SHADER_STORAGE_BLOCKS, &limits.maxCombinedShaderStorageBlocks);
    glGetIntegerv(GL_MAX_VERTEX_SHADER_STORAGE_BLOCKS, &limits.maxVertexShaderStorageBlocks);
    glGetIntegerv(GL_MAX_FRAGMENT_SHADER_STORAGE_BLOCKS, &limits.maxFragmentShaderStorageBlocks);

    GlesFunctionPresence presence;
    presence.dispatchCompute = api.DispatchCompute != nullptr;
    presence.shaderStorageBuffers = api.BindBufferBase != nullptr && api.BufferSubData != nullptr;
    presence.memoryBarrier = api.MemoryBarrier != nullptr;
    presence.fenceSync = api.FenceSync != nullptr && api.ClientWaitSync != nullptr;
    presence.instancedDraw = api.DrawArraysInstanced != nullptr;
    presence.instancedAttributes = api.VertexAttribDivisor != nullptr &&
                                   api.VertexAttribPointer != nullptr &&
                                   api.EnableVertexAttribArray != nullptr;
    presence.vertexArrayObjects = api.GenVertexArrays != nullptr;

    const GpuCapability capability = GpuCapabilityProbe::analyse(strings, presence, limits);
    std::printf(
        "capability: computeUsable=%d tier=%d drawStrategy=%d vertexSSBO=%d blocked='%s'\n",
        capability.computeUsable() ? 1 : 0, static_cast<int>(capability.tier()),
        static_cast<int>(capability.drawStrategy), limits.maxVertexShaderStorageBlocks,
        capability.blockedReason.c_str());
    check(capability.probed && capability.isOpenGlEs, "capability record came from a real ES context");

    // ---- 2. The project's own runtime diagnostic ---------------------------
    drainErrors("context creation");
    GlDiagnosticReport report;
    GlProbeConfig config;
    runGlesContextDiagnostics(api, config, report);
    drainErrors("diagnostics");
    check(report.contextValid, "diagnostic read a live context");
    check(report.passed(), "diagnostic completed every step",
          report.passed() ? "" : report.failureReason);
    check(!report.shaders.empty(), "diagnostic compiled the renderer's programs");
    for (const GlShaderCheck& shader : report.shaders) {
        check(shader.compiled && shader.linked, "program '" + shader.label + "' compiled and linked",
              shader.infoLog);
    }
    check(report.dispatch.attempted, "dispatch test attempted");
    check(report.dispatch.passed, "dispatch test produced the exact expected bytes",
          report.dispatch.failure);
    check(report.glErrors == 0, "diagnostic produced no GL error",
          std::to_string(report.glErrors) + " error(s)");

    // ---- 3. Shadow renderer on a real framebuffer ---------------------------
    ShadowRenderer shadow;
    std::string shadowError;
    const bool shadowReady = shadow.initialize(api, capability, &shadowError);
    check(shadowReady, "shadow renderer initialized", shadowError);
    drainErrors("shadow initialize");
    if (!shadowReady) {
        std::printf("checks: %d failures: %d\n", g_checks, g_failures);
        context.destroy();
        return 1;
    }
    check(shadow.targetFramebuffer() != 0, "shadow framebuffer object created");
    check(shadow.targetTexture() != 0, "shadow colour texture created");

    std::string selfTestError;
    const bool selfTest = shadow.runSelfTest(&selfTestError);
    check(selfTest, "shadow self test: known quad renders the expected pixels", selfTestError);
    drainErrors("shadow self test");

    // ---- 4. Pixel parity: opaque texel -------------------------------------
    const GLuint solid = makeSolidTexture(api, 200, 100, 50, 255);
    drainErrors("texture creation");
    const CocosQuad fullQuad = makeQuad(-1.f, -1.f, 1.f, 1.f, 255);
    CocosBatchSnapshot full = makeSnapshot(&fullQuad, 1, solid, kGlOneMinusSrcAlpha,
                                           kGlSrcAlpha);
    // Alpha/one-minus-alpha with an opaque vertex colour reproduces the texel.
    full.header.material.blend = CocosBlendState{kGlSrcAlpha, kGlOneMinusSrcAlpha, kGlFuncAdd};
    std::string renderError;
    clearTarget(api, shadow);
    drainErrors("target clear");
    check(shadow.renderBatch(full, &renderError), "real batch drawn offscreen", renderError);
    drainErrors("first real batch");

    {
        const int size = shadow.targetWidth();
        const std::vector<unsigned char> pixels =
            readTarget(api, shadow.targetFramebuffer(), size, size);
        const unsigned char* centre = pixelAt(pixels, size, size / 2, size / 2);
        check(closeTo(centre[0], 200) && closeTo(centre[1], 100) && closeTo(centre[2], 50) &&
                  closeTo(centre[3], 255, 1),
              "opaque quad matches the CPU reference colour",
              "got " + std::to_string(centre[0]) + "," + std::to_string(centre[1]) + "," +
                  std::to_string(centre[2]) + "," + std::to_string(centre[3]));
    }

    // ---- 5. Pixel parity: alpha blend --------------------------------------
    {
        const CocosQuad halfQuad = makeQuad(-1.f, -1.f, 1.f, 1.f, 128);
        CocosBatchSnapshot half = makeSnapshot(&halfQuad, 1, solid, kGlSrcAlpha,
                                               kGlOneMinusSrcAlpha);
        clearTarget(api, shadow);
        check(shadow.renderBatch(half, &renderError), "half-transparent batch drawn",
              renderError);
        const int size = shadow.targetWidth();
        const std::vector<unsigned char> pixels =
            readTarget(api, shadow.targetFramebuffer(), size, size);
        const unsigned char* centre = pixelAt(pixels, size, size / 2, size / 2);
        // Clear colour is transparent black, so destination contributes nothing
        // and the expected value is src.rgb * 128/255 in UNORM arithmetic.
        const int expectedR = static_cast<int>(std::lround(200.0 * 128.0 / 255.0));
        const int expectedG = static_cast<int>(std::lround(100.0 * 128.0 / 255.0));
        const int expectedB = static_cast<int>(std::lround(50.0 * 128.0 / 255.0));
        check(closeTo(centre[0], expectedR, 3) && closeTo(centre[1], expectedG, 3) &&
                  closeTo(centre[2], expectedB, 3),
              "alpha blending matches the CPU reference",
              "got " + std::to_string(centre[0]) + "," + std::to_string(centre[1]) + "," +
                  std::to_string(centre[2]) + " expected " + std::to_string(expectedR) + "," +
                  std::to_string(expectedG) + "," + std::to_string(expectedB));
    }

    // ---- 6. Projection applied exactly once --------------------------------
    {
        // A modelview that shifts the quad to the right half. If the transform
        // were applied twice, the quad would move twice as far and leave the
        // sampled pixels.
        CocosBatchSnapshot shifted = makeSnapshot(&fullQuad, 1, solid, kGlSrcAlpha,
                                                  kGlOneMinusSrcAlpha);
        for (int i = 0; i < 16; ++i) shifted.header.modelView[i] = (i % 5 == 0) ? 1.f : 0.f;
        shifted.header.modelView[12] = 1.0f;   // translate +1 in x
        clearTarget(api, shadow);
        check(shadow.renderBatch(shifted, &renderError), "translated batch drawn", renderError);
        const int size = shadow.targetWidth();
        const std::vector<unsigned char> pixels =
            readTarget(api, shadow.targetFramebuffer(), size, size);
        const unsigned char* atRight = pixelAt(pixels, size, size - 8, size / 2);
        const unsigned char* atLeft = pixelAt(pixels, size, 8, size / 2);
        check(closeTo(atRight[0], 200, 3), "model-view applied once (right half is covered)",
              "got " + std::to_string(atRight[0]));
        check(atLeft[0] == 0, "model-view applied once (left half is clear)",
              "got " + std::to_string(atLeft[0]));
    }

    // ---- 7. State isolation against an unusual incoming state --------------
    {
        GLuint workloadTexture = makeSolidTexture(api, 10, 20, 30, 255);
        GLuint foreignVao = 0;
        glGenVertexArrays(1, &foreignVao);
        glBindVertexArray(foreignVao);
        glViewport(3, 5, 111, 77);
        glScissor(7, 9, 33, 44);
        glEnable(GL_SCISSOR_TEST);
        glEnable(GL_BLEND);
        glBlendFuncSeparate(GL_ONE, GL_ONE, GL_ZERO, GL_ONE);
        glBlendEquationSeparate(GL_FUNC_REVERSE_SUBTRACT, GL_FUNC_ADD);
        glEnable(GL_DEPTH_TEST);
        glEnable(GL_CULL_FACE);
        glActiveTexture(GL_TEXTURE2);
        glBindTexture(GL_TEXTURE_2D, workloadTexture);

        const GlStateSnapshot before = snapshotState();
        const bool drawn = shadow.renderBatch(full, &renderError);
        const GlStateSnapshot after = snapshotState();
        check(drawn, "batch drawn under an unusual incoming state", renderError);
        compareState(before, after, "unusual state");

        glDisable(GL_SCISSOR_TEST);
        glDisable(GL_DEPTH_TEST);
        glDisable(GL_CULL_FACE);
        glViewport(0, 0, 1, 1);
        glBindVertexArray(0);
        glDeleteVertexArrays(1, &foreignVao);
        glDeleteTextures(1, &workloadTexture);
    }

    // ---- 7b. Portable draw path: instanced vertex attributes ----------------
    // The reference phone reports NO vertex-stage shader storage block, so this
    // path is what a Mali-G52 would use. It is compiled from the real shader
    // source and drawn with a real record: one instance covers the left half,
    // the second instance is a ZEROED TAIL record and must draw nothing.
    {
        const GLuint texture = makeSolidTexture(api, 200, 100, 50, 255);
        GLuint program = 0;
        GLuint vertexShader = 0;
        GLuint fragmentShader = 0;
        GLuint vao = 0;
        GLuint vbo = 0;

        const char* vertexSource = GlesComputeBackend::drawAttributeVertexShaderSource();
        const char* fragmentSource = GlesComputeBackend::drawFragmentShaderSource();
        vertexShader = glCreateShader(GL_VERTEX_SHADER);
        glShaderSource(vertexShader, 1, &vertexSource, nullptr);
        glCompileShader(vertexShader);
        GLint compiled = 0;
        glGetShaderiv(vertexShader, GL_COMPILE_STATUS, &compiled);
        std::string shaderLog;
        if (!compiled) {
            GLchar log[512] = {0};
            glGetShaderInfoLog(vertexShader, static_cast<GLsizei>(sizeof(log) - 1), nullptr, log);
            shaderLog = log;
        }
        check(compiled != 0, "portable attribute draw shader compiles", shaderLog);

        if (compiled != 0) {
            fragmentShader = glCreateShader(GL_FRAGMENT_SHADER);
            glShaderSource(fragmentShader, 1, &fragmentSource, nullptr);
            glCompileShader(fragmentShader);
            program = glCreateProgram();
            glAttachShader(program, vertexShader);
            glAttachShader(program, fragmentShader);
            glLinkProgram(program);
            GLint linked = 0;
            glGetProgramiv(program, GL_LINK_STATUS, &linked);
            check(linked != 0, "portable attribute draw program links");
        }

        if (compiled != 0) {
            // record = 4 x vec4: corners0, corners1, colour, uv.
            float records[32] = {
                -1.f, 1.f, -1.f, -1.f, 0.f, 1.f, 0.f, -1.f,   // instance 0 corners
                1.f, 1.f, 1.f, 1.f,                            // instance 0 colour
                0.f, 0.f, 1.f, 1.f,                            // instance 0 uv
                0.f, 0.f, 0.f, 0.f, 0.f, 0.f, 0.f, 0.f,        // instance 1: zeroed tail
                0.f, 0.f, 0.f, 0.f,
                0.f, 0.f, 0.f, 0.f};

            glGenVertexArrays(1, &vao);
            glBindVertexArray(vao);
            glGenBuffers(1, &vbo);
            glBindBuffer(GL_ARRAY_BUFFER, vbo);
            glBufferData(GL_ARRAY_BUFFER, sizeof(records), records, GL_STATIC_DRAW);
            for (GLuint attribute = 0; attribute < 4; ++attribute) {
                glEnableVertexAttribArray(attribute);
                glVertexAttribPointer(attribute, 4, GL_FLOAT, GL_FALSE,
                                      static_cast<GLsizei>(4 * sizeof(float) * 4),
                                      reinterpret_cast<const void*>(static_cast<uintptr_t>(
                                          attribute * 4 * sizeof(float))));
                glVertexAttribDivisor(attribute, 1);
            }

            glUseProgram(program);
            const float identity[16] = {1.f, 0.f, 0.f, 0.f, 0.f, 1.f, 0.f, 0.f,
                                        0.f, 0.f, 1.f, 0.f, 0.f, 0.f, 0.f, 1.f};
            glUniformMatrix4fv(glGetUniformLocation(program, "uMvp"), 1, GL_FALSE, identity);
            glUniform1i(glGetUniformLocation(program, "uAtlas"), 0);
            glActiveTexture(GL_TEXTURE0);
            glBindTexture(GL_TEXTURE_2D, texture);
            glBindFramebuffer(GL_FRAMEBUFFER, shadow.targetFramebuffer());
            glViewport(0, 0, shadow.targetWidth(), shadow.targetHeight());
            glClearColor(0.f, 0.f, 0.f, 0.f);
            glClear(GL_COLOR_BUFFER_BIT);
            const GLboolean blendWasEnabled = glIsEnabled(GL_BLEND);
            glDisable(GL_BLEND);
            glDrawArraysInstanced(GL_TRIANGLES, 0, 6, 2);
            if (blendWasEnabled) glEnable(GL_BLEND);

            const int size = shadow.targetWidth();
            const std::vector<unsigned char> pixels =
                readTarget(api, shadow.targetFramebuffer(), size, size);
            const unsigned char* covered = pixelAt(pixels, size, size / 4, size / 2);
            const unsigned char* tail = pixelAt(pixels, size, (size * 3) / 4, size / 2);
            check(closeTo(covered[0], 200, 3) && closeTo(covered[1], 100, 3) &&
                      closeTo(covered[2], 50, 3),
                  "attribute draw renders the record's colour",
                  "got " + std::to_string(covered[0]) + "," + std::to_string(covered[1]) +
                      "," + std::to_string(covered[2]));
            check(tail[0] == 0 && tail[3] == 0,
                  "zeroed tail record draws nothing",
                  "got " + std::to_string(tail[0]) + "," + std::to_string(tail[3]));
            check(drainErrors("attribute draw") == 0, "attribute draw produced no GL error");

            glBindVertexArray(0);
            glBindFramebuffer(GL_FRAMEBUFFER, 0);
            glDeleteBuffers(1, &vbo);
            glDeleteVertexArrays(1, &vao);
            glDeleteProgram(program);
            glDeleteShader(vertexShader);
            glDeleteShader(fragmentShader);
            glDeleteTextures(1, &texture);
        }
    }

    // ---- 7c. Full pipeline: transform -> compaction -> draw -> pixels -------
    // One real sprite through the backend's own two dispatches and its own
    // instanced draw. This is the first time the compute draw path renders a
    // pixel on a real driver.
    {
        const GLuint texture = makeSolidTexture(api, 200, 100, 50, 255);
        GlesComputeBackend backend;
        std::string error;
        const bool ready = backend.initialize(api, capability, &error);
        check(ready, "compute backend ready for a full-frame draw", error);

        if (ready) {
            SpriteDescriptor descriptor;
            descriptor.spriteId = 1;
            descriptor.parentObjectId = 1;
            descriptor.sheetId = 1;
            descriptor.kind = SpriteKind::Base;
            descriptor.quadOrigin = Vec2{0.f, 0.f};
            descriptor.quadSize = Vec2{2.f, 2.f};
            descriptor.anchor = Vec2{0.5f, 0.5f};
            descriptor.textureRect = Rect{0.f, 0.f, 1.f, 1.f, true};
            descriptor.baseColorChannel = 0;
            descriptor.detailColorChannel = 0;
            descriptor.blend = BlendKind::Alpha;

            // A second sprite on its own z-layer: two batches, and the second
            // batch starts at record 1. The attribute draw path must offset
            // its pointers per batch, so this is the check that covers it.
            SpriteDescriptor right = descriptor;
            right.spriteId = 2;
            right.quadOrigin = Vec2{1.f, 0.f};
            right.zLayer = 1;

            RenderDescriptorDatabase database(4);
            const bool stored = database.set(descriptor) && database.set(right);
            const BatchLayout layout = buildBatchLayout(database, 4);
            check(stored && layout.valid && layout.batches.size() == 2,
                  "two-batch layout built");
            check(!layout.batches.empty() && layout.batches.back().first == 1,
                  "second batch starts at record 1");

            ColorChannelState white;
            white.color = Color{1.f, 1.f, 1.f, 1.f};
            const bool uploaded = backend.uploadStatic({descriptor, right}, layout, &error) &&
                                  backend.uploadColors(&white, 1, 0, 1, &error);
            backend.setSheetTexture(1, texture);
            backend.setViewProjection(nullptr);   // identity, set below by default
            const float identity[16] = {1.f, 0.f, 0.f, 0.f, 0.f, 1.f, 0.f, 0.f,
                                        0.f, 0.f, 1.f, 0.f, 0.f, 0.f, 0.f, 1.f};
            backend.setViewProjection(identity);
            check(uploaded, "static data and colour uploaded", error);

            // An invalid camera means "draw all": the cull is skipped, never
            // guessed.
            const CameraState camera;
            const bool opened = backend.beginFrame(&error);
            const bool submitted = opened && backend.submit(camera, &error);
            check(opened && submitted, "both compute passes dispatched", error);

            GLint previousFramebuffer = 0;
            glGetIntegerv(GL_FRAMEBUFFER_BINDING, &previousFramebuffer);
            glBindFramebuffer(GL_FRAMEBUFFER, shadow.targetFramebuffer());
            glViewport(0, 0, shadow.targetWidth(), shadow.targetHeight());
            glClearColor(0.f, 0.f, 0.f, 0.f);
            glClear(GL_COLOR_BUFFER_BIT);

            // A caller-owned vertex array with its own array buffer, attribute
            // enables, divisors and pointers. The compute draw must leave all of
            // it exactly as it found it, or the game's next draw reads the wrong
            // records.
            GLuint callerVao = 0;
            GLuint callerBuffer = 0;
            glGenVertexArrays(1, &callerVao);
            glBindVertexArray(callerVao);
            glGenBuffers(1, &callerBuffer);
            glBindBuffer(GL_ARRAY_BUFFER, callerBuffer);
            glBufferData(GL_ARRAY_BUFFER, 256, nullptr, GL_STATIC_DRAW);
            for (GLuint attribute = 0; attribute < 3; ++attribute) {
                glVertexAttribPointer(attribute, 3, GL_FLOAT, GL_FALSE, 48,
                                      reinterpret_cast<const void*>(static_cast<uintptr_t>(
                                          32 + attribute * 16)));
                glVertexAttribDivisor(attribute, 2);
            }
            glEnableVertexAttribArray(0);
            glEnableVertexAttribArray(1);
            const VertexStateSnapshot vertexBefore = snapshotVertexState();
            check(vertexBefore.vertexArray == static_cast<GLint>(callerVao) &&
                      vertexBefore.attribs[0].divisor == 2 &&
                      vertexBefore.attribs[0].enabled == GL_TRUE,
                  "caller attribute state set up for the leak check");

            const bool drawn = submitted && backend.draw(&error);
            check(drawn, "compacted instance drawn", error);
            check(backend.stats().glErrors == 0, "compute draw produced no GL error",
                  std::to_string(backend.stats().glErrors) + " error(s)");

            compareVertexState(vertexBefore, snapshotVertexState(),
                               "compute draw leaves caller attribute state");
            glBindVertexArray(0);
            glDeleteBuffers(1, &callerBuffer);
            glDeleteVertexArrays(1, &callerVao);

            if (drawn) {
                const int size = shadow.targetWidth();
                const std::vector<unsigned char> pixels =
                    readTarget(api, shadow.targetFramebuffer(), size, size);
                const unsigned char* leftPixel = pixelAt(pixels, size, size / 4, size / 2);
                const unsigned char* rightPixel =
                    pixelAt(pixels, size, (size * 3) / 4, size / 2);
                check(closeTo(leftPixel[0], 200, 3) && closeTo(leftPixel[1], 100, 3) &&
                          closeTo(leftPixel[2], 50, 3),
                      "compute pipeline pixels match the CPU reference (batch 0)",
                      "got " + std::to_string(leftPixel[0]) + "," +
                          std::to_string(leftPixel[1]) + "," + std::to_string(leftPixel[2]));
                check(closeTo(rightPixel[0], 200, 3) && closeTo(rightPixel[1], 100, 3) &&
                          closeTo(rightPixel[2], 50, 3),
                      "compute pipeline draws the second batch at its own offset",
                      "got " + std::to_string(rightPixel[0]) + "," +
                          std::to_string(rightPixel[1]) + "," + std::to_string(rightPixel[2]));
            }

            glBindFramebuffer(GL_FRAMEBUFFER, static_cast<GLenum>(previousFramebuffer));
            backend.endFrame();
            backend.shutdown();
            check(drainErrors("compute draw") == 0, "compute draw left no GL error behind");
        }
        glDeleteTextures(1, &texture);
    }

    // ---- 8. Context recreation ---------------------------------------------
    {
        context.destroy();
        Context second;
        std::string secondWhy;
        const bool recreated = second.create(&secondWhy);
        check(recreated, "a second context can be created", secondWhy);
        if (recreated) {
            const GlStateSnapshot before = snapshotState();
            ShadowRenderer fresh;
            std::string freshError;
            const bool freshReady = fresh.initialize(api, capability, &freshError);
            check(freshReady, "shadow renderer re-initializes on the new context", freshError);
            if (freshReady) {
                check(fresh.targetFramebuffer() != 0, "new context has a new framebuffer");
                std::string freshSelfTest;
                check(fresh.runSelfTest(&freshSelfTest),
                      "self test passes on the recreated context", freshSelfTest);
                compareState(before, snapshotState(), "recreated context");
            }
            second.destroy();
        }
        // Bring a context back for the compute test.
        context = Context();
        check(context.create(&why), "a third context can be created", why);
    }

    // ---- 9. Compute backend: real shader compilation and dispatch ----------
    {
        GlesComputeBackend backend;
        std::string computeError;
        const bool ready = backend.initialize(api, capability, &computeError);
        check(ready, "compute backend compiled its three real programs", computeError);
        if (ready) {
            check(backend.stats().shaderCompiles >= 3, "three shaders compiled",
                  std::to_string(backend.stats().shaderCompiles));
            std::string smokeError;
            check(backend.runSmokeTest(&smokeError),
                  "compute smoke dispatch signalled and wrote its buffer", smokeError);
            check(backend.stats().glErrors == 0, "compute path produced no GL error",
                  std::to_string(backend.stats().glErrors) + " error(s)");
            check(backend.stats().buffersCreated > 0, "compute buffers created",
                  std::to_string(backend.stats().buffersCreated));
        }
    }

    context.destroy();
    if (g_gles != nullptr) dlclose(g_gles);

    std::printf("\nchecks: %d failures: %d\n", g_checks, g_failures);
    return g_failures == 0 ? 0 : 1;
}
