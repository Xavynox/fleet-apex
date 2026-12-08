/**
 * FLEET APEX v0.7.7 phase 3 - real optimisation audit tests
 *
 * These verify the properties this phase actually changed in production code:
 *
 *   - The capability table separates GAME WORKLOAD actions from FLEET APEX
 *     overhead controls, measurement capabilities and unsupported entries. A
 *     measurement operation can never be counted as a game optimisation, and
 *     automation can never select one as an optimisation.
 *   - `hasLiveRuntimePath()` distinguishes an installed hook or a predicate
 *     from an action a production path really consumes.
 *   - `CPULiberationEngine::analyze()` reports structural observations only: it
 *     measures no visibility, so a UI-element classification count can never
 *     produce a "visibility optimization available" claim.
 *   - `generateOptimizationActions()` is empty: the legacy structural proposals
 *     have no executor, so they are not offered as actionable.
 *   - `actionableOptimizationAvailable()` is false unless a game-workload
 *     action is both implemented and executable right now.
 *   - `GPUAssistEngine::computeBackendStatus()` reports no available compute
 *     backend and states the limitation instead of claiming acceleration.
 *   - The executor is still the only thing that may produce an APPLIED record;
 *     a feature that cannot confirm its runtime change is never recorded.
 *
 * Nothing here is a device measurement. These are source-level guarantees.
 *
 * Build and run (from FLEET_APEX/geode-mod):
 *
 *   g++ -std=c++17 -Wall -Wextra -Werror \
 *       -Iinclude -Iinclude/Engine -Iinclude/UI \
 *       <engine sources> tests/real_optimization_tests.cpp -o /tmp/t_real
 *   /tmp/t_real
 */

#include "CPULiberationEngine.h"
#include "FleetCore.h"
#include "GPUAssistEngine.h"
#include "LevelAnalyzer.h"
#include "OptimizationLayer.h"
#include "Profiler.h"
#include "RenderFilter.h"

#include <cmath>
#include <cstdio>
#include <map>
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

using fleetapex::BottleneckEvidence;
using fleetapex::CPULiberationEngine;
using fleetapex::Evidence;
using fleetapex::FeatureCategory;
using fleetapex::GPUAssistEngine;
using fleetapex::OptimizationExecutor;
using fleetapex::OptimizationFeature;
using fleetapex::OptimizationLayer;

constexpr size_t kFeatureCount = static_cast<size_t>(OptimizationFeature::Count);

bool contains(const std::string& haystack, const char* needle) {
    return haystack.find(needle) != std::string::npos;
}

/// An executor that can switch anything on and reports it active. Used only to
/// prove the layer's own rules; it never stands in for a real runtime path.
class PermissiveExecutor final : public OptimizationExecutor {
public:
    bool available(OptimizationFeature) const override { return true; }
    bool apply(OptimizationFeature feature) override {
        m_active[static_cast<size_t>(feature)] = true;
        return true;
    }
    bool rollback(OptimizationFeature feature) override {
        m_active[static_cast<size_t>(feature)] = false;
        return true;
    }
    bool active(OptimizationFeature feature) const override {
        return m_active[static_cast<size_t>(feature)];
    }

private:
    bool m_active[static_cast<size_t>(OptimizationFeature::Count)] = {};
};

/// An executor that refuses to confirm any runtime change.
class SilentExecutor final : public OptimizationExecutor {
public:
    bool available(OptimizationFeature) const override { return true; }
    bool apply(OptimizationFeature) override { return true; }
    bool rollback(OptimizationFeature) override { return true; }
    bool active(OptimizationFeature) const override { return false; }
};

