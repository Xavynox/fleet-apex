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
constexpr GlEnum kGlMaxComputeShaderStorageBlocks = 0x90D6;
constexpr GlEnum kGlMaxCombinedShaderStorageBlocks = 0x90DC;
constexpr GlEnum kGlCurrentProgram = 0x8B8D;
constexpr GlEnum kGlBlendSrcRgb = 0x80C9;
constexpr GlEnum kGlBlendDstRgb = 0x80C8;
constexpr GlEnum kGlBlendSrcAlpha = 0x80CB;
constexpr GlEnum kGlBlendDstAlpha = 0x80CA;
constexpr GlEnum kGlBlendEquationRgb = 0x8009;
constexpr GlEnum kGlBlendEquationAlpha = 0x800A;

struct GlesApi {
    void* user = nullptr;

    const GlChar* (*GetString)(GlEnum) = nullptr;
    void (*GetIntegerv)(GlEnum, GlInt*) = nullptr;
    GlEnum (*GetError)() = nullptr;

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
    void (*VertexAttribPointer)(GlUint, GlInt, GlEnum, GlBoolean, GlSizei, const void*) = nullptr;
    void (*DrawArraysInstanced)(GlEnum, GlInt, GlSizei, GlSizei) = nullptr;

    void (*ActiveTexture)(GlEnum) = nullptr;
    void (*BindTexture)(GlEnum, GlUint) = nullptr;
    void (*BlendFunc)(GlEnum, GlEnum) = nullptr;
    void (*BlendEquation)(GlEnum) = nullptr;
    void (*Enable)(GlEnum) = nullptr;
    void (*Disable)(GlEnum) = nullptr;
    GlBoolean (*IsEnabled)(GlEnum) = nullptr;

    /// True when every entry point this backend needs is non-null.
    bool completeForCompute() const;
};

/// A platform layer fills this from eglGetProcAddress / the GL loader. It is
/// declared here so the runtime probe and the backend share one definition.
GlesApi makeEmptyGlesApi();

} // namespace renderer
} // namespace fleetapex

#endif // FLEET_APEX_GLES_API_H
