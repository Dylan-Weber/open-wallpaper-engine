#include <rstd/test/gtest.hpp>

#include <vector>

import rstd;
import wescene.scene;

using namespace rstd::prelude;
using namespace rstd::literals;

namespace
{

// A mask of `w` x `h` texels with `channels` bytes each, filled with `fill` in every channel.
struct Mask {
    int                        w, h, channels;
    std::vector<unsigned char> bytes;
    Mask(int width, int height, int count, unsigned char fill)
        : w(width), h(height), channels(count), bytes(size_t(width * height * count), fill) {}
    void set(int x, int y, unsigned char r, unsigned char g = 0, unsigned char b = 0,
             unsigned char a = 0) {
        unsigned char v[4] = { r, g, b, a };
        for (int c = 0; c < channels; ++c) bytes[size_t((y * w + x) * channels + c)] = v[c];
    }
    owe::MaskTexels texels() const { return { bytes.data(), w, h, channels }; }
};

owe::MaskedRect Rect(int x0, int y0, int x1, int y1) { return { x0, y0, x1, y1 }; }

// The stock effect's default settings: what a parsed pass hands the allowlist.
owe::MaskedPassFacts Facts(ref<str> shader) {
    owe::MaskedPassFacts facts;
    facts.shader = shader;
    return facts;
}

} // namespace

// ---- the active texels of a mask ---------------------------------------------------------------

TEST(MaskedRegionScan, OpacityMaskIsActiveWhereRedIsAboveZero) {
    Mask mask(8, 6, 1, 0);
    mask.set(2, 1, 1);
    mask.set(5, 3, 255);
    EXPECT_EQ(owe::ScanMask(mask.texels(), owe::MaskKind::Opacity), Rect(2, 1, 6, 4));
}

TEST(MaskedRegionScan, OpacityMaskReadsOnlyRed) {
    Mask mask(4, 4, 4, 0);
    // green, blue and alpha are set everywhere except one texel: only red decides
    for (int y = 0; y < 4; ++y)
        for (int x = 0; x < 4; ++x) mask.set(x, y, 0, 200, 200, 255);
    mask.set(3, 2, 9, 0, 0, 0);
    EXPECT_EQ(owe::ScanMask(mask.texels(), owe::MaskKind::Opacity), Rect(3, 2, 4, 3));
}

TEST(MaskedRegionScan, EmptyMaskHasNoActiveTexel) {
    Mask mask(8, 6, 1, 0);
    EXPECT_TRUE(owe::ScanMask(mask.texels(), owe::MaskKind::Opacity).empty());
    Mask flow(8, 6, 2, 127);
    EXPECT_TRUE(owe::ScanMask(flow.texels(), owe::MaskKind::Flow).empty());
}

TEST(MaskedRegionScan, FlowMapIsNeutralWithinOneStepOf127) {
    Mask flow(8, 6, 2, 127);
    flow.set(0, 0, 126, 128);
    flow.set(7, 5, 128, 126);
    EXPECT_TRUE(owe::ScanMask(flow.texels(), owe::MaskKind::Flow).empty());
    flow.set(1, 1, 129, 127);
    EXPECT_EQ(owe::ScanMask(flow.texels(), owe::MaskKind::Flow), Rect(1, 1, 2, 2));
}

TEST(MaskedRegionScan, FlowMapIsActiveInEitherChannel) {
    Mask flow(8, 6, 2, 127);
    flow.set(2, 4, 125, 127); // red below
    flow.set(6, 2, 127, 129); // green above
    EXPECT_EQ(owe::ScanMask(flow.texels(), owe::MaskKind::Flow), Rect(2, 2, 7, 5));
}