// ---------------------------------------------------------------------------
// 1. Taxonomy: a measurement is not an optimisation
// ---------------------------------------------------------------------------
void test_categoriesAreNotInterchangeable() {
    g_currentTest = "capability taxonomy";

    // Game-workload actions: the only entries that may be called optimisations.
    CHECK(OptimizationLayer::category(OptimizationFeature::CpuSpriteFastPath) ==
          FeatureCategory::GameWorkload);
    CHECK(OptimizationLayer::reducesGameWorkload(OptimizationFeature::CpuSpriteFastPath));
#if defined(__APPLE__)
    CHECK(OptimizationLayer::category(OptimizationFeature::CpuParticleBudget) ==
          FeatureCategory::GameWorkload);
#else
    // The capability exists in the table on every platform; only its live path
    // is platform-specific. The category must not change with the platform.
    CHECK(OptimizationLayer::category(OptimizationFeature::CpuParticleBudget) ==
          FeatureCategory::GameWorkload);
#endif

    // FLEET APEX's own analysis work is NOT a game optimisation.
    CHECK(OptimizationLayer::category(OptimizationFeature::DiagnosticsWorkload) ==
          FeatureCategory::ModOverhead);
    CHECK(!OptimizationLayer::reducesGameWorkload(
        OptimizationFeature::DiagnosticsWorkload));

    // GPU timing is instrumentation.
    CHECK(OptimizationLayer::category(OptimizationFeature::GpuTimer) ==
          FeatureCategory::Measurement);
    CHECK(!OptimizationLayer::reducesGameWorkload(OptimizationFeature::GpuTimer));

    // Compute has no implementation at all.
    CHECK(OptimizationLayer::category(OptimizationFeature::GpuCompute) ==
          FeatureCategory::Unsupported);

    // Exactly two categories may ever be presented as reducing game workload.
    size_t gameWorkload = 0;
    size_t measurement = 0;
    size_t overhead = 0;
    for (size_t i = 0; i < kFeatureCount; ++i) {
        const auto feature = static_cast<OptimizationFeature>(i);
        const FeatureCategory category = OptimizationLayer::category(feature);
        if (category == FeatureCategory::GameWorkload) ++gameWorkload;
        if (category == FeatureCategory::Measurement) ++measurement;
        if (category == FeatureCategory::ModOverhead) ++overhead;
        // The category is never derived from a policy flag: reading it twice
        // cannot change it.
        CHECK(OptimizationLayer::category(feature) == category);
    }
    CHECK(gameWorkload == 4);   // sprite fast-path, particle budget, two GPU predicates
    CHECK(measurement == 1);    // GPU timer
    CHECK(overhead == 1);       // diagnostics workload

    // Stable identifiers, so a report cannot drift from the code.
    CHECK(std::string(OptimizationLayer::categoryId(FeatureCategory::GameWorkload)) ==
          "game.workload");
    CHECK(std::string(OptimizationLayer::categoryId(FeatureCategory::ModOverhead)) ==
          "mod.overhead");
    CHECK(std::string(OptimizationLayer::categoryId(FeatureCategory::Measurement)) ==
          "measurement");
    CHECK(std::string(OptimizationLayer::categoryId(FeatureCategory::Unsupported)) ==
          "unsupported");
    CHECK(contains(OptimizationLayer::categoryName(FeatureCategory::Measurement),
                   "MEASUREMENT"));
}

// ---------------------------------------------------------------------------
// 2. An installed predicate is not a live runtime path
// ---------------------------------------------------------------------------
void test_liveRuntimePathsAreExplicit() {
    g_currentTest = "live runtime paths";

    // The sprite hook consults the confirmed state on every draw.
    CHECK(OptimizationLayer::hasLiveRuntimePath(OptimizationFeature::CpuSpriteFastPath));
    // The diagnostics gate is read every analysis pass.
    CHECK(OptimizationLayer::hasLiveRuntimePath(OptimizationFeature::DiagnosticsWorkload));

    // A predicate, an interface and an uninstalled backend are all NOT live.
    CHECK(!OptimizationLayer::hasLiveRuntimePath(OptimizationFeature::GpuBatchFilter));
    CHECK(!OptimizationLayer::hasLiveRuntimePath(
        OptimizationFeature::GpuParticleRenderAssist));
    CHECK(!OptimizationLayer::hasLiveRuntimePath(OptimizationFeature::GpuTimer));
    CHECK(!OptimizationLayer::hasLiveRuntimePath(OptimizationFeature::GpuCompute));

    // A feature with no live path can never be executed by the production
    // executor, whatever the policy allows.
    fleetapex::Profiler profiler;
    fleetapex::FleetCore core;
    for (size_t i = 0; i < kFeatureCount; ++i) {
        const auto feature = static_cast<OptimizationFeature>(i);
        if (OptimizationLayer::hasLiveRuntimePath(feature)) continue;
        CHECK(!core.available(feature));
        CHECK(!core.apply(feature));
        CHECK(!core.active(feature));
    }
}

