/**
 * FLEET APEX v0.7.8 - FLEET Render Core tests
 *
 * These tests cover the parts of the new renderer that are pure C++ and
 * therefore deterministic on a host machine:
 *
 *   - stable handles that cannot survive slot reuse,
 *   - descriptor validation and bounded storage,
 *   - a deterministic batch layout that a change of position cannot reorder,
 *   - dirty-state tracking, no-op suppression, bounded journals and resync,
 *   - CPU reference transforms, colour, culling and compaction order,
 *   - CPU/GPU parity detection (including deliberate mismatches),
 *   - context capability rules (GLES 2, 3.0, 3.1, missing entry points),
 *   - hybrid scheduling, failure limits and thermal fallback,
 *   - the GLES backend driven by a MOCK driver: compile, upload, dispatch,
 *     fence, slot reuse, draw and failure states,
 *   - the ownership state machine and its refusal of illegal transitions.
 *
 * NOT covered here, and never implied: real driver compilation, real GPU
 * execution, in-game rendering and visual parity on a device.
 */

#include "Engine/Renderer/BatchLayout.h"
#include "Engine/Renderer/BatchObservation.hpp"
#include "Engine/Renderer/BatchOwnership.hpp"
#include "Engine/Renderer/CocosBatchAdapter.hpp"
#include "Engine/Renderer/RendererBackendSelection.hpp"
#include "Engine/Renderer/RendererBenchmark.hpp"
#include "Engine/Renderer/ShadowRenderer.hpp"
#include "Engine/Renderer/ComputeScheduler.h"
#include "Engine/Renderer/CpuReferenceRenderer.h"
#include "Engine/Renderer/DynamicStateBridge.h"
#include "Engine/Renderer/GlesApi.h"
#include "Engine/Renderer/GlesComputeBackend.h"
#include "Engine/Renderer/EglContextQuery.h"
#include "Engine/Renderer/GlesDiagnostics.h"
#include "Engine/Renderer/GpuCapabilityProbe.h"
#include "Engine/Renderer/RenderDescriptorDatabase.h"
#include "Engine/Renderer/RenderParity.h"
#include "Engine/Renderer/RendererCoordinator.h"
#include "Engine/Renderer/RenderTypes.h"
#include "Engine/Renderer/SceneObjectRegistry.h"

#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <string>
#include <vector>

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
            fail(__FILE__, __LINE__, "required: " #cond);                     \
            return;                                                          \
        }                                                                    \
    } while (false)

using namespace fleetapex::renderer;

bool near(float a, float b, float tolerance = 0.001f) {
    return std::fabs(a - b) <= tolerance;
}

SpriteDescriptor makeDescriptor(uint32_t id, uint16_t sheet, int16_t layer, int16_t order,
                                BlendKind blend = BlendKind::Alpha) {
    SpriteDescriptor d;
    d.spriteId = id;
    d.parentObjectId = id;
    d.sheetId = sheet;
    d.textureRect = Rect{0.f, 0.f, 32.f, 32.f, true};
    d.quadSize = Vec2{32.f, 32.f};
    d.zLayer = layer;
    d.zOrder = order;
    d.blend = blend;
    return d;
}

// ---------------------------------------------------------------------------
// Mock GLES driver
// ---------------------------------------------------------------------------
struct MockDriver {
    int shaderCreates = 0;
    int programs = 0;
    int buffers = 0;
    int vaos = 0;
    int dispatches = 0;
    int draws = 0;
    int fences = 0;
    int fencesDeleted = 0;
    int buffersDeleted = 0;
    int memoryBarriers = 0;
    unsigned lastBarrier = 0;
    unsigned lastDrawInstances = 0;
    unsigned lastProgram = 0;
    int attribEnables = 0;
    int attribDisables = 0;
    int attribDivisors = 0;
    int attribPointers = 0;
    unsigned long long lastPointerOffset = 0;
    unsigned lastDivisor = 0;
    int arrayBufferBinds = 0;
    unsigned currentProgram = 0;
    bool compileFails = false;
    bool linkFails = false;
    bool fenceSignalled = false;
    bool drawFails = false;
};

MockDriver g_mock;

const GlChar* mockGetString(GlEnum) { return "OpenGL ES 3.1 Mock"; }
void mockGetIntegerv(GlEnum pname, GlInt* out) {
    if (out == nullptr) return;
    if (pname == kGlCurrentProgram) {
        *out = static_cast<GlInt>(g_mock.currentProgram);
    } else {
        *out = 0;
    }
}
GlEnum mockGetError() { return g_mock.drawFails ? 0x0500u : kGlNoError; }
GlUint mockCreateShader(GlEnum) {
    ++g_mock.shaderCreates;
    return static_cast<GlUint>(100 + g_mock.shaderCreates);
}
void mockShaderSource(GlUint, GlSizei, const GlChar* const*, const GlInt*) {}
void mockCompileShader(GlUint) {}
void mockGetShaderiv(GlUint, GlEnum pname, GlInt* out) {
    if (out == nullptr) return;
    *out = (pname == kGlCompileStatus && g_mock.compileFails) ? 0 : 1;
}
void mockGetShaderInfoLog(GlUint, GlSizei, GlSizei*, GlChar* log) {
    if (log != nullptr) log[0] = '\0';
}
void mockDeleteShader(GlUint) {}
GlUint mockCreateProgram() {
    ++g_mock.programs;
    return static_cast<GlUint>(500 + g_mock.programs);
}
void mockAttachShader(GlUint, GlUint) {}
void mockLinkProgram(GlUint) {}
void mockGetProgramiv(GlUint, GlEnum pname, GlInt* out) {
    if (out == nullptr) return;
    *out = (pname == kGlLinkStatus && g_mock.linkFails) ? 0 : 1;
}
void mockGetProgramInfoLog(GlUint, GlSizei, GlSizei*, GlChar* log) {
    if (log != nullptr) log[0] = '\0';
}
void mockUseProgram(GlUint program) {
    g_mock.currentProgram = program;
    g_mock.lastProgram = program;
}
void mockDeleteProgram(GlUint) {}
GlInt mockGetUniformLocation(GlUint, const GlChar*) { return 1; }
void mockUniform1i(GlInt, GlInt) {}
void mockUniform1f(GlInt, float) {}
void mockUniform4f(GlInt, float, float, float, float) {}
void mockUniformMatrix4fv(GlInt, GlSizei, GlBoolean, const float*) {}
void mockGenBuffers(GlSizei n, GlUint* out) {
    g_mock.buffers += n;
    if (out != nullptr) {
        for (GlSizei i = 0; i < n; ++i) out[i] = static_cast<GlUint>(200 + g_mock.buffers + i);
    }
}
void mockBindBuffer(GlEnum target, GlUint) {
    if (target == kGlArrayBuffer) ++g_mock.arrayBufferBinds;
}
void mockBufferData(GlEnum, GlSizeiptr, const void*, GlEnum) {}
void mockBufferSubData(GlEnum, GlIntptr, GlSizeiptr, const void*) {}
void mockDeleteBuffers(GlSizei n, const GlUint*) { g_mock.buffersDeleted += n; }
void mockBindBufferBase(GlEnum, GlUint, GlUint) {}
void mockDispatchCompute(GlUint, GlUint, GlUint) { ++g_mock.dispatches; }
void mockMemoryBarrier(GlBitfield bits) {
    ++g_mock.memoryBarriers;
    g_mock.lastBarrier = bits;
}
GlSyncPtr mockFenceSync(GlEnum, GlBitfield) {
    ++g_mock.fences;
    return reinterpret_cast<GlSyncPtr>(static_cast<std::uintptr_t>(0x1));
}
GlEnum mockClientWaitSync(GlSyncPtr, GlBitfield, GlUint64) {
    return g_mock.fenceSignalled ? kGlAlreadySignaled : 0u;
}
void mockDeleteSync(GlSyncPtr) { ++g_mock.fencesDeleted; }
void mockGenVertexArrays(GlSizei n, GlUint* out) {
    g_mock.vaos += n;
    if (out != nullptr) out[0] = 300;
}
void mockBindVertexArray(GlUint) {}
void mockDeleteVertexArrays(GlSizei, const GlUint*) {}
void mockEnableVertexAttribArray(GlUint) { ++g_mock.attribEnables; }
void mockDisableVertexAttribArray(GlUint) { ++g_mock.attribDisables; }
void mockVertexAttribPointer(GlUint index, GlInt, GlEnum, GlBoolean, GlSizei,
                             const void* offset) {
    ++g_mock.attribPointers;
    // Attribute 0 names the start of the batch's record block.
    if (index == 0) {
        g_mock.lastPointerOffset =
            static_cast<unsigned long long>(reinterpret_cast<std::uintptr_t>(offset));
    }
}
void mockVertexAttribDivisor(GlUint, GlUint divisor) {
    ++g_mock.attribDivisors;
    g_mock.lastDivisor = static_cast<unsigned>(divisor);
}
void mockDrawArraysInstanced(GlEnum, GlInt, GlSizei, GlSizei count) {
    ++g_mock.draws;
    g_mock.lastDrawInstances = static_cast<unsigned>(count);
}
void mockActiveTexture(GlEnum) {}
void mockBindTexture(GlEnum, GlUint) {}
void mockBlendFunc(GlEnum, GlEnum) {}
void mockBlendEquation(GlEnum) {}
void mockEnable(GlEnum) {}
void mockDisable(GlEnum) {}
GlBoolean mockIsEnabled(GlEnum) { return 1; }

GlesApi makeMockApi() {
    GlesApi api;
    api.GetString = mockGetString;
    api.GetIntegerv = mockGetIntegerv;
    api.GetError = mockGetError;
    api.CreateShader = mockCreateShader;
    api.ShaderSource = mockShaderSource;
    api.CompileShader = mockCompileShader;
    api.GetShaderiv = mockGetShaderiv;
    api.GetShaderInfoLog = mockGetShaderInfoLog;
    api.DeleteShader = mockDeleteShader;
    api.CreateProgram = mockCreateProgram;
    api.AttachShader = mockAttachShader;
    api.LinkProgram = mockLinkProgram;
    api.GetProgramiv = mockGetProgramiv;
    api.GetProgramInfoLog = mockGetProgramInfoLog;
    api.UseProgram = mockUseProgram;
    api.DeleteProgram = mockDeleteProgram;
    api.GetUniformLocation = mockGetUniformLocation;
    api.Uniform1i = mockUniform1i;
    api.Uniform1f = mockUniform1f;
    api.Uniform4f = mockUniform4f;
    api.UniformMatrix4fv = mockUniformMatrix4fv;
    api.GenBuffers = mockGenBuffers;
    api.BindBuffer = mockBindBuffer;
    api.BufferData = mockBufferData;
    api.BufferSubData = mockBufferSubData;
    api.DeleteBuffers = mockDeleteBuffers;
    api.BindBufferBase = mockBindBufferBase;
    api.DispatchCompute = mockDispatchCompute;
    api.MemoryBarrier = mockMemoryBarrier;
    api.FenceSync = mockFenceSync;
    api.ClientWaitSync = mockClientWaitSync;
    api.DeleteSync = mockDeleteSync;
    api.GenVertexArrays = mockGenVertexArrays;
    api.BindVertexArray = mockBindVertexArray;
    api.DeleteVertexArrays = mockDeleteVertexArrays;
    api.EnableVertexAttribArray = mockEnableVertexAttribArray;
    api.DisableVertexAttribArray = mockDisableVertexAttribArray;
    api.VertexAttribPointer = mockVertexAttribPointer;
    api.VertexAttribDivisor = mockVertexAttribDivisor;
    api.DrawArraysInstanced = mockDrawArraysInstanced;
    api.ActiveTexture = mockActiveTexture;
    api.BindTexture = mockBindTexture;
    api.BlendFunc = mockBlendFunc;
    api.BlendEquation = mockBlendEquation;
    api.Enable = mockEnable;
    api.Disable = mockDisable;
    api.IsEnabled = mockIsEnabled;
    return api;
}

GlesFunctionPresence fullFunctions() {
    GlesFunctionPresence f;
    f.dispatchCompute = true;
    f.shaderStorageBuffers = true;
    f.memoryBarrier = true;
    f.fenceSync = true;
    f.instancedDraw = true;
    f.instancedAttributes = true;
    f.vertexArrayObjects = true;
    return f;
}

GlesComputeLimits fullLimits() {
    GlesComputeLimits l;
    l.maxWorkGroupCount[0] = 65535;
    l.maxWorkGroupCount[1] = 65535;
    l.maxWorkGroupCount[2] = 65535;
    l.maxWorkGroupSize[0] = 128;
    l.maxWorkGroupSize[1] = 128;
    l.maxWorkGroupSize[2] = 64;
    l.maxWorkGroupInvocations = 128;
    l.maxShaderStorageBufferBindings = 8;
    l.maxShaderStorageBlockSize = 65536;
    l.maxComputeShaderStorageBlocks = 8;
    l.maxCombinedShaderStorageBlocks = 16;
    return l;
}

GlesContextStrings gles31Strings() {
    GlesContextStrings s;
    s.vendor = "ARM";
    s.renderer = "Mali-G52";
    s.version = "OpenGL ES 3.1 v1.r32p1";
    s.shadingLanguage = "OpenGL ES GLSL ES 3.10";
    s.extensions = "GL_EXT_multi_draw_indirect GL_EXT_disjoint_timer_query";
    return s;
}

GpuCapability computeCapability() {
    return GpuCapabilityProbe::analyse(gles31Strings(), fullFunctions(), fullLimits());
}

CameraState cameraAt(float cx, float cy, float halfSize) {
    CameraState camera;
    camera.worldToView = translation(-cx, -cy);
    camera.visibleWorld = Rect{cx - halfSize, cy - halfSize, cx + halfSize, cy + halfSize, true};
    camera.valid = true;
    return camera;
}

// ---------------------------------------------------------------------------
// Math and types
// ---------------------------------------------------------------------------
void testTransformMath() {
    g_currentTest = "transform-math";
    CHECK(near(transformPoint(Mat2x3(), Vec2{3.f, 4.f}).x, 3.f));
    CHECK(near(transformPoint(Mat2x3(), Vec2{3.f, 4.f}).y, 4.f));

    const Mat2x3 t = multiply(translation(10.f, 0.f), translation(0.f, 5.f));
    CHECK(near(t.tx, 10.f));
    CHECK(near(t.ty, 5.f));

    const Mat2x3 s = multiply(translation(10.f, 10.f), scaling(2.f, 3.f));
    const Vec2 p = transformPoint(s, Vec2{1.f, 1.f});
    CHECK(near(p.x, 12.f));
    CHECK(near(p.y, 13.f));

    const Mat2x3 r = rotationRadians(1.5707964f);
    const Vec2 q = transformPoint(r, Vec2{1.f, 0.f});
    CHECK(near(q.x, 0.f, 0.0005f));
    CHECK(near(q.y, 1.f, 0.0005f));

    const Mat2x3 combined = multiply(translation(5.f, 0.f), rotationRadians(0.f));
    CHECK(near(combined.tx, 5.f));
    CHECK(!isFinite(Vec2{std::nanf(""), 0.f}));
    CHECK(isFinite(Mat2x3()));
    CHECK(near(expand(Rect{0.f, 0.f, 1.f, 1.f, true}, 2.f).minX, -2.f));
    CHECK(expand(Rect{}, 2.f).valid == false);
    CHECK(intersects(Rect{}, Rect{}));
}

// ---------------------------------------------------------------------------
// Registry
// ---------------------------------------------------------------------------
void testRegistry() {
    g_currentTest = "registry";
    SceneObjectRegistry registry(8);
    const uint32_t a = registry.add(1001, 5001);
    REQUIRE(a != kInvalidHandle);
    CHECK(registry.contains(a));
    CHECK(registry.liveCount() == 1);
    CHECK(registry.handleFor(1001) == a);

    CHECK(registry.add(1001, 5002) == kInvalidHandle);   // duplicate
    CHECK(registry.duplicateRejections() == 1);
    CHECK(registry.add(0, 5003) == kInvalidHandle);      // no identity
    CHECK(registry.invalidRejections() == 1);
    CHECK(registry.liveCount() == 1);

    CHECK(registry.remove(a));
    CHECK(!registry.contains(a));
    CHECK(registry.lookup(a) == nullptr);
    CHECK(registry.handleFor(1001) == kInvalidHandle);

    const uint32_t b = registry.add(1001, 5004);
    REQUIRE(b != kInvalidHandle);
    CHECK(b != a);                                       // generation changed
    CHECK(!registry.contains(a));                        // stale handle refused
    CHECK(registry.contains(b));
    CHECK(!registry.remove(a));
    CHECK(registry.staleRejections() == 1);
    CHECK(registry.contains(b));

    registry.invalidateAll();
    CHECK(!registry.contains(b));
    CHECK(registry.liveCount() == 0);
    CHECK(registry.epoch() == 1);

    SceneObjectRegistry small(2);
    CHECK(small.add(1, 1) != 0);
    CHECK(small.add(2, 2) != 0);
    CHECK(small.add(3, 3) == 0);
    CHECK(small.fullRejections() == 1);
}

// ---------------------------------------------------------------------------
// Descriptor database
// ---------------------------------------------------------------------------
void testDescriptorDatabase() {
    g_currentTest = "descriptor-database";
    RenderDescriptorDatabase db(2);
    SpriteDescriptor d = makeDescriptor(1, 11, 0, 0);
    CHECK(RenderDescriptorDatabase::validate(d).empty());

    std::string error;
    CHECK(db.set(d, &error));
    CHECK(error.empty());
    CHECK(db.size() == 1);
    CHECK(db.staticRevision() == 1);
    REQUIRE(db.find(1) != nullptr);
    CHECK(db.find(1)->revision == 1);

    CHECK(db.set(d, &error));
    CHECK(db.size() == 1);            // upsert, not a duplicate
    CHECK(db.staticRevision() == 2);

    SpriteDescriptor bad = d;
    bad.spriteId = 0;
    CHECK(!db.set(bad, &error));
    CHECK(!error.empty());
    CHECK(db.writesRejected() == 1);

    bad = d;
    bad.spriteId = 2;
    bad.quadSize = Vec2{0.f, 32.f};
    CHECK(!db.set(bad));

    bad = d;
    bad.spriteId = 2;
    bad.anchor = Vec2{1.5f, 0.5f};
    CHECK(!db.set(bad));

    bad = d;
    bad.spriteId = 2;
    bad.textureRect = Rect{4.f, 4.f, 4.f, 8.f, true};
    CHECK(!db.set(bad));

    CHECK(db.set(makeDescriptor(2, 11, 0, 0)));
    CHECK(!db.set(makeDescriptor(3, 11, 0, 0)));   // full
    CHECK(db.overflowRejections() == 1);
    CHECK(db.size() == 2);

    CHECK(db.remove(1));
    CHECK(db.find(1) == nullptr);
    CHECK(db.size() == 1);
}

