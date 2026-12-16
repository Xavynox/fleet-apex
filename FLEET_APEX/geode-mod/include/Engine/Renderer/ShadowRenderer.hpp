/**
 * FLEET APEX v0.7.8 - offscreen shadow renderer (Phase 4)
 *
 * ---------------------------------------------------------------------------
 * WHAT IT DOES
 * ---------------------------------------------------------------------------
 * Takes one captured Cocos2d batch (owned quads + the material and the matrices
 * the batch actually drew with) and draws it into a private framebuffer using
 * the SAME modelview and projection. Vanilla is untouched: the game has already
 * drawn its own frame, and this pass draws somewhere else.
 *
 * ---------------------------------------------------------------------------
 * STATE DISCIPLINE
 * ---------------------------------------------------------------------------
 * Before touching anything the pass records framebuffer binding, viewport,
 * scissor box and test, program, active texture unit, the 2D texture binding,
 * the array-buffer binding, the vertex-array binding, blend enable, the blend
 * function and equation, and the depth and cull enables. Every one of them is
 * restored afterwards, including on the failure paths. The pass never enables a
 * feature it does not restore, and it never deletes a game object.
 *
 * ---------------------------------------------------------------------------
 * HONESTY RULES
 * ---------------------------------------------------------------------------
 *   - No `glFinish` and no readback in the frame path.
 *   - `runSelfTest()` is the ONE readback this file can perform. It is an
 *     explicit diagnostic: a fence is waited on with a bounded timeout first, so
 *     a hung driver reports a timeout instead of stalling the game.
 *   - The shadow target is a bounded offscreen viewport (256x256 by default),
 *     not a copy of the screen. Its pixels therefore prove that the pipeline,
 *     blend and projection work; they are NOT a pixel-for-pixel copy of the
 *     game's framebuffer, and no report here claims that.
 *   - The shadow pass does not grant render ownership. It runs only when the
 *     caller asked for it and the batch passed the ownership table.
 */

#ifndef FLEET_APEX_SHADOW_RENDERER_HPP
#define FLEET_APEX_SHADOW_RENDERER_HPP

#include "Engine/Renderer/CocosBatchAdapter.hpp"
#include "Engine/Renderer/GlesApi.h"
#include "Engine/Renderer/GpuCapabilityProbe.h"

#include <cstdint>
#include <string>
#include <vector>

namespace fleetapex {
namespace renderer {

/// Offscreen target size. Small on purpose: the pass is a correctness probe, and
/// a phone with a small memory budget should not pay for a second full screen.
constexpr int kShadowTargetSize = 256;

/// Fence wait for the self test. Same bound as the GL diagnostic.
constexpr uint64_t kShadowFenceWaitNs = 250000000ull;

struct ShadowStats {
    uint64_t initializeAttempts = 0;
    uint64_t batchesRendered = 0;
    uint64_t batchesFailed = 0;
    uint64_t quadsRendered = 0;
    uint64_t bytesUploaded = 0;
    uint64_t stateSaves = 0;
    uint64_t stateRestores = 0;
    uint64_t glErrors = 0;
    uint64_t selfTests = 0;
    uint64_t selfTestPasses = 0;
};

class ShadowRenderer {
public:
    enum class Status : uint8_t {
        NotInitialized = 0,
        CapabilityRejected,
        ApiIncomplete,
        ShaderCompileFailed,
        LinkFailed,
        BufferFailure,
        FramebufferFailure,
        Ready,
        Failed
    };

    ShadowRenderer() = default;
    ~ShadowRenderer() { shutdown(); }
    ShadowRenderer(const ShadowRenderer&) = delete;
    ShadowRenderer& operator=(const ShadowRenderer&) = delete;