TEST(MaskedRegionScan, FlowMapOfRgbaReadsRedAndGreen) {
    Mask flow(4, 4, 4, 127);
    for (int y = 0; y < 4; ++y)
        for (int x = 0; x < 4; ++x) flow.set(x, y, 127, 127, 0, 0);
    EXPECT_TRUE(owe::ScanMask(flow.texels(), owe::MaskKind::Flow).empty());
    flow.set(1, 3, 127, 100, 0, 0);
    EXPECT_EQ(owe::ScanMask(flow.texels(), owe::MaskKind::Flow), Rect(1, 3, 2, 4));
}

TEST(MaskedRegionScan, ToleranceIsAParameter) {
    Mask flow(4, 4, 2, 127);
    flow.set(1, 1, 128, 127);
    EXPECT_TRUE(owe::ScanMask(flow.texels(), owe::MaskKind::Flow, 1).empty());
    EXPECT_EQ(owe::ScanMask(flow.texels(), owe::MaskKind::Flow, 0), Rect(1, 1, 2, 2));
}

TEST(MaskedRegionScan, MaskThatCannotBeReadCoversEverything) {
    // a flow map needs two channels; nothing to read at all
    Mask one(4, 4, 1, 0);
    EXPECT_EQ(owe::ScanMask(one.texels(), owe::MaskKind::Flow), Rect(0, 0, 4, 4));
    owe::MaskTexels none { nullptr, 4, 4, 1 };
    EXPECT_EQ(owe::ScanMask(none, owe::MaskKind::Opacity), Rect(0, 0, 4, 4));
}

// ---- from texels to composite pixels ------------------------------------------------------------

namespace
{
owe::MaskMapping Plain(int w, int h) {
    owe::MaskMapping map;
    map.data_w = w, map.data_h = h;
    map.tex_w = float(w), map.tex_h = float(h);
    map.image_w = float(w), map.image_h = float(h);
    return map;
}
} // namespace

TEST(MaskedRegionRect, ScalesTexelsToPixelsWithMargins) {
    // 8x8 mask on a 32x32 composite: a texel covers 4x4 pixels. Active texels (2,1)-(4,3) widen by one
    // texel to (1,0)-(5,4) = pixels (4,0)-(20,16), then two pixels each way
    auto rect = owe::MaskToComposite(Rect(2, 1, 4, 3), Plain(8, 8), 32, 32);
    EXPECT_EQ(rect, Rect(2, 0, 22, 18));
}

TEST(MaskedRegionRect, ClampsToTheComposite) {
    auto rect = owe::MaskToComposite(Rect(0, 0, 8, 8), Plain(8, 8), 32, 32);
    EXPECT_EQ(rect, Rect(0, 0, 32, 32));
    rect = owe::MaskToComposite(Rect(7, 7, 8, 8), Plain(8, 8), 32, 32);
    EXPECT_EQ(rect, Rect(22, 22, 32, 32));
}

TEST(MaskedRegionRect, TopRowsOfTheMaskAreTheTopRowsOfTheComposite) {
    // texture row 0 and composite row 0 are both the top of the image
    auto rect = owe::MaskToComposite(Rect(0, 0, 8, 1), Plain(8, 8), 64, 64);
    EXPECT_EQ(rect.y0, 0);
    EXPECT_EQ(rect.x0, 0);
    EXPECT_LT(rect.y1, 32);
    EXPECT_EQ(rect.x1, 64);
    auto bottom = owe::MaskToComposite(Rect(0, 7, 8, 8), Plain(8, 8), 64, 64);
    EXPECT_EQ(bottom.y1, 64);
    EXPECT_GT(bottom.y0, 32);
}

