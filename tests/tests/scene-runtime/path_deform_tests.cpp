#include <rstd/test/gtest.hpp>
#include <cmath>
#include <initializer_list>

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

auto Definition(bool closed, Vec<path::PathPoint> points) -> path::PathDefinition {
    return path::PathDefinition { .closed = closed, .quality = 1, .points = rstd::move(points) };
}

// 0 to 100 along x
auto Line() -> path::PathCurve {
    Vec<path::PathPoint> points;
    points.push(Point(Vec3(0, 0, 0)));
    points.push(Point(Vec3(100, 0, 0)));
    return path::PathCurve::Build(Definition(false, rstd::move(points)));
}

// a closed square of 100, 400 around
auto Square() -> path::PathCurve {
    Vec<path::PathPoint> points;
    points.push(Point(Vec3(0, 0, 0)));
    points.push(Point(Vec3(100, 0, 0)));
    points.push(Point(Vec3(100, 100, 0)));
    points.push(Point(Vec3(0, 100, 0)));
    return path::PathCurve::Build(Definition(true, rstd::move(points)));
}

auto Bend() -> path::PathCurve {
    Vec<path::PathPoint> points;
    points.push(Point(Vec3(0, 0, 0), path::HandleMode::Independent, Vec3::Zero(), Vec3(0, 50, 0)));
    points.push(
        Point(Vec3(100, 0, 0), path::HandleMode::Independent, Vec3(0, 50, 0), Vec3::Zero()));
    return path::PathCurve::Build(Definition(false, rstd::move(points)));
}

auto Settings(path::PathDeformMode mode, float progress, bool align_start = true,
              bool align_end = true) -> path::PathDeformSettings {
    path::PathDeformSettings settings;
    settings.enabled     = true;
    settings.mode        = mode;
    settings.progress    = progress;
    settings.align_start = align_start;
    settings.align_end   = align_end;
    return settings;
}

auto Strip(const path::PathCurve& curve, const path::PathDeformSettings& settings, float width,
           float length) -> path::PathDeformStrip {
    auto strip = path::BuildPathDeformStrip(curve, settings, width, length);
    EXPECT_TRUE(strip.is_some());
    return rstd::move(strip).unwrap();
}

// the pair k's two vertices
const path::PathDeformVertex& Left(const path::PathDeformStrip& strip, usize pair) {
    return strip.vertices[pair * usize(2)];
}
const path::PathDeformVertex& Right(const path::PathDeformStrip& strip, usize pair) {
    return strip.vertices[pair * usize(2) + usize(1)];
}

} // namespace

TEST(PathDeformSettings, DefaultsAreOffWithAFullFixedLengthStrip) {
    auto json     = owe::ParseJson(R"({"name":"plain"})"_str).unwrap();
    auto settings = path::PathDeformSettings::FromJson(json);
    EXPECT_FALSE(settings.enabled);
    EXPECT_EQ(settings.source, 0);
    EXPECT_EQ(settings.mode, path::PathDeformMode::FixedLength);
    EXPECT_EQ(settings.orientation, path::PathDeformOrientation::PathPlane);
    EXPECT_FLOAT_EQ(settings.progress, 1.0f);
    EXPECT_TRUE(settings.align_start);
    EXPECT_TRUE(settings.align_end);
    EXPECT_FLOAT_EQ(settings.width, 0.0f);
    EXPECT_FLOAT_EQ(settings.length, 0.0f);
    EXPECT_FLOAT_EQ(settings.feather, 0.0f);
}

TEST(PathDeformSettings, ReadsEveryKey) {
    auto json = owe::ParseJson(R"JSON({
        "pathdeform": true, "pathdeformsource": 7, "pathdeformmode": 2,
        "pathdeformorientation": 1, "pathdeformprogress": 0.25,
        "pathdeformalignstart": false, "pathdeformalignend": false,
        "pathdeformwidth": 30, "pathdeformlength": 120, "pathdeformfeather": 8})JSON"_str)
                    .unwrap();
    auto settings = path::PathDeformSettings::FromJson(json);
    EXPECT_TRUE(settings.enabled);
    EXPECT_EQ(settings.source, 7);
    EXPECT_EQ(settings.mode, path::PathDeformMode::Reveal);
    EXPECT_EQ(settings.orientation, path::PathDeformOrientation::CameraFacing);
    EXPECT_FLOAT_EQ(settings.progress, 0.25f);
    EXPECT_FALSE(settings.align_start);
    EXPECT_FALSE(settings.align_end);
    EXPECT_FLOAT_EQ(settings.width, 30.0f);
    EXPECT_FLOAT_EQ(settings.length, 120.0f);
    EXPECT_FLOAT_EQ(settings.feather, 8.0f);
}

