/**
 * FLEET APEX v0.7.8 - RendererCoordinator
 *
 * Owns the renderer state machine, the scene registry, the descriptor database,
 * the batch layout, the dynamic bridge, the CPU reference and the scheduler.
 * It is the ONE writer of RenderOwnership, and every transition is checked
 * against a fixed table.
 *
 * ---------------------------------------------------------------------------
 * TRANSACTIONAL ACTIVATION
 * ---------------------------------------------------------------------------
 * Owned rendering is never granted by a preference alone:
 *
 *   VanillaOwned -> DescriptorPending    scene collected, layout frozen
 *   DescriptorPending -> ReferenceValidation
 *   ReferenceValidation -> GpuPreparing  backend ready + textures bound
 *   GpuPreparing -> GpuOwned             smoke test and parity gate passed
 *   GpuOwned -> FallbackThisFrame        GPU frame failed or a slot was busy
 *   any -> InvalidGeneration             new level or context loss
 *
 * A refused transition leaves the current owner unchanged and increments a
 * counter, so a broken gate is visible instead of silently granting ownership.
 * When this build cannot verify a scene binding the coordinator simply stays
 * VanillaOwned and says why.
 */

#ifndef FLEET_APEX_RENDERER_COORDINATOR_H
#define FLEET_APEX_RENDERER_COORDINATOR_H

#include "Engine/Renderer/BatchLayout.h"
#include "Engine/Renderer/ComputeScheduler.h"
#include "Engine/Renderer/CpuReferenceRenderer.h"
#include "Engine/Renderer/DynamicStateBridge.h"
#include "Engine/Renderer/GlesComputeBackend.h"
#include "Engine/Renderer/GpuCapabilityProbe.h"
#include "Engine/Renderer/RenderDescriptorDatabase.h"
#include "Engine/Renderer/RenderParity.h"
#include "Engine/Renderer/RenderTypes.h"
#include "Engine/Renderer/SceneObjectRegistry.h"

#include <cstdint>
#include <string>

namespace fleetapex {
namespace renderer {

struct RendererConfig {
    /// The player's explicit renderer consent. OFF on a fresh install.
    bool gpuRendererEnabled = false;
    /// CPU custom renderer consent. OFF, and never activated implicitly.
    bool cpuRendererEnabled = false;
    /// Runs the parity gate on every evaluated frame (diagnostic mode).
    bool validationMode = false;
    /// Surfaces the renderer section in the dashboard.
    bool diagnosticsVisible = false;
};

struct RendererStats {
    uint64_t framesPlanned = 0;
    uint64_t vanillaFrames = 0;
    uint64_t cpuFrames = 0;
    uint64_t gpuFrames = 0;
    uint64_t gpuFrameFailures = 0;
    uint64_t fallbackFrames = 0;
    uint64_t ownershipTransitions = 0;
    uint64_t refusedTransitions = 0;
    uint64_t parityChecks = 0;
    uint64_t parityFailures = 0;
    uint32_t registeredSprites = 0;
    uint32_t unsupportedSprites = 0;
    uint32_t layoutBatches = 0;
    uint32_t staticRevision = 0;
    uint32_t dynamicRevision = 0;
    bool hasParityResult = false;
    float parityPositionError = 0.f;
    float parityColorError = 0.f;
    bool hasGpuTiming = false;
    double lastGpuMs = 0.0;
};

class RendererCoordinator {
public:
    struct FramePlan {
        ExecutionPath path = ExecutionPath::Vanilla;
        RenderOwnership ownership = RenderOwnership::VanillaOwned;
        const char* reason = "renderer not prepared";
        bool requiresReference = false;
        bool requiresGpu = false;
    };

    RendererCoordinator();

    // --- Configuration -----------------------------------------------------
    void setConfig(const RendererConfig& config) { m_config = config; }
    const RendererConfig& config() const { return m_config; }

    // --- Session -----------------------------------------------------------
    void beginSession(uint64_t generation);
    void endSession();
    /// GL context loss / level teardown: every GPU resource is released and the
    /// ownership becomes invalid until a new session is prepared.
    void onContextLost();

    uint64_t sessionGeneration() const { return m_generation; }

    // --- Scene collection --------------------------------------------------
    /// Register a sprite. Returns the stable handle, or 0 when rejected.
    uint32_t registerSprite(const SpriteDescriptor& descriptor);
    void clearScene();

