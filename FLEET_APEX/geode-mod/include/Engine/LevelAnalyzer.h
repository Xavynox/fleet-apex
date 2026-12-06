/**
 * FLEET APEX v0.4 - LevelAnalyzer
 *
 * The "understanding" layer: it describes the *structure* of the level that is
 * currently loaded.
 *
 * ---------------------------------------------------------------------------
 * WHAT THIS SUBSYSTEM DOES AND DOES NOT PRODUCE
 * ---------------------------------------------------------------------------
 * Everything below is derived from object identity and object position, i.e.
 * from level CONTENT. None of it is a measurement of execution time:
 *
 *   objectCount             - number of distinct objects reported by the game
 *   objectDistribution      - histogram over ObjectType
 *   effectDistribution      - histogram over EffectCategory
 *   regions / overallDensity- spatial distribution of those objects
 *   estimatedCost           - a dimensionless STRUCTURAL WEIGHT from the static
 *                             weighting model in estimateObjectCost()
 *   primaryBottleneck       - a structural HINT, not a measured bottleneck
 *
 * `estimatedTotalCost` is NOT milliseconds, `overallDensity` is NOT GPU time and
 * `primaryBottleneck` must never be reported as a measured bottleneck. Only the
 * Profiler measures time; only the BottleneckClassifier interprets measured
 * evidence. See Profiler::FrameMetrics for the measurement contracts.
 *
 * ---------------------------------------------------------------------------
 * SESSION OWNERSHIP
 * ---------------------------------------------------------------------------
 * The analyzer owns level data for exactly one level session. beginLevelScan()
 * starts a session (discarding all previous data and bumping `generation`),
 * endLevelScan() finalises the aggregates, and clear() drops everything. A
 * profile is therefore never shared between levels, and a consumer can detect a
 * stale structural snapshot by comparing `LevelProfile::generation`.
 *
 * ---------------------------------------------------------------------------
 * THREADING
 * ---------------------------------------------------------------------------
 * Not thread-safe, by design: it is mutated from the engine thread during level
 * load and read from the same thread. Do not share an instance across threads.
 */

#ifndef FLEET_APEX_LEVEL_ANALYZER_H
#define FLEET_APEX_LEVEL_ANALYZER_H

#include <cstddef>
#include <cstdint>
#include <map>
#include <string>
#include <unordered_map>
#include <vector>

namespace fleetapex {

class LevelAnalyzer {
public:
    enum class ObjectType {
        PLAYER = 0,
        CUBE = 1,
        SPHERE = 2,
        UFO = 3,
        WALKER = 4,
        SHIP = 5,
        BALL = 8,
        DIAMOND = 13,
        ORB = 17,
        TRIGGER = 99,
        OTHER = 100
    };

    enum class EffectCategory {
        GLOW = 0,
        PARTICLES = 1,
        BACKGROUND = 2,
        FOREGROUND = 3,
        UI_ELEMENT = 4,
        SPAWNER = 5,
        ANIMATOR = 6,
        CONTROLLER = 7,
        NONE = 8
    };

    struct ObjectInfo {
        int32_t objectId = 0;
        ObjectType type = ObjectType::OTHER;
        EffectCategory effectCat = EffectCategory::NONE;
        bool isStatic = false;
        bool isGameplayCritical = true;
        /// Dimensionless structural weight (see estimateObjectCost()). Never a
        /// time measurement and never a unit of CPU or GPU work.
        double estimatedCost = 0.0;
        int32_t x = 0;
        int32_t y = 0;
        int32_t rotation = 0;
        int32_t scale = 100;
        std::string metaData;
    };

    struct RegionInfo {
        int32_t x = 0;
        int32_t y = 0;
        int32_t width = 0;
        int32_t height = 0;
        uint64_t objectCount = 0;
        /// Mean structural weight of the objects in this region.
        double avgCost = 0.0;
        EffectCategory dominantEffect = EffectCategory::NONE;
        bool particleHeavy = false;
        bool glowHeavy = false;
        bool shaderHeavy = false;
    };

    /**
     * Immutable, self-contained structural profile of one level session.
     *
     * Holds no pointers and no references into the analyzer or into Geometry
     * Dash, so a consumer cannot observe a dangling object after a level ends.
     * The reference returned by getProfile() is owned by the analyzer and is
     * only guaranteed to describe the current session until the next mutating
     * call (beginLevelScan / addObject / markAsStatic / endLevelScan / clear).
     */
    struct LevelProfile {
        std::string levelName;
        int32_t levelId = 0;