TEST(PathDeformSettings, ReadsKeysThatHoldAValueObject) {
    auto json = owe::ParseJson(
                    R"JSON({"pathdeform": true, "pathdeformprogress": {"value": 0.5}})JSON"_str)
                    .unwrap();
    auto settings = path::PathDeformSettings::FromJson(json);
    EXPECT_TRUE(settings.enabled);
    EXPECT_FLOAT_EQ(settings.progress, 0.5f);
}

TEST(PathDeformSettings, WidthAndLengthFallBackToTheLayersSizeAndAreCapped) {
    path::PathDeformSettings settings;
    EXPECT_FLOAT_EQ(settings.ResolvedWidth(48.0f), 48.0f);
    EXPECT_FLOAT_EQ(settings.ResolvedLength(300.0f), 300.0f);
    settings.width  = 20.0f;
    settings.length = 90.0f;
    EXPECT_FLOAT_EQ(settings.ResolvedWidth(48.0f), 20.0f);
    EXPECT_FLOAT_EQ(settings.ResolvedLength(300.0f), 90.0f);
    settings.width  = 1e12f;
    settings.length = 1e12f;
    EXPECT_FLOAT_EQ(settings.ResolvedWidth(48.0f), 1e8f);
    EXPECT_FLOAT_EQ(settings.ResolvedLength(300.0f), 1e8f);
}

TEST(PathDeformStrip, FixedLengthAtTheStartIsOnePairAtEachEnd) {
    auto line  = Line();
    auto strip = Strip(line, Settings(path::PathDeformMode::FixedLength, 0.0f), 20.0f, 40.0f);
    ASSERT_EQ(strip.vertices.len(), usize(4));
    EXPECT_NEAR(strip.length, 40.0f, 1e-3f);

    // the +side vertex (v = 0) is to the left of the way, the -side vertex (v = 1) to the right
    const auto& left0  = Left(strip, usize(0));
    const auto& right0 = Right(strip, usize(0));
    EXPECT_TRUE(left0.position.isApprox(Vec3(0, 10, 0), 1e-4f));
    EXPECT_TRUE(right0.position.isApprox(Vec3(0, -10, 0), 1e-4f));
    EXPECT_FLOAT_EQ(left0.uv.x(), 0.0f);
    EXPECT_FLOAT_EQ(left0.uv.y(), 0.0f);
    EXPECT_FLOAT_EQ(right0.uv.x(), 0.0f);
    EXPECT_FLOAT_EQ(right0.uv.y(), 1.0f);
    EXPECT_NEAR(left0.distance.x(), 0.0f, 1e-4f);
    EXPECT_FLOAT_EQ(left0.distance.y(), 0.0f);

    const auto& left1  = Left(strip, usize(1));
    const auto& right1 = Right(strip, usize(1));
    EXPECT_TRUE(left1.position.isApprox(Vec3(40, 10, 0), 1e-3f));
    EXPECT_TRUE(right1.position.isApprox(Vec3(40, -10, 0), 1e-3f));
    EXPECT_FLOAT_EQ(left1.uv.x(), 1.0f);
    EXPECT_FLOAT_EQ(right1.uv.x(), 1.0f);
    EXPECT_NEAR(left1.distance.x(), 40.0f, 1e-3f);

    // the path plane: the normal is +z, the tangent the way the path runs with a w of 1
    for (const auto& vertex : strip.vertices) {
        EXPECT_TRUE(vertex.normal.isApprox(Vec3(0, 0, 1), 1e-5f));
        EXPECT_TRUE(vertex.tangent.head<3>().isApprox(Vec3(1, 0, 0), 1e-4f));
        EXPECT_FLOAT_EQ(vertex.tangent.w(), 1.0f);
    }
    // a quad strip: (i, i+1, i+2), (i+1, i+3, i+2)
    ASSERT_EQ(strip.indices.len(), usize(6));
    const rstd::uint32_t expected[6] = { 0, 1, 2, 1, 3, 2 };
    for (usize k {}; k < usize(6); ++k) EXPECT_EQ(strip.indices[k], expected[k.to_primitive()]);
}