// ---------------------------------------------------------------------------
// Batch layout
// ---------------------------------------------------------------------------
BatchLayout layoutOf(std::vector<SpriteDescriptor> descriptors, size_t maxBatches = 64) {
    RenderDescriptorDatabase db(64);
    for (const SpriteDescriptor& d : descriptors) db.set(d);
    return buildBatchLayout(db, maxBatches);
}

void testBatchLayout() {
    g_currentTest = "batch-layout";
    const std::vector<SpriteDescriptor> forward{
        makeDescriptor(1, 11, 0, 0), makeDescriptor(2, 12, 0, 0),
        makeDescriptor(3, 11, 0, 1), makeDescriptor(4, 11, -1, 0)};
    const std::vector<SpriteDescriptor> reverse{forward[3], forward[2], forward[1], forward[0]};

    const BatchLayout a = layoutOf(forward);
    const BatchLayout b = layoutOf(reverse);
    REQUIRE(a.valid);
    REQUIRE(b.valid);
    REQUIRE(a.entries.size() == 4);
    for (size_t i = 0; i < a.entries.size(); ++i) {
        CHECK(a.entries[i].spriteId == b.entries[i].spriteId);   // insertion order independent
        CHECK(a.entries[i].order == i);
    }

    CHECK(a.batches.size() == 3);   // layer -1 sheet 11, layer 0 sheet 11, layer 0 sheet 12
    CHECK(a.batches[0].key.zLayer == -1);
    CHECK(a.batches[1].key.sheetId == 11);
    CHECK(a.batches[2].key.sheetId == 12);
    CHECK(a.batches[1].count == 2);
    CHECK(a.batches[1].first == 1);
    CHECK(a.batches[0].sortKey < a.batches[1].sortKey);
    CHECK(a.batches[1].sortKey < a.batches[2].sortKey);

    // A structural change bumps the layout revision; a position change does not
    // exist in the layout at all.
    CHECK(a.structuralRevision != 0);
    const BatchLayout limited = layoutOf(forward, 1);
    CHECK(!limited.valid);
    CHECK(limited.overflow);
    CHECK(limited.entries.empty());
    CHECK(limited.batches.empty());
}

// ---------------------------------------------------------------------------
// Dynamic state bridge
// ---------------------------------------------------------------------------
void testDynamicBridge() {
    g_currentTest = "dynamic-bridge";
    DynamicStateBridge bridge(3);
    bridge.beginSession(7);
    CHECK(bridge.hasSession());
    CHECK(bridge.sessionGeneration() == 7);

    GroupCombinationState g;
    g.transform = translation(5.f, 0.f);

    CHECK(!bridge.onGroupCombinationChanged(1, g, 6));   // stale session
    CHECK(bridge.staleEventCount() == 1);
    CHECK(bridge.groupCount() == 0);

    CHECK(bridge.onGroupCombinationChanged(1, g, 7));
    CHECK(bridge.groupCount() == 1);
    CHECK(bridge.dynamicRevision() == 1);
    CHECK(bridge.pendingUpdates().size() == 1);

    CHECK(!bridge.onGroupCombinationChanged(1, g, 7));    // no-op: no revision, no entry
    CHECK(bridge.dynamicRevision() == 1);
    CHECK(bridge.pendingUpdates().size() == 1);

    g.opacity = 0.5f;
    CHECK(bridge.onGroupCombinationChanged(1, g, 7));
    CHECK(bridge.dynamicRevision() == 2);
    CHECK(bridge.groupCombination(1) != nullptr);
    CHECK(near(bridge.groupCombination(1)->opacity, 0.5f));

    ColorChannelState c;
    c.color = Color{1.f, 0.f, 0.f, 1.f};
    CHECK(bridge.onColorChannelChanged(2, c, 7));
    CHECK(bridge.colorCount() == 1);

    std::vector<DynamicStateBridge::JournalEntry> updates;
    REQUIRE(bridge.consumeUpdates(updates));
    CHECK(updates.size() == 3);
    CHECK(bridge.pendingUpdates().empty());

    // Overflow: capacity 3, one entry per change.
    GroupCombinationState g2;
    g2.opacity = 0.25f;
    CHECK(bridge.onGroupCombinationChanged(2, g2, 7));
    CHECK(bridge.onGroupCombinationChanged(3, g2, 7));
    CHECK(bridge.onGroupCombinationChanged(4, g2, 7));
    CHECK(!bridge.onGroupCombinationChanged(5, g2, 7));   // journal full
    CHECK(bridge.needsResync());
    CHECK(bridge.overflowCount() == 1);
    CHECK(!bridge.consumeUpdates(updates));
    CHECK(updates.empty());
    CHECK(!bridge.onGroupCombinationChanged(6, g2, 7));   // deltas refused until resync

    bridge.clearResync();
    CHECK(!bridge.needsResync());
    CHECK(bridge.consumeUpdates(updates));

    bridge.beginSession(8);   // new level drops everything
    CHECK(bridge.groupCount() == 0);
    CHECK(bridge.dynamicRevision() == 0);
    CHECK(!bridge.onGroupCombinationChanged(1, g, 7));
}

// ---------------------------------------------------------------------------
// CPU reference
// ---------------------------------------------------------------------------
struct SceneFixture {
    RenderDescriptorDatabase db{64};
    BatchLayout layout;
    DynamicStateBridge bridge;
    CpuReferenceRenderer reference{64, 64};

    bool build(std::vector<SpriteDescriptor> descriptors) {
        db.clear();
        for (const SpriteDescriptor& d : descriptors) {
            if (!db.set(d)) return false;
        }
        layout = buildBatchLayout(db, 64);
        bridge.beginSession(1);
        return layout.valid;
    }
};

void testReferenceOrderAndCulling() {
    g_currentTest = "reference-order";
    SceneFixture scene;
    REQUIRE(scene.build({makeDescriptor(10, 11, 0, 1), makeDescriptor(20, 11, 0, 0),
                         makeDescriptor(30, 12, 0, 0)}));

    CameraState camera = cameraAt(0.f, 0.f, 1000.f);
    SceneOutput out;
    scene.reference.render(scene.db, scene.layout, scene.bridge, camera, out);
    REQUIRE(out.usable());
    REQUIRE(out.instances.size() == 3);
    CHECK(out.candidates == 3);
    CHECK(out.culled == 0);
    CHECK(out.instances[0].spriteId == 20);    // z-order 0 first
    CHECK(out.instances[1].spriteId == 10);
    CHECK(out.instances[2].spriteId == 30);
    CHECK(out.instances[0].batchIndex == 0);
    CHECK(out.instances[2].batchIndex == 1);
    CHECK(out.batches.size() == 2);
    CHECK(out.batches[0].count == 2);
    CHECK(out.batches[1].count == 1);
    CHECK(out.batches[1].first == 2);

    // Far away, outside the margin: culled.
    CameraState farCamera = cameraAt(100000.f, 100000.f, 100.f);
    scene.reference.render(scene.db, scene.layout, scene.bridge, farCamera, out);
    CHECK(out.culled == 3);
    CHECK(out.visible == 0);
    CHECK(out.usable());

    // Just outside the rectangle but inside the margin: kept (fail open).
    CameraState edgeCamera;
    edgeCamera.visibleWorld = Rect{-100.f, -100.f, -20.f, -20.f, true};
    edgeCamera.valid = true;
    scene.reference.render(scene.db, scene.layout, scene.bridge, edgeCamera, out);
    CHECK(out.culled == 0);

    // An unusable camera disables culling rather than guessing.
    CameraState invalid;
    scene.reference.render(scene.db, scene.layout, scene.bridge, invalid, out);
    CHECK(out.cullSkipped);
    CHECK(out.visible == 3);

    // A stale layout is refused.
    SceneFixture stale;
    REQUIRE(stale.build({makeDescriptor(1, 11, 0, 0)}));
    stale.db.set(makeDescriptor(2, 11, 0, 0));
    stale.reference.render(stale.db, stale.layout, stale.bridge, camera, out);
    CHECK(!out.usable());
    CHECK(out.instances.empty());
}

void testReferenceTransformAndColour() {
    g_currentTest = "reference-values";
    SceneFixture scene;
    SpriteDescriptor grouped = makeDescriptor(1, 11, 0, 0);
    grouped.groupCombinationId = 1;
    REQUIRE(scene.build({grouped}));

    GroupCombinationState group;
    group.transform = translation(100.f, 50.f);
    group.opacity = 0.5f;
    group.tint = Color{1.f, 1.f, 1.f, 1.f};
    CHECK(scene.bridge.onGroupCombinationChanged(1, group, 1));

    ColorChannelState channel;
    channel.color = Color{0.f, 0.f, 1.f, 1.f};
    CHECK(scene.bridge.onColorChannelChanged(0, channel, 1));

    CameraState camera = cameraAt(0.f, 0.f, 1000.f);
    SceneOutput out;
    scene.reference.render(scene.db, scene.layout, scene.bridge, camera, out);
    REQUIRE(out.instances.size() == 1);
    CHECK(near(out.instances[0].world.tx, 100.f));
    CHECK(near(out.instances[0].world.ty, 50.f));
    CHECK(near(out.instances[0].color.b, 1.f));
    CHECK(near(out.instances[0].color.a, 0.5f));
    CHECK(near(out.instances[0].bounds.minX, 84.f));
    CHECK(near(out.instances[0].bounds.maxX, 116.f));

    // A non-finite object transform keeps the sprite off the custom path.
    ObjectDynamicState object;
    object.transform.tx = std::nanf("");
    CHECK(scene.bridge.onObjectChanged(1, object, 1));
    scene.reference.render(scene.db, scene.layout, scene.bridge, camera, out);
    CHECK(out.instances.empty());

    // Instance bound: refuse the whole output, never truncate silently.
    SceneFixture many;
    REQUIRE(many.build({makeDescriptor(1, 11, 0, 0), makeDescriptor(2, 11, 0, 0)}));
    CpuReferenceRenderer tiny(1, 8);
    tiny.render(many.db, many.layout, many.bridge, camera, out);
    CHECK(out.overflow);
    CHECK(out.instances.empty());
}

// ---------------------------------------------------------------------------
// Parity
// ---------------------------------------------------------------------------
void testParity() {
    g_currentTest = "parity";
    SceneFixture scene;
    REQUIRE(scene.build({makeDescriptor(1, 11, 0, 0), makeDescriptor(2, 11, 0, 1)}));
    CameraState camera = cameraAt(0.f, 0.f, 1000.f);

    SceneOutput reference;
    scene.reference.render(scene.db, scene.layout, scene.bridge, camera, reference);
    REQUIRE(reference.usable());

    SceneOutput identical = reference;
    ParityResult result = RenderParityChecker::compare(reference, identical);
    CHECK(result.passed());
    CHECK(result.maxPositionError == 0.f);

    SceneOutput reordered = reference;
    std::swap(reordered.instances[0], reordered.instances[1]);
    result = RenderParityChecker::compare(reference, reordered);
    CHECK(!result.passed());
    CHECK(result.orderMismatches >= 1);

    SceneOutput moved = reference;
    moved.instances[0].corners[0].x += 1.f;
    result = RenderParityChecker::compare(reference, moved);
    CHECK(!result.passed());
    CHECK(result.maxPositionError >= 1.f);

    SceneOutput coloured = reference;
    coloured.instances[0].color.r = 0.5f;
    result = RenderParityChecker::compare(reference, coloured);
    CHECK(!result.passed());
    CHECK(result.maxColorError > 0.4f);

    SceneOutput missing = reference;
    missing.instances.pop_back();
    result = RenderParityChecker::compare(reference, missing);
    CHECK(!result.passed());
    CHECK(result.missing == 1);

    const SceneOutput empty;
    result = RenderParityChecker::compare(empty, empty);
    CHECK(result.passed());
}

// ---------------------------------------------------------------------------
// Capability probe
// ---------------------------------------------------------------------------
void testCapabilityProbe() {
    g_currentTest = "capability-probe";
    bool gles = false;
    int major = 0;
    int minor = 0;
    CHECK(GpuCapabilityProbe::parseVersion("OpenGL ES 3.1 v1", gles, major, minor));
    CHECK(gles);
    CHECK(major == 3 && minor == 1);
    CHECK(GpuCapabilityProbe::parseVersion("OpenGL ES 2.0", gles, major, minor));
    CHECK(gles && major == 2);
    CHECK(GpuCapabilityProbe::parseVersion("OpenGL 4.3", gles, major, minor));
    CHECK(!gles && major == 4 && minor == 3);
    CHECK(!GpuCapabilityProbe::parseVersion("Vulkan 1.1", gles, major, minor));

    CHECK(GpuCapabilityProbe::hasExtension("GL_EXT_a GL_EXT_b", "GL_EXT_b"));
    CHECK(!GpuCapabilityProbe::hasExtension("GL_EXT_a GL_EXT_b", "GL_EXT"));
    CHECK(!GpuCapabilityProbe::hasExtension("GL_EXT_ab", "GL_EXT_a"));
    CHECK(!GpuCapabilityProbe::hasExtension("", "GL_EXT_a"));

    // GLES 2: no compute, whatever the entry points claim.
    GlesContextStrings gles2 = gles31Strings();
    gles2.version = "OpenGL ES 2.0";
    GpuCapability cap2 = GpuCapabilityProbe::analyse(gles2, fullFunctions(), fullLimits());
    CHECK(cap2.probed);
    CHECK(!cap2.computeShaders);
    CHECK(!cap2.computeUsable());
    CHECK(cap2.tier() == RendererTier::CpuCustom);
    CHECK(cap2.blockedReason.find("2.0") != std::string::npos);

    // GLES 3.0: still no compute stage.
    GlesContextStrings gles30 = gles31Strings();
    gles30.version = "OpenGL ES 3.0";
    GpuCapability cap30 = GpuCapabilityProbe::analyse(gles30, fullFunctions(), fullLimits());
    CHECK(!cap30.computeUsable());
    CHECK(cap30.blockedReason.find("NO COMPUTE STAGE") != std::string::npos);

    // GLES 3.1 with entry points and limits: usable.
    GpuCapability cap31 = computeCapability();
    CHECK(cap31.computeUsable());
    CHECK(cap31.computeShaders);
    CHECK(cap31.shaderStorageBuffers);
    CHECK(cap31.fences);
    CHECK(cap31.tier() == RendererTier::Gles31Compute);
    CHECK(cap31.blockedReason.empty());
    CHECK(std::string(capabilityConclusion(cap31)).find("READY") != std::string::npos);

    // A missing dispatch entry point is decisive.
    GlesFunctionPresence noDispatch = fullFunctions();
    noDispatch.dispatchCompute = false;
    GpuCapability missing = GpuCapabilityProbe::analyse(gles31Strings(), noDispatch, fullLimits());
    CHECK(!missing.computeUsable());
    CHECK(missing.blockedReason.find("glDispatchCompute") != std::string::npos);

    // No SSBO binding is decisive even when the version is high enough.
    GlesComputeLimits noSsbo = fullLimits();
    noSsbo.maxShaderStorageBufferBindings = 0;
    GpuCapability noBuffers =
        GpuCapabilityProbe::analyse(gles31Strings(), fullFunctions(), noSsbo);
    CHECK(!noBuffers.computeUsable());

    // No instanced draw: compute exists but the output cannot be drawn.
    GlesFunctionPresence noInstanced = fullFunctions();
    noInstanced.instancedDraw = false;
    noInstanced.indirectDraw = false;
    GpuCapability noDraw =
        GpuCapabilityProbe::analyse(gles31Strings(), noInstanced, fullLimits());
    CHECK(!noDraw.computeUsable());
    CHECK(noDraw.blockedReason.find("INSTANCED") != std::string::npos);

    // Desktop OpenGL is not silently treated as an ES context.
    GlesContextStrings desktop = gles31Strings();
    desktop.version = "OpenGL 4.6";
    GpuCapability desktopCap =
        GpuCapabilityProbe::analyse(desktop, fullFunctions(), fullLimits());
    CHECK(!desktopCap.computeUsable());
    CHECK(desktopCap.blockedReason.find("NOT OPENGL ES") != std::string::npos);

    // Never probed: vanilla.
    GpuCapability unprobed;
    CHECK(!unprobed.computeUsable());
    CHECK(unprobed.tier() == RendererTier::Vanilla);
    CHECK(std::string(capabilityConclusion(unprobed)) == "GPU CONTEXT NOT PROBED");
}

// ---------------------------------------------------------------------------
// Scheduler
// ---------------------------------------------------------------------------
void testScheduler() {
    g_currentTest = "scheduler";
    SchedulerConfig config;
    config.gpuBreakEvenQuads = 1000;
    config.minObservationFrames = 0;
    ComputeScheduler scheduler(config);

    SchedulerInput input;
    input.gpuAvailable = true;
    input.gpuPipelineReady = true;
    input.cpuCustomImplemented = true;
    input.eligibleQuads = 10;
    CHECK(scheduler.decide(input) == ExecutionPath::CpuCustom);
    CHECK(scheduler.stats().smallWorkloadFallbacks == 1);

    input.eligibleQuads = 5000;
    CHECK(scheduler.decide(input) == ExecutionPath::GpuCompute);
    CHECK(scheduler.stats().gpuFrames == 0);   // counting is the caller's job

    input.gpuSlotBusy = true;
    CHECK(scheduler.decide(input) == ExecutionPath::CpuCustom);
    input.gpuSlotBusy = false;

    input.thermalConstrained = true;
    CHECK(scheduler.decide(input) == ExecutionPath::Vanilla);
    CHECK(scheduler.stats().thermalFallbacks >= 1);
    input.thermalConstrained = false;

    input.resyncRequired = true;
    CHECK(scheduler.decide(input) == ExecutionPath::CpuCustom);
    input.resyncRequired = false;

    input.eligibleQuads = 200;   // below leaveGpuRatio * breakEven
    CHECK(scheduler.decide(input) == ExecutionPath::CpuCustom);

    input.eligibleQuads = 5000;
    CHECK(scheduler.decide(input) == ExecutionPath::GpuCompute);

    ComputeScheduler failing(config);
    SchedulerInput failInput;
    failInput.gpuAvailable = true;
    failInput.gpuPipelineReady = true;
    failInput.eligibleQuads = 5000;
    failInput.gpuFailedThisFrame = true;
    CHECK(failing.decide(failInput) == ExecutionPath::Vanilla);
    CHECK(failing.decide(failInput) == ExecutionPath::Vanilla);
    CHECK(failing.decide(failInput) == ExecutionPath::Vanilla);
    CHECK(failing.gpuDisabled());
    CHECK(failing.stats().gpuFailures == 3);

    failInput.gpuFailedThisFrame = false;
    CHECK(failing.decide(failInput) == ExecutionPath::Vanilla);
    failing.reset();
    CHECK(!failing.gpuDisabled());
    CHECK(failing.decide(failInput) == ExecutionPath::GpuCompute);
}

