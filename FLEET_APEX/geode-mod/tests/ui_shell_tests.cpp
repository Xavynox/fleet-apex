/**
 * FLEET APEX v0.8 - Dashboard shell, shared status and shared value tests
 *
 * Exercises the REAL DashboardShell, FeatureStatus and MetricValue code:
 * six-section touch navigation, refresh budget, touch-target formula, the
 * screen matrix layout, the five status labels and the ACTIVE/consent rules.
 *
 * What this proves: host model rules and layout arithmetic.
 * What this does NOT prove: rendered pixels, touch delivery, readability on a
 * phone or any device measurement.
 */

#include "UI/DashboardShell.h"
#include "UI/FeatureStatus.h"
#include "UI/MetricValue.h"
#include "UI/UIPreferences.h"

#include <cmath>
#include <cstdio>
#include <string>

using namespace fleetapex;
using namespace fleetapex::ui;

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

#define CHECK_EQ_INT(actual, expected)                                       \
    do {                                                                     \
        ++g_checks;                                                          \
        const long long a_ = static_cast<long long>(actual);                 \
        const long long e_ = static_cast<long long>(expected);               \
        if (a_ != e_) {                                                      \
            char msg_[128];                                                  \
            std::snprintf(msg_, sizeof(msg_), "expected %lld, got %lld",     \
                          e_, a_);                                           \
            fail(__FILE__, __LINE__, msg_);                                  \
        }                                                                    \
    } while (0)

#define CHECK_EQ_STR(actual, expected)                                       \
    do {                                                                     \
        ++g_checks;                                                          \
        const std::string a_ = (actual);                                     \
        const std::string e_ = (expected);                                   \
        if (a_ != e_) {                                                      \
            fail(__FILE__, __LINE__, "expected '" + e_ + "', got '" + a_ + "'"); \
        }                                                                    \
    } while (0)

void test_sixSectionsAndNavigation() {
    g_currentTest = "six sections and navigation";
    CHECK_EQ_INT(kDashboardSectionCount, 6);
    CHECK_EQ_INT(kDashboardSectionCount, kPreferenceDashboardSectionCount);
    CHECK_EQ_INT(static_cast<int>(DashboardSection::Overview), 0);
    CHECK_EQ_INT(static_cast<int>(DashboardSection::Performance), 1);
    CHECK_EQ_INT(static_cast<int>(DashboardSection::Renderer), 2);
    CHECK_EQ_INT(static_cast<int>(DashboardSection::Benchmarks), 3);
    CHECK_EQ_INT(static_cast<int>(DashboardSection::Settings), 4);
    CHECK_EQ_INT(static_cast<int>(DashboardSection::AboutHelp), 5);

    CHECK_EQ_STR(dashboardSectionId(DashboardSection::Overview), "overview");
    CHECK_EQ_STR(dashboardSectionId(DashboardSection::Performance), "performance");
    CHECK_EQ_STR(dashboardSectionId(DashboardSection::Renderer), "renderer");
    CHECK_EQ_STR(dashboardSectionId(DashboardSection::Benchmarks), "benchmarks");
    CHECK_EQ_STR(dashboardSectionId(DashboardSection::Settings), "settings");
    CHECK_EQ_STR(dashboardSectionId(DashboardSection::AboutHelp), "about");
    CHECK_EQ_STR(dashboardSectionName(DashboardSection::AboutHelp), "ABOUT & HELP");

    // Invalid section values fall back to Overview, never a random section.
    CHECK(sanitiseDashboardSection(-3) == DashboardSection::Overview);
    CHECK(sanitiseDashboardSection(99) == DashboardSection::Overview);
    CHECK(sanitiseDashboardSection(2) == DashboardSection::Renderer);

    // Touch navigation wraps in both directions.
    CHECK(nextDashboardSection(DashboardSection::Overview) == DashboardSection::Performance);
    CHECK(nextDashboardSection(DashboardSection::AboutHelp) == DashboardSection::Overview);
    CHECK(previousDashboardSection(DashboardSection::Overview) ==
          DashboardSection::AboutHelp);
    CHECK(previousDashboardSection(DashboardSection::Renderer) ==
          DashboardSection::Performance);

    DashboardShell shell = makeDashboardShell(5, false, 2);
    shell = moveShellSection(shell, 1);
    CHECK(shell.active == DashboardSection::Overview);
    shell = moveShellSection(shell, -1);
    CHECK(shell.active == DashboardSection::AboutHelp);
    shell = moveShellSection(shell, -100);
    CHECK(static_cast<int>(shell.active) >= 0 &&
          static_cast<int>(shell.active) < kDashboardSectionCount);

    // Invalid state is sanitised.
    const DashboardShell bad = makeDashboardShell(42, true, 8);
    CHECK(bad.active == DashboardSection::Overview);
    CHECK(bad.advancedDiagnostics);
    CHECK_EQ_INT(bad.refreshHz, kShellMaxRefreshHz);

    // Fresh preferences start on Overview with advanced diagnostics off.
    const Preferences fresh = defaultPreferences(false);
    CHECK_EQ_INT(fresh.dashboardSection, 0);
    CHECK(!fresh.advancedDiagnostics);
}

