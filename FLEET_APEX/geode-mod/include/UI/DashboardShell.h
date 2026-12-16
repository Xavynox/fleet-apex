/**
 * FLEET APEX v0.8 - Phone-first dashboard shell
 *
 * The shell is the navigation, layout and refresh model behind the single
 * dashboard. It has six sections and one shared status/value model. It is kept
 * free of Geode and Cocos2d so every rule can be host-tested:
 *
 *   - six sections in a fixed order, touch-only navigation with wrap-around;
 *   - default refresh 2 Hz, maximum 4 Hz;
 *   - touch target from the directive formula, computed per screen;
 *   - a screen matrix with safe-area insets and a fit report;
 *   - advanced diagnostics off by default.
 *
 * The Geode renderer consumes this model. This file makes no rendering claim.
 */

#ifndef FLEET_APEX_UI_DASHBOARD_SHELL_H
#define FLEET_APEX_UI_DASHBOARD_SHELL_H

#include <string>

namespace fleetapex {
namespace ui {

enum class DashboardSection : int {
    Overview = 0,
    Performance = 1,
    Renderer = 2,
    Benchmarks = 3,
    Settings = 4,
    AboutHelp = 5
};

constexpr int kDashboardSectionCount = 6;

struct DashboardSectionInfo {
    DashboardSection section;
    const char* id;
    const char* name;
};

/// Section metadata in display order.
const DashboardSectionInfo& dashboardSectionInfo(DashboardSection section);
const char* dashboardSectionId(DashboardSection section);
const char* dashboardSectionName(DashboardSection section);

/// Invalid values fall back to Overview, never to a random section.
DashboardSection sanitiseDashboardSection(int value);
/// Touch navigation wraps in both directions, so no dead-end exists.
DashboardSection nextDashboardSection(DashboardSection current);
DashboardSection previousDashboardSection(DashboardSection current);

// --- Refresh budget ---------------------------------------------------------

constexpr int kShellDefaultRefreshHz = 2;
constexpr int kShellMaxRefreshHz = 4;

/// Clamp a requested refresh rate into the supported budget. 8 Hz stays removed.
int sanitiseShellRefreshHz(int requestedHz);

struct RefreshBudget {
    int hz = kShellDefaultRefreshHz;
    float intervalSeconds = 0.5f;
};

RefreshBudget shellRefreshBudget(int requestedHz);

// --- Touch targets and layout ----------------------------------------------

/// Minimum physical touch target from the directive, in density-independent
/// pixels (dp).
constexpr float kMinimumTouchDp = 48.0f;

/// Smallest scale at which a control is still readable and usable. When the
/// computed target would need a smaller scale, the floor wins and the layout
/// reports that the target could not be reached at the requested size.
constexpr float kDefaultButtonScaleFloor = 0.30f;

/// One screen in the test matrix. Insets are in dp and keep controls clear of
/// cutouts and screen edges. `designWidthPoints` is the Cocos design width.
struct ScreenSpec {
    const char* name = "unnamed";
    int widthPixels = 0;
    int heightPixels = 0;
    float densityDpi = 160.0f;
    float designWidthPoints = 0.0f;
    float safeInsetLeftDp = 0.0f;
    float safeInsetRightDp = 0.0f;
    float safeInsetTopDp = 0.0f;
    float safeInsetBottomDp = 0.0f;
};

/// The screen matrix from V0.8_QOL_SPEC.md: M12 landscape, 16:9 phone
/// landscape, small-height phone landscape, tablet landscape and portrait
/// pause menu (entry button only).
constexpr int kDashboardScreenMatrixCount = 5;
const ScreenSpec kDashboardScreenMatrix[kDashboardScreenMatrixCount] = {
    {"M12 landscape", 1600, 720, 320.0f, 480.0f, 32.0f, 0.0f, 0.0f, 0.0f},
    {"16:9 phone landscape", 1280, 720, 320.0f, 480.0f, 0.0f, 0.0f, 0.0f, 0.0f},
    {"small-height phone landscape", 1560, 720, 320.0f, 480.0f, 0.0f, 0.0f, 0.0f, 0.0f},
    {"tablet landscape", 2560, 1600, 320.0f, 480.0f, 0.0f, 0.0f, 0.0f, 0.0f},
    {"portrait pause menu", 720, 1600, 320.0f, 360.0f, 0.0f, 0.0f, 24.0f, 0.0f},
};

/// target_cocos_points = ceil(48 * densityDpi / 160 * designWidthPoints /
/// screenWidthPixels). Returns 0 for an invalid screen description.
float touchTargetCocosPoints(float designWidthPoints, float screenWidthPixels,
                             float densityDpi);

struct ShellLayout {
    /// Raw minimum touch target in Cocos points from the formula.
    float targetPoints = 0.0f;
    /// Base control height the scale applies to, in Cocos points.
    float baseControlHeightPoints = 0.0f;
    /// Scale needed to reach the target, clamped to the scale floor.
    float buttonScale = 0.0f;
    float scaleFloor = kDefaultButtonScaleFloor;
    /// True when the scale floor forces a control larger than the target but
    /// the target is still met; the reason is the floor, not a failure.
    bool floorClamped = false;
    /// Final control height in Cocos points (never below the target).
    float controlHeightPoints = 0.0f;
    /// Usable area after safe-area insets, in Cocos points.
    float usableWidthPoints = 0.0f;
    float usableHeightPoints = 0.0f;
    /// False when a control of the final height cannot fit inside the usable
    /// width or height, or the screen description is invalid.
    bool fitsUsableArea = true;
    /// Short reason when fitsUsableArea is false.
    std::string fitReason;
};

/// Compute the layout for one screen. Deterministic and side-effect free.
ShellLayout computeShellLayout(const ScreenSpec& spec,
                               float baseControlHeightPoints = 20.0f,
                               float buttonScaleFloor = kDefaultButtonScaleFloor);

// --- Shell state ------------------------------------------------------------

/// The shell's persistent view state. The renderer derives every navigation
/// control from this struct; a preference change updates it and never grants
/// consent.
struct DashboardShell {
    DashboardSection active = DashboardSection::Overview;
    bool advancedDiagnostics = false;
    int refreshHz = kShellDefaultRefreshHz;
};

DashboardShell makeDashboardShell(int section, bool advancedDiagnostics, int refreshHz);
/// Move by `delta` sections with wrap-around. A delta of +1 or -1 is one tap.
DashboardShell moveShellSection(const DashboardShell& shell, int delta);

} // namespace ui
} // namespace fleetapex

#endif // FLEET_APEX_UI_DASHBOARD_SHELL_H
