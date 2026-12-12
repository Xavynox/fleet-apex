#include "Engine/Renderer/GlesApi.h"

namespace fleetapex {
namespace renderer {

bool GlesApi::completeForCompute() const {
    return GetString && GetIntegerv && GetError && CreateShader && ShaderSource &&
           CompileShader && GetShaderiv && GetShaderInfoLog && DeleteShader &&
           CreateProgram && AttachShader && LinkProgram && GetProgramiv &&
           GetProgramInfoLog && UseProgram && DeleteProgram && GetUniformLocation &&
           Uniform1i && Uniform1f && Uniform4f && UniformMatrix4fv && GenBuffers && BindBuffer &&
           BufferData && BufferSubData && DeleteBuffers && BindBufferBase &&
           DispatchCompute && MemoryBarrier && FenceSync && ClientWaitSync &&
           DeleteSync && GenVertexArrays && BindVertexArray && DeleteVertexArrays &&
           DrawArraysInstanced && ActiveTexture && BindTexture && BlendFunc &&
           BlendEquation && Enable && Disable && IsEnabled;
}

bool GlesApi::completeForDiagnostics() const {
    // The dispatch test needs ONE readback path. Mapping is preferred because it
    // is GLES 3.0 core; the ES 3.2-only GetBufferSubData is the fallback.
    const bool canReadBack = (MapBufferRange != nullptr && UnmapBuffer != nullptr) ||
                             GetBufferSubData != nullptr;
    return completeForCompute() && canReadBack;
}

bool GlesApi::completeForShadow() const {
    // A vertex draw, a framebuffer, a texture and the state save/restore path.
    // BlendEquationSeparate and BlendFuncSeparate are optional: the renderer
    // falls back to BlendEquation/BlendFunc for the restore.
    return GetIntegerv && GetError && GetFloatv && CreateShader && ShaderSource &&
           CompileShader && GetShaderiv && GetShaderInfoLog && DeleteShader &&
           CreateProgram && AttachShader && LinkProgram && GetProgramiv &&
           GetProgramInfoLog && UseProgram && DeleteProgram && GetUniformLocation &&
           Uniform1i && UniformMatrix4fv && GenBuffers && BindBuffer && BufferData &&
           BufferSubData && DeleteBuffers && DrawArrays && EnableVertexAttribArray &&
           VertexAttribPointer && GenVertexArrays && BindVertexArray && DeleteVertexArrays &&
           GenFramebuffers && BindFramebuffer && FramebufferTexture2D &&
           CheckFramebufferStatus && DeleteFramebuffers && GenTextures && DeleteTextures &&
           TexImage2D && TexParameteri && Viewport && Scissor && ActiveTexture &&
           BindTexture && BlendFunc && BlendEquation && Enable && Disable && IsEnabled &&
           Clear && ClearColor && ReadPixels;
}

bool GlesApi::completeForVertexAttributeDraw() const {
    return GetIntegerv && GetError && BindBuffer && BindVertexArray &&
           EnableVertexAttribArray && DisableVertexAttribArray && VertexAttribPointer &&
           VertexAttribDivisor && DrawArraysInstanced && UseProgram && UniformMatrix4fv &&
           BindTexture && BlendFunc && BlendEquation && Enable && Disable && IsEnabled &&
           ActiveTexture;
}

GlesApi makeEmptyGlesApi() { return GlesApi(); }

} // namespace renderer
} // namespace fleetapex
