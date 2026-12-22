#include "GroupManager.hpp"
#include "Renderer.hpp"
#include "glm/ext/matrix_transform.hpp"
#include <Geode/binding/EffectGameObject.hpp>
#include <Geode/binding/GameObject.hpp>
#include "../profiler.hpp"
#include <optional>
#include <string>

using namespace geode::prelude;

static std::optional<GroupID> getTargetGroupIdOfTransformingTrigger(GameObject* object) {
    switch (object->m_objectID) {
    case MOVE_TRIGGER_ID:
    case ROTATE_TRIGGER_ID:
    case FOLLOW_TRIGGER_ID:
        return ((EffectGameObject*)object)->m_targetGroupID;
    }
    return std::nullopt;
}

static std::optional<GroupID> getTargetGroupIdOfVisibilityTrigger(GameObject* object) {
    switch (object->m_objectID) {
    case ALPHA_TRIGGER_ID:
    case TOGGLE_TRIGGER_ID:
    case TOGGLE_ORB_ID:
        return ((EffectGameObject*)object)->m_targetGroupID;
    }
    return std::nullopt;
}

GroupCombination::GroupCombination(std::array<GroupID, 10>* groupIds, i32 count) {
    i32 i = 0;
    for (; i < count; i++)
        ids[i] = groupIds->at(i);
    for (; i < 10; i++)
        ids[i] = 0;
    this->count = count;
    if (count < 2)
        return;
    std::sort(ids.data(), &ids[count]);
}

GroupCombination::GroupCombination(std::vector<GroupID> groupIds) {
    count = groupIds.size();
    std::copy(groupIds.begin(), groupIds.end(), ids.begin());
    std::fill(ids.begin() + count, ids.end(), 0);
    std::sort(ids.begin(), ids.begin() + count);
}

void GroupCombination::removeGroupIdsNotInSet(const std::set<GroupID> maskSet) {
    for (i32 i = 0; i < count; i++) {
        if (!maskSet.contains(ids[i]))
            ids[i] = 0;
    }

    i32 newCount = 0;
    i32 srcI = 0, dstI = 0;
    for (; srcI < count; srcI++) {
        if (ids[srcI] != 0) {
            ids[dstI++] = ids[srcI];
            newCount++;
        }
    }
    count = newCount;
}

void GroupManager::initGroupCombinations(u32 count) {
    groupCombinationCount = count;
    groupStatesSize = count;
    groupStates = new GroupCombinationState[count]();
    isGroupToggledOn.assign(count, true);
}

void GroupManager::updateGroupStateBuffer() {
    PROFILER_SCOPE("GroupManager::updateGroupStateBuffer");
    
    updateAlphaValues();
    updatePulseEntries();

    groupStateBuffer->flush(0, groupStateBuffer->getSize());
}

void GroupManager::storeGroupStates(StoredGroupStates& storage) {
    storage.groupStates.resize(groupCombinationCount);
    std::memcpy(storage.groupStates.data(), groupStates, getGroupStateBufferSize());

    storage.isGroupToggledOn.resize(isGroupToggledOn.size());
    std::copy(isGroupToggledOn.begin(), isGroupToggledOn.end(), storage.isGroupToggledOn.begin());
}

void GroupManager::restoreGroupStates(StoredGroupStates& storage) {
    usize numToCopy = std::min<usize>(storage.groupStates.size(), groupCombinationCount);
    std::memcpy(groupStates, storage.groupStates.data(), numToCopy * sizeof(GroupCombinationState));

    std::copy(storage.isGroupToggledOn.begin(), storage.isGroupToggledOn.end(), isGroupToggledOn.begin());
}

void GroupManager::storeCheckpoint(CheckpointObject* checkpoint) {
    auto& groupStates = storedCheckpointGroupStates[checkpoint];
    storeGroupStates(groupStates);
}

void GroupManager::restoreCheckpoint(CheckpointObject* checkpoint) {
    if (!storedCheckpointGroupStates.contains(checkpoint))
        return;

    auto& groupStates = storedCheckpointGroupStates[checkpoint];
    restoreGroupStates(groupStates);
}

void GroupManager::removeCheckpoint(CheckpointObject* checkpoint) {
    storedCheckpointGroupStates.erase(checkpoint);
}

void GroupManager::moveGroup(GroupID groupId, float deltaX, float deltaY) {
    if (groupId > maxGroupId)
        return;

    const auto& combIndicies = groupCombinationIndiciesPerGroupId[groupId];

    for (auto combIdx : combIndicies) {
        groupStates[combIdx].moveOffset.x += deltaX;
        groupStates[combIdx].moveOffset.y += deltaY;
    }
}

