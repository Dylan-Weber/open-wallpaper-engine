#include <rstd/test/gtest.hpp>
#include <algorithm>
#include <cmath>
#include <limits>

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

auto Point(Vec3 position, path::HandleMode mode = path::HandleMode::Corner,
           Vec3 incoming = Vec3::Zero(), Vec3 outgoing = Vec3::Zero()) -> path::PathPoint {
    return path::PathPoint { .position = position,
                             .incoming = incoming,
                             .outgoing = outgoing,
                             .mode     = mode };
}

auto Definition(bool closed, int quality, Vec<path::PathPoint> points) -> path::PathDefinition {
    return path::PathDefinition { .closed = closed, .quality = quality, .points = rstd::move(points) };
}

auto Line() -> path::PathCurve {
    Vec<path::PathPoint> points;
    points.push(Point(Vec3(0, 0, 0)));
    points.push(Point(Vec3(100, 0, 0)));
    return path::PathCurve::Build(Definition(false, 1, rstd::move(points)));
}

auto Square() -> path::PathCurve {
    Vec<path::PathPoint> points;
    points.push(Point(Vec3(0, 0, 0)));
    points.push(Point(Vec3(100, 0, 0)));
    points.push(Point(Vec3(100, 100, 0)));
    points.push(Point(Vec3(0, 100, 0)));
    return path::PathCurve::Build(Definition(true, 1, rstd::move(points)));
}

// the first of the "S" the example scene has: two independent bends
auto Bend(int quality = 1) -> path::PathCurve {
    Vec<path::PathPoint> points;
    points.push(Point(Vec3(0, 0, 0), path::HandleMode::Independent, Vec3::Zero(), Vec3(0, 50, 0)));
    points.push(
        Point(Vec3(100, 0, 0), path::HandleMode::Independent, Vec3(0, 50, 0), Vec3::Zero()));
    return path::PathCurve::Build(Definition(false, quality, rstd::move(points)));
}

} // namespace

TEST(PathCurve, AStraightPathHasItsLengthAndEvaluatesAlongIt) {
    auto line = Line();
    EXPECT_TRUE(line.Valid());
    EXPECT_NEAR(line.Length(), 100.0f, 1e-3f);
    for (float t : { 0.0f, 0.25f, 0.5f, 1.0f }) {
        auto at = line.Evaluate(t, false);
        ASSERT_TRUE(at.is_some());
        EXPECT_NEAR((*at).position.x(), 100.0f * t, 1e-3f);
        EXPECT_NEAR((*at).position.y(), 0.0f, 1e-3f);
        EXPECT_NEAR((*at).tangent.x(), 1.0f, 1e-4f);
        EXPECT_NEAR((*at).tangent.y(), 0.0f, 1e-4f);
    }
}

TEST(PathCurve, AnOpenPathHoldsItsEndsOutsideZeroToOne) {
    auto line = Line();
    EXPECT_NEAR((*line.Evaluate(-3.0f, false)).position.x(), 0.0f, 1e-3f);
    EXPECT_NEAR((*line.Evaluate(7.0f, false)).position.x(), 100.0f, 1e-3f);
    // an open path does not wrap even when asked to
    EXPECT_NEAR((*line.Evaluate(1.25f, true)).position.x(), 100.0f, 1e-3f);
    // a progress that is not a number is the start
    EXPECT_NEAR((*line.Evaluate(std::numeric_limits<float>::quiet_NaN(), false)).position.x(),
                0.0f,
                1e-3f);
}

TEST(PathCurve, AClosedPathHasTheClosingSegmentAndWrapsOnlyWhenAsked) {
    auto square = Square();
    EXPECT_NEAR(square.Length(), 400.0f, 1e-2f);
    // 150 along: the bottom (100) and half of the right side
    auto at = square.Evaluate(0.375f, false);
    ASSERT_TRUE(at.is_some());
    EXPECT_NEAR((*at).position.x(), 100.0f, 1e-2f);
    EXPECT_NEAR((*at).position.y(), 50.0f, 1e-2f);
    EXPECT_NEAR((*at).tangent.y(), 1.0f, 1e-4f);
    // the last segment comes back to the first point
    auto end = square.Evaluate(1.0f, false);
    EXPECT_NEAR((*end).position.x(), 0.0f, 1e-2f);
    EXPECT_NEAR((*end).position.y(), 0.0f, 1e-2f);
    // wrapped, 1.25 is a quarter of the way again; unwrapped it holds the end
    EXPECT_NEAR((*square.Evaluate(1.25f, true)).position.x(), 100.0f, 1e-2f);
    EXPECT_NEAR((*square.Evaluate(1.25f, true)).position.y(), 0.0f, 1e-2f);
    EXPECT_NEAR((*square.Evaluate(1.25f, false)).position.x(), 0.0f, 1e-2f);
    EXPECT_NEAR((*square.Evaluate(-0.75f, true)).position.x(), 100.0f, 1e-2f);
}