        /// Analyzer-side session counter. Incremented by beginLevelScan(); lets a
        /// consumer tell "the profile I classified" from "a newer level's
        /// profile" without holding a reference.
        uint64_t generation = 0;

        uint64_t totalObjectCount = 0;
        /// Objects explicitly marked static (see markAsStatic()). Computed from
        /// ObjectInfo::isStatic, never maintained by blind decrements.
        uint64_t staticObjectCount = 0;
        /// totalObjectCount - staticObjectCount, always, so it can never wrap.
        uint64_t dynamicObjectCount = 0;

        std::map<ObjectType, uint64_t> objectDistribution;
        std::map<EffectCategory, uint64_t> effectDistribution;

        /// Occupied spatial buckets, ordered by (gridY, gridX) for determinism.
        std::vector<RegionInfo> regions;

        /// Mean objects per occupied region (objects/region), not a time value.
        double overallDensity = 0.0;
        /// Sum of per-object structural weights. Dimensionless.
        double estimatedTotalCost = 0.0;

        bool hasComplexTriggers = false;
        bool hasSpawners = false;
        bool hasParticleSystems = false;
        bool realtimeGlow = false;

        std::vector<RegionInfo> highCostRegions;
        std::vector<RegionInfo> particleHeavyRegions;
        std::vector<RegionInfo> glowHeavyRegions;

        std::vector<int32_t> staticObjectIds;
        std::vector<std::string> optimizationCandidates;

        /// Structural hint derived from level composition only. It is NOT a
        /// measurement and must never be presented as one.
        std::string primaryBottleneck;

        /// True once endLevelScan() has finalised the aggregates.
        bool scanComplete = false;
        /// True when the region grid exceeded kMaxRegions and later objects were
        /// folded into existing buckets instead of creating new ones.
        bool regionsTruncated = false;
    };

private:
    static ObjectType classifyObjectType(int32_t objectTypeValue);
    static EffectCategory analyzeEffects(const ObjectInfo& obj);
    static bool isObjectStatic(const ObjectInfo& obj);
    static double estimateObjectCost(const ObjectInfo& obj);

    /// Derives staticObjectCount/dynamicObjectCount from the per-object flags by
    /// scanning every stored object. O(objects). It is only called from
    /// endLevelScan(), i.e. off the gameplay path; an object removal adjusts the
    /// maintained static count in O(1) instead (v0.7.6), because a removal is a
    /// live hook and must never cost a level-sized scan.
    void recalcCounters();

    /// Publishes the derived counters from the incrementally maintained static
    /// count in O(1). This is the path used by the per-frame movement sweep: a
    /// moved object that stops being static must not force a full-object scan on
    /// a gameplay frame (v0.7.6), because a level-sized scan per moved object is
    /// exactly the kind of derived work that produced frame-time spikes.
    void publishCounters();

    /// Rebuilds LevelProfile::regions/overallDensity from the maintained
    /// bucket grid. Ordered by (gridY, gridX) so the output is deterministic.
    void rebuildRegionsFromBuckets();

    /// Maintained spatial bucket, keyed by (gridY, gridX). Updated on add, move
    /// and remove, so the grid never needs a full object scan to stay current.
    struct Bucket {
        uint64_t count = 0;
        double cost = 0.0;
        std::map<EffectCategory, uint64_t> effects;
    };

    bool bucketKeyFor(int32_t x, int32_t y, std::pair<int32_t, int32_t>& key) const;
    void addToBuckets(const ObjectInfo& obj);
    void removeFromBuckets(const ObjectInfo& obj);

    /// Bounded static-id index maintenance. staticObjectIds is a membership
    /// list, and a gameplay-frame removal used to erase from it with a linear
    /// std::remove over the whole vector. m_staticIdIndex maps each listed id to
    /// its slot, so removing one is a swap-remove plus one index fix: O(1).
    void addStaticId(int32_t objectId);
    void removeStaticId(int32_t objectId);

