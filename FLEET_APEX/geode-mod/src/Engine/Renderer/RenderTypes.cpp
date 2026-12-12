#include "Engine/Renderer/RenderTypes.h"

namespace fleetapex {
namespace renderer {

const char* spriteKindName(SpriteKind kind) {
    switch (kind) {
        case SpriteKind::Base: return "base";
        case SpriteKind::Detail: return "detail";
        case SpriteKind::Glow: return "glow";
        case SpriteKind::Black: return "black";
    }
    return "unknown";
}

const char* blendKindName(BlendKind blend) {
    switch (blend) {
        case BlendKind::Disabled: return "opaque";
        case BlendKind::Alpha: return "alpha";
        case BlendKind::Additive: return "additive";
    }
    return "unknown";
}

const char* tierName(RendererTier tier) {
    switch (tier) {
        case RendererTier::Vanilla: return "VANILLA RENDERER";
        case RendererTier::CpuCustom: return "CPU CUSTOM RENDERER";
        case RendererTier::Gles31Compute: return "GPU RENDERER ACTIVE";
        case RendererTier::Extended: return "GPU RENDERER ACTIVE (EXTENDED DRAW)";
    }
    return "VANILLA RENDERER";
}

const char* tierId(RendererTier tier) {
    switch (tier) {
        case RendererTier::Vanilla: return "TIER_0_VANILLA";
        case RendererTier::CpuCustom: return "TIER_1_CPU_CUSTOM";
        case RendererTier::Gles31Compute: return "TIER_2_GLES31_COMPUTE";
        case RendererTier::Extended: return "TIER_3_EXTENDED";
    }
    return "TIER_0_VANILLA";
}

const char* ownershipName(RenderOwnership ownership) {
    switch (ownership) {
        case RenderOwnership::VanillaOwned: return "VANILLA OWNED";
        case RenderOwnership::DescriptorPending: return "DESCRIPTOR PENDING";
        case RenderOwnership::ReferenceValidation: return "REFERENCE VALIDATION";
        case RenderOwnership::GpuPreparing: return "GPU PREPARING";
        case RenderOwnership::GpuOwned: return "GPU OWNED";
        case RenderOwnership::CpuCustomOwned: return "CPU CUSTOM OWNED";
        case RenderOwnership::FallbackThisFrame: return "FALLBACK THIS FRAME";
        case RenderOwnership::InvalidGeneration: return "INVALID GENERATION";
    }
    return "VANILLA OWNED";
}

const char* ownershipId(RenderOwnership ownership) {
    switch (ownership) {
        case RenderOwnership::VanillaOwned: return "VANILLA_OWNED";
        case RenderOwnership::DescriptorPending: return "DESCRIPTOR_PENDING";
        case RenderOwnership::ReferenceValidation: return "REFERENCE_VALIDATION";
        case RenderOwnership::GpuPreparing: return "GPU_PREPARING";
        case RenderOwnership::GpuOwned: return "GPU_OWNED";
        case RenderOwnership::CpuCustomOwned: return "CPU_CUSTOM_OWNED";
        case RenderOwnership::FallbackThisFrame: return "FALLBACK_THIS_FRAME";
        case RenderOwnership::InvalidGeneration: return "INVALID_GENERATION";
    }
    return "VANILLA_OWNED";
}

} // namespace renderer
} // namespace fleetapex