TEST(PathCurve, AnIndependentHandleBendsTheSegmentAndLengthensIt) {
    auto bend = Bend();
    // P1 = (0, 50), P2 = (100, 50): at the middle (50, 37.5), and by symmetry half the length
    EXPECT_GT(bend.Length(), 100.0f);
    auto middle = bend.Evaluate(0.5f, false);
    ASSERT_TRUE(middle.is_some());
    EXPECT_NEAR((*middle).position.x(), 50.0f, 0.2f);
    EXPECT_NEAR((*middle).position.y(), 37.5f, 0.2f);
    // it leaves along the outgoing handle and arrives against the incoming one
    EXPECT_NEAR((*bend.Evaluate(0.0f, false)).tangent.y(), 1.0f, 1e-3f);
    EXPECT_NEAR((*bend.Evaluate(1.0f, false)).tangent.y(), -1.0f, 1e-3f);
}

TEST(PathCurve, ACornerPointDropsItsHandles) {
    Vec<path::PathPoint> points;
    points.push(Point(Vec3(0, 0, 0), path::HandleMode::Corner, Vec3(0, 9, 0), Vec3(0, 50, 0)));
    points.push(Point(Vec3(100, 0, 0), path::HandleMode::Corner, Vec3(0, 50, 0), Vec3(0, 9, 0)));
    auto curve = path::PathCurve::Build(Definition(false, 1, rstd::move(points)));
    EXPECT_NEAR(curve.Length(), 100.0f, 1e-3f);
    for (const auto& point : curve.Points()) {
        EXPECT_FLOAT_EQ(point.incoming.norm(), 0.0f);
        EXPECT_FLOAT_EQ(point.outgoing.norm(), 0.0f);
    }
}

TEST(PathCurve, AMirrorPointTakesItsIncomingHandleFromItsOutgoingOne) {
    Vec<path::PathPoint> points;
    points.push(Point(Vec3(0, 0, 0), path::HandleMode::Mirror, Vec3(-7, -3, 0), Vec3(20, 10, 0)));
    points.push(Point(Vec3(100, 0, 0), path::HandleMode::Mirror, Vec3(1, 2, 3), Vec3(-5, 4, 0)));
    auto curve = path::PathCurve::Build(Definition(false, 1, rstd::move(points)));
    auto kept  = curve.Points();
    ASSERT_EQ(kept.len(), usize(2));
    EXPECT_TRUE(kept[usize(0)].incoming.isApprox(Vec3(-20, -10, 0)));
    EXPECT_TRUE(kept[usize(0)].outgoing.isApprox(Vec3(20, 10, 0)));
    EXPECT_TRUE(kept[usize(1)].incoming.isApprox(Vec3(5, -4, 0)));
}

TEST(PathCurve, AnIndependentPointKeepsBothHandles) {
    Vec<path::PathPoint> points;
    points.push(Point(Vec3(0, 0, 0), path::HandleMode::Independent, Vec3(1, 2, 3), Vec3(4, 5, 6)));
    points.push(Point(Vec3(100, 0, 0), path::HandleMode::Independent, Vec3(7, 8, 9), Vec3(1, 1, 1)));
    auto curve = path::PathCurve::Build(Definition(false, 1, rstd::move(points)));
    auto kept  = curve.Points();
    EXPECT_TRUE(kept[usize(0)].incoming.isApprox(Vec3(1, 2, 3)));
    EXPECT_TRUE(kept[usize(0)].outgoing.isApprox(Vec3(4, 5, 6)));
    EXPECT_TRUE(kept[usize(1)].incoming.isApprox(Vec3(7, 8, 9)));
}

