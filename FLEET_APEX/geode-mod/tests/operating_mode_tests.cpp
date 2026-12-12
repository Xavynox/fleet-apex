/**
 * FLEET APEX v0.7.7 - Operational mode tests
 *
 * These exercise the REAL production rule (include/Engine/OperatingMode.h) and
 * the real engine gates (FleetCore::setOperatingMode, applyOptimizationPolicy,
 * available/apply/rollback) plus the persisted preference path
 * (UI/UIPreferences). Nothing here is a device measurement: it verifies which
 * work a mode permits, not what any mode costs on a phone.
 *
 * The properties under test:
 *   - Lightweight is the fresh-install default and runs frame measurement only.
 *   - Diagnostic and Experimental exist only because they were selected, and a
 *     corrupt or missing saved value never promotes the player.
 *   - A mode grants permission, never consent: Experimental does not switch an
 *     action on by itself.
 *   - Leaving Experimental rolls the applied experimental action back through
 *     the executor and clears the consent that can no longer execute.
 *   - The player's saved analysis preference is not silently vetoed; the
 *     automatic position sweep is.
 *   - Repeated mode selections are idempotent and cannot duplicate actions.
 *
 * Build and run (from FLEET_APEX/geode-mod):
 *
 *   g++ -std=c++17 -Wall -Wextra -Werror \
 *       -Iinclude -Iinclude/Engine -Iinclude/UI \
 *       <engine sources> tests/operating_mode_tests.cpp -o /tmp/t_mode
 *   /tmp/t_mode
 */

#include "FleetCore.h"
#include "OperatingMode.h"
#include "OptimizationLayer.h"
#include "UI/UIPreferences.h"

#include <cstdio>
#include <map>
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
            fail(__FILE__, __LINE__, "required: " #cond);                     \
            return;                                                          \
        }                                                                    \
    } while (false)

using fleetapex::FleetCore;
using fleetapex::ModePolicy;
using fleetapex::OperatingMode;
using fleetapex::OptimizationFeature;

// ---------------------------------------------------------------------------
// The pure policy
// ---------------------------------------------------------------------------
void test_lightweightIsTheDefault() {
    g_currentTest = "lightweight is the default policy";
    const ModePolicy policy = fleetapex::modePolicyOf(OperatingMode::Lightweight);

    CHECK(fleetapex::kDefaultOperatingMode == OperatingMode::Lightweight);

    // Essential frame measurement is never optional.
    CHECK(policy.essentialFrameTiming);

    // The optional work is off.
    CHECK(!policy.levelAnalysis);
    CHECK(!policy.positionRescan);
    CHECK(!policy.incidentRecording);
    CHECK(!policy.diagnosticCounters);
    CHECK(!policy.automation);
    CHECK(!policy.experimentalActions);
    CHECK(!policy.debugLogging);

    // Bounded classification input stays available: it is what the HUD shows.
    CHECK(policy.adaptiveAnalysis);

    // Capture may be STARTED (an explicit player action) but nothing starts it.
    CHECK(policy.benchmarkCapture);
}

void test_diagnosticAddsOnlyDiagnostics() {
    g_currentTest = "diagnostic adds analysis, not automation";
    const ModePolicy policy = fleetapex::modePolicyOf(OperatingMode::Diagnostic);

    CHECK(policy.essentialFrameTiming);
    CHECK(policy.levelAnalysis);
    CHECK(policy.positionRescan);
    CHECK(policy.incidentRecording);
    CHECK(policy.diagnosticCounters);

    // Diagnostic mode is not a licence to change the game.
    CHECK(!policy.automation);
    CHECK(!policy.experimentalActions);
    CHECK(!policy.debugLogging);
}

void test_experimentalPermitsButDoesNotEnable() {
    g_currentTest = "experimental permits consented actions";
    const ModePolicy policy = fleetapex::modePolicyOf(OperatingMode::Experimental);

    CHECK(policy.levelAnalysis);
    CHECK(policy.positionRescan);
    CHECK(policy.diagnosticCounters);
    CHECK(policy.automation);
    CHECK(policy.experimentalActions);
    CHECK(policy.debugLogging);
}

