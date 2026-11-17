export module wescene.scene:masked_region;
import rstd;

using namespace rstd::prelude;
using namespace rstd::literals;

// Masked effect passes that draw only the part of the layer their masks reach.
//
// A masked single-pass effect (waterwaves, shake, pulse...) writes the pixels of its input back unchanged wherever its
// mask is neutral, yet the pass runs over the whole layer composite. The pure parts live here: which passes are
// allowed (each rule checked against the stock effect's shader), the rectangle of the composite a pass can change, and
// which passes of a layer's chain go together in a run. BuildSceneRenderState turns them into scissored draws.
export namespace owe
{

enum class MaskedEffect : rstd::uint8_t
{
    WaterWaves,
    WaterFlow,
    Shake,
    Iris,
    Pulse,
    Nitro,
    Fire,
};

// An opacity mask is neutral where its red is 0; a flow map where red and green are 127, the middle of a byte
// (Wallpaper Engine's 0.498 leaves a flow of 7.8e-5 there, see MaskedPassPlan::neutral_shift).
enum class MaskKind : rstd::uint8_t
{
    Opacity,
    Flow,
};

inline constexpr rstd::int32_t kComboUnknown { -1 };

namespace masked_detail
{
constexpr float Abs(float v) { return v < 0.0f ? -v : v; }
} // namespace masked_detail

// What the allowlist reads from one parsed effect pass. Combos are the values the shader compiles with, the constants
// are known only when nothing animates, scripts or binds them to a property.
struct MaskedPassFacts {
    ref<str>      shader { ""_str }; // the material's shader, "effects/waterwaves"
    rstd::int32_t mask { kComboUnknown };
    rstd::int32_t background { kComboUnknown };
    rstd::int32_t write_alpha { kComboUnknown };
    rstd::int32_t blend_mode { kComboUnknown };
    rstd::int32_t audio { kComboUnknown };
    Option<float> strength;     // waterwaves, waterflow, shake
    Option<float> noise_amount; // iris
    Option<float> scale;        // iris: the larger component
    Option<float> distortion;   // fire
    Option<float> threshold;    // fire
    rstd::int32_t refract { kComboUnknown };
    // false when the pass has a texture bound at run time (a user property)
    bool textures_static { true };
};

struct MaskedInput {
    rstd::uint8_t slot {}; // g_Texture<slot>
    MaskKind      kind { MaskKind::Opacity };
    // a flow map is neutral within this many steps of 127: how far a texel may be from the middle before the pass
    // changes the pixel by more than a step of the 8 bit target
    rstd::int32_t tolerance { 1 };
};

struct MaskedPassPlan {
    MaskedEffect effect { MaskedEffect::WaterWaves };
    // The mask whose active texels bound the pass, and one more that limits it further: the pass changes a pixel
    // only where both are active, the second read `reach` (layer uv) away from the pixel
    MaskedInput         first;
    Option<MaskedInput> second;
    float               reach {};
    // A neutral flow map is not neutral to the bit: Wallpaper Engine's 0.498 against a texel of 127 / 255 leaves a
    // shift of 7.8e-5 of the texture (a third of a texel on 4000 texels), which a pass that scales the shift by
    // something near 1 applies to every pixel the region leaves out. The largest shift, in layer uv, such a pixel
    // gets; the pass is drawn by region only where that is below a step (MaskedShiftNegligible).
    float neutral_shift {};
    // How far (layer uv, on either axis) the shader reads its input from the pixel: the pass needs its input only in the
    // pixels it draws widened by this
    float read_reach {};
};

// The read reach of a pass whose shader constant is not known (a property can change it): any pixel may read any other
inline constexpr float kUnboundedReach { 2.0f };

inline constexpr float kFlowNeutralOffset { 7.84e-5f }; // (127 / 255 - 0.498) * 2

// A shift of s texels moves a bilinear sample by at most 255 s steps of an 8 bit channel (at an edge of full contrast),
// and the passes after it and the scaling to the screen make that a little more: a quarter of a step keeps the frames
// within one
inline constexpr float kNegligibleShiftTexels { 0.25f / 255.0f };

constexpr bool MaskedShiftNegligible(float shift_uv, rstd::int32_t comp_w, rstd::int32_t comp_h,
                                     float limit_texels = kNegligibleShiftTexels) {
    const float texels = shift_uv * static_cast<float>(comp_w > comp_h ? comp_w : comp_h);
    return texels <= limit_texels;
}

// ApplyBlending() of common_blending.h returns the base unchanged at opacity 0 for every mode but min (5) and max (10),
// which ignore the opacity
constexpr bool BlendKeepsBaseAtZero(rstd::int32_t mode) {
    return mode != kComboUnknown && mode != 5 && mode != 10;
}

// The passes the stock shaders let draw less (the comment of each case says what its shader does at a neutral mask).
// `None` for anything else: other effects, a mask that is off, or a setting that makes the pass change pixels outside
// its mask.
inline auto PlanMaskedPass(const MaskedPassFacts& facts) -> Option<MaskedPassPlan> {
    if (! facts.textures_static) return None();
    const auto shader = facts.shader;
    MaskedPassPlan plan;
    if (shader == "effects/waterwaves"_str) {
        // texCoord += ... * mask: at mask 0 the pixel samples its own position
        // the shift is sin^e * a unit direction * strength^2 * mask (with DUALWAVES a product of two such sines)
        if (facts.mask != 1) return None();
        plan.effect     = MaskedEffect::WaterWaves;
        plan.first      = { 1, MaskKind::Opacity };
        plan.read_reach = facts.strength.is_none() ? kUnboundedReach : *facts.strength * *facts.strength * 1.01f;
        return Some(rstd::move(plan));
    }
    if (shader == "effects/waterflow"_str) {
        // mix(albedo, flowAlbedo, length(flowMask)): a texel off the middle by a step already mixes in 1 % of a
        // sample two texels away, so only the middle itself is neutral (and then the mix is 1e-4)
        // The samples are read flow (at most 1.004) * strength * 0.1 * a cycle phase in [-0.5, 0.5] away
        plan.effect     = MaskedEffect::WaterFlow;
        plan.first      = { 1, MaskKind::Flow, 0 };
        plan.read_reach = facts.strength.is_none()
                              ? kUnboundedReach
                              : 0.0502f * masked_detail::Abs(*facts.strength) * 1.01f;
        return Some(rstd::move(plan));
    }
    if (shader == "effects/shake"_str) {
        // The offset is scaled by the flow map, so a pixel whose flow is neutral keeps its place but for the shift of
        // a neutral map; with a mask the pixel is mixed with its own position by the mask read at the shifted
        // position, so the mask only limits the pixels whose shift cannot reach it. The shift is at most amp^2 times
        // the offset (saturated, so at most 1) times the flow (at most 1.004), unless audio adds to the offset; the
        // strength has to be known for the bound.
        if (facts.audio != 0 || facts.strength.is_none()) return None();
        const float amp = *facts.strength;
        plan.effect     = MaskedEffect::Shake;
        plan.first      = { 1, MaskKind::Flow, 0 };
        if (facts.mask == 1) {
            plan.second = Some(MaskedInput { 3, MaskKind::Opacity });
            plan.reach  = amp * amp * 1.05f;
        }
        plan.read_reach    = amp * amp * 1.05f;
        plan.neutral_shift = amp * amp * kFlowNeutralOffset * 1.01f;
        return Some(rstd::move(plan));
    }
    if (shader == "effects/iris"_str) {
        // BACKGROUND mixes the eye color in by the mask read at the shifted position: at mask 0 that is the eye color
        if (facts.mask != 1 || facts.background != 0) return None();
        // The sample moves by v_TexCoordIris * mask: two sines summed (at most 2) plus the noise amount, times scale
        // * 0.001
        plan.effect     = MaskedEffect::Iris;
        plan.first      = { 1, MaskKind::Opacity };
        plan.read_reach = facts.noise_amount.is_none() || facts.scale.is_none()
                              ? kUnboundedReach
                              : (2.0f + masked_detail::Abs(*facts.noise_amount)) *
                                    masked_detail::Abs(*facts.scale) * 0.001f * 1.01f;
        return Some(rstd::move(plan));
    }
    if (shader == "effects/pulse"_str) {
        // mix(sample, albedo, mask); max(0, rgb) changes nothing in an 8 bit target
        if (facts.mask != 1) return None();
        plan.effect = MaskedEffect::Pulse;
        plan.first  = { 2, MaskKind::Opacity };
        return Some(rstd::move(plan));
    }
    if (shader == "effects/nitro"_str) {
        // blend *= mask, then ApplyBlending(.., 0); WRITEALPHA writes the blend (0) into alpha
        if (facts.mask != 1 || facts.write_alpha != 0 || ! BlendKeepsBaseAtZero(facts.blend_mode))
            return None();
        plan.effect = MaskedEffect::Nitro;
        plan.first  = { 2, MaskKind::Opacity };
        return Some(rstd::move(plan));
    }
    if (shader == "effects/fire"_str) {
        // streamBlend = smoothstep(threshold, .., ~0): zero for a threshold of 0 or more; the distortion and blend of
        // a flow a step off the middle are of the order of 1e-5, so the default tolerance is enough
        if (facts.threshold.is_none() || *facts.threshold < 0.0f ||
            ! BlendKeepsBaseAtZero(facts.blend_mode))
            return None();
        // REFRACT moves the sample by mix(flow, -flow, n) * background * 0.5 * n * |flow|^2 * distortion, at most about
        // the distortion
        if (facts.refract == kComboUnknown) return None();
        plan.effect     = MaskedEffect::Fire;
        plan.first      = { 1, MaskKind::Flow };
        plan.read_reach = facts.refract == 0 ? 0.0f
                          : facts.distortion.is_none()
                              ? kUnboundedReach
                              : 1.02f * masked_detail::Abs(*facts.distortion);
        return Some(rstd::move(plan));
    }
    return None();
}

// A rectangle of pixels or texels, [x0, x1) x [y0, y1), origin at the top left (row 0 of the image).
struct MaskedRect {
    rstd::int32_t x0 {}, y0 {}, x1 {}, y1 {};
    bool          empty() const { return x1 <= x0 || y1 <= y0; }
    long long     area() const {
        return empty() ? 0LL
                       : static_cast<long long>(x1 - x0) * static_cast<long long>(y1 - y0);
    }
    friend bool operator==(const MaskedRect& a, const MaskedRect& b) {
        return a.x0 == b.x0 && a.y0 == b.y0 && a.x1 == b.x1 && a.y1 == b.y1;
    }
};

// Decoded texels of a mask: `channels` bytes per texel (R8 1, RG88 2, RGBA8888 4), rows from the top.
struct MaskTexels {
    const rstd::uint8_t* data { nullptr };
    rstd::int32_t        width {}, height {}, channels {};
};

inline constexpr rstd::int32_t kFlowNeutral { 127 };

namespace masked_detail
{
inline long long FloorD(double v) {
    auto i = static_cast<long long>(v);
    return static_cast<double>(i) > v ? i - 1 : i;
}
inline long long CeilD(double v) {
    auto i = static_cast<long long>(v);
    return static_cast<double>(i) < v ? i + 1 : i;
}
} // namespace masked_detail

// The bounding box of the texels a mask is active at: red above 0 for an opacity mask; red or green more than
// `tolerance` from 127 for a flow map. Empty when none is. A mask that cannot carry the channels (a flow map with one)
// is reported as covering everything, as is one the pass cannot be sure about.
inline auto ScanMask(const MaskTexels& texels, MaskKind kind, rstd::int32_t tolerance = 1)
    -> MaskedRect {
    const MaskedRect all { 0, 0, texels.width, texels.height };
    if (texels.data == nullptr || texels.width <= 0 || texels.height <= 0 || texels.channels < 1)
        return all;
    if (kind == MaskKind::Flow && texels.channels < 2) return all;
    rstd::int32_t x0 = texels.width, y0 = texels.height, x1 = 0, y1 = 0;
    const auto    stride = static_cast<long long>(texels.channels);
    for (rstd::int32_t y = 0; y < texels.height; ++y) {
        const auto* row = texels.data + static_cast<long long>(y) * texels.width * stride;
        for (rstd::int32_t x = 0; x < texels.width; ++x) {
            const auto* texel  = row + static_cast<long long>(x) * stride;
            bool        active = false;
            if (kind == MaskKind::Opacity) {
                active = texel[0] != 0;
            } else {
                const auto r = static_cast<rstd::int32_t>(texel[0]) - kFlowNeutral;
                const auto g = static_cast<rstd::int32_t>(texel[1]) - kFlowNeutral;
                active       = r > tolerance || -r > tolerance || g > tolerance || -g > tolerance;
            }
            if (! active) continue;
            if (x < x0) x0 = x;
            if (x + 1 > x1) x1 = x + 1;
            if (y < y0) y0 = y;
            if (y + 1 > y1) y1 = y + 1;
        }
    }
    if (x1 <= x0 || y1 <= y0) return MaskedRect {};
    return { x0, y0, x1, y1 };
}

// How a mask texture covers the layer: the effect's vertex shader reads it at uv * (z / x, w / y) of its
// g_TextureNResolution (x, y the texture's size, z, w the image's inside it), so a texel of the decoded `data` size
// covers x / (data_w * z) of the layer's width.
struct MaskMapping {
    rstd::int32_t data_w {}, data_h {};
    float         tex_w {}, tex_h {};
    float         image_w {}, image_h {};
    // the sampler wraps coordinates past the texture's edge, so texels at one edge are read by pixels at the other
    bool repeat_x { false }, repeat_y { false };
};

// The pixels of a composite `comp_w` x `comp_h` the active texels reach: the texels widened by what a bilinear read
// (one texel) or a minified one (the mip level's footprint) mixes in, and `reach` (layer uv) for a mask read away from
// the pixel, then two pixels more, clamped to the composite. A texture the sampler repeats makes the axis whole when
// the widening wraps over its edge. Empty stays empty.
inline auto MaskToComposite(const MaskedRect& active, const MaskMapping& map, rstd::int32_t comp_w,
                            rstd::int32_t comp_h, float reach = 0.0f) -> MaskedRect {
    using namespace masked_detail;
    if (active.empty() || comp_w <= 0 || comp_h <= 0) return MaskedRect {};
    if (map.data_w <= 0 || map.data_h <= 0 || map.tex_w <= 0.0f || map.tex_h <= 0.0f ||
        map.image_w <= 0.0f || map.image_h <= 0.0f)
        return { 0, 0, comp_w, comp_h };
    // layer uv per texel
    const double su = static_cast<double>(map.tex_w) /
                      (static_cast<double>(map.data_w) * static_cast<double>(map.image_w));
    const double sv = static_cast<double>(map.tex_h) /
                      (static_cast<double>(map.data_h) * static_cast<double>(map.image_h));
    // texels per pixel: above 1 the sampler reads a coarser mip level, whose texels cover several
    const double mx = 1.0 / (su * static_cast<double>(comp_w));
    const double my = 1.0 / (sv * static_cast<double>(comp_h));
    auto         margin = [](double texels_per_pixel, double reach_texels) -> long long {
        const long long base = texels_per_pixel > 1.0 ? 2 + CeilD(4.0 * texels_per_pixel) : 1;
        return base + CeilD(reach_texels);
    };
    const auto mgx = margin(mx, static_cast<double>(reach) / su);
    const auto mgy = margin(my, static_cast<double>(reach) / sv);
    auto widen = [](long long lo, long long hi, long long margin_texels, long long size,
                    bool repeat, long long& out_lo, long long& out_hi) {
        lo -= margin_texels;
        hi += margin_texels;
        if (repeat) {
            if (lo < 0) hi = size;
            if (hi > size) lo = 0;
        }
        out_lo = lo < 0 ? 0 : lo;
        out_hi = hi > size ? size : hi;
    };
    long long tx0, tx1, ty0, ty1;
    widen(active.x0, active.x1, mgx, map.data_w, map.repeat_x, tx0, tx1);
    widen(active.y0, active.y1, mgy, map.data_h, map.repeat_y, ty0, ty1);
    auto to_pixels = [](long long lo, long long hi, double uv_per_texel, long long size,
                        rstd::int32_t& out_lo, rstd::int32_t& out_hi) {
        auto p0 = FloorD(static_cast<double>(lo) * uv_per_texel * static_cast<double>(size)) - 2;
        auto p1 = CeilD(static_cast<double>(hi) * uv_per_texel * static_cast<double>(size)) + 2;
        p0      = p0 < 0 ? 0 : (p0 > size ? size : p0);
        p1      = p1 < 0 ? 0 : (p1 > size ? size : p1);
        out_lo  = static_cast<rstd::int32_t>(p0);
        out_hi  = static_cast<rstd::int32_t>(p1);
    };
    MaskedRect result;
    to_pixels(tx0, tx1, su, comp_w, result.x0, result.x1);
    to_pixels(ty0, ty1, sv, comp_h, result.y0, result.y1);
    if (result.empty()) return MaskedRect {};
    return result;
}

inline auto IntersectRects(const MaskedRect& a, const MaskedRect& b) -> MaskedRect {
    if (a.empty() || b.empty()) return MaskedRect {};
    MaskedRect r { a.x0 > b.x0 ? a.x0 : b.x0,
                   a.y0 > b.y0 ? a.y0 : b.y0,
                   a.x1 < b.x1 ? a.x1 : b.x1,
                   a.y1 < b.y1 ? a.y1 : b.y1 };
    return r.empty() ? MaskedRect {} : r;
}

// What the first render graph made of a pass's masks: the pixels of the layer composite (of `width` x `height`) the
// pass can change. `usable` is false when a mask could not be read.
struct MaskedRegionState {
    bool          computed { false };
    bool          reported { false };
    bool          usable { false };
    MaskedRect    rect;
    rstd::int32_t width {}, height {};
};

// The pixels of a composite `comp_w` x `comp_h` a pass drawing `rect` reads its input at: `rect` widened by `reach` (layer
// uv) and two pixels of bilinear margin, clamped to the composite. Empty stays empty.
inline auto ReadRect(const MaskedRect& rect, float reach, rstd::int32_t comp_w, rstd::int32_t comp_h)
    -> MaskedRect {
    if (rect.empty()) return MaskedRect {};
    const long long rx = masked_detail::CeilD(static_cast<double>(reach) * comp_w) + 2;
    const long long ry = masked_detail::CeilD(static_cast<double>(reach) * comp_h) + 2;
    auto            clamp = [](long long v, long long hi) { return v < 0 ? 0LL : (v > hi ? hi : v); };
    return { static_cast<rstd::int32_t>(clamp(rect.x0 - rx, comp_w)),
             static_cast<rstd::int32_t>(clamp(rect.y0 - ry, comp_h)),
             static_cast<rstd::int32_t>(clamp(rect.x1 + rx, comp_w)),
             static_cast<rstd::int32_t>(clamp(rect.y1 + ry, comp_h)) };
}

inline bool RectContains(const MaskedRect& outer, const MaskedRect& inner) {
    return ! outer.empty() && outer.x0 <= inner.x0 && outer.y0 <= inner.y0 && inner.x1 <= outer.x1 &&
           inner.y1 <= outer.y1;
}

// Where the scratch copy of a layer's composite is known to equal the composite. A pass copies what it reads unless
// that is already valid (a pass that wrote the composite whole, or any other, makes it stale: Invalidate).
struct MaskedScratch {
    MaskedRect valid;
    bool       NeedsCopy(const MaskedRect& read) {
        if (RectContains(valid, read)) return false;
        valid = read;
        return true;
    }
    void Invalidate() { valid = MaskedRect {}; }
};

} // namespace owe