TEST(MaskedRegionRect, PaddedTextureCoversTheLayerByItsImageSize) {
    // an 8x8 texture whose image is the top left 4x4: the shader reads the mask at uv * (4 / 8) of the
    // texture, so a texel covers a quarter of the layer and texels 4 to 7 lie past its edge
    owe::MaskMapping map = Plain(8, 8);
    map.image_w = 4.0f, map.image_h = 4.0f;
    // texel (1,1) alone widens to (0,0)-(3,3) = uv 0..0.75 = pixels 0..48 of 64, then 2 more
    auto rect = owe::MaskToComposite(Rect(1, 1, 2, 2), map, 64, 64);
    EXPECT_EQ(rect, Rect(0, 0, 50, 50));
    // the last texel of the image reaches the composite's edge
    auto edge = owe::MaskToComposite(Rect(3, 3, 4, 4), map, 64, 64);
    EXPECT_EQ(edge, Rect(30, 30, 64, 64));
    // padding texels (past the image) map past the composite and change nothing
    EXPECT_TRUE(owe::MaskToComposite(Rect(6, 6, 7, 7), map, 64, 64).empty());
}

TEST(MaskedRegionRect, MinifiedMaskWidensByItsMipFootprint) {
    // a 64x64 mask on a 16x16 composite: 4 texels a pixel, so the sampler reads a coarser level
    auto rect = owe::MaskToComposite(Rect(32, 32, 33, 33), Plain(64, 64), 16, 16);
    // one texel of margin would be pixels 7..9; the footprint adds much more
    EXPECT_LT(rect.x0, 7);
    EXPECT_GT(rect.x1, 9);
    EXPECT_FALSE(rect.empty());
}

TEST(MaskedRegionRect, EmptyMaskStaysEmpty) {
    EXPECT_TRUE(owe::MaskToComposite(Rect(0, 0, 0, 0), Plain(8, 6), 32, 24).empty());
}

TEST(MaskedRegionRect, UnknownMappingCoversEverything) {
    owe::MaskMapping map;
    EXPECT_EQ(owe::MaskToComposite(Rect(1, 1, 2, 2), map, 32, 24), Rect(0, 0, 32, 24));
}

TEST(MaskedRegionRect, RepeatedAxisWrapsWhenTheMarginCrossesTheEdge) {
    owe::MaskMapping map = Plain(8, 8);
    // active at the left edge: with clamping the pixels stay at the left, repeating they reach the right edge too
    auto clamped = owe::MaskToComposite(Rect(0, 2, 1, 3), map, 32, 32);
    EXPECT_EQ(clamped.x0, 0);
    EXPECT_LT(clamped.x1, 16);
    map.repeat_x = true;
    auto repeated = owe::MaskToComposite(Rect(0, 2, 1, 3), map, 32, 32);
    EXPECT_EQ(repeated.x0, 0);
    EXPECT_EQ(repeated.x1, 32);
    // y did not repeat
    EXPECT_EQ(repeated.y0, clamped.y0);
    EXPECT_EQ(repeated.y1, clamped.y1);
}

TEST(MaskedRegionRect, ReachWidensByTheDistanceTheMaskIsReadAt) {
    auto near = owe::MaskToComposite(Rect(8, 8, 9, 9), Plain(16, 16), 64, 64);
    // 0.25 of the layer = 16 pixels more each way
    auto far = owe::MaskToComposite(Rect(8, 8, 9, 9), Plain(16, 16), 64, 64, 0.25f);
    EXPECT_LE(far.x0, near.x0 - 15);
    EXPECT_GE(far.x1, near.x1 + 15);
    EXPECT_LE(far.y0, near.y0 - 15);
    EXPECT_GE(far.y1, near.y1 + 15);
}

TEST(MaskedRegionRect, IntersectionOfTwoMasksKeepsOnlyTheOverlap) {
    EXPECT_EQ(owe::IntersectRects(Rect(0, 0, 10, 10), Rect(5, 4, 20, 8)), Rect(5, 4, 10, 8));
    EXPECT_TRUE(owe::IntersectRects(Rect(0, 0, 4, 4), Rect(4, 0, 8, 4)).empty());
    EXPECT_TRUE(owe::IntersectRects(Rect(0, 0, 4, 4), Rect(0, 0, 0, 0)).empty());
}