void test_refreshBudget() {
    g_currentTest = "refresh budget";
    CHECK_EQ_INT(kShellDefaultRefreshHz, 2);
    CHECK_EQ_INT(kShellMaxRefreshHz, 4);
    CHECK_EQ_INT(sanitiseShellRefreshHz(0), 2);
    CHECK_EQ_INT(sanitiseShellRefreshHz(1), 2);
    CHECK_EQ_INT(sanitiseShellRefreshHz(2), 2);
    CHECK_EQ_INT(sanitiseShellRefreshHz(3), 2);
    CHECK_EQ_INT(sanitiseShellRefreshHz(4), 4);
    // 8 Hz stays removed; anything faster is clamped to the maximum.
    CHECK_EQ_INT(sanitiseShellRefreshHz(8), 4);
    CHECK_EQ_INT(sanitiseShellRefreshHz(60), 4);

    CHECK(std::fabs(shellRefreshBudget(2).intervalSeconds - 0.5f) < 0.001f);
    CHECK(std::fabs(shellRefreshBudget(8).intervalSeconds - 0.25f) < 0.001f);
}

void test_touchTargetFormula() {
    g_currentTest = "touch target formula";
    // Formula: ceil(48 * dpi / 160 * designWidth / screenWidthPixels).
    CHECK(std::fabs(touchTargetCocosPoints(480.0f, 1600.0f, 320.0f) - 29.0f) < 0.001f);
    CHECK(std::fabs(touchTargetCocosPoints(480.0f, 1280.0f, 320.0f) - 36.0f) < 0.001f);
    CHECK(std::fabs(touchTargetCocosPoints(480.0f, 1560.0f, 320.0f) - 30.0f) < 0.001f);
    CHECK(std::fabs(touchTargetCocosPoints(480.0f, 2560.0f, 320.0f) - 18.0f) < 0.001f);
    CHECK(std::fabs(touchTargetCocosPoints(360.0f, 720.0f, 320.0f) - 48.0f) < 0.001f);
    // Invalid inputs produce no invented target.
    CHECK_EQ_INT(touchTargetCocosPoints(0.0f, 1600.0f, 320.0f), 0);
    CHECK_EQ_INT(touchTargetCocosPoints(480.0f, 0.0f, 320.0f), 0);
    CHECK_EQ_INT(touchTargetCocosPoints(480.0f, 1600.0f, 0.0f), 0);
}