// ---------------------------------------------------------------------------
// 3. Automation can never pick a measurement as an optimisation
// ---------------------------------------------------------------------------
void test_automationNeverSelectsMeasurement() {
    g_currentTest = "automation never selects instrumentation";

    OptimizationLayer layer;
    PermissiveExecutor executor;
    layer.setExecutor(&executor);

    OptimizationLayer::Policy policy = layer.policy();
    policy.automationEnabled = true;
    // Allow every rendering feature so the decision would be free to choose one
    // if the evidence supported it.
    policy.gpuBatchFilter = true;
    policy.gpuRenderingVerified = true;
    policy.gpuParticleRenderAssist = true;
    policy.gpuTimer = true;
    layer.setPolicy(policy);

    Evidence evidence;
    evidence.hasFrameData = true;
    evidence.sampleCount = 400;
    evidence.sufficient = true;
    evidence.averageFrameTimeMs = 44.0;
    evidence.targetFrameTimeMs = 16.67;
    evidence.hasBottleneckEvidence = true;
    evidence.bottleneckConfident = true;
    evidence.bottleneck = BottleneckEvidence::GpuBound;

    OptimizationFeature chosen = OptimizationFeature::GpuTimer;
    bool acted = false;
    for (int pass = 0; pass < 6; ++pass) {
        const auto decision = layer.evaluate(evidence);
        if (!decision.act) continue;
        acted = true;
        chosen = decision.feature;
        break;
    }
    CHECK(acted);
    // A GPU-bound frame may justify a rendering action, never the timer.
    CHECK(chosen != OptimizationFeature::GpuTimer);
    CHECK(OptimizationLayer::reducesGameWorkload(chosen) ||
          OptimizationLayer::category(chosen) == FeatureCategory::ModOverhead);
}

// ---------------------------------------------------------------------------
// 4. Truthful "nothing to do" result
// ---------------------------------------------------------------------------
void test_noActionIsStatedTruthfully() {
    g_currentTest = "no safe optimisation is stated";

    OptimizationLayer layer;
    PermissiveExecutor executor;
    layer.setExecutor(&executor);

    OptimizationLayer::Policy policy = layer.policy();
    policy.automationEnabled = true;
    // Nothing may be selected: no game-workload action is permitted by the
    // policy, and FLEET APEX's own diagnostics control is switched off by the
    // player. With nothing applied, the rollback branch cannot fire either, so
    // the only truthful answer is "nothing available".
    policy.diagnosticsWorkload = false;
    policy.gpuBatchFilter = false;
    policy.gpuParticleRenderAssist = false;
    layer.setPolicy(policy);

    Evidence evidence;
    evidence.hasFrameData = true;
    evidence.sampleCount = 400;
    evidence.sufficient = true;
    evidence.averageFrameTimeMs = 44.0;
    evidence.targetFrameTimeMs = 16.67;
    evidence.hasBottleneckEvidence = true;
    evidence.bottleneckConfident = true;
    evidence.bottleneck = BottleneckEvidence::CpuBound;

    fleetapex::Decision decision;
    for (int pass = 0; pass < 4; ++pass) {
        decision = layer.evaluate(evidence);
        if (decision.act) break;
    }
    CHECK(!decision.act);
    CHECK(contains(decision.reason, "NO SAFE, IMPLEMENTED AND SUPPORTED"));
    CHECK(contains(decision.reason, "OPTIMIZATION AVAILABLE"));
}

