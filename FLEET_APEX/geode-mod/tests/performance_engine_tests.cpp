/**
 * FLEET APEX v0.5 - Performance engine tests
 *
 * Exercises the REAL production implementations of:
 *
 *   RenderFilter        sprite fast-path and batch clip predicates, budget
 *   ParticleBudget      conservative allocation cap
 *   GpuTimerRing        asynchronous query ring, disjoint rejection
 *   Benchmark           percentile statistics and comparison rules
 *   MemoryProbe         resident-set seam
 *   OptimizationLayer   capability table, apply/rollback, decisions
 *
 * Build and run (from FLEET_APEX/geode-mod):
 *
 *   g++ -std=c++17 -Wall -Wextra -Werror -Iinclude -Iinclude/Engine \
 *       src/Engine/RenderFilter.cpp src/Engine/ParticleBudget.cpp \
 *       src/Engine/GpuTimer.cpp src/Engine/Benchmark.cpp \
 *       src/Engine/MemoryProbe.cpp src/Engine/OptimizationLayer.cpp \
 *       tests/performance_engine_tests.cpp -o perf_tests && ./perf_tests
 */

#include "Benchmark.h"
#include "GpuTimer.h"
#include "MemoryProbe.h"
#include "OptimizationLayer.h"
#include "ParticleBudget.h"
#include "ProcessMemorySource.h"
#include "RenderFilter.h"

#include <cmath>
#include <cstdio>
#include <limits>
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
    } while (0)

using namespace fleetapex;

const double kNaN = std::numeric_limits<double>::quiet_NaN();
const float kInf = std::numeric_limits<float>::infinity();

// ---------------------------------------------------------------------------
// 1 - Sprite fast-path fails open
// ---------------------------------------------------------------------------
void test_spriteFastPath() {
    g_currentTest = "sprite fast-path";

    SpriteDrawState visible;
    visible.width = 32.f;
    visible.height = 32.f;
    CHECK(!spriteDrawCanSkip(visible));

    SpriteDrawState empty = visible;
    empty.width = 0.f;
    CHECK(spriteDrawCanSkip(empty));       // empty drawable

    SpriteDrawState collapsed = visible;
    collapsed.scaleX = 0.f;
    CHECK(spriteDrawCanSkip(collapsed));   // no area

    SpriteDrawState transparent = visible;
    transparent.opacity = 0.f;
    CHECK(spriteDrawCanSkip(transparent));

    // A mirrored sprite is still drawn: negative scale is never a skip.
    SpriteDrawState mirrored = visible;
    mirrored.scaleX = -1.f;
    CHECK(!spriteDrawCanSkip(mirrored));

    // Fail open on non-finite state.
    SpriteDrawState nonFinite = visible;
    nonFinite.width = std::numeric_limits<float>::quiet_NaN();
    CHECK(!spriteDrawCanSkip(nonFinite));
    nonFinite = visible;
    nonFinite.opacity = kInf;
    CHECK(!spriteDrawCanSkip(nonFinite));
    nonFinite = visible;
    nonFinite.scaleY = std::numeric_limits<float>::quiet_NaN();
    CHECK(!spriteDrawCanSkip(nonFinite));
}

// ---------------------------------------------------------------------------
// 2 - Batch filter geometry
// ---------------------------------------------------------------------------
void test_batchFilter() {
    g_currentTest = "batch filter";

    Viewport viewport;
    viewport.minX = 0.f;
    viewport.minY = 0.f;
    viewport.maxX = 1000.f;
    viewport.maxY = 500.f;
    viewport.valid = true;

    Bounds2D inside;
    inside.minX = 100.f;
    inside.minY = 100.f;
    inside.maxX = 200.f;
    inside.maxY = 200.f;
    inside.valid = true;
    CHECK(!batchQuadCanSkip(inside, viewport, 0.f));

    Bounds2D outside = inside;
    outside.minX = 2000.f;
    outside.maxX = 2100.f;
    CHECK(batchQuadCanSkip(outside, viewport, 0.f));

    // Just outside by less than the clip margin: keep it, conservative.
    Bounds2D nearEdge = inside;
    nearEdge.minX = 1010.f;
    nearEdge.maxX = 1050.f;
    CHECK(!batchQuadCanSkip(nearEdge, viewport, kDefaultClipMargin));
    CHECK(batchQuadCanSkip(nearEdge, viewport, 0.f));

    // Zero-area quad contributes nothing.
    Bounds2D zeroArea = inside;
    zeroArea.maxX = zeroArea.minX;
    CHECK(batchQuadCanSkip(zeroArea, viewport, 0.f));

    // Fail open on invalid input.
    Bounds2D invalid = inside;
    invalid.valid = false;
    CHECK(!batchQuadCanSkip(invalid, viewport, 0.f));
    CHECK(!batchQuadCanSkip(inside, viewport, -1.f));
    CHECK(!batchQuadCanSkip(inside, viewport, kInf));

    Bounds2D nonFinite = inside;
    nonFinite.maxY = std::numeric_limits<float>::quiet_NaN();
    CHECK(!batchQuadCanSkip(nonFinite, viewport, 0.f));

    Viewport inverted = viewport;
    inverted.maxX = inverted.minX;
    CHECK(!batchQuadCanSkip(outside, inverted, 0.f));
    Viewport unset = viewport;
    unset.valid = false;
    CHECK(!batchQuadCanSkip(outside, unset, 0.f));

    // Bounds where max < min are not understood.
    Bounds2D flipped = inside;
    flipped.maxX = flipped.minX - 10.f;
    CHECK(!batchQuadCanSkip(flipped, viewport, 0.f));
}

