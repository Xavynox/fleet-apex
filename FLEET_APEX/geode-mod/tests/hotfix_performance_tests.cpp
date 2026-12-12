/**
 * FLEET APEX v0.7.5-beta.2 - Performance hotfix regression tests
 *
 * These exercise the REAL production logic from:
 *
 *   include/UI/UpdateLifecycle.h      update-callback scheduling contract
 *   include/UI/HudFreshness.h         profiler sample health
 *   include/UI/GraphRedraw.h          dashboard plot redraw decision
 *   include/Engine/OptimizationLayer.h sprite fast-path defaults, rescan budget
 *
 * The update-callback and graph helpers contain no Cocos2d calls, so these are
 * host tests of the transition RULES. They are simulations of the Cocos2d
 * lifecycle contract (a real scheduler cannot run here), and they do not prove
 * that a device HUD resumes or that a device plot stops flashing.
 *
 * Build and run (from FLEET_APEX/geode-mod):
 *
 *   g++ -std=c++17 -Wall -Wextra -Werror \
 *       -Iinclude -Iinclude/Engine -Iinclude/UI \
 *       tests/hotfix_performance_tests.cpp /tmp/apex_obj/libapex.a -o /tmp/t_hotfix
 *   /tmp/t_hotfix
 */

#include "OptimizationLayer.h"
#include "UI/GraphRedraw.h"
#include "UI/HudFreshness.h"
#include "UI/UpdateLifecycle.h"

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

using fleetapex::OptimizationFeature;
using fleetapex::OptimizationLayer;
using fleetapex::PerformanceProfile;
using namespace fleetapex::ui;

/// An executor that really switches the sprite fast-path on and off, so the
/// layer's retained state can be compared with a confirmed runtime change.
class FakeFastPathExecutor final : public fleetapex::OptimizationExecutor {
public:
    bool available(OptimizationFeature feature) const override {
        return feature == OptimizationFeature::CpuSpriteFastPath;
    }
    bool apply(OptimizationFeature feature) override {
        if (feature != OptimizationFeature::CpuSpriteFastPath) return false;
        m_active = true;
        return true;
    }
    bool rollback(OptimizationFeature feature) override {
        if (feature != OptimizationFeature::CpuSpriteFastPath) return false;
        m_active = false;
        return true;
    }
    bool active(OptimizationFeature feature) const override {
        return feature == OptimizationFeature::CpuSpriteFastPath && m_active;
    }

private:
    bool m_active = false;
};

// ---------------------------------------------------------------------------
// 1 - Update callback lifecycle (HUD freeze)
// ---------------------------------------------------------------------------

void test_updateLifecycle() {
    g_currentTest = "update lifecycle";

    UpdateLifecycle lifecycle;
    CHECK(!lifecycle.scheduled());

    // The first entry schedules exactly one callback.
    CHECK(lifecycle.enter());
    CHECK(lifecycle.scheduled());
    CHECK(lifecycle.schedules() == 1);

    // A duplicate entry must not request a second registration.
    CHECK(!lifecycle.enter());
    CHECK(lifecycle.schedules() == 1);

    // Exit stops the callback, and a duplicate exit stops nothing twice.
    CHECK(lifecycle.exit());
    CHECK(!lifecycle.scheduled());
    CHECK(lifecycle.unschedules() == 1);
    CHECK(!lifecycle.exit());
    CHECK(lifecycle.unschedules() == 1);

    // Re-entry after exit must re-arm the callback: this is the Beta 1 defect,
    // where a scene that exited and re-entered left a visible HUD frozen.
    CHECK(lifecycle.enter());
    CHECK(lifecycle.scheduled());
    CHECK(lifecycle.schedules() == 2);

    // A second full cycle stays balanced: as many schedules as unschedules.
    CHECK(lifecycle.exit());
    CHECK(lifecycle.enter());
    CHECK(lifecycle.schedules() == lifecycle.unschedules() + 1);
}

// ---------------------------------------------------------------------------
// 2 - Profiler sample freshness (stale values shown as live)
// ---------------------------------------------------------------------------