void test_screenMatrixLayout() {
    g_currentTest = "screen matrix layout";
    const float expectedTargets[kDashboardScreenMatrixCount] = {29.0f, 36.0f, 30.0f, 18.0f,
                                                                48.0f};
    for (int i = 0; i < kDashboardScreenMatrixCount; ++i) {
        const ScreenSpec& spec = kDashboardScreenMatrix[i];
        const ShellLayout layout = computeShellLayout(spec);
        CHECK(std::fabs(layout.targetPoints - expectedTargets[i]) < 0.001f);
        CHECK(layout.controlHeightPoints >= layout.targetPoints - 0.001f);
        CHECK(layout.fitsUsableArea);
        CHECK(layout.fitReason.empty());
        CHECK(layout.usableWidthPoints > 0.0f);
        CHECK(layout.usableHeightPoints > 0.0f);
        CHECK(layout.buttonScale >= layout.scaleFloor - 0.0001f);
    }

    // M12 landscape has a left cutout inset: usable width is reduced, not full.
    const ShellLayout m12 = computeShellLayout(kDashboardScreenMatrix[0]);
    const ShellLayout noInset = computeShellLayout(kDashboardScreenMatrix[1]);
    CHECK(m12.usableWidthPoints < 480.0f);
    CHECK(m12.usableWidthPoints > 0.0f);
    CHECK(noInset.usableWidthPoints > m12.usableWidthPoints);
    CHECK(std::fabs(m12.usableWidthPoints - 460.8f) < 0.01f);

    // A large base control hits the scale floor; the floor wins and is reported,
    // and the control is never smaller than the target.
    const ShellLayout floorLayout = computeShellLayout(kDashboardScreenMatrix[0], 200.0f);
    CHECK(floorLayout.floorClamped);
    CHECK(std::fabs(floorLayout.buttonScale - kDefaultButtonScaleFloor) < 0.0001f);
    CHECK(floorLayout.controlHeightPoints >= floorLayout.targetPoints);

    // A screen whose usable area cannot hold the target reports why.
    ScreenSpec tiny;
    tiny.name = "tiny";
    tiny.widthPixels = 100;
    tiny.heightPixels = 100;
    tiny.densityDpi = 320.0f;
    tiny.designWidthPoints = 100.0f;
    tiny.safeInsetLeftDp = 30.0f;
    tiny.safeInsetRightDp = 30.0f;
    const ShellLayout tinyLayout = computeShellLayout(tiny);
    CHECK(!tinyLayout.fitsUsableArea);
    CHECK(!tinyLayout.fitReason.empty());

    const ScreenSpec invalid;
    const ShellLayout invalidLayout = computeShellLayout(invalid);
    CHECK(!invalidLayout.fitsUsableArea);
    CHECK(!invalidLayout.fitReason.empty());
    CHECK_EQ_INT(invalidLayout.targetPoints, 0);
}