void test_modeSanitisingAndCycle() {
    g_currentTest = "mode sanitising and cycling";

    // Out-of-range values resolve to the safe default, never the costliest mode.
    CHECK(fleetapex::sanitiseOperatingMode(-1) == OperatingMode::Lightweight);
    CHECK(fleetapex::sanitiseOperatingMode(3) == OperatingMode::Lightweight);
    CHECK(fleetapex::sanitiseOperatingMode(9999) == OperatingMode::Lightweight);
    CHECK(fleetapex::sanitiseOperatingMode(0) == OperatingMode::Lightweight);
    CHECK(fleetapex::sanitiseOperatingMode(1) == OperatingMode::Diagnostic);
    CHECK(fleetapex::sanitiseOperatingMode(2) == OperatingMode::Experimental);

    CHECK(fleetapex::operatingModeValue(OperatingMode::Diagnostic) == 1);

    // Every step is deliberate, and the cycle always terminates at the default.
    CHECK(fleetapex::nextOperatingMode(OperatingMode::Lightweight) ==
          OperatingMode::Diagnostic);
    CHECK(fleetapex::nextOperatingMode(OperatingMode::Diagnostic) ==
          OperatingMode::Experimental);
    CHECK(fleetapex::nextOperatingMode(OperatingMode::Experimental) ==
          OperatingMode::Lightweight);

    // The labels the dashboard shows are real, distinct and non-empty.
    CHECK(std::string(fleetapex::operatingModeName(OperatingMode::Lightweight)) !=
          std::string(fleetapex::operatingModeName(OperatingMode::Diagnostic)));
    CHECK(std::string(fleetapex::operatingModeDescription(OperatingMode::Diagnostic))
              .find("overhead") != std::string::npos);
    CHECK(std::string(fleetapex::operatingModeId(OperatingMode::Experimental)) ==
          "experimental");
}

// ---------------------------------------------------------------------------
// Persisted selection
// ---------------------------------------------------------------------------
struct MemoryStore : fleetapex::ui::PreferenceStore {
    bool getBool(const std::string& key, bool fallback) override {
        auto it = bools.find(key);
        return it == bools.end() ? fallback : it->second;
    }
    void setBool(const std::string& key, bool value) override { bools[key] = value; }
    int getInt(const std::string& key, int fallback) override {
        auto it = ints.find(key);
        return it == ints.end() ? fallback : it->second;
    }
    void setInt(const std::string& key, int value) override { ints[key] = value; }
    std::map<std::string, bool> bools;
    std::map<std::string, int> ints;
};

void test_persistedModeNeverPromotesByAccident() {
    g_currentTest = "persisted mode defaults to lightweight";

    // No saved value at all: a fresh install is Lightweight.
    MemoryStore empty;
    const auto fresh = fleetapex::ui::loadPreferences(empty, false);
    CHECK(fresh.operatingMode == OperatingMode::Lightweight);

    // A corrupt saved value cannot promote a player into diagnostic work.
    MemoryStore corrupt;
    corrupt.setInt(fleetapex::ui::kKeyOperatingMode, 42);
    CHECK(fleetapex::ui::loadPreferences(corrupt, false).operatingMode ==
          OperatingMode::Lightweight);
    corrupt.setInt(fleetapex::ui::kKeyOperatingMode, -3);
    CHECK(fleetapex::ui::loadPreferences(corrupt, false).operatingMode ==
          OperatingMode::Lightweight);

    // An explicit selection round-trips exactly.
    MemoryStore saved;
    auto prefs = fleetapex::ui::loadPreferences(saved, false);
    prefs.operatingMode = OperatingMode::Diagnostic;
    fleetapex::ui::savePreferences(saved, prefs);
    CHECK(fleetapex::ui::loadPreferences(saved, false).operatingMode ==
          OperatingMode::Diagnostic);

    // ... and so does returning to the default.
    prefs.operatingMode = OperatingMode::Lightweight;
    fleetapex::ui::savePreferences(saved, prefs);
    CHECK(fleetapex::ui::loadPreferences(saved, false).operatingMode ==
          OperatingMode::Lightweight);
}

// ---------------------------------------------------------------------------
// The engine gates
// ---------------------------------------------------------------------------
struct Harness {
    FleetCore core;

    bool start(FleetCore::Config config = FleetCore::Config()) {
        core.setConfig(config);
        if (!core.initialize()) return false;
        // A session is needed for the session-scoped gates to report the truth.
        core.onLevelLoadStarted("Mode Test", 1);
        core.onLevelLoadComplete();
        return true;
    }
};