TEST(PathDeformStrip, FixedLengthSlidesFromTheStartToTheEndWithItsProgress) {
    auto line = Line();
    // progress 1: the last 40 of the path
    {
        auto strip = Strip(line, Settings(path::PathDeformMode::FixedLength, 1.0f), 20.0f, 40.0f);
        ASSERT_EQ(strip.vertices.len(), usize(4));
        EXPECT_NEAR(Left(strip, usize(0)).position.x(), 60.0f, 1e-3f);
        EXPECT_NEAR(Left(strip, usize(1)).position.x(), 100.0f, 1e-3f);
        EXPECT_NEAR(Left(strip, usize(0)).distance.x(), 60.0f, 1e-3f);
    }
    // halfway: 30 to 70
    {
        auto strip = Strip(line, Settings(path::PathDeformMode::FixedLength, 0.5f), 20.0f, 40.0f);
        ASSERT_EQ(strip.vertices.len(), usize(4));
        EXPECT_NEAR(Left(strip, usize(0)).position.x(), 30.0f, 1e-3f);
        EXPECT_NEAR(Left(strip, usize(1)).position.x(), 70.0f, 1e-3f);
        EXPECT_FLOAT_EQ(Left(strip, usize(1)).uv.x(), 1.0f);
    }
}

TEST(PathDeformStrip, WithoutAlignStartTheStripEntersThePathFromBehindItsStart) {
    auto line = Line();
    // progress 0.25, not aligned at the start: from -40 + 0.25 * 100 = -15 to 0.25 * 100 = 25
    auto strip =
        Strip(line, Settings(path::PathDeformMode::FixedLength, 0.25f, false, true), 20.0f, 40.0f);
    // the strip's start (before the path, held to its first point), the path's start where the
    // image is cut (u = 15 / 40), and the strip's end
    ASSERT_EQ(strip.vertices.len(), usize(6));
    EXPECT_NEAR(strip.length, 40.0f, 1e-3f);
    EXPECT_NEAR(Left(strip, usize(0)).distance.x(), -15.0f, 1e-3f);
    EXPECT_NEAR(Left(strip, usize(0)).position.x(), 0.0f, 1e-3f);
    EXPECT_FLOAT_EQ(Left(strip, usize(0)).uv.x(), 0.0f);
    EXPECT_NEAR(Left(strip, usize(1)).distance.x(), 0.0f, 1e-4f);
    EXPECT_NEAR(Left(strip, usize(1)).position.x(), 0.0f, 1e-3f);
    EXPECT_NEAR(Left(strip, usize(1)).uv.x(), 15.0f / 40.0f, 1e-4f);
    EXPECT_NEAR(Left(strip, usize(2)).distance.x(), 25.0f, 1e-3f);
    EXPECT_NEAR(Left(strip, usize(2)).position.x(), 25.0f, 1e-3f);
    EXPECT_FLOAT_EQ(Left(strip, usize(2)).uv.x(), 1.0f);
}

TEST(PathDeformStrip, WithoutAlignEndTheStripLeavesPastTheEnd) {
    auto line = Line();
    // progress 1: from the path's end to 40 past it
    auto strip =
        Strip(line, Settings(path::PathDeformMode::FixedLength, 1.0f, true, false), 20.0f, 40.0f);
    ASSERT_EQ(strip.vertices.len(), usize(4));
    EXPECT_NEAR(Left(strip, usize(0)).distance.x(), 100.0f, 1e-3f);
    EXPECT_NEAR(Left(strip, usize(1)).distance.x(), 140.0f, 1e-3f);
    // the position beyond the end is held at the end
    EXPECT_NEAR(Left(strip, usize(1)).position.x(), 100.0f, 1e-3f);
}

TEST(PathDeformStrip, StretchRunsFromTheStartToTheProgress) {
    auto line  = Line();
    auto strip = Strip(line, Settings(path::PathDeformMode::Stretch, 0.5f), 20.0f, 40.0f);
    ASSERT_EQ(strip.vertices.len(), usize(4));
    EXPECT_NEAR(strip.length, 50.0f, 1e-3f);
    EXPECT_NEAR(Left(strip, usize(0)).position.x(), 0.0f, 1e-3f);
    EXPECT_NEAR(Left(strip, usize(1)).position.x(), 50.0f, 1e-3f);
    EXPECT_FLOAT_EQ(Left(strip, usize(1)).uv.x(), 1.0f);
    EXPECT_NEAR(Left(strip, usize(1)).distance.x(), 50.0f, 1e-3f);
}

TEST(PathDeformStrip, StretchWithNoProgressIsNothing) {
    auto line = Line();
    EXPECT_TRUE(
        path::BuildPathDeformStrip(line, Settings(path::PathDeformMode::Stretch, 0.0f), 20.0f, 40.0f)
            .is_none());
}

