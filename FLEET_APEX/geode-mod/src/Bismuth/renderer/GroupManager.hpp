#pragma once

#include <Geode/binding/GameObject.hpp>
#include <common.hpp>
#include "shared.h"
#include <span>
#include "SAOBuffer.hpp"

/*
    Objects can have up to 10 group ids. Alpha, move, rotate
    and scale triggers can then change opacity or transformation
    depending on which group id they target.
    
    In GD, this is done by keeping track of the opacity and
    transformation of every object. And when a trigger gets
    triggered, it goes through every object with the target
    group id and applies these properties.

    But, we're going to do it differently.

    We are going to get every combination of group ids of all
    the objects. We then keep track of opacity and transformation
    per group combination rather than per object. In the case
    of a trigger. The properties of that trigger get only applied
    to the group combination that contains the target group id.

    The state of every group combination is then sent to the shader
    to be applied to every object in parallel.

    To do that, every group combination is assigned an index.
*/

using GroupID = i16;
using GroupCombinationIndex = u32;

class GroupCombination {
public:
    GroupCombination(std::array<GroupID, 10>* groupIds, i32 count);
    GroupCombination(std::vector<GroupID> groupIds);
    inline GroupCombination() : count(0) {}
    inline GroupCombination(const GroupCombination& c) {
        ids = c.ids;
        count = c.count;
    }

    void removeGroupIdsNotInSet(const std::set<GroupID> maskSet);

    inline GroupCombination(GameObject* object)
        : GroupCombination(object->m_groups, object->m_groupCount) {}

    inline bool operator<(const GroupCombination& o) const {
        for (i32 i = 0; i < 10; i++) {
            if (ids[i] != o.ids[i]) return ids[i] < o.ids[i];
        }
        return count < o.count;
    }

    inline bool operator==(const GroupCombination& o) const {
        for (i32 i = 0; i < 10; i++) {
            if (ids[i] != o.ids[i]) return false;
        }
        return count == o.count;
    }

    inline std::span<const GroupID> getSpan() const {
        return { ids.data(), (usize)count };
    }

    i32 count = 0;
    std::array<GroupID, 10> ids;
};

struct GroupCombinationState {
    GroupCombinationState() {
        std::memset(this, 0, sizeof(GroupCombinationState));
    }

    float alpha = 1.0f;
    float pulseIndex = -1.0f;
    glm::vec2 moveOffset = {0, 0};
    glm::vec2 rotateAngle = {0, 0};
    glm::vec2 scaleOffset = {1, 1};
};

struct StoredGroupStates {
    std::vector<GroupCombinationState> groupStates;
    std::vector<bool> isGroupToggledOn;
};

struct CheckpointObject;

class Renderer;

class GroupManager {
public:
    inline GroupManager(Renderer& renderer)
        : renderer(renderer) {}

    // init removed - reference member cannot be reassigned after construction

    void updateGroupStateBuffer();
    void resetGroupStates();

    void storeGroupStates(StoredGroupStates& storage);
    void restoreGroupStates(StoredGroupStates& storage);

    void storeCheckpoint(CheckpointObject* checkpoint);
    void restoreCheckpoint(CheckpointObject* checkpoint);
    void removeCheckpoint(CheckpointObject* checkpoint);

    void moveGroup(GroupID groupId, float deltaX, float deltaY);
    void rotateGroup(GroupID groupId, float angle, bool lockObjectRotation, glm::vec2 center = {});
    void scaleGroup(GroupID groupId, glm::vec2 scale, bool lockObjectScale, glm::vec2 center = {});

    u32 getGroupCombinationCount() const { return groupCombinationCount; }

    void initGroupCombinations(u32 count);

    GroupCombinationIndex getGroupCombinationIndexForObject(GameObject* object);
    GroupCombinationIndex getTransformCombinationIndexForObject(GameObject* object);

    void fetchVanilaRotateGroups();
    const std::vector<std::set<GameObject*>>& getVanillaRotateGroups() const { return vanillaRotateGroups; }
    const std::set<GameObject*>& getVanillaRotateGroup(GroupID id) const {
        if (id >= 1 && id < vanillaRotateGroups.size()) return vanillaRotateGroups[id];
        static std::set<GameObject*> empty;
        return empty;
    }

    void bindGroupStateBuffers();

    u32 getGroupStateBufferSize() const { return groupCombinationCount * sizeof(GroupCombinationState); }

    GameStateBuffer& getGameStateBuffer() { return gameState; }

    ~GroupManager();

private:
    void updateAlphaValues();
    void updatePulseEntries();

    void pulseEntryBufferEnsureSize(usize size);

private:
    Renderer& renderer;

    u32 groupCombinationCount = 0;
    std::vector<GroupCombination> groupCombinations;
    std::map<GroupCombination, GroupCombinationIndex> groupCombinationIndicies;

    u32 transformCombinationCount;
    std::map<GroupCombination, u32> transformCombinationIndicies;

    u32 alphaIndiciesCount;
    std::map<GroupCombination, u32> alphaIndicies;

    std::vector<GroupCombinationIndex> firstGroupIndexPerTransformIndex;

    std::vector<std::vector<GroupCombinationIndex>> groupCombinationIndiciesPerGroupId;

    GroupID maxGroupId = 0;

    std::set<GroupID> usedGroupIds;

    std::set<GroupID> transformGroupIds;
    std::set<GroupID> alphaGroupIds;

    std::vector<std::set<GameObject*>> vanillaRotateGroups;

    std::mutex mutex;

    GameStateBuffer gameState;
    UPtr<Buffer> groupStateBuffer;
    UPtr<Buffer> pulseEntryBuffer;

    std::vector<bool> isGroupToggledOn;
    std::vector<float> alphaValuesPerGroupId;
    std::vector<float> alphaValuesPerAlphaIndex;
    std::vector<u32> alphaIndexGroupIdFastStructure;

    GroupCombinationState* groupStates = nullptr;
    u32 groupStatesSize = 0;

    std::unordered_map<CheckpointObject*, StoredGroupStates> storedCheckpointGroupStates;
};