// ---------------------------------------------------------------------------
// 3 - RenderFilterBudget caps per-frame work
// ---------------------------------------------------------------------------
void test_renderBudget() {
    g_currentTest = "render budget";

    RenderFilterBudget budget(3);
    budget.beginFrame();
    CHECK(budget.tryAcquire());
    CHECK(budget.tryAcquire());
    CHECK(budget.tryAcquire());
    // Three items were processed: the budget is now spent for this frame.
    CHECK(budget.exhausted());
    CHECK(!budget.tryAcquire());
    CHECK(budget.examined() == 3);

    budget.recordSkipped();
    CHECK(budget.skipped() == 1);

    budget.beginFrame();
    CHECK(!budget.exhausted());
    CHECK(budget.tryAcquire());

    // A zero cap keeps the default instead of removing the limit.
    budget.setMaxPerFrame(0);
    CHECK(budget.maxPerFrame() == RenderFilterBudget::kDefaultMaxPerFrame);

    RenderFilterStats stats;
    CHECK(stats.spriteSkipRatio() == 0.0);
    stats.spritesExamined = 4;
    stats.spritesSkipped = 1;
    CHECK(stats.spriteSkipRatio() == 0.25);
}

// ---------------------------------------------------------------------------
// 4 - Particle budget is conservative and reversible
// ---------------------------------------------------------------------------
void test_particleBudget() {
    g_currentTest = "particle budget";

    ParticleBudgetConfig config;   // disabled by default
    CHECK(!config.enabled);
    CHECK(!particleBudgetActive(config));
    CHECK(applyParticleBudget(5000, config) == 5000);

    config.enabled = true;
    config.maxParticles = 1000;
    CHECK(particleBudgetActive(config));
    CHECK(applyParticleBudget(5000, config) == 1000);
    CHECK(applyParticleBudget(1000, config) == 1000);  // equal to the cap
    CHECK(applyParticleBudget(200, config) == 200);    // never raises
    CHECK(particleBudgetReducesDensity(5000, config));
    CHECK(!particleBudgetReducesDensity(200, config));

    // A zero cap fails open: it must not delete the effect.
    config.maxParticles = 0;
    CHECK(!particleBudgetActive(config));
    CHECK(applyParticleBudget(5000, config) == 5000);
    CHECK(applyParticleBudget(0, config) == 0);

    // Invalid, zero and wildly out-of-range caps are rejected safely rather
    // than applied. A valid cap is unchanged.
    CHECK(sanitiseParticleBudgetCap(0) == kDefaultParticleBudget);
    CHECK(sanitiseParticleBudgetCap(1) == kDefaultParticleBudget);
    CHECK(sanitiseParticleBudgetCap(kMinParticleBudgetCap - 1) ==
          kDefaultParticleBudget);
    CHECK(sanitiseParticleBudgetCap(kMinParticleBudgetCap) == kMinParticleBudgetCap);
    CHECK(sanitiseParticleBudgetCap(kMaxParticleBudgetCap) == kMaxParticleBudgetCap);
    CHECK(sanitiseParticleBudgetCap(kMaxParticleBudgetCap + 1) ==
          kDefaultParticleBudget);
    CHECK(sanitiseParticleBudgetCap(static_cast<size_t>(1) << 40) ==
          kDefaultParticleBudget);

    // The cap cycle stays inside the bounded selectable set.
    for (size_t i = 0; i < kParticleBudgetOptionCount; ++i) {
        const size_t next = nextParticleBudgetCap(kParticleBudgetOptions[i]);
        CHECK(next >= kMinParticleBudgetCap && next <= kMaxParticleBudgetCap);
        CHECK(next == kParticleBudgetOptions[(i + 1) % kParticleBudgetOptionCount]);
    }
    CHECK(nextParticleBudgetCap(0) == kDefaultParticleBudget);

    // An out-of-range NONZERO cap is a misconfiguration too. The documented
    // contract fails open: the request is returned unchanged. Clamping it to an
    // unrelated default would silently change the visible density.
    config.maxParticles = 1;
    CHECK(!particleBudgetActive(config));
    CHECK(applyParticleBudget(5000, config) == 5000);
    CHECK(!particleBudgetReducesDensity(5000, config));

    config.maxParticles = kMaxParticleBudgetCap + 1;
    CHECK(!particleBudgetActive(config));
    CHECK(applyParticleBudget(5000, config) == 5000);
    CHECK(applyParticleBudget(200, config) == 200);
}

