#include "Engine/Renderer/GlesComputeBackend.h"

#include <cmath>
#include <cstring>

namespace fleetapex {
namespace renderer {
namespace {

/// Shader sources are embedded so a package can never miss a resource file and
/// a lookup path cannot differ per platform. They are versioned by
/// `GlesComputeBackend::shaderVersionTag()` and must be revalidated on a real
/// driver; the host tests only verify the CPU-side contract.
const char* kTransformShader = R"GLSL(#version 310 es
precision highp float;
layout(local_size_x = 64) in;

layout(std430, binding = 0) readonly buffer Desc { float d[]; };
layout(std430, binding = 1) readonly buffer Groups { float g[]; };
layout(std430, binding = 2) readonly buffer Colors { float c[]; };
layout(std430, binding = 3) writeonly buffer Stage { vec4 s[]; };

uniform vec4 uCamera;        // minX, minY, maxX, maxY
uniform float uMargin;
uniform int uCull;           // 1 = camera is valid
uniform int uSpriteCount;

vec4 hueRotate(vec4 col, float hue, float sat, float bright) {
    float luma = dot(col.rgb, vec3(0.299, 0.587, 0.114));
    vec3 rgb = mix(vec3(luma), col.rgb, sat);
    if (hue != 0.0) {
        float a = hue * 6.2831853;
        float cs = cos(a);
        float sn = sin(a);
        mat3 m = mat3(
            0.213 + cs * 0.787 - sn * 0.213, 0.715 - cs * 0.715 - sn * 0.715, 0.072 - cs * 0.072 + sn * 0.928,
            0.213 - cs * 0.213 + sn * 0.143, 0.715 + cs * 0.285 + sn * 0.140, 0.072 - cs * 0.072 - sn * 0.283,
            0.213 - cs * 0.213 - sn * 0.787, 0.715 - cs * 0.715 + sn * 0.715, 0.072 + cs * 0.928 + sn * 0.072);
        rgb = m * rgb;
    }
    return vec4(clamp(rgb * bright, 0.0, 1.0), clamp(col.a, 0.0, 1.0));
}

void main() {
    uint i = gl_GlobalInvocationID.x;
    if (int(i) >= uSpriteCount) return;
    uint b = i * 24u;

    float sheet = d[b + 1u];
    float blend = d[b + 2u];
    float kind = d[b + 3u];
    int combo = int(d[b + 4u]);
    int baseCh = int(d[b + 5u]);
    int detailCh = int(d[b + 6u]);

    float pa = 1.0, pb = 0.0, pc = 0.0, pd = 1.0, ptx = 0.0, pty = 0.0;
    float groupOpacity = 1.0;
    vec4 groupTint = vec4(1.0);
    if (combo > 0 && combo < 4096) {
        uint gb = uint(combo) * 16u;
        pa = g[gb + 0u]; pb = g[gb + 1u]; pc = g[gb + 2u];
        pd = g[gb + 3u]; ptx = g[gb + 4u]; pty = g[gb + 5u];
        groupOpacity = g[gb + 6u];
        groupTint = vec4(g[gb + 8u], g[gb + 9u], g[gb + 10u], g[gb + 11u]);
    }

    float rot = d[b + 16u];
    float sx = d[b + 17u];
    float sy = d[b + 18u];
    float cs = cos(rot);
    float sn = sin(rot);
    float la = cs * sx, lb = sn * sx, lc = -sn * sy, ld = cs * sy;
    float ltx = d[b + 14u], lty = d[b + 15u];

    float wa = pa * la + pc * lb;
    float wb = pb * la + pd * lb;
    float wc = pa * lc + pc * ld;
    float wd = pb * lc + pd * ld;
    float wtx = pa * ltx + pc * lty + ptx;
    float wty = pb * ltx + pd * lty + pty;

    float ox = d[b + 8u], oy = d[b + 9u];
    float w = d[b + 10u], h = d[b + 11u];
    float ax = d[b + 12u], ay = d[b + 13u];
    float x0 = ox - ax * w, y0 = oy - ay * h;
    float x1 = x0 + w, y1 = y0 + h;

    vec2 c0 = vec2(wa * x0 + wc * y0 + wtx, wb * x0 + wd * y0 + wty);
    vec2 c1 = vec2(wa * x1 + wc * y0 + wtx, wb * x1 + wd * y0 + wty);
    vec2 c2 = vec2(wa * x1 + wc * y1 + wtx, wb * x1 + wd * y1 + wty);
    vec2 c3 = vec2(wa * x0 + wc * y1 + wtx, wb * x0 + wd * y1 + wty);

    float minX = min(min(c0.x, c1.x), min(c2.x, c3.x));
    float maxX = max(max(c0.x, c1.x), max(c2.x, c3.x));
    float minY = min(min(c0.y, c1.y), min(c2.y, c3.y));
    float maxY = max(max(c0.y, c1.y), max(c2.y, c3.y));

    bool vis = true;
    if (uCull == 1) {
        vis = !(maxX < uCamera.x - uMargin || minX > uCamera.z + uMargin ||
                maxY < uCamera.y - uMargin || minY > uCamera.w + uMargin);
    }

    int channel = (kind > 0.5 && kind < 1.5) ? detailCh : baseCh;
    vec4 col = vec4(1.0);
    float channelOpacity = 1.0;
    float hue = 0.0;
    float sat = 1.0;
    float bright = 1.0;
    if (channel >= 0 && channel < 256) {
        uint cb = uint(channel) * 12u;
        col = vec4(c[cb + 0u], c[cb + 1u], c[cb + 2u], c[cb + 3u]);
        channelOpacity = c[cb + 4u];
        hue = c[cb + 5u];
        sat = c[cb + 6u];
        bright = c[cb + 7u];
        col = hueRotate(col, hue, sat, bright);
    }
    if (kind > 2.5) {
        col = vec4(0.0, 0.0, 0.0, col.a);
    }
    col.a = clamp(col.a * clamp(channelOpacity, 0.0, 1.0) * clamp(groupOpacity, 0.0, 1.0),
                  0.0, 1.0);
    col.rgb = clamp(col.rgb * groupTint.rgb, 0.0, 1.0);

    uint o = i * 5u;
    s[o + 0u] = vec4(c0.x, c0.y, c1.x, c1.y);
    s[o + 1u] = vec4(c2.x, c2.y, c3.x, c3.y);
    s[o + 2u] = col;
    s[o + 3u] = vec4(d[b + 19u], d[b + 20u], d[b + 21u], d[b + 22u]);
    s[o + 4u] = vec4(vis ? 1.0 : 0.0, sheet, blend, 0.0);
}
)GLSL";

const char* kCompactShader = R"GLSL(#version 310 es
layout(local_size_x = 64) in;

layout(std430, binding = 3) readonly buffer Stage { vec4 s[]; };
layout(std430, binding = 4) writeonly buffer Visible { vec4 v[]; };
layout(std430, binding = 5) buffer Batch { uint bi[]; };

uniform int uBatchCount;

void main() {
    uint b = gl_GlobalInvocationID.x;
    if (int(b) >= uBatchCount) return;
    uint base = b * 8u;
    uint first = bi[base + 0u];
    uint count = bi[base + 1u];
    // v0.7.8.1: this variable was named `out`, which is a RESERVED keyword in
    // GLSL ES. The compact program could not compile on any driver, so pass B
    // never ran. The graphics harness found it; a mock driver cannot.
    uint dst = first;
    uint n = 0u;
    // Sequential within the batch so the compacted sequence is EXACTLY the
    // static order. Parallelism comes from batches, not from atomic order.
    for (uint i = 0u; i < count; ++i) {
        uint si = first + i;
        uint so = si * 5u;
        if (s[so + 4u].x > 0.5) {
            uint vo = dst * 4u;
            v[vo + 0u] = s[so + 0u];
            v[vo + 1u] = s[so + 1u];
            v[vo + 2u] = s[so + 2u];
            v[vo + 3u] = s[so + 3u];
            dst += 1u;
            n += 1u;
        }
    }
    bi[base + 2u] = n;
    // v0.7.8.1: clear the unused tail of the region. The portable draw path does
    // not read the GPU-written count (it cannot: the vertex stage has no shader
    // storage block on Mali), so the tail must be degenerate and transparent.
    // Zero corners collapse the triangle and alpha 0 discards the fragment.
    for (uint i = dst; i < first + count; ++i) {
        uint vo = i * 4u;
        v[vo + 0u] = vec4(0.0);
        v[vo + 1u] = vec4(0.0);
        v[vo + 2u] = vec4(0.0);
        v[vo + 3u] = vec4(0.0);
    }
}
)GLSL";

const char* kDrawVertexShader = R"GLSL(#version 310 es
layout(std430, binding = 4) readonly buffer Visible { vec4 v[]; };
layout(std430, binding = 5) readonly buffer Batch { uint bi[]; };

uniform int uBatch;
uniform mat4 uMvp;

out vec2 vUV;
out vec4 vColor;

void main() {
    uint base = uint(uBatch) * 8u;
    uint n = bi[base + 2u];
    if (uint(gl_InstanceID) >= n) {
        gl_Position = vec4(2.0, 2.0, 2.0, 1.0);
        vUV = vec2(0.0);
        vColor = vec4(0.0);
        return;
    }
    uint rec = (bi[base + 0u] + uint(gl_InstanceID)) * 4u;
    vec4 a = v[rec + 0u];
    vec4 b = v[rec + 1u];
    vec4 col = v[rec + 2u];
    vec4 t = v[rec + 3u];

    vec2 corners[4];
    corners[0] = a.xy;
    corners[1] = a.zw;
    corners[2] = b.xy;
    corners[3] = b.zw;
    int order[6] = int[6](0, 1, 2, 0, 2, 3);
    int k = order[gl_VertexID];
    gl_Position = uMvp * vec4(corners[k], 0.0, 1.0);
    vUV = vec2((k == 1 || k == 2) ? t.z : t.x, (k >= 2) ? t.w : t.y);
    vColor = col;
}
)GLSL";