TEST(PathDeformStrip, RevealCoversTheWholePath) {
    auto line  = Line();
    auto strip = Strip(line, Settings(path::PathDeformMode::Reveal, 0.3f), 20.0f, 40.0f);
    ASSERT_EQ(strip.vertices.len(), usize(4));
    EXPECT_NEAR(strip.length, 100.0f, 1e-3f);
    EXPECT_NEAR(Left(strip, usize(0)).position.x(), 0.0f, 1e-3f);
    EXPECT_NEAR(Left(strip, usize(1)).position.x(), 100.0f, 1e-3f);
}

TEST(PathDeformStrip, ACurveGetsAPairAtEveryFlattenedSample) {
    auto bend  = Bend();
    auto strip = Strip(bend, Settings(path::PathDeformMode::Reveal, 1.0f), 10.0f, 40.0f);
    const auto samples = bend.Samples().len();
    ASSERT_GT(samples, usize(2));
    // the boundary at 0, every sample between, the boundary at the end
    EXPECT_EQ(strip.vertices.len(), samples * usize(2));
    EXPECT_EQ(strip.indices.len(), (samples - usize(1)) * usize(6));
    float last_distance = -1.0f;
    float last_u        = -1.0f;
    for (usize pair {}; pair < samples; ++pair) {
        const auto& left  = Left(strip, pair);
        const auto& right = Right(strip, pair);
        EXPECT_GT(left.distance.x(), last_distance);
        EXPECT_GE(left.uv.x(), last_u);
        last_distance = left.distance.x();
        last_u        = left.uv.x();
        // the strip is centred on the path: the two sides are the width apart across the tangent
        EXPECT_NEAR((left.position - right.position).norm(), 10.0f, 1e-3f);
        const Vec3 tangent = left.tangent.head<3>();
        EXPECT_NEAR((left.position - right.position).dot(tangent), 0.0f, 1e-3f);
        EXPECT_NEAR(left.uv.x(), left.distance.x() / strip.length, 1e-4f);
    }
    EXPECT_FLOAT_EQ(Left(strip, usize(0)).uv.x(), 0.0f);
    EXPECT_FLOAT_EQ(Left(strip, samples - usize(1)).uv.x(), 1.0f);
    // a bend that leaves upward and arrives downward: the strip's side turns with it
    EXPECT_NEAR(Left(strip, usize(0)).position.x(), -5.0f, 1e-3f);
    EXPECT_NEAR(Left(strip, samples - usize(1)).position.x(), 105.0f, 1e-2f);
}

TEST(PathDeformStrip, AClosedPathsStripKeepsItsCornersAndMeasuresFromItsStart) {
    auto square = Square();
    // progress 0.3 of 400 is 120, 50 behind it is 70: the corner at 100 comes twice
    // (its two tangents)
    auto strip = Strip(square, Settings(path::PathDeformMode::FixedLength, 0.3f), 10.0f, 50.0f);
    ASSERT_EQ(strip.vertices.len(), usize(8));
    EXPECT_NEAR(strip.length, 50.0f, 1e-3f);
    EXPECT_NEAR(Left(strip, usize(0)).position.x(), 70.0f, 1e-2f);
    // the end is on the right side now (running up), so its left is to the -x
    EXPECT_NEAR(Left(strip, usize(3)).position.x(), 95.0f, 1e-2f);
    EXPECT_NEAR(Left(strip, usize(3)).position.y(), 20.0f, 1e-2f);
    // the distances count from the strip's start
    EXPECT_NEAR(Left(strip, usize(0)).distance.x(), 0.0f, 1e-3f);
    EXPECT_NEAR(Left(strip, usize(1)).distance.x(), 30.0f, 1e-2f);
    EXPECT_NEAR(Left(strip, usize(2)).distance.x(), 30.0f, 1e-2f);
    EXPECT_NEAR(Left(strip, usize(3)).distance.x(), 50.0f, 1e-3f);
    EXPECT_NEAR(Left(strip, usize(1)).uv.x(), 30.0f / 50.0f, 1e-4f);
    // the corner's two tangents: along x, then along y
    EXPECT_TRUE(Left(strip, usize(1)).tangent.head<3>().isApprox(Vec3(1, 0, 0), 1e-3f));
    EXPECT_TRUE(Left(strip, usize(2)).tangent.head<3>().isApprox(Vec3(0, 1, 0), 1e-3f));
}

