/**
 * FLEET APEX v0.7.8 - GLES 3.1 compute backend
 *
 * Owns the compute programs, the shader-storage buffers, the frame slots and the
 * custom batch draw. It never reads GPU output back to the CPU: counts stay in
 * a buffer and the draw collapses the unused instances in the vertex shader.
 *
 * ---------------------------------------------------------------------------
 * PIPELINE (two dispatches, one draw)
 * ---------------------------------------------------------------------------
 *   Pass A  transform + visibility + colour + bounds, one work item per sprite.
 *   Pass B  ordered compaction inside each batch, one work item per batch. A
 *           batch is compacted in its own contiguous region, in static order,
 *           so no atomic decides the visible sequence.
 *   Draw    six vertices per candidate instance; instances at or past the
 *           GPU-written count are collapsed, and the static batch order is
 *           preserved by issuing one instanced draw per batch.
 *
 * ---------------------------------------------------------------------------
 * SAFETY
 * ---------------------------------------------------------------------------
 *   - GL commands run on the caller's thread with the caller's context current.
 *     The backend never creates, replaces or shares a context.
 *   - A frame slot is reused only when its fence has signalled. The check is
 *     non-blocking; if no slot is free the frame fails over, it does not wait.
 *   - No glFinish and no readback in the frame path.
 *   - Any shader, buffer, dispatch or draw failure sets a permanent failure
 *     state and returns false; the coordinator must then keep vanilla.
 *   - GL state is captured before custom drawing and restored afterwards.
 */

#ifndef FLEET_APEX_GLES_COMPUTE_BACKEND_H
#define FLEET_APEX_GLES_COMPUTE_BACKEND_H

#include "Engine/Renderer/BatchLayout.h"
#include "Engine/Renderer/DynamicStateBridge.h"
#include "Engine/Renderer/GlesApi.h"
#include "Engine/Renderer/GpuCapabilityProbe.h"
#include "Engine/Renderer/RenderTypes.h"

#include <cstdint>
#include <string>
#include <vector>

namespace fleetapex {
namespace renderer {

/// Fixed GPU buffer layout. These values are part of the shader contract and
/// are asserted by the renderer tests.
constexpr uint32_t kDescFloats = 24;
constexpr uint32_t kGroupFloats = 16;
constexpr uint32_t kColorFloats = 12;
constexpr uint32_t kStageFloats = 20;   // 5 vec4: 4 corners, colour, uv, flags
constexpr uint32_t kVisibleFloats = 16; // 4 vec4: 4 corners, colour, uv
constexpr uint32_t kBatchWords = 8;
constexpr uint32_t kMaxGroupSlots = 4096;
constexpr uint32_t kMaxColorSlots = 256;
constexpr uint32_t kComputeWorkGroup = 64;

struct BackendStats {
    uint64_t initAttempts = 0;
    uint64_t shaderCompiles = 0;
    uint64_t shaderFailures = 0;
    uint64_t buffersCreated = 0;
    uint64_t buffersDeleted = 0;
    uint64_t staticUploads = 0;
    uint64_t groupUploads = 0;
    uint64_t colorUploads = 0;
    uint64_t bytesUploaded = 0;
    uint64_t framesSubmitted = 0;
    uint64_t framesDrawn = 0;
    uint64_t slotBusyFrames = 0;
    uint64_t fenceTimeouts = 0;
    uint64_t glErrors = 0;
    uint64_t failedFrames = 0;
};

class GlesComputeBackend {
public:
    enum class Status {
        NotInitialized = 0,
        CapabilityRejected,
        ApiIncomplete,
        ShaderCompileFailed,
        LinkFailed,
        BufferFailure,
        SmokeTestFailed,
        Ready,
        Failed
    };

    struct Config {
        uint32_t framesInFlight = 3;
        /// GPU memory budget: 24 floats of static data plus ~36 floats per
        /// slot per sprite. 16,384 sprites keeps the total near 8 MB.
        uint32_t maxSprites = 16384;
        uint32_t maxBatches = kMaxBatches;
    };

    GlesComputeBackend() = default;
    explicit GlesComputeBackend(const Config& config) : m_config(config) {}
    ~GlesComputeBackend() { shutdown(); }

    /// Capability gate, entry-point check, shader compilation, buffer creation.
    /// True only when the backend is ready to accept a scene.
    bool initialize(const GlesApi& api, const GpuCapability& capability,
                    std::string* error = nullptr);

    /// Bounded, blocking smoke test: a one-work-group dispatch plus a bounded
    /// fence wait. It runs only during preparation, never in a frame.
    bool runSmokeTest(std::string* error = nullptr);

    void shutdown();
    /// Forget every GL object name without issuing GL calls. Used when the
    /// context has already been lost or replaced: the old names belong to that
    /// context, and deleting them in a new context could delete live objects.
    void abandon();

    bool ready() const { return m_status == Status::Ready; }
    Status status() const { return m_status; }
    const char* statusText() const;
    const std::string& lastError() const { return m_lastError; }
    const GpuCapability& capability() const { return m_capability; }

    /// Static data: descriptors plus the frozen batch table. Uploaded only when
    /// the descriptor revision or the layout changed.
    bool uploadStatic(const std::vector<SpriteDescriptor>& descriptors,
                      const BatchLayout& layout, std::string* error = nullptr);

