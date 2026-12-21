module;

#include <cmath>
#include <cstddef>
#include <limits>
#include <utility>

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

// Wallpaper Engine's constants (wallpaper64.exe 0x1405e6ae0 and 0x1405e6ad0)
constexpr float kEpsilon       = 1e-7f;
constexpr float kEpsilonSquare = 1e-12f;
constexpr float kTangentSquare = 1e-7f;
// at most this many samples (the flattening's depth is limited by it)
constexpr unsigned kMaxSamples = 65536;
constexpr int      kMaxDepth   = 10;

bool Finite(const Vec3& value) { return std::isfinite(value.x()) && std::isfinite(value.y()) && std::isfinite(value.z()); }

// The tangent at a point from the vectors to the previous point (d1, length a) and to the next
// (d2, length b): a central difference weighted by the other side's length (FUN_140293bb0).
Vec3 InteriorTangent(const Vec3& d1, float a, const Vec3& d2, float b) {
    if (a > kEpsilon) {
        if (b <= kEpsilon) return d1 / a;
        const float w1 = b / ((a + b) * a);
        const float w2 = a / ((a + b) * b);
        const Vec3  sum = d1 * w1 + d2 * w2;
        const float norm = sum.norm();
        return norm <= kEpsilon ? Vec3 { Vec3::Zero() } : Vec3 { sum / norm };
    }
    if (b > kEpsilon) return d2 / b;
    return Vec3::Zero();
}

// `value` mirrored in the plane across `normal` (unit): the end point's tangent is its
// neighbour's turned about the chord to it.
Vec3 Reflect(const Vec3& value, const Vec3& normal) { return value - 2.0f * value.dot(normal) * normal; }

// An Auto point's handles (FUN_140297260): `previous` and `next` are its neighbours (wrapping on a
// closed path), `beyond` the one past the neighbour on an open path's end point.
void ResolveAutoHandles(PathPoint& point, const PathPoint* previous, const PathPoint* next,
                        const PathPoint* beyond) {
    Vec3 d1 = Vec3::Zero(), d2 = Vec3::Zero();
    if (previous == nullptr) {
        if (next != nullptr) d1 = d2 = next->position - point.position;
    } else {
        d1 = point.position - previous->position;
        d2 = next != nullptr ? Vec3 { next->position - point.position } : d1;
    }
    const float a = d1.norm();
    const float b = d2.norm();

    Vec3 tangent;
    if (previous != nullptr || beyond == nullptr || b <= kEpsilon) {
        if (next != nullptr || beyond == nullptr || a <= kEpsilon) {
            tangent = InteriorTangent(d1, a, d2, b);
        } else {
            // the last point of an open path: the tangent at the point before it, turned about d1
            const Vec3  d3     = previous->position - beyond->position;
            const Vec3  before = InteriorTangent(d3, d3.norm(), d1, a);
            tangent            = Reflect(-before, d1 / a);
        }
    } else {
        // the first point of an open path: the tangent at the next one, turned about d2
        const Vec3 d3   = beyond->position - next->position;
        const Vec3 over = InteriorTangent(d2, b, d3, d3.norm());
        tangent         = Reflect(-over, d2 / b);
    }

    // a handle is a third of its segment when the tangent runs along it, and longer-reaching
    // (up to |d| / 1.5... of it) the more the tangent turns away
    const float c1 = std::fmin(std::fmax(tangent.dot(d1) / std::fmax(a, kEpsilon), 0.0f), 1.0f);
    const float c2 = std::fmin(std::fmax(tangent.dot(d2) / std::fmax(b, kEpsilon), 0.0f), 1.0f);
    point.incoming = -tangent * (a / ((c1 + 1.0f) * 1.5f));
    point.outgoing = tangent * (b / ((c2 + 1.0f) * 1.5f));
}

// FUN_140297120: each point's handles by its mode.
void ResolveHandles(Vec<PathPoint>& points, bool closed) {
    const auto count = static_cast<std::size_t>(points.len().to_primitive());
    for (std::size_t index = 0; index < count; ++index) {
        auto& point = points[usize(index)];
        switch (point.mode) {
        case HandleMode::Corner:
            point.incoming = Vec3::Zero();
            point.outgoing = Vec3::Zero();
            break;
        case HandleMode::Mirror: point.incoming = -point.outgoing; break;
        case HandleMode::Independent: break;
        case HandleMode::Auto: {
            const PathPoint* previous = nullptr;
            const PathPoint* next     = nullptr;
            const PathPoint* beyond   = nullptr;
            if (index == 0) {
                if (closed && count >= 2) previous = &points[usize(count - 1)];
            } else {
                previous = &points[usize(index - 1)];
            }
            if (index + 1 < count) {
                next = &points[usize(index + 1)];
            } else if (closed && count >= 2) {
                next = &points[usize(0)];
            }
            // an open path's end points look one further, to turn the neighbour's tangent
            if (! closed && count > 2) {
                if (index == 0) beyond = &points[usize(2)];
                else if (index + 1 == count) beyond = &points[usize(count - 3)];
            }
            // the neighbours' handles are not read, so working in place is safe
            PathPoint copy = point;
            ResolveAutoHandles(copy, previous, next, beyond);
            point.incoming = copy.incoming;
            point.outgoing = copy.outgoing;
        } break;
        }
    }
}