// ---------------------------------------------------------------------------
// GLES backend against a mock driver
// ---------------------------------------------------------------------------
void testBackendLifecycle() {
    g_currentTest = "backend-lifecycle";
    g_mock = MockDriver();

    GlesComputeBackend backend;
    std::string error;

    // No capability probe: refused, never assumed.
    GpuCapability unprobed;
    CHECK(!backend.initialize(makeMockApi(), unprobed, &error));
    CHECK(backend.status() == GlesComputeBackend::Status::CapabilityRejected);
    CHECK(!error.empty());

    // An incomplete entry-point table is refused even with a good capability.
    GlesComputeBackend incomplete;
    GlesApi partial;
    CHECK(!incomplete.initialize(partial, computeCapability(), &error));
    CHECK(incomplete.status() == GlesComputeBackend::Status::ApiIncomplete);

    // Shader failure is reported, not ignored.
    GlesComputeBackend broken;
    g_mock.compileFails = true;
    CHECK(!broken.initialize(makeMockApi(), computeCapability(), &error));
    CHECK(broken.status() == GlesComputeBackend::Status::ShaderCompileFailed);
    CHECK(g_mock.shaderCreates > 0);
    g_mock.compileFails = false;

    // Link failure is reported.
    GlesComputeBackend unlinked;
    g_mock.linkFails = true;
    CHECK(!unlinked.initialize(makeMockApi(), computeCapability(), &error));
    CHECK(unlinked.status() == GlesComputeBackend::Status::LinkFailed);
    g_mock.linkFails = false;

    // Healthy path.
    g_mock = MockDriver();
    GlesComputeBackend ready;
    CHECK(ready.initialize(makeMockApi(), computeCapability(), &error));
    CHECK(ready.ready());
    CHECK(ready.status() == GlesComputeBackend::Status::Ready);
    CHECK(g_mock.programs == 3);
    CHECK(ready.stats().shaderCompiles >= 4);   // 2 compute + vertex + fragment
    g_mock.fenceSignalled = true;
    CHECK(ready.runSmokeTest(&error));
    CHECK(g_mock.dispatches == 1);
    CHECK(g_mock.lastBarrier == kGlShaderStorageBarrierBit);

    // Fence not signalled: the smoke test fails instead of hanging.
    g_mock.fenceSignalled = false;
    // (ClientWaitSync returns timeout, so the next smoke test must fail.)
    CHECK(!ready.runSmokeTest(&error));
    CHECK(ready.status() == GlesComputeBackend::Status::SmokeTestFailed);
}

void testBackendScene() {
    g_currentTest = "backend-scene";
    g_mock = MockDriver();

    GlesComputeBackend backend;
    std::string error;
    REQUIRE(backend.initialize(makeMockApi(), computeCapability(), &error));

    std::vector<SpriteDescriptor> descriptors{makeDescriptor(1, 11, 0, 0),
                                              makeDescriptor(2, 11, 0, 1)};
    RenderDescriptorDatabase db(16);
    for (const SpriteDescriptor& d : descriptors) REQUIRE(db.set(d));
    BatchLayout layout = buildBatchLayout(db, 16);
    REQUIRE(layout.valid);

    CHECK(backend.uploadStatic(descriptors, layout, &error));
    CHECK(backend.spriteCount() == 2);
    CHECK(backend.batchCount() == 1);
    CHECK(backend.requiredSheetCount() == 1);
    CHECK(!backend.texturesReady());

    // No sheet bound: a frame cannot start, because a missing texture would
    // silently omit sprites.
    CHECK(!backend.beginFrame(&error));
    CHECK(backend.stats().failedFrames == 0);   // fail() is not used for this gate

    backend.setSheetTexture(11, 42);
    CHECK(backend.texturesReady());
    CHECK(backend.beginFrame(&error));

    const CameraState camera = cameraAt(0.f, 0.f, 500.f);
    CHECK(backend.submit(camera, &error));
    CHECK(g_mock.dispatches == 2);
    CHECK((g_mock.lastBarrier & kGlShaderStorageBarrierBit) != 0);
    CHECK(backend.draw(&error));
    CHECK(g_mock.draws == 1);
    CHECK(g_mock.lastDrawInstances == 2);
    backend.endFrame();
    CHECK(g_mock.fences == 1);
    CHECK(backend.stats().framesSubmitted == 1);
    CHECK(backend.stats().framesDrawn == 1);

    // A one-slot backend whose fence has not signalled must fail over, not wait.
    g_mock = MockDriver();
    GlesComputeBackend::Config single;
    single.framesInFlight = 1;
    GlesComputeBackend solo(single);
    REQUIRE(solo.initialize(makeMockApi(), computeCapability(), &error));
    REQUIRE(solo.uploadStatic(descriptors, layout, &error));
    solo.setSheetTexture(11, 42);
    REQUIRE(solo.beginFrame(&error));
    REQUIRE(solo.submit(camera, &error));
    REQUIRE(solo.draw(&error));
    solo.endFrame();
    CHECK(!solo.beginFrame(&error));
    CHECK(solo.stats().slotBusyFrames == 1);

    // Once the fence signals, the slot is reusable.
    g_mock.fenceSignalled = true;
    CHECK(solo.beginFrame(&error));
    CHECK(g_mock.fencesDeleted == 1);

    // A draw error is fatal and must not leave the renderer "ready".
    REQUIRE(solo.submit(camera, &error));
    g_mock.drawFails = true;
    CHECK(!solo.draw(&error));
    CHECK(!solo.ready());
    CHECK(solo.status() == GlesComputeBackend::Status::Failed);
    CHECK(!error.empty());
    g_mock.drawFails = false;

    // Shutdown releases every buffer it created.
    g_mock = MockDriver();
    GlesComputeBackend disposable;
    REQUIRE(disposable.initialize(makeMockApi(), computeCapability(), &error));
    const uint64_t created = disposable.stats().buffersCreated;
    disposable.shutdown();
    CHECK(disposable.stats().buffersDeleted == created);
    CHECK(!disposable.ready());
}

// ---------------------------------------------------------------------------
// Coordinator and ownership
// ---------------------------------------------------------------------------
void testOwnershipTable() {
    g_currentTest = "ownership-table";
    using O = RenderOwnership;
    CHECK(RendererCoordinator::transitionAllowed(O::VanillaOwned, O::DescriptorPending));
    CHECK(!RendererCoordinator::transitionAllowed(O::VanillaOwned, O::GpuOwned));
    CHECK(RendererCoordinator::transitionAllowed(O::DescriptorPending, O::ReferenceValidation));
    CHECK(!RendererCoordinator::transitionAllowed(O::DescriptorPending, O::GpuOwned));
    CHECK(RendererCoordinator::transitionAllowed(O::ReferenceValidation, O::GpuPreparing));
    CHECK(RendererCoordinator::transitionAllowed(O::GpuPreparing, O::GpuOwned));
    CHECK(!RendererCoordinator::transitionAllowed(O::ReferenceValidation, O::GpuOwned));
    CHECK(RendererCoordinator::transitionAllowed(O::GpuOwned, O::FallbackThisFrame));
    CHECK(RendererCoordinator::transitionAllowed(O::GpuOwned, O::VanillaOwned));
    CHECK(RendererCoordinator::transitionAllowed(O::GpuOwned, O::InvalidGeneration));
    CHECK(!RendererCoordinator::transitionAllowed(O::InvalidGeneration, O::GpuOwned));

    RendererCoordinator coordinator;
    coordinator.beginSession(1);
    CHECK(coordinator.ownership() == O::VanillaOwned);
    CHECK(!coordinator.transitionTo(O::GpuOwned));   // refused
    CHECK(coordinator.stats().refusedTransitions == 1);
    CHECK(coordinator.transitionTo(O::DescriptorPending));
    CHECK(coordinator.transitionTo(O::ReferenceValidation));
}

void testCoordinatorSession() {
    g_currentTest = "coordinator-session";
    RendererCoordinator coordinator;
    coordinator.beginSession(3);
    coordinator.setConfig(RendererConfig());

    // Registration requires a session; a duplicate is refused.
    CHECK(coordinator.registerSprite(makeDescriptor(1, 11, 0, 0)) != kInvalidHandle);
    CHECK(coordinator.registerSprite(makeDescriptor(1, 11, 0, 0)) == kInvalidHandle);
    CHECK(coordinator.registerSprite(makeDescriptor(2, 11, 0, 1)) != kInvalidHandle);
    CHECK(coordinator.descriptors().size() == 2);

    std::string error;
    CHECK(coordinator.prepareScene(&error));
    CHECK(coordinator.ownership() == RenderOwnership::ReferenceValidation);
    CHECK(coordinator.layout().valid);
    CHECK(coordinator.stats().layoutBatches == 1);
    CHECK(coordinator.activationBlocker().find("NOT PROBED") != std::string::npos);

    // No consent and no probe: the plan is vanilla.
    RendererCoordinator::FramePlan plan = coordinator.planFrame(false);
    CHECK(plan.path == ExecutionPath::Vanilla);
    CHECK(plan.ownership == RenderOwnership::VanillaOwned);
    CHECK(coordinator.ownership() == RenderOwnership::VanillaOwned);
    CHECK(std::string(coordinator.gpuExecutionStatus()) == "VANILLA RENDERER");

    // Probe says the context is GLES 2: still vanilla, with the reason.
    GlesContextStrings gles2 = gles31Strings();
    gles2.version = "OpenGL ES 2.0";
    coordinator.setCapability(GpuCapabilityProbe::analyse(gles2, fullFunctions(), fullLimits()));
    CHECK(!coordinator.capability().computeUsable());
    CHECK(coordinator.activationBlocker().find("2.0") != std::string::npos);
    CHECK(std::string(coordinator.gpuExecutionStatus()) == "CONTEXT UNSUPPORTED");

    // A new session drops the previous dynamic state.
    GroupCombinationState group;
    coordinator.beginSession(4);
    CHECK(coordinator.dynamic().groupCount() == 0);
    CHECK(coordinator.onGroupCombinationChanged(1, group));
    CHECK(coordinator.dynamic().groupCount() == 1);
    CHECK(coordinator.dynamic().staleEventCount() == 0);

    // Context loss invalidates ownership and shuts the backend down.
    coordinator.onContextLost();
    CHECK(coordinator.ownership() == RenderOwnership::InvalidGeneration);
    CHECK(coordinator.activationBlocker().find("CONTEXT LOST") != std::string::npos);

    coordinator.endSession();
    CHECK(coordinator.ownership() == RenderOwnership::VanillaOwned);
    CHECK(coordinator.activationBlocker().find("NO ACTIVE SESSION") != std::string::npos);
}

void testCoordinatorGpuGate() {
    g_currentTest = "coordinator-gpu-gate";
    g_mock = MockDriver();

    RendererCoordinator coordinator;
    coordinator.beginSession(9);
    RendererConfig config;
    config.gpuRendererEnabled = true;
    config.validationMode = true;
    coordinator.setConfig(config);
    coordinator.setCapability(computeCapability());

    std::vector<SpriteDescriptor> descriptors;
    for (uint32_t i = 1; i <= 2000; ++i) {
        descriptors.push_back(makeDescriptor(i, 11, 0, static_cast<int16_t>(i)));
    }
    for (const SpriteDescriptor& d : descriptors) {
        CHECK(coordinator.registerSprite(d) != kInvalidHandle);
    }
    std::string error;
    CHECK(coordinator.prepareScene(&error));
    // No backend attached yet: the blocker names the missing backend.
    CHECK(coordinator.activationBlocker().find("BACKEND") != std::string::npos);
    CHECK(coordinator.planFrame(false).path == ExecutionPath::Vanilla);

    GlesComputeBackend backend;
    REQUIRE(backend.initialize(makeMockApi(), computeCapability(), &error));
    coordinator.attachBackend(&backend);
    CHECK(coordinator.prepareScene(&error));
    CHECK(backend.spriteCount() == 2000);
    CHECK(coordinator.activationBlocker().find("TEXTURES") != std::string::npos);

    backend.setSheetTexture(11, 77);
    CHECK(coordinator.prepareScene(&error));
    CHECK(coordinator.activationBlocker().empty());

    RendererCoordinator::FramePlan plan = coordinator.planFrame(false);
    CHECK(plan.path == ExecutionPath::GpuCompute);
    CHECK(plan.requiresGpu);
    CHECK(coordinator.ownership() == RenderOwnership::GpuPreparing);

    // Ownership is not granted until the frame really succeeded.
    coordinator.reportGpuFrame(true);
    CHECK(coordinator.ownership() == RenderOwnership::GpuOwned);
    CHECK(std::string(coordinator.gpuExecutionStatus()) == "GPU RENDERER ACTIVE");
    CHECK(coordinator.stats().gpuFrames == 1);

    // A parity mismatch is reported and blocks validation-mode activation.
    SceneOutput reference;
    CHECK(coordinator.evaluateReference(cameraAt(0.f, 0.f, 5000.f), reference));
    REQUIRE(reference.instances.size() > 0);
    SceneOutput perturbed = reference;
    perturbed.instances[0].corners[0].y += 3.f;
    const ParityResult mismatch = coordinator.validateGpuOutput(perturbed);
    CHECK(!mismatch.passed());
    CHECK(coordinator.stats().parityFailures == 1);
    CHECK(coordinator.activationBlocker().find("position error") != std::string::npos);

    const ParityResult match = coordinator.validateGpuOutput(reference);
    CHECK(match.passed());
    CHECK(coordinator.stats().parityChecks == 2);

    // A failed GPU frame falls back and is counted.
    coordinator.reportGpuFrame(false, "DISPATCH FAILED");
    CHECK(coordinator.ownership() == RenderOwnership::FallbackThisFrame);
    CHECK(coordinator.stats().fallbackFrames == 1);
    CHECK(coordinator.activationBlocker() == "DISPATCH FAILED");
    CHECK(std::string(coordinator.gpuExecutionStatus()) == "CPU FALLBACK");

    coordinator.reportVanillaFrame("SAFE");
    CHECK(coordinator.ownership() == RenderOwnership::VanillaOwned);

    backend.shutdown();
}

// ---------------------------------------------------------------------------
// Runtime GL diagnostic: a second mock driver that answers like a complete
// GLES 3.2 device. Nothing here proves a real driver accepts the shaders.
// ---------------------------------------------------------------------------
struct DiagMock {
    std::string version = "OpenGL ES 3.2 v1.r32p1-01eac0";
    std::string vendor = "ARM";
    std::string renderer = "Mali-G52";
    std::string shadingLanguage = "OpenGL ES GLSL ES 3.20";
    bool compileFails = false;
    bool linkFails = false;
    bool fenceSignalled = true;
    bool outputMismatch = false;
    bool queryError = false;
    int dispatches = 0;
    int programsDeleted = 0;
    int shadersDeleted = 0;
    int buffersDeleted = 0;
    uint32_t buffer[kGlDispatchTestElements] = {0, 0, 0, 0, 0, 0, 0, 0};
    GlSizeiptr bufferBytes = 0;
    GlUint boundBuffer = 0;
    unsigned nextBuffer = 400;
    unsigned nextShader = 10;
    unsigned nextProgram = 700;
};

DiagMock g_diag;

const char* const kDiagExtensions[] = {"GL_EXT_multi_draw_indirect",
                                       "GL_EXT_disjoint_timer_query", "GL_OES_rgb8_rgba8"};

const GlChar* diagGetString(GlEnum name) {
    switch (name) {
        case kGlVendor: return g_diag.vendor.c_str();
        case kGlRenderer: return g_diag.renderer.c_str();
        case kGlVersion: return g_diag.version.c_str();
        case kGlShadingLanguageVersion: return g_diag.shadingLanguage.c_str();
        case kGlExtensions:
            return "GL_EXT_multi_draw_indirect GL_EXT_disjoint_timer_query GL_OES_rgb8_rgba8";
        default: return "";
    }
}

const GlChar* diagGetStringi(GlEnum name, GlUint index) {
    if (name != kGlExtensions) return "";
    if (index >= 3) return "";
    return kDiagExtensions[index];
}

void diagGetIntegerv(GlEnum pname, GlInt* out) {
    if (out == nullptr) return;
    switch (pname) {
        case kGlNumExtensions: *out = 3; return;
        case kGlMaxComputeWorkGroupCount:
            out[0] = 65535;
            out[1] = 65535;
            out[2] = 65535;
            return;
        case kGlMaxComputeWorkGroupSize:
            out[0] = 128;
            out[1] = 128;
            out[2] = 64;
            return;
        case kGlMaxComputeWorkGroupInvocations: *out = 128; return;
        case kGlMaxShaderStorageBufferBindings: *out = 8; return;
        case kGlMaxShaderStorageBlockSize: *out = 65536; return;
        case kGlMaxComputeShaderStorageBlocks: *out = 8; return;
        case kGlMaxCombinedShaderStorageBlocks: *out = 16; return;
        // v0.7.8.1: stage-specific counts. This mock models a driver that DOES
        // allow a vertex-stage block, which is the case the compute path needs.
        case kGlMaxVertexShaderStorageBlocks: *out = 8; return;
        case kGlMaxFragmentShaderStorageBlocks: *out = 16; return;
        case kGlMaxTextureSize: *out = 8192; return;
        case kGlMaxVertexAttribs: *out = 16; return;
        case kGlMaxVertexTextureImageUnits: *out = 16; return;
        case kGlMaxSamples: *out = 4; return;
        case kGlMajorVersion: *out = 3; return;
        case kGlMinorVersion: *out = 2; return;
        case kGlCurrentProgram: *out = 0; return;
        case kGlShaderStorageBufferBinding: *out = static_cast<GlInt>(g_diag.boundBuffer); return;
        case kGlVertexArrayBinding: *out = 0; return;
        default: *out = 0; return;
    }
}

GlEnum diagGetError() { return g_diag.queryError ? 0x0500u : kGlNoError; }