/// The portable draw path. Same compacted record (four vec4 per sprite), but
/// read through per-instance vertex attributes instead of a vertex-stage shader
/// storage block. GLES 3.1 makes vertex-stage blocks optional and Mali reports
/// zero of them, so this is the draw path the reference phone needs. It reads no
/// GPU-written count: the compaction pass zeroes the unused tail instead.
const char* kDrawAttributeVertexShader = R"GLSL(#version 310 es
precision highp float;
layout(location = 0) in vec4 aCorners0;   // c0.xy, c1.xy
layout(location = 1) in vec4 aCorners1;   // c2.xy, c3.xy
layout(location = 2) in vec4 aColor;
layout(location = 3) in vec4 aUV;

uniform mat4 uMvp;

out vec2 vUV;
out vec4 vColor;

void main() {
    vec2 corners[4];
    corners[0] = aCorners0.xy;
    corners[1] = aCorners0.zw;
    corners[2] = aCorners1.xy;
    corners[3] = aCorners1.zw;
    int order[6] = int[6](0, 1, 2, 0, 2, 3);
    int k = order[gl_VertexID];
    gl_Position = uMvp * vec4(corners[k], 0.0, 1.0);
    vUV = vec2((k == 1 || k == 2) ? aUV.z : aUV.x, (k >= 2) ? aUV.w : aUV.y);
    vColor = aColor;
}
)GLSL";

const char* kDrawFragmentShader = R"GLSL(#version 310 es
precision mediump float;
in vec2 vUV;
in vec4 vColor;
uniform sampler2D uAtlas;
out vec4 fragColor;
void main() {
    if (vColor.a <= 0.0) discard;
    fragColor = texture(uAtlas, vUV) * vColor;
}
)GLSL";

