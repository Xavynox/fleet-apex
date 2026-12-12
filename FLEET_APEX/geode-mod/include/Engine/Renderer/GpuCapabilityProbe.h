/**
 * FLEET APEX v0.7.8 - GPU capability probe (pure analysis)
 *
 * The probe is split in two:
 *
 *   1. THIS file: a pure analyser. It takes the strings the driver reports, the
 *      set of entry points that were actually resolved, and the queried limits,
 *      and produces a capability record plus a tier. It is fully host-testable,
 *      so every rule ("GLES 2 => no compute", "3.0 => no compute", "3.1 with
 *      every function and a SSBO binding => compute") has a test.
 *   2. `GlesDiagnostics.h` / `PlatformGlesRuntime.cpp`: the runtime part that
 *      asks the game's own context on the render thread for these values, then
 *      compiles the renderer's programs and runs one bounded dispatch test. It
 *      never creates a context and never blocks a frame.
 *
 * A Mali-G52 name is NOT evidence of a compute-capable game context. Only the
 * resolved version, the resolved functions and the compiled program decide.
 */

#ifndef FLEET_APEX_GPU_CAPABILITY_PROBE_H
#define FLEET_APEX_GPU_CAPABILITY_PROBE_H

#include "RenderTypes.h"

#include <string>

namespace fleetapex {
namespace renderer {

struct GlesContextStrings {
    std::string vendor;
    std::string renderer;
    std::string version;
    std::string shadingLanguage;
    std::string extensions;   // space-separated extension list
};

struct GlesComputeLimits {
    int maxWorkGroupCount[3] = {0, 0, 0};
    int maxWorkGroupSize[3] = {0, 0, 0};
    int maxWorkGroupInvocations = 0;
    int maxShaderStorageBufferBindings = 0;
    int maxShaderStorageBlockSize = 0;
    int maxComputeShaderStorageBlocks = 0;
    int maxCombinedShaderStorageBlocks = 0;
    /// v0.7.8.1: stage-specific block counts. A driver may report compute
    /// blocks and ZERO vertex-stage blocks (every Mali driver does), and the
    /// draw shader needs a vertex-stage block. -1 means "not queried", so a
    /// caller that cannot read it is not treated as a refusal.
    int maxVertexShaderStorageBlocks = -1;
    int maxFragmentShaderStorageBlocks = -1;
};

/// Which required entry points were actually resolved. A version string that
/// promises compute is not enough: the function pointer must exist too.
struct GlesFunctionPresence {
    bool dispatchCompute = false;
    bool shaderStorageBuffers = false;   // BindBufferBase + BufferSubData path
    bool memoryBarrier = false;
    bool fenceSync = false;              // FenceSync + ClientWaitSync
    bool instancedDraw = false;
    /// VertexAttribDivisor + VertexAttribPointer + EnableVertexAttribArray.
    /// Together with `instancedDraw` this is the portable draw path: the draw
    /// shader reads its per-sprite record from vertex attributes, so it needs
    /// no vertex-stage shader storage block (Mali reports zero of those).
    bool instancedAttributes = false;
    bool indirectDraw = false;           // DrawArraysIndirect
    bool multiDrawIndirect = false;
    bool vertexArrayObjects = false;
};

struct GpuCapability {
    bool probed = false;
    bool isOpenGlEs = false;
    int major = 0;
    int minor = 0;

    bool computeShaders = false;
    bool shaderStorageBuffers = false;
    bool memoryBarrier = false;
    bool fences = false;
    bool instancedDraw = false;
    bool indirectDraw = false;
    bool multiDrawIndirect = false;
    bool timerQueries = false;
    /// True when the vertex stage may read a shader storage block. The draw
    /// shader needs one, so this is part of the compute-path decision.
    bool vertexStageStorageBlocks = false;
    /// True when the backend draws with per-instance vertex attributes because
    /// the vertex stage has no shader storage block. This is the reference
    /// phone's path: MALI REPORTS 0 VERTEX-STAGE BLOCKS.
    bool vertexAttributeDraw = false;

    GlesComputeLimits limits;
    GlesContextStrings strings;

    /// Empty when compute is usable. Otherwise the exact reason, so no layer
    /// paraphrases it.
    std::string blockedReason;

    /// Draw strategy that the backend may use without CPU readback.
    enum class DrawStrategy : uint8_t {
        None = 0,
        /// glDrawArraysIndirect against a GPU-written command buffer.
        Indirect,
        /// Instanced draw with a CPU-known upper bound; the vertex shader
        /// collapses instances at or past the GPU-written count.
        InstancedCollapse,
        /// Instanced draw whose per-sprite record arrives through vertex
        /// attributes (divisor 1), so no vertex-stage shader storage block is
        /// required. Unused tail records are zeroed by the compaction pass.
        VertexAttributes
    };
    DrawStrategy drawStrategy = DrawStrategy::None;

    bool computeUsable() const { return probed && blockedReason.empty(); }
    RendererTier tier() const;
};

class GpuCapabilityProbe {
public:
    /// Parse "OpenGL ES 3.2 v1.r32p1" or "OpenGL ES 3.0 (something)".
    static bool parseVersion(const std::string& version, bool& isGles, int& major, int& minor);

    /// Space-separated extension lookup. Exact token match, so
    /// GL_EXT_multi_draw_indirect does not match GL_EXT_multi_draw_indirect_foo.
    static bool hasExtension(const std::string& list, const char* name);

    static GpuCapability analyse(const GlesContextStrings& strings,
                                 const GlesFunctionPresence& functions,
                                 const GlesComputeLimits& limits);
};

/// One-line conclusion for the dashboard and reports. Never says a compute
/// path works unless `computeUsable()` is true.
const char* capabilityConclusion(const GpuCapability& capability);

} // namespace renderer
} // namespace fleetapex

#endif // FLEET_APEX_GPU_CAPABILITY_PROBE_H
