/**
 * FLEET APEX v0.7.8 - OpenGL ES runtime diagnostics for the ACTIVE game context
 *
 * This is the runtime half of `GpuCapabilityProbe`. The analyser only decides
 * what a reported version/limit set means; this module actually asks the
 * driver, compiles the renderer's three real programs, runs one bounded compute
 * dispatch and checks the bytes that come back.
 *
 * ---------------------------------------------------------------------------
 * RULES
 * ---------------------------------------------------------------------------
 *   - `service()` must run on the thread that owns the current GL context.
 *     On Android that is the Cocos2d render thread, reached from the
 *     `CCDirector::drawScene` hook - never a worker thread and never the UI
 *     thread.
 *   - The probe never creates, replaces or shares a context. It uses whatever
 *     context the game already has current and fails honestly when there is
 *     none.
 *   - No `glFinish`. The dispatch test uses a fence with a bounded wait
 *     (250 ms) and is a one-shot diagnostic, never part of a frame.
 *   - The one readback in this file is the dispatch test's own output. The
 *     renderer's frame path still has no readback.
 *   - GL state that the probe changes (program, SSBO binding 0, VAO) is
 *     captured first and restored afterwards. Objects the probe creates are
 *     deleted. Everything else the probe only READS.
 *   - Nothing here is allowed to touch renderer ownership. The coordinator is
 *     not referenced from this file.
 *   - The report is cached per GL context. A different context (new surface,
 *     new EGLContext, level-driven context loss) invalidates it, so a stale
 *     report can never describe a context that is gone.
 *
 * Every string in the report comes from the driver or from a step that
 * actually ran. A step that could not run says why, and a capability is only
 * ever "usable" when it was measured.
 */

#ifndef FLEET_APEX_GLES_DIAGNOSTICS_H
#define FLEET_APEX_GLES_DIAGNOSTICS_H

#include "Engine/Renderer/GlesApi.h"
#include "Engine/Renderer/GpuCapabilityProbe.h"

#include <cstdint>
#include <memory>
#include <string>
#include <vector>

namespace fleetapex {
namespace renderer {

/// Name of the exported report inside the diagnostics directory.
constexpr const char* kGlDiagnosticLogName = "fleet-gl-diagnostics.txt";

/// Fence wait for the dispatch test. It bounds the diagnostic, so a hung driver
/// reports a timeout instead of stalling the game.
constexpr uint64_t kGlDispatchFenceWaitNs = 250000000ull;

/// Rendered frames the probe may WAIT for the game's GL context before it gives
/// up. The check is cheap (one eglGetCurrentContext per frame), no GL query runs
/// before the context exists, and the request is retained rather than failed on
/// the first attempt: a probe requested at load time can arrive before the
/// render thread has made its context current.
constexpr uint32_t kGlMaxContextWaitAttempts = 120;

/// Elements in the dispatch test buffer. Small on purpose: the test proves that
/// a compute program writes the exact expected bytes, not that the GPU is fast.
constexpr uint32_t kGlDispatchTestElements = 8;

/// Which GL context is current. Filled by the platform layer; the values are
/// opaque handles, never game objects.
struct GlContextIdentity {
    void* eglDisplay = nullptr;
    void* eglContext = nullptr;
    void* eglSurface = nullptr;
    bool valid = false;