// ---- the allowlist ------------------------------------------------------------------------------

TEST(MaskedRegionPlan, WaterWavesNeedsItsOpacityMask) {
    auto facts = Facts("effects/waterwaves"_str);
    EXPECT_TRUE(owe::PlanMaskedPass(facts).is_none());
    facts.mask = 0;
    EXPECT_TRUE(owe::PlanMaskedPass(facts).is_none());
    facts.mask     = 1;
    facts.strength = Some(0.1f);
    auto plan      = owe::PlanMaskedPass(facts);
    ASSERT_TRUE(plan.is_some());
    EXPECT_TRUE(plan->effect == owe::MaskedEffect::WaterWaves);
    EXPECT_EQ(int(plan->first.slot), 1);
    EXPECT_TRUE(plan->first.kind == owe::MaskKind::Opacity);
    EXPECT_TRUE(plan->second.is_none());
}

TEST(MaskedRegionPlan, WaterFlowReadsItsFlowMap) {
    auto facts     = Facts("effects/waterflow"_str);
    facts.strength = Some(1.0f);
    auto plan      = owe::PlanMaskedPass(facts);
    ASSERT_TRUE(plan.is_some());
    EXPECT_TRUE(plan->effect == owe::MaskedEffect::WaterFlow);
    EXPECT_EQ(int(plan->first.slot), 1);
    EXPECT_TRUE(plan->first.kind == owe::MaskKind::Flow);
    // a texel a step off the middle mixes in 1 % of a sample a few texels away: only the middle is neutral
    EXPECT_EQ(plan->first.tolerance, 0);
    EXPECT_EQ(plan->neutral_shift, 0.0f);
}

TEST(MaskedRegionPlan, ShakeNeedsAKnownStrengthAndNoAudio) {
    auto facts  = Facts("effects/shake"_str);
    facts.mask  = 0;
    facts.audio = 0;
    // the strength bounds the shift: not known when it is animated, scripted or bound to a property
    EXPECT_TRUE(owe::PlanMaskedPass(facts).is_none());
    facts.strength = Some(0.1f);
    EXPECT_TRUE(owe::PlanMaskedPass(facts).is_some());
    // an audio response adds to the offset without a bound
    facts.audio = 1;
    EXPECT_TRUE(owe::PlanMaskedPass(facts).is_none());
}

TEST(MaskedRegionPlan, ShakeWithoutMaskIsLimitedByTheFlowMapAlone) {
    auto facts  = Facts("effects/shake"_str);
    facts.mask  = 0;
    facts.audio = 0;
    facts.strength   = Some(0.1f);
    auto plan   = owe::PlanMaskedPass(facts);
    ASSERT_TRUE(plan.is_some());
    EXPECT_TRUE(plan->effect == owe::MaskedEffect::Shake);
    EXPECT_TRUE(plan->first.kind == owe::MaskKind::Flow);
    EXPECT_EQ(int(plan->first.slot), 1);
    // a flow map a step off the middle already shifts by amp^2 * 0.0078: no tolerance
    EXPECT_EQ(plan->first.tolerance, 0);
    EXPECT_TRUE(plan->second.is_none());
}

TEST(MaskedRegionPlan, ShakeWithMaskIntersectsFlowAndOpacityReadAtTheShiftedPosition) {
    auto facts  = Facts("effects/shake"_str);
    facts.mask  = 1;
    facts.audio = 0;
    facts.strength   = Some(0.1f);
    auto plan   = owe::PlanMaskedPass(facts);
    ASSERT_TRUE(plan.is_some());
    EXPECT_EQ(int(plan->first.slot), 1);
    EXPECT_TRUE(plan->first.kind == owe::MaskKind::Flow);
    ASSERT_TRUE(plan->second.is_some());
    EXPECT_EQ(int(plan->second->slot), 3);
    EXPECT_TRUE(plan->second->kind == owe::MaskKind::Opacity);
    // the pixel is shifted by up to amp^2 times the offset and the flow (at most 1 and 1.004), plus a margin
    EXPECT_GT(plan->reach, 0.1f * 0.1f * 1.004f);
    EXPECT_LT(plan->reach, 0.1f * 0.1f * 1.1f);
}