constexpr uint32_t kVisibleStrideBytes = kVisibleFloats * sizeof(float);

uint32_t workGroupsFor(uint32_t items, uint32_t localSize) {
    if (items == 0) return 0;
    return (items + localSize - 1u) / localSize;
}

float safeFloat(float value, float fallback) {
    return std::isfinite(value) ? value : fallback;
}

} // namespace

const char* GlesComputeBackend::transformShaderSource() { return kTransformShader; }
const char* GlesComputeBackend::compactShaderSource() { return kCompactShader; }
const char* GlesComputeBackend::drawVertexShaderSource() { return kDrawVertexShader; }
const char* GlesComputeBackend::drawAttributeVertexShaderSource() {
    return kDrawAttributeVertexShader;
}
const char* GlesComputeBackend::drawFragmentShaderSource() { return kDrawFragmentShader; }

const char* GlesComputeBackend::statusText() const {
    switch (m_status) {
        case Status::NotInitialized: return "GPU BACKEND NOT INITIALIZED";
        case Status::CapabilityRejected: return "CONTEXT UNSUPPORTED";
        case Status::ApiIncomplete: return "GPU ENTRY POINTS INCOMPLETE";
        case Status::ShaderCompileFailed: return "GPU SHADER COMPILE FAILED";
        case Status::LinkFailed: return "GPU PROGRAM LINK FAILED";
        case Status::BufferFailure: return "GPU BUFFER ALLOCATION FAILED";
        case Status::SmokeTestFailed: return "GPU SMOKE TEST FAILED";
        case Status::Ready: return "GPU PIPELINE INITIALIZED";
        case Status::Failed: return "GPU RENDERER FAILED";
    }
    return "GPU BACKEND NOT INITIALIZED";
}

bool GlesComputeBackend::fail(Status status, const std::string& message,
                              std::string* error) {
    m_status = status;
    m_lastError = message;
    if (status == Status::Failed) ++m_stats.failedFrames;
    if (error) *error = message;
    return false;
}

bool GlesComputeBackend::checkGl(const char* stage, std::string* error) {
    const GlEnum code = m_api.GetError ? m_api.GetError() : kGlNoError;
    if (code == kGlNoError) return true;
    ++m_stats.glErrors;
    char buffer[128];
    std::snprintf(buffer, sizeof(buffer), "GL error 0x%04x at %s", code, stage);
    return fail(Status::Failed, buffer, error);
}

bool GlesComputeBackend::compileShader(GlEnum type, const char* source, GlUint& outShader,
                                       std::string* error) {
    ++m_stats.shaderCompiles;
    outShader = m_api.CreateShader(type);
    if (outShader == 0) {
        ++m_stats.shaderFailures;
        return fail(Status::ShaderCompileFailed, "glCreateShader returned 0", error);
    }
    m_api.ShaderSource(outShader, 1, &source, nullptr);
    m_api.CompileShader(outShader);
    GlInt ok = 0;
    m_api.GetShaderiv(outShader, kGlCompileStatus, &ok);
    if (ok == 0) {
        ++m_stats.shaderFailures;
        char log[512] = {0};
        GlSizei written = 0;
        m_api.GetShaderInfoLog(outShader, static_cast<GlSizei>(sizeof(log) - 1), &written, log);
        m_api.DeleteShader(outShader);
        outShader = 0;
        return fail(Status::ShaderCompileFailed,
                    std::string("shader compile failed: ") + log, error);
    }
    return true;
}

bool GlesComputeBackend::compileProgram(const char* label, const char* vertex,
                                        const char* fragment, const char* compute,
                                        GlUint& outProgram, std::string* error) {
    GlUint shaders[2] = {0, 0};
    int count = 0;
    if (compute != nullptr) {
        if (!compileShader(kGlComputeShader, compute, shaders[count], error)) return false;
        ++count;
    } else {
        if (!compileShader(kGlVertexShader, vertex, shaders[count], error)) return false;
        ++count;
        if (!compileShader(kGlFragmentShader, fragment, shaders[count], error)) {
            m_api.DeleteShader(shaders[0]);
            return false;
        }
        ++count;
    }

    outProgram = m_api.CreateProgram();
    if (outProgram == 0) {
        for (int i = 0; i < count; ++i) m_api.DeleteShader(shaders[i]);
        return fail(Status::LinkFailed, std::string(label) + ": glCreateProgram failed", error);
    }
    for (int i = 0; i < count; ++i) {
        m_api.AttachShader(outProgram, shaders[i]);
        m_api.DeleteShader(shaders[i]);
    }
    m_api.LinkProgram(outProgram);
    GlInt linked = 0;
    m_api.GetProgramiv(outProgram, kGlLinkStatus, &linked);
    if (linked == 0) {
        char log[512] = {0};
        GlSizei written = 0;
        m_api.GetProgramInfoLog(outProgram, static_cast<GlSizei>(sizeof(log) - 1), &written,
                                log);
        m_api.DeleteProgram(outProgram);
        outProgram = 0;
        return fail(Status::LinkFailed, std::string(label) + ": link failed: " + log, error);
    }
    return true;
}

