/**
 * FLEET APEX v0.7.8 - GLES entry-point table
 *
 * The backend never includes a GL header and never calls a GL symbol directly.
 * It receives a table of resolved entry points. Three consequences:
 *
 *   - the whole backend compiles on a host compiler with no GL library and no
 *     phone SDK, so its logic is unit-tested against a mock driver;
 *   - on Android the platform layer fills the table from eglGetProcAddress;
 *   - a missing entry point is a NULL the backend can SEE, so "the driver
 *     advertises compute" is never confused with "the function exists".
 *
 * Only the GLES 3.1 core subset that the pipeline needs is present.
 */

#ifndef FLEET_APEX_GLES_API_H
#define FLEET_APEX_GLES_API_H

#include <cstddef>
#include <cstdint>

namespace fleetapex {
namespace renderer {

using GlEnum = unsigned int;
using GlUint = unsigned int;
using GlInt = int;
using GlSizei = int;
using GlBitfield = unsigned int;
using GlBoolean = unsigned char;
using GlChar = char;
using GlIntptr = long long;
using GlSizeiptr = long long;
using GlSyncPtr = void*;
using GlUint64 = std::uint64_t;

// Minimal GLES 3.1 tokens. Values are from the Khronos registry.
constexpr GlEnum kGlNoError = 0;
constexpr GlEnum kGlVertexShader = 0x8B31;
constexpr GlEnum kGlFragmentShader = 0x8B30;
constexpr GlEnum kGlComputeShader = 0x91B9;
constexpr GlEnum kGlCompileStatus = 0x8B81;
constexpr GlEnum kGlLinkStatus = 0x8B82;
constexpr GlEnum kGlInfoLogLength = 0x8B84;
constexpr GlEnum kGlArrayBuffer = 0x8892;
constexpr GlEnum kGlShaderStorageBuffer = 0x90D2;
constexpr GlEnum kGlStaticDraw = 0x88E4;
constexpr GlEnum kGlDynamicDraw = 0x88E8;
constexpr GlEnum kGlShaderStorageBarrierBit = 0x00002000;
constexpr GlEnum kGlVertexAttribArrayBarrierBit = 0x00000001;
constexpr GlEnum kGlCommandBarrierBit = 0x00000040;
constexpr GlEnum kGlSyncGpuCommandsComplete = 0x9117;
constexpr GlEnum kGlAlreadySignaled = 0x911A;
constexpr GlEnum kGlConditionSatisfied = 0x911C;
constexpr GlEnum kGlSyncFlushCommandsBit = 0x00000001;
constexpr GlEnum kGlTriangles = 0x0004;
constexpr GlEnum kGlFloat = 0x1406;
constexpr GlEnum kGlBlend = 0x0BE2;
constexpr GlEnum kGlSrcAlpha = 0x0302;
constexpr GlEnum kGlOneMinusSrcAlpha = 0x0303;
constexpr GlEnum kGlOne = 1;
constexpr GlEnum kGlFuncAdd = 0x8006;
constexpr GlEnum kGlTexture0 = 0x84C0;
constexpr GlEnum kGlTexture2D = 0x0DE1;
constexpr GlEnum kGlTextureBinding2D = 0x8069;
constexpr GlEnum kGlMaxComputeWorkGroupCount = 0x91BE;
constexpr GlEnum kGlMaxComputeWorkGroupSize = 0x91BF;
constexpr GlEnum kGlMaxComputeWorkGroupInvocations = 0x90EB;
constexpr GlEnum kGlMaxShaderStorageBufferBindings = 0x90DD;
constexpr GlEnum kGlMaxShaderStorageBlockSize = 0x90DE;
/// v0.7.8.1: these three were wrong before this revision. `0x90D6` is the
/// VERTEX-stage block count, not the compute one, and `0x90D7` is the geometry
/// stage count, not a buffer binding. Values re-checked against the Khronos
/// `GLES3/gl31.h` header (registry, checked 2026-12-10).
constexpr GlEnum kGlMaxVertexShaderStorageBlocks = 0x90D6;
constexpr GlEnum kGlMaxFragmentShaderStorageBlocks = 0x90DA;
constexpr GlEnum kGlMaxComputeShaderStorageBlocks = 0x90DB;
constexpr GlEnum kGlMaxCombinedShaderStorageBlocks = 0x90DC;
constexpr GlEnum kGlCurrentProgram = 0x8B8D;
constexpr GlEnum kGlBlendSrcRgb = 0x80C9;
constexpr GlEnum kGlBlendDstRgb = 0x80C8;
constexpr GlEnum kGlBlendSrcAlpha = 0x80CB;
constexpr GlEnum kGlBlendDstAlpha = 0x80CA;
constexpr GlEnum kGlBlendEquationRgb = 0x8009;
/// v0.7.8.1: this was 0x800A before this revision, which is GL_FUNC_SUBTRACT and
/// not a blend-equation query. glGetIntegerv rejected it, so the shadow pass
/// restored the game's blend equation with a garbage value. Re-checked against
/// Khronos GLES3/gl31.h: GL_BLEND_EQUATION_ALPHA is 0x883D.
constexpr GlEnum kGlBlendEquationAlpha = 0x883D;

// Context-query tokens for the runtime diagnostic. Values are from the
// Khronos registry; they are only read, never used to change state.
constexpr GlEnum kGlVendor = 0x1F00;
constexpr GlEnum kGlRenderer = 0x1F01;
constexpr GlEnum kGlVersion = 0x1F02;
constexpr GlEnum kGlExtensions = 0x1F03;
constexpr GlEnum kGlShadingLanguageVersion = 0x8B8C;
constexpr GlEnum kGlNumExtensions = 0x821D;
constexpr GlEnum kGlMajorVersion = 0x821B;
constexpr GlEnum kGlMinorVersion = 0x821C;
constexpr GlEnum kGlMaxTextureSize = 0x0D33;
constexpr GlEnum kGlMaxVertexAttribs = 0x8869;
constexpr GlEnum kGlMaxVertexTextureImageUnits = 0x8B4C;
constexpr GlEnum kGlMaxSamples = 0x8D57;
constexpr GlEnum kGlShaderStorageBufferBinding = 0x90D3;
constexpr GlEnum kGlVertexArrayBinding = 0x85B5;
/// v0.7.8.1 readback tokens. GL_COPY_READ_BUFFER and the map bits are GLES 3.0
/// core, so a compute-capable GLES 3.1 device can always use them. This matters
/// because glGetBufferSubData is ES 3.2 ONLY - it is absent from ES 3.1, which is
/// the floor this renderer claims.
constexpr GlEnum kGlCopyReadBuffer = 0x8F36;
constexpr GlBitfield kGlMapReadBit = 0x0001;
/// GL_UNSIGNED_INT for GetBufferSubData on a uvec buffer.
constexpr GlEnum kGlUnsignedInt = 0x1405;

// --- shadow renderer tokens (Phase 4) --------------------------------------
// Values are from the Khronos registry. They are used to name the GL calls the
// offscreen pass makes; none of them describes a device capability.
constexpr GlEnum kGlFramebuffer = 0x8D40;
constexpr GlEnum kGlFramebufferBinding = 0x8CA6;
constexpr GlEnum kGlColorAttachment0 = 0x8CE0;
constexpr GlEnum kGlFramebufferComplete = 0x8CD5;
constexpr GlEnum kGlTextureMinFilter = 0x2801;
constexpr GlEnum kGlTextureMagFilter = 0x2800;
constexpr GlEnum kGlTextureWrapS = 0x2802;
constexpr GlEnum kGlTextureWrapT = 0x2803;
constexpr GlEnum kGlNearest = 0x2600;
constexpr GlEnum kGlLinear = 0x2601;
constexpr GlEnum kGlClampToEdge = 0x812F;
constexpr GlEnum kGlRgba = 0x1908;
constexpr GlEnum kGlUnsignedByte = 0x1401;
constexpr GlEnum kGlViewportToken = 0x0BA2;
constexpr GlEnum kGlScissorBox = 0x0C10;
constexpr GlEnum kGlActiveTextureToken = 0x84E0;
constexpr GlEnum kGlArrayBufferBinding = 0x8894;
constexpr GlEnum kGlModelViewMatrix = 0x0BA6;
constexpr GlEnum kGlProjectionMatrix = 0x0BA7;
constexpr GlEnum kGlCullFace = 0x0B44;
constexpr GlEnum kGlDepthTest = 0x0B71;
constexpr GlEnum kGlScissorTest = 0x0C11;
constexpr GlEnum kGlColorBufferBit = 0x00004000;
constexpr GlEnum kGlUnsignedShort = 0x1403;

struct GlesApi {
    void* user = nullptr;

