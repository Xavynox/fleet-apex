/**
 * FLEET APEX v0.7.10 - platform GLES runtime loader tests
 *
 * These tests drive the REAL loader adapter in PlatformGlesRuntime.cpp with an
 * injected library lookup table. The same code runs on Android with
 * dlopen/dlsym/dlerror; here the table is a fake, so the host exercises:
 *
 *   - successful resolution and a valid current-context identity,
 *   - a missing libGLESv2.so (LIBNOTFOUND),
 *   - missing libEGL or missing EGL entry points (context query UNSUPPORTED),
 *   - missing GL entry points and the eglGetProcAddress fallback,
 *   - a resolved EGL query that reports "no context current",
 *   - independent handles per runtime instance,
 *   - the unchanged non-Android default factory.
 *
 * Scope: loader logic only. No real library, driver, GL call or Android device
 * is involved, and none is claimed.
 */

#include "Engine/Renderer/EglContextQuery.h"
#include "Engine/Renderer/GlesDiagnostics.h"

#include <cstdio>
#include <cstring>
#include <string>

namespace {

int g_checks = 0;
int g_failures = 0;
const char* g_currentTest = "";

void fail(const char* file, int line, const std::string& message) {
    ++g_failures;
    std::printf("  FAIL %s:%d [%s] %s\n", file, line, g_currentTest, message.c_str());
}

#define CHECK(cond)                                                          \
    do {                                                                     \
        ++g_checks;                                                          \
        if (!(cond)) fail(__FILE__, __LINE__, "expected: " #cond);           \
    } while (false)

#define REQUIRE(cond)                                                        \
    do {                                                                     \
        ++g_checks;                                                          \
        if (!(cond)) {                                                       \
            fail(__FILE__, __LINE__, "required: " #cond);                    \
            return;                                                          \
        }                                                                    \
    } while (false)

using namespace fleetapex::renderer;

bool contains(const std::string& text, const char* needle) {
    return text.find(needle) != std::string::npos;
}

template <typename Fn>
void* toSymbol(Fn fn) {
    void* symbol = nullptr;
    static_assert(sizeof(Fn) == sizeof(void*), "function pointer size assumed");
    std::memcpy(&symbol, &fn, sizeof(Fn));
    return symbol;
}

/// A fake GL entry point. It is only stored, never called.
void fakeGlFunction() {}

struct FakeLoaderState {
    void* glesHandle = reinterpret_cast<void*>(0x1001);
    void* eglHandle = reinterpret_cast<void*>(0x1002);
    bool openGles = true;
    bool openEgl = true;
    bool glesSymbols = true;
    bool getString = true;
    bool getIntegerv = true;
    bool eglContextSymbol = true;
    bool eglSurfaceSymbol = true;
    bool eglDisplaySymbol = true;
    bool eglProcAddressSymbol = true;
    bool eglProcReturnsGl = false;
    int openCalls = 0;
    int symbolCalls = 0;
    int lastSurfaceAttribute = 0;
    void* currentContext = nullptr;
    void* currentSurface = reinterpret_cast<void*>(0x3001);
    void* currentDisplay = reinterpret_cast<void*>(0x3002);
};

FakeLoaderState g_fake;

void resetFake() {
    g_fake = FakeLoaderState();
}

void* fakeEglGetCurrentContext() {
    return g_fake.currentContext;
}

void* fakeEglGetCurrentSurface(int attribute) {
    g_fake.lastSurfaceAttribute = attribute;
    return g_fake.currentSurface;
}

void* fakeEglGetCurrentDisplay() {
    return g_fake.currentDisplay;
}

void* fakeEglGetProcAddress(const char* name) {
    if (name == nullptr || !g_fake.eglProcReturnsGl) return nullptr;
    if (std::strcmp(name, "glGetString") == 0) {
        return g_fake.getString ? toSymbol(&fakeGlFunction) : nullptr;
    }
    if (std::strcmp(name, "glGetIntegerv") == 0) {
        return g_fake.getIntegerv ? toSymbol(&fakeGlFunction) : nullptr;
    }
    return nullptr;
}

void* fakeOpen(const char* name) {
    ++g_fake.openCalls;
    if (name == nullptr) return nullptr;
    if (std::strcmp(name, "libGLESv2.so") == 0) {
        return g_fake.openGles ? g_fake.glesHandle : nullptr;
    }
    if (std::strcmp(name, "libEGL.so") == 0) {
        return g_fake.openEgl ? g_fake.eglHandle : nullptr;
    }
    return nullptr;
}

void* fakeSymbol(void* handle, const char* name) {
    ++g_fake.symbolCalls;
    if (handle == nullptr || name == nullptr) return nullptr;
    if (handle == g_fake.eglHandle) {
        if (std::strcmp(name, "eglGetCurrentContext") == 0) {
            return g_fake.eglContextSymbol ? toSymbol(&fakeEglGetCurrentContext) : nullptr;
        }
        if (std::strcmp(name, "eglGetCurrentSurface") == 0) {
            return g_fake.eglSurfaceSymbol ? toSymbol(&fakeEglGetCurrentSurface) : nullptr;
        }
        if (std::strcmp(name, "eglGetCurrentDisplay") == 0) {
            return g_fake.eglDisplaySymbol ? toSymbol(&fakeEglGetCurrentDisplay) : nullptr;
        }
        if (std::strcmp(name, "eglGetProcAddress") == 0) {
            return g_fake.eglProcAddressSymbol ? toSymbol(&fakeEglGetProcAddress) : nullptr;
        }
        return nullptr;
    }
    if (handle == g_fake.glesHandle) {
        if (!g_fake.glesSymbols) return nullptr;
        if (std::strcmp(name, "glGetString") == 0) {
            return g_fake.getString ? toSymbol(&fakeGlFunction) : nullptr;
        }
        if (std::strcmp(name, "glGetIntegerv") == 0) {
            return g_fake.getIntegerv ? toSymbol(&fakeGlFunction) : nullptr;
        }
        if (std::strncmp(name, "gl", 2) == 0) return toSymbol(&fakeGlFunction);
        return nullptr;
    }
    return nullptr;
}

const char* fakeError() {
    return "fake: library not found";
}

GlesLibraryLookup fakeLookup() {
    GlesLibraryLookup lookup;
    lookup.open = &fakeOpen;
    lookup.symbol = &fakeSymbol;
    lookup.error = &fakeError;
    return lookup;
}

void testResolvedRuntime() {
    g_currentTest = "resolved runtime";
    resetFake();
    g_fake.currentContext = reinterpret_cast<void*>(0x1234);
    g_fake.currentSurface = reinterpret_cast<void*>(0x1235);
    g_fake.currentDisplay = reinterpret_cast<void*>(0x1236);

    std::unique_ptr<IGlesRuntime> runtime =
        createPlatformGlesRuntime(fakeLookup());
    REQUIRE(runtime != nullptr);
    CHECK(runtime->loaded());
    CHECK(runtime->loadStatus() == "LOADED");
    CHECK(runtime->contextQueryState() == GlContextQueryState::Valid);
    CHECK(runtime->api().GetString != nullptr);
    CHECK(runtime->api().GetIntegerv != nullptr);
    CHECK(runtime->api().CreateShader != nullptr);
    CHECK(g_fake.openCalls == 2);
    CHECK(g_fake.symbolCalls > 0);
    CHECK(runtime->platformLine() ==
          "android arm64/aarch64 - libGLESv2 via dlopen, libEGL resolved, "
          "eglGetCurrentContext=RESOLVED, eglGetCurrentDisplay=RESOLVED, "
          "eglGetCurrentSurface=RESOLVED");

    const GlContextIdentity identity = runtime->currentContext();
    CHECK(identity.valid);
    CHECK(identity.eglContext == g_fake.currentContext);
    CHECK(identity.eglSurface == g_fake.currentSurface);
    CHECK(identity.eglDisplay == g_fake.currentDisplay);
    CHECK(g_fake.lastSurfaceAttribute == kEglDrawSurfaceToken);
}

void testMissingLibrary() {
    g_currentTest = "missing library";
    resetFake();
    g_fake.openGles = false;

    std::unique_ptr<IGlesRuntime> runtime =
        createPlatformGlesRuntime(fakeLookup());
    REQUIRE(runtime != nullptr);
    CHECK(!runtime->loaded());
    CHECK(runtime->loadStatus() ==
          "LIBNOTFOUND: could not dlopen libGLESv2.so (fake: library not found)");
    CHECK(runtime->contextQueryState() == GlContextQueryState::Unsupported);
    CHECK(!runtime->currentContext().valid);
    CHECK(runtime->api().GetString == nullptr);
    CHECK(runtime->platformLine() ==
          "android - LIBNOTFOUND: could not dlopen libGLESv2.so "
          "(fake: library not found)");
    CHECK(g_fake.openCalls == 2);

    // A lookup with no open function cannot load anything either.
    GlesLibraryLookup empty;
    std::unique_ptr<IGlesRuntime> unconfigured =
        createPlatformGlesRuntime(empty);
    REQUIRE(unconfigured != nullptr);
    CHECK(!unconfigured->loaded());
    CHECK(unconfigured->loadStatus() == "LIBNOTFOUND: no library lookup provided");
    CHECK(unconfigured->contextQueryState() == GlContextQueryState::Unsupported);
}

void testMissingEglLibraryAndSymbols() {
    g_currentTest = "missing EGL library";
    resetFake();
    g_fake.openEgl = false;

    std::unique_ptr<IGlesRuntime> noEgl =
        createPlatformGlesRuntime(fakeLookup());
    REQUIRE(noEgl != nullptr);
    CHECK(noEgl->loaded());
    CHECK(noEgl->loadStatus() == "LOADED");
    CHECK(noEgl->contextQueryState() == GlContextQueryState::Unsupported);
    CHECK(contains(noEgl->platformLine(), "libEGL NOT resolved"));
    CHECK(contains(noEgl->platformLine(), "eglGetCurrentContext=MISSING"));
    CHECK(contains(noEgl->platformLine(),
                   "context identity UNSUPPORTED: no GL query is used as a substitute"));
    CHECK(!noEgl->currentContext().valid);

    g_currentTest = "missing EGL symbols";
    resetFake();
    g_fake.eglContextSymbol = false;
    g_fake.eglSurfaceSymbol = false;
    g_fake.eglDisplaySymbol = false;

    std::unique_ptr<IGlesRuntime> noSymbols =
        createPlatformGlesRuntime(fakeLookup());
    REQUIRE(noSymbols != nullptr);
    CHECK(noSymbols->loaded());
    CHECK(noSymbols->loadStatus() == "LOADED");
    CHECK(noSymbols->contextQueryState() == GlContextQueryState::Unsupported);
    const std::string line = noSymbols->platformLine();
    CHECK(contains(line, "libEGL resolved"));
    CHECK(contains(line, "eglGetCurrentContext=MISSING"));
    CHECK(contains(line, "eglGetCurrentDisplay=MISSING"));
    CHECK(contains(line, "eglGetCurrentSurface=MISSING"));
    CHECK(contains(line, "no GL query is used as a substitute"));
    CHECK(!noSymbols->currentContext().valid);

    // Only eglGetCurrentContext missing: resolution succeeds otherwise, but the
    // context query is still reported as unsupported, not guessed.
    g_currentTest = "missing eglGetCurrentContext";
    resetFake();
    g_fake.eglContextSymbol = false;
    g_fake.currentContext = reinterpret_cast<void*>(0x1234);

    std::unique_ptr<IGlesRuntime> noContextSymbol =
        createPlatformGlesRuntime(fakeLookup());
    REQUIRE(noContextSymbol != nullptr);
    CHECK(noContextSymbol->loaded());
    CHECK(noContextSymbol->contextQueryState() == GlContextQueryState::Unsupported);
    CHECK(contains(noContextSymbol->platformLine(),
                   "eglGetCurrentContext=MISSING"));
    CHECK(contains(noContextSymbol->platformLine(),
                   "eglGetCurrentDisplay=RESOLVED"));
    CHECK(!noContextSymbol->currentContext().valid);
}

void testMissingGlEntryPointsAndProcFallback() {
    g_currentTest = "missing GL entry points";
    resetFake();
    g_fake.getString = false;

    std::unique_ptr<IGlesRuntime> noGetString =
        createPlatformGlesRuntime(fakeLookup());
    REQUIRE(noGetString != nullptr);
    CHECK(!noGetString->loaded());
    CHECK(noGetString->loadStatus() ==
          "ENTRY POINTS MISSING: glGetString or glGetIntegerv unresolved");
    CHECK(contains(noGetString->platformLine(),
                   "android - ENTRY POINTS MISSING"));

    resetFake();
    g_fake.getIntegerv = false;
    std::unique_ptr<IGlesRuntime> noGetIntegerv =
        createPlatformGlesRuntime(fakeLookup());
    REQUIRE(noGetIntegerv != nullptr);
    CHECK(!noGetIntegerv->loaded());
    CHECK(noGetIntegerv->loadStatus() ==
          "ENTRY POINTS MISSING: glGetString or glGetIntegerv unresolved");

    resetFake();
    g_fake.glesSymbols = false;
    std::unique_ptr<IGlesRuntime> noSymbols =
        createPlatformGlesRuntime(fakeLookup());
    REQUIRE(noSymbols != nullptr);
    CHECK(!noSymbols->loaded());
    CHECK(noSymbols->loadStatus() ==
          "ENTRY POINTS MISSING: glGetString or glGetIntegerv unresolved");
    CHECK(noSymbols->api().GetString == nullptr);

    g_currentTest = "eglGetProcAddress fallback";
    resetFake();
    g_fake.glesSymbols = false;
    g_fake.eglProcReturnsGl = true;

    std::unique_ptr<IGlesRuntime> fallback =
        createPlatformGlesRuntime(fakeLookup());
    REQUIRE(fallback != nullptr);
    CHECK(fallback->loaded());
    CHECK(fallback->loadStatus() == "LOADED");
    CHECK(fallback->api().GetString != nullptr);
    CHECK(fallback->api().GetIntegerv != nullptr);
    CHECK(fallback->contextQueryState() == GlContextQueryState::Valid);
    CHECK(contains(fallback->platformLine(), "optional entry point(s) unresolved"));
}

void testNoCurrentContext() {
    g_currentTest = "no current context";
    resetFake();
    g_fake.currentContext = nullptr;

    std::unique_ptr<IGlesRuntime> runtime =
        createPlatformGlesRuntime(fakeLookup());
    REQUIRE(runtime != nullptr);
    CHECK(runtime->loaded());
    CHECK(runtime->loadStatus() == "LOADED");
    // The query is supported; the driver answer is "no context on this thread".
    CHECK(runtime->contextQueryState() == GlContextQueryState::Valid);
    const GlContextIdentity identity = runtime->currentContext();
    CHECK(!identity.valid);
    CHECK(identity.key().empty());
}

void testInstancesAreIndependent() {
    g_currentTest = "independent instances";
    resetFake();
    g_fake.currentContext = reinterpret_cast<void*>(0x4010);

    std::unique_ptr<IGlesRuntime> first =
        createPlatformGlesRuntime(fakeLookup());
    REQUIRE(first != nullptr);
    REQUIRE(first->loaded());
    const std::string firstLine = first->platformLine();

    resetFake();
    g_fake.openGles = false;
    g_fake.currentContext = reinterpret_cast<void*>(0x4010);
    std::unique_ptr<IGlesRuntime> second =
        createPlatformGlesRuntime(fakeLookup());
    REQUIRE(second != nullptr);
    CHECK(!second->loaded());
    CHECK(second->contextQueryState() == GlContextQueryState::Unsupported);

    // The failed second runtime must not change the first one's handles or
    // resolved entry points.
    CHECK(first->loaded());
    CHECK(first->loadStatus() == "LOADED");
    CHECK(first->contextQueryState() == GlContextQueryState::Valid);
    CHECK(first->platformLine() == firstLine);
    CHECK(first->api().GetString != nullptr);
    CHECK(first->currentContext().valid);
    CHECK(second->api().GetString == nullptr);
}

void testDefaultFactoryOnHost() {
    g_currentTest = "default factory stays unavailable on host";
    resetFake();

    std::unique_ptr<IGlesRuntime> runtime = createPlatformGlesRuntime();
    REQUIRE(runtime != nullptr);
    CHECK(!runtime->loaded());
    CHECK(runtime->loadStatus() == "PLATFORM LAYER NOT AVAILABLE ON THIS TARGET");
    CHECK(runtime->contextQueryState() == GlContextQueryState::Unsupported);
    CHECK(runtime->platformLine() ==
          "non-android target - no runtime GL loader in this build");
    CHECK(!runtime->currentContext().valid);
    CHECK(runtime->api().GetString == nullptr);
    CHECK(g_fake.openCalls == 0);
}

} // namespace

int main() {
    std::printf("FLEET APEX v0.7.10 platform GLES runtime loader tests\n\n");

    testResolvedRuntime();
    testMissingLibrary();
    testMissingEglLibraryAndSymbols();
    testMissingGlEntryPointsAndProcFallback();
    testNoCurrentContext();
    testInstancesAreIndependent();
    testDefaultFactoryOnHost();

    std::printf("\n%d checks, %d failure%s\n", g_checks, g_failures,
                g_failures == 1 ? "" : "s");
    return g_failures == 0 ? 0 : 1;
}