void test_sharedFeatureStatus() {
    g_currentTest = "shared feature status";
    CHECK_EQ_INT(kFeatureStateCount, 5);
    CHECK_EQ_STR(featureStateLabel(FeatureState::Active), "ACTIVE");
    CHECK_EQ_STR(featureStateLabel(FeatureState::Available), "AVAILABLE");
    CHECK_EQ_STR(featureStateLabel(FeatureState::Disabled), "DISABLED");
    CHECK_EQ_STR(featureStateLabel(FeatureState::Unavailable), "UNAVAILABLE");
    CHECK_EQ_STR(featureStateLabel(FeatureState::NeedsConsent), "NEEDS CONSENT");

    // AVAILABLE is never shown as ACTIVE.
    CHECK(std::string(featureStateLabel(FeatureState::Available)) !=
          std::string(featureStateLabel(FeatureState::Active)));
    CHECK(std::string(featureStateName(FeatureState::Available)) !=
          std::string(featureStateName(FeatureState::Active)));

    // ACTIVE requires runtime confirmation, not a saved preference.
    FeatureStatus claimed;
    claimed.state = FeatureState::Active;
    claimed.reason = "saved preference says on";
    claimed.runtimeConfirmed = false;
    const FeatureStatus corrected = normaliseFeatureStatus(claimed);
    CHECK(corrected.state == FeatureState::Unavailable);
    CHECK(!corrected.reason.empty());
    CHECK(confirmedActiveStatus(false, "claimed").state == FeatureState::Unavailable);
    const FeatureStatus active = confirmedActiveStatus(true, "executor confirmed");
    CHECK(active.state == FeatureState::Active);
    CHECK(featureValueState(active.state) == ValueState::Measured);

    // Capability mapping covers all five states and always has a reason for a
    // refused or missing state.
    const FeatureStatus applied =
        featureStatusFromCapability(true, true, true, true, false, "confirmed");
    CHECK(applied.state == FeatureState::Active);
    const FeatureStatus notImplemented =
        featureStatusFromCapability(false, true, true, false, false, "no code path");
    CHECK(notImplemented.state == FeatureState::Unavailable);
    const FeatureStatus notExecutable =
        featureStatusFromCapability(true, true, false, false, false, "no runtime path");
    CHECK(notExecutable.state == FeatureState::Unavailable);
    const FeatureStatus blocked =
        featureStatusFromCapability(true, false, true, false, false, "blocked by policy");
    CHECK(blocked.state == FeatureState::Disabled);
    CHECK_EQ_STR(blocked.reason, "blocked by policy");
    // A profile offers the feature but never grants consent.
    const FeatureStatus offered =
        featureStatusFromCapability(true, true, true, false, true, "consent required");
    CHECK(offered.state == FeatureState::NeedsConsent);
    CHECK(offered.state != FeatureState::Active);
    const FeatureStatus available =
        featureStatusFromCapability(true, true, true, false, false, "ready");
    CHECK(available.state == FeatureState::Available);

    // Particle budget status: every branch has a label and a reason where
    // refused or missing.
    const FeatureStatus unsupported =
        particleBudgetFeatureStatus(false, false, false, false, "not on Android");
    CHECK(unsupported.state == FeatureState::Unavailable);
    CHECK_EQ_STR(unsupported.reason, "not on Android");
    const FeatureStatus offer =
        particleBudgetFeatureStatus(true, false, false, true, "supported");
    CHECK(offer.state == FeatureState::NeedsConsent);
    CHECK(!offer.reason.empty());
    const FeatureStatus consented =
        particleBudgetFeatureStatus(true, false, true, false, "supported");
    CHECK(consented.state == FeatureState::Disabled);
    CHECK(!consented.reason.empty());
    const FeatureStatus budgetActive =
        particleBudgetFeatureStatus(true, true, true, false, "supported");
    CHECK(budgetActive.state == FeatureState::Active);
    CHECK(budgetActive.runtimeConfirmed);
    const FeatureStatus budgetAvailable =
        particleBudgetFeatureStatus(true, false, false, false, "supported");
    CHECK(budgetAvailable.state == FeatureState::Available);
    CHECK(!budgetAvailable.reason.empty());

    // The shared value type keeps text, state and reason together.
    const MetricValue missing = unavailableMetricValue("no source");
    CHECK_EQ_STR(missing.text, "UNAVAILABLE");
    CHECK(missing.text != "0");
    CHECK(missing.state == ValueState::Unavailable);
    CHECK_EQ_STR(missing.reason, "no source");
    const MetricValue measured = measuredMetricValue("16.67 ms", "frame window");
    CHECK(measured.state == ValueState::Measured);
    CHECK_EQ_STR(measured.text, "16.67 ms");
    const MetricValue fromStatus = featureStatusValue(offered);
    CHECK_EQ_STR(fromStatus.text, "NEEDS CONSENT");
    CHECK_EQ_STR(fromStatus.reason, offered.reason);
}

} // namespace

int main() {
    std::printf("FLEET APEX dashboard shell tests\n");
    test_sixSectionsAndNavigation();
    test_refreshBudget();
    test_touchTargetFormula();
    test_screenMatrixLayout();
    test_sharedFeatureStatus();

    std::printf("checks: %d, failures: %d\n", g_checks, g_failures);
    if (g_failures != 0) {
        std::printf("RESULT: FAILED\n");
        return 1;
    }
    std::printf("RESULT: PASSED\n");
    return 0;
}