    const GlChar* (*GetString)(GlEnum) = nullptr;
    /// GLES 3.0 indexed extension query. Optional: the probe falls back to
    /// glGetString(GL_EXTENSIONS) when the loader cannot resolve it.
    const GlChar* (*GetStringi)(GlEnum, GlUint) = nullptr;
    void (*GetIntegerv)(GlEnum, GlInt*) = nullptr;
    GlEnum (*GetError)() = nullptr;
    /// Diagnostic-only readback of the dispatch test's output buffer. The
    /// renderer's frame path never calls it.
    void (*GetBufferSubData)(GlEnum, GlIntptr, GlSizeiptr, void*) = nullptr;
    /// Indexed limit query. GL_MAX_COMPUTE_WORK_GROUP_COUNT and
    /// GL_MAX_COMPUTE_WORK_GROUP_SIZE are INDEXED enums: asking for them with a
    /// plain query is GL_INVALID_ENUM, which is how v0.7.8 read zero for both.
    void (*GetIntegeri_v)(GlEnum, GlUint, GlInt*) = nullptr;
    /// ES 3.0 buffer readback, used by the diagnostic dispatch test when
    /// available. Preferred over glGetBufferSubData, which needs ES 3.2.
    void* (*MapBufferRange)(GlEnum, GlIntptr, GlSizeiptr, GlBitfield) = nullptr;
    GlBoolean (*UnmapBuffer)(GlEnum) = nullptr;

