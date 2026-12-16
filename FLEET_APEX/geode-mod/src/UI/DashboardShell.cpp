#include "UI/DashboardShell.h"

#include <cmath>

namespace fleetapex {
namespace ui {

namespace {

const DashboardSectionInfo kSectionInfo[kDashboardSectionCount] = {
    {DashboardSection::Overview, "overview", "OVERVIEW"},
    {DashboardSection::Performance, "performance", "PERFORMANCE"},
    {DashboardSection::Renderer, "renderer", "RENDERER"},
    {DashboardSection::Benchmarks, "benchmarks", "BENCHMARKS"},
    {DashboardSection::Settings, "settings", "SETTINGS"},
    {DashboardSection::AboutHelp, "about", "ABOUT & HELP"},
};

int sectionIndex(DashboardSection section) {
    const int index = static_cast<int>(section);
    if (index < 0 || index >= kDashboardSectionCount) return 0;
    return index;
}

} // namespace

const DashboardSectionInfo& dashboardSectionInfo(DashboardSection section) {
    return kSectionInfo[sectionIndex(section)];
}

const char* dashboardSectionId(DashboardSection section) {
    return dashboardSectionInfo(section).id;
}

const char* dashboardSectionName(DashboardSection section) {
    return dashboardSectionInfo(section).name;
}

DashboardSection sanitiseDashboardSection(int value) {
    if (value < 0 || value >= kDashboardSectionCount) {
        return DashboardSection::Overview;
    }
    return static_cast<DashboardSection>(value);
}

DashboardSection nextDashboardSection(DashboardSection current) {
    const int index = (sectionIndex(current) + 1) % kDashboardSectionCount;
    return static_cast<DashboardSection>(index);
}

DashboardSection previousDashboardSection(DashboardSection current) {
    const int index =
        (sectionIndex(current) + kDashboardSectionCount - 1) % kDashboardSectionCount;
    return static_cast<DashboardSection>(index);
}

int sanitiseShellRefreshHz(int requestedHz) {
    if (requestedHz < kShellDefaultRefreshHz) return kShellDefaultRefreshHz;
    if (requestedHz > kShellMaxRefreshHz) return kShellMaxRefreshHz;
    // Keep the supported steps: 2 and 4 Hz. A value between them snaps to the
    // nearest step, with ties going to the slower rate.
    return (requestedHz - kShellDefaultRefreshHz) * 2 >
                   (kShellMaxRefreshHz - kShellDefaultRefreshHz)
               ? kShellMaxRefreshHz
               : kShellDefaultRefreshHz;
}

RefreshBudget shellRefreshBudget(int requestedHz) {
    RefreshBudget budget;
    budget.hz = sanitiseShellRefreshHz(requestedHz);
    budget.intervalSeconds = 1.0f / static_cast<float>(budget.hz);
    return budget;
}

float touchTargetCocosPoints(float designWidthPoints, float screenWidthPixels,
                             float densityDpi) {
    if (!(designWidthPoints > 0.0f) || !(screenWidthPixels > 0.0f) ||
        !(densityDpi > 0.0f)) {
        return 0.0f;
    }
    const float points = kMinimumTouchDp * (densityDpi / 160.0f) * designWidthPoints /
                         screenWidthPixels;
    if (!std::isfinite(points) || points <= 0.0f) return 0.0f;
    return std::ceil(points);
}

ShellLayout computeShellLayout(const ScreenSpec& spec,
                               float baseControlHeightPoints,
                               float buttonScaleFloor) {
    ShellLayout layout;
    layout.baseControlHeightPoints = baseControlHeightPoints;
    layout.scaleFloor = buttonScaleFloor;
    layout.targetPoints = touchTargetCocosPoints(spec.designWidthPoints,
                                                 static_cast<float>(spec.widthPixels),
                                                 spec.densityDpi);

    if (!(spec.widthPixels > 0) || !(spec.heightPixels > 0) ||
        !(spec.designWidthPoints > 0.0f) || !(spec.densityDpi > 0.0f) ||
        !(baseControlHeightPoints > 0.0f)) {
        layout.fitsUsableArea = false;
        layout.fitReason = "screen description is invalid";
        return layout;
    }

    // Pixels per Cocos point, from the same design-width assumption as the
    // touch target formula.
    const float pixelsPerPoint =
        static_cast<float>(spec.widthPixels) / spec.designWidthPoints;
    const float dpToPoints = (spec.densityDpi / 160.0f) / pixelsPerPoint;

    layout.usableWidthPoints =
        spec.designWidthPoints - (spec.safeInsetLeftDp + spec.safeInsetRightDp) * dpToPoints;
    const float designHeightPoints =
        static_cast<float>(spec.heightPixels) / pixelsPerPoint;
    layout.usableHeightPoints =
        designHeightPoints - (spec.safeInsetTopDp + spec.safeInsetBottomDp) * dpToPoints;

    // Required scale, clamped to the floor. The control never becomes smaller
    // than the target; when the floor forces a larger control, say so.
    const float neededScale = layout.targetPoints / baseControlHeightPoints;
    float scale = neededScale;
    if (buttonScaleFloor > 0.0f && neededScale < buttonScaleFloor) {
        scale = buttonScaleFloor;
        layout.floorClamped = true;
    }
    layout.buttonScale = scale;
    layout.controlHeightPoints = baseControlHeightPoints * scale;
    if (layout.controlHeightPoints < layout.targetPoints) {
        layout.controlHeightPoints = layout.targetPoints;
    }

    if (layout.usableWidthPoints < layout.controlHeightPoints ||
        layout.usableHeightPoints < layout.controlHeightPoints) {
        layout.fitsUsableArea = false;
        layout.fitReason = "touch target does not fit the usable area";
    }
    return layout;
}

DashboardShell makeDashboardShell(int section, bool advancedDiagnostics, int refreshHz) {
    DashboardShell shell;
    shell.active = sanitiseDashboardSection(section);
    shell.advancedDiagnostics = advancedDiagnostics;
    shell.refreshHz = sanitiseShellRefreshHz(refreshHz);
    return shell;
}

DashboardShell moveShellSection(const DashboardShell& shell, int delta) {
    DashboardShell next = shell;
    const int index = sectionIndex(shell.active);
    int moved = (index + delta) % kDashboardSectionCount;
    if (moved < 0) moved += kDashboardSectionCount;
    next.active = static_cast<DashboardSection>(moved);
    return next;
}

} // namespace ui
} // namespace fleetapex