TEST(PathCurve, AutoHandlesOfCollinearPointsAreAThirdOfTheSegment) {
    Vec<path::PathPoint> points;
    points.push(Point(Vec3(0, 0, 0), path::HandleMode::Auto));
    points.push(Point(Vec3(100, 0, 0), path::HandleMode::Auto));
    points.push(Point(Vec3(300, 0, 0), path::HandleMode::Auto));
    auto curve = path::PathCurve::Build(Definition(false, 1, rstd::move(points)));
    auto kept  = curve.Points();
    ASSERT_EQ(kept.len(), usize(3));
    // the middle point: the tangent is along x, the handles |d| / 3 of each neighbour
    EXPECT_TRUE(kept[usize(1)].incoming.isApprox(Vec3(-100.0f / 3.0f, 0, 0), 1e-4f));
    EXPECT_TRUE(kept[usize(1)].outgoing.isApprox(Vec3(200.0f / 3.0f, 0, 0), 1e-4f));
    // the end points reflect the next one's tangent, which for a straight run is the run
    EXPECT_TRUE(kept[usize(0)].outgoing.isApprox(Vec3(100.0f / 3.0f, 0, 0), 1e-4f));
    EXPECT_TRUE(kept[usize(2)].incoming.isApprox(Vec3(-200.0f / 3.0f, 0, 0), 1e-4f));
    EXPECT_NEAR(curve.Length(), 300.0f, 1e-2f);
}

TEST(PathCurve, AutoHandlesOfTwoPointsPointAlongTheSegment) {
    Vec<path::PathPoint> points;
    points.push(Point(Vec3(0, 0, 0), path::HandleMode::Auto));
    points.push(Point(Vec3(0, 90, 0), path::HandleMode::Auto));
    auto curve = path::PathCurve::Build(Definition(false, 1, rstd::move(points)));
    auto kept  = curve.Points();
    EXPECT_TRUE(kept[usize(0)].outgoing.isApprox(Vec3(0, 30, 0), 1e-4f));
    EXPECT_TRUE(kept[usize(1)].incoming.isApprox(Vec3(0, -30, 0), 1e-4f));
    EXPECT_NEAR(curve.Length(), 90.0f, 1e-3f);
}

TEST(PathCurve, AutoHandlesTurnTheEndPointsAboutTheirNeighboursTangent) {
    // three points in an L: the middle tangent is the weighted mean of the two sides
    Vec<path::PathPoint> points;
    points.push(Point(Vec3(0, 0, 0), path::HandleMode::Auto));
    points.push(Point(Vec3(100, 0, 0), path::HandleMode::Auto));
    points.push(Point(Vec3(100, 100, 0), path::HandleMode::Auto));
    auto curve = path::PathCurve::Build(Definition(false, 1, rstd::move(points)));
    auto kept  = curve.Points();
    // a = b = 100: T = normalize(d1 / 200 + d2 / 200) = (1, 1) / sqrt2; dot(T, d) / |d| = 0.7071,
    // so the handle is |d| / ((c + 1) 1.5) = 100 / 2.5607 = 39.05
    const float expected = 100.0f / ((1.0f / std::sqrt(2.0f) + 1.0f) * 1.5f);
    const Vec3  tangent  = Vec3(1, 1, 0).normalized();
    EXPECT_TRUE(kept[usize(1)].outgoing.isApprox(tangent * expected, 1e-3f));
    EXPECT_TRUE(kept[usize(1)].incoming.isApprox(-tangent * expected, 1e-3f));
    // the end points look at the middle one's tangent in a mirror (the curve is a round arc
    // through the three points, so it leaves the first point below the line)
    const float side = 1.0f / std::sqrt(2.0f);
    EXPECT_TRUE(kept[usize(0)].outgoing.normalized().isApprox(Vec3(side, -side, 0), 1e-3f));
    EXPECT_TRUE(kept[usize(2)].incoming.normalized().isApprox(Vec3(side, -side, 0), 1e-3f));
}

TEST(PathCurve, AClosedPathsAutoHandlesWrapAround) {
    Vec<path::PathPoint> points;
    points.push(Point(Vec3(0, 0, 0), path::HandleMode::Auto));
    points.push(Point(Vec3(100, 0, 0), path::HandleMode::Auto));
    points.push(Point(Vec3(100, 100, 0), path::HandleMode::Auto));
    points.push(Point(Vec3(0, 100, 0), path::HandleMode::Auto));
    auto round = path::PathCurve::Build(Definition(true, 1, rstd::move(points)));
    auto kept  = round.Points();
    // every point of the square has a neighbour on each side, so the first one's tangent is the
    // mean of (0,0)-(0,100) and (0,0)-(100,0): along (1, -1)
    const Vec3 tangent = kept[usize(0)].outgoing.normalized();
    EXPECT_NEAR(tangent.x(), 1.0f / std::sqrt(2.0f), 1e-3f);
    EXPECT_NEAR(tangent.y(), -1.0f / std::sqrt(2.0f), 1e-3f);
    EXPECT_TRUE(kept[usize(0)].incoming.normalized().isApprox(-tangent, 1e-3f));
    // a circle-like loop of side 100 is longer than 400 inside and shorter than 4 * 100 * 1.5
    EXPECT_GT(round.Length(), 300.0f);
    EXPECT_LT(round.Length(), 450.0f);
}