// ---------------------------------------------------------------------------
// 4b - Particle budget consent, executor contract and session cleanup
// ---------------------------------------------------------------------------
class FakeParticleExecutor final : public OptimizationExecutor {
public:
    bool availableNow = true;
    bool applySucceeds = true;
    bool rollbackSucceeds = true;
    bool activeAfterApply = true;
    bool activeNow = false;
    bool applied = false;
    int rollbacks = 0;

    bool available(OptimizationFeature feature) const override {
        return feature == OptimizationFeature::CpuParticleBudget && availableNow;
    }
    bool apply(OptimizationFeature feature) override {
        if (feature != OptimizationFeature::CpuParticleBudget) return false;
        if (!availableNow || !applySucceeds) return false;
        applied = true;
        activeNow = activeAfterApply;
        return true;
    }
    bool rollback(OptimizationFeature feature) override {
        if (feature != OptimizationFeature::CpuParticleBudget) return false;
        ++rollbacks;
        if (!rollbackSucceeds) return false;
        applied = false;
        activeNow = false;
        return true;
    }
    bool active(OptimizationFeature feature) const override {
        return feature == OptimizationFeature::CpuParticleBudget && activeNow;
    }
};

void test_particleBudgetConsent() {
    g_currentTest = "particle budget consent";

    OptimizationLayer layer;
    OptimizationLayer::Policy policy;
    policy.cpuParticleBudget = true;
    layer.setPolicy(policy);

    // No executor: nothing can be switched on, so nothing is recorded.
    CHECK(!layer.apply(OptimizationFeature::CpuParticleBudget, "test"));
    CHECK(!layer.isApplied(OptimizationFeature::CpuParticleBudget));

    FakeParticleExecutor exec;
    layer.setExecutor(&exec);

    // Unsupported platform: available() false, apply() does nothing.
    exec.availableNow = false;
    CHECK(!layer.apply(OptimizationFeature::CpuParticleBudget, "test"));
    CHECK(!layer.isApplied(OptimizationFeature::CpuParticleBudget));

    // Supported and consented: the executor confirms the runtime change
    // before the layer records it as applied.
    exec.availableNow = true;
    CHECK(layer.apply(OptimizationFeature::CpuParticleBudget, "explicit consent"));
    CHECK(exec.activeNow);
    CHECK(layer.isApplied(OptimizationFeature::CpuParticleBudget));

    // A failed executor apply records nothing, even with consent.
    layer.beginSession();
    CHECK(!layer.isApplied(OptimizationFeature::CpuParticleBudget));
    exec.applied = false;
    exec.activeNow = false;
    exec.applySucceeds = false;
    CHECK(!layer.apply(OptimizationFeature::CpuParticleBudget, "test"));
    CHECK(!layer.isApplied(OptimizationFeature::CpuParticleBudget));
    CHECK(!exec.activeNow);

    // Applied but not confirmed active: the layer must not record success.
    exec.applySucceeds = true;
    exec.activeAfterApply = false;
    CHECK(!layer.apply(OptimizationFeature::CpuParticleBudget, "test"));
    CHECK(!layer.isApplied(OptimizationFeature::CpuParticleBudget));
    CHECK(exec.rollbacks > 0);

    // A failed rollback cannot falsely clear the applied record.
    exec.activeAfterApply = true;
    exec.activeNow = false;
    CHECK(layer.apply(OptimizationFeature::CpuParticleBudget, "test"));
    CHECK(layer.isApplied(OptimizationFeature::CpuParticleBudget));
    exec.rollbackSucceeds = false;
    CHECK(!layer.rollback(OptimizationFeature::CpuParticleBudget));
    CHECK(layer.isApplied(OptimizationFeature::CpuParticleBudget));

    // A successful rollback clears it.
    exec.rollbackSucceeds = true;
    CHECK(layer.rollback(OptimizationFeature::CpuParticleBudget));
    CHECK(!layer.isApplied(OptimizationFeature::CpuParticleBudget));
    CHECK(!exec.activeNow);

    // Session exit rolls an applied change back instead of leaking it.
    CHECK(layer.apply(OptimizationFeature::CpuParticleBudget, "test"));
    CHECK(layer.isApplied(OptimizationFeature::CpuParticleBudget));
    layer.endSession();
    CHECK(!layer.isApplied(OptimizationFeature::CpuParticleBudget));
    CHECK(!exec.activeNow);
}

