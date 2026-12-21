module;

#include <algorithm>
#include <cmath>

module wescene.path;
import eigen;
import rstd;
import wescene.json;

using namespace owe;
using namespace owe::path;
using namespace rstd::prelude;
using namespace rstd::literals;

namespace
{

using Vec3 = Eigen::Vector3f;

// the largest width or length of a strip (wallpaper64.exe 0x1405e6f40)
constexpr float kMaxExtent = 1e8f;

auto Extent(float authored, float fallback) -> float {
    if (! (authored > 0.0f)) return fallback;
    return std::min(authored, kMaxExtent);
}

auto Clamp01(float value) -> float {
    if (! std::isfinite(value)) return 0.0f;
    return std::min(std::max(value, 0.0f), 1.0f);
}

// The strip's pairs of vertices, one pair for each point it passes along the path (FUN_140242040).
class StripWriter {
public:
    StripWriter(PathDeformStrip& strip, float width, float start, bool relative)
        : m_strip(strip), m_width(width), m_start(start), m_relative(relative) {}

    // `distance` is the point's place along the path, `u` how far along the strip it is
    void Emit(float distance, float u, const Vec3& position, const Vec3& tangent) {
        // the path's plane: the side is the tangent turned a quarter, the normal is +z
        const Vec3 side(-tangent.y(), tangent.x(), 0.0f);
        // a closed path's wrapped strip counts its distances from its own start
        const float shown = m_relative ? distance - m_start : distance;
        for (int which = 0; which < 2; ++which) {
            PathDeformVertex vertex;
            vertex.position = position + side * ((which == 0 ? 0.5f : -0.5f) * m_width);
            vertex.normal   = Vec3::UnitZ();
            vertex.tangent  = Eigen::Vector4f(tangent.x(), tangent.y(), tangent.z(), 1.0f);
            vertex.uv       = Eigen::Vector2f(u, static_cast<float>(which));
            vertex.distance = Eigen::Vector2f(shown, 0.0f);
            m_strip.vertices.push(rstd::move(vertex));
        }
    }

private:
    PathDeformStrip& m_strip;
    float            m_width;
    float            m_start;
    bool             m_relative;
};

} // namespace

auto PathDeformSettings::FromJson(const owe::Json& object) -> PathDeformSettings {
    PathDeformSettings settings;
    GetJsonValue(object, "pathdeform"_str, settings.enabled, false);
    i32 source {};
    GetJsonValue(object, "pathdeformsource"_str, source, false);
    settings.source = static_cast<int>(source.to_primitive());
    i32 mode {};
    GetJsonValue(object, "pathdeformmode"_str, mode, false);
    const auto raw_mode = mode.to_primitive();
    settings.mode = (raw_mode >= 0 && raw_mode <= 4) ? static_cast<PathDeformMode>(raw_mode)
                                                     : PathDeformMode::FixedLength;
    i32 orientation {};
    GetJsonValue(object, "pathdeformorientation"_str, orientation, false);
    settings.orientation = orientation.to_primitive() == 1 ? PathDeformOrientation::CameraFacing
                                                           : PathDeformOrientation::PathPlane;
    GetJsonValue(object, "pathdeformprogress"_str, settings.progress, false);
    GetJsonValue(object, "pathdeformalignstart"_str, settings.align_start, false);
    GetJsonValue(object, "pathdeformalignend"_str, settings.align_end, false);
    GetJsonValue(object, "pathdeformwidth"_str, settings.width, false);
    GetJsonValue(object, "pathdeformlength"_str, settings.length, false);
    GetJsonValue(object, "pathdeformfeather"_str, settings.feather, false);
    return settings;
}

auto PathDeformSettings::ResolvedWidth(float layer_height) const -> float {
    return Extent(width, layer_height);
}

auto PathDeformSettings::ResolvedLength(float layer_width) const -> float {
    return Extent(length, layer_width);
}

