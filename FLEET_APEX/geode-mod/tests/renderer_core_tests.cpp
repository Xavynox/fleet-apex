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
#include "Engine/Renderer/ComputeScheduler.h"
#include "Engine/Renderer/CpuReferenceRenderer.h"
#include "Engine/Renderer/DynamicStateBridge.h"
#include "Engine/Renderer/GlesApi.h"
#include "Engine/Renderer/GlesComputeBackend.h"
#include "Engine/Renderer/GpuCapabilityProbe.h"
#include "Engine/Renderer/RenderDescriptorDatabase.h"
#include "Engine/Renderer/RenderParity.h"
#include "Engine/Renderer/RendererCoordinator.h"
#include "Engine/Renderer/RenderTypes.h"
#include "Engine/Renderer/SceneObjectRegistry.h"

#include <cmath>
#include <cstdio>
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
void mockBindBuffer(GlEnum, GlUint) {}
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
void mockEnableVertexAttribArray(GlUint) {}
void mockVertexAttribPointer(GlUint, GlInt, GlEnum, GlBoolean, GlSizei, const void*) {}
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
    api.VertexAttribPointer = mockVertexAttribPointer;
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

} // namespace

int main() {
    std::printf("FLEET APEX v0.7.8 render core tests\n");

    testTransformMath();
    testRegistry();
    testDescriptorDatabase();
    testBatchLayout();
    testDynamicBridge();
    testReferenceOrderAndCulling();
    testReferenceTransformAndColour();
    testParity();
    testCapabilityProbe();
    testScheduler();
    testBackendLifecycle();
    testBackendScene();
    testOwnershipTable();
    testCoordinatorSession();
    testCoordinatorGpuGate();
    testStatusStrings();

    std::printf("\n%d checks, %d failures\n", g_checks, g_failures);
    return g_failures == 0 ? 0 : 1;
}