GlUint diagCreateShader(GlEnum) { return g_diag.nextShader++; }
void diagShaderSource(GlUint, GlSizei, const GlChar* const*, const GlInt*) {}
void diagCompileShader(GlUint) {}
void diagGetShaderiv(GlUint, GlEnum pname, GlInt* out) {
    if (out == nullptr) return;
    *out = (pname == kGlCompileStatus && g_diag.compileFails) ? 0 : 1;
}
void diagGetShaderInfoLog(GlUint, GlSizei, GlSizei* written, GlChar* log) {
    if (written != nullptr) *written = 0;
    if (log != nullptr) log[0] = '\0';
}
void diagDeleteShader(GlUint) { ++g_diag.shadersDeleted; }
GlUint diagCreateProgram() { return g_diag.nextProgram++; }
void diagAttachShader(GlUint, GlUint) {}
void diagLinkProgram(GlUint) {}
void diagGetProgramiv(GlUint, GlEnum pname, GlInt* out) {
    if (out == nullptr) return;
    *out = (pname == kGlLinkStatus && g_diag.linkFails) ? 0 : 1;
}
void diagGetProgramInfoLog(GlUint, GlSizei, GlSizei* written, GlChar* log) {
    if (written != nullptr) *written = 0;
    if (log != nullptr) log[0] = '\0';
}
void diagUseProgram(GlUint) {}
void diagDeleteProgram(GlUint) { ++g_diag.programsDeleted; }
void diagGenBuffers(GlSizei n, GlUint* out) {
    if (out == nullptr) return;
    for (GlSizei i = 0; i < n; ++i) out[i] = g_diag.nextBuffer + static_cast<GlUint>(i);
    g_diag.nextBuffer += static_cast<unsigned>(n);
}
void diagBindBuffer(GlEnum, GlUint buffer) { g_diag.boundBuffer = buffer; }
void diagBufferData(GlEnum, GlSizeiptr size, const void* data, GlEnum) {
    g_diag.bufferBytes = size;
    if (data != nullptr && size <= static_cast<GlSizeiptr>(sizeof(g_diag.buffer))) {
        std::memcpy(g_diag.buffer, data, static_cast<size_t>(size));
    }
}
void diagBufferSubData(GlEnum, GlIntptr, GlSizeiptr, const void*) {}
void diagDeleteBuffers(GlSizei n, const GlUint*) { g_diag.buffersDeleted += n; }
void diagBindBufferBase(GlEnum, GlUint, GlUint) {}
void diagDispatchCompute(GlUint, GlUint, GlUint) {
    ++g_diag.dispatches;
    if (g_diag.outputMismatch) return;
    for (uint32_t i = 0; i < kGlDispatchTestElements; ++i) {
        g_diag.buffer[i] = g_diag.buffer[i] * 3u + 1u;
    }
}
void diagMemoryBarrier(GlBitfield) {}
GlSyncPtr diagFenceSync(GlEnum, GlBitfield) {
    return reinterpret_cast<GlSyncPtr>(static_cast<std::uintptr_t>(0x2));
}
GlEnum diagClientWaitSync(GlSyncPtr, GlBitfield, GlUint64) {
    return g_diag.fenceSignalled ? kGlConditionSatisfied : 0u;
}
void diagDeleteSync(GlSyncPtr) {}
void diagGenVertexArrays(GlSizei n, GlUint* out) {
    if (out == nullptr) return;
    for (GlSizei i = 0; i < n; ++i) out[i] = 900u;
}
void diagBindVertexArray(GlUint) {}
void diagDeleteVertexArrays(GlSizei, const GlUint*) {}
void diagDrawArraysInstanced(GlEnum, GlInt, GlSizei, GlSizei) {}
/// v0.7.8.1: the work-group limits are INDEXED enums and must be read with
/// glGetIntegeri_v. The mock used to answer the plain query, which hid the bug.
void diagGetIntegeri_v(GlEnum pname, GlUint index, GlInt* out) {
    if (out == nullptr) return;
    if (pname == kGlMaxComputeWorkGroupSize) {
        static const GlInt sizes[3] = {128, 128, 64};
        *out = index < 3u ? sizes[index] : 0;
        return;
    }
    if (pname == kGlMaxComputeWorkGroupCount) {
        *out = 65535;
        return;
    }
    *out = 0;
}

/// Map-based readback (the path a GLES 3.1 device can actually use).
void* diagMapBufferRange(GlEnum, GlIntptr, GlSizeiptr, GlBitfield) {
    return g_diag.buffer;
}
GlBoolean diagUnmapBuffer(GlEnum) { return 1; }

void diagGetBufferSubData(GlEnum, GlIntptr, GlSizeiptr size, void* out) {
    if (out == nullptr) return;
    const size_t bytes = static_cast<size_t>(size) < sizeof(g_diag.buffer)
                             ? static_cast<size_t>(size)
                             : sizeof(g_diag.buffer);
    std::memcpy(out, g_diag.buffer, bytes);
}

GlesApi makeDiagnosticApi() {
    GlesApi api;
    api.GetString = diagGetString;
    api.GetStringi = diagGetStringi;
    api.GetIntegerv = diagGetIntegerv;
    api.GetError = diagGetError;
    api.GetBufferSubData = diagGetBufferSubData;
    api.GetIntegeri_v = diagGetIntegeri_v;
    api.CreateShader = diagCreateShader;
    api.ShaderSource = diagShaderSource;
    api.CompileShader = diagCompileShader;
    api.GetShaderiv = diagGetShaderiv;
    api.GetShaderInfoLog = diagGetShaderInfoLog;
    api.DeleteShader = diagDeleteShader;
    api.CreateProgram = diagCreateProgram;
    api.AttachShader = diagAttachShader;
    api.LinkProgram = diagLinkProgram;
    api.GetProgramiv = diagGetProgramiv;
    api.GetProgramInfoLog = diagGetProgramInfoLog;
    api.UseProgram = diagUseProgram;
    api.DeleteProgram = diagDeleteProgram;
    api.GenBuffers = diagGenBuffers;
    api.BindBuffer = diagBindBuffer;
    api.BufferData = diagBufferData;
    api.BufferSubData = diagBufferSubData;
    api.DeleteBuffers = diagDeleteBuffers;
    api.BindBufferBase = diagBindBufferBase;
    api.DispatchCompute = diagDispatchCompute;
    api.MemoryBarrier = diagMemoryBarrier;
    api.FenceSync = diagFenceSync;
    api.ClientWaitSync = diagClientWaitSync;
    api.DeleteSync = diagDeleteSync;
    api.GenVertexArrays = diagGenVertexArrays;
    api.BindVertexArray = diagBindVertexArray;
    api.DeleteVertexArrays = diagDeleteVertexArrays;
    api.DrawArraysInstanced = diagDrawArraysInstanced;
    return api;
}

GlProbeConfig diagConfig() {
    GlProbeConfig config;
    config.fenceWaitNs = 50000000ull;
    return config;
}

class FakeGlRuntime : public IGlesRuntime {
public:
    FakeGlRuntime() { entryPoints = makeDiagnosticApi(); }

    bool loaded() const override { return isLoaded; }
    const std::string& loadStatus() const override { return status; }
    GlContextIdentity currentContext() const override { return context; }
    const GlesApi& api() const override { return entryPoints; }
    std::string platformLine() const override { return "fake test runtime"; }

    bool isLoaded = true;
    std::string status = "LOADED";
    GlContextIdentity context;
    GlesApi entryPoints;
};

void resetDiagMock() {
    g_diag = DiagMock();
}

// ---------------------------------------------------------------------------
// v0.7.10: EGL context identification
//
// These tests drive the REAL boundary (`queryCurrentEglContext`), the same
// function the Android adapter calls. The EGL entry points are injected
// counters, and the GL query used for the old fallback is counted too, so a GL
// call in a wait path fails the test instead of hiding.
// ---------------------------------------------------------------------------

int g_eglContextCalls = 0;
int g_eglSurfaceCalls = 0;
int g_eglDisplayCalls = 0;
int g_eglGlCalls = 0;
int g_eglLastSurfaceAttribute = 0;
void* g_eglCurrentContext = nullptr;
void* g_eglCurrentSurface = reinterpret_cast<void*>(0x7001);
void* g_eglCurrentDisplay = reinterpret_cast<void*>(0x7002);

void resetEglQueryCounters() {
    g_eglContextCalls = 0;
    g_eglSurfaceCalls = 0;
    g_eglDisplayCalls = 0;
    g_eglGlCalls = 0;
    g_eglLastSurfaceAttribute = 0;
    g_eglCurrentContext = nullptr;
}

void* eglTestGetCurrentContext() {
    ++g_eglContextCalls;
    return g_eglCurrentContext;
}
void* eglTestGetCurrentSurface(int attribute) {
    ++g_eglSurfaceCalls;
    g_eglLastSurfaceAttribute = attribute;
    return g_eglCurrentSurface;
}
void* eglTestGetCurrentDisplay() {
    ++g_eglDisplayCalls;
    return g_eglCurrentDisplay;
}
/// The call the old fallback made. It must never be reached for context
/// identification.
const GlChar* eglCountingGetString(GlEnum name) {
    ++g_eglGlCalls;
    return diagGetString(name);
}

EglContextEntryPoints testEglEntryPoints() {
    EglContextEntryPoints egl;
    egl.getCurrentContext = eglTestGetCurrentContext;
    egl.getCurrentSurface = eglTestGetCurrentSurface;
    egl.getCurrentDisplay = eglTestGetCurrentDisplay;
    return egl;
}

/// The Android adapter's logic, with injected pointers: loaded runtime, real
/// boundary, no GL query in the identity path.
class EglBoundaryRuntime final : public IGlesRuntime {
public:
    EglBoundaryRuntime() {
        entryPoints = makeDiagnosticApi();
        entryPoints.GetString = eglCountingGetString;
    }

    bool loaded() const override { return true; }
    const std::string& loadStatus() const override { return m_status; }
    GlContextIdentity currentContext() const override {
        EglContextEntryPoints egl = testEglEntryPoints();
        if (!queryAvailable) egl.getCurrentContext = nullptr;
        return queryCurrentEglContext(egl).identity;
    }
    GlContextQueryState contextQueryState() const override {
        return queryAvailable ? GlContextQueryState::Valid
                              : GlContextQueryState::Unsupported;
    }
    const GlesApi& api() const override { return entryPoints; }
    std::string platformLine() const override { return "egl boundary test runtime"; }

    bool queryAvailable = true;
    GlesApi entryPoints;

private:
    std::string m_status = "LOADED";
};

void testAndroidContextQueryBoundary() {
    g_currentTest = "android-context-query-boundary";
    resetDiagMock();
    resetEglQueryCounters();

    // 1. EGL returns a context: the identity is accepted.
    g_eglCurrentContext = reinterpret_cast<void*>(0x1234);
    GlContextQueryResult valid = queryCurrentEglContext(testEglEntryPoints());
    CHECK(valid.state == GlContextQueryState::Valid);
    CHECK(valid.identity.valid);
    CHECK(valid.identity.eglContext == reinterpret_cast<void*>(0x1234));
    CHECK(valid.identity.eglDisplay == g_eglCurrentDisplay);
    CHECK(valid.identity.eglSurface == g_eglCurrentSurface);
    CHECK(g_eglLastSurfaceAttribute == kEglDrawSurfaceToken);
    CHECK(!valid.identity.key().empty());
    CHECK(g_eglGlCalls == 0);

    // 2. EGL returns no context: the identity is invalid and NO GL call runs.
    resetEglQueryCounters();
    GlContextQueryResult none = queryCurrentEglContext(testEglEntryPoints());
    CHECK(none.state == GlContextQueryState::NoContext);
    CHECK(!none.identity.valid);
    CHECK(none.identity.key().empty());
    CHECK(g_eglContextCalls == 1);
    CHECK(g_eglGlCalls == 0);
    CHECK(g_eglSurfaceCalls == 0);
    CHECK(g_eglDisplayCalls == 0);

    // 3. The EGL query is missing: unsupported, and still no GL fallback. A
    //    context value is present on purpose, to prove it is never inferred
    //    from a GL string.
    resetEglQueryCounters();
    g_eglCurrentContext = reinterpret_cast<void*>(0x1234);
    EglContextEntryPoints missing = testEglEntryPoints();
    missing.getCurrentContext = nullptr;
    GlContextQueryResult unsupported = queryCurrentEglContext(missing);
    CHECK(unsupported.state == GlContextQueryState::Unsupported);
    CHECK(!unsupported.identity.valid);
    CHECK(g_eglContextCalls == 0);
    CHECK(g_eglGlCalls == 0);
    CHECK(g_eglSurfaceCalls == 0);

    // Each state has its own report text, so a report cannot imply a context
    // that was never identified.
    const std::string validText = glContextQueryStateName(GlContextQueryState::Valid);
    const std::string noneText = glContextQueryStateName(GlContextQueryState::NoContext);
    const std::string unsupportedText =
        glContextQueryStateName(GlContextQueryState::Unsupported);
    CHECK(!validText.empty());
    CHECK(validText != noneText);
    CHECK(noneText != unsupportedText);
    CHECK(unsupportedText.find("UNSUPPORTED") == 0);
}

void testAndroidContextQueryRunner() {
    g_currentTest = "android-context-query-runner";
    resetDiagMock();
    resetEglQueryCounters();

    EglBoundaryRuntime runtime;
    GlDiagnosticRunner runner;
    runner.setRuntime(&runtime);
    const auto directory = std::filesystem::temp_directory_path() /
                           "apex-egl-context-query-test";
    std::error_code ec;
    std::filesystem::remove_all(directory, ec);
    runner.setExportDirectory(directory.string());

    // 5. Repeated waiting frames: one EGL query each, never a GL call.
    runner.request();
    for (int frame = 0; frame < 40; ++frame) {
        CHECK(!runner.service(nullptr));
        CHECK(runner.outcome().state == GlProbeState::WaitingForContext);
    }
    CHECK(runner.pending());
    CHECK(g_eglContextCalls == 40);
    CHECK(g_eglGlCalls == 0);
    CHECK(runner.logText().empty());
    CHECK(runner.outcome().runs == 0);

    // 4. A context becomes current later: the retained request runs.
    g_eglCurrentContext = reinterpret_cast<void*>(0x1234);
    CHECK(runner.service(nullptr));
    CHECK(runner.outcome().state == GlProbeState::Complete);
    CHECK(runner.outcome().contextValid);
    CHECK(runner.outcome().runs == 1);
    CHECK(runner.outcome().report.contextQuery == GlContextQueryState::Valid);
    CHECK(runner.outcome().report.contextKey == runtime.currentContext().key());

    // 7. The same context is still answered from the cache, and a replacement
    //    context still invalidates it.
    runner.request();
    CHECK(runner.service(nullptr));
    CHECK(runner.outcome().fromCache);
    CHECK(runner.outcome().runs == 1);
    g_eglCurrentContext = reinterpret_cast<void*>(0x1235);
    runner.request();
    CHECK(runner.service(nullptr));
    CHECK(!runner.outcome().fromCache);
    CHECK(runner.outcome().runs == 2);
    CHECK(runner.cache().contextChanges() == 1);

    // 6. A wait that never sees a context still times out with an exportable
    //    report, and the whole wait produced no GL call at all.
    resetEglQueryCounters();
    runner.request();
    uint32_t frames = 0;
    while (runner.pending() && frames < kGlMaxContextWaitAttempts + 8) {
        runner.service(nullptr);
        ++frames;
    }
    CHECK(runner.outcome().state == GlProbeState::TimedOut);
    CHECK(!runner.pending());
    CHECK(g_eglContextCalls == static_cast<int>(kGlMaxContextWaitAttempts));
    CHECK(g_eglGlCalls == 0);
    CHECK(runner.outcome().report.contextQuery == GlContextQueryState::NoContext);
    CHECK(!runner.outcome().savedPath.empty());

    std::ifstream file(runner.outcome().savedPath, std::ios::binary);
    std::string content;
    if (file) content.assign(std::istreambuf_iterator<char>(file), {});
    CHECK(content.find("CONTEXT ID: EGL REPORTS NO CURRENT CONTEXT ON THIS THREAD") !=
          std::string::npos);
    CHECK(content.find("CONTEXT CURRENT: 0") != std::string::npos);

    // A platform without eglGetCurrentContext fails at once, not after 120
    // frames, and says so in its exported report. No GL call happens.
    resetEglQueryCounters();
    runtime.queryAvailable = false;
    g_eglCurrentContext = reinterpret_cast<void*>(0x1234);
    runner.request();
    CHECK(runner.service(nullptr));
    CHECK(runner.outcome().state == GlProbeState::Failed);
    CHECK(!runner.outcome().report.contextValid);
    CHECK(runner.outcome().failureReason.find("CONTEXT IDENTIFICATION UNSUPPORTED") !=
          std::string::npos);
    CHECK(runner.outcome().report.contextQuery == GlContextQueryState::Unsupported);
    CHECK(g_eglContextCalls == 0);
    CHECK(g_eglGlCalls == 0);

    file.close();
    std::ifstream failed(runner.outcome().savedPath, std::ios::binary);
    std::string failedContent;
    if (failed) failedContent.assign(std::istreambuf_iterator<char>(failed), {});
    CHECK(failedContent.find("CONTEXT ID: UNSUPPORTED") != std::string::npos);
    CHECK(failedContent.find("CONTEXT IDENTIFICATION UNSUPPORTED") != std::string::npos);
    std::filesystem::remove_all(directory, ec);
}

void testGlDiagnosticsPass() {
    g_currentTest = "gl-diagnostics-pass";
    resetDiagMock();

    GlDiagnosticReport report;
    runGlesContextDiagnostics(makeDiagnosticApi(), diagConfig(), report);

    CHECK(report.contextValid);
    CHECK(report.passed());
    CHECK(report.failureReason.empty());
    CHECK(report.strings.version == g_diag.version);
    CHECK(report.strings.vendor == "ARM");
    CHECK(report.strings.renderer == "Mali-G52");
    CHECK(report.strings.shadingLanguage.find("GLSL") != std::string::npos);
    CHECK(report.extensionCount == 3);
    CHECK(report.extensions.size() == 7);
    CHECK(report.extensions[0].name == "GL_EXT_multi_draw_indirect");
    CHECK(report.extensions[0].present);
    CHECK(!report.extensions[3].present);   // GL_OES_texture_float absent
    CHECK(report.computeLimits.maxWorkGroupSize[0] == 128);
    CHECK(report.computeLimits.maxShaderStorageBufferBindings == 8);
    CHECK(report.limits.maxTextureSize == 8192);
    CHECK(report.functionChecks.size() == 28);
    CHECK(report.capability.computeUsable());
    CHECK(report.capability.drawStrategy == GpuCapability::DrawStrategy::InstancedCollapse);
    CHECK(report.shaders.size() == 3);
    for (const GlShaderCheck& check : report.shaders) {
        CHECK(check.compiled);
        CHECK(check.linked);
    }
    CHECK(report.dispatch.attempted);
    CHECK(report.dispatch.completed);
    CHECK(report.dispatch.passed);
    CHECK(report.dispatch.elements == kGlDispatchTestElements);
    CHECK(report.dispatch.localSize == kGlDispatchTestElements);
    CHECK(report.dispatch.groups == 1);
    CHECK(report.dispatch.observed[0] == 4);
    CHECK(report.dispatch.observed[1] == 7);
    CHECK(report.dispatch.observed[7] == 52);
    CHECK(g_diag.dispatches == 1);
    CHECK(report.glErrors == 0);
    CHECK(report.shaderVersionTag == GlesComputeBackend::shaderVersionTag());

    const std::string text = buildGlDiagnosticLog(report, GlContextIdentity(), "TEST-TIME");
    CHECK(text.find("FLEET APEX - OPENGL ES RUNTIME DIAGNOSTIC") == 0);
    CHECK(text.find("RESULT: PASSED") != std::string::npos);
    CHECK(text.find("GL_VERSION: " + g_diag.version) != std::string::npos);
    CHECK(text.find("GL_RENDERER: Mali-G52") != std::string::npos);
    CHECK(text.find("GL_MAX_COMPUTE_WORK_GROUP_SIZE: 128 128 64") != std::string::npos);
    CHECK(text.find("glDispatchCompute: PRESENT" ) != std::string::npos);
    CHECK(text.find("observed: 4 7 10 16 22 34 40 52") != std::string::npos);
    CHECK(text.find("VANILLA_OWNED") != std::string::npos);
}