void test_sampleFreshness() {
    g_currentTest = "sample freshness";

    SampleFreshness freshness;
    CHECK(!freshness.stale());
    CHECK(freshness.acceptedSamples() == 0);

    // A newly accepted sample is fresh, and nothing is stale yet.
    CHECK(!freshness.observe(12, 0.25, true));
    CHECK(!freshness.stale());
    CHECK(freshness.acceptedSamples() == 12);

    // No new sample: the age grows but two seconds have not passed.
    CHECK(!freshness.observe(12, 1.0, true));
    CHECK(!freshness.stale());
    CHECK(std::fabs(freshness.secondsSinceSample() - 1.0) < 1e-9);

    // Past the staleness bound the state changes exactly once.
    CHECK(freshness.observe(12, 1.0, true));
    CHECK(freshness.stale());
    CHECK(!freshness.observe(12, 1.0, true));
    CHECK(freshness.stale());

    // A new accepted sample clears staleness again.
    CHECK(freshness.observe(13, 0.25, true));
    CHECK(!freshness.stale());
    CHECK(freshness.secondsSinceSample() == 0.0);

    // A session that is not live (loading, or no session) is never stale, but
    // it also does not count as fresh data.
    SampleFreshness loading;
    CHECK(!loading.observe(0, 1.0, false));
    CHECK(!loading.observe(0, 5.0, false));
    CHECK(!loading.stale());

    // A repeat of the same accepted count is not treated as a new sample.
    SampleFreshness repeat;
    CHECK(!repeat.observe(7, 0.5, true));
    CHECK(!repeat.observe(7, 0.5, true));
    CHECK(!repeat.stale());
}

// ---------------------------------------------------------------------------
// 3 - Dashboard plot redraw (flicker)
// ---------------------------------------------------------------------------

void test_graphRedraw() {
    g_currentTest = "graph redraw";

    std::vector<GraphPoint> points;
    GraphPoint first;
    first.ms = 16.0f;
    first.normalised = 0.2f;
    first.spike = false;
    points.push_back(first);

    const auto drawn = graphSignatureOf(points, true, 20.0f);

    // Identical history: no redraw, so an unchanged plot is never cleared.
    CHECK(!graphNeedsRedraw(drawn, graphSignatureOf(points, true, 20.0f)));

    // A new sample changes the plotted pixels, so a redraw is needed.
    GraphPoint second;
    second.ms = 18.0f;
    second.normalised = 0.4f;
    second.spike = false;
    points.push_back(second);
    const auto grew = graphSignatureOf(points, true, 20.0f);
    CHECK(graphNeedsRedraw(drawn, grew));

    // A spike flag change is drawn differently even at the same frame time.
    points.back().spike = true;
    CHECK(graphNeedsRedraw(grew, graphSignatureOf(points, true, 20.0f)));

    // A rescaled axis changes the drawn heights, so it redraws.
    CHECK(graphNeedsRedraw(graphSignatureOf(points, true, 40.0f),
                           graphSignatureOf(points, true, 20.0f)));

    // Availability changes draw or clear the plot and its "no data" label.
    CHECK(graphNeedsRedraw(drawn, graphSignatureOf({}, false, 0.0f)));
    CHECK(!graphNeedsRedraw(graphSignatureOf({}, false, 0.0f),
                            graphSignatureOf({}, false, 0.0f)));

    // An eviction shifts the window: same count, different contents.
    std::vector<GraphPoint> shifted = points;
    shifted.erase(shifted.begin());
    CHECK(graphNeedsRedraw(graphSignatureOf(points, true, 20.0f),
                           graphSignatureOf(shifted, true, 20.0f)));
}

// ---------------------------------------------------------------------------
// 4 - Sprite fast-path defaults (frame-time regression)
// ---------------------------------------------------------------------------

void test_spriteFastPathDefault() {
    g_currentTest = "sprite fast-path default";

    // The policy default is off, and stays off through every preset.
    CHECK(!OptimizationLayer::Policy().cpuSpriteFastPath);

    OptimizationLayer layer;
    layer.setProfile(PerformanceProfile::Balanced);
    CHECK(!layer.policy().cpuSpriteFastPath);

    layer.setProfile(PerformanceProfile::Performance);
    CHECK(!layer.policy().cpuSpriteFastPath);

    layer.setProfile(PerformanceProfile::Auto);
    CHECK(!layer.policy().cpuSpriteFastPath);

    // No profile may activate it through the executor either.
    FakeFastPathExecutor executor;
    layer.setExecutor(&executor);
    layer.setProfile(PerformanceProfile::Balanced);
    CHECK(!layer.canApply(OptimizationFeature::CpuSpriteFastPath));
    CHECK(!layer.apply(OptimizationFeature::CpuSpriteFastPath, "balanced profile"));
    CHECK(!executor.active(OptimizationFeature::CpuSpriteFastPath));

    // The implementation is preserved as an explicit, experimental capability:
    // only a player's own setting may switch it on.
    CHECK(OptimizationLayer::spec(OptimizationFeature::CpuSpriteFastPath).implemented);
    OptimizationLayer::Policy manual = layer.policy();
    manual.cpuSpriteFastPath = true;
    layer.setPolicy(manual);
    CHECK(layer.canApply(OptimizationFeature::CpuSpriteFastPath));
    CHECK(layer.apply(OptimizationFeature::CpuSpriteFastPath, "enabled by the player"));
    CHECK(layer.isApplied(OptimizationFeature::CpuSpriteFastPath));
    CHECK(executor.active(OptimizationFeature::CpuSpriteFastPath));
    CHECK(layer.rollback(OptimizationFeature::CpuSpriteFastPath));
    CHECK(!executor.active(OptimizationFeature::CpuSpriteFastPath));
}

