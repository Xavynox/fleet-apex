/**
 * FLEET APEX v0.7.8 - Cocos2d atlas -> renderer adapter (Phase 3)
 *
 * ---------------------------------------------------------------------------
 * WHAT THIS ACCEPTS
 * ---------------------------------------------------------------------------
 * An OWNED COPY of the quads a Cocos2d sprite batch is about to submit:
 * positions, texture coordinates and per-vertex RGBA bytes, in the atlas's own
 * order. It never keeps an atlas pointer, a texture pointer or a game object
 * pointer past the call that produced the copy.
 *
 * The vertex layout mirrors `ccV3F_C4B_T2F` from cocos2d-x 2.2 exactly:
 *
 *     12 bytes  float x, y, z        (ccVertex3F)
 *      4 bytes  u8 r, g, b, a        (ccColor4B, non-premultiplied bytes)
 *      8 bytes  float u, v           (ccTex2F)
 *    ----------------------------------------------
 *     24 bytes per vertex, 96 per quad, quad order tl, bl, tr, br.
 *
 * Those field orders and types are VERIFIED_FROM_VERSIONED_SOURCE (cocos2d-x
 * 2.2 ccTypes.h). The `static_assert`s below fail the build if this translation
 * unit's compiler disagrees.
 *
 * ---------------------------------------------------------------------------
 * COORDINATE SPACE (the rule that prevents a double transform)
 * ---------------------------------------------------------------------------
 * `CCSprite::updateTransform()` bakes each sprite's own transform into the
 * atlas quad vertices, so the vertices are in BATCH-NODE LOCAL space. The batch
 * node's world transform is NOT in the vertices: at draw time it is already in
 * the GL modelview matrix, because `CCSpriteBatchNode::visit()` pushed it.
 *
 * Therefore this adapter stores vertices as `GeometrySpace::BatchNodeLocal` and
 * pairs them with the modelview and projection the draw actually used. The
 * consumer must apply `projection * modelview` exactly once and must NEVER
 * apply a SpriteDescriptor transform to this geometry. `makeModelViewProjection`
 * is the only supported way to build that matrix.
 *
 * ---------------------------------------------------------------------------
 * FAIL-OPEN
 * ---------------------------------------------------------------------------
 * A quad count above the adapter's capacity, a count that claims more quads
 * than the atlas capacity, a non-finite position or UV, or a zero texture name
 * rejects the WHOLE batch with a reason. A rejected batch keeps vanilla
 * rendering; no partial copy is ever exposed as usable.
 */

#ifndef FLEET_APEX_COCOS_BATCH_ADAPTER_HPP
#define FLEET_APEX_COCOS_BATCH_ADAPTER_HPP

#include "Engine/Renderer/RenderTypes.h"

#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