    /// Stable, log-safe key. Empty when the identity is not valid.
    std::string key() const;
    bool sameAs(const GlContextIdentity& other) const;
};

/// How a platform answers "which GL context is current on this thread?".
/// `Unsupported` means the EGL query entry point is missing, so no answer can
/// be verified and the runner must fail at once instead of waiting.
/// `Valid` and `NoContext` are the two answers the EGL query itself can give.
enum class GlContextQueryState : uint8_t {
    Valid = 0,
    NoContext,
    Unsupported
};

/// Log-safe name of a context-query state. Never null.
const char* glContextQueryStateName(GlContextQueryState state);

/// Platform boundary. Android implements this with dlopen("libGLESv2.so") and
/// eglGetCurrentContext; every other target returns an explicitly unavailable
/// runtime instead of pretending a context exists.
class IGlesRuntime {
public:
    virtual ~IGlesRuntime() = default;
    /// True when the platform layer resolved its library and entry points.
    virtual bool loaded() const = 0;
    /// Exact reason when `loaded()` is false, otherwise a short success line.
    virtual const std::string& loadStatus() const = 0;
    /// The context that is current on the calling thread. `valid == false` when
    /// there is none, which is a normal answer on a non-render thread.
    virtual GlContextIdentity currentContext() const = 0;
    /// How `currentContext()` reaches its answer. The default assumes the
    /// implementation answers with EGL handles, which is what a test runtime
    /// does; the Android adapter overrides it with its resolved entry points.
    virtual GlContextQueryState contextQueryState() const {
        return GlContextQueryState::Valid;
    }
    /// The resolved entry-point table. Only meaningful when `loaded()`.
    virtual const GlesApi& api() const = 0;
    /// One line for the report: platform, library and any loader notes.
    virtual std::string platformLine() const = 0;
};

/// Dynamic-library lookup for the platform GL runtime. The Android build
/// passes dlopen/dlsym/dlerror. Host tests inject a fake table so the
/// missing-library, missing-symbol and no-context-query branches run through
/// the same adapter code. The table has no platform-specific types.
struct GlesLibraryLookup {
    void* (*open)(const char* name) = nullptr;
    void* (*symbol)(void* handle, const char* name) = nullptr;
    const char* (*error)() = nullptr;
    /// Releases a handle returned by open(). When null, handles cannot be
    /// closed, so a fake table that omits close() must not expect cleanup.
    void (*close)(void* handle) = nullptr;
};

/// Compile-time target architecture label used in the runtime platform line.
/// Android arm64 builds report "arm64/aarch64"; ARM32 builds report
/// "arm32/armeabi-v7a". Never returns null.
const char* glesRuntimeArchitectureLabel();

/// Build the runtime platform line from explicit labels. Exposed so host tests
/// verify the ARM64 and ARM32 Android labels without an Android build.
std::string buildGlesRuntimePlatformLine(const char* platform, const char* arch,
                                         bool eglLibraryResolved, bool eglContextResolved,
                                         bool eglDisplayResolved, bool eglSurfaceResolved,
                                         const std::string& notes);

/// The platform implementation. Never returns nullptr.
std::unique_ptr<IGlesRuntime> createPlatformGlesRuntime();

/// The loader adapter with an injected lookup table. The default factory uses
/// dlopen/dlsym on Android and the unavailable runtime on every other target;
/// this overload compiles the same loader logic on all targets for host tests.
std::unique_ptr<IGlesRuntime> createPlatformGlesRuntime(const GlesLibraryLookup& lookup);

// ---------------------------------------------------------------------------
// Report model
// ---------------------------------------------------------------------------

struct GlExtensionCheck {
    std::string name;
    bool present = false;
};

struct GlFunctionCheck {
    std::string name;
    bool present = false;
    /// True when the compute pipeline cannot work without this entry point.
    bool required = false;
};

struct GlShaderCheck {
    std::string label;
    /// True when the shader stage was created, compiled and linked.
    bool compiled = false;
    bool linked = false;
    /// Driver info log, verbatim. Empty when the driver wrote nothing.
    std::string infoLog;
};

struct GlDispatchTest {
    bool attempted = false;
    bool completed = false;
    bool passed = false;
    uint32_t elements = 0;
    uint32_t localSize = 0;
    uint32_t groups = 0;
    uint32_t input[kGlDispatchTestElements] = {0, 0, 0, 0, 0, 0, 0, 0};
    uint32_t expected[kGlDispatchTestElements] = {0, 0, 0, 0, 0, 0, 0, 0};
    uint32_t observed[kGlDispatchTestElements] = {0, 0, 0, 0, 0, 0, 0, 0};
    uint64_t fenceWaitNs = 0;
    /// Exact reason when the test did not pass.
    std::string failure;
};

/// General context limits the compute report also needs.
struct GlContextLimits {
    int maxTextureSize = 0;
    int maxVertexAttribs = 0;
    int maxVertexTextureImageUnits = 0;
    int maxSamples = 0;
    int majorVersionQuery = 0;
    int minorVersionQuery = 0;
    int shaderStorageBufferBinding = 0;
    int vertexArrayBinding = 0;
};

struct GlDiagnosticReport {
    /// True when a context handle was available and the driver answered.
    bool contextValid = false;
    std::string contextKey;
    std::string platformLine;
    /// The platform loader's own status: whether the runtime loaded and which
    /// EGL entry points it resolved. Printed even when no context existed.
    std::string runtimeStatus;
    /// How the context identity was obtained. Printed for every report, so an
    /// unsupported platform says so instead of implying a hidden GL probe.
    GlContextQueryState contextQuery = GlContextQueryState::Unsupported;
    std::string shaderVersionTag;