TEST(MaskedRegionPlan, ShakeLeavesPixelsOutsideItsFlowMapShiftedByTheNeutralOffset) {
    auto facts  = Facts("effects/shake"_str);
    facts.mask  = 0;
    facts.audio = 0;
    facts.strength   = Some(0.1f);
    auto moderate   = owe::PlanMaskedPass(facts);
    ASSERT_TRUE(moderate.is_some());
    // amp^2 * 7.84e-5 of the layer: 0.0035 texel on 4395 texels, 0.9 of a step at an edge of full contrast
    EXPECT_NEAR(moderate->neutral_shift, 0.01f * 7.84e-5f * 1.01f, 1e-9f);
    EXPECT_FALSE(owe::MaskedShiftNegligible(moderate->neutral_shift, 3165, 4395));
    EXPECT_FALSE(owe::MaskedShiftNegligible(moderate->neutral_shift, 1920, 1080));
    // 0.0008 texel on a 1000 texel layer
    EXPECT_TRUE(owe::MaskedShiftNegligible(moderate->neutral_shift, 1000, 800));
    // a limit that lets more through
    EXPECT_TRUE(owe::MaskedShiftNegligible(moderate->neutral_shift, 3165, 4395, 1.0f / 255.0f));
    // amp 0.03: a tenth of the shift
    facts.strength   = Some(0.03f);
    auto slight = owe::PlanMaskedPass(facts);
    ASSERT_TRUE(slight.is_some());
    EXPECT_TRUE(owe::MaskedShiftNegligible(slight->neutral_shift, 3165, 4395));
    EXPECT_TRUE(owe::MaskedShiftNegligible(slight->neutral_shift, 5500, 4000));
}

TEST(MaskedRegionPlan, PassesWithoutAShiftAreAlwaysNegligible) {
    auto facts     = Facts("effects/waterwaves"_str);
    facts.mask     = 1;
    facts.strength = Some(0.1f);
    auto plan  = owe::PlanMaskedPass(facts);
    ASSERT_TRUE(plan.is_some());
    EXPECT_EQ(plan->neutral_shift, 0.0f);
    EXPECT_TRUE(owe::MaskedShiftNegligible(plan->neutral_shift, 16384, 16384));
}

TEST(MaskedRegionPlan, IrisNeedsItsMaskAndNoBackground) {
    auto facts         = Facts("effects/iris"_str);
    facts.mask         = 1;
    facts.background   = 0;
    facts.noise_amount = Some(0.5f);
    facts.scale        = Some(1.0f);
    auto plan          = owe::PlanMaskedPass(facts);
    ASSERT_TRUE(plan.is_some());
    EXPECT_EQ(int(plan->first.slot), 1);
    // BACKGROUND mixes the eye color in outside the mask
    facts.background = 1;
    EXPECT_TRUE(owe::PlanMaskedPass(facts).is_none());
    facts.background = 0;
    facts.mask       = 0;
    EXPECT_TRUE(owe::PlanMaskedPass(facts).is_none());
}

TEST(MaskedRegionPlan, PulseReadsItsMaskInSlot2) {
    auto facts = Facts("effects/pulse"_str);
    EXPECT_TRUE(owe::PlanMaskedPass(facts).is_none());
    facts.mask = 1;
    auto plan  = owe::PlanMaskedPass(facts);
    ASSERT_TRUE(plan.is_some());
    EXPECT_TRUE(plan->effect == owe::MaskedEffect::Pulse);
    EXPECT_EQ(int(plan->first.slot), 2);
}

