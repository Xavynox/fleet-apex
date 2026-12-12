#include "LevelAnalyzer.h"

#include <algorithm>
#include <cmath>
#include <utility>

namespace fleetapex {

namespace {

    bool isUsableCoordinate(int32_t v) {
        return v > -LevelAnalyzer::kMaxCoordinate && v < LevelAnalyzer::kMaxCoordinate;
    }

    /// Decrements a histogram entry and drops the key at zero, so an aggregate
    /// can never be reported as a negative or as an exhausted category.
    template <typename Key>
    void decrementHistogram(std::map<Key, uint64_t>& histogram, const Key& key) {
        const auto it = histogram.find(key);
        if (it == histogram.end()) return;
        if (it->second > 0) {
            --it->second;
            if (it->second == 0) histogram.erase(it);
        }
    }
}

LevelAnalyzer::LevelAnalyzer() {
    m_profile = LevelProfile();
    // Small initial reservation: levels are large, but eagerly reserving for the
    // worst case would cost several megabytes at mod load for no benefit. Growth
    // is amortised and happens during level load, never on a frame.
    m_objects.reserve(256);
    m_indexById.reserve(256);
}

LevelAnalyzer::~LevelAnalyzer() = default;

LevelAnalyzer::ObjectType LevelAnalyzer::classifyObjectType(int32_t objectTypeValue) {
    switch (objectTypeValue) {
        case 0: return ObjectType::PLAYER;
        case 1: return ObjectType::CUBE;
        case 2: return ObjectType::SPHERE;
        case 3: return ObjectType::UFO;
        case 4: return ObjectType::WALKER;
        case 5: return ObjectType::SHIP;
        case 8: return ObjectType::BALL;
        case 13: return ObjectType::DIAMOND;
        case 17: return ObjectType::ORB;
        case 99: return ObjectType::TRIGGER;
        default: return ObjectType::OTHER;
    }
}

LevelAnalyzer::EffectCategory LevelAnalyzer::analyzeEffects(const ObjectInfo& obj) {
    switch (obj.type) {
        case ObjectType::CUBE:
        case ObjectType::SPHERE:
        case ObjectType::UFO:
        case ObjectType::SHIP:
        case ObjectType::BALL:
        case ObjectType::DIAMOND:
        case ObjectType::ORB:
            return EffectCategory::UI_ELEMENT;
        case ObjectType::TRIGGER:
            return EffectCategory::CONTROLLER;
        case ObjectType::OTHER:
            if (obj.metaData.find("glow") != std::string::npos) {
                return EffectCategory::GLOW;
            }
            if (obj.metaData.find("particle") != std::string::npos) {
                return EffectCategory::PARTICLES;
            }
            return EffectCategory::NONE;
        default:
            return EffectCategory::NONE;
    }
}

bool LevelAnalyzer::isObjectStatic(const ObjectInfo& obj) {
    if (obj.isGameplayCritical) return false;
    if (obj.effectCat == EffectCategory::PARTICLES) return false;
    if (obj.effectCat == EffectCategory::SPAWNER) return false;
    if (obj.effectCat == EffectCategory::ANIMATOR) return false;
    return true;
}

double LevelAnalyzer::estimateObjectCost(const ObjectInfo& obj) {
    // Static structural weighting model. The result is a dimensionless weight,
    // not a duration: nothing here is measured against a clock.
    double baseCost = 1.0;

    if (obj.effectCat == EffectCategory::GLOW) baseCost += 2.0;
    if (obj.effectCat == EffectCategory::PARTICLES) baseCost += 3.0;
    if (obj.effectCat == EffectCategory::BACKGROUND) baseCost += 0.5;
    if (obj.effectCat == EffectCategory::FOREGROUND) baseCost += 1.5;

    const double scaleFactor = obj.scale / 100.0;
    baseCost *= std::max(0.5, scaleFactor);

    return baseCost;
}

// ---------------------------------------------------------------------------
// Spatial bucket maintenance (add / move / remove, never a full rescan)
// ---------------------------------------------------------------------------

bool LevelAnalyzer::bucketKeyFor(int32_t x, int32_t y,
                                std::pair<int32_t, int32_t>& key) const {
    if (!isUsableCoordinate(x) || !isUsableCoordinate(y)) {
        return false;   // invalid coordinate: not part of spatial aggregation
    }
    key = std::make_pair(y / kRegionSize, x / kRegionSize);
    return true;
}

void LevelAnalyzer::addToBuckets(const ObjectInfo& obj) {
    std::pair<int32_t, int32_t> key;
    if (!bucketKeyFor(obj.x, obj.y, key)) return;

    auto it = m_buckets.find(key);
    if (it == m_buckets.end()) {
        if (m_buckets.size() >= kMaxRegions) {
            // Hard cap reached: fold nothing and say so. The profile must never
            // claim a complete grid it does not hold.
            m_spatialTruncated = true;
            return;
        }
        it = m_buckets.emplace(key, Bucket()).first;
    }

    ++it->second.count;
    it->second.cost += obj.estimatedCost;
    ++it->second.effects[obj.effectCat];
    m_spatialDirty = true;
}

void LevelAnalyzer::removeFromBuckets(const ObjectInfo& obj) {
    std::pair<int32_t, int32_t> key;
    if (!bucketKeyFor(obj.x, obj.y, key)) return;

    auto it = m_buckets.find(key);
    if (it == m_buckets.end()) return;

    if (it->second.count > 0) --it->second.count;
    it->second.cost -= obj.estimatedCost;
    if (it->second.cost < 0.0) it->second.cost = 0.0;   // float cancellation guard
    decrementHistogram(it->second.effects, obj.effectCat);

    if (it->second.count == 0) m_buckets.erase(it);
    m_spatialDirty = true;
}

void LevelAnalyzer::addStaticId(int32_t objectId) {
    if (m_staticIdIndex.find(objectId) != m_staticIdIndex.end()) return;
    // Same hard bound endLevelScan() applies, so the list cannot grow without
    // limit and the profile does not claim a complete membership it truncates.
    if (m_profile.staticObjectIds.size() >= kMaxRegions) return;
    m_staticIdIndex.emplace(objectId, m_profile.staticObjectIds.size());
    m_profile.staticObjectIds.push_back(objectId);
}

void LevelAnalyzer::removeStaticId(int32_t objectId) {
    const auto it = m_staticIdIndex.find(objectId);
    if (it == m_staticIdIndex.end()) return;   // not listed: nothing to remove

    const size_t index = it->second;
    const size_t last = m_profile.staticObjectIds.size() - 1;
    if (index != last) {
        // Swap-remove: move the last entry into this slot and repair its index.
        m_profile.staticObjectIds[index] = m_profile.staticObjectIds[last];
        m_staticIdIndex[m_profile.staticObjectIds[index]] = index;
    }
    m_profile.staticObjectIds.pop_back();
    m_staticIdIndex.erase(objectId);
}

void LevelAnalyzer::rebuildRegionsFromBuckets() {
    m_profile.regions.clear();
    m_profile.highCostRegions.clear();
    m_profile.particleHeavyRegions.clear();
    m_profile.glowHeavyRegions.clear();
    m_profile.overallDensity = 0.0;
    m_profile.regionsTruncated = m_spatialTruncated;

    m_profile.regions.reserve(m_buckets.size());
    uint64_t bucketedObjects = 0;

    // std::map iterates keys in order, so the region list is deterministic.
    for (const auto& entry : m_buckets) {
        const int32_t gridY = entry.first.first;
        const int32_t gridX = entry.first.second;
        const Bucket& bucket = entry.second;
        if (bucket.count == 0) continue;

        RegionInfo region;
        region.x = gridX * kRegionSize;
        region.y = gridY * kRegionSize;
        region.width = kRegionSize;
        region.height = kRegionSize;
        region.objectCount = bucket.count;
        region.avgCost = bucket.cost / static_cast<double>(bucket.count);

        // Deterministic dominant effect: the lowest-valued category wins ties.
        uint64_t bestCount = 0;
        for (const auto& effect : bucket.effects) {
            if (effect.second > bestCount) {
                bestCount = effect.second;
                region.dominantEffect = effect.first;
            }
        }

        const auto findCount = [&bucket](EffectCategory cat) -> uint64_t {
            const auto it = bucket.effects.find(cat);
            return it == bucket.effects.end() ? 0 : it->second;
        };
        // Documented threshold: a region is "heavy" in an effect when at least a
        // quarter of its objects carry that effect.
        region.particleHeavy =
            findCount(EffectCategory::PARTICLES) * 4 >= bucket.count && bucket.count > 0;
        region.glowHeavy =
            findCount(EffectCategory::GLOW) * 4 >= bucket.count && bucket.count > 0;
        region.shaderHeavy = region.particleHeavy || region.glowHeavy;

        if (region.avgCost > kHighCostRegionThreshold) {
            m_profile.highCostRegions.push_back(region);
        }
        if (region.particleHeavy) m_profile.particleHeavyRegions.push_back(region);
        if (region.glowHeavy) m_profile.glowHeavyRegions.push_back(region);

        bucketedObjects += bucket.count;
        m_profile.regions.push_back(region);
    }

    if (!m_profile.regions.empty()) {
        // Mean objects per occupied bucket (objects/region), not a time value.
        m_profile.overallDensity =
            static_cast<double>(bucketedObjects) / static_cast<double>(m_profile.regions.size());
    }

    // Sum of the per-object structural weights. Explicitly not a duration.
    double totalCost = 0.0;
    for (const auto& obj : m_objects) totalCost += obj.estimatedCost;
    m_profile.estimatedTotalCost = totalCost;

    m_spatialDirty = false;
}

bool LevelAnalyzer::refreshSpatialDistribution() {
    if (!m_spatialDirty) return false;
    rebuildRegionsFromBuckets();
    return true;
}

// ---------------------------------------------------------------------------
// Session lifecycle
// ---------------------------------------------------------------------------

void LevelAnalyzer::beginLevelScan(const std::string& levelName, int32_t levelId) {
    const uint64_t generation = m_profile.generation + 1;
    m_profile = LevelProfile();
    m_profile.generation = generation;
    m_profile.levelName = levelName;
    m_profile.levelId = levelId;
    m_staticCount = 0;
    m_fullRecounts = 0;
    m_objects.clear();
    m_indexById.clear();
    m_staticIdIndex.clear();
    m_buckets.clear();
    m_spatialDirty = false;
    m_spatialTruncated = false;
    m_analyzed = false;
}

bool LevelAnalyzer::addObject(int32_t objectId, int32_t x, int32_t y, int32_t objectType,
                              int32_t rotation, int32_t scale, const std::string& metaData) {
    const auto existing = m_indexById.find(objectId);
    if (existing != m_indexById.end()) {
        // Repeated notification for an object we already counted: refresh the
        // mutable properties, never the aggregates. This is the guard that keeps
        // a duplicated object event from inflating totalObjectCount.
        ObjectInfo& obj = m_objects[existing->second];
        removeFromBuckets(obj);

        const ObjectType previousType = obj.type;
        const EffectCategory previousEffect = obj.effectCat;
        const bool wasStatic = obj.isStatic;

        obj.x = x;
        obj.y = y;
        obj.rotation = rotation;
        obj.scale = scale;
        if (!metaData.empty()) obj.metaData = metaData;
        obj.type = classifyObjectType(objectType);
        // metaData must be assigned before effect analysis, which inspects it.
        obj.effectCat = analyzeEffects(obj);
        obj.estimatedCost = estimateObjectCost(obj);
        obj.isStatic = isObjectStatic(obj);
        // Keep the O(1) static counter in step with the reclassification, so the
        // published counters never need a full-object scan to be correct.
        if (obj.isStatic != wasStatic) {
            if (obj.isStatic) {
                ++m_staticCount;
            } else if (m_staticCount > 0) {
                --m_staticCount;
            }
        }

        // A published profile must keep describing the objects it holds. A
        // reclassification that changes staticness moves the derived counters
        // with it; totalObjectCount already covers this same object.
        if (m_profile.scanComplete && obj.isStatic != wasStatic) {
            if (obj.isStatic) {
                addStaticId(obj.objectId);
            } else {
                removeStaticId(obj.objectId);
            }
            publishCounters();
        }

        // The published histograms describe the objects that are stored, so a
        // changed classification moves its entry. Leaving the previous type
        // and effect counted would make objectDistribution /
        // effectDistribution disagree with the stored objects, and would skew
        // the structural hint that endLevelScan() derives from them.
        if (obj.type != previousType) {
            decrementHistogram(m_profile.objectDistribution, previousType);
            ++m_profile.objectDistribution[obj.type];
        }
        if (obj.effectCat != previousEffect) {
            decrementHistogram(m_profile.effectDistribution, previousEffect);
            ++m_profile.effectDistribution[obj.effectCat];
        }

        addToBuckets(obj);
        return false;
    }

    ObjectInfo obj;
    obj.objectId = objectId;
    obj.x = x;
    obj.y = y;
    obj.rotation = rotation;
    obj.scale = scale;
    obj.type = classifyObjectType(objectType);
    // metaData must be assigned before effect analysis, which inspects it.
    obj.metaData = metaData;
    obj.effectCat = analyzeEffects(obj);
    obj.isStatic = isObjectStatic(obj);
    obj.estimatedCost = estimateObjectCost(obj);

    m_indexById.emplace(objectId, m_objects.size());
    m_objects.push_back(obj);
    if (obj.isStatic) ++m_staticCount;

    m_profile.totalObjectCount = m_objects.size();
    m_profile.objectDistribution[obj.type]++;
    m_profile.effectDistribution[obj.effectCat]++;

    // An object spawned during the active session still belongs to the
    // published profile: total, static and dynamic must agree, otherwise the
    // dashboard reports more objects than it accounts for. The static-id
    // membership list is maintained with it, so it never disagrees either.
    if (m_profile.scanComplete) {
        if (obj.isStatic) addStaticId(objectId);
        publishCounters();
    }

    addToBuckets(m_objects.back());
    return true;
}

void LevelAnalyzer::addParticleSystem(int32_t objectId, int32_t x, int32_t y) {
    if (m_indexById.find(objectId) != m_indexById.end()) {
        return;  // already counted; do not double-count the same effect source
    }

    ObjectInfo obj;
    obj.objectId = objectId;
    obj.x = x;
    obj.y = y;
    obj.type = ObjectType::OTHER;
    obj.effectCat = EffectCategory::PARTICLES;
    obj.isStatic = false;
    obj.isGameplayCritical = false;
    obj.estimatedCost = estimateObjectCost(obj);

    m_indexById.emplace(objectId, m_objects.size());
    m_objects.push_back(obj);

    m_profile.totalObjectCount = m_objects.size();
    m_profile.objectDistribution[ObjectType::OTHER]++;
    m_profile.effectDistribution[EffectCategory::PARTICLES]++;
    m_profile.hasParticleSystems = true;

    // A particle system is dynamic, so only the derived dynamic count moves.
    if (m_profile.scanComplete) {
        m_profile.dynamicObjectCount =
            m_profile.totalObjectCount - m_profile.staticObjectCount;
    }

    addToBuckets(m_objects.back());
}

bool LevelAnalyzer::removeObject(int32_t objectId) {
    const auto it = m_indexById.find(objectId);
    if (it == m_indexById.end()) return false;   // unknown or already removed

    const size_t index = it->second;
    // Read the stored object IN PLACE. A removal is a live gameplay hook, so
    // copying an ObjectInfo here would also copy its metadata string for no
    // reason; every value below is read before the swap-removal rewrites the
    // slot.
    const ObjectInfo& removed = m_objects[index];
    removeFromBuckets(removed);

    // Aggregates are decremented with guards, so no histogram can underflow.
    decrementHistogram(m_profile.objectDistribution, removed.type);
    decrementHistogram(m_profile.effectDistribution, removed.effectCat);
    const bool wasStatic = removed.isStatic;

    const size_t last = m_objects.size() - 1;
    if (index != last) {
        // Swap-removal keeps the vector dense, so `removed` is no longer valid
        // after this block: every read of it happens above.
        m_objects[index] = std::move(m_objects[last]);
        m_indexById[m_objects[index].objectId] = index;
    }
    m_objects.pop_back();
    m_indexById.erase(objectId);

    // v0.7.6: the maintained static count is adjusted in O(1). The previous
    // revision called recalcCounters() here - a full-object scan on a live
    // GJBaseGameLayer::destroyObject() call - which is exactly the derived work
    // this release removes from the gameplay path.
    if (wasStatic && m_staticCount > 0) --m_staticCount;
    publishCounters();

    // No removed object may remain listed as static content. Swap-removal by
    // index, so this is O(1) instead of a linear std::remove over the list.
    removeStaticId(objectId);

    m_spatialDirty = true;
    return true;
}

void LevelAnalyzer::markAsStatic(int32_t objectId) {
    const auto it = m_indexById.find(objectId);
    if (it == m_indexById.end()) {
        // Unknown object: nothing to mark, and definitely nothing to decrement.
        return;
    }

    ObjectInfo& obj = m_objects[it->second];
    if (obj.isStatic) {
        return;  // idempotent: a repeated mark must not count the object twice
    }
    obj.isStatic = true;
    ++m_staticCount;
    publishCounters();
    // Keep the published membership list in step with the flag, so a static
    // object marked after the scan can be found there too.
    if (m_profile.scanComplete) addStaticId(objectId);
}

void LevelAnalyzer::markAsGameplayCritical(int32_t objectId, bool critical) {
    const auto it = m_indexById.find(objectId);
    if (it == m_indexById.end()) return;

    ObjectInfo& obj = m_objects[it->second];
    if (obj.isGameplayCritical == critical) return;
    obj.isGameplayCritical = critical;
    // A static object that becomes gameplay-critical is dynamic again.
    const bool wasStatic = obj.isStatic;
    obj.isStatic = isObjectStatic(obj);
    if (obj.isStatic != wasStatic) {
        if (obj.isStatic) {
            ++m_staticCount;
        } else if (m_staticCount > 0) {
            --m_staticCount;
        }
        if (m_profile.scanComplete) {
            if (obj.isStatic) {
                addStaticId(objectId);
            } else {
                removeStaticId(objectId);
            }
        }
    }
    publishCounters();
}

void LevelAnalyzer::recalcCounters() {
    ++m_fullRecounts;
    uint64_t staticCount = 0;
    for (const auto& obj : m_objects) {
        if (obj.isStatic) ++staticCount;
    }
    m_staticCount = staticCount;   // resynchronise the incremental counter
    publishCounters();
}

void LevelAnalyzer::publishCounters() {
    // Derived, never decremented in place beyond the maintained flags: the
    // static count can never exceed the number of objects actually stored, so the
    // subtraction below cannot underflow an unsigned type.
    m_profile.totalObjectCount = m_objects.size();
    m_profile.staticObjectCount = std::min<uint64_t>(m_staticCount, m_profile.totalObjectCount);
    m_profile.dynamicObjectCount = m_profile.totalObjectCount - m_profile.staticObjectCount;
}

void LevelAnalyzer::endLevelScan() {
    recalcCounters();

    m_profile.optimizationCandidates.clear();
    m_profile.staticObjectIds.clear();
    m_staticIdIndex.clear();

    for (const auto& obj : m_objects) {
        if (obj.isStatic) addStaticId(obj.objectId);
    }

    const auto glowIt = m_profile.effectDistribution.find(EffectCategory::GLOW);
    const uint64_t glowCount = glowIt == m_profile.effectDistribution.end() ? 0 : glowIt->second;
    const auto particleIt = m_profile.effectDistribution.find(EffectCategory::PARTICLES);
    const uint64_t particleCount =
        particleIt == m_profile.effectDistribution.end() ? 0 : particleIt->second;
    const auto controllerIt = m_profile.effectDistribution.find(EffectCategory::CONTROLLER);
    const uint64_t controllerCount =
        controllerIt == m_profile.effectDistribution.end() ? 0 : controllerIt->second;

    m_profile.hasParticleSystems = particleCount > 0;
    m_profile.hasComplexTriggers = controllerCount > 0;
    m_profile.realtimeGlow = glowCount > 10;

    if (glowCount > 10) m_profile.optimizationCandidates.push_back("glow");
    if (particleCount > 50) m_profile.optimizationCandidates.push_back("particles");
    if (m_profile.totalObjectCount > 1000) m_profile.optimizationCandidates.push_back("batching");

    // Fold every add recorded during the scan into the published grid.
    m_spatialDirty = true;
    rebuildRegionsFromBuckets();

    if (m_profile.particleHeavyRegions.size() > 3) {
        m_profile.primaryBottleneck = "particle_rendering";
    } else if (m_profile.glowHeavyRegions.size() > 3) {
        m_profile.primaryBottleneck = "glow";
    } else if (m_profile.overallDensity > 50) {
        m_profile.primaryBottleneck = "shader_workload";
    } else {
        m_profile.primaryBottleneck = "rendering_operations";
    }

    m_profile.scanComplete = true;
    m_analyzed = true;
}

void LevelAnalyzer::updateObjectPosition(int32_t objectId, int32_t newX, int32_t newY) {
    const auto it = m_indexById.find(objectId);
    if (it == m_indexById.end()) return;

    ObjectInfo& obj = m_objects[it->second];
    if (obj.x == newX && obj.y == newY) return;   // no movement: nothing to redo

    // Move the bucket contribution only when the cell actually changes.
    std::pair<int32_t, int32_t> before;
    std::pair<int32_t, int32_t> after;
    const bool hadBucket = bucketKeyFor(obj.x, obj.y, before);
    const bool hasBucket = bucketKeyFor(newX, newY, after);
    if (hadBucket && (!hasBucket || before != after)) {
        removeFromBuckets(obj);
    }

    obj.x = newX;
    obj.y = newY;

    if (hasBucket && (!hadBucket || before != after)) {
        addToBuckets(obj);
    }

    // A moved object is no longer treated as static. The static counter is
    // adjusted in O(1): v0.7.5 Beta 2 called recalcCounters() here, which is a
    // full-object scan per moved object, so the first position sweep after a
    // level start or restart could spend O(objects x slice) work inside a single
    // gameplay frame on a large level.
    if (obj.isStatic) {
        obj.isStatic = false;
        if (m_staticCount > 0) --m_staticCount;
        publishCounters();
        removeStaticId(objectId);
    }
}

void LevelAnalyzer::invalidateStaticCache(int32_t objectId) {
    const auto it = m_indexById.find(objectId);
    if (it == m_indexById.end()) return;

    ObjectInfo& obj = m_objects[it->second];
    if (obj.isStatic) {
        obj.isStatic = false;
        if (m_staticCount > 0) --m_staticCount;
        publishCounters();
        removeStaticId(objectId);
    }
}

const std::vector<LevelAnalyzer::ObjectInfo>& LevelAnalyzer::getObjects() const {
    return m_objects;
}

std::vector<LevelAnalyzer::ObjectInfo> LevelAnalyzer::findStaticObjects() const {
    std::vector<ObjectInfo> result;
    for (const auto& obj : m_objects) {
        if (obj.isStatic) result.push_back(obj);
    }
    return result;
}

std::vector<LevelAnalyzer::ObjectInfo> LevelAnalyzer::findPotentiallyCullable() const {
    std::vector<ObjectInfo> result;
    for (const auto& obj : m_objects) {
        if (!obj.isGameplayCritical && obj.effectCat != EffectCategory::PARTICLES) {
            result.push_back(obj);
        }
    }
    return result;
}

std::vector<LevelAnalyzer::ObjectInfo> LevelAnalyzer::findByEffectCategory(EffectCategory cat) const {
    std::vector<ObjectInfo> result;
    for (const auto& obj : m_objects) {
        if (obj.effectCat == cat) result.push_back(obj);
    }
    return result;
}

std::vector<LevelAnalyzer::RegionInfo> LevelAnalyzer::getHighCostRegions(double threshold) const {
    std::vector<RegionInfo> result;
    for (const auto& region : m_profile.regions) {
        if (region.avgCost > threshold) result.push_back(region);
    }
    return result;
}

void LevelAnalyzer::clear() {
    const uint64_t generation = m_profile.generation;
    m_profile = LevelProfile();
    m_profile.generation = generation;
    m_staticCount = 0;
    m_fullRecounts = 0;
    m_objects.clear();
    m_indexById.clear();
    m_staticIdIndex.clear();
    m_buckets.clear();
    m_spatialDirty = false;
    m_spatialTruncated = false;
    m_analyzed = false;
}

void LevelAnalyzer::reset() {
    clear();
}

} // namespace fleetapex