    /// Freeze the order. Rebuilt only when the descriptor set changed.
    bool prepareScene(std::string* error = nullptr);
    const BatchLayout& layout() const { return m_layout; }

    // --- Dynamic state -----------------------------------------------------
    bool onGroupCombinationChanged(uint32_t combinationId, const GroupCombinationState& state);
    bool onColorChannelChanged(uint16_t channel, const ColorChannelState& state);
    bool onObjectChanged(uint32_t spriteId, const ObjectDynamicState& state);

    // --- Capability and backend -------------------------------------------
    /// Record the result of a real context probe. Without one, the GPU path is
    /// never considered available.
    void setCapability(const GpuCapability& capability);
    bool capabilityProbed() const { return m_capability.probed; }
    const GpuCapability& capability() const { return m_capability; }

    /// Attach a backend that the HOST owns and that must outlive the
    /// coordinator. It is not deleted here.
    void attachBackend(GlesComputeBackend* backend);
    /// Parse the attached backend's status. True only when it is Ready.
    bool backendReady() const;
    /// The attached backend's own status text, or "NOT ATTACHED".
    const char* backendStatusText() const;

    // --- Frame planning ----------------------------------------------------
    /// Choose the path for this frame. Never grants a path whose requirements
    /// are not met.
    FramePlan planFrame(bool thermalConstrained);

    /// Build the CPU reference output for the current frame.
    bool evaluateReference(const CameraState& camera, SceneOutput& out) const;

    /// GPU output must be compared with the reference before ownership is
    /// granted, and on every frame in validation mode.
    ParityResult validateGpuOutput(const SceneOutput& gpu);

    /// Report the outcome of a GPU frame. Success grants GpuOwned; failure
    /// falls back for this frame and counts the failure.
    void reportGpuFrame(bool succeeded, const char* reason = nullptr);
    void reportCpuFrame();
    void reportVanillaFrame(const char* reason);

    // --- State -------------------------------------------------------------
    RenderOwnership ownership() const { return m_ownership; }
    RendererTier activeTier() const;
    bool transitionTo(RenderOwnership next);
    static bool transitionAllowed(RenderOwnership from, RenderOwnership to);

    /// The blocker that keeps ownership on vanilla, or empty when none.
    const std::string& activationBlocker() const { return m_blocker; }
    void setActivationBlocker(const std::string& blocker) { m_blocker = blocker; }

    const RendererStats& stats() const { return m_stats; }
    SceneObjectRegistry& registry() { return m_registry; }
    const SceneObjectRegistry& registry() const { return m_registry; }
    RenderDescriptorDatabase& descriptors() { return m_descriptors; }
    const RenderDescriptorDatabase& descriptors() const { return m_descriptors; }
    DynamicStateBridge& dynamic() { return m_dynamic; }
    const DynamicStateBridge& dynamic() const { return m_dynamic; }
    ComputeScheduler& scheduler() { return m_scheduler; }
    const ComputeScheduler& scheduler() const { return m_scheduler; }

    /// One-line status for the dashboard. Names the OWNER, not a hope.
    std::string statusLine() const;
    const char* gpuExecutionStatus() const;

private:
    RendererConfig m_config;
    SceneObjectRegistry m_registry;
    RenderDescriptorDatabase m_descriptors;
    DynamicStateBridge m_dynamic;
    CpuReferenceRenderer m_reference;
    ComputeScheduler m_scheduler;
    BatchLayout m_layout;
    GpuCapability m_capability;
    GlesComputeBackend* m_backend = nullptr;

    uint64_t m_generation = 0;
    bool m_scenePrepared = false;
    RenderOwnership m_ownership = RenderOwnership::VanillaOwned;
    std::string m_blocker = "RENDERER NOT PREPARED";
    RendererStats m_stats;
    uint32_t m_lastStaticRevision = 0;
    uint32_t m_lastDynamicRevision = 0;
    mutable SceneOutput m_referenceOutput;
    /// Reused staging for incremental dynamic uploads, so a change does not
    /// allocate on the frame path.
    std::vector<GroupCombinationState> m_groupScratch;
    std::vector<ColorChannelState> m_colorScratch;

    bool syncDynamicUploads(std::string* error);
};

} // namespace renderer
} // namespace fleetapex

#endif // FLEET_APEX_RENDERER_COORDINATOR_H