// ---------------------------------------------------------------------------
// 5. analyze(): structural observation, never a visibility measurement
// ---------------------------------------------------------------------------
void test_analysisDoesNotInventVisibility() {
    g_currentTest = "analysis does not invent visibility";

    fleetapex::Profiler profiler;
    fleetapex::LevelAnalyzer analyzer;
    analyzer.beginLevelScan("Analyze", 21);
    // A level full of objects the analyzer classifies as UI: the old code used
    // this count as "visible objects" and recommended a visibility change.
    for (int i = 0; i < 300; ++i) {
        analyzer.addObject(i, i * 30, 100, 1);
    }
    analyzer.endLevelScan();

    CPULiberationEngine cpu(profiler, analyzer);
    cpu.enable();

    const auto report = cpu.analyze();
    REQUIRE(!report.empty());

    // The measurement does not exist, and nothing may claim it does.
    const auto measured = report.find("visibility_measured");
    REQUIRE(measured != report.end());
    CHECK(!measured->second);

    const auto visibility = report.find("can_optimize_visibility");
    REQUIRE(visibility != report.end());
    CHECK(!visibility->second);

    const auto triggers = report.find("can_optimize_triggers");
    REQUIRE(triggers != report.end());
    CHECK(!triggers->second);

    // The misleading key name is gone entirely.
    CHECK(report.find("visible_objects") == report.end());
    CHECK(report.find("visibility_checks") == report.end());

    // The structural classification count is still available, under a name that
    // says what it is.
    CHECK(report.find("ui_element_objects") != report.end());

    // Nothing structural is actionable, so the report says so too.
    const auto actionable = report.find("actionable_optimization");
    REQUIRE(actionable != report.end());
    CHECK(!actionable->second);
}

// ---------------------------------------------------------------------------
// 6. The legacy proposal list is empty and never applies anything
// ---------------------------------------------------------------------------
void test_legacyProposalsAreRetired() {
    g_currentTest = "legacy proposals retired";

    fleetapex::Profiler profiler;
    fleetapex::LevelAnalyzer analyzer;
    analyzer.beginLevelScan("Legacy", 22);
    for (int i = 0; i < 200; ++i) analyzer.addObject(i, i * 40, 50, 1);
    analyzer.endLevelScan();

    CPULiberationEngine cpu(profiler, analyzer);
    cpu.enable();

    // No proposal is offered, because none of them has an executor.
    const auto actions = cpu.generateOptimizationActions();
    CHECK(actions.empty());
    CHECK(!cpu.executeActions(actions));
    CHECK(cpu.getOptimizationHistory().empty());

    // Every legacy action still reports failure honestly.
    CHECK(!cpu.executeAction(CPULiberationEngine::CPULiberationAction::STATIC_CACHING));
    CHECK(!cpu.executeAction(
        CPULiberationEngine::CPULiberationAction::INCREASE_OBJECT_POOLING));
    CHECK(!cpu.executeAction(
        CPULiberationEngine::CPULiberationAction::OPTIMIZE_TRIGGER_PROCESSING));

    // With no actuation layer connected nothing can be actionable, and the
    // status still discloses that the structural work is not implemented.
    CHECK(!cpu.actionableOptimizationAvailable());
    CHECK(contains(cpu.getStatus(), "NOT IMPLEMENTED"));
}