    GlesContextStrings strings;
    std::string extensionsRaw;
    int extensionCount = 0;
    std::vector<GlExtensionCheck> extensions;

    GlContextLimits limits;
    GlesComputeLimits computeLimits;
    GlesFunctionPresence functions;
    std::vector<GlFunctionCheck> functionChecks;
    std::vector<GlShaderCheck> shaders;
    GlDispatchTest dispatch;

    GpuCapability capability;
    /// Empty when every step ran. Otherwise the exact step and reason.
    std::string failureReason;
    /// GL errors the probe's own calls produced. Pre-existing errors are not
    /// attributed to the probe.
    uint32_t glErrors = 0;
    /// The probe STEP that raised the first error (v0.7.8.1). Without it a
    /// driver error was reported with no location, which is a bug report nobody
    /// can act on.
    std::string firstErrorStep;

    bool passed() const { return contextValid && failureReason.empty(); }
};

// ---------------------------------------------------------------------------
// Probe execution
// ---------------------------------------------------------------------------

struct GlProbeConfig {
    uint64_t fenceWaitNs = kGlDispatchFenceWaitNs;
    uint32_t dispatchElements = kGlDispatchTestElements;
};

/// Run every diagnostic step against the supplied entry-point table. The caller
/// guarantees that a GL context is current on this thread. Never throws.
///
/// The report is always filled as far as the driver allowed, so a failure still
/// says which strings and limits were readable.
void runGlesContextDiagnostics(const GlesApi& api, const GlProbeConfig& config,
                               GlDiagnosticReport& report);

/// The whole report as a portable text file. Deterministic for a given report.
std::string buildGlDiagnosticLog(const GlDiagnosticReport& report, const GlContextIdentity& context,
                                 const std::string& timestampUtc);

/// UTC timestamp in ISO-8601 form. Only used to label a report.
std::string glDiagnosticTimestampUtc();

// ---------------------------------------------------------------------------
// Per-context cache
// ---------------------------------------------------------------------------

/// One cached report per GL context. A different context invalidates the entry:
/// the invalidation is counted, never silent.
class GlDiagnosticCache {
public:
    /// True when a report for this context is cached.
    bool validFor(const GlContextIdentity& context) const;
    /// The cached report, or nullptr. Never returns a report for another
    /// context.
    const GlDiagnosticReport* report() const { return m_hasReport ? &m_report : nullptr; }
    /// Store a report for this context, replacing any other context's entry.
    void store(const GlContextIdentity& context, const GlDiagnosticReport& report);
    /// Drop the entry. Counted as one invalidation.
    void invalidate();
    /// Context changes observed by store().
    uint64_t contextChanges() const { return m_contextChanges; }
    uint64_t invalidations() const { return m_invalidations; }
    std::string contextKey() const { return m_context.key(); }

private:
    GlContextIdentity m_context;
    GlDiagnosticReport m_report;
    bool m_hasReport = false;
    uint64_t m_contextChanges = 0;
    uint64_t m_invalidations = 0;
};

// ---------------------------------------------------------------------------
// Runner
// ---------------------------------------------------------------------------

enum class GlProbeState : uint8_t {
    NotRun = 0,
    Pending,
    /// The request is retained: no GL context was current on the render thread
    /// yet. The render hook asks again on the next frame.
    WaitingForContext,
    Running,
    Complete,
    Failed,
    /// The bounded context wait expired. A failure report is still produced.
    TimedOut
};

const char* glProbeStateName(GlProbeState state);
const char* glProbeStateId(GlProbeState state);

struct GlDiagnosticOutcome {
    GlProbeState state = GlProbeState::NotRun;
    GlDiagnosticReport report;
    /// Why the last run failed. Empty after a passing run.
    std::string failureReason;
    /// Where the last run wrote its log. Empty when the write failed.
    std::string savedPath;
    /// Why the export failed, when it did.
    std::string exportError;
    bool contextValid = false;
    std::string contextKey;
    bool fromCache = false;
    uint64_t runs = 0;
    uint64_t cacheHits = 0;
    /// Frames spent waiting for the game's GL context in the current request.
    uint32_t contextWaitAttempts = 0;
    uint32_t maxContextWaitAttempts = kGlMaxContextWaitAttempts;