bool GlesComputeBackend::createBuffers(std::string* error) {
    const size_t sprites = m_config.maxSprites;
    const size_t batches = m_config.maxBatches;

    const GlSizeiptr descBytes = static_cast<GlSizeiptr>(sprites * kDescFloats * sizeof(float));
    const GlSizeiptr groupBytes =
        static_cast<GlSizeiptr>(kMaxGroupSlots * kGroupFloats * sizeof(float));
    const GlSizeiptr colorBytes =
        static_cast<GlSizeiptr>(kMaxColorSlots * kColorFloats * sizeof(float));

    m_api.GenBuffers(1, &m_descBuffer);
    m_api.GenBuffers(1, &m_groupBuffer);
    m_api.GenBuffers(1, &m_colorBuffer);
    m_api.GenBuffers(1, &m_smokeBuffer);
    m_stats.buffersCreated += 4;

    const float zeroFloat = 0.f;
    m_api.BindBuffer(kGlShaderStorageBuffer, m_groupBuffer);
    m_api.BufferData(kGlShaderStorageBuffer, groupBytes, nullptr, kGlDynamicDraw);
    m_api.BindBuffer(kGlShaderStorageBuffer, m_colorBuffer);
    m_api.BufferData(kGlShaderStorageBuffer, colorBytes, nullptr, kGlDynamicDraw);
    m_api.BindBuffer(kGlShaderStorageBuffer, m_descBuffer);
    m_api.BufferData(kGlShaderStorageBuffer, descBytes, nullptr, kGlStaticDraw);
    m_api.BindBuffer(kGlShaderStorageBuffer, m_smokeBuffer);
    m_api.BufferData(kGlShaderStorageBuffer, sizeof(float), &zeroFloat, kGlDynamicDraw);

    const GlSizeiptr stageBytes = static_cast<GlSizeiptr>(sprites * kStageFloats * sizeof(float));
    const GlSizeiptr visibleBytes =
        static_cast<GlSizeiptr>(sprites * kVisibleFloats * sizeof(float));
    const GlSizeiptr batchBytes =
        static_cast<GlSizeiptr>(batches * kBatchWords * sizeof(uint32_t));

    for (uint32_t i = 0; i < m_config.framesInFlight; ++i) {
        m_api.GenBuffers(1, &m_slots[i].staging);
        m_api.GenBuffers(1, &m_slots[i].visible);
        m_api.GenBuffers(1, &m_slots[i].batchInfo);
        m_stats.buffersCreated += 3;
        m_api.BindBuffer(kGlShaderStorageBuffer, m_slots[i].staging);
        m_api.BufferData(kGlShaderStorageBuffer, stageBytes, nullptr, kGlDynamicDraw);
        m_api.BindBuffer(kGlShaderStorageBuffer, m_slots[i].visible);
        m_api.BufferData(kGlShaderStorageBuffer, visibleBytes, nullptr, kGlDynamicDraw);
        m_api.BindBuffer(kGlShaderStorageBuffer, m_slots[i].batchInfo);
        m_api.BufferData(kGlShaderStorageBuffer, batchBytes, nullptr, kGlDynamicDraw);
    }

    m_api.GenVertexArrays(1, &m_vao);
    if (!checkGl("buffer allocation", error)) return false;
    if (m_descBuffer == 0 || m_groupBuffer == 0 || m_colorBuffer == 0 ||
        m_slots[0].staging == 0) {
        return fail(Status::BufferFailure, "glGenBuffers returned 0", error);
    }
    return true;
}

bool GlesComputeBackend::initialize(const GlesApi& api, const GpuCapability& capability,
                                    std::string* error) {
    ++m_stats.initAttempts;
    m_lastError.clear();

    if (!capability.computeUsable()) {
        m_capability = capability;
        return fail(Status::CapabilityRejected,
                    capability.blockedReason.empty() ? "GPU compute is not usable"
                                                     : capability.blockedReason,
                    error);
    }
    if (!api.completeForCompute()) {
        return fail(Status::ApiIncomplete, "required GLES entry points are missing", error);
    }
    // The portable draw path needs four extra entry points. They are checked
    // only when that path is the one this capability selects, so a context with
    // vertex-stage blocks keeps the entry-point set it always had.
    m_attributeDraw =
        capability.drawStrategy == GpuCapability::DrawStrategy::VertexAttributes;
    if (m_attributeDraw && !api.completeForVertexAttributeDraw()) {
        return fail(Status::ApiIncomplete,
                    "instanced-attribute draw entry points are missing", error);
    }

    m_api = api;
    m_capability = capability;
    if (m_config.framesInFlight == 0) m_config.framesInFlight = 1;
    if (m_config.framesInFlight > 4) m_config.framesInFlight = 4;
    if (m_config.maxSprites == 0) m_config.maxSprites = 1;
    if (m_config.maxBatches == 0) m_config.maxBatches = 1;

    if (!compileProgram("transform", nullptr, nullptr, kTransformShader, m_computeProgram,
                        error)) {
        return false;
    }
    if (!compileProgram("compact", nullptr, nullptr, kCompactShader, m_compactProgram, error)) {
        return false;
    }
    if (!compileProgram("draw", m_attributeDraw ? kDrawAttributeVertexShader : kDrawVertexShader,
                        kDrawFragmentShader, nullptr, m_drawProgram, error)) {
        return false;
    }

    m_uCamera = m_api.GetUniformLocation(m_computeProgram, "uCamera");
    m_uCull = m_api.GetUniformLocation(m_computeProgram, "uCull");
    m_uMargin = m_api.GetUniformLocation(m_computeProgram, "uMargin");
    m_uSpriteCount = m_api.GetUniformLocation(m_computeProgram, "uSpriteCount");
    m_uBatchCount = m_api.GetUniformLocation(m_compactProgram, "uBatchCount");
    m_uBatch = m_api.GetUniformLocation(m_drawProgram, "uBatch");
    m_uAtlas = m_api.GetUniformLocation(m_drawProgram, "uAtlas");
    m_uMvp = m_api.GetUniformLocation(m_drawProgram, "uMvp");

    if (!createBuffers(error)) return false;

    m_status = Status::Ready;
    return true;
}