void test_engineDefaultIsLightweight() {
    g_currentTest = "engine defaults to lightweight gating";
    Harness h;
    REQUIRE(h.start());

    CHECK(h.core.getOperatingMode() == OperatingMode::Lightweight);
    CHECK(!h.core.automationPermitted());
    CHECK(!h.core.getConfig().enableLevelAnalysis);
    CHECK(!h.core.levelAnalysisEnabled());
    CHECK(!h.core.positionRescanEnabled());

    // Profiling, the one thing the mod exists for, is untouched.
    CHECK(h.core.getConfig().enableProfiling);
    CHECK(h.core.modePolicy().essentialFrameTiming);
    CHECK(h.core.modePolicy().adaptiveAnalysis);
}

void test_modeTransitionsApplyImmediately() {
    g_currentTest = "mode transitions change the gates in the same call";
    Harness h;
    REQUIRE(h.start());
    const uint64_t before = h.core.operatingModeChanges();

    CHECK(h.core.setOperatingMode(OperatingMode::Diagnostic));
    CHECK(h.core.getOperatingMode() == OperatingMode::Diagnostic);
    CHECK(h.core.getConfig().enableLevelAnalysis);
    CHECK(h.core.levelAnalysisEnabled());
    CHECK(h.core.positionRescanEnabled());
    CHECK(h.core.operatingModeChanges() == before + 1);

    // Returning to a cheaper mode stops the automatic work immediately.
    CHECK(h.core.setOperatingMode(OperatingMode::Lightweight));
    CHECK(!h.core.getConfig().enableLevelAnalysis);
    CHECK(!h.core.positionRescanEnabled());
    CHECK(h.core.operatingModeChanges() == before + 2);

    // Repeating the same selection is a no-op: no extra transition, no extra
    // callback, no duplicated work.
    CHECK(!h.core.setOperatingMode(OperatingMode::Lightweight));
    CHECK(h.core.operatingModeChanges() == before + 2);
}

void test_savedAnalysisPreferenceIsNotVetoedButSweepIsGated() {
    g_currentTest = "explicit analysis survives; automatic sweep is gated";
    Harness h;
    FleetCore::Config config;
    config.enableLevelAnalysis = true;   // an explicit, saved preference
    REQUIRE(h.start(config));

    CHECK(h.core.getOperatingMode() == OperatingMode::Lightweight);
    // An explicit preference is honoured ...
    CHECK(h.core.levelAnalysisEnabled());
    // ... but the automatic position sweep is not part of Lightweight.
    CHECK(!h.core.positionRescanEnabled());

    CHECK(h.core.setOperatingMode(OperatingMode::Diagnostic));
    CHECK(h.core.positionRescanEnabled());
}

void test_automationNeedsModeAndConsent() {
    g_currentTest = "automation needs both the mode and the consent";
    Harness h;
    FleetCore::Config config;
    config.enableAutoOptimization = true;   // player consent
    REQUIRE(h.start(config));

    // Consent alone is not enough in Lightweight: the engine never applies an
    // optimisation on its own there.
    CHECK(!h.core.automationPermitted());
    CHECK(!h.core.optimization().policy().automationEnabled);

    CHECK(h.core.setOperatingMode(OperatingMode::Experimental));
    CHECK(h.core.automationPermitted());
    // The consent survived the transition because Experimental can honour it.
    CHECK(h.core.getConfig().enableAutoOptimization);
    CHECK(h.core.optimization().policy().automationEnabled);

    // Revoking the consent stops automatic actuation again, immediately.
    auto config2 = h.core.getConfig();
    config2.enableAutoOptimization = false;
    h.core.setConfig(config2);
    CHECK(!h.core.optimization().policy().automationEnabled);
}