    /// True once the request reached a terminal state (success or failure).
    bool terminal() const {
        return state == GlProbeState::Complete || state == GlProbeState::Failed ||
               state == GlProbeState::TimedOut;
    }
};

/// Owns the platform runtime, the cache and the last outcome. FleetCore creates
/// exactly one and never runs more than one probe at a time.
class GlDiagnosticRunner {
public:
    GlDiagnosticRunner();
    ~GlDiagnosticRunner();
    GlDiagnosticRunner(const GlDiagnosticRunner&) = delete;
    GlDiagnosticRunner& operator=(const GlDiagnosticRunner&) = delete;

    /// Replace the platform runtime. The runner does NOT own it.
    void setRuntime(IGlesRuntime* runtime);
    IGlesRuntime* runtime() const { return m_runtime; }

    /// Folder that receives the exported log. Empty disables the automatic save;
    /// a passing run is still reported in memory.
    void setExportDirectory(const std::string& directory);
    const std::string& exportDirectory() const { return m_directory; }

    /// Ask for one probe. Safe to call from a UI callback: it only sets a flag.
    void request();
    /// True while the request still needs the render thread: queued, or waiting
    /// for the game's GL context to become current.
    bool pending() const {
        return m_outcome.state == GlProbeState::Pending ||
               m_outcome.state == GlProbeState::WaitingForContext;
    }

    /// Execute a pending probe on the calling thread. Returns true when a probe
    /// actually ran (or the cache answered) in this call. This is the
    /// render-thread entry point: the platform layer refuses with "NO CURRENT
    /// GL CONTEXT" when the calling thread has no context.
    bool service(std::string* error);

    /// Force a fresh run even when the cache holds this context, e.g. after a
    /// context change the platform layer cannot see.
    void requestRefresh() { m_forceRefresh = true; }

    const GlDiagnosticOutcome& outcome() const { return m_outcome; }

    /// Exportable text of the last run. Empty before the first run.
    const std::string& logText() const { return m_logText; }

    /// Write the current log into the export directory. Returns true when the
    /// file was written; `path` receives where it went.
    bool exportLog(std::string* path, std::string* error) const;

    GlDiagnosticCache& cache() { return m_cache; }
    const GlDiagnosticCache& cache() const { return m_cache; }

private:
    IGlesRuntime* m_runtime = nullptr;
    GlDiagnosticCache m_cache;
    GlDiagnosticOutcome m_outcome;
    std::string m_directory;
    std::string m_logText;
    bool m_forceRefresh = false;

    bool writeLog(std::string* path, std::string* error) const;
    /// Fill the report with the failure context (platform line, context, exact
    /// reason) and write it, so a failed probe is still exportable.
    void publishFailureLog(const GlContextIdentity& context);
};

} // namespace renderer
} // namespace fleetapex

#endif // FLEET_APEX_GLES_DIAGNOSTICS_H
