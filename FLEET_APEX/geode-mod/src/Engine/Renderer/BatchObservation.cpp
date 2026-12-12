#include "Engine/Renderer/BatchObservation.hpp"

#include <cstdio>

namespace fleetapex {
namespace renderer {

const char* frameBatchReportLine(const FrameBatchReport& report) {
    // One fixed buffer per call keeps this allocation-free. The caller copies it
    // immediately; nothing stores the pointer.
    static thread_local char line[256];
    std::snprintf(line, sizeof(line),
                  "batches=%u%s quads=%u level=%u blend=%u particles=%u hud=%u pause=%u "
                  "editor=%u menu=%u unknown=%u candidate=%u/%u dropped=%u",
                  report.recorded, report.truncated ? "(truncated)" : "", report.totalQuads,
                  report.playLayerBatches, report.playLayerBlendingBatches,
                  report.particleBatches, report.hudBatches, report.pauseBatches,
                  report.editorBatches, report.menuBatches, report.unknownBatches,
                  report.candidateDrawOrder, report.candidateQuads, report.dropped);
    return line;
}

BatchObservationSample makeBatchSample(const CocosBatchHeader& header, bool captured) {
    BatchObservationSample sample;
    sample.category = header.category;
    sample.quadCount = header.activeQuads;
    sample.capacity = header.atlasCapacity;
    sample.textureName = header.material.textureName;
    sample.textureWidth = header.material.textureWidth;
    sample.textureHeight = header.material.textureHeight;
    sample.blendSrc = header.material.blend.srcFactor;
    sample.blendDst = header.material.blend.dstFactor;
    sample.blendClass = header.material.blendClass;
    sample.programName = header.material.programName;
    sample.premultiplied = header.material.premultiplied;
    sample.nodeToWorldValid = header.nodeToWorldValid;
    sample.vertexDataCaptured = captured;
    sample.tooLarge = header.activeQuads > kMaxCocosQuadsPerBatch;
    return sample;
}

void BatchObserver::beginFrame() {
    m_count = 0;
    m_drawOrder = 0;
    m_open = true;
    m_truncated = false;
    m_droppedThisFrame = 0;
    m_report = FrameBatchReport();
}

bool BatchObserver::record(const BatchObservationSample& sample) {
    if (!m_open) return false;
    if (m_count >= kMaxObservedBatches) {
        // The frame keeps a truthful count of what it dropped; it never grows.
        m_truncated = true;
        ++m_dropped;
        ++m_droppedThisFrame;
        return false;
    }
    m_samples[m_count] = sample;
    m_samples[m_count].drawOrder = m_drawOrder;
    ++m_count;
    ++m_drawOrder;
    return true;
}

void BatchObserver::endFrame() {
    if (!m_open) return;
    m_open = false;
    ++m_frames;

    FrameBatchReport report;
    report.recorded = m_count;
    report.truncated = m_truncated;
    report.dropped = static_cast<uint32_t>(m_droppedThisFrame);
    if (m_truncated) ++m_truncatedFrames;

    for (uint32_t i = 0; i < m_count; ++i) {
        const BatchObservationSample& sample = m_samples[i];
        report.totalQuads += sample.quadCount;
        if (sample.quadCount > report.largestBatchQuads) {
            report.largestBatchQuads = sample.quadCount;
        }
        switch (sample.category) {
            case BatchCategory::PlayLayerObjects: ++report.playLayerBatches; break;
            case BatchCategory::PlayLayerBlending: ++report.playLayerBlendingBatches; break;
            case BatchCategory::Particles: ++report.particleBatches; break;
            case BatchCategory::HUD: ++report.hudBatches; break;
            case BatchCategory::PauseMenu: ++report.pauseBatches; break;
            case BatchCategory::Editor: ++report.editorBatches; break;
            case BatchCategory::Menu: ++report.menuBatches; break;
            case BatchCategory::ModCreated: ++report.modBatches; break;
            case BatchCategory::Unknown: ++report.unknownBatches; break;
        }
        // The candidate is the FIRST level batch that was copied completely and
        // has a blend mode the renderer understands. Later batches are never
        // promoted in the same frame: the expansion strategy stays at one.
        if (report.candidateDrawOrder == 0 &&
            sample.category == BatchCategory::PlayLayerObjects && sample.vertexDataCaptured &&
            !sample.tooLarge && sample.quadCount > 0 &&
            sample.blendClass != BlendClass::Unknown) {
            report.candidateDrawOrder = i + 1;
            report.candidateQuads = sample.quadCount;
        }
    }

    m_report = report;
}

} // namespace renderer
} // namespace fleetapex