TEST(PathDeformStrip, AClosedPathsStripWrapsAroundItsStart) {
    auto square = Square();
    // progress 0.05: the end 20 along, the start 30 behind the path's start
    auto strip = Strip(square, Settings(path::PathDeformMode::FixedLength, 0.05f), 10.0f, 50.0f);
    EXPECT_NEAR(strip.length, 50.0f, 1e-3f);
    const usize pairs = strip.vertices.len() / usize(2);
    ASSERT_GE(pairs, usize(3));
    // the start: 30 before the first point, on the last side (x = 0, running down from y = 100)
    EXPECT_NEAR(Left(strip, usize(0)).position.x(), 5.0f, 1e-2f);
    EXPECT_NEAR(Left(strip, usize(0)).position.y(), 30.0f, 1e-2f);
    // the end: 20 along the first side
    EXPECT_NEAR(Left(strip, pairs - usize(1)).position.x(), 20.0f, 1e-2f);
    EXPECT_NEAR(Left(strip, pairs - usize(1)).position.y(), 5.0f, 1e-2f);
    // the distances count from the strip's start and never go backwards
    EXPECT_NEAR(Left(strip, usize(0)).distance.x(), 0.0f, 1e-3f);
    EXPECT_NEAR(Left(strip, pairs - usize(1)).distance.x(), 50.0f, 1e-3f);
    float last = -1.0f;
    for (usize pair {}; pair < pairs; ++pair) {
        EXPECT_GE(Left(strip, pair).distance.x(), last);
        last = Left(strip, pair).distance.x();
    }
}

TEST(PathDeformStrip, AClosedPathsStripIsNoLongerThanThePath) {
    auto square = Square();
    auto strip = Strip(square, Settings(path::PathDeformMode::FixedLength, 0.5f), 10.0f, 1000.0f);
    EXPECT_NEAR(strip.length, 400.0f, 1e-2f);
}

TEST(PathDeformStrip, ARotatedPathTurnsTheSideWithIt) {
    // a path straight up: the +side is to the left of the way, so -x
    Vec<path::PathPoint> points;
    points.push(Point(Vec3(0, 0, 0)));
    points.push(Point(Vec3(0, 100, 0)));
    auto up    = path::PathCurve::Build(Definition(false, rstd::move(points)));
    auto strip = Strip(up, Settings(path::PathDeformMode::Reveal, 1.0f), 20.0f, 40.0f);
    EXPECT_TRUE(Left(strip, usize(0)).position.isApprox(Vec3(-10, 0, 0), 1e-3f));
    EXPECT_TRUE(Right(strip, usize(0)).position.isApprox(Vec3(10, 0, 0), 1e-3f));
}

TEST(PathDeformStrip, NothingIsBuiltForAPathWithoutLengthOrAStripWithoutSize) {
    auto line = Line();
    EXPECT_TRUE(
        path::BuildPathDeformStrip(line, Settings(path::PathDeformMode::FixedLength, 0.0f), 0.0f, 40.0f)
            .is_none());
    EXPECT_TRUE(
        path::BuildPathDeformStrip(line, Settings(path::PathDeformMode::FixedLength, 0.0f), 20.0f, 0.0f)
            .is_none());
}

TEST(PathDeformReveal, IsOnlyForTheRevealMode) {
    for (auto mode : { path::PathDeformMode::FixedLength, path::PathDeformMode::Stretch }) {
        auto reveal = path::PathDeformRevealFor(Settings(mode, 0.5f), 100.0f);
        EXPECT_FLOAT_EQ(reveal.x, -1.0f);
        EXPECT_FLOAT_EQ(reveal.y, 0.0f);
    }
}

TEST(PathDeformReveal, GrowsWithTheProgressAndFeathersItsEdge) {
    auto settings    = Settings(path::PathDeformMode::Reveal, 0.5f);
    settings.feather = 20.0f;
    // t * (feather + L) = 60 of 100, the feather 20 (it fits in what is left, 0.5 * 120)
    auto half = path::PathDeformRevealFor(settings, 100.0f);
    EXPECT_FLOAT_EQ(half.x, 60.0f);
    EXPECT_FLOAT_EQ(half.y, 20.0f);
    // nothing is shown at 0, the feather ahead of it
    settings.progress = 0.0f;
    auto none         = path::PathDeformRevealFor(settings, 100.0f);
    EXPECT_FLOAT_EQ(none.x, 0.0f);
    EXPECT_FLOAT_EQ(none.y, 20.0f);
    // everything at 1, the feather having left
    settings.progress = 1.0f;
    auto all          = path::PathDeformRevealFor(settings, 100.0f);
    EXPECT_FLOAT_EQ(all.x, 100.0f);
    EXPECT_FLOAT_EQ(all.y, 0.0f);
    // progress and feather are held to their ranges
    settings.progress = 7.0f;
    settings.feather  = -3.0f;
    auto held         = path::PathDeformRevealFor(settings, 100.0f);
    EXPECT_FLOAT_EQ(held.x, 100.0f);
    EXPECT_FLOAT_EQ(held.y, 0.0f);
}