auto owe::path::BuildPathDeformStrip(const PathCurve& curve, const PathDeformSettings& settings,
                                     float width, float length) -> Option<PathDeformStrip> {
    // [I] text's per-character and per-word modes place glyphs, not a strip
    if (settings.mode == PathDeformMode::Characters || settings.mode == PathDeformMode::Words)
        return None();
    if (! curve.Valid() || ! (width > 0.0f) || ! (length > 0.0f)) return None();
    const float total = curve.Length();
    // a closed path's fixed-length strip wraps around the path's start
    const bool  wrap = curve.Closed() && settings.mode == PathDeformMode::FixedLength;
    const float p    = Clamp01(settings.progress);
    const float size = wrap ? std::min(length, total) : length;

    // the strip's interval along the path (FUN_140297f90)
    float start {}, end {};
    switch (settings.mode) {
    case PathDeformMode::FixedLength:
        if (wrap) {
            end   = p != 1.0f ? p * total : 0.0f;
            start = end - size;
        } else {
            const float s0 = settings.align_start ? 0.0f : -size;
            const float e0 = settings.align_start ? size : 0.0f;
            const float s1 = settings.align_end ? total - size : total;
            const float e1 = settings.align_end ? total : total + size;
            start          = (1.0f - p) * s0 + p * s1;
            end            = (1.0f - p) * e0 + p * e1;
        }
        break;
    case PathDeformMode::Stretch:
        start = 0.0f;
        end   = p * total;
        break;
    default:
        start = 0.0f;
        end   = total;
        break;
    }
    if (! (end - start > 0.0f) || ! std::isfinite(start) || ! std::isfinite(end)) return None();
    const float span = end - start;

    PathDeformStrip strip;
    strip.length = span;
    StripWriter writer(strip, width, start, wrap);
    const auto  at = [&](float distance) { return curve.Evaluate(distance / total, wrap); };
    const auto  boundary = [&](float distance, float u) {
        auto place = at(distance);
        if (place.is_some()) writer.Emit(distance, u, (*place).position, (*place).tangent);
    };
    // the polyline's samples that lie inside the strip once the path is moved by `offset`
    const auto walk = [&](float offset) {
        const float first = wrap ? start : std::max(start, 0.0f);
        const auto  samples = curve.Samples();
        usize       index {};
        while (index < samples.len() && ! (first < offset + samples[index].distance)) ++index;
        for (; index < samples.len(); ++index) {
            const auto& sample   = samples[index];
            const float distance = offset + sample.distance;
            if (end <= distance) break;
            writer.Emit(distance, (distance - start) / span, sample.position, sample.tangent);
        }
    };

    boundary(start, 0.0f);
    if (! wrap && start < 0.0f && 0.0f < end) boundary(0.0f, -start / span);
    if (wrap && start < 0.0f) walk(-total);
    walk(0.0f);
    boundary(end, 1.0f);

    // the quads between the pairs
    const auto pairs = strip.vertices.len() / usize(2);
    for (usize pair {}; pair + usize(1) < pairs; ++pair) {
        const auto base = rstd::as_cast<u32>(pair * usize(2)).to_primitive();
        const rstd::uint32_t quad[6] = { base, base + 1u, base + 2u, base + 1u, base + 3u, base + 2u };
        for (const auto index : quad) strip.indices.push(rstd::uint32_t(index));
    }
    if (strip.indices.is_empty()) return None();
    return Some(rstd::move(strip));
}

auto owe::path::PathDeformRevealFor(const PathDeformSettings& settings, float strip_length)
    -> PathDeformReveal {
    if (settings.mode != PathDeformMode::Reveal) return {};
    const float t = Clamp01(settings.progress);
    const float f = std::isfinite(settings.feather) ? std::max(settings.feather, 0.0f) : 0.0f;
    return PathDeformReveal { .x = std::min(t * (f + strip_length), strip_length),
                              .y = std::min(f, (1.0f - t) * (f + strip_length)) };
}