TEST(PathCurve, LengthIsArcLengthSoEqualStepsAreEqualDistances) {
    Vec<path::PathPoint> points;
    points.push(Point(Vec3(0, 0, 0), path::HandleMode::Independent, Vec3::Zero(), Vec3(300, 0, 0)));
    points.push(Point(Vec3(100, 100, 0), path::HandleMode::Independent, Vec3(-300, 0, 0), Vec3::Zero()));
    auto curve = path::PathCurve::Build(Definition(false, 2, rstd::move(points)));
    // the handles are long, so the parameter would bunch the middle: arc length does not
    const int   steps = 40;
    const float step  = curve.Length() / static_cast<float>(steps);
    Vec3        last  = (*curve.Evaluate(0.0f, false)).position;
    float       min   = 1e9f, max = 0.0f;
    for (int index = 1; index <= steps; ++index) {
        const Vec3 now =
            (*curve.Evaluate(static_cast<float>(index) / static_cast<float>(steps), false)).position;
        const float chord = (now - last).norm();
        min               = std::min(min, chord);
        max               = std::max(max, chord);
        last              = now;
    }
    // a chord is a little shorter than its arc; none is wildly off
    EXPECT_LE(max, step * 1.01f);
    EXPECT_GE(min, step * 0.9f);
}

TEST(PathCurve, TheTangentFollowsTheCurve) {
    auto bend  = Bend();
    // halfway the curve runs along +x (symmetry), the tangent unit length
    auto mid   = bend.Evaluate(0.5f, false);
    EXPECT_NEAR((*mid).tangent.norm(), 1.0f, 1e-4f);
    EXPECT_NEAR((*mid).tangent.x(), 1.0f, 2e-2f);
}

TEST(PathCurve, HigherQualityTakesMoreSamples) {
    auto low  = Bend(0);
    auto mid  = Bend(1);
    auto high = Bend(2);
    EXPECT_LE(low.Samples().len(), mid.Samples().len());
    EXPECT_LT(mid.Samples().len(), high.Samples().len());
    // a quality out of range is held to 0..2
    EXPECT_EQ(Bend(9).Samples().len(), high.Samples().len());
    EXPECT_EQ(Bend(-4).Samples().len(), low.Samples().len());
    // the samples start at the first point and end at the last, with the length cumulative
    auto samples = high.Samples();
    EXPECT_NEAR(samples[usize(0)].distance, 0.0f, 1e-6f);
    EXPECT_NEAR(samples[samples.len() - usize(1)].distance, high.Length(), 1e-4f);
    EXPECT_TRUE(samples[usize(0)].position.isApprox(Vec3(0, 0, 0)));
    EXPECT_TRUE(samples[samples.len() - usize(1)].position.isApprox(Vec3(100, 0, 0)));
}

TEST(PathCurve, ADegeneratePathIsNotValid) {
    Vec<path::PathPoint> points;
    points.push(Point(Vec3(5, 5, 0)));
    points.push(Point(Vec3(5, 5, 0)));
    auto flat = path::PathCurve::Build(Definition(false, 1, rstd::move(points)));
    EXPECT_FALSE(flat.Valid());
    Vec<path::PathPoint> single;
    single.push(Point(Vec3(5, 5, 0)));
    EXPECT_FALSE(path::PathCurve::Build(Definition(false, 1, rstd::move(single))).Valid());
    EXPECT_FALSE(path::PathCurve::Build(Definition(false, 1, Vec<path::PathPoint> {})).Valid());
}