TEST(MaskedRegionPlan, NitroThatWritesAlphaIsNotAllowed) {
    auto facts        = Facts("effects/nitro"_str);
    facts.mask        = 1;
    facts.write_alpha = 0;
    facts.blend_mode  = 22;
    auto plan         = owe::PlanMaskedPass(facts);
    ASSERT_TRUE(plan.is_some());
    EXPECT_EQ(int(plan->first.slot), 2);
    facts.write_alpha = 1;
    EXPECT_TRUE(owe::PlanMaskedPass(facts).is_none());
}

TEST(MaskedRegionPlan, NitroNeedsABlendModeThatKeepsTheBaseAtOpacityZero) {
    auto facts        = Facts("effects/nitro"_str);
    facts.mask        = 1;
    facts.write_alpha = 0;
    // min and max ignore the opacity
    facts.blend_mode = 5;
    EXPECT_TRUE(owe::PlanMaskedPass(facts).is_none());
    facts.blend_mode = 10;
    EXPECT_TRUE(owe::PlanMaskedPass(facts).is_none());
    facts.blend_mode = 0;
    EXPECT_TRUE(owe::PlanMaskedPass(facts).is_some());
    facts.blend_mode = 31;
    EXPECT_TRUE(owe::PlanMaskedPass(facts).is_some());
    facts.blend_mode = owe::kComboUnknown;
    EXPECT_TRUE(owe::PlanMaskedPass(facts).is_none());
}

TEST(MaskedRegionPlan, FireNeedsAThresholdOfZeroOrMore) {
    auto facts       = Facts("effects/fire"_str);
    facts.blend_mode = 0;
    facts.refract    = 0;
    // unknown (animated, bound...)
    EXPECT_TRUE(owe::PlanMaskedPass(facts).is_none());
    facts.threshold = Some(-0.1f);
    EXPECT_TRUE(owe::PlanMaskedPass(facts).is_none());
    facts.threshold = Some(0.0f);
    auto plan       = owe::PlanMaskedPass(facts);
    ASSERT_TRUE(plan.is_some());
    EXPECT_TRUE(plan->effect == owe::MaskedEffect::Fire);
    EXPECT_EQ(int(plan->first.slot), 1);
    EXPECT_TRUE(plan->first.kind == owe::MaskKind::Flow);
    // a flow a step off the middle blends and distorts by about 1e-5
    EXPECT_EQ(plan->first.tolerance, 1);
    facts.threshold = Some(0.3f);
    EXPECT_TRUE(owe::PlanMaskedPass(facts).is_some());
    facts.blend_mode = 10;
    EXPECT_TRUE(owe::PlanMaskedPass(facts).is_none());
}

TEST(MaskedRegionPlan, OtherEffectsAndBoundTexturesAreLeftAlone) {
    EXPECT_TRUE(owe::PlanMaskedPass(Facts("effects/blur"_str)).is_none());
    EXPECT_TRUE(owe::PlanMaskedPass(Facts("effects/workshop_waterwaves"_str)).is_none());
    EXPECT_TRUE(owe::PlanMaskedPass(Facts(""_str)).is_none());
    auto facts            = Facts("effects/waterwaves"_str);
    facts.mask            = 1;
    facts.textures_static = false;
    EXPECT_TRUE(owe::PlanMaskedPass(facts).is_none());
}

// ---- how far a pass reads from a pixel ------------------------------------------------------------

TEST(MaskedRegionRead, PulseAndNitroReadOnlyAtThePixel) {
    auto pulse = Facts("effects/pulse"_str);
    pulse.mask = 1;
    EXPECT_EQ(owe::PlanMaskedPass(pulse)->read_reach, 0.0f);
    auto nitro        = Facts("effects/nitro"_str);
    nitro.mask        = 1;
    nitro.write_alpha = 0;
    nitro.blend_mode  = 22;
    EXPECT_EQ(owe::PlanMaskedPass(nitro)->read_reach, 0.0f);
}