// A failed restoration during a session reset must not silently drop the
// applied record: beginSession() and endSession() must agree that the feature
// is still applied, and a successful restore must clear it exactly once.
void test_beginSessionRollbackConsistency() {
    g_currentTest = "beginSession rollback consistency";

    OptimizationLayer layer;
    OptimizationLayer::Policy policy;
    policy.cpuParticleBudget = true;
    layer.setPolicy(policy);

    FakeParticleExecutor exec;
    layer.setExecutor(&exec);

    // 1-2. A successful apply, then a restoration operation that fails.
    CHECK(layer.apply(OptimizationFeature::CpuParticleBudget, "test"));
    CHECK(layer.isApplied(OptimizationFeature::CpuParticleBudget));
    const uint32_t recordId = layer.recordIdFor(OptimizationFeature::CpuParticleBudget);
    CHECK(recordId != 0);
    const size_t afterApplyHistory = layer.history().size();
    exec.rollbackSucceeds = false;

    // 3-5. beginSession() attempts the rollback. The applied record must
    // survive, the feature must not be reported as restored, and no rollback
    // may be counted.
    layer.beginSession();
    CHECK(exec.rollbacks == 1);
    CHECK(layer.isApplied(OptimizationFeature::CpuParticleBudget));
    CHECK(layer.appliedCount() == 1);
    CHECK(layer.recordIdFor(OptimizationFeature::CpuParticleBudget) == recordId);
    CHECK(exec.activeNow);
    CHECK(layer.rollbacksPerformed() == 0);
    CHECK(layer.history().size() == afterApplyHistory);
    const ActionRecord* last = layer.lastRecord();
    CHECK(last != nullptr);
    if (last != nullptr) {
        CHECK(last->applied);
    }

    // 6. A successful restoration clears the applied record.
    exec.rollbackSucceeds = true;
    layer.beginSession();
    CHECK(!layer.isApplied(OptimizationFeature::CpuParticleBudget));
    CHECK(layer.appliedCount() == 0);
    CHECK(layer.recordIdFor(OptimizationFeature::CpuParticleBudget) == 0);
    CHECK(!exec.activeNow);

    // 7. Repeated session transitions with nothing applied neither duplicate
    // nor corrupt a record.
    const size_t history = layer.history().size();
    const uint32_t session = layer.sessionId();
    layer.beginSession();
    layer.beginSession();
    CHECK(layer.history().size() == history);
    CHECK(layer.sessionId() == session + 2);

    // endSession() has the same semantics as beginSession(): a failed restore
    // keeps the record, a successful one removes it.
    CHECK(layer.apply(OptimizationFeature::CpuParticleBudget, "test"));
    exec.rollbackSucceeds = false;
    layer.endSession();
    CHECK(layer.isApplied(OptimizationFeature::CpuParticleBudget));
    CHECK(layer.appliedCount() == 1);
    CHECK(exec.activeNow);
    exec.rollbackSucceeds = true;
    layer.endSession();
    CHECK(!layer.isApplied(OptimizationFeature::CpuParticleBudget));
    CHECK(layer.appliedCount() == 0);
}

// ---------------------------------------------------------------------------
// 5 - GPU timer ring never blocks and rejects bad results
// ---------------------------------------------------------------------------
class FakeBackend final : public GpuQueryBackend {
public:
    bool supported = true;
    bool beginOk = true;
    bool endOk = true;
    Poll next = Poll::Pending;
    double sample = 4.5;

    bool supportsTimerQueries() const override { return supported; }
    bool beginQuery() override { return beginOk; }
    bool endQuery() override { return endOk; }
    Poll poll(double& outMs) override {
        outMs = sample;
        return next;
    }
};

void test_gpuTimer() {
    g_currentTest = "gpu timer";

    GpuTimerRing ring;
    double ms = 0.0;
    CHECK(!ring.available());
    ring.beginFrame();
    ring.endFrame();
    CHECK(ring.poll(ms) == GpuTimerRing::Status::Unavailable);

    FakeBackend backend;
    ring.setBackend(&backend);
    CHECK(ring.available());

    // A pending query commits nothing and is never waited on.
    ring.beginFrame();
    ring.endFrame();
    CHECK(ring.poll(ms) == GpuTimerRing::Status::Pending);

    backend.next = GpuQueryBackend::Poll::Sample;
    CHECK(ring.poll(ms) == GpuTimerRing::Status::Sample);
    CHECK(ms == 4.5);
    CHECK(ring.samples() == 1);

    // A disjoint result is rejected, never folded into a sample.
    backend.next = GpuQueryBackend::Poll::Disjoint;
    ring.beginFrame();
    ring.endFrame();
    CHECK(ring.poll(ms) == GpuTimerRing::Status::Disjoint);
    CHECK(ring.disjoints() == 1);
    CHECK(ring.samples() == 1);

    // An invalid (out-of-range) sample is rejected too.
    backend.next = GpuQueryBackend::Poll::Sample;
    backend.sample = -2.0;
    ring.beginFrame();
    ring.endFrame();
    CHECK(ring.poll(ms) == GpuTimerRing::Status::Disjoint);
    CHECK(ring.samples() == 1);

    // An unsupported backend reports unavailable and issues nothing.
    backend.supported = false;
    CHECK(!ring.available());
    ring.beginFrame();
    ring.endFrame();
    CHECK(ring.poll(ms) == GpuTimerRing::Status::Unavailable);
    ring.reset();
    CHECK(ring.samples() == 0);
}