TEST(PathCurve, NearestFindsTheClosestPointAndItsProgress) {
    auto line = Line();
    auto hit  = line.Nearest(Eigen::Matrix4f::Identity(), Vec3(30, 10, 0), 0.0f, 1.0f);
    ASSERT_TRUE(hit.is_some());
    EXPECT_NEAR((*hit).progress, 0.3f, 1e-4f);
    EXPECT_TRUE((*hit).position.isApprox(Vec3(30, 0, 0), 1e-3f));
    EXPECT_NEAR((*hit).tangent.x(), 1.0f, 1e-4f);
    EXPECT_NEAR((*hit).distance_squared, 100.0f, 1e-2f);
    // restricted to the second half, the nearest point is where that half starts
    auto later = line.Nearest(Eigen::Matrix4f::Identity(), Vec3(30, 10, 0), 0.5f, 1.0f);
    ASSERT_TRUE(later.is_some());
    EXPECT_NEAR((*later).progress, 0.5f, 1e-4f);
    EXPECT_TRUE((*later).position.isApprox(Vec3(50, 0, 0), 1e-3f));
    // the range may be given backwards
    auto swapped = line.Nearest(Eigen::Matrix4f::Identity(), Vec3(30, 10, 0), 1.0f, 0.5f);
    EXPECT_NEAR((*swapped).progress, 0.5f, 1e-4f);
    // beyond the end it stops at the end
    auto beyond = line.Nearest(Eigen::Matrix4f::Identity(), Vec3(500, 0, 0), 0.0f, 1.0f);
    EXPECT_NEAR((*beyond).progress, 1.0f, 1e-4f);
}

TEST(PathCurve, NearestWorksInTheTransformedSpaceKeepingTheProgress) {
    auto line = Line();
    // the path moved 10 up and doubled along x: the point (60, 14) is over x = 30 of the path
    Eigen::Matrix4f to_space = Eigen::Matrix4f::Identity();
    to_space(0, 0)           = 2.0f;
    to_space(1, 3)           = 10.0f;
    auto hit                 = line.Nearest(to_space, Vec3(60, 14, 0), 0.0f, 1.0f);
    ASSERT_TRUE(hit.is_some());
    EXPECT_NEAR((*hit).progress, 0.3f, 1e-4f);
    EXPECT_TRUE((*hit).position.isApprox(Vec3(60, 10, 0), 1e-3f));
    EXPECT_NEAR((*hit).distance_squared, 16.0f, 1e-3f);
    EXPECT_NEAR((*hit).tangent.x(), 1.0f, 1e-4f);
}

TEST(PathCurve, TransformEvaluationMovesThePointAndTurnsTheTangent) {
    Eigen::Matrix4f turn = Eigen::Matrix4f::Identity();
    turn.block<3, 3>(0, 0) << 0, -1, 0, 1, 0, 0, 0, 0, 1; // a quarter turn about z
    turn(0, 3) = 5.0f;
    auto moved = path::TransformEvaluation(
        turn, path::PathEvaluation { .position = Vec3(10, 0, 0), .tangent = Vec3(1, 0, 0) });
    ASSERT_TRUE(moved.is_some());
    EXPECT_TRUE((*moved).position.isApprox(Vec3(5, 10, 0), 1e-4f));
    EXPECT_TRUE((*moved).tangent.isApprox(Vec3(0, 1, 0), 1e-4f));
    // a matrix that squashes the tangent away fails
    Eigen::Matrix4f flat = Eigen::Matrix4f::Identity();
    flat(0, 0)           = 0.0f;
    EXPECT_TRUE(path::TransformEvaluation(
                    flat, path::PathEvaluation { .position = Vec3(1, 1, 0), .tangent = Vec3(1, 0, 0) })
                    .is_none());
}

TEST(PathDefinition, ReadsAScenePathObject) {
    auto json = owe::ParseJson(R"JSON({
        "id": 26, "name": "Path", "origin": "128 128 0", "pathquality": 2,
        "path": {"closed": true, "points": [
            {"id": 1, "position": "-105 105 0", "incoming": "-75 13 0", "outgoing": "75 -13 0", "mode": 1},
            {"id": 2, "position": "103 41 0", "mode": 0},
            {"id": 3, "position": "-106 -36 0", "incoming": "1 2 3", "outgoing": "4 5 6", "mode": 2},
            {"id": 4, "position": "105 -95 0", "incoming": "9 9 9", "outgoing": "9 9 9", "mode": 3}]}
    })JSON"_str)
                    .unwrap();
    auto definition = path::PathDefinition::FromJson(json);
    EXPECT_TRUE(definition.closed);
    EXPECT_EQ(definition.quality, 2);
    ASSERT_EQ(definition.points.len(), usize(4));
    EXPECT_TRUE(definition.points[usize(0)].position.isApprox(Vec3(-105, 105, 0)));
    EXPECT_EQ(definition.points[usize(0)].mode, path::HandleMode::Mirror);
    EXPECT_TRUE(definition.points[usize(0)].outgoing.isApprox(Vec3(75, -13, 0)));
    EXPECT_EQ(definition.points[usize(1)].mode, path::HandleMode::Auto);
    EXPECT_EQ(definition.points[usize(2)].mode, path::HandleMode::Independent);
    EXPECT_TRUE(definition.points[usize(2)].incoming.isApprox(Vec3(1, 2, 3)));
    EXPECT_EQ(definition.points[usize(3)].mode, path::HandleMode::Corner);
}