TEST(MaskedRegionRead, WaterWavesShiftByStrengthSquared) {
    auto facts     = Facts("effects/waterwaves"_str);
    facts.mask     = 1;
    facts.strength = Some(0.1f);
    auto plan      = owe::PlanMaskedPass(facts);
    ASSERT_TRUE(plan.is_some());
    // texCoord += sin^e * direction * strength^2 * mask, whatever DUALWAVES or PERSPECTIVE
    EXPECT_GT(plan->read_reach, 0.01f);
    EXPECT_LT(plan->read_reach, 0.0102f);
    // not known (animated, scripted or bound to a property): any pixel may read any other
    facts.strength = None();
    plan           = owe::PlanMaskedPass(facts);
    ASSERT_TRUE(plan.is_some());
    EXPECT_GE(plan->read_reach, 1.0f);
}

TEST(MaskedRegionRead, WaterFlowShiftByTheFlowTimesHalfACycle) {
    auto facts     = Facts("effects/waterflow"_str);
    facts.strength = Some(1.0f);
    auto plan      = owe::PlanMaskedPass(facts);
    ASSERT_TRUE(plan.is_some());
    // flow (at most 1.004) * strength * 0.1 * a cycle phase in [-0.5, 0.5]
    EXPECT_GT(plan->read_reach, 0.0502f);
    EXPECT_LT(plan->read_reach, 0.0512f);
    facts.strength = Some(2.0f);
    EXPECT_GT(owe::PlanMaskedPass(facts)->read_reach, 0.1004f);
    facts.strength = None();
    EXPECT_GE(owe::PlanMaskedPass(facts)->read_reach, 1.0f);
}

TEST(MaskedRegionRead, ShakeReadsAsFarAsItMovesTheMask) {
    auto facts     = Facts("effects/shake"_str);
    facts.mask     = 0;
    facts.audio    = 0;
    facts.strength = Some(0.1f);
    auto plan      = owe::PlanMaskedPass(facts);
    ASSERT_TRUE(plan.is_some());
    EXPECT_GT(plan->read_reach, 0.01f * 1.004f);
    EXPECT_LT(plan->read_reach, 0.011f);
}

TEST(MaskedRegionRead, IrisShiftByItsMotionTimesScale) {
    auto facts        = Facts("effects/iris"_str);
    facts.mask        = 1;
    facts.background  = 0;
    facts.noise_amount = Some(0.5f);
    facts.scale        = Some(1.0f);
    auto plan          = owe::PlanMaskedPass(facts);
    ASSERT_TRUE(plan.is_some());
    // (two sines summed, up to 2, plus the noise amount) * scale * 0.001
    EXPECT_GT(plan->read_reach, 2.5f * 0.001f);
    EXPECT_LT(plan->read_reach, 2.6f * 0.001f);
    facts.scale = Some(4.0f);
    EXPECT_GT(owe::PlanMaskedPass(facts)->read_reach, 10.0f * 0.001f);
    facts.scale = None();
    EXPECT_GE(owe::PlanMaskedPass(facts)->read_reach, 1.0f);
    facts.scale        = Some(1.0f);
    facts.noise_amount = None();
    EXPECT_GE(owe::PlanMaskedPass(facts)->read_reach, 1.0f);
}

TEST(MaskedRegionRead, FireRefractsOnlyWhenAsked) {
    auto facts       = Facts("effects/fire"_str);
    facts.blend_mode = 0;
    facts.refract    = 0;
    facts.threshold  = Some(0.0f);
    facts.refract    = 0;
    auto plan        = owe::PlanMaskedPass(facts);
    ASSERT_TRUE(plan.is_some());
    EXPECT_EQ(plan->read_reach, 0.0f);
    // the refraction moves by up to 0.5 * flow * |flow|^2 * distortion: about the distortion
    facts.refract    = 1;
    facts.distortion = Some(0.2f);
    plan             = owe::PlanMaskedPass(facts);
    ASSERT_TRUE(plan.is_some());
    EXPECT_GT(plan->read_reach, 0.2f);
    EXPECT_LT(plan->read_reach, 0.21f);
    facts.distortion = None();
    EXPECT_GE(owe::PlanMaskedPass(facts)->read_reach, 1.0f);
}