namespace fleetapex {
namespace renderer {

/// One atlas quad copy. The memory layout is the Cocos2d layout, deliberately.
struct CocosVertex {
    float x = 0.f;
    float y = 0.f;
    float z = 0.f;
    uint8_t r = 255;
    uint8_t g = 255;
    uint8_t b = 255;
    uint8_t a = 255;
    float u = 0.f;
    float v = 0.f;
};

static_assert(sizeof(CocosVertex) == 24, "Cocos2d vertex must be 12+4+8 bytes");

/// Vertices in the atlas's native order: top-left, bottom-left, top-right,
/// bottom-right. This order is preserved; it is never re-sorted.
struct CocosQuad {
    CocosVertex tl;
    CocosVertex bl;
    CocosVertex tr;
    CocosVertex br;
};

static_assert(sizeof(CocosQuad) == 96, "Cocos2d quad must be four 24-byte vertices");

/// Upper bound on the quads a single adapter will copy. A batch above it is
/// rejected (vanilla keeps drawing it) instead of allocating without limit.
constexpr size_t kMaxCocosQuadsPerBatch = 8192;

/// Which space the stored vertices are in. Only `BatchNodeLocal` is produced by
/// this build; the enum exists so a future capture that really has world-space
/// vertices cannot be silently misinterpreted.
enum class GeometrySpace : uint8_t { BatchNodeLocal = 0, World = 1 };

/// Batch category. PlayLayer level objects are separated from everything else,
/// because only they are candidates for a rendering path.
enum class BatchCategory : uint8_t {
    Unknown = 0,
    PlayLayerObjects,
    PlayLayerBlending,
    Particles,
    HUD,
    PauseMenu,
    Editor,
    Menu,
    ModCreated
};

const char* batchCategoryId(BatchCategory category);
const char* batchCategoryName(BatchCategory category);

/// Node-tree facts the hook can read cheaply. The adapter never walks a scene
/// graph itself: the caller states what it saw, and the classification rule is
/// pure and testable.
struct BatchIdentity {
    bool underPlayLayer = false;
    bool underPauseMenu = false;
    bool underEditor = false;
    bool underMenu = false;
    bool particleBatch = false;
    bool modCreated = false;
    /// FLEET APEX's own HUD node. It is a batch of its own and must never be
    /// mistaken for level geometry.
    bool fleetHud = false;
    /// Depth below the scene root, for diagnostics only.
    int depth = 0;
};

/// Pure classification. Precedence: ModCreated > PauseMenu > Editor > Menu >
/// PlayLayer. A batch that is under the PlayLayer but also under a pause menu
/// (a pause overlay is a child of the running scene) is a pause batch, not a
/// level batch, so diagnostic overlays are never offered as level geometry.
BatchCategory classifyBatch(const BatchIdentity& identity);

/// GL blend state as captured. Values are GL enums; they are compared, never
/// reinterpreted as a hardware guess.
struct CocosBlendState {
    uint32_t srcFactor = 0;
    uint32_t dstFactor = 0;
    uint32_t equation = 0;
};

/// Blending category used for eligibility. `Unknown` is never eligible.
enum class BlendClass : uint8_t { Alpha = 0, Additive, Premultiplied, Unknown };

/// Classify a captured blend function. `premultiplied` is the texture's own
/// flag, from the game, not from this module.
BlendClass classifyBlend(const CocosBlendState& blend, bool premultiplied);

/// v0.7.8.1 - second classification step, run once the GL blend state is known.
///
/// A level batch whose blend function is additive is the level's BLENDING batch
/// (the objects that are drawn with additive blending). The split is derived
/// from the blend state the game itself set, not from a guessed node member, so
/// an unexpected blend stays `PlayLayerObjects` instead of being reclassified.
/// Every other category is returned unchanged.
BatchCategory refineCategoryByBlend(BatchCategory category, BlendClass blendClass);

/// Texture and material state that belongs to a batch.
struct CocosMaterial {
    uint32_t textureName = 0;
    int textureWidth = 0;
    int textureHeight = 0;
    bool premultiplied = false;
    CocosBlendState blend;
    BlendClass blendClass = BlendClass::Unknown;
    /// GL program name in use when the batch was drawn. 0 means "none bound",
    /// which is never eligible for a custom draw.
    uint32_t programName = 0;
    /// GL context generation this material was observed under.
    uint32_t contextGeneration = 0;

    /// Two materials may share a draw only when every field that changes the
    /// pixels agrees.
    bool sameForDraw(const CocosMaterial& other) const;
};

/// Everything about a batch except its vertices.
struct CocosBatchHeader {
    uint64_t batchId = 0;
    uint64_t batchGeneration = 0;
    BatchCategory category = BatchCategory::Unknown;
    uint32_t atlasCapacity = 0;
    uint32_t activeQuads = 0;
    CocosMaterial material;
    /// Modelview and projection as they were when the batch drew.
    float modelView[16] = {1.f, 0.f, 0.f, 0.f, 0.f, 1.f, 0.f, 0.f,
                           0.f, 0.f, 1.f, 0.f, 0.f, 0.f, 0.f, 1.f};
    float projection[16] = {1.f, 0.f, 0.f, 0.f, 0.f, 1.f, 0.f, 0.f,
                            0.f, 0.f, 1.f, 0.f, 0.f, 0.f, 0.f, 1.f};
    /// Node-to-world matrix reported by Cocos2d independently of GL, used for
    /// the matrix parity gate. Never used to draw.
    float nodeToWorld[16] = {1.f, 0.f, 0.f, 0.f, 0.f, 1.f, 0.f, 0.f,
                             0.f, 0.f, 1.f, 0.f, 0.f, 0.f, 0.f, 1.f};
    bool nodeToWorldValid = false;
    /// Draw order inside the frame as observed (monotonic counter).
    uint32_t drawOrder = 0;
    GeometrySpace space = GeometrySpace::BatchNodeLocal;
};

/// The owned copy plus its validation result.
struct CocosBatchSnapshot {
    CocosBatchHeader header;
    std::vector<CocosQuad> quads;
    /// Indices of the quads that survived validation. With a clean batch this is
    /// simply 0..count-1; a gap is only possible when a caller asked to keep the
    /// valid subset, which this build does NOT do (whole-batch rejection).
    Rect localBounds{};
    Rect clipBounds{};          // scene-space bounds of the four corners
    bool valid = false;
    bool boundsFinite = false;
    /// Monotonic id. A consumer never confuses an old snapshot with a new one.
    uint64_t snapshotId = 0;
    /// LIFETIME (v0.7.8.1): the quad buffer is the adapter's own storage, swapped
    /// in without a copy. It stays readable until the next `begin()`/`abort()`
    /// or `onContextLost()`. A consumer must not hold it past that point, and
    /// the snapshot id is how a stale reference is detected.
    /// Exact reason when `valid` is false.
    std::string rejectReason;

