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

GlesApi makeEmptyGlesApi() { return GlesApi(); }

} // namespace renderer
} // namespace fleetapex
