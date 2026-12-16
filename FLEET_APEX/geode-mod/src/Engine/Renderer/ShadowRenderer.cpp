#include "Engine/Renderer/ShadowRenderer.hpp"

#include <cstdio>
#include <cstring>

namespace fleetapex {
namespace renderer {
namespace {

/// `#version 300 es` is the GLES 3.0 shading language. It is compiled here, not
/// described: a driver that rejects it reports its own log.
const char* kShadowVertexShader =
    "#version 300 es\n"
    "layout(location = 0) in vec3 a_position;\n"
    "layout(location = 1) in vec4 a_color;\n"
    "layout(location = 2) in vec2 a_texCoord;\n"
    "uniform mat4 u_mvp;\n"
    "out vec4 v_color;\n"
    "out vec2 v_uv;\n"
    "void main() {\n"
    "    gl_Position = u_mvp * vec4(a_position, 1.0);\n"
    "    v_color = a_color;\n"
    "    v_uv = a_texCoord;\n"
    "}\n";

const char* kShadowFragmentShader =
    "#version 300 es\n"
    "precision mediump float;\n"
    "in vec4 v_color;\n"
    "in vec2 v_uv;\n"
    "uniform sampler2D u_texture;\n"
    "uniform int u_useTexture;\n"
    "out vec4 o_color;\n"
    "void main() {\n"
    "    vec4 texel = (u_useTexture != 0) ? texture(u_texture, v_uv) : vec4(1.0);\n"
    "    o_color = v_color * texel;\n"
    "}\n";

/// Attribute slots chosen by the vertex shader's `layout(location = ...)`.
constexpr unsigned int kAttribPosition = 0;
constexpr unsigned int kAttribColor = 1;
constexpr unsigned int kAttribTexCoord = 2;

/// `normalized` argument of glVertexAttribPointer.
constexpr unsigned char kNormalized = 1;

/// Bytes between consecutive vertices in the uploaded array.
constexpr int kVertexStride = static_cast<int>(sizeof(CocosVertex));

const void* attribOffset(size_t offset) {
    return reinterpret_cast<const void*>(offset);
}

} // namespace

const char* ShadowRenderer::vertexShaderSource() { return kShadowVertexShader; }
const char* ShadowRenderer::fragmentShaderSource() { return kShadowFragmentShader; }

const char* ShadowRenderer::statusText() const {
    switch (m_status) {
        case Status::NotInitialized: return "NOT INITIALIZED";
        case Status::CapabilityRejected: return "CAPABILITY REJECTED";
        case Status::ApiIncomplete: return "ENTRY POINTS INCOMPLETE";
        case Status::ShaderCompileFailed: return "SHADER COMPILE FAILED";
        case Status::LinkFailed: return "PROGRAM LINK FAILED";
        case Status::BufferFailure: return "BUFFER CREATION FAILED";
        case Status::FramebufferFailure: return "FRAMEBUFFER INCOMPLETE";
        case Status::Ready: return "READY";
        case Status::Failed: return "FAILED";
    }
    return "FAILED";
}

bool ShadowRenderer::initialize(const GlesApi& api, const GpuCapability& capability,
                                std::string* error) {
    ++m_stats.initializeAttempts;
    shutdown();
    m_api = api;
    m_capability = capability;

    auto fail = [this, error](Status status, const char* message) {
        m_status = status;
        m_lastError = message;
        if (error) *error = message;
        return false;
    };

    // GLES 3.0 is the floor because the shaders say so. A GLES 2.0 context is
    // not an error in this mod: it just keeps vanilla.
    if (!capability.probed) return fail(Status::CapabilityRejected, "CONTEXT NOT PROBED");
    if (!capability.isOpenGlEs) return fail(Status::CapabilityRejected, "NOT AN OPENGL ES CONTEXT");
    if (capability.major < 3) return fail(Status::CapabilityRejected, "GLES 3.0 REQUIRED");
    if (!m_api.completeForShadow()) {
        return fail(Status::ApiIncomplete, "SHADOW ENTRY POINTS INCOMPLETE");
    }

    // Clear any error left by the game before this pass, so an old error is
    // never attributed to the shadow renderer.
    // Bounded drain: a driver that keeps reporting an error must not hang the
    // render thread. v0.7.8.1.
    for (int i = 0; i < 32; ++i) {
        if (m_api.GetError() == kGlNoError) break;
    }

    if (!compileProgram(error)) return false;
    if (!ensureResources(error)) return false;

    m_status = Status::Ready;
    m_lastError.clear();
    if (error) error->clear();
    return true;
}

void ShadowRenderer::shutdown() {
    if (m_api.DeleteBuffers && m_vbo != 0) {
        m_api.DeleteBuffers(1, &m_vbo);
    }
    if (m_api.DeleteVertexArrays && m_vao != 0) {
        m_api.DeleteVertexArrays(1, &m_vao);
    }
    if (m_api.DeleteFramebuffers && m_framebuffer != 0) {
        m_api.DeleteFramebuffers(1, &m_framebuffer);
    }
    if (m_api.DeleteTextures) {
        if (m_targetTexture != 0) m_api.DeleteTextures(1, &m_targetTexture);
        if (m_whiteTexture != 0) m_api.DeleteTextures(1, &m_whiteTexture);
    }
    if (m_api.DeleteProgram && m_program != 0) {
        m_api.DeleteProgram(m_program);
    }
    m_vbo = 0;
    m_vao = 0;
    m_framebuffer = 0;
    m_targetTexture = 0;
    m_whiteTexture = 0;
    m_program = 0;
    m_bufferCapacity = 0;
    m_vertices.clear();
    m_vertexCapacity = 0;
    if (m_status == Status::Ready) m_status = Status::NotInitialized;
}

void ShadowRenderer::abandon() {
    m_vbo = 0;
    m_vao = 0;
    m_framebuffer = 0;
    m_targetTexture = 0;
    m_whiteTexture = 0;
    m_program = 0;
    m_uMvp = -1;
    m_uTexture = -1;
    m_uUseTexture = -1;
    m_bufferCapacity = 0;
    m_vertices.clear();
    m_vertexCapacity = 0;
    m_saved = SavedState();
    m_api = GlesApi();
    m_status = Status::NotInitialized;
    m_lastError = "GL CONTEXT LOST";
}

bool ShadowRenderer::compileProgram(std::string* error) {
    const GlesApi& api = m_api;

    auto compile = [&api](GlEnum type, const char* source, GlUint& out,
                          std::string* infoLog) {
        out = api.CreateShader(type);
        if (out == 0) {
            if (infoLog) *infoLog = "glCreateShader returned 0";
            return false;
        }
        api.ShaderSource(out, 1, &source, nullptr);
        api.CompileShader(out);
        GlInt status = 0;
        api.GetShaderiv(out, kGlCompileStatus, &status);
        if (status == 0) {
            GlInt length = 0;
            api.GetShaderiv(out, kGlInfoLogLength, &length);
            if (length > 0 && length < 4096) {
                char log[4096] = {};
                GlSizei written = 0;
                api.GetShaderInfoLog(out, static_cast<GlSizei>(sizeof(log) - 1), &written, log);
                if (infoLog) *infoLog = log;
            } else if (infoLog) {
                *infoLog = "compile failed with no driver log";
            }
            return false;
        }
        return true;
    };

    GlUint vertex = 0;
    GlUint fragment = 0;
    std::string log;
    if (!compile(kGlVertexShader, kShadowVertexShader, vertex, &log)) {
        m_status = Status::ShaderCompileFailed;
        m_lastError = "VERTEX SHADER: " + log;
        if (error) *error = m_lastError;
        if (vertex != 0) api.DeleteShader(vertex);
        return false;
    }
    if (!compile(kGlFragmentShader, kShadowFragmentShader, fragment, &log)) {
        m_status = Status::ShaderCompileFailed;
        m_lastError = "FRAGMENT SHADER: " + log;
        if (error) *error = m_lastError;
        api.DeleteShader(vertex);
        if (fragment != 0) api.DeleteShader(fragment);
        return false;
    }

    m_program = api.CreateProgram();
    api.AttachShader(m_program, vertex);
    api.AttachShader(m_program, fragment);
    api.LinkProgram(m_program);
    GlInt linked = 0;
    api.GetProgramiv(m_program, kGlLinkStatus, &linked);
    api.DeleteShader(vertex);
    api.DeleteShader(fragment);
    if (linked == 0) {
        GlInt length = 0;
        api.GetProgramiv(m_program, kGlInfoLogLength, &length);
        if (length > 0 && length < 4096) {
            char programLog[4096] = {};
            GlSizei written = 0;
            api.GetProgramInfoLog(m_program, static_cast<GlSizei>(sizeof(programLog) - 1),
                                 &written, programLog);
            m_lastError = std::string("LINK: ") + programLog;
        } else {
            m_lastError = "LINK FAILED WITH NO DRIVER LOG";
        }
        m_status = Status::LinkFailed;
        if (error) *error = m_lastError;
        api.DeleteProgram(m_program);
        m_program = 0;
        return false;
    }

    m_uMvp = api.GetUniformLocation(m_program, "u_mvp");
    m_uTexture = api.GetUniformLocation(m_program, "u_texture");
    m_uUseTexture = api.GetUniformLocation(m_program, "u_useTexture");
    if (m_uMvp < 0 || m_uTexture < 0 || m_uUseTexture < 0) {
        m_status = Status::LinkFailed;
        m_lastError = "UNIFORM LOCATION MISSING";
        if (error) *error = m_lastError;
        return false;
    }
    return true;
}

bool ShadowRenderer::ensureResources(std::string* error) {
    const GlesApi& api = m_api;

    if (m_vao == 0) {
        api.GenVertexArrays(1, &m_vao);
        api.GenBuffers(1, &m_vbo);
        if (m_vao == 0 || m_vbo == 0) {
            m_status = Status::BufferFailure;
            m_lastError = "glGenVertexArrays/glGenBuffers returned 0";
            if (error) *error = m_lastError;
            return false;
        }
    }

    if (m_whiteTexture == 0) {
        // A 1x1 opaque white texel: the self test needs a known texture and must
        // not depend on any game asset.
        const unsigned char white[4] = {255, 255, 255, 255};
        api.GenTextures(1, &m_whiteTexture);
        if (m_whiteTexture == 0) {
            m_status = Status::BufferFailure;
            m_lastError = "glGenTextures returned 0";
            if (error) *error = m_lastError;
            return false;
        }
        api.BindTexture(kGlTexture2D, m_whiteTexture);
        api.TexParameteri(kGlTexture2D, kGlTextureMinFilter, static_cast<GlInt>(kGlNearest));
        api.TexParameteri(kGlTexture2D, kGlTextureMagFilter, static_cast<GlInt>(kGlNearest));
        api.TexParameteri(kGlTexture2D, kGlTextureWrapS, static_cast<GlInt>(kGlClampToEdge));
        api.TexParameteri(kGlTexture2D, kGlTextureWrapT, static_cast<GlInt>(kGlClampToEdge));
        api.TexImage2D(kGlTexture2D, 0, static_cast<GlInt>(kGlRgba), 1, 1, 0, kGlRgba,
                       kGlUnsignedByte, white);
        api.BindTexture(kGlTexture2D, 0);
    }

    if (m_framebuffer == 0 || m_targetTexture == 0) {
        api.GenTextures(1, &m_targetTexture);
        api.GenFramebuffers(1, &m_framebuffer);
        if (m_targetTexture == 0 || m_framebuffer == 0) {
            m_status = Status::FramebufferFailure;
            m_lastError = "framebuffer object creation failed";
            if (error) *error = m_lastError;
            return false;
        }
        api.BindTexture(kGlTexture2D, m_targetTexture);
        api.TexParameteri(kGlTexture2D, kGlTextureMinFilter, static_cast<GlInt>(kGlNearest));
        api.TexParameteri(kGlTexture2D, kGlTextureMagFilter, static_cast<GlInt>(kGlNearest));
        api.TexParameteri(kGlTexture2D, kGlTextureWrapS, static_cast<GlInt>(kGlClampToEdge));
        api.TexParameteri(kGlTexture2D, kGlTextureWrapT, static_cast<GlInt>(kGlClampToEdge));
        api.TexImage2D(kGlTexture2D, 0, static_cast<GlInt>(kGlRgba), m_targetWidth, m_targetHeight,
                       0, kGlRgba, kGlUnsignedByte, nullptr);
        api.BindTexture(kGlTexture2D, 0);

        api.BindFramebuffer(kGlFramebuffer, m_framebuffer);
        api.FramebufferTexture2D(kGlFramebuffer, kGlColorAttachment0, kGlTexture2D,
                                 m_targetTexture, 0);
        const GlEnum status = api.CheckFramebufferStatus(kGlFramebuffer);
        api.BindFramebuffer(kGlFramebuffer, 0);
        if (status != kGlFramebufferComplete) {
            // A partially built target is worse than none: drop both objects.
            api.DeleteFramebuffers(1, &m_framebuffer);
            api.DeleteTextures(1, &m_targetTexture);
            m_framebuffer = 0;
            m_targetTexture = 0;
            m_status = Status::FramebufferFailure;
            m_lastError = "glCheckFramebufferStatus != GL_FRAMEBUFFER_COMPLETE";
            if (error) *error = m_lastError;
            return false;
        }
    }
    return true;
}

bool ShadowRenderer::checkGl(const char* stage, std::string* error) {
    const GlEnum glError = m_api.GetError();
    if (glError == kGlNoError) return true;
    ++m_stats.glErrors;
    m_lastError = std::string(stage) + " produced GL error 0x";
    char hex[16];
    std::snprintf(hex, sizeof(hex), "%04X", static_cast<unsigned int>(glError));
    m_lastError += hex;
    if (error) *error = m_lastError;
    return false;
}

bool ShadowRenderer::captureState() {
    const GlesApi& api = m_api;
    if (api.GetIntegerv == nullptr) return false;

    api.GetIntegerv(kGlFramebufferBinding, &m_saved.framebuffer);
    api.GetIntegerv(kGlViewportToken, m_saved.viewport);
    api.GetIntegerv(kGlScissorBox, m_saved.scissorBox);
    api.GetIntegerv(kGlCurrentProgram, &m_saved.program);
    api.GetIntegerv(kGlActiveTextureToken, &m_saved.activeTexture);
    api.GetIntegerv(kGlTextureBinding2D, &m_saved.texture2D);
    // v0.7.8.1: the pass draws on texture unit 0. Save unit 0's binding while
    // unit 0 is active, then put the caller's active unit back, so a game that
    // left unit 1 active cannot lose its unit-0 binding.
    api.ActiveTexture(kGlTexture0);
    api.GetIntegerv(kGlTextureBinding2D, &m_saved.texture2DUnit0);
    api.ActiveTexture(static_cast<GlEnum>(m_saved.activeTexture));
    api.GetIntegerv(kGlArrayBufferBinding, &m_saved.arrayBuffer);
    api.GetIntegerv(kGlVertexArrayBinding, &m_saved.vertexArray);
    api.GetIntegerv(kGlBlendSrcRgb, &m_saved.blendSrcRgb);
    api.GetIntegerv(kGlBlendDstRgb, &m_saved.blendDstRgb);
    api.GetIntegerv(kGlBlendSrcAlpha, &m_saved.blendSrcAlpha);
    api.GetIntegerv(kGlBlendDstAlpha, &m_saved.blendDstAlpha);
    api.GetIntegerv(kGlBlendEquationRgb, &m_saved.blendEquationRgb);
    api.GetIntegerv(kGlBlendEquationAlpha, &m_saved.blendEquationAlpha);

    m_saved.blendEnabled = api.IsEnabled(kGlBlend);
    m_saved.depthTest = api.IsEnabled(kGlDepthTest);
    m_saved.cullFace = api.IsEnabled(kGlCullFace);
    m_saved.scissorTest = api.IsEnabled(kGlScissorTest);
    m_saved.valid = true;
    ++m_stats.stateSaves;
    return true;
}

void ShadowRenderer::restoreState() {
    if (!m_saved.valid) return;
    const GlesApi& api = m_api;

    if (api.BlendFuncSeparate != nullptr) {
        api.BlendFuncSeparate(static_cast<GlEnum>(m_saved.blendSrcRgb),
                              static_cast<GlEnum>(m_saved.blendDstRgb),
                              static_cast<GlEnum>(m_saved.blendSrcAlpha),
                              static_cast<GlEnum>(m_saved.blendDstAlpha));
    } else {
        api.BlendFunc(static_cast<GlEnum>(m_saved.blendSrcRgb),
                      static_cast<GlEnum>(m_saved.blendDstRgb));
    }
    if (api.BlendEquationSeparate != nullptr) {
        api.BlendEquationSeparate(static_cast<GlEnum>(m_saved.blendEquationRgb),
                                  static_cast<GlEnum>(m_saved.blendEquationAlpha));
    } else {
        api.BlendEquation(static_cast<GlEnum>(m_saved.blendEquationRgb));
    }

    if (m_saved.blendEnabled) {
        api.Enable(kGlBlend);
    } else {
        api.Disable(kGlBlend);
    }
    if (m_saved.depthTest) {
        api.Enable(kGlDepthTest);
    } else {
        api.Disable(kGlDepthTest);
    }
    if (m_saved.cullFace) {
        api.Enable(kGlCullFace);
    } else {
        api.Disable(kGlCullFace);
    }
    if (m_saved.scissorTest) {
        api.Enable(kGlScissorTest);
    } else {
        api.Disable(kGlScissorTest);
    }



    api.UseProgram(static_cast<GlUint>(m_saved.program));
    api.ActiveTexture(kGlTexture0);
    api.BindTexture(kGlTexture2D, static_cast<GlUint>(m_saved.texture2DUnit0));
    api.ActiveTexture(static_cast<GlEnum>(m_saved.activeTexture));
    api.BindTexture(kGlTexture2D, static_cast<GlUint>(m_saved.texture2D));
    api.BindBuffer(kGlArrayBuffer, static_cast<GlUint>(m_saved.arrayBuffer));
    if (api.BindVertexArray != nullptr) {
        api.BindVertexArray(static_cast<GlUint>(m_saved.vertexArray));
    }
    api.Viewport(m_saved.viewport[0], m_saved.viewport[1], m_saved.viewport[2],
                 m_saved.viewport[3]);
    api.Scissor(m_saved.scissorBox[0], m_saved.scissorBox[1], m_saved.scissorBox[2],
                m_saved.scissorBox[3]);
    api.BindFramebuffer(kGlFramebuffer, static_cast<GlUint>(m_saved.framebuffer));
    m_saved.valid = false;
    ++m_stats.stateRestores;
}

bool ShadowRenderer::drawBatch(const CocosBatchSnapshot& snapshot, int width, int height,
                               bool offscreen, bool manageState, std::string* error) {
    if (!snapshot.usable()) {
        if (error) *error = "SNAPSHOT NOT USABLE";
        return false;
    }
    if (!ensureResources(error)) return false;

    const GlesApi& api = m_api;
    const size_t quadCount = snapshot.quads.size();

    // Six vertices per quad: triangles (tl, bl, tr) and (br, tr, bl). Winding is
    // irrelevant here because face culling is disabled for the pass; the two
    // triangles are the same two the atlas submits.
    m_vertices.resize(quadCount * 6);
    for (size_t i = 0; i < quadCount; ++i) {
        const CocosQuad& quad = snapshot.quads[i];
        CocosVertex* out = &m_vertices[i * 6];
        out[0] = quad.tl;
        out[1] = quad.bl;
        out[2] = quad.tr;
        out[3] = quad.br;
        out[4] = quad.tr;
        out[5] = quad.bl;
    }
    m_vertexCapacity = m_vertices.size();

    if (manageState && !captureState()) {
        if (error) *error = "GL STATE CAPTURE FAILED";
        return false;
    }

    float mvp[16];
    CocosBatchAdapter::makeModelViewProjection(snapshot.header.modelView,
                                               snapshot.header.projection, mvp);

    if (offscreen) {
        api.BindFramebuffer(kGlFramebuffer, m_framebuffer);
        api.Viewport(0, 0, width, height);
    } else {
        // The caller's framebuffer and viewport stay exactly as the game set
        // them; only the program, buffers and blend state change.
    }

    // A 2D sprite batch has no depth relationship to test, and clipping is a
    // vanilla concern; both are disabled for the duration and restored after.
    api.Disable(kGlDepthTest);
    api.Disable(kGlCullFace);
    api.Disable(kGlScissorTest);

    const CocosBlendState& blend = snapshot.header.material.blend;
    const GlEnum src = blend.srcFactor != 0 ? static_cast<GlEnum>(blend.srcFactor)
                                            : static_cast<GlEnum>(kGlSrcAlpha);
    const GlEnum dst = blend.dstFactor != 0 ? static_cast<GlEnum>(blend.dstFactor)
                                            : static_cast<GlEnum>(kGlOneMinusSrcAlpha);
    api.Enable(kGlBlend);
    api.BlendFunc(src, dst);
    api.BlendEquation(kGlFuncAdd);

    api.UseProgram(m_program);
    api.UniformMatrix4fv(m_uMvp, 1, 0, mvp);

    api.ActiveTexture(kGlTexture0);
    api.BindTexture(kGlTexture2D, snapshot.header.material.textureName);
    api.Uniform1i(m_uTexture, 0);
    // The game's texture is sampled with the game's own UVs. No fallback texture
    // is substituted, because a wrong texture would be a silent visual change.
    api.Uniform1i(m_uUseTexture, 1);

    api.BindVertexArray(m_vao);
    api.BindBuffer(kGlArrayBuffer, m_vbo);
    const GlSizeiptr bytes = static_cast<GlSizeiptr>(m_vertices.size() * sizeof(CocosVertex));
    api.BufferData(kGlArrayBuffer, bytes, m_vertices.data(), kGlDynamicDraw);
    m_bufferCapacity = static_cast<uint32_t>(bytes);
    m_stats.bytesUploaded += static_cast<uint64_t>(bytes);

    api.EnableVertexAttribArray(kAttribPosition);
    api.VertexAttribPointer(kAttribPosition, 3, kGlFloat, 0, kVertexStride,
                            attribOffset(offsetof(CocosVertex, x)));
    api.EnableVertexAttribArray(kAttribColor);
    api.VertexAttribPointer(kAttribColor, 4, kGlUnsignedByte, kNormalized, kVertexStride,
                            attribOffset(offsetof(CocosVertex, r)));
    api.EnableVertexAttribArray(kAttribTexCoord);
    api.VertexAttribPointer(kAttribTexCoord, 2, kGlFloat, 0, kVertexStride,
                            attribOffset(offsetof(CocosVertex, u)));

    api.DrawArrays(kGlTriangles, 0, static_cast<GlSizei>(m_vertices.size()));

    bool ok = checkGl("SHADOW DRAW", error);

    if (manageState) {
        restoreState();
        // A restore that itself produced a GL error is reported, because the
        // caller then knows the game's state may not be what it left behind.
        if (ok) ok = checkGl("SHADOW STATE RESTORE", error);
    }
    return ok;
}

bool ShadowRenderer::renderBatch(const CocosBatchSnapshot& snapshot, std::string* error) {
    if (m_status != Status::Ready) {
        if (error) *error = statusText();
        return false;
    }
    // v0.7.8.1: a batch with no texture name cannot be drawn by this pass, with
    // or without premultiplied alpha. The previous test let a premultiplied batch
    // with texture 0 through, and it then sampled whatever unit 0 happened to
    // hold.
    if (snapshot.header.material.textureName == 0) {
        if (error) *error = "NO TEXTURE";
        ++m_stats.batchesFailed;
        return false;
    }

    if (!drawBatch(snapshot, m_targetWidth, m_targetHeight, true, true, error)) {
        ++m_stats.batchesFailed;
        return false;
    }
    ++m_stats.batchesRendered;
    m_stats.quadsRendered += snapshot.quads.size();
    return true;
}

bool ShadowRenderer::drawToCurrentTarget(const CocosBatchSnapshot& snapshot, std::string* error) {
    if (m_status != Status::Ready) {
        if (error) *error = statusText();
        return false;
    }
    if (!drawBatch(snapshot, 0, 0, false, true, error)) {
        ++m_stats.batchesFailed;
        return false;
    }
    ++m_stats.batchesRendered;
    m_stats.quadsRendered += snapshot.quads.size();
    return true;
}

bool ShadowRenderer::runSelfTest(std::string* error) {
    if (m_status != Status::Ready) {
        if (error) *error = statusText();
        return false;
    }
    ++m_stats.selfTests;
    if (!ensureResources(error)) return false;
    if (!captureState()) {
        if (error) *error = "GL STATE CAPTURE FAILED";
        return false;
    }

    const GlesApi& api = m_api;

    // A quad that covers the middle half of the target, in clip space, with a
    // 1x1 white texture and opaque white vertex colour. Expected output: white
    // where the quad is, the clear colour where it is not.
    CocosBatchSnapshot probe;
    probe.header.activeQuads = 1;
    probe.header.atlasCapacity = 1;
    probe.header.material.textureName = m_whiteTexture;
    probe.header.material.textureWidth = 1;
    probe.header.material.textureHeight = 1;
    probe.header.material.blend = CocosBlendState{static_cast<uint32_t>(kGlOne),
                                                  static_cast<uint32_t>(kGlOneMinusSrcAlpha),
                                                  static_cast<uint32_t>(kGlFuncAdd)};

    CocosQuad quad;
    quad.tl = CocosVertex{-0.5f, 0.5f, 0.0f, 255, 255, 255, 255, 0.f, 0.f};
    quad.bl = CocosVertex{-0.5f, -0.5f, 0.0f, 255, 255, 255, 255, 0.f, 1.f};
    quad.tr = CocosVertex{0.5f, 0.5f, 0.0f, 255, 255, 255, 255, 1.f, 0.f};
    quad.br = CocosVertex{0.5f, -0.5f, 0.0f, 255, 255, 255, 255, 1.f, 1.f};
    probe.quads.assign(1, quad);
    probe.valid = true;
    probe.boundsFinite = true;

    api.BindFramebuffer(kGlFramebuffer, m_framebuffer);
    api.Viewport(0, 0, m_targetWidth, m_targetHeight);
    api.ClearColor(0.f, 0.f, 0.f, 0.f);
    api.Clear(kGlColorBufferBit);


    // The state captured above belongs to this function, so the draw must not
    // capture or restore it a second time.
    const bool drew = drawBatch(probe, m_targetWidth, m_targetHeight, true, false, error);

    bool passed = false;
    std::string failure;
    if (!drew) {
        failure = m_lastError.empty() ? "SELF TEST DRAW FAILED" : m_lastError;
    } else {
        // One bounded wait, then one read: this is a diagnostic, not a frame.
        GlSyncPtr fence = api.FenceSync(kGlSyncGpuCommandsComplete, 0);
        if (fence != nullptr) {
            api.ClientWaitSync(fence, kGlSyncFlushCommandsBit, kShadowFenceWaitNs);
            api.DeleteSync(fence);
        }

        unsigned char centre[4] = {0, 0, 0, 0};
        unsigned char corner[4] = {0, 0, 0, 0};
        api.ReadPixels(m_targetWidth / 2, m_targetHeight / 2, 1, 1, kGlRgba, kGlUnsignedByte,
                       centre);
        api.ReadPixels(2, 2, 1, 1, kGlRgba, kGlUnsignedByte, corner);

        // v0.7.8.1: the diagnostic's OWN calls are checked too. Before this, an
        // error raised by the fence or the readback was reported by whatever ran
        // next, which made it look like a draw failure.
        std::string readError;
        const bool readbackClean = checkGl("SELF TEST READBACK", &readError);

        const bool centreWhite = centre[0] > 250 && centre[1] > 250 && centre[2] > 250 &&
                                 centre[3] > 250;
        const bool cornerClear = corner[0] == 0 && corner[1] == 0 && corner[2] == 0 &&
                                 corner[3] == 0;
        passed = readbackClean && centreWhite && cornerClear;
        if (!readbackClean) {
            failure = readError;
        } else if (!centreWhite) {
            failure = "CENTRE PIXEL NOT WHITE (rgba " + std::to_string(centre[0]) + "," +
                      std::to_string(centre[1]) + "," + std::to_string(centre[2]) + "," +
                      std::to_string(centre[3]) + ")";
        } else if (!cornerClear) {
            failure = "CORNER PIXEL NOT CLEAR (rgba " + std::to_string(corner[0]) + "," +
                      std::to_string(corner[1]) + "," + std::to_string(corner[2]) + "," +
                      std::to_string(corner[3]) + ")";
        }
    }

    restoreState();
    if (passed) {
        // The restore is part of the diagnostic: if it raised an error, the
        // caller must know the game's state may not be what it left behind.
        std::string restoreError;
        if (!checkGl("SELF TEST RESTORE", &restoreError)) {
            passed = false;
            failure = restoreError;
        }
    }

    if (!passed) {
        m_lastError = failure;
        if (error) *error = failure;
        return false;
    }
    ++m_stats.selfTestPasses;
    if (error) error->clear();
    return true;
}

} // namespace renderer
} // namespace fleetapex