// ---------------------------------------------------------------------------
// 6 - Benchmark statistics and comparison rules
// ---------------------------------------------------------------------------
void test_benchmark() {
    g_currentTest = "benchmark";

    Benchmark bench;
    CHECK(!bench.isRecording());
    bench.addFrame(16.0);          // ignored while not recording
    CHECK(bench.sampleCount() == 0);

    bench.begin("test device 60Hz", 16.67);
    CHECK(bench.isRecording());
    for (int i = 0; i < 120; ++i) bench.addFrame(16.0 + (i % 5) * 0.1);
    bench.addFrame(kNaN);          // rejected
    bench.addFrame(99999.0);       // rejected
    CHECK(bench.sampleCount() == 120);

    const auto summary = bench.summary();
    CHECK(summary.hasData);
    CHECK(summary.samples == 120);
    CHECK(summary.medianMs > 15.0 && summary.medianMs < 18.0);
    CHECK(summary.p99Ms >= summary.medianMs);
    CHECK(summary.worstMs >= summary.p99Ms);
    CHECK(summary.hasOnePercentLow);

    bench.stop();
    CHECK(!bench.isRecording());

    // A comparison needs enough samples in both runs.
    Benchmark shortRun;
    shortRun.begin("short", 16.67);
    for (int i = 0; i < 5; ++i) shortRun.addFrame(20.0);
    shortRun.stop();
    auto comparison = Benchmark::compare(bench, shortRun);
    CHECK(!comparison.comparable);
    CHECK(!comparison.frameTimeImproved);
    CHECK(!comparison.note.empty());

    // Two comparable runs: a real improvement moves average and P99.
    Benchmark after;
    after.begin("test device 60Hz", 16.67);
    for (int i = 0; i < 120; ++i) after.addFrame(14.0);
    after.stop();
    comparison = Benchmark::compare(bench, after);
    CHECK(comparison.comparable);
    CHECK(comparison.frameTimeImproved);
    CHECK(comparison.averageFrameTimeDeltaMs < 0.0);

    // Different targets are never compared.
    Benchmark otherTarget;
    otherTarget.begin("test device 60Hz", 33.3);
    for (int i = 0; i < 60; ++i) otherTarget.addFrame(14.0);
    otherTarget.stop();
    CHECK(!Benchmark::compare(bench, otherTarget).comparable);
}

// ---------------------------------------------------------------------------
// 7 - Memory probe honours the source
// ---------------------------------------------------------------------------
class FakeMemorySource final : public MemorySource {
public:
    bool isSupported = true;
    uint64_t bytes = 512ull * 1024ull * 1024ull;

    bool supported() const override { return isSupported; }
    bool readResidentBytes(uint64_t& outBytes) override {
        outBytes = bytes;
        return true;
    }
};

void test_memoryProbe() {
    g_currentTest = "memory probe";

    MemoryProbe probe;
    uint64_t mb = 0;
    CHECK(!probe.available());
    CHECK(!probe.poll(mb));

    FakeMemorySource source;
    probe.setSource(&source);
    CHECK(probe.available());
    CHECK(probe.poll(mb));
    CHECK(mb == 512);

    source.isSupported = false;
    CHECK(!probe.available());
    CHECK(!probe.poll(mb));

    // A zero reading is not a measurement of an empty process.
    source.isSupported = true;
    source.bytes = 0;
    CHECK(!probe.poll(mb));
}

// ---------------------------------------------------------------------------
// 8 - Capability table and apply/rollback
// ---------------------------------------------------------------------------
void test_processMemorySource() {
    g_currentTest = "process memory source";

    // /proc/self/statm: total pages first, resident pages second.
    uint64_t pages = 0;
    CHECK(parseStatmResidentPages("12345 678 100 1 0 200 0\n", pages));
    CHECK(pages == 678);
    CHECK(parseStatmResidentPages("7 9", pages));
    CHECK(pages == 9);
    CHECK(parseStatmResidentPages("7   911", pages));
    CHECK(pages == 911);

    // No measurement is ever invented from missing or unusable text.
    CHECK(!parseStatmResidentPages(nullptr, pages));
    CHECK(!parseStatmResidentPages("", pages));
    CHECK(!parseStatmResidentPages("12345", pages));
    CHECK(!parseStatmResidentPages("12345 ", pages));
    CHECK(!parseStatmResidentPages("12345 abc", pages));
    CHECK(!parseStatmResidentPages("12345 -3", pages));
    // Overflowing a 64-bit counter is refused, not wrapped.
    CHECK(!parseStatmResidentPages(
        "1 99999999999999999999999999 0 0 0 0 0", pages));

    uint64_t bytes = 0;
    CHECK(residentBytesFromPages(678, 4096, bytes));
    CHECK(bytes == 678ull * 4096ull);
    CHECK(!residentBytesFromPages(0, 4096, bytes));
    CHECK(!residentBytesFromPages(678, 0, bytes));
    CHECK(!residentBytesFromPages(UINT64_MAX, 4096, bytes));

    // The platform source is real: on a supported target it reads a positive
    // value, and a target without an API reports unsupported rather than 0 MB.
    ProcessMemorySource source;
    uint64_t resident = 0;
    if (source.supported()) {
        CHECK(source.readResidentBytes(resident));
        CHECK(resident > 0);
    } else {
        CHECK(!source.readResidentBytes(resident));
    }

    MemoryProbe probe;
    probe.setSource(&source);
    uint64_t mb = 0;
    if (probe.available()) {
        CHECK(probe.poll(mb));
        CHECK(mb >= 1);
        CHECK(probe.samples() == 1);
    }
}

