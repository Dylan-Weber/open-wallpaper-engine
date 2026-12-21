module;

#include <rstd/macro.hpp>

module wescene.pkg.parse;
import :scene_context;
import eigen;
import rstd;
import rstd.log;
import wescene.path;

using namespace rstd::prelude;
using namespace rstd::literals;
using rstd::sync::Arc;
using namespace owe;
using namespace Eigen;

namespace
{

// One animated property of one point: a path point's position, incoming or outgoing handle
// (TIMELINE_2_9.md section 2: `{"value": "x y z", "animation": {...}}` like a layer's origin).
enum class PointProperty : int
{
    Position = 0,
    Incoming = 1,
    Outgoing = 2,
};

struct PointTrack {
    usize               point {};
    PointProperty       property { PointProperty::Position };
    SceneAnimationTrack track;
    Vector3f            base { Vector3f::Zero() };
};

void CollectPointTracks(const Json& path_object, const path::PathDefinition& definition,
                        Vec<PointTrack>& out) {
    auto path = path_object.get("path"_str);
    if (path.is_none()) return;
    // the path is an object, or a string holding one
    Json reparsed;
    const Json* object = &**path;
    if (! (*path)->is_object()) {
        auto text = (*path)->as_str();
        if (text.is_none()) return;
        auto document = ParseJson(*text);
        if (document.is_err()) return;
        reparsed = rstd::move(document).unwrap();
        object   = &reparsed;
    }
    auto points = object->get("points"_str);
    if (points.is_none()) return;
    auto items = (*points)->as_array();
    if (items.is_none()) return;
    usize index {};
    for (const auto& item : **items) {
        if (index >= definition.points.len()) break;
        const struct {
            ref<str>      key;
            PointProperty property;
        } properties[] = { { "position"_str, PointProperty::Position },
                           { "incoming"_str, PointProperty::Incoming },
                           { "outgoing"_str, PointProperty::Outgoing } };
        for (const auto& entry : properties) {
            auto value = item.get(entry.key);
            if (value.is_none() || ! (*value)->is_object()) continue;
            auto animation = (*value)->get("animation"_str);
            if (animation.is_none()) continue;
            wpscene::AnimCurve curve;
            if (! wpscene::ParseAnimCurve(**animation, curve)) continue;
            const auto& point = definition.points[index];
            out.push(PointTrack {
                .point    = index,
                .property = entry.property,
                .track    = ToSceneAnimationTrack(curve),
                .base     = entry.property == PointProperty::Position   ? point.position
                            : entry.property == PointProperty::Incoming ? point.incoming
                                                                        : point.outgoing,
            });
        }
        index += usize(1);
    }
}

// the definition with the tracks' values at their playbacks' places; whether any point changed
bool ApplyPointTracks(path::PathDefinition& definition, const Vec<PointTrack>& tracks) {
    bool changed = false;
    for (const auto& entry : tracks) {
        auto&          point = definition.points[entry.point];
        const Vector3f value = entry.track.EvaluateVec3(entry.base);
        auto&          slot  = entry.property == PointProperty::Position   ? point.position
                               : entry.property == PointProperty::Incoming ? point.incoming
                                                                           : point.outgoing;
        if (slot == value) continue;
        slot    = value;
        changed = true;
        // a mirror point's handles stay opposite: the one that was set rules (FUN_1402995d0)
        if (point.mode == path::HandleMode::Mirror) {
            if (entry.property == PointProperty::Incoming) point.outgoing = -value;
            if (entry.property == PointProperty::Outgoing) point.incoming = -value;
        }
    }
    return changed;
}

} // namespace

auto owe::ResolveSharedPath(SceneLayerBuildContext& context, i32 id) -> Option<SharedPath> {
    auto& resources = *context.layer_resources;
    if (auto existing = resources.shared_paths.get(id); existing.is_some()) {
        return Some(SharedPath { .curve = (*existing)->curve.clone(), .placement = (*existing)->placement });
    }
    auto config = resources.path_object_configs.get(id);
    if (config.is_none()) return None();
    const Json&     json = **config;
    array<float, 3> origin { 0.0f, 0.0f, 0.0f };
    array<float, 3> scale { 1.0f, 1.0f, 1.0f };
    array<float, 3> angles { 0.0f, 0.0f, 0.0f };
    owe::GetJsonValue(json, "origin"_str, origin, false);
    owe::GetJsonValue(json, "angles"_str, angles, false);
    wpscene::ReadLayerScale(json, scale, false);
    const auto node = Arc<SceneNode>::make(Vector3f(origin.data()),
                                           Vector3f(scale.data()),
                                           Vector3f(angles.data()),
                                           "path"_str);
    auto definition = path::PathDefinition::FromJson(json);
    Vec<PointTrack> tracks;
    CollectPointTracks(json, definition, tracks);
    // the animated points are at their first frame as the scene starts
    if (! tracks.is_empty()) (void)ApplyPointTracks(definition, tracks);
    auto shared = SharedPath { .curve     = Arc<path::PathCurve>::make(path::PathCurve::Build(definition)),
                               .placement = node->GetLocalTrans() };
    if (! tracks.is_empty()) {
        // "Animate path": every frame the points take their animations' values and, when one changed, the curve
        // everything shares is flattened again. This runs before the layers and particles that use it
        // (they are registered after it).
        context.scene->RegisterTransformUpdater(Box<dyn<FnMut<void(f64)>>>::make(
            [curve = shared.curve.clone(), definition = rstd::move(definition),
             tracks = rstd::move(tracks)](f64 runtime) mutable {
                Vec<SceneAnimationEvent> ignored;
                for (const auto& entry : tracks) {
                    ignored.clear();
                    entry.track.playback->Advance(runtime.to_primitive(), ignored);
                }
                if (ApplyPointTracks(definition, tracks)) curve->Rebuild(definition);
            }));
    }
    (void)resources.shared_paths.insert(id, SharedPath { .curve = shared.curve.clone(), .placement = shared.placement });
    return Some(rstd::move(shared));
}