bool GlesComputeBackend::runSmokeTest(std::string* error) {
    if (m_status != Status::Ready) {
        return fail(Status::SmokeTestFailed, "backend is not ready", error);
    }
    // A one-work-group dispatch over the smoke buffer, then a BOUNDED wait.
    // This runs during preparation only; the frame path never waits.
    m_api.BindBufferBase(kGlShaderStorageBuffer, 0, m_smokeBuffer);
    m_api.UseProgram(m_computeProgram);
    m_api.DispatchCompute(1, 1, 1);
    m_api.MemoryBarrier(kGlShaderStorageBarrierBit);

    GlSyncPtr fence = m_api.FenceSync(kGlSyncGpuCommandsComplete, 0);
    if (fence == nullptr) {
        ++m_stats.fenceTimeouts;
        return fail(Status::SmokeTestFailed, "glFenceSync returned null", error);
    }
    const GlEnum wait = m_api.ClientWaitSync(fence, 0, 100000000u);   // 100 ms
    m_api.DeleteSync(fence);
    if (wait != kGlConditionSatisfied && wait != kGlAlreadySignaled) {
        ++m_stats.fenceTimeouts;
        return fail(Status::SmokeTestFailed, "compute smoke test did not signal in 100 ms",
                    error);
    }
    return checkGl("smoke test", error);
}

void GlesComputeBackend::shutdown() {
    if (m_status != Status::NotInitialized && m_api.DeleteBuffers != nullptr) {
        // The batch table lives in the per-slot buffers, so there is no
        // separate batch buffer to delete here.
        const GlUint buffers[] = {m_descBuffer, m_groupBuffer, m_colorBuffer, m_smokeBuffer};
        m_api.DeleteBuffers(4, buffers);
        for (uint32_t i = 0; i < m_config.framesInFlight; ++i) {
            const GlUint slotBuffers[] = {m_slots[i].staging, m_slots[i].visible,
                                          m_slots[i].batchInfo};
            m_api.DeleteBuffers(3, slotBuffers);
            if (m_slots[i].fence != nullptr && m_api.DeleteSync != nullptr) {
                m_api.DeleteSync(m_slots[i].fence);
            }
            m_slots[i] = Slot();
        }
        m_stats.buffersDeleted += 4 + static_cast<uint64_t>(m_config.framesInFlight) * 3;
        if (m_vao != 0 && m_api.DeleteVertexArrays != nullptr) {
            m_api.DeleteVertexArrays(1, &m_vao);
        }
        if (m_computeProgram != 0 && m_api.DeleteProgram != nullptr) {
            m_api.DeleteProgram(m_computeProgram);
        }
        if (m_compactProgram != 0 && m_api.DeleteProgram != nullptr) {
            m_api.DeleteProgram(m_compactProgram);
        }
        if (m_drawProgram != 0 && m_api.DeleteProgram != nullptr) {
            m_api.DeleteProgram(m_drawProgram);
        }
    }
    m_computeProgram = 0;
    m_compactProgram = 0;
    m_drawProgram = 0;
    m_vao = 0;
    m_descBuffer = 0;
    m_groupBuffer = 0;
    m_colorBuffer = 0;
    m_batchBuffer = 0;
    m_smokeBuffer = 0;
    m_spriteCount = 0;
    m_batchCount = 0;
    m_frameOpen = false;
    m_requiredSheets = 0;
    m_boundSheets = 0;
    m_sheetTextures[0] = 0;
    m_status = Status::NotInitialized;
    m_api = GlesApi();
}

void GlesComputeBackend::abandon() {
    for (uint32_t i = 0; i < m_config.framesInFlight; ++i) m_slots[i] = Slot();
    m_computeProgram = 0;
    m_compactProgram = 0;
    m_drawProgram = 0;
    m_vao = 0;
    m_descBuffer = 0;
    m_groupBuffer = 0;
    m_colorBuffer = 0;
    m_batchBuffer = 0;
    m_smokeBuffer = 0;
    m_spriteCount = 0;
    m_batchCount = 0;
    m_frameOpen = false;
    m_requiredSheets = 0;
    m_boundSheets = 0;
    for (uint32_t i = 0; i < 64; ++i) m_sheetTextures[i] = 0;
    m_staticRevision = 0;
    m_layoutRevision = 0;
    m_batchSheets.clear();
    m_batchBlends.clear();
    m_batchCounts.clear();
    m_batchFirst.clear();
    m_status = Status::NotInitialized;
    m_lastError = "GL CONTEXT LOST";
    m_api = GlesApi();
}