/// The real executor seam, faked so the layer's rules are testable without a
/// graphics context. Every capability is available and implemented by default.
struct FakeExecutor : OptimizationExecutor {
    bool availableFlags[static_cast<size_t>(OptimizationFeature::Count)] = {};
    bool activeFlags[static_cast<size_t>(OptimizationFeature::Count)] = {};
    bool refuseApply = false;
    int applyCalls = 0;
    int rollbackCalls = 0;

    FakeExecutor() {
        for (size_t i = 0; i < static_cast<size_t>(OptimizationFeature::Count); ++i) {
            availableFlags[i] = true;
        }
    }

    size_t index(OptimizationFeature feature) const {
        return static_cast<size_t>(feature);
    }

    bool available(OptimizationFeature feature) const override {
        return availableFlags[index(feature)];
    }
    bool apply(OptimizationFeature feature) override {
        ++applyCalls;
        if (refuseApply) return false;
        activeFlags[index(feature)] = true;
        return true;
    }
    bool rollback(OptimizationFeature feature) override {
        ++rollbackCalls;
        activeFlags[index(feature)] = false;
        return true;
    }
    bool active(OptimizationFeature feature) const override {
        return activeFlags[index(feature)];
    }
};

void test_optimizationLayer() {
    g_currentTest = "optimization layer";

    OptimizationLayer layer;
    CHECK(layer.spec(OptimizationFeature::CpuSpriteFastPath).implemented);
    CHECK(layer.spec(OptimizationFeature::GpuBatchFilter).implemented);
    CHECK(!layer.spec(OptimizationFeature::GpuCompute).implemented);

    // Nothing applied on a fresh layer.
    CHECK(!layer.anyApplied());
    CHECK(layer.history().empty());

    // Automation is off by default, and so is the experimental sprite
    // fast-path: a fresh layer permits neither without an explicit setting.
    CHECK(!layer.policy().automationEnabled);
    CHECK(!layer.policy().cpuSpriteFastPath);
    CHECK(!layer.canApply(OptimizationFeature::CpuSpriteFastPath));
    CHECK(!layer.canApply(OptimizationFeature::GpuCompute));
    CHECK(!layer.canApply(OptimizationFeature::GpuBatchFilter));  // needs verification

    // No executor: the layer must never record a bookkeeping-only action.
    CHECK(!layer.apply(OptimizationFeature::CpuSpriteFastPath, "no executor"));
    CHECK(!layer.anyApplied());
    CHECK(layer.history().empty());

    // The apply/record contract below runs with the player's explicit setting:
    // that is the only way the experimental fast-path may be switched on. The
    // default was already asserted to refuse it above.
    OptimizationLayer::Policy manual = layer.policy();
    manual.cpuSpriteFastPath = true;
    layer.setPolicy(manual);

    FakeExecutor executor;
    layer.setExecutor(&executor);

    // An executor that does not confirm the change is undone and unrecorded.
    executor.refuseApply = true;
    CHECK(!layer.apply(OptimizationFeature::CpuSpriteFastPath, "unconfirmed"));
    CHECK(!layer.anyApplied());
    CHECK(!executor.active(OptimizationFeature::CpuSpriteFastPath));
    executor.refuseApply = false;

    // An unavailable capability is refused even with a permission.
    executor.availableFlags[static_cast<size_t>(OptimizationFeature::GpuTimer)] = false;
    CHECK(!layer.apply(OptimizationFeature::GpuTimer, "unavailable"));
    CHECK(!layer.isApplied(OptimizationFeature::GpuTimer));
    executor.availableFlags[static_cast<size_t>(OptimizationFeature::GpuTimer)] = true;

    // Apply + record, with the real runtime change confirmed.
    CHECK(layer.apply(OptimizationFeature::CpuSpriteFastPath,
                      "frame time above target", 20.0, true));
    CHECK(executor.active(OptimizationFeature::CpuSpriteFastPath));
    CHECK(layer.isApplied(OptimizationFeature::CpuSpriteFastPath));
    CHECK(layer.appliedCount() == 1);
    CHECK(layer.recordIdFor(OptimizationFeature::CpuSpriteFastPath) != 0);
    CHECK(layer.history().size() == 1);
    CHECK(layer.history().back().hasBefore);
    CHECK(layer.history().back().beforeValue == 20.0);

    // A second apply of the same feature is refused, not double-counted.
    CHECK(!layer.apply(OptimizationFeature::CpuSpriteFastPath, "again"));
    CHECK(layer.appliedCount() == 1);

    // Rollback records the after value, restores the runtime and clears state.
    CHECK(layer.rollback(OptimizationFeature::CpuSpriteFastPath, 16.1, true));
    CHECK(!executor.active(OptimizationFeature::CpuSpriteFastPath));
    CHECK(executor.rollbackCalls > 0);
    CHECK(!layer.isApplied(OptimizationFeature::CpuSpriteFastPath));
    CHECK(layer.anyApplied() == false);
    CHECK(layer.rollbacksPerformed() == 1);
    CHECK(layer.history().back().hasAfter);
    CHECK(layer.history().back().afterValue == 16.1);

    // Rolling back something not applied is a no-op.
    CHECK(!layer.rollback(OptimizationFeature::CpuSpriteFastPath));
    CHECK(layer.rollbacksPerformed() == 1);

    // Session cleanup rolls back everything applied.
    CHECK(layer.apply(OptimizationFeature::DiagnosticsWorkload, "test"));
    CHECK(layer.anyApplied());
    layer.endSession();
    CHECK(!layer.anyApplied());
    // Per-session counters restart with the next session, not at session end.
    layer.beginSession();
    CHECK(layer.actionsApplied() == 0);
}

