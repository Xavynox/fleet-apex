/**
 * FLEET APEX v0.4 - LevelAnalyzer tests
 *
 * Exercises the REAL production implementation (src/Engine/LevelAnalyzer.cpp).
 *
 * Build and run (from FLEET_APEX/geode-mod):
 *
 *   g++ -std=c++17 -Wall -Wextra -Werror -Iinclude -Iinclude/Engine \
 *       src/Engine/LevelAnalyzer.cpp tests/level_analyzer_tests.cpp \
 *       -o level_analyzer_tests && ./level_analyzer_tests
 */

#include "LevelAnalyzer.h"

#include <cmath>
#include <cstdint>
#include <cstdio>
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

// Precondition guard: on failure it aborts the current test function instead of
// continuing into an out-of-bounds read, so a broken implementation produces a
// clean reported failure rather than undefined behaviour.
#define REQUIRE(cond)                                                        \
    do {                                                                     \
        ++g_checks;                                                          \
        if (!(cond)) {                                                        \
            fail(__FILE__, __LINE__, "required: " #cond);                    \
            return;                                                          \
        }                                                                    \
    } while (0)

#define CHECK_NEAR(actual, expected, tol)                                    \
    do {                                                                     \
        ++g_checks;                                                          \
        const double a_ = (actual);                                          \
        const double e_ = (expected);                                        \
        const double t_ = (tol);                                             \
        if (!(std::fabs(a_ - e_) <= t_)) {                                   \
            char buf_[256];                                                  \
            std::snprintf(buf_, sizeof(buf_),                                \
                "expected %s ~= %.9f (tol %.9f), got %.9f",                  \
                #actual, e_, t_, a_);                                        \
            fail(__FILE__, __LINE__, buf_);                                  \
        }                                                                    \
    } while (0)

using fleetapex::LevelAnalyzer;

constexpr double kTol = 1e-9;

// ---------------------------------------------------------------------------
// 1. Empty level
// ---------------------------------------------------------------------------
void test_emptyLevel() {
    g_currentTest = "empty level";
    LevelAnalyzer a;
    a.beginLevelScan("Empty", 1);
    CHECK(a.getGeneration() == 1);
    CHECK(!a.hasProfile());          // not finalised yet
    CHECK(!a.isAnalyzed());

    a.endLevelScan();
    const auto& p = a.getProfile();
    CHECK(p.totalObjectCount == 0);
    CHECK(p.staticObjectCount == 0);
    CHECK(p.dynamicObjectCount == 0);
    CHECK(p.regions.empty());
    CHECK_NEAR(p.overallDensity, 0.0, kTol);
    CHECK_NEAR(p.estimatedTotalCost, 0.0, kTol);
    CHECK(p.objectDistribution.empty());
    CHECK(p.effectDistribution.empty());
    CHECK(p.scanComplete);
    CHECK(a.hasProfile());
    CHECK(a.isAnalyzed());
    CHECK(p.levelName == "Empty");
    CHECK(p.levelId == 1);
}

// ---------------------------------------------------------------------------
// 2. Single object
// ---------------------------------------------------------------------------
void test_singleObject() {
    g_currentTest = "single object";
    LevelAnalyzer a;
    a.beginLevelScan("One", 2);

    CHECK(a.addObject(7, 100, 200, 99));  // 99 => TRIGGER / CONTROLLER
    CHECK(a.getObjectCount() == 1);
    a.endLevelScan();

    const auto& p = a.getProfile();
    CHECK(p.totalObjectCount == 1);
    CHECK(p.objectDistribution.at(LevelAnalyzer::ObjectType::TRIGGER) == 1);
    CHECK(p.effectDistribution.at(LevelAnalyzer::EffectCategory::CONTROLLER) == 1);
    CHECK(p.hasComplexTriggers);
    REQUIRE(p.regions.size() == 1);
    CHECK(p.regions[0].x == 0);
    CHECK(p.regions[0].y == 0);
    CHECK(p.regions[0].width == LevelAnalyzer::kRegionSize);
    CHECK(p.regions[0].objectCount == 1);
    CHECK_NEAR(p.regions[0].avgCost, 1.0, kTol);
    CHECK_NEAR(p.overallDensity, 1.0, kTol);
    CHECK_NEAR(p.estimatedTotalCost, 1.0, kTol);
    // Structural hint only; never a measured bottleneck.
    CHECK(p.primaryBottleneck == "rendering_operations");

    // The stored object carries the structural weight, not a time value.
    const auto& objects = a.getObjects();
    CHECK(objects.size() == 1);
    CHECK_NEAR(objects[0].estimatedCost, 1.0, kTol);
    CHECK(!objects[0].isStatic);
    CHECK(objects[0].isGameplayCritical);
}

// ---------------------------------------------------------------------------
// 3. Multiple objects and multiple regions
// ---------------------------------------------------------------------------
void test_multipleRegions() {
    g_currentTest = "multiple regions";
    LevelAnalyzer a;
    a.beginLevelScan("Regions", 3);
    a.addObject(0, 0, 0, 1);
    a.addObject(1, 1000, 0, 1);
    a.addObject(2, 0, 1000, 1);
    a.endLevelScan();

    const auto& p = a.getProfile();
    CHECK(p.totalObjectCount == 3);
    REQUIRE(p.regions.size() == 3);
    // Ordered by (gridY, gridX) => (0,0), (0,1)->x=1000, (1,0)->y=1000
    CHECK(p.regions[0].x == 0 && p.regions[0].y == 0);
    CHECK(p.regions[1].x == 1000 && p.regions[1].y == 0);
    CHECK(p.regions[2].x == 0 && p.regions[2].y == 1000);
    CHECK_NEAR(p.overallDensity, 1.0, kTol);

    // Negative coordinates round toward zero consistently and stay grouped.
    LevelAnalyzer b;
    b.beginLevelScan("Neg", 4);
    b.addObject(0, -1500, -2500, 1);
    b.addObject(1, -1499, -2499, 1);
    b.endLevelScan();
    REQUIRE(b.getProfile().regions.size() == 1);
    CHECK(b.getProfile().regions[0].objectCount == 2);
    CHECK(b.getProfile().regions[0].x == -1000);
    CHECK(b.getProfile().regions[0].y == -2000);
}

// ---------------------------------------------------------------------------
// 4. Duplicate insertion must not double count
// ---------------------------------------------------------------------------
void test_duplicateInsertion() {
    g_currentTest = "duplicate insertion";
    LevelAnalyzer a;
    a.beginLevelScan("Dup", 5);

    CHECK(a.addObject(1, 10, 10, 1));       // new
    CHECK(!a.addObject(1, 900, 900, 1));    // duplicate -> update only

    CHECK(a.getObjectCount() == 1);
    CHECK(a.getProfile().totalObjectCount == 1);
    CHECK(a.getProfile().objectDistribution.at(LevelAnalyzer::ObjectType::CUBE) == 1);

    const auto& objects = a.getObjects();
    CHECK(objects.size() == 1);
    CHECK(objects[0].x == 900);   // position refreshed
    CHECK(objects[0].y == 900);

    // A duplicated particle notification is also idempotent.
    a.addParticleSystem(2, 0, 0);
    a.addParticleSystem(2, 0, 0);
    CHECK(a.getProfile().totalObjectCount == 2);
    CHECK(a.getProfile().effectDistribution.at(LevelAnalyzer::EffectCategory::PARTICLES) == 1);

    a.endLevelScan();
    CHECK(a.getProfile().totalObjectCount == 2);
}

// ---------------------------------------------------------------------------
// 5/6. Static and dynamic accounting, idempotent marking, no underflow
// ---------------------------------------------------------------------------
void test_staticAccounting() {
    g_currentTest = "static accounting";
    LevelAnalyzer a;
    a.beginLevelScan("Static", 6);
    a.addObject(0, 0, 0, 1);
    a.addObject(1, 100, 0, 1);
    a.addObject(2, 200, 0, 1);

    CHECK(a.getProfile().staticObjectCount == 0);
    CHECK(a.getProfile().dynamicObjectCount == 0);  // not finalised yet

    a.markAsStatic(1);
    CHECK(a.getProfile().staticObjectCount == 1);
    CHECK(a.getProfile().dynamicObjectCount == 2);

    // Idempotent: a repeated mark must not inflate the static count.
    a.markAsStatic(1);
    CHECK(a.getProfile().staticObjectCount == 1);
    CHECK(a.getProfile().dynamicObjectCount == 2);

    // Unknown object: no effect whatsoever.
    a.markAsStatic(999);
    CHECK(a.getProfile().staticObjectCount == 1);
    CHECK(a.getProfile().dynamicObjectCount == 2);

    a.endLevelScan();
    const auto& p = a.getProfile();
    CHECK(p.totalObjectCount == 3);
    CHECK(p.staticObjectCount == 1);
    CHECK(p.dynamicObjectCount == 2);
    CHECK(p.staticObjectIds.size() == 1);
    CHECK(p.staticObjectIds[0] == 1);
    CHECK(a.findStaticObjects().size() == 1);

    // Moving a static object makes it dynamic again, and the counters stay
    // consistent without any blind decrement.
    a.updateObjectPosition(1, 500, 500);
    CHECK(a.getProfile().staticObjectCount == 0);
    CHECK(a.getProfile().dynamicObjectCount == 3);
}

// ---------------------------------------------------------------------------
// 7. Counter invariants: dynamicObjectCount can never wrap
// ---------------------------------------------------------------------------
void test_counterInvariants() {
    g_currentTest = "counter invariants";
    LevelAnalyzer a;
    a.beginLevelScan("Invariants", 7);

    // Marking every object static, repeatedly, must never push the dynamic
    // counter below zero (the previous implementation decremented a uint64_t).
    for (int32_t i = 0; i < 10; ++i) a.addObject(i, i * 10, 0, 1);
    for (int round = 0; round < 5; ++round) {
        for (int32_t i = 0; i < 10; ++i) a.markAsStatic(i);
    }

    CHECK(a.getProfile().staticObjectCount == 10);
    CHECK(a.getProfile().dynamicObjectCount == 0);
    CHECK(a.getProfile().staticObjectCount <= a.getProfile().totalObjectCount);

    a.endLevelScan();
    CHECK(a.getProfile().staticObjectCount == 10);
    CHECK(a.getProfile().dynamicObjectCount == 0);
    CHECK(a.getProfile().staticObjectCount + a.getProfile().dynamicObjectCount ==
          a.getProfile().totalObjectCount);

    // Invalidating every static mark restores the full dynamic count exactly.
    for (int32_t i = 0; i < 10; ++i) a.invalidateStaticCache(i);
    CHECK(a.getProfile().staticObjectCount == 0);
    CHECK(a.getProfile().dynamicObjectCount == 10);
}

// ---------------------------------------------------------------------------
// 8. Invalid object input
// ---------------------------------------------------------------------------
void test_invalidObjectInput() {
    g_currentTest = "invalid object input";
    LevelAnalyzer a;
    a.beginLevelScan("Invalid", 8);

    // Coordinates outside the documented sane range: still an object, but
    // excluded from spatial aggregation rather than producing a bogus region.
    CHECK(a.addObject(1, 20000000, 0, 1));
    CHECK(a.addObject(2, 0, -20000000, 1));
    CHECK(a.addObject(3, 50, 50, 1));   // valid one

    a.endLevelScan();
    const auto& p = a.getProfile();
    CHECK(p.totalObjectCount == 3);
    REQUIRE(p.regions.size() == 1);
    CHECK(p.regions[0].objectCount == 1);
    CHECK(p.regionsTruncated == false);

    // Unknown ids are rejected safely by the mutators.
    a.markAsGameplayCritical(4242, false);
    a.updateObjectPosition(4242, 0, 0);
    a.invalidateStaticCache(4242);
    CHECK(a.getObjectCount() == 3);
}

// ---------------------------------------------------------------------------
// 9. Reset
// ---------------------------------------------------------------------------
void test_reset() {
    g_currentTest = "reset";
    LevelAnalyzer a;
    a.beginLevelScan("Reset", 9);
    a.addObject(1, 0, 0, 1);
    a.endLevelScan();
    CHECK(a.hasProfile());

    a.clear();
    CHECK(!a.hasProfile());
    CHECK(!a.isAnalyzed());
    CHECK(a.getObjectCount() == 0);
    CHECK(a.getProfile().totalObjectCount == 0);
    CHECK(a.getProfile().regions.empty());
    CHECK(a.getObjects().empty());
    // Generation is the session identity and is not reissued by clear().
    CHECK(a.getGeneration() == 1);

    a.reset();
    CHECK(!a.hasProfile());
    CHECK(a.getObjectCount() == 0);
}

// ---------------------------------------------------------------------------
// 10. Session transition
// ---------------------------------------------------------------------------
void test_sessionTransition() {
    g_currentTest = "session transition";
    LevelAnalyzer a;
    a.beginLevelScan("First", 100);
    a.addObject(1, 0, 0, 1);
    a.addObject(2, 10, 0, 1);
    a.endLevelScan();
    CHECK(a.getProfile().totalObjectCount == 2);
    CHECK(a.getGeneration() == 1);

    a.beginLevelScan("Second", 200);
    CHECK(a.getGeneration() == 2);
    CHECK(!a.hasProfile());
    CHECK(a.getObjectCount() == 0);

    const auto& p = a.getProfile();
    CHECK(p.totalObjectCount == 0);
    CHECK(p.regions.empty());
    CHECK(p.levelName == "Second");
    CHECK(p.levelId == 200);
    CHECK(!p.scanComplete);

    a.addObject(1, 0, 0, 1);
    a.endLevelScan();
    // The new level starts with independent state; no First data survives.
    CHECK(a.getProfile().totalObjectCount == 1);
    CHECK(a.getProfile().levelName == "Second");
}

// ---------------------------------------------------------------------------
// 11. Profile accessor correctness
// ---------------------------------------------------------------------------
void test_profileAccessor() {
    g_currentTest = "profile accessor";
    LevelAnalyzer a;
    a.beginLevelScan("Accessor", 11);
    a.addObject(0, 0, 0, 500, 0, 100, "glow");   // OTHER with glow metadata
    a.addObject(1, 2000, 0, 500);
    a.endLevelScan();

    const auto& p = a.getProfile();
    CHECK(p.levelName == "Accessor");
    CHECK(p.levelId == 11);
    CHECK(p.generation == a.getGeneration());
    CHECK_NEAR(p.estimatedTotalCost, 4.0, kTol);  // 3.0 glow + 1.0 plain

    // Glow object is heavier and makes its region glow-heavy.
    REQUIRE(p.glowHeavyRegions.size() == 1);
    REQUIRE(p.highCostRegions.size() == 1);
    CHECK_NEAR(p.highCostRegions[0].avgCost, 3.0, kTol);
    CHECK(p.regions.size() == 2);

    // getHighCostRegions() reports from the same aggregated data.
    CHECK(a.getHighCostRegions(2.0).size() == 1);
    CHECK(a.getHighCostRegions(100.0).empty());

    // The profile contains no pointer into the analyzer or the game.
    CHECK(p.staticObjectIds.empty());
}

// ---------------------------------------------------------------------------
// 12. Bounded region memory under adversarial input
// ---------------------------------------------------------------------------
void test_regionBounds() {
    g_currentTest = "region bounds";
    LevelAnalyzer a;
    a.beginLevelScan("Huge", 12);
    for (int32_t i = 0; i < 2100; ++i) {
        a.addObject(i, i * LevelAnalyzer::kRegionSize, 0, 1);
    }
    a.endLevelScan();

    const auto& p = a.getProfile();
    CHECK(p.totalObjectCount == 2100);
    CHECK(p.regions.size() == LevelAnalyzer::kMaxRegions);
    CHECK(p.regions.size() <= LevelAnalyzer::kMaxRegions);
    CHECK(p.regionsTruncated);   // honest flag, not a silent truncation
}

// ---------------------------------------------------------------------------
// 13. Object removal support is explicitly absent
// ---------------------------------------------------------------------------
void test_noRemovalSupport() {
    g_currentTest = "no removal support";
    LevelAnalyzer a;
    a.beginLevelScan("NoRemoval", 13);
    a.addObject(1, 0, 0, 1);
    a.addObject(2, 100, 0, 1);
    a.endLevelScan();
    CHECK(a.getObjectCount() == 2);

    // There is no removal API and no removal callback: the only way an object
    // leaves the profile is a session reset. Documented, not pretended.
    a.clear();
    CHECK(a.getObjectCount() == 0);
    CHECK(a.getProfile().totalObjectCount == 0);
}

// ---------------------------------------------------------------------------
// A duplicate notification that changes the classification moves the histograms
// ---------------------------------------------------------------------------
void test_duplicateReclassification() {
    g_currentTest = "duplicate reclassification";

    LevelAnalyzer a;
    a.beginLevelScan("Dup", 7);

    CHECK(a.addObject(1, 0, 0, 1));     // CUBE / UI_ELEMENT
    CHECK(!a.addObject(1, 0, 0, 99));   // same id -> TRIGGER / CONTROLLER

    const auto& p = a.getProfile();
    CHECK(p.totalObjectCount == 1);
    // The object is a trigger now. Counting the old CUBE/UI_ELEMENT entry as
    // well would make the distributions disagree with the stored objects, and
    // endLevelScan() would miss the complex-trigger fact.
    CHECK(p.objectDistribution.count(LevelAnalyzer::ObjectType::CUBE) == 0);
    CHECK(p.objectDistribution.at(LevelAnalyzer::ObjectType::TRIGGER) == 1);
    CHECK(p.effectDistribution.count(LevelAnalyzer::EffectCategory::UI_ELEMENT) == 0);
    CHECK(p.effectDistribution.at(LevelAnalyzer::EffectCategory::CONTROLLER) == 1);

    a.endLevelScan();
    CHECK(a.getProfile().hasComplexTriggers);
    CHECK(!a.getProfile().hasParticleSystems);
}

// ---------------------------------------------------------------------------
// A live session addition keeps the published static/dynamic counters true
// ---------------------------------------------------------------------------
void test_liveSessionCounterConsistency() {
    g_currentTest = "live session counter consistency";
    LevelAnalyzer a;
    a.beginLevelScan("Live", 21);
    a.addObject(1, 0, 0, 1);
    a.endLevelScan();

    const auto& p = a.getProfile();
    CHECK(p.totalObjectCount == 1);
    CHECK(p.staticObjectCount == 0);
    CHECK(p.dynamicObjectCount == 1);

    // An object spawned during the active session is part of the published
    // profile. Before, only totalObjectCount moved, so the dashboard showed
    // two objects but only one accounted for as static or dynamic.
    a.addObject(2, 100, 0, 1);
    CHECK(p.totalObjectCount == 2);
    CHECK(p.dynamicObjectCount == 2);
    CHECK(p.staticObjectCount + p.dynamicObjectCount == p.totalObjectCount);

    // A live reclassification that changes staticness moves the counters too.
    CHECK(a.addObject(3, 200, 0, 100));      // OTHER, no effect -> dynamic
    a.markAsGameplayCritical(3, false);      // structurally static now
    CHECK(p.staticObjectCount == 1);
    CHECK(p.staticObjectCount + p.dynamicObjectCount == p.totalObjectCount);

    CHECK(!a.addObject(3, 200, 0, 100, 0, 100, "particle"));   // dynamic again
    CHECK(p.staticObjectCount == 0);
    CHECK(p.dynamicObjectCount == 3);
    CHECK(p.staticObjectCount + p.dynamicObjectCount == p.totalObjectCount);

    // A particle system added after the scan is dynamic.
    a.addParticleSystem(4, 0, 0);
    CHECK(p.totalObjectCount == 4);
    CHECK(p.dynamicObjectCount == 4);
    CHECK(p.staticObjectCount + p.dynamicObjectCount == p.totalObjectCount);
}

// ---------------------------------------------------------------------------
// v0.7.6: the position sweep must not cost a full-object scan per moved object.
// The static counter is maintained incrementally, so the derived counts stay
// exact while a gameplay-frame sweep moves objects through the analyzer.
// ---------------------------------------------------------------------------
void test_movementKeepsCountersExact() {
    g_currentTest = "movement keeps counters exact";

    LevelAnalyzer a;
    a.beginLevelScan("Move", 22);
    constexpr int kObjects = 500;
    for (int i = 0; i < kObjects; ++i) {
        a.addObject(i + 1, i * 10, 0, 100);
        a.markAsStatic(i + 1);
    }
    a.endLevelScan();

    const auto& p = a.getProfile();
    CHECK(p.totalObjectCount == kObjects);
    CHECK(p.staticObjectCount == kObjects);
    CHECK(p.dynamicObjectCount == 0);

    // One bounded slice of the sweep: each moved object leaves the static
    // population, and no counter needs a full-object rescan to stay correct.
    for (int i = 0; i < 100; ++i) a.updateObjectPosition(i + 1, 50 + i, 60);
    CHECK(p.staticObjectCount == kObjects - 100);
    CHECK(p.dynamicObjectCount == 100);
    CHECK(p.staticObjectCount + p.dynamicObjectCount == p.totalObjectCount);

    // Repeating the same position is a no-op: the counters cannot drift.
    for (int i = 0; i < 100; ++i) a.updateObjectPosition(i + 1, 50 + i, 60);
    CHECK(p.staticObjectCount == kObjects - 100);

    // A static object invalidated twice is decremented once.
    a.invalidateStaticCache(200);
    a.invalidateStaticCache(200);
    CHECK(p.staticObjectCount == kObjects - 101);

    // Removal keeps the invariants for a static and a dynamic object.
    a.removeObject(201);
    CHECK(p.staticObjectCount == kObjects - 102);
    CHECK(p.staticObjectCount + p.dynamicObjectCount == p.totalObjectCount);
    a.removeObject(1);
    CHECK(p.dynamicObjectCount == 100);
    CHECK(p.staticObjectCount + p.dynamicObjectCount == p.totalObjectCount);

    // A new scan starts from zero, so nothing carries over from this session.
    a.beginLevelScan("Move", 23);
    CHECK(a.getProfile().staticObjectCount == 0);
    CHECK(a.getProfile().dynamicObjectCount == 0);
    CHECK(a.getProfile().totalObjectCount == 0);
}

// ---------------------------------------------------------------------------
// v0.7.6: object removal is a LIVE gameplay hook (GJBaseGameLayer::
// destroyObject). Removing an object must keep the counters, histograms and
// membership list exact WITHOUT a full-object recount, which was the remaining
// level-sized scan on the gameplay path.
// ---------------------------------------------------------------------------
void test_removalHotPath() {
    g_currentTest = "removal hot path";

    LevelAnalyzer a;
    a.beginLevelScan("Remove", 24);
    a.addObject(1, 0, 0, 100);      // OTHER, no effect -> marked static below
    a.markAsStatic(1);
    a.addObject(2, 100, 0, 1);      // CUBE -> UI_ELEMENT, gameplay critical
    a.endLevelScan();

    const auto& p = a.getProfile();
    CHECK(p.totalObjectCount == 2);
    CHECK(p.staticObjectCount == 1);
    CHECK(p.dynamicObjectCount == 1);
    REQUIRE(p.staticObjectIds.size() == 1);
    CHECK(p.staticObjectIds[0] == 1);
    CHECK(p.objectDistribution.at(LevelAnalyzer::ObjectType::OTHER) == 1);
    CHECK(p.objectDistribution.at(LevelAnalyzer::ObjectType::CUBE) == 1);
    CHECK(p.effectDistribution.at(LevelAnalyzer::EffectCategory::NONE) == 1);
    CHECK(p.effectDistribution.at(LevelAnalyzer::EffectCategory::UI_ELEMENT) == 1);

    // The scan finalisation is the last permitted full recount.
    const uint64_t scansAfterLoad = a.getFullRecountCount();
    CHECK(scansAfterLoad > 0);

    // --- removing a static object -----------------------------------------
    CHECK(a.removeObject(1));
    CHECK(p.totalObjectCount == 1);
    CHECK(p.staticObjectCount == 0);
    CHECK(p.dynamicObjectCount == 1);
    CHECK(p.staticObjectIds.empty());
    CHECK(p.objectDistribution.count(LevelAnalyzer::ObjectType::OTHER) == 0);
    CHECK(p.objectDistribution.at(LevelAnalyzer::ObjectType::CUBE) == 1);
    CHECK(p.effectDistribution.count(LevelAnalyzer::EffectCategory::NONE) == 0);
    CHECK(p.effectDistribution.at(LevelAnalyzer::EffectCategory::UI_ELEMENT) == 1);
    // No full-object recount happened on the removal path.
    CHECK(a.getFullRecountCount() == scansAfterLoad);

    // --- unknown id and duplicate removal are no-ops -----------------------
    CHECK(!a.removeObject(4242));
    CHECK(!a.removeObject(1));
    CHECK(p.totalObjectCount == 1);
    CHECK(p.staticObjectCount == 0);
    CHECK(p.dynamicObjectCount == 1);
    CHECK(a.getFullRecountCount() == scansAfterLoad);

    // --- removing the dynamic object ---------------------------------------
    CHECK(a.removeObject(2));
    CHECK(p.totalObjectCount == 0);
    CHECK(p.staticObjectCount == 0);
    CHECK(p.dynamicObjectCount == 0);
    CHECK(p.objectDistribution.empty());
    CHECK(p.effectDistribution.empty());
    CHECK(a.getFullRecountCount() == scansAfterLoad);
}

// ---------------------------------------------------------------------------
// Several removals in one gameplay frame: swap-removal must keep the static-id
// membership list, the counters and the spatial grid consistent.
// ---------------------------------------------------------------------------
void test_removalKeepsMembershipAndGrid() {
    g_currentTest = "removal keeps membership and grid";

    LevelAnalyzer a;
    a.beginLevelScan("RemoveMany", 25);
    for (int32_t id = 11; id <= 16; ++id) {
        a.addObject(id, id * 10, 0, 100);   // OTHER, effect NONE
    }
    for (int32_t id = 11; id <= 14; ++id) a.markAsStatic(id);
    a.endLevelScan();

    const auto& p = a.getProfile();
    REQUIRE(p.totalObjectCount == 6);
    CHECK(p.staticObjectCount == 4);
    CHECK(p.dynamicObjectCount == 2);
    REQUIRE(p.staticObjectIds.size() == 4);

    const uint64_t baseline = a.getFullRecountCount();

    auto listed = [&p](int32_t id) {
        uint64_t count = 0;
        for (const int32_t listedId : p.staticObjectIds) {
            if (listedId == id) ++count;
        }
        return count;
    };

    // Swap-removal from the middle of the list: the entry that moves into the
    // hole must remain findable, and the removed id must be gone.
    CHECK(a.removeObject(12));
    CHECK(p.totalObjectCount == 5);
    CHECK(p.staticObjectCount == 3);
    CHECK(p.dynamicObjectCount == 2);
    CHECK(p.staticObjectIds.size() == 3);
    CHECK(listed(12) == 0);
    CHECK(listed(11) == 1);
    CHECK(listed(13) == 1);
    CHECK(listed(14) == 1);

    // Multiple removals in one frame (a spawner can destroy several objects).
    CHECK(a.removeObject(11));
    CHECK(a.removeObject(13));
    CHECK(p.totalObjectCount == 3);
    CHECK(p.staticObjectCount == 1);
    CHECK(p.dynamicObjectCount == 2);
    REQUIRE(p.staticObjectIds.size() == 1);
    CHECK(p.staticObjectIds[0] == 14);

    // Removing a dynamic object must not touch the static count.
    CHECK(a.removeObject(15));
    CHECK(p.totalObjectCount == 2);
    CHECK(p.staticObjectCount == 1);
    CHECK(p.dynamicObjectCount == 1);

    // Re-adding a removed id counts it once, as a dynamic object.
    CHECK(a.addObject(12, 500, 0, 1));
    CHECK(p.totalObjectCount == 3);
    CHECK(p.staticObjectCount == 1);
    CHECK(p.dynamicObjectCount == 2);
    CHECK(listed(12) == 0);
    CHECK(p.objectDistribution.at(LevelAnalyzer::ObjectType::CUBE) == 1);

    // Spatial-bucket consistency: folding the maintained grid yields exactly
    // the objects still stored.
    a.refreshSpatialDistribution();
    uint64_t bucketed = 0;
    for (const auto& region : p.regions) bucketed += region.objectCount;
    CHECK(bucketed == p.totalObjectCount);
    CHECK(p.regionsTruncated == false);
    CHECK(a.getFullRecountCount() == baseline);

    // Removing everything leaves no membership, no objects and an empty grid.
    CHECK(a.removeObject(14));
    CHECK(a.removeObject(16));
    CHECK(a.removeObject(12));
    CHECK(p.totalObjectCount == 0);
    CHECK(p.staticObjectIds.empty());
    CHECK(p.objectDistribution.empty());
    a.refreshSpatialDistribution();
    CHECK(p.regions.empty());
    CHECK(p.overallDensity == 0.0);
    CHECK(a.getFullRecountCount() == baseline);
}

} // namespace

int main() {
    std::printf("FLEET APEX LevelAnalyzer tests\n");

    test_emptyLevel();
    test_singleObject();
    test_multipleRegions();
    test_duplicateInsertion();
    test_duplicateReclassification();
    test_staticAccounting();
    test_counterInvariants();
    test_invalidObjectInput();
    test_reset();
    test_sessionTransition();
    test_profileAccessor();
    test_regionBounds();
    test_noRemovalSupport();
    test_liveSessionCounterConsistency();
    test_movementKeepsCountersExact();
    test_removalHotPath();
    test_removalKeepsMembershipAndGrid();

    std::printf("checks: %d, failures: %d\n", g_checks, g_failures);
    if (g_failures != 0) {
        std::printf("RESULT: FAILED\n");
        return 1;
    }
    std::printf("RESULT: PASSED\n");
    return 0;
}