void testGlDiagnosticsFailures() {
    g_currentTest = "gl-diagnostics-failures";

    // A compute shader that does not compile names the program.
    resetDiagMock();
    g_diag.compileFails = true;
    GlDiagnosticReport compileReport;
    runGlesContextDiagnostics(makeDiagnosticApi(), diagConfig(), compileReport);
    CHECK(!compileReport.passed());
    CHECK(compileReport.failureReason.find("transform (compute)") != std::string::npos);
    CHECK(compileReport.failureReason.find("DID NOT COMPILE") != std::string::npos);
    CHECK(!compileReport.dispatch.passed);

    // A link failure is reported as a link failure, not as a compile failure.
    resetDiagMock();
    g_diag.linkFails = true;
    GlDiagnosticReport linkReport;
    runGlesContextDiagnostics(makeDiagnosticApi(), diagConfig(), linkReport);
    CHECK(!linkReport.passed());
    CHECK(linkReport.failureReason.find("DID NOT LINK") != std::string::npos);

    // A fence that never signals is a bounded timeout, never a block.
    resetDiagMock();
    g_diag.fenceSignalled = false;
    GlDiagnosticReport fenceReport;
    runGlesContextDiagnostics(makeDiagnosticApi(), diagConfig(), fenceReport);
    CHECK(!fenceReport.passed());
    CHECK(fenceReport.dispatch.attempted);
    CHECK(!fenceReport.dispatch.completed);
    CHECK(fenceReport.dispatch.failure.find("DID NOT SIGNAL") != std::string::npos);

    // Wrong bytes are caught by the value comparison.
    resetDiagMock();
    g_diag.outputMismatch = true;
    GlDiagnosticReport mismatchReport;
    runGlesContextDiagnostics(makeDiagnosticApi(), diagConfig(), mismatchReport);
    CHECK(!mismatchReport.passed());
    CHECK(mismatchReport.dispatch.attempted);
    CHECK(!mismatchReport.dispatch.passed);
    CHECK(mismatchReport.dispatch.failure.find("DID NOT MATCH") != std::string::npos);

    // A GL error raised by the probe's own calls is reported.
    resetDiagMock();
    g_diag.queryError = true;
    GlDiagnosticReport errorReport;
    runGlesContextDiagnostics(makeDiagnosticApi(), diagConfig(), errorReport);
    CHECK(!errorReport.passed());
    CHECK(errorReport.failureReason.find("GL ERROR") != std::string::npos);
}

void testGlDiagnosticsContextRules() {
    g_currentTest = "gl-diagnostics-context-rules";

    // An ES 3.0 context cannot run compute, and the report says which version.
    resetDiagMock();
    g_diag.version = "OpenGL ES 3.0 v1.r16p0";
    GlDiagnosticReport es30;
    runGlesContextDiagnostics(makeDiagnosticApi(), diagConfig(), es30);
    CHECK(!es30.passed());
    CHECK(!es30.capability.computeUsable());
    CHECK(es30.failureReason.find("OPENGL ES 3.0") != std::string::npos);
    CHECK(!es30.dispatch.attempted);
    CHECK(es30.dispatch.failure.find("SKIPPED") != std::string::npos);
    CHECK(es30.shaders.size() == 3);
    CHECK(es30.shaders[0].infoLog.find("SKIPPED") != std::string::npos);

    // A missing readback entry point skips only the dispatch test.
    resetDiagMock();
    GlesApi noReadback = makeDiagnosticApi();
    noReadback.GetBufferSubData = nullptr;
    GlDiagnosticReport noReadbackReport;
    runGlesContextDiagnostics(noReadback, diagConfig(), noReadbackReport);
    CHECK(noReadbackReport.capability.computeUsable());
    CHECK(!noReadbackReport.dispatch.attempted);
    CHECK(noReadbackReport.dispatch.failure.find("glGetBufferSubData") != std::string::npos);
    CHECK(noReadbackReport.dispatch.failure.find("glMapBufferRange") != std::string::npos);

    // v0.7.8.1: buffer mapping is the GLES 3.0-core readback path, so a context
    // with ONLY mapping entry points (no glGetBufferSubData, which is ES 3.2)
    // must still run the dispatch test to completion.
    resetDiagMock();
    GlesApi mapOnly = makeDiagnosticApi();
    mapOnly.GetBufferSubData = nullptr;
    mapOnly.MapBufferRange = diagMapBufferRange;
    mapOnly.UnmapBuffer = diagUnmapBuffer;
    GlDiagnosticReport mapReport;
    runGlesContextDiagnostics(mapOnly, diagConfig(), mapReport);
    CHECK(mapReport.dispatch.attempted);
    CHECK(mapReport.dispatch.passed);
    CHECK(mapReport.passed());
    CHECK(noReadbackReport.passed());

    // No query entry points at all is an explicit failure, not an empty pass.
    GlesApi empty;
    GlDiagnosticReport emptyReport;
    runGlesContextDiagnostics(empty, diagConfig(), emptyReport);
    CHECK(!emptyReport.passed());
    CHECK(!emptyReport.contextValid);
    CHECK(emptyReport.failureReason.find("glGetString") != std::string::npos);
}

void testGlDiagnosticRunnerAndCache() {
    g_currentTest = "gl-diagnostic-runner";
    resetDiagMock();

    FakeGlRuntime runtime;
    GlDiagnosticRunner runner;
    runner.setRuntime(&runtime);

    // A request alone runs nothing: the render thread must service it.
    runner.request();
    CHECK(runner.pending());
    CHECK(runner.outcome().state == GlProbeState::Pending);

    // Without a current context the probe WAITS instead of failing: the request
    // is retained and the render thread asks again on a later frame.
    std::string error;
    CHECK(!runner.service(&error));
    CHECK(runner.outcome().state == GlProbeState::WaitingForContext);
    CHECK(runner.pending());
    CHECK(runner.outcome().contextWaitAttempts == 1);
    CHECK(runner.outcome().failureReason.find("WAITING FOR GAME RENDER CONTEXT") !=
          std::string::npos);
    CHECK(!runner.outcome().contextValid);
    CHECK(runner.outcome().runs == 0);
    // No full diagnostic ran while waiting, so nothing is claimed.
    CHECK(runner.logText().empty());

    // The context becomes current on a later frame: the retained request runs.
    runtime.context.valid = true;
    runtime.context.eglDisplay = reinterpret_cast<void*>(0x10);
    runtime.context.eglContext = reinterpret_cast<void*>(0x20);
    runtime.context.eglSurface = reinterpret_cast<void*>(0x30);
    CHECK(runner.service(&error));
    CHECK(runner.outcome().state == GlProbeState::Complete);
    CHECK(runner.outcome().contextValid);
    CHECK(runner.outcome().contextKey == runtime.context.key());
    CHECK(!runtime.context.key().empty());
    CHECK(runner.outcome().runs == 1);
    CHECK(!runner.outcome().fromCache);
    CHECK(runner.cache().validFor(runtime.context));

    // The same context is answered from the cache: no second run.
    runner.request();
    CHECK(runner.service(&error));
    CHECK(runner.outcome().fromCache);
    CHECK(runner.outcome().cacheHits == 1);
    CHECK(runner.outcome().runs == 1);

    // A different context invalidates the entry and runs again.
    runtime.context.eglContext = reinterpret_cast<void*>(0x21);
    runner.request();
    CHECK(runner.service(&error));
    CHECK(!runner.outcome().fromCache);
    CHECK(runner.outcome().runs == 2);
    CHECK(runner.cache().contextChanges() == 1);
    CHECK(runner.cache().validFor(runtime.context));

    // A failure after a previous passing report must not keep the old
    // context's driver strings or capability in the new failure outcome.
    runner.cache().invalidate();
    runtime.context.valid = false;
    runner.request();
    for (uint32_t frame = 0; frame < kGlMaxContextWaitAttempts; ++frame) {
        runner.service(nullptr);
    }
    CHECK(runner.outcome().state == GlProbeState::TimedOut);
    CHECK(runner.outcome().report.strings.version.empty());
    CHECK(runner.outcome().report.strings.renderer.empty());
    CHECK(!runner.outcome().report.capability.probed);

    // An unloaded platform layer refuses with its own reason.
    FakeGlRuntime unloaded;
    unloaded.isLoaded = false;
    unloaded.status = "TEST LOADER UNAVAILABLE";
    GlDiagnosticRunner other;
    other.setRuntime(&unloaded);
    other.request();
    CHECK(other.service(&error));
    CHECK(other.outcome().state == GlProbeState::Failed);
    CHECK(other.outcome().failureReason == "TEST LOADER UNAVAILABLE");

    // No runtime at all is still an honest failure.
    GlDiagnosticRunner none;
    none.request();
    CHECK(none.service(&error));
    CHECK(none.outcome().failureReason.find("PLATFORM GL LAYER NOT INSTALLED") !=
          std::string::npos);
}

// A request that never sees a context must time out, and the timeout must still
// produce an exportable failure report.
void testGlDiagnosticContextTimeout() {
    g_currentTest = "gl-diagnostic-context-timeout";
    resetDiagMock();

    FakeGlRuntime runtime;
    GlDiagnosticRunner runner;
    runner.setRuntime(&runtime);
    const auto directory =
        std::filesystem::temp_directory_path() / "apex-gl-diagnostics-timeout-test";
    std::error_code ec;
    std::filesystem::remove_all(directory, ec);
    runner.setExportDirectory(directory.string());

    runner.request();
    uint32_t frames = 0;
    // Bounded loop: the runner must reach a terminal state on its own.
    while (runner.pending() && frames < kGlMaxContextWaitAttempts + 8) {
        runner.service(nullptr);
        ++frames;
    }

    CHECK(runner.outcome().state == GlProbeState::TimedOut);
    CHECK(!runner.pending());
    CHECK(!runner.outcome().contextValid);
    CHECK(runner.outcome().contextWaitAttempts == kGlMaxContextWaitAttempts);
    CHECK(runner.outcome().failureReason.find("TIMED OUT") != std::string::npos);
    CHECK(!runner.logText().empty());
    CHECK(!runner.outcome().savedPath.empty());

    std::ifstream file(runner.outcome().savedPath, std::ios::binary);
    CHECK(file.good());
    std::string content;
    if (file) content.assign(std::istreambuf_iterator<char>(file), {});
    CHECK(content.find("FAILURE:") != std::string::npos);
    CHECK(content.find("TIMED OUT") != std::string::npos);
    CHECK(content.find("CONTEXT CURRENT: 0") != std::string::npos);
    std::filesystem::remove_all(directory, ec);

    // A fresh request resets the wait counter and is retained again.
    runner.request();
    CHECK(runner.outcome().state == GlProbeState::Pending);
    CHECK(runner.outcome().contextWaitAttempts == 0);
    CHECK(runner.pending());
}

void testGlDiagnosticExport() {
    g_currentTest = "gl-diagnostic-export";
    resetDiagMock();

    FakeGlRuntime runtime;
    runtime.context.valid = true;
    runtime.context.eglDisplay = reinterpret_cast<void*>(0x40);
    runtime.context.eglContext = reinterpret_cast<void*>(0x41);
    runtime.context.eglSurface = reinterpret_cast<void*>(0x42);

    GlDiagnosticRunner runner;
    runner.setRuntime(&runtime);
    const auto directory = std::filesystem::temp_directory_path() /
                           "apex-gl-diagnostics-test";
    std::error_code ec;
    std::filesystem::remove_all(directory, ec);
    runner.setExportDirectory(directory.string());

    runner.request();
    CHECK(runner.service(nullptr));
    CHECK(!runner.outcome().savedPath.empty());
    CHECK(!runner.logText().empty());

    std::ifstream file(runner.outcome().savedPath, std::ios::binary);
    CHECK(file.good());
    std::string content;
    if (file) {
        std::string line;
        while (std::getline(file, line)) {
            content += line;
            content += '\n';
        }
    }
    CHECK(content.find("FLEET APEX - OPENGL ES RUNTIME DIAGNOSTIC") != std::string::npos);
    CHECK(content.find("GL_VERSION: " + g_diag.version) != std::string::npos);

    std::string path;
    std::string error;
    CHECK(runner.exportLog(&path, &error));
    CHECK(path == runner.outcome().savedPath);
    std::filesystem::remove_all(directory, ec);

    // Export with no report is refused, never an empty file.
    GlDiagnosticRunner fresh;
    CHECK(!fresh.exportLog(&path, &error));
    CHECK(error.find("NO DIAGNOSTIC REPORT") != std::string::npos);
}

void testGlDiagnosticOwnershipUntouched() {
    g_currentTest = "gl-diagnostic-ownership";
    resetDiagMock();

    GlDiagnosticReport report;
    runGlesContextDiagnostics(makeDiagnosticApi(), diagConfig(), report);
    CHECK(report.passed());

    // Recording a measured capability is not an activation: ownership stays
    // vanilla and the frame plan still chooses the vanilla path.
    RendererCoordinator coordinator;
    coordinator.beginSession(1);
    coordinator.setCapability(report.capability);
    CHECK(coordinator.ownership() == RenderOwnership::VanillaOwned);
    CHECK(coordinator.capabilityProbed());
    const RendererCoordinator::FramePlan plan = coordinator.planFrame(false);
    CHECK(plan.path == ExecutionPath::Vanilla);
    CHECK(coordinator.ownership() == RenderOwnership::VanillaOwned);
}

void testGlDiagnosticCacheUnit() {
    g_currentTest = "gl-diagnostic-cache";

    GlContextIdentity first;
    first.valid = true;
    first.eglContext = reinterpret_cast<void*>(0x100);
    first.eglSurface = reinterpret_cast<void*>(0x200);
    GlContextIdentity second = first;
    second.eglContext = reinterpret_cast<void*>(0x101);

    CHECK(!first.key().empty());
    CHECK(first.sameAs(first));
    CHECK(!first.sameAs(second));
    CHECK(GlContextIdentity().key().empty());

    GlDiagnosticCache cache;
    CHECK(!cache.validFor(first));
    CHECK(cache.report() == nullptr);

    GlDiagnosticReport report;
    report.contextValid = true;
    cache.store(first, report);
    CHECK(cache.validFor(first));
    CHECK(!cache.validFor(second));
    CHECK(cache.report() != nullptr);

    cache.store(second, report);
    CHECK(cache.contextChanges() == 1);
    CHECK(cache.validFor(second));
    CHECK(!cache.validFor(first));

    cache.invalidate();
    CHECK(!cache.validFor(second));
    CHECK(cache.invalidations() == 1);
}

void testStatusStrings() {
    g_currentTest = "status-strings";
    CHECK(std::string(tierId(RendererTier::Gles31Compute)) == "TIER_2_GLES31_COMPUTE");
    CHECK(std::string(tierName(RendererTier::Vanilla)) == "VANILLA RENDERER");
    CHECK(std::string(ownershipId(RenderOwnership::GpuOwned)) == "GPU_OWNED");
    CHECK(std::string(ownershipName(RenderOwnership::VanillaOwned)) == "VANILLA OWNED");
    CHECK(std::string(executionPathName(ExecutionPath::GpuCompute)) == "GPU COMPUTE RENDERER");
    CHECK(std::string(spriteKindName(SpriteKind::Glow)) == "glow");
    CHECK(std::string(blendKindName(BlendKind::Additive)) == "additive");
    CHECK(std::string(GlesComputeBackend::shaderVersionTag()).find("gles310") !=
          std::string::npos);

    // The layout constants are a shader contract; a silent change is a failure.
    CHECK(kDescFloats == 24);
    CHECK(kGroupFloats == 16);
    CHECK(kColorFloats == 12);
    CHECK(kStageFloats == 20);
    CHECK(kVisibleFloats == 16);
    CHECK(kBatchWords == 8);
    CHECK(kComputeWorkGroup == 64);
}

// ---------------------------------------------------------------------------
// Phase 3: Cocos2d atlas adapter
// ---------------------------------------------------------------------------

CocosBatchHeader makeCocosHeader(uint32_t quads, uint32_t capacity, uint32_t texture = 7u) {
    CocosBatchHeader header;
    header.batchId = 42;
    header.batchGeneration = 3;
    header.category = BatchCategory::PlayLayerObjects;
    header.atlasCapacity = capacity;
    header.activeQuads = quads;
    header.material.textureName = texture;
    header.material.textureWidth = 512;
    header.material.textureHeight = 512;
    header.material.blend = CocosBlendState{0x0302u, 0x0303u, 0x8006u};
    header.material.blendClass = classifyBlend(header.material.blend, false);
    header.material.programName = 11;
    header.material.contextGeneration = 1;
    return header;
}

CocosVertex makeVertex(float x, float y, float u, float v) {
    CocosVertex vertex;
    vertex.x = x;
    vertex.y = y;
    vertex.z = 0.f;
    vertex.r = 10;
    vertex.g = 20;
    vertex.b = 30;
    vertex.a = 200;
    vertex.u = u;
    vertex.v = v;
    return vertex;
}

CocosQuad makeCocosQuad(float x, float y) {
    CocosQuad quad;
    quad.tl = makeVertex(x, y + 10.f, 0.1f, 0.2f);
    quad.bl = makeVertex(x, y, 0.1f, 0.8f);
    quad.tr = makeVertex(x + 10.f, y + 10.f, 0.9f, 0.2f);
    quad.br = makeVertex(x + 10.f, y, 0.9f, 0.8f);
    return quad;
}