TEST(MaskedRegionRead, ReadRectWidensTheRegionByTheReachAndAMargin) {
    // a quarter of 100 pixels is 25, and two pixels of bilinear margin
    EXPECT_EQ(owe::ReadRect(Rect(40, 30, 60, 50), 0.25f, 100, 100), Rect(13, 3, 87, 77));
    // no reach: just the margin
    EXPECT_EQ(owe::ReadRect(Rect(40, 30, 60, 50), 0.0f, 100, 100), Rect(38, 28, 62, 52));
    // clamped to the composite
    EXPECT_EQ(owe::ReadRect(Rect(2, 2, 98, 98), 0.5f, 100, 80), Rect(0, 0, 100, 80));
    // the axes scale by their own size: 125 and 25 pixels
    EXPECT_EQ(owe::ReadRect(Rect(100, 100, 110, 110), 0.125f, 1000, 200), Rect(0, 73, 237, 137));
    EXPECT_TRUE(owe::ReadRect(Rect(0, 0, 0, 0), 0.1f, 100, 100).empty());
}

// ---- the scratch copy ---------------------------------------------------------------------------

TEST(MaskedRegionScratch, ContainsTellsWhetherARectLiesInsideAnother) {
    EXPECT_TRUE(owe::RectContains(Rect(0, 0, 10, 10), Rect(2, 3, 8, 9)));
    EXPECT_TRUE(owe::RectContains(Rect(0, 0, 10, 10), Rect(0, 0, 10, 10)));
    EXPECT_FALSE(owe::RectContains(Rect(0, 0, 10, 10), Rect(5, 5, 11, 9)));
    EXPECT_FALSE(owe::RectContains(Rect(0, 0, 0, 0), Rect(0, 0, 1, 1)));
}

TEST(MaskedRegionScratch, TheFirstPassCopiesWhatItReads) {
    owe::MaskedScratch scratch;
    EXPECT_TRUE(scratch.NeedsCopy(Rect(10, 10, 20, 20)));
    EXPECT_EQ(scratch.valid, Rect(10, 10, 20, 20));
}

TEST(MaskedRegionScratch, APassInsideWhatIsValidCopiesNothing) {
    owe::MaskedScratch scratch;
    EXPECT_TRUE(scratch.NeedsCopy(Rect(0, 0, 100, 100)));
    EXPECT_FALSE(scratch.NeedsCopy(Rect(10, 10, 20, 20)));
    EXPECT_EQ(scratch.valid, Rect(0, 0, 100, 100));
}

TEST(MaskedRegionScratch, APassOutsideStartsOverWithItsOwnRectangle) {
    owe::MaskedScratch scratch;
    EXPECT_TRUE(scratch.NeedsCopy(Rect(10, 10, 20, 20)));
    // only what the pass reads is copied: the old rectangle is no longer known to be valid
    EXPECT_TRUE(scratch.NeedsCopy(Rect(15, 15, 40, 40)));
    EXPECT_EQ(scratch.valid, Rect(15, 15, 40, 40));
    EXPECT_FALSE(scratch.NeedsCopy(Rect(20, 20, 30, 30)));
}

TEST(MaskedRegionScratch, AWholePassOverTheCompositeMakesEverythingStale) {
    owe::MaskedScratch scratch;
    EXPECT_TRUE(scratch.NeedsCopy(Rect(0, 0, 100, 100)));
    scratch.Invalidate();
    EXPECT_TRUE(scratch.NeedsCopy(Rect(10, 10, 20, 20)));
}