// ---------------------------------------------------------------------------
// 9 - Automatic decisions need sustained measurable evidence
// ---------------------------------------------------------------------------
Evidence evidenceFor(double averageMs, size_t samples, bool sufficient = true) {
    Evidence e;
    e.hasFrameData = true;
    e.sampleCount = samples;
    e.sufficient = sufficient;
    e.averageFrameTimeMs = averageMs;
    e.targetFrameTimeMs = 16.67;
    // A measured CPU bottleneck: an over-target frame alone is not evidence.
    e.hasBottleneckEvidence = true;
    e.bottleneckConfident = true;
    e.bottleneck = BottleneckEvidence::CpuBound;
    return e;
}

void test_decisions() {
    g_currentTest = "automatic decisions";

    OptimizationLayer layer;
    FakeExecutor executor;
    layer.setExecutor(&executor);
    // Disabled automation never acts, however bad the frames are.
    for (int i = 0; i < 10; ++i) {
        const auto decision = layer.evaluate(evidenceFor(40.0, 200));
        CHECK(!decision.act);
        CHECK(decision.reason.find("opt-in") != std::string::npos);
    }

    OptimizationLayer::Policy policy = layer.policy();
    policy.automationEnabled = true;
    layer.setPolicy(policy);

    // Insufficient evidence never acts.
    CHECK(!layer.evaluate(evidenceFor(40.0, 5, false)).act);
    // A missing measurement never acts.
    Evidence missing;
    CHECK(!layer.evaluate(missing).act);
    // Within target never acts.
    CHECK(!layer.evaluate(evidenceFor(16.0, 200)).act);

    // Sustained over-target evidence acts after the required passes.
    Decision decision = layer.evaluate(evidenceFor(40.0, 200));
    CHECK(!decision.act);
    decision = layer.evaluate(evidenceFor(40.0, 200));
    CHECK(!decision.act);
    decision = layer.evaluate(evidenceFor(40.0, 200));
    CHECK(decision.act);
    CHECK(!decision.rollback);
    // The only automatic action is FLEET APEX's own diagnostics workload: the
    // experimental sprite fast-path is not an automatic decision at all.
    CHECK(decision.feature == OptimizationFeature::DiagnosticsWorkload);

    // Apply what the decision chose, as the caller does.
    CHECK(layer.apply(decision.feature, decision.reason, 40.0, true));
    CHECK(layer.isApplied(decision.feature));

    // After the action, the cooldown suppresses new decisions.
    const auto cooled = layer.evaluate(evidenceFor(40.0, 200));
    CHECK(!cooled.act);
    CHECK(cooled.reason.find("cooling") != std::string::npos);

    // Materially worse after the action forces a rollback.
    OptimizationLayer fresh;
    OptimizationLayer::Policy freshPolicy = fresh.policy();
    freshPolicy.automationEnabled = true;
    fresh.setPolicy(freshPolicy);
    FakeExecutor freshExecutor;
    fresh.setExecutor(&freshExecutor);
    CHECK(fresh.apply(OptimizationFeature::DiagnosticsWorkload, "test", 20.0, true));
    const auto worsening = fresh.evaluate(evidenceFor(80.0, 200));
    CHECK(worsening.act);
    CHECK(worsening.rollback);
    CHECK(worsening.feature == OptimizationFeature::DiagnosticsWorkload);

    // A slow frame with no measured cause never justifies a CPU or GPU action:
    // only FLEET APEX's own diagnostics workload may be reduced.
    OptimizationLayer unknown;
    OptimizationLayer::Policy unknownPolicy = unknown.policy();
    unknownPolicy.automationEnabled = true;
    unknown.setPolicy(unknownPolicy);
    FakeExecutor unknownExecutor;
    unknown.setExecutor(&unknownExecutor);

    Evidence noCause = evidenceFor(40.0, 200);
    noCause.hasBottleneckEvidence = false;
    noCause.bottleneckConfident = false;
    noCause.bottleneck = BottleneckEvidence::None;

    Decision unknownDecision;
    for (int pass = 0; pass < 4; ++pass) {
        unknownDecision = unknown.evaluate(noCause);
        if (unknownDecision.act) break;
    }
    CHECK(unknownDecision.act);
    CHECK(unknownDecision.feature == OptimizationFeature::DiagnosticsWorkload);

    // A GPU bottleneck never selects the CPU sprite fast-path.
    OptimizationLayer gpu;
    OptimizationLayer::Policy gpuPolicy = gpu.policy();
    gpuPolicy.automationEnabled = true;
    gpu.setPolicy(gpuPolicy);
    FakeExecutor gpuExecutor;
    gpu.setExecutor(&gpuExecutor);

    Evidence gpuEvidence = evidenceFor(40.0, 200);
    gpuEvidence.bottleneck = BottleneckEvidence::GpuBound;
    Decision gpuDecision;
    for (int pass = 0; pass < 4; ++pass) {
        gpuDecision = gpu.evaluate(gpuEvidence);
        if (gpuDecision.act) break;
    }
    CHECK(gpuDecision.act);
    CHECK(gpuDecision.feature != OptimizationFeature::CpuSpriteFastPath);
}

