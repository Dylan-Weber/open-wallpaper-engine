module;

#include <cmath>
#include <cstddef>

module wescene.pkg.puppet;
import rstd;

using namespace owe;
using namespace rstd::prelude;
using namespace rstd::literals;

namespace
{

usize Ix(rstd::uint32_t v) { return usize(static_cast<std::size_t>(v)); }

// the tolerance of Wallpaper Engine's point-in-triangle test (0xb727c5ac)
constexpr float kInside = -1.0e-5f;

float Clamp01(float v) { return v < 0.0f ? 0.0f : (v > 1.0f ? 1.0f : v); }

} // namespace

float BlendParameter::Clamp(float v) const noexcept {
    return v < min ? min : (v > max ? max : v);
}

float BlendParameter::Normalised(float v) const noexcept {
    const float span = max - min;
    return span != 0.0f ? (v - min) / span : 0.0f;
}

auto owe::ComputeBlendWeights(const BlendAnimation& blend, float x, float y) -> Vec<BlendWeight> {
    Vec<BlendWeight> out;
    const auto&      samples = blend.samples;
    const auto       count   = samples.len();
    if (count == usize()) return out;
    auto one = [&](rstd::uint32_t sample, float weight) {
        out.push(BlendWeight { .sample = sample, .weight = weight });
    };
    if (! blend.two_dimensional) {
        const auto last = static_cast<rstd::uint32_t>(count.to_primitive() - 1);
        // below or at the first sample, the first; at or above the last, the last
        if (! (x > samples[usize()].x)) {
            one(0, 1.0f);
            return out;
        }
        if (! (x < samples[Ix(last)].x)) {
            one(last, 1.0f);
            return out;
        }
        rstd::uint32_t upper = 1;
        while (samples[Ix(upper)].x < x) ++upper;
        const rstd::uint32_t lower = upper - 1;
        const float          a     = samples[Ix(lower)].x;
        const float          w     = Clamp01((x - a) / (samples[Ix(upper)].x - a));
        one(lower, 1.0f - w);
        one(upper, w);
        return out;
    }

    for (const auto& triangle : blend.triangles) {
        const auto& va = samples[Ix(triangle[usize(0)])];
        const auto& vb = samples[Ix(triangle[usize(1)])];
        const auto& vc = samples[Ix(triangle[usize(2)])];
        const float e1x = vb.x - va.x, e1y = vb.y - va.y;
        const float e2x = vc.x - va.x, e2y = vc.y - va.y;
        const float det = e2y * e1x - e2x * e1y;
        if (det == 0.0f) continue;
        const float inv = 1.0f / det;
        const float c2  = ((y - va.y) * e1x - (x - va.x) * e1y) * inv;
        const float c1  = ((x - va.x) * e2y - (y - va.y) * e2x) * inv;
        const float c0  = (1.0f - c1) - c2;
        if (c0 >= kInside && c1 >= kInside && c2 >= kInside) {
            one(triangle[usize(0)], c0 < 0.0f ? 0.0f : c0);
            one(triangle[usize(1)], c1 < 0.0f ? 0.0f : c1);
            one(triangle[usize(2)], c2 < 0.0f ? 0.0f : c2);
            return out;
        }
    }

    // outside the triangulation: the nearest point of its outline
    float          best   = 3.4028235e38f;
    float          along  = 0.0f;
    rstd::uint32_t first  = 0;
    rstd::uint32_t second = 0;
    for (const auto& edge : blend.edges) {
        const auto& a  = samples[Ix(edge[usize(0)])];
        const auto& b  = samples[Ix(edge[usize(1)])];
        const float dx = b.x - a.x, dy = b.y - a.y;
        const float l2 = dy * dy + dx * dx;
        float       s  = 0.0f;
        if (l2 > 0.0f) s = Clamp01(((x - a.x) * dx + (y - a.y) * dy) / l2);
        const float rx = x - (dx * s + a.x);
        const float ry = y - (dy * s + a.y);
        const float d2 = rx * rx + ry * ry;
        if (d2 < best) {
            best   = d2;
            along  = s;
            first  = edge[usize(0)];
            second = edge[usize(1)];
        }
    }
    one(first, 1.0f - along);
    one(second, along);
    return out;
}

float owe::EaseBlend(rstd::uint32_t flags, float p) noexcept {
    p = Clamp01(p);
    switch (flags & kEasingMask) {
    case 0: return p;
    case kEaseIn: return p * p;
    case kEaseOut: return (2.0f - p) * p;
    default: return (3.0f - (p + p)) * p * p;
    }
}

auto StateMachine::TargetNamed(ref<str> target) const -> Option<rstd::uint32_t> {
    for (usize i {}; i < targets.len(); ++i) {
        if (targets[i].name == target) return Some(static_cast<rstd::uint32_t>(i.to_primitive()));
    }
    return None();
}

auto AnimationGraph::ParameterNamed(ref<str> name) const -> Option<rstd::uint32_t> {
    for (usize i {}; i < parameters.len(); ++i) {
        if (parameters[i].name == name) return Some(static_cast<rstd::uint32_t>(i.to_primitive()));
    }
    return None();
}

auto AnimationGraph::BlendAnimationNamed(ref<str> name) const -> Option<rstd::uint32_t> {
    for (usize i {}; i < blend_animations.len(); ++i) {
        if (blend_animations[i].name == name)
            return Some(static_cast<rstd::uint32_t>(i.to_primitive()));
    }
    return None();
}

auto AnimationGraph::StateMachineNamed(ref<str> name) const -> Option<rstd::uint32_t> {
    for (usize i {}; i < state_machines.len(); ++i) {
        if (state_machines[i].name == name)
            return Some(static_cast<rstd::uint32_t>(i.to_primitive()));
    }
    return None();
}