struct Bezier {
    Vec3 p0, p1, p2, p3;
};

// FUN_140293970: the curve's derivative at t, falling back to a control leg and then the chord
// where it vanishes.
Vec3 Derivative(const Bezier& curve, float t) {
    const float s = 1.0f - t;
    Vec3        d = (curve.p1 - curve.p0) * (3.0f * s * s) + (curve.p2 - curve.p1) * (6.0f * s * t) +
             (curve.p3 - curve.p2) * (3.0f * t * t);
    if (d.squaredNorm() <= kTangentSquare) {
        d = t >= 0.5f ? Vec3 { curve.p3 - curve.p2 } : Vec3 { curve.p1 - curve.p0 };
        if (d.squaredNorm() <= kTangentSquare) d = curve.p3 - curve.p0;
    }
    return d;
}

// FUN_14029b600: the squared distance from a point to a segment.
float SegmentDistanceSquared(const Vec3& point, const Vec3& a, const Vec3& b) {
    const Vec3  leg    = b - a;
    const float length = leg.squaredNorm();
    float       along  = 0.0f;
    if (length > kEpsilon) along = std::fmin(std::fmax((point - a).dot(leg) / length, 0.0f), 1.0f);
    return (point - (a + leg * along)).squaredNorm();
}

// FUN_140293d90: two directions within an angle: not opposed, and sin^2 of the angle at most
// `tolerance`.
bool Aligned(const Vec3& a, const Vec3& b, float tolerance) {
    if (a.dot(b) < 0.0f) return false;
    return a.cross(b).squaredNorm() <= a.squaredNorm() * b.squaredNorm() * tolerance;
}

struct Flattener {
    Vec<PathSample>& samples;
    float            tolerance;
    float            angle_tolerance;

    // FUN_140297b20: appends a sample, its distance the polyline's so far; a direction that is
    // nothing falls back to the step from the last sample, then to the last sample's direction,
    // then to x.
    void Append(const Vec3& position, const Vec3& derivative) {
        if (! Finite(position)) return;
        const bool  first = samples.is_empty();
        const auto  last  = first ? PathSample {} : samples[samples.len() - usize(1)];
        const float distance = first ? 0.0f : (position - last.position).norm() + last.distance;
        if (! std::isfinite(distance)) return;
        Vec3 tangent = derivative;
        if (! Finite(tangent) || tangent.squaredNorm() <= kTangentSquare) {
            tangent = first ? Vec3 { Vec3::UnitX() } : Vec3 { position - last.position };
            if (tangent.squaredNorm() <= kTangentSquare) {
                tangent = first ? Vec3 { Vec3::UnitX() } : last.tangent;
            }
        }
        samples.push(PathSample { .position = position,
                                  .tangent  = tangent / tangent.norm(),
                                  .distance = distance });
    }

    // FUN_1402978a0: a piece is one line once its depth runs out or its control points sit within
    // the tolerance of the chord and both ends run along it; else it halves.
    void Flatten(const Bezier& curve, int depth) {
        if (depth > 0) {
            bool flat = SegmentDistanceSquared(curve.p1, curve.p0, curve.p3) <= tolerance &&
                        SegmentDistanceSquared(curve.p2, curve.p0, curve.p3) <= tolerance;
            if (flat) {
                const Vec3 chord = curve.p3 - curve.p0;
                flat             = Aligned(Derivative(curve, 0.0f), chord, angle_tolerance) &&
                       Aligned(Derivative(curve, 1.0f), chord, angle_tolerance);
            }
            if (! flat) {
                const Vec3 q0 = (curve.p0 + curve.p1) * 0.5f;
                const Vec3 q1 = (curve.p1 + curve.p2) * 0.5f;
                const Vec3 q2 = (curve.p2 + curve.p3) * 0.5f;
                const Vec3 r0 = (q0 + q1) * 0.5f;
                const Vec3 r1 = (q1 + q2) * 0.5f;
                const Vec3 s  = (r0 + r1) * 0.5f;
                Flatten(Bezier { curve.p0, q0, r0, s }, depth - 1);
                Flatten(Bezier { s, r1, q2, curve.p3 }, depth - 1);
                return;
            }
        }
        Append(curve.p3, Derivative(curve, 1.0f));
    }
};

