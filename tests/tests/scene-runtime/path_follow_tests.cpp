#include <rstd/test/gtest.hpp>
#include <cmath>

import rstd;
import eigen;
import wescene.json;
import wescene.path;

using namespace rstd::prelude;
using namespace rstd::literals;

namespace
{

namespace path = owe::path;
using Vec3     = Eigen::Vector3f;

auto Point(Vec3 position) -> path::PathPoint {
    return path::PathPoint { .position = position, .mode = path::HandleMode::Corner };
}

auto Definition(bool closed, Vec<path::PathPoint> points) -> path::PathDefinition {
    return path::PathDefinition { .closed = closed, .quality = 1, .points = rstd::move(points) };
}

// 0 to 100 along x, then up to (100, 100)
auto Elbow() -> path::PathCurve {
    Vec<path::PathPoint> points;
    points.push(Point(Vec3(0, 0, 0)));
    points.push(Point(Vec3(100, 0, 0)));
    points.push(Point(Vec3(100, 100, 0)));
    return path::PathCurve::Build(Definition(false, rstd::move(points)));
}

auto Square() -> path::PathCurve {
    Vec<path::PathPoint> points;
    points.push(Point(Vec3(0, 0, 0)));
    points.push(Point(Vec3(100, 0, 0)));
    points.push(Point(Vec3(100, 100, 0)));
    points.push(Point(Vec3(0, 100, 0)));
    return path::PathCurve::Build(Definition(true, rstd::move(points)));
}

auto Follow(float progress, bool align = false) -> path::PathFollowSettings {
    path::PathFollowSettings settings;
    settings.enabled  = true;
    settings.progress = progress;
    settings.align    = align;
    return settings;
}

const Eigen::Matrix4f kIdentity = Eigen::Matrix4f::Identity();

} // namespace

TEST(PathFollowSettings, DefaultsAreOffAtTheStart) {
    auto settings = path::PathFollowSettings::FromJson(owe::ParseJson(R"({"name":"plain"})"_str).unwrap());
    EXPECT_FALSE(settings.enabled);
    EXPECT_EQ(settings.source, 0);
    EXPECT_FLOAT_EQ(settings.progress, 0.0f);
    EXPECT_FALSE(settings.align);
}

TEST(PathFollowSettings, ReadsEveryKey) {
    auto json = owe::ParseJson(
                    R"({"pathfollow": true, "pathsource": 12, "pathprogress": 0.3, "pathalign": true})"_str)
                    .unwrap();
    auto settings = path::PathFollowSettings::FromJson(json);
    EXPECT_TRUE(settings.enabled);
    EXPECT_EQ(settings.source, 12);
    EXPECT_FLOAT_EQ(settings.progress, 0.3f);
    EXPECT_TRUE(settings.align);
}

TEST(PathFollowSettings, ReadsAProgressThatHoldsAValueObject) {
    auto json     = owe::ParseJson(R"({"pathfollow": true, "pathprogress": {"value": 0.75}})"_str).unwrap();
    auto settings = path::PathFollowSettings::FromJson(json);
    EXPECT_FLOAT_EQ(settings.progress, 0.75f);
}

TEST(PathFollow, TheOriginIsTheStartMiddleAndEndOfThePath) {
    auto elbow = Elbow();
    EXPECT_NEAR(elbow.Length(), 200.0f, 1e-3f);
    auto start = path::EvaluatePathFollow(elbow, kIdentity, Follow(0.0f));
    ASSERT_TRUE(start.is_some());
    EXPECT_TRUE((*start).position.isApprox(Vec3(0, 0, 0), 1e-4f));
    auto middle = path::EvaluatePathFollow(elbow, kIdentity, Follow(0.5f));
    ASSERT_TRUE(middle.is_some());
    EXPECT_NEAR((*middle).position.x(), 100.0f, 1e-2f);
    EXPECT_NEAR((*middle).position.y(), 0.0f, 1e-2f);
    auto quarter = path::EvaluatePathFollow(elbow, kIdentity, Follow(0.25f));
    EXPECT_TRUE((*quarter).position.isApprox(Vec3(50, 0, 0), 1e-3f));
    auto end = path::EvaluatePathFollow(elbow, kIdentity, Follow(1.0f));
    ASSERT_TRUE(end.is_some());
    EXPECT_TRUE((*end).position.isApprox(Vec3(100, 100, 0), 1e-3f));
}