void GroupManager::rotateGroup(GroupID groupId, float angle, bool lockObjectRotation, glm::vec2 center) {
    if (groupId > maxGroupId)
        return;

    const auto& combIndicies = groupCombinationIndiciesPerGroupId[groupId];

    for (auto combIdx : combIndicies) {
        groupStates[combIdx].rotateAngle.x = angle;
        groupStates[combIdx].rotateAngle.y = lockObjectRotation ? 1.0f : 0.0f;
    }
}

void GroupManager::scaleGroup(GroupID groupId, glm::vec2 scale, bool lockObjectScale, glm::vec2 center) {
    if (groupId > maxGroupId)
        return;

    const auto& combIndicies = groupCombinationIndiciesPerGroupId[groupId];

    for (auto combIdx : combIndicies) {
        groupStates[combIdx].scaleOffset.x = scale.x;
        groupStates[combIdx].scaleOffset.y = scale.y;
    }
}

GroupCombinationIndex GroupManager::getGroupCombinationIndexForObject(GameObject* object) {
    auto comb = GroupCombination(object);

    auto it = groupCombinationIndicies.find(comb);
    assert(it != groupCombinationIndicies.end());
    return it->second;
}

GroupCombinationIndex GroupManager::getTransformCombinationIndexForObject(GameObject* object) {
    auto comb = GroupCombination(object);
    comb.removeGroupIdsNotInSet(transformGroupIds);

    auto it = transformCombinationIndicies.find(comb);
    assert(it != transformCombinationIndicies.end());

    return it->second;
}

void GroupManager::fetchVanilaRotateGroups() {
    auto* renderer = &this->renderer;
    auto layer = renderer->getPlayLayer();

    vanillaRotateGroups.resize(std::max(layer->m_staticGroups.size(), layer->m_optimizedGroups.size()));

    for (GroupID id = 1; id <= maxGroupId; id++) {
        CCArray* group = layer->getGroup(id);
        if (!group) continue;

        auto& dstGroup = vanillaRotateGroups[id];

        for (auto object : CCArrayExt<GameObject*, false>(group)) {
            if (!object) continue;

            if (object->m_objectType != GameObjectType::Decoration || object->m_objectID == KEYFRAME_OBJECT_ID)
                dstGroup.insert(object);
        }
    }

    for (GroupID id = 1; id < vanillaRotateGroups.size(); id++) {
        GameObject* mainObject = layer->tryGetMainObject(id);
        if (mainObject) {
            for (usize i = 0; i < mainObject->m_groupCount; i++)
                vanillaRotateGroups[mainObject->m_groups->at(i)].insert(mainObject);
        }
    }
}

void GroupManager::updateAlphaValues() {
    // Simplified alpha update implementation
}

void GroupManager::updatePulseEntries() {
    // Simplified pulse entry implementation
}

void GroupManager::pulseEntryBufferEnsureSize(usize size) {
    if (pulseEntryBuffer && pulseEntryBuffer->getSize() >= size)
        return;

    pulseEntryBuffer = nullptr;

    usize newSize = (size / 4096 + 1) * 4096;

    pulseEntryBuffer = Buffer::createDynamicDraw("PulseEntryBuffer", newSize);
}

void GroupManager::bindGroupStateBuffers() {
    if (groupStateBuffer)
        groupStateBuffer->bindAsStorageBuffer(GAME_STATE_BUFFER_BINDING);
}

GroupManager::~GroupManager() {
    delete[] groupStates;
}

void GroupManager::resetGroupStates() {
    delete[] groupStates;
    groupStates = nullptr;
    groupStatesSize = 0;
    groupCombinationCount = 0;
    groupCombinations.clear();
    groupCombinationIndicies.clear();
    transformCombinationCount = 0;
    transformCombinationIndicies.clear();
    alphaIndiciesCount = 0;
    alphaIndicies.clear();
    firstGroupIndexPerTransformIndex.clear();
    groupCombinationIndiciesPerGroupId.clear();
    maxGroupId = 0;
    usedGroupIds.clear();
    transformGroupIds.clear();
    alphaGroupIds.clear();
    vanillaRotateGroups.clear();
    isGroupToggledOn.clear();
    alphaValuesPerGroupId.clear();
    alphaValuesPerAlphaIndex.clear();
    alphaIndexGroupIdFastStructure.clear();
    
    if (groupStateBuffer) {
        groupStateBuffer = nullptr;
    }
    if (pulseEntryBuffer) {
        pulseEntryBuffer = nullptr;
    }
    
    std::scoped_lock lock(mutex);
    currentGenerationJobs.clear();
    sortedBatchesPerBlendStates.clear();
    finishedGenerationJobs.clear();
}
