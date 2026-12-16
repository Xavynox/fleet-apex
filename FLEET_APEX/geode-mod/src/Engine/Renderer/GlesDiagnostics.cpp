/**
 * Implementation of the runtime GL diagnostic, the per-context cache and the
 * report export. Everything here is Geode-free and Cocos2d-free, so it builds
 * on the host and is unit-tested against a mock driver.
 */

#include "Engine/Renderer/GlesDiagnostics.h"

#include "Engine/Renderer/GlesComputeBackend.h"

#include <algorithm>
#include <chrono>
#include <cstdio>
#include <cstring>
#include <ctime>
#include <filesystem>
#include <fstream>
#include <system_error>
#include <utility>

namespace fleetapex {
namespace renderer {

const char* glContextQueryStateName(GlContextQueryState state) {
    switch (state) {
        case GlContextQueryState::Valid:
            return "EGL REPORTS A CURRENT CONTEXT ON THIS THREAD";
        case GlContextQueryState::NoContext:
            return "EGL REPORTS NO CURRENT CONTEXT ON THIS THREAD";
        case GlContextQueryState::Unsupported:
            return "UNSUPPORTED - eglGetCurrentContext NOT RESOLVED (NO GL FALLBACK USED)";
    }
    return "UNKNOWN";
}

namespace {

std::string toString(const GlChar* text) {
    return text == nullptr ? std::string() : std::string(text);
}

std::string hexValue(unsigned long long value) {
    char buffer[32];
    std::snprintf(buffer, sizeof(buffer), "%llx", value);
    return std::string(buffer);
}

/// Remove the errors some drivers raise for legal queries, and count them. The
/// probe reports only its OWN errors: an error left by the game is not ours.
uint32_t drainGlErrors(const GlesApi& api) {
    uint32_t count = 0;
    if (api.GetError == nullptr) return 0;
    for (int i = 0; i < 32; ++i) {
        const GlEnum code = api.GetError();
        if (code == kGlNoError) break;
        ++count;
    }
    return count;
}

/// How the context identity was obtained, as the report prints it: a valid
/// context, an EGL answer of "no context", or a platform that cannot ask.
GlContextQueryState describeQueryState(const IGlesRuntime* runtime,
                                       const GlContextIdentity& context) {
    if (context.valid) return GlContextQueryState::Valid;
    if (runtime != nullptr &&
        runtime->contextQueryState() == GlContextQueryState::Unsupported) {
        return GlContextQueryState::Unsupported;
    }
    return GlContextQueryState::NoContext;
}

struct StageBuild {
    GlUint stage = 0;
    bool ok = false;
    std::string log;
};

StageBuild compileStage(const GlesApi& api, GlEnum type, const char* source) {
    StageBuild result;
    if (source == nullptr) {
        result.ok = true;
        return result;
    }
    result.stage = api.CreateShader(type);
    if (result.stage == 0) {
        result.log = "glCreateShader returned 0";
        return result;
    }
    const GlChar* src = source;
    GlInt length = static_cast<GlInt>(std::strlen(source));
    api.ShaderSource(result.stage, 1, &src, &length);
    api.CompileShader(result.stage);
    GlInt compiled = 0;
    api.GetShaderiv(result.stage, kGlCompileStatus, &compiled);
    char log[2048] = {0};
    GlSizei written = 0;
    if (api.GetShaderInfoLog != nullptr) {
        api.GetShaderInfoLog(result.stage, static_cast<GlSizei>(sizeof(log) - 1), &written, log);
    }
    if (written > 0) result.log.assign(log, static_cast<size_t>(written));
    result.ok = compiled != 0;
    return result;
}

/// Compile, link and immediately delete a real renderer program. The probe does
/// not keep it: the backend owns its own programs, and the diagnostic only
/// proves the drivers accept the exact same sources.
void checkProgram(const GlesApi& api, const char* label, const char* vertex,
                  const char* fragment, const char* compute, GlShaderCheck& check) {
    check = GlShaderCheck();
    check.label = label;

    StageBuild first = compileStage(api, compute != nullptr ? kGlComputeShader : kGlVertexShader,
                                    compute != nullptr ? compute : vertex);
    if (!first.ok) {
        check.infoLog = first.log.empty() ? "shader did not compile" : first.log;
        if (first.stage != 0) api.DeleteShader(first.stage);
        return;
    }
    StageBuild second;
    if (compute == nullptr) {
        second = compileStage(api, kGlFragmentShader, fragment);
        if (!second.ok) {
            check.infoLog = second.log.empty() ? "fragment shader did not compile" : second.log;
            api.DeleteShader(first.stage);
            if (second.stage != 0) api.DeleteShader(second.stage);
            return;
        }
    }
    check.compiled = true;

    const GlUint program = api.CreateProgram();
    if (program == 0) {
        check.infoLog = "glCreateProgram returned 0";
        api.DeleteShader(first.stage);
        if (second.stage != 0) api.DeleteShader(second.stage);
        return;
    }
    api.AttachShader(program, first.stage);
    // v0.7.8.1: a compute program has no second stage, and glAttachShader with a
    // zero shader name is GL_INVALID_VALUE. That error stayed pending and was
    // then reported against whatever called glGetError next - which is exactly
    // how a phantom "shadow restore failed" appeared in the harness.
    if (second.stage != 0) api.AttachShader(program, second.stage);
    api.DeleteShader(first.stage);
    if (second.stage != 0) api.DeleteShader(second.stage);

    api.LinkProgram(program);
    GlInt linked = 0;
    api.GetProgramiv(program, kGlLinkStatus, &linked);
    char log[2048] = {0};
    GlSizei written = 0;
    if (api.GetProgramInfoLog != nullptr) {
        api.GetProgramInfoLog(program, static_cast<GlSizei>(sizeof(log) - 1), &written, log);
    }
    if (!check.infoLog.empty() && written > 0) check.infoLog += '\n';
    if (written > 0) check.infoLog.append(log, static_cast<size_t>(written));
    api.DeleteProgram(program);
    check.linked = linked != 0;
}

/// The diagnostic compute program: one work item per element, and each element
/// is mapped by a fixed rule the test can predict. `localSize` divides the
/// element count exactly, so the dispatch can never write outside the buffer.
const char* kDispatchTestTemplate =
    "#version 310 es\n"
    "layout(local_size_x = %u) in;\n"
    "layout(std430, binding = 0) buffer Data { uint v[]; };\n"
    "void main() {\n"
    "    uint i = gl_GlobalInvocationID.x;\n"
    "    if (i < %uu) v[i] = v[i] * 3u + 1u;\n"
    "}\n";

} // namespace

// ---------------------------------------------------------------------------
// Identity and cache
// ---------------------------------------------------------------------------

std::string GlContextIdentity::key() const {
    if (!valid) return std::string();
    return hexValue(reinterpret_cast<unsigned long long>(eglDisplay)) + ":" +
           hexValue(reinterpret_cast<unsigned long long>(eglContext)) + ":" +
           hexValue(reinterpret_cast<unsigned long long>(eglSurface));
}

bool GlContextIdentity::sameAs(const GlContextIdentity& other) const {
    if (!valid || !other.valid) return false;
    return eglDisplay == other.eglDisplay && eglContext == other.eglContext &&
           eglSurface == other.eglSurface;
}

bool GlDiagnosticCache::validFor(const GlContextIdentity& context) const {
    return m_hasReport && m_context.sameAs(context);
}

void GlDiagnosticCache::store(const GlContextIdentity& context,
                              const GlDiagnosticReport& report) {
    if (m_hasReport && !m_context.sameAs(context)) ++m_contextChanges;
    m_context = context;
    m_report = report;
    m_hasReport = true;
}

void GlDiagnosticCache::invalidate() {
    m_hasReport = false;
    m_report = GlDiagnosticReport();
    m_context = GlContextIdentity();
    ++m_invalidations;
}

const char* glProbeStateName(GlProbeState state) {
    switch (state) {
        case GlProbeState::NotRun: return "NOT RUN";
        case GlProbeState::Pending: return "PENDING (NEXT RENDER FRAME)";
        case GlProbeState::WaitingForContext: return "WAITING FOR GAME RENDER CONTEXT";
        case GlProbeState::Running: return "RUNNING";
        case GlProbeState::Complete: return "COMPLETE";
        case GlProbeState::Failed: return "FAILED";
        case GlProbeState::TimedOut: return "TIMED OUT (NO GL CONTEXT)";
    }
    return "NOT RUN";
}

const char* glProbeStateId(GlProbeState state) {
    switch (state) {
        case GlProbeState::NotRun: return "NOT_RUN";
        case GlProbeState::Pending: return "PENDING";
        case GlProbeState::WaitingForContext: return "WAITING_FOR_CONTEXT";
        case GlProbeState::Running: return "RUNNING";
        case GlProbeState::Complete: return "COMPLETE";
        case GlProbeState::Failed: return "FAILED";
        case GlProbeState::TimedOut: return "TIMED_OUT";
    }
    return "NOT_RUN";
}

// ---------------------------------------------------------------------------
// Probe
// ---------------------------------------------------------------------------

void runGlesContextDiagnostics(const GlesApi& api, const GlProbeConfig& config,
                               GlDiagnosticReport& report) {
    report = GlDiagnosticReport();
    report.shaderVersionTag = GlesComputeBackend::shaderVersionTag();
    if (api.CreateShader != nullptr) {
        // The probe only ever touches the driver through this table; if a
        // function is missing the checks below say so by name.
    }

    if (api.GetString == nullptr || api.GetIntegerv == nullptr) {
        report.failureReason = "GL QUERY ENTRY POINTS MISSING: glGetString or glGetIntegerv";
        return;
    }
    report.contextValid = true;

    // ---- 1. What the driver says about itself ----------------------------
    report.strings.vendor = toString(api.GetString(kGlVendor));
    report.strings.renderer = toString(api.GetString(kGlRenderer));
    report.strings.version = toString(api.GetString(kGlVersion));
    report.strings.shadingLanguage = toString(api.GetString(kGlShadingLanguageVersion));

    // Extensions: indexed form when the loader has it, otherwise the legacy
    // concatenated string. Both are driver data; nothing is composed here.
    if (api.GetStringi != nullptr) {
        GlInt count = 0;
        api.GetIntegerv(kGlNumExtensions, &count);
        if (count > 0 && count < 65536) {
            report.extensionCount = static_cast<int>(count);
            std::string all;
            for (GlInt i = 0; i < count; ++i) {
                const std::string name = toString(api.GetStringi(kGlExtensions, static_cast<GlUint>(i)));
                if (name.empty()) continue;
                if (!all.empty()) all += ' ';
                all += name;
            }
            report.extensionsRaw = std::move(all);
        }
    }
    if (report.extensionsRaw.empty()) {
        report.extensionsRaw = toString(api.GetString(kGlExtensions));
        int count = 0;
        bool inToken = false;
        for (char c : report.extensionsRaw) {
            const bool wordChar = (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') ||
                                  (c >= '0' && c <= '9') || c == '_';
            if (wordChar && !inToken) ++count;
            inToken = wordChar;
        }
        report.extensionCount = count;
    }

    static const char* kCheckedExtensions[] = {
        "GL_EXT_multi_draw_indirect",
        "GL_EXT_disjoint_timer_query",
        "GL_EXT_disjoint_timer_query_webgl2",
        "GL_OES_texture_float",
        "GL_EXT_buffer_storage",
        "GL_EXT_half_float_vertex",
        "GL_EXT_texture_filter_anisotropic",
    };
    for (const char* name : kCheckedExtensions) {
        GlExtensionCheck check;
        check.name = name;
        check.present = GpuCapabilityProbe::hasExtension(report.extensionsRaw, name);
        report.extensions.push_back(check);
    }

    if (report.strings.version.empty()) {
        report.failureReason = "GL_VERSION RETURNED NO STRING";
    }

    // v0.7.8.1: name the probe step that raised an error, so the report says
    // WHERE the driver complained instead of only that it did.
    // v0.7.8.1: the drain is BOUNDED. The old loop asked glGetError until it
    // answered GL_NO_ERROR, which never ends on a driver (or a test double) that
    // keeps reporting the same error, and would have hung the render thread.
    auto noteErrors = [&api, &report](const char* step) {
        const uint32_t count = drainGlErrors(api);
        if (count == 0) return;
        report.glErrors += count;
        if (report.firstErrorStep.empty()) report.firstErrorStep = step;
    };
    noteErrors("STRING QUERIES");

    // ---- 2. Limits -------------------------------------------------------
    // v0.7.8.1: GL_MAX_COMPUTE_WORK_GROUP_COUNT and GL_MAX_COMPUTE_WORK_GROUP_SIZE
    // are INDEXED enums. The previous build asked for them with the plain query,
    // which is GL_INVALID_ENUM on every driver, so both limits were always zero
    // and the probe emitted an error it could not explain. They are read through
    // glGetIntegeri_v now, and stay zero when that entry point is missing.
    if (api.GetIntegeri_v != nullptr) {
        for (GlUint i = 0; i < 3; ++i) {
            GlInt value = 0;
            api.GetIntegeri_v(kGlMaxComputeWorkGroupCount, i, &value);
            report.computeLimits.maxWorkGroupCount[i] = value;
        }
        for (GlUint i = 0; i < 3; ++i) {
            GlInt value = 0;
            api.GetIntegeri_v(kGlMaxComputeWorkGroupSize, i, &value);
            report.computeLimits.maxWorkGroupSize[i] = value;
        }
    }

    GlInt single = 0;
    api.GetIntegerv(kGlMaxComputeWorkGroupInvocations, &single);
    report.computeLimits.maxWorkGroupInvocations = single;
    api.GetIntegerv(kGlMaxShaderStorageBufferBindings, &single);
    report.computeLimits.maxShaderStorageBufferBindings = single;
    api.GetIntegerv(kGlMaxShaderStorageBlockSize, &single);
    report.computeLimits.maxShaderStorageBlockSize = single;
    api.GetIntegerv(kGlMaxComputeShaderStorageBlocks, &single);
    report.computeLimits.maxComputeShaderStorageBlocks = single;
    api.GetIntegerv(kGlMaxCombinedShaderStorageBlocks, &single);
    report.computeLimits.maxCombinedShaderStorageBlocks = single;
    // Stage-specific block counts (v0.7.8.1). The draw shader needs a
    // VERTEX-stage block, and that is the count a Mali driver reports as 0.
    api.GetIntegerv(kGlMaxVertexShaderStorageBlocks, &single);
    report.computeLimits.maxVertexShaderStorageBlocks = single;
    api.GetIntegerv(kGlMaxFragmentShaderStorageBlocks, &single);
    report.computeLimits.maxFragmentShaderStorageBlocks = single;

    api.GetIntegerv(kGlMaxTextureSize, &single);
    report.limits.maxTextureSize = single;
    api.GetIntegerv(kGlMaxVertexAttribs, &single);
    report.limits.maxVertexAttribs = single;
    api.GetIntegerv(kGlMaxVertexTextureImageUnits, &single);
    report.limits.maxVertexTextureImageUnits = single;
    api.GetIntegerv(kGlMaxSamples, &single);
    report.limits.maxSamples = single;
    api.GetIntegerv(kGlMajorVersion, &single);
    report.limits.majorVersionQuery = single;
    api.GetIntegerv(kGlMinorVersion, &single);
    report.limits.minorVersionQuery = single;

    noteErrors("LIMIT QUERIES");

    // ---- 3. Entry points that were actually resolved ---------------------
    struct Presence {
        const char* name;
        bool present;
        bool required;
    };
    report.functions.dispatchCompute = api.DispatchCompute != nullptr;
    report.functions.shaderStorageBuffers =
        api.BindBufferBase != nullptr && api.BufferData != nullptr && api.BufferSubData != nullptr;
    report.functions.memoryBarrier = api.MemoryBarrier != nullptr;
    report.functions.fenceSync = api.FenceSync != nullptr && api.ClientWaitSync != nullptr &&
                                 api.DeleteSync != nullptr;
    report.functions.instancedDraw = api.DrawArraysInstanced != nullptr;
    report.functions.indirectDraw = false;   // the table has no indirect entry point
    report.functions.multiDrawIndirect = false;
    report.functions.vertexArrayObjects = api.GenVertexArrays != nullptr &&
                                          api.BindVertexArray != nullptr;

    const Presence presence[] = {
        {"glGetString", api.GetString != nullptr, true},
        {"glGetIntegerv", api.GetIntegerv != nullptr, true},
        {"glGetError", api.GetError != nullptr, false},
        {"glCreateShader", api.CreateShader != nullptr, true},
        {"glShaderSource", api.ShaderSource != nullptr, true},
        {"glCompileShader", api.CompileShader != nullptr, true},
        {"glGetShaderiv", api.GetShaderiv != nullptr, true},
        {"glGetShaderInfoLog", api.GetShaderInfoLog != nullptr, true},
        {"glCreateProgram", api.CreateProgram != nullptr, true},
        {"glAttachShader", api.AttachShader != nullptr, true},
        {"glLinkProgram", api.LinkProgram != nullptr, true},
        {"glGetProgramiv", api.GetProgramiv != nullptr, true},
        {"glGetProgramInfoLog", api.GetProgramInfoLog != nullptr, false},
        {"glUseProgram", api.UseProgram != nullptr, true},
        {"glDeleteProgram", api.DeleteProgram != nullptr, true},
        {"glGenBuffers", api.GenBuffers != nullptr, true},
        {"glBindBuffer", api.BindBuffer != nullptr, true},
        {"glBufferData", api.BufferData != nullptr, true},
        {"glBindBufferBase", api.BindBufferBase != nullptr, true},
        {"glDispatchCompute", api.DispatchCompute != nullptr, true},
        {"glMemoryBarrier", api.MemoryBarrier != nullptr, true},
        {"glFenceSync", api.FenceSync != nullptr, true},
        {"glClientWaitSync", api.ClientWaitSync != nullptr, true},
        {"glDeleteSync", api.DeleteSync != nullptr, true},
        {"glGenVertexArrays", api.GenVertexArrays != nullptr, false},
        {"glBindVertexArray", api.BindVertexArray != nullptr, false},
        {"glDrawArraysInstanced", api.DrawArraysInstanced != nullptr, false},
        {"glGetBufferSubData", api.GetBufferSubData != nullptr, false},
    };
    for (const Presence& entry : presence) {
        GlFunctionCheck check;
        check.name = entry.name;
        check.present = entry.present;
        check.required = entry.required;
        report.functionChecks.push_back(check);
    }

    // ---- 4. What the analyser makes of it --------------------------------
    report.capability = GpuCapabilityProbe::analyse(report.strings, report.functions,
                                                    report.computeLimits);
    if (report.failureReason.empty() && !report.capability.computeUsable()) {
        report.failureReason = report.capability.blockedReason;
    }

    drainGlErrors(api);   // query errors are not attributed to the probe

    noteErrors("FUNCTION PRESENCE");

    // ---- 5. Compile and link the renderer's real programs ----------------
    const bool canCompile = api.CreateShader != nullptr && api.ShaderSource != nullptr &&
                            api.CompileShader != nullptr && api.GetShaderiv != nullptr &&
                            api.CreateProgram != nullptr && api.AttachShader != nullptr &&
                            api.LinkProgram != nullptr && api.GetProgramiv != nullptr &&
                            api.DeleteShader != nullptr && api.DeleteProgram != nullptr;
    if (!canCompile) {
        GlShaderCheck skipped;
        skipped.label = "shader pipeline";
        skipped.infoLog = "SKIPPED: SHADER ENTRY POINTS MISSING FROM THE LOADER";
        report.shaders.push_back(skipped);
    } else {
        GlShaderCheck transform;
        if (!report.capability.computeShaders) {
            transform.label = "transform (compute)";
            transform.infoLog = "SKIPPED: " +
                                (report.capability.blockedReason.empty()
                                     ? std::string("NO COMPUTE STAGE")
                                     : report.capability.blockedReason);
        } else {
            checkProgram(api, "transform (compute)", nullptr, nullptr,
                         GlesComputeBackend::transformShaderSource(), transform);
        }
        report.shaders.push_back(transform);

        GlShaderCheck compact;
        if (!report.capability.computeShaders) {
            compact.label = "compact (compute)";
            compact.infoLog = transform.infoLog;
        } else {
            checkProgram(api, "compact (compute)", nullptr, nullptr,
                         GlesComputeBackend::compactShaderSource(), compact);
        }
        report.shaders.push_back(compact);

        // Compile the draw variant the capability actually selects. A Mali
        // driver reports no vertex-stage shader storage block, so its draw
        // shader is the portable attribute one; compiling the SSBO variant
        // there would report a failure of a program this build never uses.
        const bool attributeDraw =
            report.capability.drawStrategy == GpuCapability::DrawStrategy::VertexAttributes;
        GlShaderCheck draw;
        checkProgram(api,
                     attributeDraw ? "draw (vertex attributes + fragment)"
                                   : "draw (vertex SSBO + fragment)",
                     attributeDraw ? GlesComputeBackend::drawAttributeVertexShaderSource()
                                   : GlesComputeBackend::drawVertexShaderSource(),
                     GlesComputeBackend::drawFragmentShaderSource(), nullptr, draw);
        report.shaders.push_back(draw);

        for (const GlShaderCheck& check : report.shaders) {
            if (!report.failureReason.empty()) break;
            const bool skipped = check.infoLog.rfind("SKIPPED", 0) == 0;
            if (!check.compiled && !skipped) {
                report.failureReason = "PROGRAM " + check.label + " DID NOT COMPILE";
            } else if (check.compiled && !check.linked) {
                report.failureReason = "PROGRAM " + check.label + " DID NOT LINK";
            }
        }
    }

    noteErrors("PROGRAM COMPILATION");

    // ---- 6. One bounded compute dispatch with a verified result ----------
    // v0.7.8.1: the test needs ONE readback path. Buffer mapping is GLES 3.0
    // core; glGetBufferSubData is GLES 3.2 only, so requiring it silently
    // disabled the test on every conformant GLES 3.1 device.
    const bool canReadBack = (api.MapBufferRange != nullptr && api.UnmapBuffer != nullptr) ||
                             api.GetBufferSubData != nullptr;
    if (report.capability.computeUsable() && canReadBack) {
        GlDispatchTest& test = report.dispatch;
        test.attempted = true;
        test.elements = std::min<uint32_t>(
            config.dispatchElements == 0 ? kGlDispatchTestElements : config.dispatchElements,
            kGlDispatchTestElements);

        // local size must divide the element count exactly, so no invocation
        // can write past the end of the buffer.
        const int maxLocal = report.computeLimits.maxWorkGroupSize[0] > 0
                                 ? report.computeLimits.maxWorkGroupSize[0]
                                 : 1;
        uint32_t local = 1;
        for (uint32_t candidate = 1; candidate <= test.elements; ++candidate) {
            if (test.elements % candidate == 0 && candidate <= static_cast<uint32_t>(maxLocal)) {
                local = candidate;
            }
        }
        test.localSize = local;
        test.groups = test.elements / local;
        test.fenceWaitNs = config.fenceWaitNs > 0 ? config.fenceWaitNs : kGlDispatchFenceWaitNs;

        char source[512];
        std::snprintf(source, sizeof(source), kDispatchTestTemplate, test.localSize,
                      test.elements);

        StageBuild stage = compileStage(api, kGlComputeShader, source);
        GlUint program = 0;
        GlUint buffer = 0;
        bool linked = false;
        if (!stage.ok) {
            test.failure = "DISPATCH SHADER DID NOT COMPILE: " +
                           (stage.log.empty() ? std::string("no driver log") : stage.log);
        } else {
            program = api.CreateProgram();
            if (program == 0) {
                test.failure = "glCreateProgram returned 0 for the dispatch test";
            } else {
                api.AttachShader(program, stage.stage);
                api.LinkProgram(program);
                GlInt ok = 0;
                api.GetProgramiv(program, kGlLinkStatus, &ok);
                linked = ok != 0;
                if (!linked) {
                    char log[1024] = {0};
                    GlSizei written = 0;
                    if (api.GetProgramInfoLog != nullptr) {
                        api.GetProgramInfoLog(program, static_cast<GlSizei>(sizeof(log) - 1),
                                              &written, log);
                    }
                    test.failure = "DISPATCH PROGRAM DID NOT LINK: " +
                                   (written > 0 ? std::string(log) : std::string("no driver log"));
                }
            }
            api.DeleteShader(stage.stage);
        }

        if (linked) {
            uint32_t input[kGlDispatchTestElements] = {1, 2, 3, 5, 7, 11, 13, 17};
            for (uint32_t i = 0; i < test.elements; ++i) {
                test.input[i] = input[i];
                test.expected[i] = input[i] * 3u + 1u;
            }

            // v0.7.8.1: the probe changes the current program and the SSBO
            // binding point, so it must put them back. It used to leave its own
            // (then deleted) program current, which made the NEXT renderer that
            // captured GL_CURRENT_PROGRAM record a dead name and fail to restore
            // it. That is exactly the phantom error the harness caught.
            GlInt savedProgram = 0;
            if (api.GetIntegerv != nullptr) api.GetIntegerv(kGlCurrentProgram, &savedProgram);
            GlInt savedGenericBinding = 0;
            if (api.GetIntegerv != nullptr) {
                api.GetIntegerv(kGlShaderStorageBufferBinding, &savedGenericBinding);
            }
            GlInt savedIndexedBinding = 0;
            const bool haveIndexed = api.GetIntegeri_v != nullptr;
            if (haveIndexed) {
                api.GetIntegeri_v(kGlShaderStorageBufferBinding, 0, &savedIndexedBinding);
            }

            api.GenBuffers(1, &buffer);
            if (buffer == 0) {
                test.failure = "glGenBuffers returned 0 for the dispatch test";
            } else {
                api.BindBuffer(kGlShaderStorageBuffer, buffer);
                api.BufferData(kGlShaderStorageBuffer,
                               static_cast<GlSizeiptr>(test.elements * sizeof(uint32_t)), input,
                               kGlDynamicDraw);
                api.BindBufferBase(kGlShaderStorageBuffer, 0, buffer);
                api.UseProgram(program);
                api.DispatchCompute(test.groups, 1, 1);
                api.MemoryBarrier(kGlShaderStorageBarrierBit);

                GlSyncPtr fence = api.FenceSync(kGlSyncGpuCommandsComplete, 0);
                if (fence == nullptr) {
                    test.failure = "glFenceSync returned NULL after the dispatch";
                } else {
                    const auto started = std::chrono::steady_clock::now();
                    const GlEnum wait = api.ClientWaitSync(fence, 0, test.fenceWaitNs);
                    const auto elapsed = std::chrono::steady_clock::now() - started;
                    test.fenceWaitNs = static_cast<uint64_t>(
                        std::chrono::duration_cast<std::chrono::nanoseconds>(elapsed).count());
                    api.DeleteSync(fence);
                    if (wait != kGlConditionSatisfied && wait != kGlAlreadySignaled) {
                        char bufferText[128];
                        std::snprintf(bufferText, sizeof(bufferText),
                                      "COMPUTE DISPATCH DID NOT SIGNAL WITHIN %llu ms",
                                      static_cast<unsigned long long>(kGlDispatchFenceWaitNs /
                                                                      1000000ull));
                        test.failure = bufferText;
                    }
                }

                if (test.failure.empty()) {
                    uint32_t observed[kGlDispatchTestElements] = {0, 0, 0, 0, 0, 0, 0, 0};
                    const GlSizeiptr bytes = static_cast<GlSizeiptr>(
                        test.elements * sizeof(uint32_t));
                    bool read = false;
                    if (api.MapBufferRange != nullptr && api.UnmapBuffer != nullptr) {
                        void* mapped =
                            api.MapBufferRange(kGlShaderStorageBuffer, 0, bytes, kGlMapReadBit);
                        if (mapped != nullptr) {
                            std::memcpy(observed, mapped, static_cast<size_t>(bytes));
                            api.UnmapBuffer(kGlShaderStorageBuffer);
                            read = true;
                        }
                    }
                    if (!read && api.GetBufferSubData != nullptr) {
                        api.GetBufferSubData(kGlShaderStorageBuffer, 0, bytes, observed);
                        read = true;
                    }
                    test.completed = read;
                    if (!read) test.failure = "DISPATCH OUTPUT COULD NOT BE READ BACK";
                    bool matched = true;
                    for (uint32_t i = 0; i < test.elements; ++i) {
                        test.observed[i] = observed[i];
                        if (observed[i] != test.expected[i]) matched = false;
                    }
                    test.passed = matched;
                    if (!matched) test.failure = "DISPATCH OUTPUT DID NOT MATCH THE EXPECTED VALUES";
                }
                // Put the state this block changed back exactly as it was.
                if (haveIndexed && savedIndexedBinding != 0) {
                    api.BindBufferBase(kGlShaderStorageBuffer, 0,
                                       static_cast<GlUint>(savedIndexedBinding));
                }
                if (api.BindBuffer != nullptr) {
                    api.BindBuffer(kGlShaderStorageBuffer,
                                   static_cast<GlUint>(savedGenericBinding));
                }
                if (api.UseProgram != nullptr) {
                    api.UseProgram(static_cast<GlUint>(savedProgram));
                }
                api.DeleteBuffers(1, &buffer);
            }
        }
        if (program != 0) api.DeleteProgram(program);
        if (!test.passed && report.failureReason.empty()) {
            report.failureReason = "COMPUTE DISPATCH TEST FAILED: " +
                                   (test.failure.empty() ? std::string("no reason reported")
                                                         : test.failure);
        }
    } else if (report.capability.computeUsable()) {
        report.dispatch.attempted = false;
        report.dispatch.failure =
            "SKIPPED: NO BUFFER READBACK ENTRY POINT (glMapBufferRange OR "
            "glGetBufferSubData)";
    } else {
        report.dispatch.failure = "SKIPPED: " + (report.capability.blockedReason.empty()
                                                    ? std::string("COMPUTE NOT USABLE")
                                                    : report.capability.blockedReason);
    }

    noteErrors("DISPATCH TEST");
    report.glErrors += drainGlErrors(api);
    if (report.glErrors > 0 && report.failureReason.empty()) {
        char buffer[160];
        std::snprintf(buffer, sizeof(buffer), "PROBE CALLS RAISED %u GL ERROR(S), FIRST AT %s",
                      report.glErrors,
                      report.firstErrorStep.empty() ? "AN UNRECORDED STEP"
                                                    : report.firstErrorStep.c_str());
        report.failureReason = buffer;
    }
}

// ---------------------------------------------------------------------------
// Report text
// ---------------------------------------------------------------------------

std::string glDiagnosticTimestampUtc() {
    const std::time_t now = std::time(nullptr);
    std::tm parts{};
#if defined(_WIN32)
    gmtime_s(&parts, &now);
#else
    gmtime_r(&now, &parts);
#endif
    char buffer[80];
    std::snprintf(buffer, sizeof(buffer), "%04d-%02d-%02dT%02d:%02d:%02dZ",
                  parts.tm_year + 1900, parts.tm_mon + 1, parts.tm_mday, parts.tm_hour,
                  parts.tm_min, parts.tm_sec);
    return std::string(buffer);
}

std::string buildGlDiagnosticLog(const GlDiagnosticReport& report,
                                 const GlContextIdentity& context,
                                 const std::string& timestampUtc) {
    std::string out;
    auto line = [&out](const std::string& text) {
        out += text;
        out += '\n';
    };
    auto pairLine = [&line](const char* label, const std::string& value) {
        line(std::string(label) + ": " + (value.empty() ? std::string("(empty string)") : value));
    };
    auto intLine = [&line](const char* label, int value) {
        line(std::string(label) + ": " + std::to_string(value));
    };

    line("FLEET APEX - OPENGL ES RUNTIME DIAGNOSTIC");
    pairLine("REPORT TIME", timestampUtc);
    pairLine("SHADER TAG", report.shaderVersionTag);
    pairLine("PLATFORM", report.platformLine);
    pairLine("RUNTIME", report.runtimeStatus);
    pairLine("CONTEXT ID", glContextQueryStateName(report.contextQuery));
    pairLine("CONTEXT", context.valid ? context.key() : std::string("NO CURRENT CONTEXT"));
    intLine("CONTEXT CURRENT", context.valid ? 1 : 0);
    pairLine("RESULT", report.passed() ? "PASSED" : "FAILED");
    pairLine("FAILURE", report.failureReason);
    line("");

    line("--- CONTEXT STRINGS ---");
    pairLine("GL_VERSION", report.strings.version);
    pairLine("GL_VENDOR", report.strings.vendor);
    pairLine("GL_RENDERER", report.strings.renderer);
    pairLine("GL_SHADING_LANGUAGE_VERSION", report.strings.shadingLanguage);
    line("");

    line("--- EXTENSIONS ---");
    intLine("GL_NUM_EXTENSIONS", report.extensionCount);
    pairLine("GL_EXTENSIONS", report.extensionsRaw);
    line("");
    line("CHECKED EXTENSIONS:");
    for (const GlExtensionCheck& check : report.extensions) {
        line("  " + check.name + ": " + (check.present ? "PRESENT" : "ABSENT"));
    }
    line("");

    line("--- LIMITS ---");
    intLine("GL_MAX_TEXTURE_SIZE", report.limits.maxTextureSize);
    intLine("GL_MAX_VERTEX_ATTRIBS", report.limits.maxVertexAttribs);
    intLine("GL_MAX_VERTEX_TEXTURE_IMAGE_UNITS", report.limits.maxVertexTextureImageUnits);
    intLine("GL_MAX_SAMPLES", report.limits.maxSamples);
    intLine("GL_MAJOR_VERSION (query)", report.limits.majorVersionQuery);
    intLine("GL_MINOR_VERSION (query)", report.limits.minorVersionQuery);
    line("");

    line("--- COMPUTE LIMITS ---");
    line("GL_MAX_COMPUTE_WORK_GROUP_COUNT: " +
         std::to_string(report.computeLimits.maxWorkGroupCount[0]) + " " +
         std::to_string(report.computeLimits.maxWorkGroupCount[1]) + " " +
         std::to_string(report.computeLimits.maxWorkGroupCount[2]));
    line("GL_MAX_COMPUTE_WORK_GROUP_SIZE: " +
         std::to_string(report.computeLimits.maxWorkGroupSize[0]) + " " +
         std::to_string(report.computeLimits.maxWorkGroupSize[1]) + " " +
         std::to_string(report.computeLimits.maxWorkGroupSize[2]));
    intLine("GL_MAX_COMPUTE_WORK_GROUP_INVOCATIONS",
            report.computeLimits.maxWorkGroupInvocations);
    intLine("GL_MAX_SHADER_STORAGE_BUFFER_BINDINGS",
            report.computeLimits.maxShaderStorageBufferBindings);
    intLine("GL_MAX_SHADER_STORAGE_BLOCK_SIZE", report.computeLimits.maxShaderStorageBlockSize);
    intLine("GL_MAX_COMPUTE_SHADER_STORAGE_BLOCKS",
            report.computeLimits.maxComputeShaderStorageBlocks);
    intLine("GL_MAX_COMBINED_SHADER_STORAGE_BLOCKS",
            report.computeLimits.maxCombinedShaderStorageBlocks);
    intLine("GL_MAX_VERTEX_SHADER_STORAGE_BLOCKS",
            report.computeLimits.maxVertexShaderStorageBlocks);
    intLine("GL_MAX_FRAGMENT_SHADER_STORAGE_BLOCKS",
            report.computeLimits.maxFragmentShaderStorageBlocks);
    line("");

    line("--- ENTRY POINTS ---");
    for (const GlFunctionCheck& check : report.functionChecks) {
        line("  " + check.name + ": " + (check.present ? "PRESENT" : "MISSING") +
             (check.required ? " (required)" : ""));
    }
    line("");

    line("--- PROGRAMS ---");
    for (const GlShaderCheck& check : report.shaders) {
        line("  " + check.label + ": " +
             (check.compiled ? "COMPILED" : "NOT COMPILED") + ", " +
             (check.linked ? "LINKED" : "NOT LINKED"));
        if (!check.infoLog.empty()) line("    driver log: " + check.infoLog);
    }
    line("");

    line("--- COMPUTE DISPATCH TEST ---");
    line(std::string("  state: ") +
         (report.dispatch.passed ? "PASSED"
                                 : (report.dispatch.attempted ? "FAILED" : "NOT ATTEMPTED")));
    intLine("  elements", static_cast<int>(report.dispatch.elements));
    intLine("  local size", static_cast<int>(report.dispatch.localSize));
    intLine("  work groups", static_cast<int>(report.dispatch.groups));
    line("  fence wait: " + std::to_string(report.dispatch.fenceWaitNs) + " ns");
    if (report.dispatch.attempted) {
        std::string input;
        std::string expected;
        std::string observed;
        for (uint32_t i = 0; i < report.dispatch.elements; ++i) {
            if (i != 0) {
                input += ' ';
                expected += ' ';
                observed += ' ';
            }
            input += std::to_string(report.dispatch.input[i]);
            expected += std::to_string(report.dispatch.expected[i]);
            observed += std::to_string(report.dispatch.observed[i]);
        }
        pairLine("  input", input);
        pairLine("  expected", expected);
        pairLine("  observed", observed);
    }
    pairLine("  failure", report.dispatch.failure);
    line("");

    line("--- CAPABILITY CONCLUSION ---");
    pairLine("  conclusion", capabilityConclusion(report.capability));
    pairLine("  tier", tierId(report.capability.tier()));
    pairLine("  compute usable", report.capability.computeUsable() ? "YES" : "NO");
    pairLine("  blocked reason", report.capability.blockedReason);
    intLine("  probe GL errors", static_cast<int>(report.glErrors));
    if (!report.firstErrorStep.empty()) {
        line("  first error step: " + report.firstErrorStep);
    }
    line("");

    line("--- SCOPE ---");
    line("This report describes the GL context that was current when the probe ran.");
    line("Running the probe does not grant renderer ownership: the coordinator stays");
    line("VANILLA_OWNED, no scene is bound and no frame is drawn by FLEET APEX.");
    return out;
}

// ---------------------------------------------------------------------------
// Runner
// ---------------------------------------------------------------------------

GlDiagnosticRunner::GlDiagnosticRunner() = default;
GlDiagnosticRunner::~GlDiagnosticRunner() = default;

void GlDiagnosticRunner::setRuntime(IGlesRuntime* runtime) {
    if (m_runtime == runtime) return;
    m_runtime = runtime;
    // A new platform layer means the old report can describe a different
    // driver. Drop it rather than showing a report nobody measured.
    m_cache.invalidate();
}

void GlDiagnosticRunner::setExportDirectory(const std::string& directory) {
    m_directory = directory;
}

void GlDiagnosticRunner::request() {
    // A request during a run is ignored: the run is already the diagnostic.
    if (m_outcome.state == GlProbeState::Running) return;
    m_outcome.state = GlProbeState::Pending;
    // A new request gets its own bounded wait, so a previous timeout cannot
    // make the next attempt expire before it starts.
    m_outcome.contextWaitAttempts = 0;
    m_outcome.failureReason.clear();
}

void GlDiagnosticRunner::publishFailureLog(const GlContextIdentity& context) {
    // A failure report describes THIS failed attempt only. Keeping the previous
    // context's driver strings, limits or capability here would publish data
    // measured on a context that is gone.
    m_outcome.report = GlDiagnosticReport();
    GlDiagnosticReport& report = m_outcome.report;
    if (report.platformLine.empty() && m_runtime != nullptr) {
        report.platformLine = m_runtime->platformLine();
    }
    if (report.runtimeStatus.empty() && m_runtime != nullptr) {
        report.runtimeStatus = m_runtime->loadStatus();
    }
    if (m_runtime != nullptr) {
        report.contextQuery = describeQueryState(m_runtime, context);
    }
    report.failureReason = m_outcome.failureReason;
    report.contextKey = context.key();
    report.contextValid = context.valid;

    m_logText = buildGlDiagnosticLog(report, context, glDiagnosticTimestampUtc());
    m_outcome.savedPath.clear();
    m_outcome.exportError.clear();
    if (m_directory.empty()) return;
    std::string path;
    std::string writeError;
    if (writeLog(&path, &writeError)) {
        m_outcome.savedPath = path;
    } else {
        m_outcome.exportError = writeError;
    }
}

bool GlDiagnosticRunner::service(std::string* error) {
    const bool waiting = m_outcome.state == GlProbeState::WaitingForContext;
    if (m_outcome.state != GlProbeState::Pending && !waiting) return false;

    if (m_runtime == nullptr) {
        m_outcome.state = GlProbeState::Failed;
        m_outcome.failureReason = "PLATFORM GL LAYER NOT INSTALLED";
        publishFailureLog(GlContextIdentity());
        if (error) *error = m_outcome.failureReason;
        return true;
    }
    if (!m_runtime->loaded()) {
        m_outcome.state = GlProbeState::Failed;
        m_outcome.failureReason =
            m_runtime->loadStatus().empty() ? "PLATFORM GL LAYER NOT LOADED" : m_runtime->loadStatus();
        m_outcome.contextValid = false;
        publishFailureLog(GlContextIdentity());
        if (error) *error = m_outcome.failureReason;
        return true;
    }

    // A cached report is only ever returned for the SAME context: the cache
    // compares the EGL handles, and a different context replaces the entry and
    // increments contextChanges().
    const GlContextIdentity context = m_runtime->currentContext();

    m_outcome.contextValid = context.valid;
    m_outcome.contextKey = context.key();
    m_outcome.exportError.clear();

    if (!context.valid) {
        // A platform that cannot identify the context at all (no
        // eglGetCurrentContext) must not spend the bounded wait: waiting cannot
        // make a missing entry point appear. It fails now, with the exact
        // platform line, and the failure report stays exportable.
        if (m_runtime->contextQueryState() == GlContextQueryState::Unsupported) {
            m_outcome.state = GlProbeState::Failed;
            m_outcome.failureReason =
                "CONTEXT IDENTIFICATION UNSUPPORTED: eglGetCurrentContext IS NOT "
                "AVAILABLE AND NO GL QUERY WAS USED AS A SUBSTITUTE";
            publishFailureLog(context);
            if (error) *error = m_outcome.failureReason;
            return true;
        }

        // The context is thread-local on Android, so this is the normal answer
        // on a frame where the game has not made its context current yet. The
        // request is RETAINED and re-checked on a later frame: one cheap EGL
        // query per frame, never the full diagnostic and never a GL call.
        ++m_outcome.contextWaitAttempts;
        if (m_outcome.contextWaitAttempts < m_outcome.maxContextWaitAttempts) {
            m_outcome.state = GlProbeState::WaitingForContext;
            m_outcome.failureReason = "WAITING FOR GAME RENDER CONTEXT (attempt " +
                                      std::to_string(m_outcome.contextWaitAttempts) + " of " +
                                      std::to_string(m_outcome.maxContextWaitAttempts) + ")";
            if (error) *error = m_outcome.failureReason;
            return false;
        }
        m_outcome.state = GlProbeState::TimedOut;
        m_outcome.failureReason =
            "TIMED OUT AFTER " + std::to_string(m_outcome.maxContextWaitAttempts) +
            " RENDER FRAMES: NO CURRENT GL CONTEXT ON THE RENDER THREAD";
        // The failure report is written and exportable even though no GL query
        // could run, so the player is never left with "NOT PROBED" and no reason.
        publishFailureLog(context);
        if (error) *error = m_outcome.failureReason;
        return true;
    }
    m_outcome.contextWaitAttempts = 0;

    if (!m_forceRefresh && m_cache.validFor(context)) {
        m_outcome.report = *m_cache.report();
        m_outcome.state = m_outcome.report.passed() ? GlProbeState::Complete
                                                    : GlProbeState::Failed;
        m_outcome.failureReason = m_outcome.report.failureReason;
        m_outcome.fromCache = true;
        ++m_outcome.cacheHits;
        if (error) error->clear();
        return true;
    }
    m_forceRefresh = false;

    m_outcome.state = GlProbeState::Running;
    m_outcome.fromCache = false;

    GlProbeConfig config;
    GlDiagnosticReport report;
    runGlesContextDiagnostics(m_runtime->api(), config, report);
    report.platformLine = m_runtime->platformLine();
    report.runtimeStatus = m_runtime->loadStatus();
    report.contextQuery = describeQueryState(m_runtime, context);
    report.contextKey = context.key();
    report.contextValid = context.valid;

    m_outcome.report = report;
    m_outcome.failureReason = report.failureReason;
    m_outcome.state = report.passed() ? GlProbeState::Complete : GlProbeState::Failed;
    ++m_outcome.runs;

    m_cache.store(context, report);

    m_logText = buildGlDiagnosticLog(report, context, glDiagnosticTimestampUtc());
    std::string path;
    std::string writeError;
    if (!m_directory.empty()) {
        if (writeLog(&path, &writeError)) {
            m_outcome.savedPath = path;
        } else {
            m_outcome.exportError = writeError;
        }
    }
    if (error) *error = m_outcome.failureReason;
    return true;
}

bool GlDiagnosticRunner::writeLog(std::string* path, std::string* error) const {
    if (m_logText.empty()) {
        if (error) *error = "NO DIAGNOSTIC REPORT HAS BEEN PRODUCED YET";
        return false;
    }
    if (m_directory.empty()) {
        if (error) *error = "NO DIAGNOSTIC DIRECTORY IS CONFIGURED";
        return false;
    }
    std::error_code ec;
    std::filesystem::create_directories(m_directory, ec);
    if (ec && !std::filesystem::exists(m_directory)) {
        if (error) *error = "COULD NOT CREATE " + m_directory + ": " + ec.message();
        return false;
    }
    const std::filesystem::path target = std::filesystem::path(m_directory) / kGlDiagnosticLogName;
    std::ofstream file(target, std::ios::binary | std::ios::trunc);
    if (!file) {
        if (error) *error = "COULD NOT OPEN " + target.string();
        return false;
    }
    file.write(m_logText.data(), static_cast<std::streamsize>(m_logText.size()));
    if (!file) {
        if (error) *error = "WRITE FAILED FOR " + target.string();
        return false;
    }
    if (path) *path = target.string();
    return true;
}

bool GlDiagnosticRunner::exportLog(std::string* path, std::string* error) const {
    return writeLog(path, error);
}

} // namespace renderer
} // namespace fleetapex