TEST(PathFollow, AnOpenPathHoldsItsEndsAndAClosedOneWraps) {
    auto elbow = Elbow();
    EXPECT_TRUE((*path::EvaluatePathFollow(elbow, kIdentity, Follow(1.5f))).position.isApprox(Vec3(100, 100, 0), 1e-3f));
    EXPECT_TRUE((*path::EvaluatePathFollow(elbow, kIdentity, Follow(-1.0f))).position.isApprox(Vec3(0, 0, 0), 1e-3f));
    auto square = Square();
    // 1.125 of 400 is 50 into the second lap, 0.125 is the same place
    auto lap = path::EvaluatePathFollow(square, kIdentity, Follow(1.125f));
    ASSERT_TRUE(lap.is_some());
    EXPECT_TRUE((*lap).position.isApprox(Vec3(50, 0, 0), 1e-2f));
    // 1.0 is the end of the lap, which is the start
    EXPECT_TRUE((*path::EvaluatePathFollow(square, kIdentity, Follow(1.0f))).position.isApprox(Vec3(0, 0, 0), 1e-2f));
}

TEST(PathFollow, AlignTurnsTheLayerAlongThePath) {
    auto elbow = Elbow();
    // along x: no turn
    auto along = path::EvaluatePathFollow(elbow, kIdentity, Follow(0.25f, true));
    ASSERT_TRUE(along.is_some());
    EXPECT_NEAR((*along).angle, 0.0f, 1e-4f);
    // up the second leg: a quarter turn
    auto up = path::EvaluatePathFollow(elbow, kIdentity, Follow(0.75f, true));
    EXPECT_NEAR((*up).angle, 1.5707964f, 1e-4f);
    // not asked: no turn, though the path turns
    auto still = path::EvaluatePathFollow(elbow, kIdentity, Follow(0.75f, false));
    EXPECT_NEAR((*still).angle, 0.0f, 1e-6f);
}

TEST(PathFollow, ThePathObjectsPlaceMovesAndTurnsTheLayer) {
    auto elbow = Elbow();
    // the path object at (10, 20) turned a quarter: its x runs up, its y runs to -x
    Eigen::Matrix4f placement = Eigen::Matrix4f::Identity();
    placement.block<3, 3>(0, 0) = Eigen::AngleAxisf(1.5707964f, Vec3::UnitZ()).toRotationMatrix();
    placement.block<3, 1>(0, 3) = Vec3(10, 20, 0);
    auto middle = path::EvaluatePathFollow(elbow, placement, Follow(0.5f, true));
    ASSERT_TRUE(middle.is_some());
    // (100, 0) turned is (0, 100), moved is (10, 120); the way (1, 0) turned is up, a quarter turn
    EXPECT_TRUE((*middle).position.isApprox(Vec3(10, 120, 0), 1e-2f));
    EXPECT_NEAR((*middle).angle, 1.5707964f, 1e-3f);
}

TEST(PathFollow, APathWithoutLengthIsNotFollowed) {
    Vec<path::PathPoint> points;
    points.push(Point(Vec3(5, 5, 0)));
    points.push(Point(Vec3(5, 5, 0)));
    auto dot = path::PathCurve::Build(Definition(false, rstd::move(points)));
    EXPECT_TRUE(path::EvaluatePathFollow(dot, kIdentity, Follow(0.5f)).is_none());
}