// the deepest halving that keeps the samples within 65536 (FUN_140295470)
int DepthFor(std::size_t segments) {
    int depth = 0;
    for (int candidate = 1; candidate <= kMaxDepth; ++candidate) {
        const unsigned long long samples = segments * ((1ull << candidate) + 1ull);
        if (samples > kMaxSamples) return depth;
        depth = candidate;
    }
    return depth;
}

} // namespace

auto owe::path::TransformEvaluation(const Eigen::Matrix4f& matrix, const PathEvaluation& evaluation)
    -> Option<PathEvaluation> {
    const Eigen::Vector4f moved =
        matrix * Eigen::Vector4f(evaluation.position.x(), evaluation.position.y(), evaluation.position.z(), 1.0f);
    const Vec3 tangent = matrix.block<3, 3>(0, 0) * evaluation.tangent;
    if (! Finite(tangent) || ! Finite(moved.head<3>()) || tangent.squaredNorm() <= kEpsilonSquare)
        return None();
    return Some(PathEvaluation { .position = moved.head<3>(), .tangent = tangent.normalized() });
}

auto PathCurve::Build(const PathDefinition& definition) -> PathCurve {
    PathCurve curve;
    curve.m_closed = definition.closed;
    for (const auto& point : definition.points) curve.m_points.push(PathPoint(point));
    ResolveHandles(curve.m_points, curve.m_closed);

    const auto count = static_cast<std::size_t>(curve.m_points.len().to_primitive());
    // [I] the quality is held to 0..2: the tolerance of a coarse path is 4 times a fine one's
    const int  quality  = definition.quality < 0 ? 0 : (definition.quality > 2 ? 2 : definition.quality);
    const float shift   = static_cast<float>(1 << (2 - quality));
    const float squared = shift * shift;
    Flattener   flattener { curve.m_samples, squared * 0.0625f, squared * 0.0025f };

    const std::size_t segments = count < 2 ? 0 : count - (curve.m_closed ? 0 : 1);
    const int         depth    = DepthFor(segments);
    const auto bezier = [&](std::size_t index) {
        const auto& from = curve.m_points[usize(index)];
        const auto& to   = curve.m_points[usize((index + 1) % count)];
        return Bezier { from.position,
                        from.position + from.outgoing,
                        to.position + to.incoming,
                        to.position };
    };
    if (count > 0) {
        if (segments > 0) {
            const auto first = bezier(0);
            flattener.Append(first.p0, Derivative(first, 0.0f));
        } else {
            flattener.Append(curve.m_points[usize(0)].position, Vec3::UnitX());
        }
    }
    for (std::size_t index = 0; index < segments; ++index) {
        const auto piece = bezier(index);
        // [I] a later segment's start repeats the last sample's place with its own direction, so a
        // corner keeps both; the exact derivative parameter is not readable from the decompile
        if (index > 0) flattener.Append(piece.p0, Derivative(piece, 0.0f));
        flattener.Flatten(piece, depth);
    }
    if (! curve.m_samples.is_empty())
        curve.m_length = curve.m_samples[curve.m_samples.len() - usize(1)].distance;
    return curve;
}

void PathCurve::Rebuild(const PathDefinition& definition) const {
    auto next = Build(definition);
    m_closed  = next.m_closed;
    m_length  = next.m_length;
    m_points  = rstd::move(next.m_points);
    m_samples = rstd::move(next.m_samples);
    ++m_revision;
}

auto PathCurve::Evaluate(float progress, bool wrap) const -> Option<PathEvaluation> {
    if (m_samples.is_empty()) return None();
    if (! std::isfinite(progress)) progress = 0.0f;
    if (m_closed && wrap) progress -= std::floor(progress);
    else progress = std::fmin(std::fmax(progress, 0.0f), 1.0f);
    const float target = progress * m_length;

    // the first sample whose distance reaches the target
    std::size_t low = 0, high = static_cast<std::size_t>(m_samples.len().to_primitive());
    const auto  total = high;
    while (low < high) {
        const auto middle = (low + high) / 2;
        if (m_samples[usize(middle)].distance < target) low = middle + 1;
        else high = middle;
    }
    if (low == 0 || low >= total) {
        const auto& edge = m_samples[usize(low >= total ? total - 1 : 0)];
        return Some(PathEvaluation { .position = edge.position, .tangent = edge.tangent });
    }
    const auto& before = m_samples[usize(low - 1)];
    const auto& after  = m_samples[usize(low)];
    const float span   = after.distance - before.distance;
    const float along  = span < kEpsilon ? 0.0f : (target - before.distance) / span;
    Vec3        tangent = before.tangent + (after.tangent - before.tangent) * along;
    tangent             = tangent.squaredNorm() <= kTangentSquare ? after.tangent : Vec3 { tangent.normalized() };
    return Some(PathEvaluation { .position = before.position + (after.position - before.position) * along,
                                 .tangent  = tangent });
}