    /// Incremental dynamic upload. `first`/`count` describe the changed slot
    /// range; the backend uploads exactly that range.
    bool uploadGroups(const GroupCombinationState* groups, size_t count, size_t first,
                      size_t changed, std::string* error = nullptr);
    bool uploadColors(const ColorChannelState* colors, size_t count, size_t first,
                      size_t changed, std::string* error = nullptr);

    /// Texture binding for a sprite sheet. The texture is the game's own; the
    /// backend never creates or replaces it.
    void setSheetTexture(uint16_t sheetId, GlUint texture);
    bool texturesReady() const;
    uint32_t boundSheetCount() const { return m_boundSheets; }
    uint32_t requiredSheetCount() const { return m_requiredSheets; }

    /// The game's world-to-clip matrix, captured on the render thread. The
    /// backend never derives a projection itself.
    void setViewProjection(const float* matrix16);

    /// Claim the next frame slot without blocking. False when every slot is
    /// still in flight; the caller must fall back for this frame.
    bool beginFrame(std::string* error = nullptr);

    /// Pass A + pass B for one frame. The camera record must already be valid.
    bool submit(const CameraState& camera, std::string* error = nullptr);

    /// Draw the batches whose GPU-visible count may be non-zero. State is saved
    /// and restored around the calls.
    bool draw(std::string* error = nullptr);

    void endFrame();

    uint32_t spriteCount() const { return m_spriteCount; }
    uint32_t batchCount() const { return m_batchCount; }
    uint32_t framesInFlight() const { return m_config.framesInFlight; }
    uint32_t slotIndex() const { return m_slot; }
    const BackendStats& stats() const { return m_stats; }

    /// Read-only diagnostic counters. They are CPU-side call counters, not GPU
    /// utilisation.
    static const char* shaderVersionTag() { return "fleet-gles310-v1"; }

    /// The exact shader sources this backend compiles. The runtime diagnostic
    /// compiles THESE, not a copy, so "the probe compiled" and "the renderer
    /// compiles" cannot mean two different programs.
    static const char* transformShaderSource();
    static const char* compactShaderSource();
    static const char* drawVertexShaderSource();
    /// The portable draw shader: the same compacted record through per-instance
    /// vertex attributes, so the vertex stage needs no shader storage block.
    static const char* drawAttributeVertexShaderSource();
    static const char* drawFragmentShaderSource();

    /// True when this instance draws with per-instance vertex attributes.
    bool usesVertexAttributeDraw() const { return m_attributeDraw; }

private:
    struct Slot {
        GlUint staging = 0;      // stage buffer (pass A output)
        GlUint visible = 0;      // compacted output consumed by the draw
        GlUint batchInfo = 0;    // counts written by pass B
        GlSyncPtr fence = nullptr;
        bool inFlight = false;
    };

    bool compileProgram(const char* label, const char* vertex, const char* fragment,
                        const char* compute, GlUint& outProgram, std::string* error);
    bool compileShader(GlEnum type, const char* source, GlUint& outShader, std::string* error);
    bool createBuffers(std::string* error);
    bool fail(Status status, const std::string& message, std::string* error);
    bool checkGl(const char* stage, std::string* error);

    Config m_config;
    GlesApi m_api;
    GpuCapability m_capability;
    Status m_status = Status::NotInitialized;
    std::string m_lastError;

    GlUint m_computeProgram = 0;
    GlUint m_compactProgram = 0;
    GlUint m_drawProgram = 0;
    GlUint m_vao = 0;

    GlUint m_descBuffer = 0;
    GlUint m_groupBuffer = 0;
    GlUint m_colorBuffer = 0;
    GlUint m_batchBuffer = 0;
    GlUint m_smokeBuffer = 0;

    Slot m_slots[4];

    uint32_t m_spriteCount = 0;
    uint32_t m_batchCount = 0;
    uint32_t m_slot = 0;
    /// True when the vertex stage has no shader storage block, so the draw
    /// reads its records through per-instance vertex attributes.
    bool m_attributeDraw = false;
    bool m_frameOpen = false;
    uint32_t m_requiredSheets = 0;
    uint32_t m_boundSheets = 0;
    GlUint m_sheetTextures[64] = {};

    uint32_t m_staticRevision = 0;
    uint32_t m_layoutRevision = 0;
    /// Per-batch static draw parameters, resolved from the layout at upload.
    std::vector<uint16_t> m_batchSheets;
    std::vector<uint8_t> m_batchBlends;
    std::vector<uint32_t> m_batchCounts;
    /// First compacted record of each batch. The attribute draw path needs it
    /// as a byte offset: a vertex attribute pointer has no "base instance".
    std::vector<uint32_t> m_batchFirst;

    GlInt m_uCamera = -1;
    GlInt m_uCull = -1;
    GlInt m_uMargin = -1;
    GlInt m_uSpriteCount = -1;
    GlInt m_uBatchCount = -1;
    GlInt m_uBatch = -1;
    GlInt m_uAtlas = -1;
    GlInt m_uMvp = -1;
    float m_viewProjection[16] = {1.f, 0.f, 0.f, 0.f, 0.f, 1.f, 0.f, 0.f,
                                  0.f, 0.f, 1.f, 0.f, 0.f, 0.f, 0.f, 1.f};

    BackendStats m_stats;
};

} // namespace renderer
} // namespace fleetapex

#endif // FLEET_APEX_GLES_COMPUTE_BACKEND_H
