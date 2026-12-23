#include "WorkGroupScheduler.hpp"
#include "Renderer.hpp"
#include "../cl.hpp"

void SortedObjectBatch::generateBuffers() {
    if (haveBuffersBeenCreated)
        return;
    
    spriteRemapBuffer = Buffer::createStaticDraw(
        "SpriteRemapBuffer",
        inputSpriteIndicies.data(),
        inputSpriteIndicies.size() * sizeof(u32)
    );

    if (!spriteRemapBuffer)
        return;

    workGroupBuffer = Buffer::createStaticDraw(
        "WorkGroupBuffer",
        workGroups.data(),
        workGroups.size() * sizeof(WorkGroup)
    );

    if (!workGroupBuffer)
        return;

    drawCommandBuffer = Buffer::createGPUExclusive(
        "DrawCommandBuffer",
        workGroups.size() * sizeof(DrawCommand)
    );

    if (!drawCommandBuffer)
        return;

    drawCommandBuffer->write(drawCommands.data(), drawCommandBuffer->getSize());

    preCulledSpritesBuffer->unmap();

    inputSpriteIndicies.clear();
    workGroups.clear();
    drawCommands.clear();

    haveBuffersBeenCreated = true;
}

void SortedObjectBatch::bindBuffers() {
    if (!haveBuffersBeenCreated)
        generateBuffers();

    spriteRemapBuffer->bindAsStorageBuffer(SPRITE_REMAP_BUFFER_BINDING);
    workGroupBuffer->bindAsStorageBuffer(WORK_GROUP_BUFFER_BINDING);
    drawCommandBuffer->bindAsStorageBuffer(DRAW_COMMAND_BUFFER_BINDING);
    // preCulledSpritesBuffer is a Buffer, not a SAOBuffer - use bindAsStorageBuffer
    if (preCulledSpritesBuffer)
        preCulledSpritesBuffer->bindAsStorageBuffer(PRE_CULLED_SPRITE_BUFFER_BINDING);
}

WorkGroupScheduler::WorkGroupScheduler() {
    isize coreCount = getGPUCoreCount();
    if (coreCount == -1)
        maxWorkGroupCount_ = 8000;
    else
        maxWorkGroupCount_ = (i64)((double)coreCount * WORK_GROUPS_PER_GPU_CORES);
}

WorkGroupScheduler::~WorkGroupScheduler() {
    // Threads are managed by GenerationJob objects
}

void WorkGroupScheduler::addSprite(
    GameObject* object,
    cocos2d::CCSprite* sprite,
    SpriteType type,
    u32 inputSpriteIndex,
    u32 triCount
) {
    spriteEntries.push_back({
        .zOrder = static_cast<float>(object->getObjectZOrder()),
        .entryIndex = (u32)spriteEntries.size(),
        .zLayer = object->getObjectZLayer(),
        .spriteSheet = ObjectUtils::getSpritesheetOfObject(object, type),
        .type = type,
        .isDetailSpriteInFront = object->m_colorZLayerRelated,
        .hasDetailSprite = !!object->m_colorSprite,
        .colorChannelId = (u16)ObjectUtils::getSpriteColorChannel(type, object, sprite),
        .otherColorChannelId = (type == SpriteType::BASE) ? (u16)object->m_activeDetailColorID : (u16)object->m_activeMainColorID,
        .inputSpriteIndex = inputSpriteIndex,
        .triCount = triCount,
        .groupCombinationIndex = Renderer::get()->getGroupManager().getGroupCombinationIndexForObject(object),
        .object = object
    });
}

SortedObjectBatch* WorkGroupScheduler::fetchSortedBatchForBlendStates(const ColorChannelBlendStates& blendStates) {
    cleanUpFinishedJobs();
    
    {
        std::scoped_lock lock(mutex);
        if (sortedBatchesPerBlendStates.contains(blendStates))
            return sortedBatchesPerBlendStates[blendStates].get();
    }

    auto job = std::make_unique<GenerationJob>(*this);
    job->blendStates = blendStates;

    GenerationJob* jobPtr = job.get();

    std::thread t([jobPtr]() {
        jobPtr->generateSortedBatchForBlendStates();
    });

    {
        std::scoped_lock lock(mutex);
        job->thread = std::move(t);
        currentGenerationJobs[blendStates] = std::move(job);
    }

    return nullptr;
}

void WorkGroupScheduler::cleanUpFinishedJobs() {
    std::scoped_lock lock(mutex);
    for (auto it = currentGenerationJobs.begin(); it != currentGenerationJobs.end(); ) {
        if (it->second->thread.joinable())
            it->second->thread.join();
        if (it->second->thread.joinable()) {
            ++it;
            continue;
        }
        sortedBatchesPerBlendStates[it->first] = std::move(it->second->sortedBatch);
        it = currentGenerationJobs.erase(it);
    }
}

void WorkGroupScheduler::GenerationJob::generateSortedBatchForBlendStates() {
    loadSprites(scheduler.spriteEntries);
    sortedBatch = std::make_unique<SortedObjectBatch>();
    sortedBatch->generateBuffers();
}

void WorkGroupScheduler::GenerationJob::loadSprites(const std::vector<SpriteEntry>& sprites) {
    sortedSpriteLayers.clear();

    for (auto& sprite : sprites) {
        auto key = sprite.getFullLayerKey(blendStates);
        sortedSpriteLayers[key].push_back(&sprite);
    }
}

void WorkGroupScheduler::GenerationJob::generateWorkGroupsForLayer(
    LayerKey layerKey,
    u32 spritesPerWorkGroup,
    u32& culledIndexBufferOutputIndex
) {
    assert(spritesPerWorkGroup > 0);

    const auto& sprites = sortedSpriteLayers[layerKey];

    u32 i = 0;
    while (i < sprites.size()) {
        u32 spritesToAdd = spritesPerWorkGroup;

        u32 culledOutputIndex = culledIndexBufferOutputIndex;
        u32 startIndex = inputSpriteIndicies.size();

        while (spritesToAdd > 0 && i < sprites.size()) {
            auto sprite = sprites[i];
            inputSpriteIndicies.push_back(sprite->inputSpriteIndex);
            culledIndexBufferOutputIndex += sprite->triCount;

            currentSpriteIndex++;
            spritesToAdd--;
            i++;
        }

        u32 endIndex = inputSpriteIndicies.size();

        workGroups.push_back({
            .inputSpriteStart = startIndex,
            .inputSpriteEnd   = endIndex,
            .culledIndexBufferOutputIndex = culledOutputIndex
        });
    }
}
