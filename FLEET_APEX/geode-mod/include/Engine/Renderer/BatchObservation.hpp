/**
 * FLEET APEX v0.7.8 - observation-only batch recorder (Phase 2B)
 *
 * The hooks that see a Cocos2d batch write ONE fixed-size record per batch and
 * nothing else. There is no allocation, no logging, no readback and no wait on
 * the draw path: a record is a few dozen bytes into a fixed array, and a frame
 * with more batches than the array holds is counted as truncated rather than
 * growing anything.
 *
 * The recorder never keeps a pointer. It stores numbers copied out of the live
 * objects while they are alive, so a record cannot outlive a batch, a texture or
 * a GL context.
 *
 * ---------------------------------------------------------------------------
 * WHAT A RECORD IS FOR
 * ---------------------------------------------------------------------------
 *   1. A discovery report: how many batches a real frame has, of which category,
 *      with which texture, blend mode and quad counts.
 *   2. Eligibility: which single batch may be offered to the shadow renderer.
 *
 * It is NOT a draw list. Nothing here can submit a draw.
 */

#ifndef FLEET_APEX_BATCH_OBSERVATION_HPP
#define FLEET_APEX_BATCH_OBSERVATION_HPP

#include "Engine/Renderer/CocosBatchAdapter.hpp"

#include <cstddef>
#include <cstdint>
#include <string>

namespace fleetapex {
namespace renderer {

/// Batches recorded per frame. A real GD frame has a handful of level batches;
/// 64 leaves room for UI, particles and other mods and still bounds the cost.
constexpr size_t kMaxObservedBatches = 64;

/// One observed batch. Plain values only.
struct BatchObservationSample {
    uint32_t drawOrder = 0;
    BatchCategory category = BatchCategory::Unknown;
    uint32_t quadCount = 0;
    uint32_t capacity = 0;
    uint32_t textureName = 0;
    int textureWidth = 0;
    int textureHeight = 0;
    uint32_t blendSrc = 0;
    uint32_t blendDst = 0;
    BlendClass blendClass = BlendClass::Unknown;
    uint32_t programName = 0;
    bool premultiplied = false;
    bool nodeToWorldValid = false;
    bool vertexDataCaptured = false;
    /// True when the batch's quad count exceeds the adapter's capacity.
    bool tooLarge = false;
    int depth = 0;
};

/// Aggregate of one frame, built from the samples of that frame only.
struct FrameBatchReport {
    uint32_t recorded = 0;
    bool truncated = false;
    /// Records this frame that were DROPPED because the fixed array was full
    /// (v0.7.8.1). Kept separately from the total so one frame's overflow is
    /// visible in its own report, not only in a session counter.
    uint32_t dropped = 0;
    uint32_t playLayerBatches = 0;
    uint32_t playLayerBlendingBatches = 0;
    uint32_t particleBatches = 0;
    uint32_t hudBatches = 0;
    uint32_t pauseBatches = 0;
    uint32_t editorBatches = 0;
    uint32_t menuBatches = 0;
    uint32_t unknownBatches = 0;
    uint32_t modBatches = 0;
    uint32_t totalQuads = 0;
    uint32_t largestBatchQuads = 0;
    /// The first PlayLayerObjects batch that is small enough and has a captured
    /// copy. 0 when there is none in this frame.
    uint32_t candidateDrawOrder = 0;
    uint32_t candidateQuads = 0;
};

const char* frameBatchReportLine(const FrameBatchReport& report);

/// Build the record for one observed batch from its captured header. `captured`
/// is true only when the adapter copied the quads. Pure: the hook calls this
/// once per batch and passes the result straight to the observer.
BatchObservationSample makeBatchSample(const CocosBatchHeader& header, bool captured);

/// Fixed-capacity recorder. One instance is owned by the engine.
class BatchObserver {
public:
    /// Start a frame. Records from the previous frame are discarded, never
    /// merged: a report always describes exactly one frame.
    void beginFrame();
    /// Record one batch. Returns false when the frame's records are full; the
    /// frame is then marked truncated and further records are dropped.
    bool record(const BatchObservationSample& sample);
    /// Close the frame and build the aggregate.
    void endFrame();

    const FrameBatchReport& report() const { return m_report; }
    const BatchObservationSample* samples() const { return m_samples; }
    uint32_t recorded() const { return m_count; }
    bool isOpen() const { return m_open; }

    uint64_t framesObserved() const { return m_frames; }
    uint64_t truncatedFrames() const { return m_truncatedFrames; }
    uint64_t droppedRecords() const { return m_dropped; }
    /// Records dropped in the frame that was last closed.
    uint64_t droppedThisFrame() const { return m_droppedThisFrame; }

    static size_t capacity() { return kMaxObservedBatches; }

private:
    BatchObservationSample m_samples[kMaxObservedBatches] = {};
    uint32_t m_count = 0;
    uint32_t m_drawOrder = 0;
    bool m_open = false;
    bool m_truncated = false;
    FrameBatchReport m_report;
    uint64_t m_frames = 0;
    uint64_t m_truncatedFrames = 0;
    uint64_t m_dropped = 0;
    uint64_t m_droppedThisFrame = 0;
};

} // namespace renderer
} // namespace fleetapex

#endif // FLEET_APEX_BATCH_OBSERVATION_HPP