// ---------------------------------------------------------------------------
// 7. Capabilities carry the taxonomy to the interface
// ---------------------------------------------------------------------------
void test_capabilitiesCarryCategory() {
    g_currentTest = "capability rows carry the taxonomy";

    fleetapex::Profiler profiler;
    fleetapex::LevelAnalyzer analyzer;
    OptimizationLayer layer;
    PermissiveExecutor executor;
    layer.setExecutor(&executor);
    layer.setPolicy(layer.policy());

    CPULiberationEngine cpu(profiler, analyzer);
    cpu.setOptimizationLayer(&layer);

    const auto rows = cpu.capabilities();
    REQUIRE(!rows.empty());

    bool sawSprite = false;
    bool sawTimer = false;
    bool sawDiagnostics = false;
    for (const auto& row : rows) {
        // The row's category must be the one in the fixed table.
        CHECK(row.category == OptimizationLayer::category(row.feature));
        if (row.feature == OptimizationFeature::CpuSpriteFastPath) {
            sawSprite = true;
            CHECK(row.category == FeatureCategory::GameWorkload);
        }
        if (row.feature == OptimizationFeature::GpuTimer) {
            sawTimer = true;
            CHECK(row.category == FeatureCategory::Measurement);
        }
        if (row.feature == OptimizationFeature::DiagnosticsWorkload) {
            sawDiagnostics = true;
            CHECK(row.category == FeatureCategory::ModOverhead);
        }
    }
    CHECK(sawSprite);
    CHECK(sawTimer);
    CHECK(sawDiagnostics);

    GPUAssistEngine gpu(profiler, analyzer);
    gpu.setOptimizationLayer(&layer);
    const auto gpuRows = gpu.capabilities();
    for (const auto& row : gpuRows) {
        CHECK(row.category == OptimizationLayer::category(row.feature));
    }
}

// ---------------------------------------------------------------------------
// 8. GPU compute: the backend report states the limitation
// ---------------------------------------------------------------------------
void test_gpuComputeIsReportedUnsupported() {
    g_currentTest = "GPU compute reported unsupported";

    const auto status = GPUAssistEngine::computeBackendStatus();
    CHECK(!status.computeAvailable);
    CHECK(!status.backendProbed);
    CHECK(!status.workloadOffloaded);
    CHECK(status.conclusion != nullptr);
    CHECK(std::string(status.conclusion) ==
          "GPU COMPUTE UNSUPPORTED BY ACTIVE GAME CONTEXT");
    REQUIRE(status.reason != nullptr);
    // The reason must name the concrete blocker, not a generic failure.
    CHECK(contains(status.reason, "GLES2"));
    CHECK(contains(status.reason, "compute shaders"));

    // The same conclusion reaches the status text and the engine's own report.
    fleetapex::Profiler profiler;
    fleetapex::LevelAnalyzer analyzer;
    GPUAssistEngine gpu(profiler, analyzer);
    CHECK(contains(gpu.getStatus(), "GPU COMPUTE NOT IMPLEMENTED"));
    CHECK(contains(gpu.getStatus(), "GPU COMPUTE UNSUPPORTED BY ACTIVE GAME CONTEXT"));
    CHECK(gpu.analyze().empty());
    CHECK(!gpu.executeCandidate(GPUAssistEngine::GPUOffloadCandidate{}));
}