void test_experimentalActionIsGatedAndRolledBack() {
    g_currentTest = "experimental action gated by mode, rolled back on exit";
    Harness h;
    REQUIRE(h.start());

    // The capability exists, but the mode forbids executing it.
    CHECK(!h.core.available(OptimizationFeature::CpuSpriteFastPath));
    CHECK(!h.core.apply(OptimizationFeature::CpuSpriteFastPath));
    CHECK(!h.core.spriteFastPathActive());

    CHECK(h.core.setOperatingMode(OperatingMode::Experimental));

    // Still no consent: the mode grants permission, never the action.
    CHECK(h.core.available(OptimizationFeature::CpuSpriteFastPath));
    CHECK(!h.core.optimization().isApplied(OptimizationFeature::CpuSpriteFastPath));
    CHECK(!h.core.spriteFastPathActive());

    // The player's own switch is what executes it, confirmed by the core.
    auto config = h.core.getConfig();
    config.enableSpriteFastPath = true;
    h.core.setConfig(config);
    CHECK(h.core.optimization().isApplied(OptimizationFeature::CpuSpriteFastPath));
    CHECK(h.core.spriteFastPathActive());

    // Leaving Experimental must roll the runtime change back, not just clear a
    // bookkeeping flag.
    CHECK(h.core.setOperatingMode(OperatingMode::Lightweight));
    CHECK(!h.core.spriteFastPathActive());
    CHECK(!h.core.optimization().isApplied(OptimizationFeature::CpuSpriteFastPath));
    CHECK(!h.core.getConfig().enableSpriteFastPath);
    CHECK(!h.core.available(OptimizationFeature::CpuSpriteFastPath));
}

void test_particleBudgetStaysPlatformLimitedInEveryMode() {
    g_currentTest = "experimental mode does not fabricate a platform capability";
    Harness h;
    REQUIRE(h.start());
    CHECK(h.core.setOperatingMode(OperatingMode::Experimental));

    auto config = h.core.getConfig();
    config.enableParticleBudget = true;
#if defined(__APPLE__)
    // On Apple platforms the hook exists, and consent plus mode execute it.
    h.core.setConfig(config);
    CHECK(h.core.particleBudgetSupported());
    CHECK(h.core.particleBudgetActive());
#else
    // On Android/Windows the binding is inlined, so there is no hook: the mode
    // must not turn a missing capability into a claimed one.
    h.core.setConfig(config);
    CHECK(!h.core.particleBudgetSupported());
    CHECK(!h.core.particleBudgetActive());
    CHECK(!h.core.apply(OptimizationFeature::CpuParticleBudget));
#endif
}

void test_captureIsNeverStartedByAMode() {
    g_currentTest = "no mode starts a benchmark capture";
    Harness h;
    REQUIRE(h.start());

    const OperatingMode modes[] = {OperatingMode::Lightweight,
                                   OperatingMode::Diagnostic,
                                   OperatingMode::Experimental};
    for (OperatingMode mode : modes) {
        h.core.setOperatingMode(mode);
        // Recording is OFF unless the player's explicit recorder consent is on
        // AND a capture was started. Neither is true here.
        CHECK(!h.core.benchmarkCaptureActive());
        CHECK(!h.core.benchmarkRecorder().isRecording());
    }
}

void test_shutdownDoesNotPromoteAMode() {
    g_currentTest = "teardown keeps the selected mode";
    Harness h;
    REQUIRE(h.start());
    CHECK(h.core.setOperatingMode(OperatingMode::Diagnostic));

    h.core.shutdown();
    // The saved selection is a preference, so it survives teardown - but no
    // work runs while the engine is not READY.
    CHECK(h.core.getOperatingMode() == OperatingMode::Diagnostic);
    CHECK(!h.core.positionRescanEnabled());
    CHECK(!h.core.isReady());
}

} // namespace

int main() {
    std::printf("FLEET APEX v0.7.7 - operational mode tests\n\n");

    test_lightweightIsTheDefault();
    test_diagnosticAddsOnlyDiagnostics();
    test_experimentalPermitsButDoesNotEnable();
    test_modeSanitisingAndCycle();
    test_persistedModeNeverPromotesByAccident();
    test_engineDefaultIsLightweight();
    test_modeTransitionsApplyImmediately();
    test_savedAnalysisPreferenceIsNotVetoedButSweepIsGated();
    test_automationNeedsModeAndConsent();
    test_experimentalActionIsGatedAndRolledBack();
    test_particleBudgetStaysPlatformLimitedInEveryMode();
    test_captureIsNeverStartedByAMode();
    test_shutdownDoesNotPromoteAMode();

    std::printf("\n%d checks, %d failure%s\n", g_checks, g_failures,
                g_failures == 1 ? "" : "s");
    return g_failures == 0 ? 0 : 1;
}