void testCocosAdapterCapture() {
    g_currentTest = "cocos-adapter-capture";
    CocosBatchAdapter adapter;
    std::string reason;

    CocosBatchHeader header = makeCocosHeader(2, 100);
    REQUIRE(adapter.begin(header, &reason));
    REQUIRE(adapter.writableQuads() != nullptr);
    CHECK(adapter.writableCount() == 2);
    adapter.writableQuads()[0] = makeCocosQuad(0.f, 0.f);
    adapter.writableQuads()[1] = makeCocosQuad(20.f, 0.f);
    REQUIRE(adapter.commit(&reason));

    const CocosBatchSnapshot& snapshot = adapter.snapshot();
    CHECK(snapshot.valid);
    CHECK(snapshot.usable());
    CHECK(snapshot.quadCount() == 2);
    CHECK(adapter.hasValidSnapshot());
    CHECK(adapter.lastSnapshotId() != 0);
    CHECK(adapter.isCurrent(snapshot.snapshotId));
    CHECK(!adapter.isCurrent(0));
    CHECK(adapter.acceptedBatches() == 1);
    CHECK(adapter.rejectedBatches() == 0);

    // Bounds cover both quads: x 0..30, y 0..10 (local space).
    CHECK(near(snapshot.localBounds.minX, 0.f));
    CHECK(near(snapshot.localBounds.maxX, 30.f));
    CHECK(near(snapshot.localBounds.maxY, 10.f));
    CHECK(snapshot.boundsFinite);

    // Colour bytes, UVs and XYZ survive the copy untouched.
    CHECK(snapshot.quads[0].tl.r == 10);
    CHECK(snapshot.quads[0].tl.g == 20);
    CHECK(snapshot.quads[0].tl.b == 30);
    CHECK(snapshot.quads[0].tl.a == 200);
    CHECK(near(snapshot.quads[0].tl.u, 0.1f));
    CHECK(near(snapshot.quads[0].tl.v, 0.2f));
    CHECK(near(snapshot.quads[0].tl.y, 10.f));
    CHECK(near(snapshot.quads[0].br.x, 10.f));

    // Native corner order tl, bl, tr, br is preserved, not re-sorted.
    CHECK(snapshot.quads[0].tl.y > snapshot.quads[0].bl.y);
    CHECK(near(snapshot.quads[0].tl.x, snapshot.quads[0].bl.x));
    CHECK(snapshot.quads[0].tr.x > snapshot.quads[0].tl.x);

    // Atlas order is preserved: quad 1 is the one written second.
    CHECK(snapshot.quads[1].tl.x > snapshot.quads[0].tl.x);

    // The vertex layout mirrors ccV3F_C4B_T2F.
    CHECK(sizeof(CocosVertex) == 24);
    CHECK(sizeof(CocosQuad) == 96);
}

void testCocosAdapterRejections() {
    g_currentTest = "cocos-adapter-rejections";
    CocosBatchAdapter adapter(4);
    std::string reason;

    // More active quads than the atlas claims to hold.
    CocosBatchHeader overCapacity = makeCocosHeader(9, 2);
    CHECK(!adapter.begin(overCapacity, &reason));
    CHECK(reason.find("CAPACITY") != std::string::npos);
    CHECK(adapter.overflowBatches() == 1);

    // More than the adapter's own bound.
    CocosBatchHeader tooLarge = makeCocosHeader(5, 100);
    CHECK(!adapter.begin(tooLarge, &reason));
    CHECK(adapter.overflowBatches() == 2);

    // An atlas with no reported capacity cannot be validated.
    CocosBatchHeader noCapacity = makeCocosHeader(0, 0);
    CHECK(!adapter.begin(noCapacity, &reason));
    CHECK(reason.find("CAPACITY") != std::string::npos);

    // No texture means no material, so no draw.
    CocosBatchHeader noTexture = makeCocosHeader(1, 10, 0u);
    CHECK(!adapter.begin(noTexture, &reason));
    CHECK(reason.find("TEXTURE") != std::string::npos);

    // A world-space capture is not what the atlas produces.
    CocosBatchHeader worldSpace = makeCocosHeader(1, 10);
    worldSpace.space = GeometrySpace::World;
    CHECK(!adapter.begin(worldSpace, &reason));

    // Non-finite matrices are rejected before any quad is read.
    CocosBatchHeader badMatrix = makeCocosHeader(1, 10);
    badMatrix.projection[3] = std::nanf("");
    CHECK(!adapter.begin(badMatrix, &reason));

    // One non-finite vertex rejects the WHOLE batch; no subset is published.
    CocosBatchHeader good = makeCocosHeader(2, 10);
    REQUIRE(adapter.begin(good, &reason));
    adapter.writableQuads()[0] = makeCocosQuad(0.f, 0.f);
    adapter.writableQuads()[1] = makeCocosQuad(1.f, 1.f);
    adapter.writableQuads()[1].br.x = std::nanf("");
    CHECK(!adapter.commit(&reason));
    CHECK(!adapter.snapshot().valid);
    CHECK(!adapter.snapshot().usable());
    CHECK(adapter.snapshot().quads.empty());
    CHECK(adapter.invalidGeometryBatches() >= 1);

    // Zero quads is a legal, empty copy.
    CocosBatchHeader empty = makeCocosHeader(0, 10);
    REQUIRE(adapter.begin(empty, &reason));
    CHECK(adapter.commit(&reason));
    CHECK(adapter.snapshot().valid);
    CHECK(adapter.snapshot().quadCount() == 0);
    CHECK(!adapter.snapshot().usable());   // an empty batch is never drawn custom
}

void testCocosAdapterTransformOnce() {
    g_currentTest = "cocos-adapter-transform-once";
    // Atlas vertices are batch-node local and the modelview already holds the
    // node transform, so the pipeline must apply projection*modelView exactly
    // once. A translation must therefore move a vertex by ONE unit, not two.
    float modelView[16] = {1.f, 0.f, 0.f, 0.f, 0.f, 1.f, 0.f, 0.f,
                           0.f, 0.f, 1.f, 0.f, 5.f, 0.f, 0.f, 1.f};
    float projection[16] = {1.f, 0.f, 0.f, 0.f, 0.f, 1.f, 0.f, 0.f,
                            0.f, 0.f, 1.f, 0.f, 0.f, 0.f, 0.f, 1.f};
    float mvp[16];
    CocosBatchAdapter::makeModelViewProjection(modelView, projection, mvp);

    const CocosVertex vertex = makeVertex(0.f, 0.f, 0.f, 0.f);
    float clip[4];
    CocosBatchAdapter::transformMvp(mvp, vertex, clip);
    CHECK(near(clip[0], 5.f));
    CHECK(near(clip[3], 1.f));

    // Applying the modelview a second time would give 10: the API never does.
    float doubleMvp[16];
    CocosBatchAdapter::multiplyMat4(mvp, modelView, doubleMvp);
    float doubleClip[4];
    CocosBatchAdapter::transformMvp(doubleMvp, vertex, doubleClip);
    CHECK(near(doubleClip[0], 10.f));
    CHECK(!near(clip[0], doubleClip[0]));

    // projection * modelView order: a projection scale must scale the result.
    float scaledProjection[16] = {2.f, 0.f, 0.f, 0.f, 0.f, 2.f, 0.f, 0.f,
                                  0.f, 0.f, 1.f, 0.f, 0.f, 0.f, 0.f, 1.f};
    CocosBatchAdapter::makeModelViewProjection(modelView, scaledProjection, mvp);
    CocosBatchAdapter::transformMvp(mvp, vertex, clip);
    CHECK(near(clip[0], 10.f));

    // Matrix parity helper: identical matrices agree, a shifted one does not.
    CHECK(CocosBatchAdapter::matricesAgree(modelView, modelView, 0.f));
    float shifted[16];
    std::memcpy(shifted, modelView, sizeof(shifted));
    shifted[12] = 5.5f;
    CHECK(!CocosBatchAdapter::matricesAgree(modelView, shifted, 0.01f));
    CHECK(CocosBatchAdapter::matricesAgree(modelView, shifted, 1.0f));
}

void testCocosAdapterTextureLifetime() {
    g_currentTest = "cocos-adapter-texture-lifetime";
    CocosBatchAdapter adapter;
    std::string reason;
    CocosBatchHeader header = makeCocosHeader(1, 10, 77u);
    REQUIRE(adapter.begin(header, &reason));
    adapter.writableQuads()[0] = makeCocosQuad(0.f, 0.f);
    REQUIRE(adapter.commit(&reason));

    CHECK(adapter.textureStillValid(77u, 1u));
    CHECK(!adapter.textureStillValid(78u, 1u));
    CHECK(!adapter.textureStillValid(77u, 2u));
    CHECK(adapter.trackedTextures() == 1);

    // A context change invalidates every name, and a name from the old context
    // is refused even if the driver would hand out the same number again.
    adapter.onContextLost(2u);
    CHECK(!adapter.textureStillValid(77u, 1u));
    CHECK(!adapter.textureStillValid(77u, 2u));
    CHECK(adapter.trackedTextures() == 0);
    CHECK(!adapter.snapshot().usable());
    CHECK(adapter.contextGeneration() == 2u);

    // Material compatibility: every pixel-changing field must agree.
    CocosMaterial a;
    a.textureName = 3;
    a.blend.srcFactor = 0x0302;
    a.blend.dstFactor = 0x0303;
    a.programName = 9;
    a.contextGeneration = 1;
    CocosMaterial b = a;
    CHECK(a.sameForDraw(b));
    b.textureName = 4;
    CHECK(!a.sameForDraw(b));
    b = a;
    b.programName = 10;
    CHECK(!a.sameForDraw(b));
    b = a;
    b.contextGeneration = 2;
    CHECK(!a.sameForDraw(b));
}

void testBlendClassification() {
    g_currentTest = "blend-classification";
    CHECK(classifyBlend(CocosBlendState{0x0302u, 0x0303u, 0x8006u}, false) == BlendClass::Alpha);
    CHECK(classifyBlend(CocosBlendState{0x0302u, 0x0001u, 0x8006u}, false) ==
          BlendClass::Additive);
    CHECK(classifyBlend(CocosBlendState{0x0001u, 0x0001u, 0x8006u}, false) ==
          BlendClass::Additive);
    CHECK(classifyBlend(CocosBlendState{0x0001u, 0x0303u, 0x8006u}, true) ==
          BlendClass::Premultiplied);
    // An unset equation is FUNC_ADD on the driver, so it is accepted.
    CHECK(classifyBlend(CocosBlendState{0x0302u, 0x0303u, 0u}, false) == BlendClass::Alpha);
    // Subtract is not a sprite blend and must never be claimed.
    CHECK(classifyBlend(CocosBlendState{0x0302u, 0x0303u, 0x800Au}, false) ==
          BlendClass::Unknown);
    CHECK(classifyBlend(CocosBlendState{0x0000u, 0x0000u, 0x8006u}, false) ==
          BlendClass::Unknown);
}

void testBatchClassification() {
    g_currentTest = "batch-classification";
    BatchIdentity identity;
    CHECK(classifyBatch(identity) == BatchCategory::Unknown);

    identity.underPlayLayer = true;
    CHECK(classifyBatch(identity) == BatchCategory::PlayLayerObjects);

    // An overlay above a live PlayLayer is not level geometry.
    identity.underPauseMenu = true;
    CHECK(classifyBatch(identity) == BatchCategory::PauseMenu);

    identity.underPauseMenu = false;
    identity.fleetHud = true;
    CHECK(classifyBatch(identity) == BatchCategory::HUD);

    identity.fleetHud = false;
    identity.modCreated = true;
    CHECK(classifyBatch(identity) == BatchCategory::ModCreated);

    identity.modCreated = false;
    identity.underEditor = true;
    CHECK(classifyBatch(identity) == BatchCategory::Editor);

    identity.underEditor = false;
    identity.underPlayLayer = false;
    identity.underMenu = true;
    CHECK(classifyBatch(identity) == BatchCategory::Menu);

    CHECK(std::string(batchCategoryId(BatchCategory::PlayLayerObjects)) ==
          "PLAYLAYER_OBJECTS");
    CHECK(std::string(batchCategoryName(BatchCategory::Particles)) == "particles");
}

// ---------------------------------------------------------------------------
// Phase 2: observation recorder
// ---------------------------------------------------------------------------

void testBatchObserver() {
    g_currentTest = "batch-observer";
    BatchObserver observer;

    observer.beginFrame();
    BatchObservationSample sample;
    sample.category = BatchCategory::PauseMenu;
    sample.quadCount = 4;
    CHECK(observer.record(sample));
    sample.category = BatchCategory::PlayLayerObjects;
    sample.quadCount = 50;
    sample.vertexDataCaptured = true;
    sample.blendClass = BlendClass::Alpha;
    CHECK(observer.record(sample));
    sample.category = BatchCategory::HUD;
    sample.quadCount = 6;
    CHECK(observer.record(sample));
    observer.endFrame();

    const FrameBatchReport& report = observer.report();
    CHECK(report.recorded == 3);
    CHECK(!report.truncated);
    CHECK(report.playLayerBatches == 1);
    CHECK(report.pauseBatches == 1);
    CHECK(report.hudBatches == 1);
    CHECK(report.totalQuads == 60);
    CHECK(report.largestBatchQuads == 50);
    // The candidate is the first eligible level batch, recorded second.
    CHECK(report.candidateDrawOrder == 2);
    CHECK(report.candidateQuads == 50);
    CHECK(std::string(frameBatchReportLine(report)).find("batches=3") != std::string::npos);

    // Overflow is bounded and truthful, never an allocation.
    observer.beginFrame();
    for (size_t i = 0; i < BatchObserver::capacity() + 5; ++i) {
        BatchObservationSample bulk;
        bulk.category = BatchCategory::Unknown;
        bulk.quadCount = 1;
        observer.record(bulk);
    }
    observer.endFrame();
    CHECK(observer.report().recorded == BatchObserver::capacity());
    CHECK(observer.report().truncated);
    CHECK(observer.droppedRecords() == 5);
    CHECK(observer.truncatedFrames() == 1);

    // A batch too large to copy is never a candidate even when it is a level
    // batch with a valid blend.
    observer.beginFrame();
    BatchObservationSample huge;
    huge.category = BatchCategory::PlayLayerObjects;
    huge.quadCount = 99999;
    huge.tooLarge = true;
    huge.vertexDataCaptured = true;
    huge.blendClass = BlendClass::Alpha;
    observer.record(huge);
    observer.endFrame();
    CHECK(observer.report().candidateDrawOrder == 0);

    // A sample built from a header carries the material through unchanged.
    CocosBatchHeader header = makeCocosHeader(12, 100, 31u);
    const BatchObservationSample built = makeBatchSample(header, true);
    CHECK(built.quadCount == 12);
    CHECK(built.capacity == 100);
    CHECK(built.textureName == 31u);
    CHECK(built.vertexDataCaptured);
    CHECK(!built.tooLarge);
}

// ---------------------------------------------------------------------------
// Phase 5: per-batch ownership
// ---------------------------------------------------------------------------

BatchEligibility makeEligible() {
    BatchEligibility eligibility;
    eligibility.category = BatchCategory::PlayLayerObjects;
    eligibility.geometryValid = true;
    eligibility.transformKnown = true;
    eligibility.textureValid = true;
    eligibility.programKnown = true;
    eligibility.blendClass = BlendClass::Alpha;
    eligibility.quadCount = 64;
    eligibility.maxQuads = kMaxCocosQuadsPerBatch;
    return eligibility;
}

void testBatchOwnershipDecision() {
    g_currentTest = "batch-ownership-decision";
    // Default: everything off. The batch stays vanilla.
    BatchOwnershipDecision decision = decideBatchOwnership(makeEligible());
    CHECK(decision.owner == BatchOwner::VanillaOwned);
    CHECK(hasReason(decision.reasons, BatchRejectReason::MissingCapability));

    BatchEligibility eligibility = makeEligible();
    eligibility.capabilityProbed = true;
    eligibility.pipelineReady = true;
    decision = decideBatchOwnership(eligibility);
    // A verified pipeline without the custom gate earns a SHADOW draw only.
    CHECK(decision.owner == BatchOwner::ShadowOwned);
    CHECK(decision.reasons == BatchRejectReason::None);

    eligibility.shadowVerified = true;
    decision = decideBatchOwnership(eligibility);
    CHECK(decision.owner == BatchOwner::ShadowOwned);
    CHECK(hasReason(decision.reasons, BatchRejectReason::ExperimentalGateOff));
    CHECK(decision.shadowAllowed());

    eligibility.customGateEnabled = true;
    decision = decideBatchOwnership(eligibility);
    CHECK(decision.owner == BatchOwner::CustomOwned);
    CHECK(decision.customAllowed());
    CHECK(decision.reasons == BatchRejectReason::None);

    // Each fail-safe condition alone returns the batch to vanilla.
    eligibility.contextLost = true;
    CHECK(decideBatchOwnership(eligibility).owner == BatchOwner::VanillaOwned);
    eligibility = makeEligible();
    eligibility.capabilityProbed = true;
    eligibility.pipelineReady = true;
    eligibility.shadowVerified = true;
    eligibility.customGateEnabled = true;
    eligibility.category = BatchCategory::HUD;
    decision = decideBatchOwnership(eligibility);
    CHECK(decision.owner == BatchOwner::VanillaOwned);
    CHECK(hasReason(decision.reasons, BatchRejectReason::NotLevelGeometry));

    eligibility.category = BatchCategory::PlayLayerObjects;
    eligibility.quadCount = kMaxCocosQuadsPerBatch + 1;
    CHECK(decideBatchOwnership(eligibility).owner == BatchOwner::VanillaOwned);

    eligibility = makeEligible();
    eligibility.capabilityProbed = true;
    eligibility.pipelineReady = true;
    eligibility.shadowVerified = true;
    eligibility.customGateEnabled = true;
    eligibility.blendClass = BlendClass::Unknown;
    decision = decideBatchOwnership(eligibility);
    CHECK(decision.owner == BatchOwner::VanillaOwned);
    CHECK(hasReason(decision.reasons, BatchRejectReason::UnsupportedBlend));

    CHECK(describeRejectReasons(decision.reasons).find("UNSUPPORTED BLEND") !=
          std::string::npos);
    CHECK(describeRejectReasons(BatchRejectReason::None).empty());
    CHECK(std::string(batchOwnerId(BatchOwner::CustomOwned)) == "CUSTOM_OWNED");
}

void testBatchOwnershipTable() {
    g_currentTest = "batch-ownership-table";
    BatchOwnershipTable table;
    BatchRejectReason reason = BatchRejectReason::None;

    CHECK(table.ownerOf(1, 1) == BatchOwner::VanillaOwned);
    CHECK(!table.exclusivelyOwned(1, 1));

    REQUIRE(table.claim(1, 1, BatchOwner::ShadowOwned, &reason));
    CHECK(table.ownerOf(1, 1) == BatchOwner::ShadowOwned);
    CHECK(table.exclusivelyOwned(1, 1));
    CHECK(table.claims() == 1);

    // A second owner for the same batch is refused, including the same one.
    CHECK(!table.claim(1, 1, BatchOwner::CustomOwned, &reason));
    CHECK(reason == BatchRejectReason::AlreadyOwned);
    CHECK(table.refusals() == 1);
    CHECK(table.ownerOf(1, 1) == BatchOwner::ShadowOwned);

    // A new generation is a different batch.
    CHECK(table.claim(1, 2, BatchOwner::CustomOwned, &reason));
    CHECK(table.customOwnedCount() == 1);

    table.release(1, 2);
    CHECK(table.customOwnedCount() == 0);
    CHECK(table.ownerOf(1, 2) == BatchOwner::VanillaOwned);

    // A zero id is not a batch.
    CHECK(!table.claim(0, 1, BatchOwner::ShadowOwned, &reason));

    table.reset();
    CHECK(table.ownerOf(1, 1) == BatchOwner::VanillaOwned);
    CHECK(!table.claim(2, 1, BatchOwner::VanillaOwned, &reason) == false);
    table.noteDraw(BatchOwner::CustomOwned);
    table.noteDraw(BatchOwner::ShadowOwned);
    CHECK(table.customDraws() == 1);
    CHECK(table.shadowDraws() == 1);
}