bool GlesComputeBackend::uploadStatic(const std::vector<SpriteDescriptor>& descriptors,
                                      const BatchLayout& layout, std::string* error) {
    if (m_status != Status::Ready) {
        return fail(Status::Failed, "uploadStatic before initialize", error);
    }
    if (!layout.valid || layout.entries.size() != descriptors.size()) {
        return fail(Status::Failed, "layout does not match the descriptor set", error);
    }
    if (descriptors.size() > m_config.maxSprites || layout.batches.size() > m_config.maxBatches) {
        return fail(Status::BufferFailure, "scene exceeds the GPU buffer budget", error);
    }

    std::vector<float> packed(descriptors.size() * kDescFloats, 0.f);
    uint64_t sheetMask = 0;
    for (size_t i = 0; i < descriptors.size(); ++i) {
        const SpriteDescriptor& d = descriptors[i];
        float* p = &packed[i * kDescFloats];
        p[0] = static_cast<float>(d.spriteId);
        p[1] = static_cast<float>(d.sheetId);
        p[2] = static_cast<float>(static_cast<uint8_t>(d.blend));
        p[3] = static_cast<float>(static_cast<uint8_t>(d.kind));
        p[4] = static_cast<float>(d.groupCombinationId);
        p[5] = static_cast<float>(d.baseColorChannel);
        p[6] = static_cast<float>(d.detailColorChannel);
        p[7] = (d.mirroredX ? 1.f : 0.f) + (d.mirroredY ? 2.f : 0.f);
        p[8] = d.quadOrigin.x;
        p[9] = d.quadOrigin.y;
        p[10] = d.quadSize.x;
        p[11] = d.quadSize.y;
        p[12] = d.anchor.x;
        p[13] = d.anchor.y;
        p[14] = d.startPosition.x;
        p[15] = d.startPosition.y;
        p[16] = d.startRotationRadians;
        p[17] = d.startScaleX * (d.mirroredX ? -1.f : 1.f);
        p[18] = d.startScaleY * (d.mirroredY ? -1.f : 1.f);
        p[19] = d.textureRect.valid ? d.textureRect.minX : 0.f;
        p[20] = d.textureRect.valid ? d.textureRect.minY : 0.f;
        p[21] = d.textureRect.valid ? d.textureRect.maxX : 0.f;
        p[22] = d.textureRect.valid ? d.textureRect.maxY : 0.f;
        if (d.sheetId < 64) sheetMask |= (uint64_t(1) << d.sheetId);
    }

    m_api.BindBuffer(kGlShaderStorageBuffer, m_descBuffer);
    m_api.BufferSubData(kGlShaderStorageBuffer, 0,
                        static_cast<GlSizeiptr>(packed.size() * sizeof(float)), packed.data());
    ++m_stats.staticUploads;
    m_stats.bytesUploaded += packed.size() * sizeof(float);

    std::vector<uint32_t> batchWords(layout.batches.size() * kBatchWords, 0u);
    for (size_t b = 0; b < layout.batches.size(); ++b) {
        batchWords[b * kBatchWords + 0] = layout.batches[b].first;
        batchWords[b * kBatchWords + 1] = layout.batches[b].count;
    }
    for (uint32_t slot = 0; slot < m_config.framesInFlight; ++slot) {
        m_api.BindBuffer(kGlShaderStorageBuffer, m_slots[slot].batchInfo);
        m_api.BufferSubData(kGlShaderStorageBuffer, 0,
                            static_cast<GlSizeiptr>(batchWords.size() * sizeof(uint32_t)),
                            batchWords.data());
    }

    m_batchSheets.resize(layout.batches.size());
    m_batchBlends.resize(layout.batches.size());
    m_batchCounts.resize(layout.batches.size());
    m_batchFirst.resize(layout.batches.size());
    for (size_t b = 0; b < layout.batches.size(); ++b) {
        m_batchSheets[b] = layout.batches[b].key.sheetId;
        m_batchBlends[b] = static_cast<uint8_t>(layout.batches[b].key.blend);
        m_batchCounts[b] = layout.batches[b].count;
        m_batchFirst[b] = layout.batches[b].first;
    }

    m_spriteCount = static_cast<uint32_t>(descriptors.size());
    m_batchCount = static_cast<uint32_t>(layout.batches.size());
    m_staticRevision = 0;
    for (const SpriteDescriptor& d : descriptors) {
        if (d.revision > m_staticRevision) m_staticRevision = d.revision;
    }
    m_layoutRevision = layout.structuralRevision;
    m_requiredSheets = 0;
    m_boundSheets = 0;
    for (uint32_t sheet = 1; sheet < 64; ++sheet) {
        if ((sheetMask & (uint64_t(1) << sheet)) != 0) {
            ++m_requiredSheets;
            if (m_sheetTextures[sheet] != 0) ++m_boundSheets;
        }
    }
    return checkGl("static upload", error);
}

bool GlesComputeBackend::uploadGroups(const GroupCombinationState* groups, size_t count,
                                      size_t first, size_t changed, std::string* error) {
    if (m_status != Status::Ready) {
        return fail(Status::Failed, "uploadGroups before initialize", error);
    }
    if (groups == nullptr || count > kMaxGroupSlots || first > count ||
        changed > count - first) {
        return fail(Status::Failed, "group upload range is invalid", error);
    }
    if (changed == 0) return true;

    std::vector<float> packed(changed * kGroupFloats, 0.f);
    for (size_t i = 0; i < changed; ++i) {
        const GroupCombinationState& g = groups[first + i];
        float* p = &packed[i * kGroupFloats];
        p[0] = safeFloat(g.transform.a, 1.f);
        p[1] = safeFloat(g.transform.b, 0.f);
        p[2] = safeFloat(g.transform.c, 0.f);
        p[3] = safeFloat(g.transform.d, 1.f);
        p[4] = safeFloat(g.transform.tx, 0.f);
        p[5] = safeFloat(g.transform.ty, 0.f);
        p[6] = safeFloat(g.opacity, 1.f);
        p[7] = g.visible ? 1.f : 0.f;
        p[8] = safeFloat(g.tint.r, 1.f);
        p[9] = safeFloat(g.tint.g, 1.f);
        p[10] = safeFloat(g.tint.b, 1.f);
        p[11] = safeFloat(g.tint.a, 1.f);
    }

    m_api.BindBuffer(kGlShaderStorageBuffer, m_groupBuffer);
    m_api.BufferSubData(kGlShaderStorageBuffer,
                        static_cast<GlIntptr>(first * kGroupFloats * sizeof(float)),
                        static_cast<GlSizeiptr>(packed.size() * sizeof(float)), packed.data());
    ++m_stats.groupUploads;
    m_stats.bytesUploaded += packed.size() * sizeof(float);
    return checkGl("group upload", error);
}