    GlUint (*CreateShader)(GlEnum) = nullptr;
    void (*ShaderSource)(GlUint, GlSizei, const GlChar* const*, const GlInt*) = nullptr;
    void (*CompileShader)(GlUint) = nullptr;
    void (*GetShaderiv)(GlUint, GlEnum, GlInt*) = nullptr;
    void (*GetShaderInfoLog)(GlUint, GlSizei, GlSizei*, GlChar*) = nullptr;
    void (*DeleteShader)(GlUint) = nullptr;

    GlUint (*CreateProgram)() = nullptr;
    void (*AttachShader)(GlUint, GlUint) = nullptr;
    void (*LinkProgram)(GlUint) = nullptr;
    void (*GetProgramiv)(GlUint, GlEnum, GlInt*) = nullptr;
    void (*GetProgramInfoLog)(GlUint, GlSizei, GlSizei*, GlChar*) = nullptr;
    void (*UseProgram)(GlUint) = nullptr;
    void (*DeleteProgram)(GlUint) = nullptr;
    GlInt (*GetUniformLocation)(GlUint, const GlChar*) = nullptr;
    void (*Uniform1i)(GlInt, GlInt) = nullptr;
    void (*Uniform1f)(GlInt, float) = nullptr;
    void (*Uniform4f)(GlInt, float, float, float, float) = nullptr;
    void (*UniformMatrix4fv)(GlInt, GlSizei, GlBoolean, const float*) = nullptr;

    void (*GenBuffers)(GlSizei, GlUint*) = nullptr;
    void (*BindBuffer)(GlEnum, GlUint) = nullptr;
    void (*BufferData)(GlEnum, GlSizeiptr, const void*, GlEnum) = nullptr;
    void (*BufferSubData)(GlEnum, GlIntptr, GlSizeiptr, const void*) = nullptr;
    void (*DeleteBuffers)(GlSizei, const GlUint*) = nullptr;
    void (*BindBufferBase)(GlEnum, GlUint, GlUint) = nullptr;

    void (*DispatchCompute)(GlUint, GlUint, GlUint) = nullptr;
    void (*MemoryBarrier)(GlBitfield) = nullptr;

    GlSyncPtr (*FenceSync)(GlEnum, GlBitfield) = nullptr;
    GlEnum (*ClientWaitSync)(GlSyncPtr, GlBitfield, GlUint64) = nullptr;
    void (*DeleteSync)(GlSyncPtr) = nullptr;