TEST(PathDefinition, AMirrorPointWithoutAnOutgoingHandleTakesItFromTheIncomingOne) {
    auto json = owe::ParseJson(R"JSON({"path": {"points": [
        {"position": "0 0 0", "incoming": "-3 -4 0", "mode": 1},
        {"position": "10 0 0", "mode": 3}]}})JSON"_str)
                    .unwrap();
    auto definition = path::PathDefinition::FromJson(json);
    EXPECT_TRUE(definition.points[usize(0)].outgoing.isApprox(Vec3(3, 4, 0)));
    EXPECT_TRUE(definition.points[usize(0)].incoming.isApprox(Vec3(-3, -4, 0)));
}

TEST(PathDefinition, ReadsTheDefaultsOfAPathWithoutPoints) {
    auto json       = owe::ParseJson(R"JSON({"path": {}})JSON"_str).unwrap();
    auto definition = path::PathDefinition::FromJson(json);
    EXPECT_FALSE(definition.closed);
    EXPECT_EQ(definition.quality, 1);
    // two points: the origin and 200 along x
    ASSERT_EQ(definition.points.len(), usize(2));
    EXPECT_TRUE(definition.points[usize(0)].position.isApprox(Vec3(0, 0, 0)));
    EXPECT_TRUE(definition.points[usize(1)].position.isApprox(Vec3(200, 0, 0)));
    EXPECT_NEAR(path::PathCurve::Build(definition).Length(), 200.0f, 1e-2f);
    // a point's mode out of range is auto
    auto odd = owe::ParseJson(R"JSON({"path": {"points": [{"mode": 9}, {"mode": -1}]}})JSON"_str).unwrap();
    auto odds = path::PathDefinition::FromJson(odd);
    EXPECT_EQ(odds.points[usize(0)].mode, path::HandleMode::Auto);
    EXPECT_EQ(odds.points[usize(1)].mode, path::HandleMode::Auto);
}

// A path whose points are animated changes its curve in place: what shares it sees the new length and shape, and
// the revision says it changed
TEST(PathCurveRebuild, ReplacesTheShapeOfASharedCurveAndCountsARevision) {
    auto shared = rstd::sync::Arc<path::PathCurve>::make(Line());
    auto other  = shared.clone();
    EXPECT_NEAR(shared->Length(), 100.0f, 1e-3f);
    const auto before = other->Revision();

    Vec<path::PathPoint> points;
    points.push(Point(Vec3(0, 0, 0)));
    points.push(Point(Vec3(300, 400, 0)));
    shared->Rebuild(Definition(false, 1, rstd::move(points)));

    EXPECT_NEAR(other->Length(), 500.0f, 1e-3f);
    EXPECT_GT(other->Revision(), before);
    auto end = other->Evaluate(1.0f, false);
    ASSERT_TRUE(end.is_some());
    EXPECT_NEAR((*end).position.x(), 300.0f, 1e-3f);
    EXPECT_NEAR((*end).position.y(), 400.0f, 1e-3f);
    // the tangent follows the new direction
    EXPECT_NEAR((*end).tangent.x(), 0.6f, 1e-4f);
    EXPECT_NEAR((*end).tangent.y(), 0.8f, 1e-4f);
    // a closed definition makes it closed, and the handles are resolved again
    Vec<path::PathPoint> loop;
    loop.push(Point(Vec3(0, 0, 0)));
    loop.push(Point(Vec3(100, 0, 0)));
    loop.push(Point(Vec3(100, 100, 0)));
    shared->Rebuild(Definition(true, 1, rstd::move(loop)));
    EXPECT_TRUE(other->Closed());
    EXPECT_EQ(other->Points().len(), usize(3));
}

