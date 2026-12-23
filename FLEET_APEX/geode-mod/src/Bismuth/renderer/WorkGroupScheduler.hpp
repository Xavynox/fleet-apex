#pragma once

#include <common.hpp>
#include <ObjectUtils.hpp>
#include "Buffer.hpp"
#include <map>
#include <queue>

#define WORK_GROUPS_PER_GPU_CORES 2.5

class Renderer;

using ColorChannelBlendStates = std::array<bool, 1101>;

struct WorkGroupRange {
    u32 offset, count;
};

struct SortedObjectBatch {
    u32 workGroupCount;
    std::map<LayerKey, WorkGroupRange> workGroupRangePerLayerKey;

    bool haveBuffersBeenCreated = false;
    UPtr<Buffer> spriteRemapBuffer;
    UPtr<Buffer> workGroupBuffer;
    UPtr<Buffer> drawCommandBuffer;
    UPtr<Buffer> preCulledSpritesBuffer;

    std::vector<u32> inputSpriteIndicies;
    std::vector<WorkGroup> workGroups;
    std::vector<DrawCommand> drawCommands;

    void generateBuffers();

    void bindBuffers();
};

class WorkGroupScheduler {
public:
    WorkGroupScheduler();
    ~WorkGroupScheduler();

    void addSprite(
        GameObject* object,
        cocos2d::CCSprite* sprite,
        SpriteType type,
        u32 inputSpriteIndex,
        u32 triCount
    );

    inline usize getSpriteCount() const {
        return spriteEntries.size();
    }

    SortedObjectBatch* fetchSortedBatchForBlendStates(const ColorChannelBlendStates& blendStates);

    inline void waitForJobs() {
        for (auto& [k, job] : currentGenerationJobs)
            if (job->thread.joinable())
                job->thread.join();
    }

    inline void generateAllBuffers() {
        std::scoped_lock _(mutex);
        for (auto& [states, batch] : sortedBatchesPerBlendStates)
            batch->generateBuffers();
    }

private:
    void cleanUpFinishedJobs();

    struct SpriteEntry {
        float zOrder;
        u32 entryIndex;
        ZLayer zLayer;
        SpriteSheet spriteSheet;
        SpriteType type;
        bool isDetailSpriteInFront;
        bool hasDetailSprite;
        u16 colorChannelId;
        u16 otherColorChannelId;
        u32 inputSpriteIndex;
        u32 triCount;
        u32 groupCombinationIndex;
        GameObject* object;

        LayerKey getFullLayerKey(const ColorChannelBlendStates& blendStates) const;
    };

    std::vector<SpriteEntry> spriteEntries;

    struct GenerateJob {
        ColorChannelBlendStates blendStates;
        UPtr<SortedObjectBatch> sortedBatch;
    };

    struct GenerationJob {
        WorkGroupScheduler& scheduler;
        
        ColorChannelBlendStates blendStates;
        UPtr<Buffer> preCulledSprites;

        isize maxWorkGroupCount = -1;

        std::thread thread;

        usize currentSpriteIndex;

        std::unordered_map<LayerKey, std::vector<const SpriteEntry*>> sortedSpriteLayers;
        std::vector<u32> inputSpriteIndicies;
        std::vector<WorkGroup> workGroups;

        UPtr<SortedObjectBatch> sortedBatch;

        GenerationJob(WorkGroupScheduler& s) : scheduler(s) {}

        inline ~GenerationJob() {
            if (thread.joinable())
                thread.join();
        }

        void generateSortedBatchForBlendStates();

        void loadSprites(const std::vector<SpriteEntry>& sprites);

        void generateWorkGroupsForLayer(
            LayerKey layerKey,
            u32 spritesPerWorkGroup,
            u32& culledIndexBufferOutputIndex
        );
    };

    std::map<ColorChannelBlendStates, UPtr<GenerationJob>> currentGenerationJobs;

    std::mutex mutex;

    std::map<ColorChannelBlendStates, UPtr<SortedObjectBatch>> sortedBatchesPerBlendStates;

    isize maxWorkGroupCount_ = -1;
};