auto PathCurve::Nearest(const Eigen::Matrix4f& to_space, const Vec3& point, float low,
                        float high) const -> Option<PathNearest> {
    if (! Valid() || m_samples.len() < usize(2)) return None();
    if (high < low) std::swap(low, high);
    const float from = low * m_length;
    const float to   = high * m_length;
    const auto  moved = [&](const Vec3& value) -> Vec3 {
        return (to_space * Eigen::Vector4f(value.x(), value.y(), value.z(), 1.0f)).head<3>();
    };

    float best = std::numeric_limits<float>::infinity(), best_distance = 0.0f;
    bool  found = false;
    const auto count = static_cast<std::size_t>(m_samples.len().to_primitive());
    for (std::size_t index = 1; index < count; ++index) {
        const auto& start = m_samples[usize(index - 1)];
        const auto& end   = m_samples[usize(index)];
        if (! (from <= end.distance && start.distance <= to && start.distance < end.distance)) continue;
        const Vec3  a      = moved(start.position);
        const Vec3  leg    = moved(end.position) - a;
        const float length = leg.squaredNorm();
        const float span   = end.distance - start.distance;
        const float raw    = length > kEpsilonSquare ? (point - a).dot(leg) / length : 0.0f;
        // the part of the segment inside the range
        const float lower = std::fmax((from - start.distance) / span, 0.0f);
        const float upper = std::fmin((to - start.distance) / span, 1.0f);
        const float along = std::fmin(upper, std::fmax(lower, raw));
        const float gap   = (point - (a + leg * along)).squaredNorm();
        if (gap < best) {
            best          = gap;
            best_distance = start.distance + span * along;
            found         = true;
        }
    }
    if (! found) return None();
    const float progress = best_distance / m_length;
    auto        at       = Evaluate(progress, false);
    if (at.is_none()) return None();
    auto placed = TransformEvaluation(to_space, *at);
    if (placed.is_none()) return None();
    return Some(PathNearest { .progress         = progress,
                              .position         = (*placed).position,
                              .tangent          = (*placed).tangent,
                              .distance_squared = best });
}

namespace
{

auto ReadVector(const Json& json, ref<str> key, Option<Vec3>& out) -> void {
    array<float, 3> value {};
    if (GetJsonValue(json, key, value, false)) out = Some(Vec3(value[usize(0)], value[usize(1)], value[usize(2)]));
}

// the "path" object's closed and points
void ReadPath(const Json& path, PathDefinition& definition, bool& listed) {
    GetJsonValue(path, "closed"_str, definition.closed, false);
    auto points = path.get("points"_str);
    if (points.is_none()) return;
    auto items = (*points)->as_array();
    if (items.is_none()) return;
    listed = true;
    for (const auto& item : **items) {
        PathPoint        point;
        Option<Vec3>     position, incoming, outgoing;
        ReadVector(item, "position"_str, position);
        ReadVector(item, "incoming"_str, incoming);
        ReadVector(item, "outgoing"_str, outgoing);
        if (position.is_some()) point.position = *position;
        if (incoming.is_some()) point.incoming = *incoming;
        if (outgoing.is_some()) point.outgoing = *outgoing;
        i32 mode {};
        GetJsonValue(item, "mode"_str, mode, false);
        const auto raw = mode.to_primitive();
        point.mode     = (raw >= 0 && raw <= 3) ? static_cast<HandleMode>(raw) : HandleMode::Auto;
        // a mirror point without an outgoing handle takes it from the incoming one
        if (point.mode == HandleMode::Mirror && point.outgoing.norm() <= kEpsilon)
            point.outgoing = -point.incoming;
        definition.points.push(rstd::move(point));
    }
}

} // namespace

auto PathDefinition::FromJson(const owe::Json& object) -> PathDefinition {
    PathDefinition definition;
    i32            quality { 1 };
    GetJsonValue(object, "pathquality"_str, quality, false);
    definition.quality = static_cast<int>(quality.to_primitive());

    // the path is an object, or a string holding one
    bool listed = false;
    if (auto value = object.get("path"_str); value.is_some()) {
        if ((*value)->is_object()) {
            ReadPath(**value, definition, listed);
        } else if (auto text = (*value)->as_str(); text.is_some()) {
            auto reparsed = ParseJson(*text);
            if (reparsed.is_ok()) {
                auto document = rstd::move(reparsed).unwrap();
                if (document.is_object()) ReadPath(document, definition, listed);
            }
        }
    }
    if (! listed) {
        // a path without points has two: the origin and 200 along x
        definition.points.push(PathPoint { .position = Vec3(0.0f, 0.0f, 0.0f) });
        definition.points.push(PathPoint { .position = Vec3(200.0f, 0.0f, 0.0f) });
    }
    return definition;
}