// ---------------------------------------------------------------------------
// Phase 6: capability-based backend selection and benchmarks
// ---------------------------------------------------------------------------

void testBackendSelection() {
    g_currentTest = "backend-selection";
    BackendSelectionInput input;
    BackendSelection selection = selectBackend(input);
    CHECK(selection.backend == RendererBackend::Vanilla);
    CHECK(selection.vanillaVisible);
    CHECK(std::string(selection.reason) == "CONTEXT NOT PROBED");

    input.capabilityProbed = true;
    input.gpuConsent = true;
    input.computeUsable = true;
    input.pipelineReady = true;
    input.instancedDraw = true;
    input.shadowReady = true;
    selection = selectBackend(input);
    CHECK(selection.backend == RendererBackend::ShadowOnly);
    CHECK(std::string(selection.reason) == "PARITY GATE NOT PASSED");

    input.parityPassed = true;
    selection = selectBackend(input);
    CHECK(selection.backend == RendererBackend::GpuCompute);
    CHECK(!selection.vanillaVisible);
    CHECK(!selection.customRefused);
    CHECK(std::string(selection.reason).find("INSTANCED COLLAPSE") != std::string::npos);

    input.indirectDraw = true;
    selection = selectBackend(input);
    CHECK(std::string(selection.reason).find("INDIRECT") != std::string::npos);

    // Thermal pressure outranks every custom path.
    input.thermalConstrained = true;
    selection = selectBackend(input);
    CHECK(selection.backend == RendererBackend::Vanilla);
    CHECK(std::string(selection.reason) == "THERMAL CONSTRAINT");
    input.thermalConstrained = false;

    // No instanced draw means no readback-free submission; the shadow pass may
    // still run, so the visible frame goes back to vanilla or to shadow-only.
    input.instancedDraw = false;
    selection = selectBackend(input);
    CHECK(std::string(selection.reason) == "NO INSTANCED DRAW ENTRY POINT");
    CHECK(selection.vanillaVisible);
    input.shadowReady = false;
    selection = selectBackend(input);
    CHECK(selection.backend == RendererBackend::Vanilla);
    input.shadowReady = true;

    // CPU consent alone is enough only when the CPU pipeline exists.
    BackendSelectionInput cpu;
    cpu.capabilityProbed = true;
    cpu.cpuConsent = true;
    selection = selectBackend(cpu);
    CHECK(selection.backend == RendererBackend::Vanilla);
    cpu.cpuPipelineReady = true;
    selection = selectBackend(cpu);
    // v0.7.8.1: a ready CPU pipeline is not enough. The reference renderer does
    // not submit a visible frame, so it stays out of the visible-frame decision.
    CHECK(selection.backend == RendererBackend::Vanilla);
    CHECK(selection.vanillaVisible);
    cpu.cpuCanDrawVisible = true;
    selection = selectBackend(cpu);
    CHECK(selection.backend == RendererBackend::CpuReference);

    // A probed GLES 3.0 context with no shadow pass still loads and runs.
    GpuCapability capability;
    capability.probed = true;
    capability.isOpenGlEs = true;
    capability.major = 3;
    capability.minor = 0;
    capability.blockedReason = "GLES 3.1 REQUIRED FOR COMPUTE";
    BackendSelectionInput capInput;
    capInput.gpuConsent = true;
    selection = selectBackendForCapability(capability, capInput);
    CHECK(selection.backend == RendererBackend::Vanilla);
    CHECK(selection.detail == "GLES 3.1 REQUIRED FOR COMPUTE");
    CHECK(std::string(rendererBackendId(selection.backend)) == "BACKEND_VANILLA");
}

void testRendererBenchmark() {
    g_currentTest = "renderer-benchmark";
    FrameTimeRing ring;
    CHECK(!ring.stats().valid());
    CHECK(!ring.add(std::nanf("")));
    CHECK(!ring.add(-1.f));
    CHECK(ring.rejected() == 2);

    for (int i = 1; i <= 100; ++i) {
        CHECK(ring.add(static_cast<float>(i)));
    }
    const FrameTimeStats stats = ring.stats();
    CHECK(stats.valid());
    CHECK(stats.samples == 100);
    CHECK(near(stats.p50, 51.f, 1.f));
    CHECK(near(stats.p95, 96.f, 1.f));
    CHECK(near(stats.p99, 100.f, 1.f));
    CHECK(near(stats.max, 100.f));
    CHECK(stats.p50 < stats.p95 && stats.p95 <= stats.p99);

    // A full ring drops the oldest sample and says so.
    for (size_t i = 0; i < kMaxBenchmarkSamples; ++i) ring.add(10.f);
    CHECK(ring.evicted() > 0);
    CHECK(ring.count() == kMaxBenchmarkSamples);

    RendererBenchmarkReport baseline;
    baseline.scenario = BenchmarkScenario::VanillaBaseline;
    FrameTimeRing baseRing;
    for (int i = 0; i < 200; ++i) baseRing.add(16.0f + static_cast<float>(i % 3));
    baseline.frame = baseRing.stats();
    baseline.counters.fallbacks = 2;
    CHECK(baseline.usable());

    // An identical run is not an improvement.
    RendererBenchmarkReport candidate = baseline;
    candidate.scenario = BenchmarkScenario::GpuCustomCompute;
    BenchmarkVerdict verdict = compareScenarios(baseline, candidate);
    CHECK(verdict.evaluated);
    CHECK(!verdict.improved);
    CHECK(!verdict.acceptable);
    CHECK(verdict.reason == "P50 IMPROVEMENT BELOW THRESHOLD");

    // A clear, stable gain is accepted.
    FrameTimeRing fastRing;
    for (int i = 0; i < 200; ++i) fastRing.add(12.0f + static_cast<float>(i % 3));
    candidate.frame = fastRing.stats();
    verdict = compareScenarios(baseline, candidate);
    CHECK(verdict.improved);
    CHECK(verdict.acceptable);
    CHECK(verdict.p50GainPercent > 5.f);

    // A p95 regression rejects the same gain.
    FrameTimeRing tailRing;
    for (int i = 0; i < 175; ++i) tailRing.add(12.0f);
    for (int i = 0; i < 25; ++i) tailRing.add(40.0f);
    candidate = baseline;
    candidate.scenario = BenchmarkScenario::GpuCustomCompute;
    candidate.frame = tailRing.stats();
    verdict = compareScenarios(baseline, candidate);
    CHECK(!verdict.acceptable);
    CHECK(verdict.reason == "P95 REGRESSION");

    // Visual parity outranks timing.
    candidate = baseline;
    candidate.scenario = BenchmarkScenario::GpuCustomCompute;
    candidate.frame = fastRing.stats();
    candidate.parityChecked = true;
    candidate.parityPassed = false;
    verdict = compareScenarios(baseline, candidate);
    CHECK(!verdict.acceptable);
    CHECK(verdict.reason == "VISUAL PARITY FAILED");

    // More fallbacks means the gain is probably vanilla's.
    candidate = baseline;
    candidate.scenario = BenchmarkScenario::GpuCustomCompute;
    candidate.frame = fastRing.stats();
    candidate.counters.fallbacks = 50;
    verdict = compareScenarios(baseline, candidate);
    CHECK(verdict.reason == "MORE FALLBACKS THAN BASELINE");

    // Reports render both as text and as JSON.
    const std::string text = rendererBenchmarkText(candidate, &baseline);
    CHECK(text.find("scenario: GPU_CUSTOM_COMPUTE") != std::string::npos);
    CHECK(text.find("frame ms p99:") != std::string::npos);
    CHECK(text.find("verdict:") != std::string::npos);
    const std::string json = rendererBenchmarkJson(candidate, &baseline);
    CHECK(json.find("\"scenario\":\"GPU_CUSTOM_COMPUTE\"") != std::string::npos);
    CHECK(json.find("\"accepted_by_default\":false") != std::string::npos);
    CHECK(std::string(benchmarkScenarioId(BenchmarkScenario::Hybrid)) == "HYBRID");
    CHECK(std::string(benchmarkScenarioName(BenchmarkScenario::ObservationHooks)).find(
              "observation") != std::string::npos);
}

// ---------------------------------------------------------------------------
// Phase 4: shadow renderer refusals (the draw itself needs a real driver)
// ---------------------------------------------------------------------------

void testShadowRendererGates() {
    g_currentTest = "shadow-renderer-gates";
    GlesApi api;   // no entry points resolved
    ShadowRenderer renderer;
    std::string error;

    GpuCapability capability;
    CHECK(!renderer.initialize(api, capability, &error));
    CHECK(renderer.status() == ShadowRenderer::Status::CapabilityRejected);
    CHECK(error.find("NOT PROBED") != std::string::npos);

    capability.probed = true;
    capability.isOpenGlEs = false;
    CHECK(!renderer.initialize(api, capability, &error));
    CHECK(error.find("NOT AN OPENGL ES") != std::string::npos);

    capability.isOpenGlEs = true;
    capability.major = 2;
    CHECK(!renderer.initialize(api, capability, &error));
    CHECK(error.find("GLES 3.0") != std::string::npos);

    capability.major = 3;
    capability.minor = 0;
    CHECK(!renderer.initialize(api, capability, &error));
    CHECK(renderer.status() == ShadowRenderer::Status::ApiIncomplete);
    CHECK(!renderer.ready());
    CHECK(std::string(renderer.statusText()) == "ENTRY POINTS INCOMPLETE");

    // An unready renderer refuses to draw or self test instead of crashing.
    CocosBatchSnapshot snapshot;
    CHECK(!renderer.renderBatch(snapshot, &error));
    CHECK(!renderer.runSelfTest(&error));

    // The shaders are GLSL ES 3.00, not desktop GLSL.
    CHECK(std::string(ShadowRenderer::vertexShaderSource()).rfind("#version 300 es", 0) == 0);
    CHECK(std::string(ShadowRenderer::fragmentShaderSource()).rfind("#version 300 es", 0) == 0);
    CHECK(std::string(ShadowRenderer::fragmentShaderSource()).find("precision mediump float") !=
          std::string::npos);
    CHECK(std::string(ShadowRenderer::vertexShaderSource()).find("u_mvp") !=
          std::string::npos);

    // The entry-point gate is explicit, and an empty table fails it.
    GlesApi empty = makeEmptyGlesApi();
    CHECK(!empty.completeForShadow());
    CHECK(!empty.completeForCompute());
    CHECK(!empty.completeForDiagnostics());
}

// ---------------------------------------------------------------------------
// v0.7.8.1 - audit fixes
// ---------------------------------------------------------------------------

void testGlTokenValues() {
    std::printf("testGlTokenValues\n");
    g_currentTest = "gl-token-values";
    // Values re-checked against Khronos GLES3/gl31.h. Two of these were WRONG
    // before v0.7.8.1: the compute block count read the VERTEX-stage enum, and
    // the storage-buffer binding read the geometry-stage block count.
    CHECK(kGlMaxVertexShaderStorageBlocks == 0x90D6);
    CHECK(kGlMaxFragmentShaderStorageBlocks == 0x90DA);
    CHECK(kGlMaxComputeShaderStorageBlocks == 0x90DB);
    CHECK(kGlMaxCombinedShaderStorageBlocks == 0x90DC);
    CHECK(kGlMaxShaderStorageBufferBindings == 0x90DD);
    CHECK(kGlMaxShaderStorageBlockSize == 0x90DE);
    CHECK(kGlShaderStorageBufferBinding == 0x90D3);
    CHECK(kGlShaderStorageBuffer == 0x90D2);
    // The blend-equation alpha query was 0x800A (= GL_FUNC_SUBTRACT) before
    // v0.7.8.1. The graphics harness caught it: glGetIntegerv rejected it, so the
    // shadow pass restored the game's blend equation with an uninitialised value.
    CHECK(kGlBlendEquationAlpha == 0x883D);
    CHECK(kGlBlendEquationAlpha != 0x800A);
    CHECK(kGlBlendEquationRgb == 0x8009);
    CHECK(kGlBlendSrcAlpha == 0x80CB);
    CHECK(kGlBlendDstAlpha == 0x80CA);
    // The four enums are distinct, so a copy-paste cannot make two of them
    // read the same driver limit again.
    CHECK(kGlMaxVertexShaderStorageBlocks != kGlMaxComputeShaderStorageBlocks);
    CHECK(kGlShaderStorageBufferBinding != kGlMaxVertexShaderStorageBlocks);
}

GlesContextStrings es31Strings() {
    GlesContextStrings strings;
    strings.vendor = "Test";
    strings.renderer = "Mali-G52";
    strings.version = "OpenGL ES 3.2 v1.r32p1";
    strings.shadingLanguage = "OpenGL ES GLSL ES 3.20";
    return strings;
}

GlesFunctionPresence completePresence() {
    GlesFunctionPresence presence;
    presence.dispatchCompute = true;
    presence.shaderStorageBuffers = true;
    presence.memoryBarrier = true;
    presence.fenceSync = true;
    presence.instancedDraw = true;
    presence.instancedAttributes = true;
    presence.vertexArrayObjects = true;
    return presence;
}

GlesComputeLimits generousLimits() {
    GlesComputeLimits limits;
    limits.maxWorkGroupCount[0] = 65535;
    limits.maxWorkGroupCount[1] = 65535;
    limits.maxWorkGroupCount[2] = 65535;
    limits.maxWorkGroupSize[0] = 128;
    limits.maxWorkGroupSize[1] = 128;
    limits.maxWorkGroupSize[2] = 64;
    limits.maxWorkGroupInvocations = 128;
    limits.maxShaderStorageBufferBindings = 70;
    limits.maxShaderStorageBlockSize = 268435456;
    limits.maxComputeShaderStorageBlocks = 35;
    limits.maxCombinedShaderStorageBlocks = 70;
    return limits;
}

void testVertexStageStorageBlockGate() {
    std::printf("testVertexStageStorageBlockGate\n");
    g_currentTest = "vertex-ssbo-gate";

    // Every Mali driver reports 0 vertex-stage shader storage blocks. The draw
    // path is therefore chosen from what the driver reports: with the
    // instanced-attribute entry points present the compute path stays usable on
    // the portable draw variant, and it is REFUSED when that variant is absent.
    GlesComputeLimits maliLimits = generousLimits();
    maliLimits.maxVertexShaderStorageBlocks = 0;
    GpuCapability mali = GpuCapabilityProbe::analyse(es31Strings(), completePresence(), maliLimits);
    CHECK(mali.computeUsable());
    CHECK(!mali.vertexStageStorageBlocks);
    CHECK(mali.vertexAttributeDraw);
    CHECK(mali.drawStrategy == GpuCapability::DrawStrategy::VertexAttributes);
    CHECK(std::string(capabilityConclusion(mali)).find("INSTANCED-ATTRIBUTE") !=
          std::string::npos);

    // Zero vertex-stage blocks AND no attribute path: refused with the reason.
    GlesFunctionPresence noAttributes = completePresence();
    noAttributes.instancedAttributes = false;
    GpuCapability maliNoPath =
        GpuCapabilityProbe::analyse(es31Strings(), noAttributes, maliLimits);
    CHECK(!maliNoPath.computeUsable());
    CHECK(!maliNoPath.vertexAttributeDraw);
    CHECK(maliNoPath.drawStrategy == GpuCapability::DrawStrategy::None);
    CHECK(maliNoPath.blockedReason.find("INSTANCED-ATTRIBUTE") != std::string::npos);

    // A vertex stage that does have storage blocks keeps the SSBO draw path.
    GlesComputeLimits goodLimits = generousLimits();
    goodLimits.maxVertexShaderStorageBlocks = 35;
    GpuCapability good = GpuCapabilityProbe::analyse(es31Strings(), completePresence(), goodLimits);
    CHECK(good.computeUsable());
    CHECK(good.vertexStageStorageBlocks);
    CHECK(!good.vertexAttributeDraw);
    CHECK(good.drawStrategy == GpuCapability::DrawStrategy::InstancedCollapse);

    // -1 means "not queried". That is an unknown input, not a refusal: the draw
    // program's own compile result stays the authority.
    GlesComputeLimits unqueried = generousLimits();
    CHECK(unqueried.maxVertexShaderStorageBlocks == -1);
    GpuCapability unknown =
        GpuCapabilityProbe::analyse(es31Strings(), completePresence(), unqueried);
    CHECK(unknown.computeUsable());
    CHECK(!unknown.vertexStageStorageBlocks);
    CHECK(!unknown.vertexAttributeDraw);
}

void testAttributeDrawBackend() {
    std::printf("testAttributeDrawBackend\n");
    g_currentTest = "attribute-draw-backend";
    g_mock = MockDriver();

    // The reference phone's shape: compute and SSBOs present, vertex-stage
    // blocks reported as zero.
    GlesComputeLimits limits = generousLimits();
    limits.maxVertexShaderStorageBlocks = 0;
    const GpuCapability capability =
        GpuCapabilityProbe::analyse(es31Strings(), completePresence(), limits);
    REQUIRE(capability.drawStrategy == GpuCapability::DrawStrategy::VertexAttributes);

    GlesComputeBackend backend;
    std::string error;
    REQUIRE(backend.initialize(makeMockApi(), capability, &error));
    CHECK(backend.usesVertexAttributeDraw());
    CHECK(g_mock.programs == 3);

    // Two z-layers, so the layout has two batches and the second one starts at
    // record 1. A vertex attribute pointer has no base-instance argument, so
    // each batch must re-point its attributes at its own first record.
    std::vector<SpriteDescriptor> descriptors{makeDescriptor(1, 11, 0, 0),
                                              makeDescriptor(2, 11, 1, 0)};
    RenderDescriptorDatabase db(16);
    for (const SpriteDescriptor& d : descriptors) REQUIRE(db.set(d));
    const BatchLayout layout = buildBatchLayout(db, 16);
    REQUIRE(layout.valid);
    REQUIRE(layout.batches.size() == 2);
    REQUIRE(backend.uploadStatic(descriptors, layout, &error));
    backend.setSheetTexture(11, 42);
    REQUIRE(backend.beginFrame(&error));
    REQUIRE(backend.submit(cameraAt(0.f, 0.f, 500.f), &error));
    REQUIRE(backend.draw(&error));

    // Four per-instance attributes with divisor 1, then a clean restore: the
    // same records, the same draw calls, no vertex-stage storage block read.
    CHECK(g_mock.attribEnables == 4);
    CHECK(g_mock.attribDivisors == 8);   // 4 set to 1, 4 reset to 0
    CHECK(g_mock.lastDivisor == 0);
    CHECK(g_mock.attribDisables == 4);
    CHECK(g_mock.attribPointers == 8);   // 4 attributes x 2 batches
    CHECK(g_mock.lastPointerOffset ==
          static_cast<unsigned long long>(layout.batches[1].first) *
              kVisibleFloats * sizeof(float));
    CHECK(g_mock.arrayBufferBinds == 2);   // bind the records, then restore
    CHECK(g_mock.draws == 2);
    CHECK(g_mock.lastDrawInstances == 1);
    CHECK(backend.stats().glErrors == 0);
    backend.endFrame();

    // With vertex-stage blocks the SSBO path is selected, and no attribute
    // state is touched at all. The two paths are chosen, never mixed.
    g_mock = MockDriver();
    GlesComputeLimits blockLimits = generousLimits();
    blockLimits.maxVertexShaderStorageBlocks = 35;
    const GpuCapability blockCapability =
        GpuCapabilityProbe::analyse(es31Strings(), completePresence(), blockLimits);
    REQUIRE(blockCapability.drawStrategy == GpuCapability::DrawStrategy::InstancedCollapse);
    GlesComputeBackend blockBackend;
    REQUIRE(blockBackend.initialize(makeMockApi(), blockCapability, &error));
    CHECK(!blockBackend.usesVertexAttributeDraw());
    CHECK(g_mock.attribEnables == 0);
}