// ---------------------------------------------------------------------------
// 10 - Profiles and adaptive diagnostics workload
// ---------------------------------------------------------------------------
void test_profilesAndWorkload() {
    g_currentTest = "profiles and workload";

    OptimizationLayer layer;

    layer.setProfile(PerformanceProfile::Balanced);
    // The experimental sprite fast-path is off in every preset, so a profile
    // selection cannot switch on a per-sprite hook the player never chose.
    CHECK(!layer.policy().cpuSpriteFastPath);
    CHECK(!layer.policy().cpuParticleBudget);
    CHECK(!layer.policy().gpuBatchFilter);
    CHECK(!layer.policy().automationEnabled);

    // PERFORMANCE OFFERS the optional particle budget but never grants
    // consent: the setting stays off until the player explicitly enables it.
    // The rendering filter still needs device verification as well.
    layer.setProfile(PerformanceProfile::Performance);
    CHECK(!layer.policy().cpuParticleBudget);
    CHECK(layer.policy().particleBudgetOffer);
    CHECK(!layer.canApply(OptimizationFeature::CpuParticleBudget));
    CHECK(!layer.policy().gpuBatchFilter);
    CHECK(!layer.canApply(OptimizationFeature::GpuBatchFilter));

    layer.setProfile(PerformanceProfile::Auto);
    CHECK(layer.policy().automationEnabled);
    CHECK(!layer.policy().cpuParticleBudget);
    CHECK(!layer.policy().particleBudgetOffer);

    // Custom never overwrites the player's own flags.
    layer.setPolicy(OptimizationLayer::Policy{});
    OptimizationLayer::Policy custom;
    custom.profile = PerformanceProfile::Custom;
    custom.cpuParticleBudget = true;
    layer.setPolicy(custom);
    layer.setProfile(PerformanceProfile::Custom);
    CHECK(layer.policy().cpuParticleBudget);

    // Returning to BALANCED is an explicit profile action that clears a
    // previously granted particle-budget consent; it cannot leave the visible
    // reduction active by accident.
    layer.setProfile(PerformanceProfile::Balanced);
    CHECK(!layer.policy().cpuParticleBudget);
    CHECK(!layer.policy().particleBudgetOffer);

    // Diagnostics workload: full until degradation is sustained.
    CHECK(!layer.diagnosticsReduced());
    CHECK(layer.diagnosticsRescanSlice() == OptimizationLayer::kFullRescanSlice);
    for (int i = 0; i < OptimizationLayer::kDegradedFramesForReducedWorkload - 1; ++i) {
        layer.observeFrame(40.0, 16.67);
    }
    CHECK(!layer.diagnosticsReduced());
    layer.observeFrame(40.0, 16.67);
    CHECK(layer.diagnosticsReduced());
    CHECK(layer.diagnosticsRescanSlice() == OptimizationLayer::kReducedRescanSlice);
    CHECK(layer.diagnosticsAnalysisCadence() ==
          OptimizationLayer::kReducedAnalysisCadence);

    // Recovery restores the full workload.
    for (int i = 0; i < OptimizationLayer::kRecoveredFramesForFullWorkload; ++i) {
        layer.observeFrame(16.0, 16.67);
    }
    CHECK(!layer.diagnosticsReduced());
    CHECK(layer.diagnosticsRescanSlice() == OptimizationLayer::kFullRescanSlice);

    // A single slow frame never reduces the workload.
    OptimizationLayer single;
    single.observeFrame(60.0, 16.67);
    CHECK(!single.diagnosticsReduced());
}

} // namespace

int main() {
    std::printf("FLEET APEX performance engine tests\n");

    test_spriteFastPath();
    test_batchFilter();
    test_renderBudget();
    test_particleBudget();
    test_particleBudgetConsent();
    test_beginSessionRollbackConsistency();
    test_gpuTimer();
    test_benchmark();
    test_memoryProbe();
    test_processMemorySource();
    test_optimizationLayer();
    test_decisions();
    test_profilesAndWorkload();

    std::printf("checks: %d, failures: %d\n", g_checks, g_failures);
    std::printf("RESULT: %s\n", g_failures == 0 ? "PASSED" : "FAILED");
    return g_failures == 0 ? 0 : 1;
}