    void (*GenVertexArrays)(GlSizei, GlUint*) = nullptr;
    void (*BindVertexArray)(GlUint) = nullptr;
    void (*DeleteVertexArrays)(GlSizei, const GlUint*) = nullptr;
    void (*EnableVertexAttribArray)(GlUint) = nullptr;
    void (*DisableVertexAttribArray)(GlUint) = nullptr;
    void (*VertexAttribPointer)(GlUint, GlInt, GlEnum, GlBoolean, GlSizei, const void*) = nullptr;
    /// GLES 3.0 core. Needed by the portable draw path, which feeds the
    /// compacted sprite records through instanced vertex attributes instead of
    /// a vertex-stage shader storage block.
    void (*VertexAttribDivisor)(GlUint, GlUint) = nullptr;
    void (*DrawArraysInstanced)(GlEnum, GlInt, GlSizei, GlSizei) = nullptr;

    // --- shadow pass + capture helpers (Phase 4) ---------------------------
    void (*DrawArrays)(GlEnum, GlInt, GlSizei) = nullptr;
    void (*DrawElements)(GlEnum, GlSizei, GlEnum, const void*) = nullptr;
    void (*GetFloatv)(GlEnum, float*) = nullptr;

    void (*GenFramebuffers)(GlSizei, GlUint*) = nullptr;
    void (*BindFramebuffer)(GlEnum, GlUint) = nullptr;
    void (*FramebufferTexture2D)(GlEnum, GlEnum, GlEnum, GlUint, GlInt) = nullptr;
    GlEnum (*CheckFramebufferStatus)(GlEnum) = nullptr;
    void (*DeleteFramebuffers)(GlSizei, const GlUint*) = nullptr;

    void (*GenTextures)(GlSizei, GlUint*) = nullptr;
    void (*DeleteTextures)(GlSizei, const GlUint*) = nullptr;
    void (*TexImage2D)(GlEnum, GlInt, GlInt, GlSizei, GlSizei, GlInt, GlEnum, GlEnum,
                       const void*) = nullptr;
    void (*TexParameteri)(GlEnum, GlEnum, GlInt) = nullptr;

    void (*Viewport)(GlInt, GlInt, GlSizei, GlSizei) = nullptr;
    void (*Scissor)(GlInt, GlInt, GlSizei, GlSizei) = nullptr;
    void (*BlendFuncSeparate)(GlEnum, GlEnum, GlEnum, GlEnum) = nullptr;
    void (*BlendEquationSeparate)(GlEnum, GlEnum) = nullptr;
    void (*ReadPixels)(GlInt, GlInt, GlSizei, GlSizei, GlEnum, GlEnum, void*) = nullptr;
    void (*Clear)(GlBitfield) = nullptr;
    void (*ClearColor)(float, float, float, float) = nullptr;

    void (*ActiveTexture)(GlEnum) = nullptr;
    void (*BindTexture)(GlEnum, GlUint) = nullptr;
    void (*BlendFunc)(GlEnum, GlEnum) = nullptr;
    void (*BlendEquation)(GlEnum) = nullptr;
    void (*Enable)(GlEnum) = nullptr;
    void (*Disable)(GlEnum) = nullptr;
    GlBoolean (*IsEnabled)(GlEnum) = nullptr;

    /// True when every entry point this backend needs is non-null.
    bool completeForCompute() const;
    /// True when every entry point the runtime DIAGNOSTIC needs is non-null.
    /// This is a superset of `completeForCompute()`: it also needs the
    /// diagnostic readback.
    bool completeForDiagnostics() const;

    /// True when every entry point the SHADOW pass needs is non-null. It is a
    /// GLES 3.0-level draw path, not a compute path.
    bool completeForShadow() const;

    /// True when the PORTABLE draw path is complete. That path reads the
    /// compacted records through per-instance vertex attributes, so it needs no
    /// vertex-stage shader storage block. Every Mali driver reports zero
    /// vertex-stage blocks, so this is the draw path the reference phone needs.
    bool completeForVertexAttributeDraw() const;
};

/// A platform layer fills this from eglGetProcAddress / the GL loader. It is
/// declared here so the runtime probe and the backend share one definition.
GlesApi makeEmptyGlesApi();

} // namespace renderer
} // namespace fleetapex

#endif // FLEET_APEX_GLES_API_H
