#include "Engine/Renderer/GpuCapabilityProbe.h"

#include <cctype>
#include <cstdio>

namespace fleetapex {
namespace renderer {

RendererTier GpuCapability::tier() const {
    if (!computeUsable()) {
        // A probed, non-compute context can still run the CPU custom renderer;
        // an unprobed context is vanilla.
        return probed ? RendererTier::CpuCustom : RendererTier::Vanilla;
    }
    return multiDrawIndirect ? RendererTier::Extended : RendererTier::Gles31Compute;
}

bool GpuCapabilityProbe::parseVersion(const std::string& version, bool& isGles,
                                      int& major, int& minor) {
    isGles = false;
    major = 0;
    minor = 0;

    std::string lower;
    lower.reserve(version.size());
    for (char c : version) {
        lower.push_back(static_cast<char>(std::tolower(static_cast<unsigned char>(c))));
    }

    const size_t es = lower.find("opengl es");
    if (es != std::string::npos) {
        isGles = true;
        size_t i = es + 9;   // strlen("opengl es")
        while (i < lower.size() && !std::isdigit(static_cast<unsigned char>(lower[i]))) ++i;
        int parsedMajor = 0;
        int parsedMinor = 0;
        if (std::sscanf(lower.c_str() + i, "%d.%d", &parsedMajor, &parsedMinor) != 2) {
            return false;
        }
        major = parsedMajor;
        minor = parsedMinor;
        return true;
    }

    // "OpenGL 4.3 ..." style desktop string: recognised so the analyser can say
    // that it is not an ES context rather than guessing a version.
    const size_t gl = lower.find("opengl");
    if (gl != std::string::npos) {
        size_t i = gl + 6;
        while (i < lower.size() && !std::isdigit(static_cast<unsigned char>(lower[i]))) ++i;
        int parsedMajor = 0;
        int parsedMinor = 0;
        if (std::sscanf(lower.c_str() + i, "%d.%d", &parsedMajor, &parsedMinor) == 2) {
            major = parsedMajor;
            minor = parsedMinor;
        }
        return true;
    }
    return false;
}

bool GpuCapabilityProbe::hasExtension(const std::string& list, const char* name) {
    if (name == nullptr || *name == '\0' || list.empty()) return false;
    const size_t nameLength = std::char_traits<char>::length(name);
    size_t i = 0;
    while (i < list.size()) {
        while (i < list.size() &&
               !std::isalnum(static_cast<unsigned char>(list[i])) && list[i] != '_') {
            ++i;
        }
        const size_t start = i;
        while (i < list.size() &&
               (std::isalnum(static_cast<unsigned char>(list[i])) || list[i] == '_')) {
            ++i;
        }
        if (i - start == nameLength &&
            list.compare(start, nameLength, name) == 0) {
            return true;
        }
    }
    return false;
}

GpuCapability GpuCapabilityProbe::analyse(const GlesContextStrings& strings,
                                          const GlesFunctionPresence& functions,
                                          const GlesComputeLimits& limits) {
    GpuCapability cap;
    cap.probed = true;
    cap.strings = strings;
    cap.limits = limits;

    cap.isOpenGlEs = false;
    if (!parseVersion(strings.version, cap.isOpenGlEs, cap.major, cap.minor)) {
        cap.blockedReason = "GRAPHICS VERSION STRING NOT RECOGNISED";
        return cap;
    }
    if (!cap.isOpenGlEs) {
        // The portable backend in this build is GLES 3.1. A desktop context is
        // reported honestly as unavailable rather than being half-supported.
        cap.blockedReason = "ACTIVE CONTEXT IS NOT OPENGL ES - DESKTOP COMPUTE BACKEND NOT IMPLEMENTED";
        return cap;
    }

    const bool es31 = cap.major > 3 || (cap.major == 3 && cap.minor >= 1);
    cap.computeShaders = es31 && functions.dispatchCompute;
    cap.shaderStorageBuffers = es31 && functions.shaderStorageBuffers &&
                               limits.maxShaderStorageBufferBindings > 0;
    cap.memoryBarrier = es31 && functions.memoryBarrier;
    cap.fences = es31 && functions.fenceSync;
    cap.vertexStageStorageBlocks = limits.maxVertexShaderStorageBlocks > 0;
    cap.instancedDraw = functions.instancedDraw;
    cap.indirectDraw = functions.indirectDraw &&
                       hasExtension(strings.extensions, "GL_EXT_multi_draw_indirect");
    cap.multiDrawIndirect = functions.multiDrawIndirect &&
                            hasExtension(strings.extensions, "GL_EXT_multi_draw_indirect");
    cap.timerQueries = hasExtension(strings.extensions, "GL_EXT_disjoint_timer_query");

    if (!es31) {
        char buffer[96];
        std::snprintf(buffer, sizeof(buffer),
                      "ACTIVE CONTEXT IS OPENGL ES %d.%d - NO COMPUTE STAGE", cap.major,
                      cap.minor);
        cap.blockedReason = buffer;
        return cap;
    }
    if (!functions.dispatchCompute) {
        cap.blockedReason = "REQUIRED COMPUTE ENTRY POINT MISSING: glDispatchCompute";
        return cap;
    }
    if (!functions.shaderStorageBuffers || limits.maxShaderStorageBufferBindings <= 0) {
        cap.blockedReason = "SHADER STORAGE BUFFERS UNSUPPORTED BY ACTIVE CONTEXT";
        return cap;
    }
    // v0.7.8.1: the draw path is chosen from what the driver reports, not from
    // the GPU name. GLES 3.1 makes vertex-stage shader storage blocks optional,
    // and every Mali driver reports 0 of them (the reference phone is a
    // Mali-G52). Two draw paths exist:
    //   - vertex-stage SSBO: the vertex shader reads the compacted records;
    //   - instanced vertex attributes: the same records arrive through vertex
    //     attribute arrays with divisor 1, so the vertex stage needs no block.
    // `-1` means the caller did not query the limit: that is an unknown input,
    // not a refusal, so the SSBO path is kept and the program's own compile
    // result stays the authority.
    const bool noVertexStorageBlocks = limits.maxVertexShaderStorageBlocks == 0;
    if (noVertexStorageBlocks &&
        !(functions.instancedDraw && functions.instancedAttributes)) {
        cap.blockedReason =
            "DRIVER REPORTS 0 VERTEX-STAGE STORAGE BLOCKS AND NO INSTANCED-ATTRIBUTE DRAW PATH";
        return cap;
    }
    if (!functions.memoryBarrier) {
        cap.blockedReason = "REQUIRED COMPUTE ENTRY POINT MISSING: glMemoryBarrier";
        return cap;
    }
    if (!functions.fenceSync) {
        cap.blockedReason = "REQUIRED SYNC ENTRY POINT MISSING: glFenceSync";
        return cap;
    }
    if (limits.maxWorkGroupInvocations <= 0) {
        cap.blockedReason = "DRIVER REPORTS NO COMPUTE WORK-GROUP LIMIT";
        return cap;
    }
    if (cap.indirectDraw) {
        cap.drawStrategy = GpuCapability::DrawStrategy::Indirect;
    } else if (cap.instancedDraw) {
        cap.drawStrategy = GpuCapability::DrawStrategy::InstancedCollapse;
    } else {
        cap.blockedReason = "NO SUPPORTED INSTANCED DRAW PATH";
        return cap;
    }
    if (noVertexStorageBlocks) {
        cap.vertexAttributeDraw = true;
        cap.drawStrategy = GpuCapability::DrawStrategy::VertexAttributes;
    }
    cap.blockedReason.clear();
    return cap;
}

const char* capabilityConclusion(const GpuCapability& capability) {
    if (!capability.probed) return "GPU CONTEXT NOT PROBED";
    if (!capability.computeUsable()) {
        if (!capability.isOpenGlEs) return "GPU COMPUTE UNAVAILABLE: NOT AN OPENGL ES CONTEXT";
        if (capability.major < 3 || (capability.major == 3 && capability.minor < 1)) {
            return "GPU COMPUTE UNAVAILABLE: CONTEXT BELOW OPENGL ES 3.1";
        }
        return "GPU COMPUTE UNAVAILABLE: REQUIRED FEATURE OR ENTRY POINT MISSING";
    }
    if (capability.drawStrategy == GpuCapability::DrawStrategy::Indirect) {
        return "GLES 3.1 COMPUTE READY: INDIRECT DRAW AVAILABLE";
    }
    if (capability.drawStrategy == GpuCapability::DrawStrategy::VertexAttributes) {
        return "GLES 3.1 COMPUTE READY: INSTANCED-ATTRIBUTE DRAW (NO VERTEX-STAGE SSBO)";
    }
    return "GLES 3.1 COMPUTE READY: INSTANCED-COLLAPSE DRAW";
}

} // namespace renderer
} // namespace fleetapex