    uint32_t quadCount() const { return static_cast<uint32_t>(quads.size()); }
    bool usable() const { return valid && !quads.empty(); }
    void reset();
};

/// Turns a captured header plus quad bytes into a validated owned snapshot.
class CocosBatchAdapter {
public:
    explicit CocosBatchAdapter(size_t maxQuads = kMaxCocosQuadsPerBatch);

    /// Validate the header and open the copy. False (with a reason) when the
    /// batch cannot be represented exactly. The buffer is reserved ONCE to the
    /// batch's quad count, so a capture never grows on the draw path.
    bool begin(const CocosBatchHeader& header, std::string* rejectReason);

    /// Writable destination for exactly `header.activeQuads` quads. Null when
    /// no copy is open.
    CocosQuad* writableQuads();
    size_t writableCount() const { return m_open ? m_target.size() : 0; }

    /// Validate every quad, compute bounds, publish the snapshot. False when a
    /// quad is not finite; the snapshot is then invalid and unusable.
    /// Publish is a buffer SWAP: no copy, no allocation, once the buffer has
    /// reached the batch size it is reused for every later batch.
    bool commit(std::string* rejectReason);

    /// Discard the open copy without publishing anything.
    void abort();

    const CocosBatchSnapshot& snapshot() const { return m_snapshot; }
    bool hasValidSnapshot() const { return m_snapshot.usable(); }
    uint64_t lastSnapshotId() const { return m_snapshot.snapshotId; }

    /// A batch with this snapshot id is still the newest one.
    bool isCurrent(uint64_t snapshotId) const {
        return snapshotId != 0 && snapshotId == m_snapshot.snapshotId && m_snapshot.usable();
    }

    /// Every texture name this adapter has seen, with its context generation, so
    /// a stale name can be refused after a context change.
    void onContextLost(uint32_t newGeneration);
    uint32_t contextGeneration() const { return m_contextGeneration; }
    bool textureStillValid(uint32_t textureName, uint32_t generation) const;
    size_t trackedTextures() const { return m_textureCount; }

    size_t maxQuads() const { return m_maxQuads; }
    uint64_t acceptedBatches() const { return m_accepted; }
    uint64_t rejectedBatches() const { return m_rejected; }
    uint64_t overflowBatches() const { return m_overflow; }
    uint64_t invalidGeometryBatches() const { return m_invalidGeometry; }

    // --- geometry helpers ---------------------------------------------------
    static bool vertexIsFinite(const CocosVertex& vertex);
    static bool quadIsFinite(const CocosQuad& quad);
    static Rect boundsOf(const CocosQuad* quads, size_t count);

    /// Clip-space position of one vertex, using a column-major GL matrix.
    static void transformMvp(const float mvp[16], const CocosVertex& vertex, float outClip[4]);

    /// `out = a * b` for column-major 4x4 matrices (apply b first).
    static void multiplyMat4(const float a[16], const float b[16], float out[16]);

    /// The ONLY supported model-view-projection builder for this geometry:
    /// `projection * modelView`, so the camera projection is applied once.
    static void makeModelViewProjection(const float modelView[16], const float projection[16],
                                        float out[16]);

    /// Matrix parity between the GL modelview captured at draw time and the
    /// node-to-world matrix Cocos2d reports. Element-wise, with a tolerance.
    static bool matricesAgree(const float a[16], const float b[16], float tolerance);

private:
    struct TextureRecord {
        uint32_t name = 0;
        uint32_t generation = 0;
    };

    void rememberTexture(uint32_t name);

    size_t m_maxQuads;
    bool m_open = false;
    CocosBatchSnapshot m_snapshot;
    std::vector<CocosQuad> m_target;
    uint64_t m_nextSnapshotId = 0;
    uint32_t m_contextGeneration = 1;

    static constexpr size_t kMaxTrackedTextures = 64;
    TextureRecord m_textures[kMaxTrackedTextures] = {};
    size_t m_textureCount = 0;

    uint64_t m_accepted = 0;
    uint64_t m_rejected = 0;
    uint64_t m_overflow = 0;
    uint64_t m_invalidGeometry = 0;
};

} // namespace renderer
} // namespace fleetapex

#endif // FLEET_APEX_COCOS_BATCH_ADAPTER_HPP