CocosBatchHeader adapterHeader(uint32_t quads, uint32_t capacity, uint32_t texture) {
    CocosBatchHeader header;
    header.batchId = 7;
    header.batchGeneration = 1;
    header.category = BatchCategory::PlayLayerObjects;
    header.activeQuads = quads;
    header.atlasCapacity = capacity;
    header.material.textureName = texture;
    header.material.textureWidth = 64;
    header.material.textureHeight = 64;
    return header;
}

void testAdapterSteadyStateReuse() {
    std::printf("testAdapterSteadyStateReuse\n");
    g_currentTest = "adapter-reuse";

    CocosBatchAdapter adapter;
    CocosQuad* first = nullptr;
    CocosQuad* third = nullptr;
    uint64_t lastId = 0;

    for (int batch = 0; batch < 4; ++batch) {
        const CocosBatchHeader header = adapterHeader(1, 8, 99);
        REQUIRE(adapter.begin(header, nullptr));
        CocosQuad* writable = adapter.writableQuads();
        REQUIRE(writable != nullptr);
        writable->tl = CocosVertex{1.f, 2.f, 0.f, 255, 255, 255, 255, 0.f, 0.f};
        writable->bl = CocosVertex{1.f, 0.f, 0.f, 255, 255, 255, 255, 0.f, 1.f};
        writable->tr = CocosVertex{3.f, 2.f, 0.f, 255, 255, 255, 255, 1.f, 0.f};
        writable->br = CocosVertex{3.f, 0.f, 0.f, 255, 255, 255, 255, 1.f, 1.f};
        REQUIRE(adapter.commit(nullptr));

        const CocosBatchSnapshot& snapshot = adapter.snapshot();
        REQUIRE(snapshot.usable());
        // The published copy is correct even though nothing was copied.
        CHECK(near(snapshot.quads[0].tr.x, 3.f));
        CHECK(near(snapshot.quads[0].bl.y, 0.f));
        CHECK(snapshot.snapshotId > lastId);
        lastId = snapshot.snapshotId;
        CHECK(adapter.isCurrent(snapshot.snapshotId));

        if (batch == 0) first = writable;
        if (batch == 2) third = writable;
    }
    // Two buffers alternate, so from the third batch on the same storage is
    // reused. This is what proves the publish is a swap and not a copy.
    CHECK(first != nullptr);
    CHECK(third != nullptr);
    CHECK(first == third);
    CHECK(adapter.acceptedBatches() == 4);
    CHECK(adapter.rejectedBatches() == 0);
}

void testAdapterRejectionLimits() {
    std::printf("testAdapterRejectionLimits\n");
    g_currentTest = "adapter-limits";

    CocosBatchAdapter adapter(4);
    std::string reason;

    // Above the advertised atlas capacity: not representable.
    CocosBatchHeader overCapacity = adapterHeader(5, 4, 99);
    CHECK(!adapter.begin(overCapacity, &reason));
    CHECK(reason.find("ATLAS CAPACITY") != std::string::npos);
    CHECK(adapter.overflowBatches() == 1);

    // Above the adapter's own bound.
    CocosBatchHeader overAdapter = adapterHeader(5, 64, 99);
    CHECK(!adapter.begin(overAdapter, &reason));
    CHECK(reason.find("ADAPTER CAPACITY") != std::string::npos);
    CHECK(adapter.overflowBatches() == 2);

    // No capacity reported, no texture, and a foreign geometry space.
    CocosBatchHeader noCapacity = adapterHeader(0, 0, 99);
    CHECK(!adapter.begin(noCapacity, &reason));
    CHECK(reason.find("CAPACITY NOT REPORTED") != std::string::npos);

    CocosBatchHeader noTexture = adapterHeader(1, 8, 0);
    CHECK(!adapter.begin(noTexture, &reason));
    CHECK(reason.find("NO TEXTURE") != std::string::npos);

    CocosBatchHeader worldSpace = adapterHeader(1, 8, 99);
    worldSpace.space = GeometrySpace::World;
    CHECK(!adapter.begin(worldSpace, &reason));
    CHECK(reason.find("GEOMETRY SPACE") != std::string::npos);

    // A non-finite vertex rejects the WHOLE batch at commit time.
    CocosBatchHeader finite = adapterHeader(2, 8, 99);
    REQUIRE(adapter.begin(finite, nullptr));
    CocosQuad* quads = adapter.writableQuads();
    REQUIRE(quads != nullptr);
    for (int i = 0; i < 2; ++i) {
        quads[i].tl = CocosVertex{0.f, 0.f, 0.f, 255, 255, 255, 255, 0.f, 0.f};
        quads[i].bl = CocosVertex{0.f, 1.f, 0.f, 255, 255, 255, 255, 0.f, 1.f};
        quads[i].tr = CocosVertex{1.f, 0.f, 0.f, 255, 255, 255, 255, 1.f, 0.f};
        quads[i].br = CocosVertex{1.f, 1.f, 0.f, 255, 255, 255, 255, 1.f, 1.f};
    }
    quads[1].br.u = std::nanf("");
    CHECK(!adapter.commit(&reason));
    CHECK(reason.find("NON-FINITE") != std::string::npos);
    CHECK(!adapter.hasValidSnapshot());
    CHECK(adapter.invalidGeometryBatches() >= 1);

    // commit with no copy open is a refusal, not a crash.
    CHECK(!adapter.commit(&reason));
    CHECK(reason.find("NO COPY OPEN") != std::string::npos);
}

void testBlendCategoryRefinement() {
    std::printf("testBlendCategoryRefinement\n");
    g_currentTest = "blend-refinement";

    CHECK(refineCategoryByBlend(BatchCategory::PlayLayerObjects, BlendClass::Additive) ==
          BatchCategory::PlayLayerBlending);
    CHECK(refineCategoryByBlend(BatchCategory::PlayLayerObjects, BlendClass::Alpha) ==
          BatchCategory::PlayLayerObjects);
    CHECK(refineCategoryByBlend(BatchCategory::PlayLayerObjects, BlendClass::Premultiplied) ==
          BatchCategory::PlayLayerObjects);
    // An unknown blend is never reclassified, and no other category changes.
    CHECK(refineCategoryByBlend(BatchCategory::PlayLayerObjects, BlendClass::Unknown) ==
          BatchCategory::PlayLayerObjects);
    CHECK(refineCategoryByBlend(BatchCategory::HUD, BlendClass::Additive) == BatchCategory::HUD);
    CHECK(refineCategoryByBlend(BatchCategory::Unknown, BlendClass::Additive) ==
          BatchCategory::Unknown);
}

void testObserverOverflowCounters() {
    std::printf("testObserverOverflowCounters\n");
    g_currentTest = "observer-overflow";

    BatchObserver observer;
    observer.beginFrame();
    const uint32_t total = static_cast<uint32_t>(BatchObserver::capacity()) + 6;
    uint32_t accepted = 0;
    for (uint32_t i = 0; i < total; ++i) {
        CocosBatchHeader header = adapterHeader(1, 8, 99);
        header.category = BatchCategory::PlayLayerObjects;
        BatchObservationSample sample = makeBatchSample(header, true);
        if (observer.record(sample)) ++accepted;
    }
    observer.endFrame();

    CHECK(accepted == BatchObserver::capacity());
    CHECK(observer.report().recorded == BatchObserver::capacity());
    CHECK(observer.report().truncated);
    CHECK(observer.report().dropped == 6);
    CHECK(observer.droppedThisFrame() == 6);
    CHECK(observer.droppedRecords() == 6);
    CHECK(observer.truncatedFrames() == 1);
    const std::string line = frameBatchReportLine(observer.report());
    CHECK(line.find("(truncated)") != std::string::npos);
    CHECK(line.find("dropped=6") != std::string::npos);

    // A clean frame resets the per-frame counter but not the session total.
    observer.beginFrame();
    CocosBatchHeader header = adapterHeader(1, 8, 99);
    observer.record(makeBatchSample(header, true));
    observer.endFrame();
    CHECK(observer.report().dropped == 0);
    CHECK(observer.droppedThisFrame() == 0);
    CHECK(observer.droppedRecords() == 6);
}

void testOwnershipStaleGenerationRelease() {
    std::printf("testOwnershipStaleGenerationRelease\n");
    g_currentTest = "ownership-stale";

    BatchOwnershipTable table;
    // Fill every slot with a batch from an old generation.
    uint32_t claimed = 0;
    for (uint32_t i = 0; i < BatchOwnershipTable::kMaxTrackedBatches; ++i) {
        BatchRejectReason reason = BatchRejectReason::None;
        if (table.claim(1000 + i, 3, BatchOwner::CustomOwned, &reason)) ++claimed;
    }
    CHECK(claimed == BatchOwnershipTable::kMaxTrackedBatches);
    CHECK(table.customOwnedCount() == BatchOwnershipTable::kMaxTrackedBatches);

    BatchRejectReason reason = BatchRejectReason::None;
    CHECK(!table.claim(999999, 4, BatchOwner::ShadowOwned, &reason));
    CHECK(hasReason(reason, BatchRejectReason::ResourcesBusy));

    // A new session generation retires the whole old generation.
    const uint32_t released = table.releaseStale(4);
    CHECK(released == BatchOwnershipTable::kMaxTrackedBatches);
    CHECK(table.staleReleased() == BatchOwnershipTable::kMaxTrackedBatches);
    CHECK(table.customOwnedCount() == 0);
    CHECK(table.ownerOf(1000, 3) == BatchOwner::VanillaOwned);

    // The live generation can claim again, and a second claim is still refused.
    CHECK(table.claim(999999, 4, BatchOwner::ShadowOwned, &reason));
    CHECK(table.exclusivelyOwned(999999, 4));
    CHECK(!table.claim(999999, 4, BatchOwner::CustomOwned, &reason));
    CHECK(hasReason(reason, BatchRejectReason::AlreadyOwned));
    // releaseStale keeps the current generation.
    CHECK(table.releaseStale(4) == 0);
    CHECK(table.exclusivelyOwned(999999, 4));
}

void testContextLossAbandonsResources() {
    g_currentTest = "context-loss-abandons-resources";
    g_mock = MockDriver();
    RendererCoordinator coordinator;
    coordinator.beginSession(21);
    RendererConfig config;
    config.gpuRendererEnabled = true;
    coordinator.setConfig(config);
    coordinator.setCapability(computeCapability());
    GroupCombinationState group;
    group.opacity = 0.5f;
    CHECK(coordinator.onGroupCombinationChanged(1, group));
    ColorChannelState color;
    color.opacity = 0.75f;
    CHECK(coordinator.onColorChannelChanged(2, color));
    // Above the scheduler's workload threshold, so a healthy frame plans GPU.
    for (uint32_t i = 1; i <= 2000; ++i) {
        CHECK(coordinator.registerSprite(
                  makeDescriptor(i, 11, 0, static_cast<int16_t>(i))) != kInvalidHandle);
    }

    GlesComputeBackend backend;
    std::string error;
    REQUIRE(backend.initialize(makeMockApi(), computeCapability(), &error));
    coordinator.attachBackend(&backend);
    backend.setSheetTexture(11, 77);
    CHECK(coordinator.prepareScene(&error));
    CHECK(coordinator.planFrame(false).path == ExecutionPath::GpuCompute);
    coordinator.reportGpuFrame(true);
    CHECK(coordinator.ownership() == RenderOwnership::GpuOwned);

    const int buffersDeletedBefore = g_mock.buffersDeleted;
    const int fencesDeletedBefore = g_mock.fencesDeleted;
    coordinator.onContextLost();

    // Ownership and capability are invalid; the old backend is unusable; NO GL
    // delete was issued against the lost context.
    CHECK(coordinator.ownership() == RenderOwnership::InvalidGeneration);
    CHECK(!coordinator.capabilityProbed());
    CHECK(!backend.ready());
    CHECK(g_mock.buffersDeleted == buffersDeletedBefore);
    CHECK(g_mock.fencesDeleted == fencesDeletedBefore);
    CHECK(coordinator.dynamic().needsResync());
    CHECK(!backend.uploadStatic({}, BatchLayout(), &error));
    CHECK(coordinator.planFrame(false).path == ExecutionPath::Vanilla);

    // A fresh probe and fresh backend recover, and the new backend receives a
    // full dynamic resync instead of trusting stale delta state.
    coordinator.setCapability(computeCapability());
    GlesComputeBackend fresh;
    REQUIRE(fresh.initialize(makeMockApi(), computeCapability(), &error));
    coordinator.attachBackend(&fresh);
    fresh.setSheetTexture(11, 77);
    CHECK(coordinator.prepareScene(&error));
    CHECK(!coordinator.dynamic().needsResync());
    CHECK(fresh.spriteCount() == 2000);
    const RendererCoordinator::FramePlan plan = coordinator.planFrame(false);
    CHECK(plan.path == ExecutionPath::GpuCompute);
    coordinator.reportGpuFrame(true);
    CHECK(coordinator.ownership() == RenderOwnership::GpuOwned);
}

void testBackendSelectionCpuReference() {
    std::printf("testBackendSelectionCpuReference\n");
    g_currentTest = "backend-cpu-reference";

    BackendSelectionInput input;
    input.capabilityProbed = true;
    input.cpuConsent = true;
    input.cpuPipelineReady = true;
    // The reference renderer cannot submit a visible frame, so it must not be
    // advertised as one.
    input.cpuCanDrawVisible = false;
    BackendSelection selection = selectBackend(input);
    CHECK(selection.backend == RendererBackend::Vanilla);
    CHECK(selection.vanillaVisible);
    CHECK(std::string(selection.reason) == "CPU PIPELINE IS A REFERENCE ONLY");

    // With a shadow pass available the diagnostic keeps running, still vanilla.
    input.shadowReady = true;
    selection = selectBackend(input);
    CHECK(selection.backend == RendererBackend::ShadowOnly);
    CHECK(selection.vanillaVisible);
    CHECK(std::string(selection.reason) == "CPU PIPELINE IS A REFERENCE ONLY");

    // Only a CPU path that really draws may claim the visible frame.
    input.cpuCanDrawVisible = true;
    selection = selectBackend(input);
    CHECK(selection.backend == RendererBackend::CpuReference);
    CHECK(!selection.vanillaVisible);
    CHECK(std::string(selection.reason) == "CPU PIPELINE READY");
}

} // namespace

// v0.7.8.1: APEX_TEST_TRACE=1 prints each test name before it runs, so a hang
// or a crash names the test instead of leaving a bare banner.
#define RUN_TEST(fn)                                                        \
    do {                                                                    \
        if (std::getenv("APEX_TEST_TRACE") != nullptr) {                    \
            std::printf("[test] %s\n", #fn);                                \
            std::fflush(stdout);                                            \
        }                                                                   \
        fn();                                                               \
    } while (0)

int main() {
    std::printf("FLEET APEX v0.7.8 render core tests\n");

    RUN_TEST(testTransformMath);
    RUN_TEST(testRegistry);
    RUN_TEST(testDescriptorDatabase);
    RUN_TEST(testBatchLayout);
    RUN_TEST(testDynamicBridge);
    RUN_TEST(testReferenceOrderAndCulling);
    RUN_TEST(testReferenceTransformAndColour);
    RUN_TEST(testParity);
    RUN_TEST(testCapabilityProbe);
    RUN_TEST(testScheduler);
    RUN_TEST(testBackendLifecycle);
    RUN_TEST(testBackendScene);
    RUN_TEST(testOwnershipTable);
    RUN_TEST(testCoordinatorSession);
    RUN_TEST(testCoordinatorGpuGate);
    RUN_TEST(testGlDiagnosticsPass);
    RUN_TEST(testGlDiagnosticsFailures);
    RUN_TEST(testGlDiagnosticsContextRules);
    RUN_TEST(testGlDiagnosticRunnerAndCache);
    RUN_TEST(testGlDiagnosticContextTimeout);
    RUN_TEST(testGlDiagnosticExport);
    RUN_TEST(testGlDiagnosticOwnershipUntouched);
    RUN_TEST(testGlDiagnosticCacheUnit);

    // v0.7.10: the EGL context-query boundary the Android adapter calls.
    RUN_TEST(testAndroidContextQueryBoundary);
    RUN_TEST(testAndroidContextQueryRunner);
    RUN_TEST(testStatusStrings);
    RUN_TEST(testCocosAdapterCapture);
    RUN_TEST(testCocosAdapterRejections);
    RUN_TEST(testCocosAdapterTransformOnce);
    RUN_TEST(testCocosAdapterTextureLifetime);
    RUN_TEST(testBlendClassification);
    RUN_TEST(testBatchClassification);
    RUN_TEST(testBatchObserver);
    RUN_TEST(testBatchOwnershipDecision);
    RUN_TEST(testBatchOwnershipTable);
    RUN_TEST(testBackendSelection);
    RUN_TEST(testRendererBenchmark);
    RUN_TEST(testShadowRendererGates);

    // v0.7.8.1 audit fixes
    RUN_TEST(testGlTokenValues);
    RUN_TEST(testVertexStageStorageBlockGate);
    RUN_TEST(testAttributeDrawBackend);
    RUN_TEST(testAdapterSteadyStateReuse);
    RUN_TEST(testAdapterRejectionLimits);
    RUN_TEST(testBlendCategoryRefinement);
    RUN_TEST(testObserverOverflowCounters);
    RUN_TEST(testOwnershipStaleGenerationRelease);
    RUN_TEST(testContextLossAbandonsResources);
    RUN_TEST(testBackendSelectionCpuReference);

    std::printf("\n%d checks, %d failures\n", g_checks, g_failures);
    return g_failures == 0 ? 0 : 1;
}