bool GlesComputeBackend::uploadColors(const ColorChannelState* colors, size_t count,
                                      size_t first, size_t changed, std::string* error) {
    if (m_status != Status::Ready) {
        return fail(Status::Failed, "uploadColors before initialize", error);
    }
    if (colors == nullptr || count > kMaxColorSlots || first > count ||
        changed > count - first) {
        return fail(Status::Failed, "colour upload range is invalid", error);
    }
    if (changed == 0) return true;

    std::vector<float> packed(changed * kColorFloats, 0.f);
    for (size_t i = 0; i < changed; ++i) {
        const ColorChannelState& c = colors[first + i];
        float* p = &packed[i * kColorFloats];
        p[0] = safeFloat(c.color.r, 1.f);
        p[1] = safeFloat(c.color.g, 1.f);
        p[2] = safeFloat(c.color.b, 1.f);
        p[3] = safeFloat(c.color.a, 1.f);
        p[4] = safeFloat(c.opacity, 1.f);
        p[5] = safeFloat(c.hueShift, 0.f);
        p[6] = safeFloat(c.saturationMultiplier, 1.f);
        p[7] = safeFloat(c.brightnessMultiplier, 1.f);
    }

    m_api.BindBuffer(kGlShaderStorageBuffer, m_colorBuffer);
    m_api.BufferSubData(kGlShaderStorageBuffer,
                        static_cast<GlIntptr>(first * kColorFloats * sizeof(float)),
                        static_cast<GlSizeiptr>(packed.size() * sizeof(float)), packed.data());
    ++m_stats.colorUploads;
    m_stats.bytesUploaded += packed.size() * sizeof(float);
    return checkGl("colour upload", error);
}

void GlesComputeBackend::setSheetTexture(uint16_t sheetId, GlUint texture) {
    if (sheetId >= 64) return;
    const bool wasBound = m_sheetTextures[sheetId] != 0;
    m_sheetTextures[sheetId] = texture;
    if (!wasBound && texture != 0) ++m_boundSheets;
    if (wasBound && texture == 0 && m_boundSheets > 0) --m_boundSheets;
}

bool GlesComputeBackend::texturesReady() const {
    return m_requiredSheets > 0 && m_boundSheets >= m_requiredSheets;
}

void GlesComputeBackend::setViewProjection(const float* matrix16) {
    if (matrix16 == nullptr) return;
    std::memcpy(m_viewProjection, matrix16, sizeof(m_viewProjection));
}

bool GlesComputeBackend::beginFrame(std::string* error) {
    if (m_status != Status::Ready) {
        return fail(Status::Failed, "beginFrame before initialize", error);
    }
    if (!texturesReady()) {
        // Every sheet must be bound before any frame. A missing texture would
        // silently omit sprites, which this renderer must never do. This is a
        // preparation gate: the backend stays Ready so the host can bind the
        // remaining sheets and try again.
        if (error) *error = "sprite-sheet textures are not all bound";
        return false;
    }
    m_frameOpen = false;
    for (uint32_t attempt = 0; attempt < m_config.framesInFlight; ++attempt) {
        const uint32_t index = (m_slot + attempt) % m_config.framesInFlight;
        Slot& slot = m_slots[index];
        if (slot.inFlight) {
            const GlEnum wait = m_api.ClientWaitSync(slot.fence, 0, 0);
            if (wait == kGlAlreadySignaled || wait == kGlConditionSatisfied) {
                m_api.DeleteSync(slot.fence);
                slot.fence = nullptr;
                slot.inFlight = false;
            }
        }
        if (!slot.inFlight) {
            m_slot = index;
            m_frameOpen = true;
            return true;
        }
    }
    ++m_stats.slotBusyFrames;
    return false;   // never wait: the caller falls back for this frame
}

bool GlesComputeBackend::submit(const CameraState& camera, std::string* error) {
    if (m_status != Status::Ready) {
        return fail(Status::Failed, "submit before initialize", error);
    }
    if (!m_frameOpen) {
        return fail(Status::Failed, "submit without a frame slot", error);
    }
    if (m_spriteCount == 0 || m_batchCount == 0) return true;
    if (!camera.valid) {
        // Culling is skipped, not guessed: an invalid camera means "draw all".
        if (error) error->clear();
    }

    Slot& slot = m_slots[m_slot];
    m_api.UseProgram(m_computeProgram);
    m_api.Uniform1i(m_uSpriteCount, static_cast<GlInt>(m_spriteCount));
    m_api.Uniform1i(m_uCull, camera.valid ? 1 : 0);
    m_api.Uniform4f(m_uCamera, camera.visibleWorld.minX, camera.visibleWorld.minY,
                    camera.visibleWorld.maxX, camera.visibleWorld.maxY);
    // The same conservative margin the CPU reference uses, so the two visibility
    // decisions agree.
    m_api.Uniform1f(m_uMargin, kCullMargin);

    m_api.BindBufferBase(kGlShaderStorageBuffer, 0, m_descBuffer);
    m_api.BindBufferBase(kGlShaderStorageBuffer, 1, m_groupBuffer);
    m_api.BindBufferBase(kGlShaderStorageBuffer, 2, m_colorBuffer);
    m_api.BindBufferBase(kGlShaderStorageBuffer, 3, slot.staging);
    m_api.BindBufferBase(kGlShaderStorageBuffer, 4, slot.visible);
    m_api.BindBufferBase(kGlShaderStorageBuffer, 5, slot.batchInfo);

    m_api.DispatchCompute(workGroupsFor(m_spriteCount, kComputeWorkGroup), 1, 1);
    m_api.MemoryBarrier(kGlShaderStorageBarrierBit | kGlVertexAttribArrayBarrierBit);

    m_api.UseProgram(m_compactProgram);
    m_api.Uniform1i(m_uBatchCount, static_cast<GlInt>(m_batchCount));
    m_api.DispatchCompute(workGroupsFor(m_batchCount, kComputeWorkGroup), 1, 1);
    m_api.MemoryBarrier(kGlShaderStorageBarrierBit | kGlVertexAttribArrayBarrierBit |
                        kGlCommandBarrierBit);

    ++m_stats.framesSubmitted;
    return checkGl("compute dispatch", error);
}