// ---------------------------------------------------------------------------
// 5 - Bounded position sweep (per-frame overhead)
// ---------------------------------------------------------------------------

void test_rescanBudget() {
    g_currentTest = "rescan budget";

    // The sweep slice is bounded, and smaller than the Beta 1 per-frame 192.
    CHECK(OptimizationLayer::kFullRescanSlice <= 48);
    CHECK(OptimizationLayer::kFullRescanSlice < 192);
    CHECK(OptimizationLayer::kReducedRescanSlice < OptimizationLayer::kFullRescanSlice);
    CHECK(OptimizationLayer::kReducedRescanSlice > 0);

    // The sweep runs on a bounded frame cadence, never every frame at full
    // slice size.
    CHECK(OptimizationLayer::kFullRescanFrameCadence >= 1);
    CHECK(OptimizationLayer::kReducedRescanFrameCadence >=
          OptimizationLayer::kFullRescanFrameCadence);

    // A 10,000-object level is covered in a bounded number of frames instead
    // of a 192-object scan on every frame. Both cadences are asserted exactly:
    // the earlier "under 1,000 frames" statement described only the full
    // workload and was wrong for the reduced one (v0.7.6 correction).
    const size_t objects = 10000;
    const size_t slices = (objects + OptimizationLayer::kFullRescanSlice - 1) /
                          OptimizationLayer::kFullRescanSlice;
    const size_t frames = slices * OptimizationLayer::kFullRescanFrameCadence;
    CHECK(slices == 209);
    CHECK(frames == 836);
    CHECK(frames < 1000);

    const size_t reducedSlices =
        (objects + OptimizationLayer::kReducedRescanSlice - 1) /
        OptimizationLayer::kReducedRescanSlice;
    const size_t reducedFrames =
        reducedSlices * OptimizationLayer::kReducedRescanFrameCadence;
    CHECK(reducedSlices == 625);
    CHECK(reducedFrames == 7500);
    CHECK(reducedFrames > frames);

    // A new session resets the workload reduction: the cadence follows the
    // confirmed state, and the diagnostics workload switch really reduces it.
    OptimizationLayer fresh;
    CHECK(fresh.diagnosticsRescanCadence() ==
          OptimizationLayer::kFullRescanFrameCadence);
    CHECK(fresh.diagnosticsRescanSlice() == OptimizationLayer::kFullRescanSlice);
    CHECK(fresh.diagnosticsRescanCadence() >= 1);

    OptimizationLayer reduced;
    for (int i = 0; i < OptimizationLayer::kDegradedFramesForReducedWorkload; ++i) {
        reduced.observeFrame(40.0, 16.0);
    }
    CHECK(reduced.diagnosticsReduced());
    CHECK(reduced.diagnosticsRescanSlice() == OptimizationLayer::kReducedRescanSlice);
    CHECK(reduced.diagnosticsRescanCadence() == OptimizationLayer::kReducedRescanFrameCadence);

    for (int i = 0; i < OptimizationLayer::kRecoveredFramesForFullWorkload; ++i) {
        reduced.observeFrame(8.0, 16.0);
    }
    CHECK(!reduced.diagnosticsReduced());
    CHECK(reduced.diagnosticsRescanSlice() == OptimizationLayer::kFullRescanSlice);
}

} // namespace

int main() {
    std::printf("FLEET APEX v0.7.5-beta.2 - performance hotfix tests\n\n");

    test_updateLifecycle();
    test_sampleFreshness();
    test_graphRedraw();
    test_spriteFastPathDefault();
    test_rescanBudget();

    std::printf("\n%d checks, %d failure%s\n", g_checks, g_failures,
                g_failures == 1 ? "" : "s");
    return g_failures == 0 ? 0 : 1;
}