// ---------------------------------------------------------------------------
// 9. The executor is still the only source of an APPLIED record
// ---------------------------------------------------------------------------
void test_executorConfirmationIsRequired() {
    g_currentTest = "executor confirmation required";

    OptimizationLayer layer;
    SilentExecutor silent;
    layer.setExecutor(&silent);

    OptimizationLayer::Policy policy = layer.policy();
    policy.diagnosticsWorkload = true;
    layer.setPolicy(policy);

    // The executor claims to apply but never confirms: nothing may be recorded.
    CHECK(!layer.apply(OptimizationFeature::DiagnosticsWorkload, "test"));
    CHECK(!layer.isApplied(OptimizationFeature::DiagnosticsWorkload));
    CHECK(layer.history().empty());
    CHECK(layer.appliedCount() == 0);

    // A permissive executor records exactly one action, and a repeated apply is
    // idempotent rather than duplicating the record.
    OptimizationLayer confirmed;
    PermissiveExecutor permissive;
    confirmed.setExecutor(&permissive);
    confirmed.setPolicy(policy);
    CHECK(confirmed.apply(OptimizationFeature::DiagnosticsWorkload, "test"));
    CHECK(confirmed.isApplied(OptimizationFeature::DiagnosticsWorkload));
    CHECK(confirmed.apply(OptimizationFeature::DiagnosticsWorkload, "again") == false);
    CHECK(confirmed.history().size() == 1);

    // Rollback removes the applied state and the record id.
    CHECK(confirmed.rollback(OptimizationFeature::DiagnosticsWorkload));
    CHECK(!confirmed.isApplied(OptimizationFeature::DiagnosticsWorkload));
    CHECK(confirmed.recordIdFor(OptimizationFeature::DiagnosticsWorkload) == 0);
    CHECK(confirmed.history().size() == 2);
    CHECK(!confirmed.history().back().applied);

    // A feature the table marks unimplemented can never be applied even with a
    // permissive executor in place.
    OptimizationLayer compute;
    compute.setExecutor(&permissive);
    OptimizationLayer::Policy computePolicy = compute.policy();
    computePolicy.automationEnabled = true;
    compute.setPolicy(computePolicy);
    CHECK(!compute.canApply(OptimizationFeature::GpuCompute));
    CHECK(!compute.apply(OptimizationFeature::GpuCompute, "test"));
}

// ---------------------------------------------------------------------------
// 10. The sprite predicate still fails open on uncertainty
// ---------------------------------------------------------------------------
void test_spritePredicateStillFailsOpen() {
    g_currentTest = "sprite predicate fails open";

    // The phase-3 hook feeds DISPLAYED opacity, so the predicate's rules must
    // hold for the values it now receives.
    fleetapex::SpriteDrawState hiddenByParent;
    hiddenByParent.width = 32.f;
    hiddenByParent.height = 32.f;
    hiddenByParent.scaleX = 1.f;
    hiddenByParent.scaleY = 1.f;
    hiddenByParent.opacity = 0.f;          // cascaded to zero
    CHECK(fleetapex::spriteDrawCanSkip(hiddenByParent));

    // Partially visible: keep the stock path.
    fleetapex::SpriteDrawState partiallyVisible = hiddenByParent;
    partiallyVisible.opacity = 0.5f;
    CHECK(!fleetapex::spriteDrawCanSkip(partiallyVisible));

    // Uncertain values fail open, whatever the opacity cascade says.
    fleetapex::SpriteDrawState nan = partiallyVisible;
    nan.width = std::nanf("");
    CHECK(!fleetapex::spriteDrawCanSkip(nan));
    fleetapex::SpriteDrawState scaledToZero = partiallyVisible;
    scaledToZero.scaleY = 0.f;
    CHECK(fleetapex::spriteDrawCanSkip(scaledToZero));

    // No bounding-box guessing: the sprite predicate never takes a viewport.
    // That is why phase 3 shipped no off-screen cull.
    fleetapex::RenderFilterBudget budget(4);
    budget.beginFrame();
    CHECK(budget.tryAcquire());
    CHECK(budget.exhausted() == false);
}

} // namespace

int main() {
    std::printf("FLEET APEX v0.7.7 real optimisation tests\n");

    test_categoriesAreNotInterchangeable();
    test_liveRuntimePathsAreExplicit();
    test_automationNeverSelectsMeasurement();
    test_noActionIsStatedTruthfully();
    test_analysisDoesNotInventVisibility();
    test_legacyProposalsAreRetired();
    test_capabilitiesCarryCategory();
    test_gpuComputeIsReportedUnsupported();
    test_executorConfirmationIsRequired();
    test_spritePredicateStillFailsOpen();

    std::printf("\n%d checks, %d failures\n", g_checks, g_failures);
    return g_failures == 0 ? 0 : 1;
}
