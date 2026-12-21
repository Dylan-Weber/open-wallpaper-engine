module;

export module wescene.vulkan_render:scene_draw_policy;
import rstd;
import wescene.types;
import wescene.vulkan;
import vrento;

using namespace rstd::prelude;

export namespace owe::vulkan
{

// The colour half of a blend state; the alpha half stays translucent's (src alpha, inverse src alpha).
inline void SetColorBlend(VkPipelineColorBlendAttachmentState& state, VkBlendFactor src,
                          VkBlendFactor dst, VkBlendOp op = VK_BLEND_OP_ADD) {
    state.srcColorBlendFactor = src;
    state.dstColorBlendFactor = dst;
    state.colorBlendOp        = op;
    state.srcAlphaBlendFactor = VK_BLEND_FACTOR_SRC_ALPHA;
    state.dstAlphaBlendFactor = VK_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA;
}

inline void SetBlend(BlendMode bm, VkPipelineColorBlendAttachmentState& state) {
    state.blendEnable  = true;
    state.colorBlendOp = VK_BLEND_OP_ADD;
    state.alphaBlendOp = VK_BLEND_OP_ADD;
    switch (bm) {
    case BlendMode::Disable:
    case BlendMode::AlphaToCoverage:
    case BlendMode::Normal: state.blendEnable = false; break;
    case BlendMode::Translucent:
        state.srcColorBlendFactor = VK_BLEND_FACTOR_SRC_ALPHA;
        state.dstColorBlendFactor = VK_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA;
        state.srcAlphaBlendFactor = VK_BLEND_FACTOR_SRC_ALPHA;
        state.dstAlphaBlendFactor = VK_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA;
        break;
    case BlendMode::Additive:
        state.srcColorBlendFactor = VK_BLEND_FACTOR_SRC_ALPHA;
        state.dstColorBlendFactor = VK_BLEND_FACTOR_ONE;
        state.srcAlphaBlendFactor = VK_BLEND_FACTOR_SRC_ALPHA;
        state.dstAlphaBlendFactor = VK_BLEND_FACTOR_ONE;
        break;
    // Wallpaper Engine 2.9's modes (its D3D11 blend states): their alpha is translucent's, and
    // the colour blends with the shader's NATIVEBLENDPREP output
    case BlendMode::Screen:
        SetColorBlend(state, VK_BLEND_FACTOR_ONE, VK_BLEND_FACTOR_ONE_MINUS_SRC_COLOR);
        break;
    case BlendMode::Multiply:
        SetColorBlend(state, VK_BLEND_FACTOR_DST_COLOR, VK_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA);
        break;
    case BlendMode::Subtractive:
        SetColorBlend(state, VK_BLEND_FACTOR_SRC_ALPHA, VK_BLEND_FACTOR_ONE,
                      VK_BLEND_OP_REVERSE_SUBTRACT);
        break;
    case BlendMode::Exclusion:
        SetColorBlend(state, VK_BLEND_FACTOR_ONE_MINUS_DST_COLOR,
                      VK_BLEND_FACTOR_ONE_MINUS_SRC_COLOR);
        break;
    case BlendMode::Lighten:
        SetColorBlend(state, VK_BLEND_FACTOR_ONE, VK_BLEND_FACTOR_ONE, VK_BLEND_OP_MAX);
        break;
    case BlendMode::Darken:
        SetColorBlend(state, VK_BLEND_FACTOR_ONE, VK_BLEND_FACTOR_ONE, VK_BLEND_OP_MIN);
        break;
    case BlendMode::Modulate2x:
        SetColorBlend(state, VK_BLEND_FACTOR_DST_COLOR, VK_BLEND_FACTOR_SRC_COLOR);
        break;
    case BlendMode::NegativeTint:
        SetColorBlend(state, VK_BLEND_FACTOR_ONE_MINUS_DST_COLOR,
                      VK_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA);
        break;
    case BlendMode::InverseMultiply:
        SetColorBlend(state, VK_BLEND_FACTOR_ZERO, VK_BLEND_FACTOR_ONE_MINUS_SRC_COLOR);
        break;
    case BlendMode::ModulatedAdditive:
        SetColorBlend(state, VK_BLEND_FACTOR_DST_COLOR, VK_BLEND_FACTOR_ONE);
        break;
    }
}

inline void SetAlphaToCoverage(BlendMode bm, VkPipelineMultisampleStateCreateInfo& state) {
    state.alphaToCoverageEnable = bm == BlendMode::AlphaToCoverage;
}

inline void SetAlphaBlendWritePolicy(VkPipelineColorBlendAttachmentState& state,
                                     bool                                 writes_alpha) {
    if (writes_alpha) return;
    state.srcAlphaBlendFactor = VK_BLEND_FACTOR_ZERO;
    state.dstAlphaBlendFactor = VK_BLEND_FACTOR_ZERO;
}

inline void SetAttachmentLoadOp(BlendMode bm, VkAttachmentLoadOp& load_op) {
    switch (bm) {
    case BlendMode::Disable:
    case BlendMode::Normal: load_op = VK_ATTACHMENT_LOAD_OP_DONT_CARE; break;
    case BlendMode::Additive:
    case BlendMode::AlphaToCoverage:
    case BlendMode::Translucent:
    case BlendMode::Screen:
    case BlendMode::Multiply:
    case BlendMode::Subtractive:
    case BlendMode::Exclusion:
    case BlendMode::Lighten:
    case BlendMode::Darken:
    case BlendMode::Modulate2x:
    case BlendMode::NegativeTint:
    case BlendMode::InverseMultiply:
    case BlendMode::ModulatedAdditive: load_op = VK_ATTACHMENT_LOAD_OP_LOAD; break;
    }
}

inline bool EffectiveDepthWrite(const vrento::MaterialPipelineDesc& material) {
    // Consume the material owner's resolved depth policy independently of blending.
    return material.depth_write;
}

inline bool UsesDepthAttachment(const vrento::MaterialPipelineDesc& material) {
    return material.UsesDepthAttachment();
}

inline void SetDepthState(const vrento::MaterialPipelineDesc&    material,
                          VkPipelineDepthStencilStateCreateInfo& state) {
    state.depthTestEnable  = material.depth_test;
    state.depthWriteEnable = EffectiveDepthWrite(material);
    state.depthCompareOp   = ToVkType(material.depth_compare);
}

inline void SetCullMode(CullMode mode, VkPipelineRasterizationStateCreateInfo& state) {
    switch (mode) {
    case CullMode::Front: state.cullMode = VK_CULL_MODE_FRONT_BIT; break;
    case CullMode::Back: state.cullMode = VK_CULL_MODE_BACK_BIT; break;
    case CullMode::None: state.cullMode = VK_CULL_MODE_NONE; break;
    }
}

inline void SetRasterState(const vrento::MaterialPipelineDesc& material, bool depth_clamp_supported,
                           VkPipelineRasterizationStateCreateInfo& state) {
    SetCullMode(material.cull_mode, state);
    state.depthClampEnable        = material.depth_clamp && depth_clamp_supported;
    state.depthBiasEnable         = material.depth_bias;
    state.depthBiasConstantFactor = material.depth_bias_constant;
    state.depthBiasClamp          = material.depth_bias_clamp;
    state.depthBiasSlopeFactor    = material.depth_bias_slope;
}

inline String MsaaTwinName(ref<str> tex_name, VkSampleCountFlagBits samples) {
    return rstd::format("{}::msaa{}", tex_name, static_cast<unsigned>(samples));
}

} // namespace owe::vulkan