bool GlesComputeBackend::draw(std::string* error) {
    if (m_status != Status::Ready) {
        return fail(Status::Failed, "draw before initialize", error);
    }
    if (!m_frameOpen || m_batchCount == 0) return true;

    GlInt previousProgram = 0;
    GlInt previousSrcRgb = kGlOne;
    GlInt previousDstRgb = kGlOne;
    GlInt previousSrcAlpha = kGlOne;
    GlInt previousDstAlpha = kGlOne;
    GlInt previousEquation = kGlFuncAdd;
    GlInt previousTexture = 0;
    m_api.GetIntegerv(kGlCurrentProgram, &previousProgram);
    m_api.GetIntegerv(kGlBlendSrcRgb, &previousSrcRgb);
    m_api.GetIntegerv(kGlBlendDstRgb, &previousDstRgb);
    m_api.GetIntegerv(kGlBlendSrcAlpha, &previousSrcAlpha);
    m_api.GetIntegerv(kGlBlendDstAlpha, &previousDstAlpha);
    m_api.GetIntegerv(kGlBlendEquationRgb, &previousEquation);
    const bool blendWasEnabled = m_api.IsEnabled(kGlBlend) != 0;

    Slot& slot = m_slots[m_slot];
    GlInt previousArrayBuffer = 0;
    if (m_attributeDraw) m_api.GetIntegerv(kGlArrayBufferBinding, &previousArrayBuffer);
    // The caller's vertex array is put back at the end, so the compute draw
    // cannot take the game's vertex array binding away from it.
    GlInt previousVertexArray = 0;
    m_api.GetIntegerv(kGlVertexArrayBinding, &previousVertexArray);
    m_api.UseProgram(m_drawProgram);
    m_api.BindVertexArray(m_vao);
    if (m_attributeDraw) {
        // The compacted records are re-bound as an array buffer and read as
        // per-instance attributes (stride 4 x vec4, divisor 1). The same buffer
        // is still bound as a shader storage block from the compaction pass.
        m_api.BindBuffer(kGlArrayBuffer, slot.visible);
        for (GlUint attribute = 0; attribute < 4; ++attribute) {
            m_api.EnableVertexAttribArray(attribute);
            m_api.VertexAttribDivisor(attribute, 1);
        }
    } else {
        m_api.BindBufferBase(kGlShaderStorageBuffer, 4, slot.visible);
        m_api.BindBufferBase(kGlShaderStorageBuffer, 5, slot.batchInfo);
    }
    m_api.UniformMatrix4fv(m_uMvp, 1, 0, m_viewProjection);
    m_api.Uniform1i(m_uAtlas, 0);
    m_api.ActiveTexture(kGlTexture0);
    m_api.GetIntegerv(kGlTextureBinding2D, &previousTexture);
    m_api.Enable(kGlBlend);
    m_api.BlendEquation(kGlFuncAdd);

    for (uint32_t b = 0; b < m_batchCount; ++b) {
        const uint16_t sheetId = m_batchSheets.empty() ? 0 : m_batchSheets[b];
        const BlendKind blend = m_batchBlends.empty()
                                    ? BlendKind::Alpha
                                    : static_cast<BlendKind>(m_batchBlends[b]);
        const uint32_t count = m_batchCounts.empty() ? 0 : m_batchCounts[b];
        if (sheetId >= 64 || m_sheetTextures[sheetId] == 0) continue;
        if (count == 0) continue;
        m_api.BindTexture(kGlTexture2D, m_sheetTextures[sheetId]);
        if (blend == BlendKind::Disabled) {
            m_api.Disable(kGlBlend);
        } else if (blend == BlendKind::Additive) {
            m_api.Enable(kGlBlend);
            m_api.BlendFunc(kGlOne, kGlOne);
        } else {
            m_api.Enable(kGlBlend);
            m_api.BlendFunc(kGlSrcAlpha, kGlOneMinusSrcAlpha);
        }
        m_api.Uniform1i(m_uBatch, static_cast<GlInt>(b));
        if (m_attributeDraw) {
            // A vertex attribute pointer has no base-instance argument, so each
            // batch re-points the four attributes at its own first record. This
            // is bounded by the batch count, not by the sprite count.
            const uint64_t baseBytes =
                static_cast<uint64_t>(m_batchFirst.empty() ? 0 : m_batchFirst[b]) *
                kVisibleStrideBytes;
            for (GlUint attribute = 0; attribute < 4; ++attribute) {
                m_api.VertexAttribPointer(
                    attribute, 4, kGlFloat, 0, static_cast<GlSizei>(kVisibleStrideBytes),
                    reinterpret_cast<const void*>(static_cast<std::uintptr_t>(
                        baseBytes + attribute * 4u * sizeof(float))));
            }
        }
        m_api.DrawArraysInstanced(kGlTriangles, 0, 6, static_cast<GlSizei>(count));
    }

    if (m_attributeDraw) {
        for (GlUint attribute = 0; attribute < 4; ++attribute) {
            m_api.DisableVertexAttribArray(attribute);
            m_api.VertexAttribDivisor(attribute, 0);
        }
        m_api.BindBuffer(kGlArrayBuffer, static_cast<GlUint>(previousArrayBuffer));
    }
    m_api.BindTexture(kGlTexture2D, static_cast<GlUint>(previousTexture));
    m_api.BindVertexArray(static_cast<GlUint>(previousVertexArray));
    m_api.UseProgram(static_cast<GlUint>(previousProgram));
    m_api.BlendEquation(static_cast<GlEnum>(previousEquation));
    m_api.BlendFunc(static_cast<GlEnum>(previousSrcRgb), static_cast<GlEnum>(previousDstRgb));
    if (!blendWasEnabled) m_api.Disable(kGlBlend);

    ++m_stats.framesDrawn;
    return checkGl("batch draw", error);
}

void GlesComputeBackend::endFrame() {
    if (m_status != Status::Ready || !m_frameOpen) {
        m_frameOpen = false;
        return;
    }
    Slot& slot = m_slots[m_slot];
    // A fence is how the NEXT frame knows the slot is reusable. It is never
    // waited on here.
    slot.fence = m_api.FenceSync(kGlSyncGpuCommandsComplete, 0);
    slot.inFlight = slot.fence != nullptr;
    m_frameOpen = false;
}

} // namespace renderer
} // namespace fleetapex