    /// GLES 3.0 is the floor: the shaders are `#version 300 es`. A context that
    /// cannot meet it refuses here and the caller keeps vanilla.
    bool initialize(const GlesApi& api, const GpuCapability& capability,
                    std::string* error = nullptr);
    void shutdown();
    /// Forget every GL object name without issuing GL calls. Used after a
    /// context loss: the old names no longer exist, and deleting them in a new
    /// context could delete live objects that reused the same names.
    void abandon();

    bool ready() const { return m_status == Status::Ready; }
    Status status() const { return m_status; }
    const char* statusText() const;
    const std::string& lastError() const { return m_lastError; }

    /// Upload and draw one batch into the offscreen target. True only when the
    /// whole pass ran and the framebuffer was left as it was found.
    bool renderBatch(const CocosBatchSnapshot& snapshot, std::string* error = nullptr);

    /// Draw the same geometry to whatever framebuffer is bound now. Used ONLY by
    /// the gated single-batch replacement, which has already validated the batch
    /// and claimed ownership. State is saved and restored exactly as above.
    bool drawToCurrentTarget(const CocosBatchSnapshot& snapshot, std::string* error = nullptr);

    /// Bounded, explicit diagnostic: renders a known quad with a 1x1 white
    /// texture, waits on a fence, and reads four pixels back once. `expected`
    /// documents what the pass must produce for the test to pass.
    bool runSelfTest(std::string* error = nullptr);

    static const char* vertexShaderSource();
    static const char* fragmentShaderSource();

    uint32_t targetTexture() const { return m_targetTexture; }
    uint32_t targetFramebuffer() const { return m_framebuffer; }
    int targetWidth() const { return m_targetWidth; }
    int targetHeight() const { return m_targetHeight; }

    const ShadowStats& stats() const { return m_stats; }

private:
    bool ensureResources(std::string* error);
    bool compileProgram(std::string* error);
    bool checkGl(const char* stage, std::string* error);
    bool captureState();
    void restoreState();
    bool drawBatch(const CocosBatchSnapshot& snapshot, int width, int height, bool offscreen,
                   bool manageState, std::string* error);

    struct SavedState {
        int framebuffer = 0;
        int viewport[4] = {0, 0, 0, 0};
        int scissorBox[4] = {0, 0, 0, 0};
        int program = 0;
        int activeTexture = 0;
        int texture2D = 0;
        /// Binding of texture unit 0, saved on unit 0 itself (v0.7.8.1).
        /// Without it the pass restored only the unit that happened to be
        /// active and left the game's unit-0 binding replaced.
        int texture2DUnit0 = 0;
        int arrayBuffer = 0;
        int vertexArray = 0;
        int blendSrcRgb = 0;
        int blendDstRgb = 0;
        int blendSrcAlpha = 0;
        int blendDstAlpha = 0;
        int blendEquationRgb = 0;
        int blendEquationAlpha = 0;
        unsigned char blendEnabled = 0;
        unsigned char depthTest = 0;
        unsigned char cullFace = 0;
        unsigned char scissorTest = 0;
        bool valid = false;
    };

    GlesApi m_api;
    GpuCapability m_capability;
    Status m_status = Status::NotInitialized;
    std::string m_lastError;

    uint32_t m_program = 0;
    uint32_t m_vao = 0;
    uint32_t m_vbo = 0;
    uint32_t m_framebuffer = 0;
    uint32_t m_targetTexture = 0;
    uint32_t m_whiteTexture = 0;
    int m_targetWidth = kShadowTargetSize;
    int m_targetHeight = kShadowTargetSize;

    int m_uMvp = -1;
    int m_uTexture = -1;
    int m_uUseTexture = -1;

    /// Upload scratch. Reserved on first use and reused, so a batch render does
    /// not allocate per draw. Six vertices per quad: two triangles.
    std::vector<CocosVertex> m_vertices;
    size_t m_vertexCapacity = 0;
    uint32_t m_bufferCapacity = 0;

    SavedState m_saved;
    ShadowStats m_stats;
};

} // namespace renderer
} // namespace fleetapex

#endif // FLEET_APEX_SHADOW_RENDERER_HPP
