module;

#include <cmath>

module wescene.path;
import eigen;
import rstd;
import wescene.json;

using namespace owe;
using namespace owe::path;
using namespace rstd::prelude;
using namespace rstd::literals;

auto PathFollowSettings::FromJson(const owe::Json& object) -> PathFollowSettings {
    PathFollowSettings settings;
    GetJsonValue(object, "pathfollow"_str, settings.enabled, false);
    i32 source {};
    GetJsonValue(object, "pathsource"_str, source, false);
    settings.source = static_cast<int>(source.to_primitive());
    GetJsonValue(object, "pathprogress"_str, settings.progress, false);
    GetJsonValue(object, "pathalign"_str, settings.align, false);
    return settings;
}

auto owe::path::EvaluatePathFollow(const PathCurve& curve, const Eigen::Matrix4f& placement,
                                   const PathFollowSettings& settings) -> Option<PathFollowPose> {
    if (! curve.Valid()) return None();
    // FUN_140298320: pathEval(progress, wrap), the path object's transform after it; aligned, a
    // turn about z by atan2(tangent.y, tangent.x)
    auto at = curve.Evaluate(settings.progress, true);
    if (at.is_none()) return None();
    PathFollowPose pose;
    if (auto placed = TransformEvaluation(placement, *at); placed.is_some()) {
        pose.position = (*placed).position;
        if (settings.align) pose.angle = std::atan2((*placed).tangent.y(), (*placed).tangent.x());
    } else {
        // a tangent that does not survive the path object's transform leaves the place alone
        pose.position = (placement * (*at).position.homogeneous()).head<3>();
    }
    return Some(pose);
}