    LevelProfile m_profile;
    /// Number of stored objects whose isStatic flag is set, maintained on every
    /// add, remove and staticness change. recalcCounters() re-derives it.
    uint64_t m_staticCount = 0;
    /// Number of recalcCounters() passes, so an audit (and a test) can prove the
    /// gameplay removal path performs none.
    uint64_t m_fullRecounts = 0;
    std::vector<ObjectInfo> m_objects;
    /// objectId -> index into m_objects, so a repeated addObject() for the same
    /// object updates it instead of counting it twice.
    std::unordered_map<int32_t, size_t> m_indexById;
    /// objectId -> index into LevelProfile::staticObjectIds, maintained by
    /// addStaticId()/removeStaticId(). Never rebuilt by a scan on the hot path.
    std::unordered_map<int32_t, size_t> m_staticIdIndex;
    /// Live spatial grid, maintained incrementally on add / move / remove.
    std::map<std::pair<int32_t, int32_t>, Bucket> m_buckets;
    /// True when the published regions no longer describe m_buckets.
    bool m_spatialDirty = false;
    /// True once a bucket was folded instead of created (region cap reached).
    bool m_spatialTruncated = false;
    bool m_analyzed = false;

public:
    /// Side length, in level units, of one spatial bucket.
    static constexpr int32_t kRegionSize = 1000;
    /// Hard cap on occupied buckets, so region memory is bounded independently
    /// of level size.
    static constexpr size_t kMaxRegions = 2048;
    /// Coordinates at or beyond this magnitude are treated as invalid and are
    /// excluded from spatial aggregation (they still count as objects).
    static constexpr int32_t kMaxCoordinate = 10000000;
    /// Mean structural weight above which a region is reported as high cost.
    static constexpr double kHighCostRegionThreshold = 2.0;

    LevelAnalyzer();
    ~LevelAnalyzer();

    /// Start a new level session: discards previous data, bumps generation.
    void beginLevelScan(const std::string& levelName, int32_t levelId);

    /// Record one object. Returns true when it was newly added, false when the
    /// objectId was already known (in which case its position is updated and no
    /// counter is incremented twice).
    bool addObject(int32_t objectId, int32_t x, int32_t y, int32_t objectType,
                   int32_t rotation = 0, int32_t scale = 100,
                   const std::string& metaData = "");

    void addParticleSystem(int32_t objectId, int32_t x, int32_t y);
    void markAsStatic(int32_t objectId);
    void markAsGameplayCritical(int32_t objectId, bool critical = true);

    /// Finalise the aggregates (regions, densities, candidates). Idempotent.
    void endLevelScan();

    void updateObjectPosition(int32_t objectId, int32_t newX, int32_t newY);
    void invalidateStaticCache(int32_t objectId);

    /// Remove an object whose removal was verified by the game. Returns true
    /// only when the id was known, so a repeated removal is a no-op and the
    /// aggregated counts can never be decremented twice.
    bool removeObject(int32_t objectId);

    /// Fold any pending add / move / remove into the published spatial grid.
    /// Returns true when a rebuild happened, false when nothing changed.
    /// O(regions) when it rebuilds, O(1) when it does not.
    bool refreshSpatialDistribution();
    bool isSpatialDistributionDirty() const { return m_spatialDirty; }

    const std::vector<ObjectInfo>& getObjects() const;
    std::vector<ObjectInfo> findStaticObjects() const;
    std::vector<ObjectInfo> findPotentiallyCullable() const;
    std::vector<ObjectInfo> findByEffectCategory(EffectCategory cat) const;
    std::vector<RegionInfo> getHighCostRegions(double threshold) const;

    /// Current structural profile. Owned by the analyzer; see LevelProfile for
    /// the lifetime guarantee. Never retain it across a level transition.
    const LevelProfile& getProfile() const { return m_profile; }
    /// Monotonic analyzer-side session counter.
    uint64_t getGeneration() const { return m_profile.generation; }
    /// True when a scan has been finalised and the profile describes a level.
    bool hasProfile() const { return m_analyzed && m_profile.scanComplete; }
    size_t getObjectCount() const { return m_objects.size(); }

    void clear();
    void reset();
    bool isAnalyzed() const { return m_analyzed; }

    /// Diagnostic: how many full-object counter recounts this session performed.
    /// The removal hot path must not raise it (v0.7.6). Cumulative since the
    /// last beginLevelScan()/clear().
    uint64_t getFullRecountCount() const { return m_fullRecounts; }
};

} // namespace fleetapex

#endif // FLEET_APEX_LEVEL_ANALYZER_H
