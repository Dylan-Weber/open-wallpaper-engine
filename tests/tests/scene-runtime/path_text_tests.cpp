#include <rstd/test/gtest.hpp>
#include <cmath>

import rstd;
import eigen;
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

// a closed square of 100, 400 around, starting along +x
auto Square() -> path::PathCurve {
    Vec<path::PathPoint> points;
    points.push(Point(Vec3(0, 0, 0)));
    points.push(Point(Vec3(100, 0, 0)));
    points.push(Point(Vec3(100, 100, 0)));
    points.push(Point(Vec3(0, 100, 0)));
    return path::PathCurve::Build(Definition(true, rstd::move(points)));
}

// an arch: up from (0, 0), over, and down to (100, 0)
auto Arch() -> path::PathCurve {
    Vec<path::PathPoint> points;
    points.push(Point(Vec3(0, 0, 0), path::HandleMode::Independent, Vec3::Zero(), Vec3(0, 80, 0)));
    points.push(
        Point(Vec3(100, 0, 0), path::HandleMode::Independent, Vec3(0, 80, 0), Vec3::Zero()));
    return path::PathCurve::Build(Definition(false, rstd::move(points)));
}

auto Settings(float progress, bool align_start = true, bool align_end = true)
    -> path::PathDeformSettings {
    path::PathDeformSettings settings;
    settings.enabled     = true;
    settings.mode        = path::PathDeformMode::Characters;
    settings.progress    = progress;
    settings.align_start = align_start;
    settings.align_end   = align_end;
    return settings;
}

// three letters of 10 along the text, from 0 to 30
auto Letters() -> Vec<path::PathTextUnit> {
    Vec<path::PathTextUnit> units;
    units.push(path::PathTextUnit { .start = 0.0f, .end = 10.0f });
    units.push(path::PathTextUnit { .start = 10.0f, .end = 20.0f });
    units.push(path::PathTextUnit { .start = 20.0f, .end = 30.0f });
    return units;
}

auto Place(const path::PathCurve& curve, const path::PathDeformSettings& settings,
           const Vec<path::PathTextUnit>& units, float start, float end, bool align = true)
    -> Vec<path::PathTextPlacement> {
    return path::PlacePathText(curve, settings, start, end, units.as_slice(), align);
}

} // namespace

TEST(PathText, LettersOnAStraightPathSitAtTheirCentresFromTheStart) {
    auto placed = Place(Line(), Settings(0.0f), Letters(), 0.0f, 30.0f);
    ASSERT_EQ(placed.len(), usize(3));
    for (usize index {}; index < usize(3); ++index) {
        EXPECT_TRUE(placed[index].visible);
        EXPECT_NEAR(placed[index].position.x(), 5.0f + 10.0f * float(index.to_primitive()), 1e-3f);
        EXPECT_NEAR(placed[index].position.y(), 0.0f, 1e-3f);
        EXPECT_NEAR(placed[index].tangent.x(), 1.0f, 1e-4f);
        EXPECT_NEAR(placed[index].tangent.y(), 0.0f, 1e-4f);
    }
}

TEST(PathText, TheProgressSlidesTheTextFromTheStartToTheEnd) {
    // fixed length 30 of a path of 100: the first letter's start goes from 0 to 70
    auto half = Place(Line(), Settings(0.5f), Letters(), 0.0f, 30.0f);
    EXPECT_NEAR(half[usize(0)].position.x(), 40.0f, 1e-3f);
    EXPECT_NEAR(half[usize(2)].position.x(), 60.0f, 1e-3f);
    auto end = Place(Line(), Settings(1.0f), Letters(), 0.0f, 30.0f);
    EXPECT_NEAR(end[usize(0)].position.x(), 75.0f, 1e-3f);
    EXPECT_NEAR(end[usize(2)].position.x(), 95.0f, 1e-3f);
}

TEST(PathText, TheTextsOwnStartIsNotPlacedOnThePath) {
    // the text's first ink is 4 in: its start, not the 0 of the advance axis, is at the path's
    Vec<path::PathTextUnit> units;
    units.push(path::PathTextUnit { .start = 4.0f, .end = 14.0f });
    units.push(path::PathTextUnit { .start = 14.0f, .end = 24.0f });
    auto placed = Place(Line(), Settings(0.0f), units, 4.0f, 24.0f);
    EXPECT_NEAR(placed[usize(0)].position.x(), 5.0f, 1e-3f);
    EXPECT_NEAR(placed[usize(1)].position.x(), 15.0f, 1e-3f);
}

TEST(PathText, ASpaceBetweenWordsKeepsItsLengthOnThePath) {
    Vec<path::PathTextUnit> words;
    words.push(path::PathTextUnit { .start = 0.0f, .end = 20.0f });
    words.push(path::PathTextUnit { .start = 30.0f, .end = 50.0f });
    auto placed = Place(Line(), Settings(0.0f), words, 0.0f, 50.0f);
    EXPECT_NEAR(placed[usize(0)].position.x(), 10.0f, 1e-3f);
    EXPECT_NEAR(placed[usize(1)].position.x(), 40.0f, 1e-3f);
}

TEST(PathText, LettersTurnWithAnArchedPath) {
    const auto curve   = Arch();
    auto       placed  = Place(curve, Settings(0.5f), Letters(), 0.0f, 30.0f);
    const float length = curve.Length();
    const float start  = 0.5f * (length - 30.0f);
    for (usize index {}; index < usize(3); ++index) {
        const float centre = 5.0f + 10.0f * float(index.to_primitive());
        auto        want   = curve.Evaluate((start + centre) / length, true);
        ASSERT_TRUE(want.is_some());
        EXPECT_TRUE(placed[index].visible);
        EXPECT_NEAR(placed[index].position.x(), (*want).position.x(), 1e-3f);
        EXPECT_NEAR(placed[index].position.y(), (*want).position.y(), 1e-3f);
        EXPECT_NEAR(placed[index].tangent.x(), (*want).tangent.x(), 1e-4f);
        EXPECT_NEAR(placed[index].tangent.y(), (*want).tangent.y(), 1e-4f);
    }
    // the middle letter is at the top of the arch, which runs level there
    EXPECT_NEAR(placed[usize(1)].tangent.y(), 0.0f, 0.05f);
    // the first rises and the last falls
    EXPECT_GT(placed[usize(0)].tangent.y(), 0.0f);
    EXPECT_LT(placed[usize(2)].tangent.y(), 0.0f);
}

TEST(PathText, WithoutAligningTheLettersStayUpright) {
    auto placed = Place(Arch(), Settings(0.5f), Letters(), 0.0f, 30.0f, false);
    for (usize index {}; index < usize(3); ++index) {
        EXPECT_NEAR(placed[index].tangent.x(), 1.0f, 1e-6f);
        EXPECT_NEAR(placed[index].tangent.y(), 0.0f, 1e-6f);
    }
}

TEST(PathText, ALettersVerticalOffsetMovesItAlongThePathsNormal) {
    Vec<path::PathTextUnit> units;
    units.push(path::PathTextUnit { .start = 0.0f, .end = 10.0f, .offset = 7.0f });
    auto placed = Place(Line(), Settings(0.0f), units, 0.0f, 10.0f);
    // the normal of a path running along +x is +y
    EXPECT_NEAR(placed[usize(0)].position.x(), 5.0f, 1e-3f);
    EXPECT_NEAR(placed[usize(0)].position.y(), 7.0f, 1e-3f);
}

TEST(PathText, LettersBeforeTheStartOfAnOpenPathAreHidden) {
    // not "start fully in view": at 0 the text lies wholly before the path
    auto before = Place(Line(), Settings(0.0f, false, true), Letters(), 0.0f, 30.0f);
    for (usize index {}; index < usize(3); ++index) EXPECT_FALSE(before[index].visible);
    // a third of the way in, the text starts at 20 - 10 = a quarter of its 30 before the path's end of 0
    auto entering = Place(Line(), Settings(0.5f, false, true), Letters(), 0.0f, 30.0f);
    // the first letter's start is (1 - 0.5) * -30 + 0.5 * 70 = 20
    EXPECT_TRUE(entering[usize(0)].visible);
    EXPECT_NEAR(entering[usize(0)].position.x(), 25.0f, 1e-3f);
}

TEST(PathText, LettersPastTheEndOfAnOpenPathAreHidden) {
    // not "finish fully in view": the first letter's start goes to the path's end (90 at 0.9)
    auto leaving = Place(Line(), Settings(0.9f, true, false), Letters(), 0.0f, 30.0f);
    EXPECT_TRUE(leaving[usize(0)].visible);  // 90..100
    EXPECT_FALSE(leaving[usize(1)].visible); // 100..110
    EXPECT_FALSE(leaving[usize(2)].visible);
    auto gone = Place(Line(), Settings(1.0f, true, false), Letters(), 0.0f, 30.0f);
    for (usize index {}; index < usize(3); ++index) EXPECT_FALSE(gone[index].visible);
}

TEST(PathText, AnAlignedStartKeepsEveryLetterInViewAtTheStart) {
    auto placed = Place(Line(), Settings(0.0f, true, true), Letters(), 0.0f, 30.0f);
    for (usize index {}; index < usize(3); ++index) EXPECT_TRUE(placed[index].visible);
}

TEST(PathText, ClosedPathsWrapTheTextAroundTheirStart) {
    // a closed path of 400: the text ends at the progress (0 is the start) and runs back from it
    auto placed = Place(Square(), Settings(0.0f), Letters(), 0.0f, 30.0f);
    for (usize index {}; index < usize(3); ++index) EXPECT_TRUE(placed[index].visible);
    // the first letter's centre is 25 before the start: 25 up the left side, running down
    EXPECT_NEAR(placed[usize(0)].position.x(), 0.0f, 1e-2f);
    EXPECT_NEAR(placed[usize(0)].position.y(), 25.0f, 1e-2f);
    EXPECT_NEAR(placed[usize(0)].tangent.y(), -1.0f, 1e-3f);
    // the last letter's centre is 5 before it
    EXPECT_NEAR(placed[usize(2)].position.y(), 5.0f, 1e-2f);
}

TEST(PathText, AClosedPathsProgressMovesTheTextsEnd) {
    auto placed = Place(Square(), Settings(0.5f), Letters(), 0.0f, 30.0f);
    // the end is 200 along (the square's far corner row); the first letter's centre is at 175
    EXPECT_NEAR(placed[usize(0)].position.x(), 100.0f, 1e-2f);
    EXPECT_NEAR(placed[usize(0)].position.y(), 75.0f, 1e-2f);
    EXPECT_NEAR(placed[usize(0)].tangent.y(), 1.0f, 1e-3f);
}

TEST(PathText, ProgressIsHeldToZeroAndOne) {
    auto below = Place(Line(), Settings(-3.0f), Letters(), 0.0f, 30.0f);
    auto start = Place(Line(), Settings(0.0f), Letters(), 0.0f, 30.0f);
    auto above = Place(Line(), Settings(4.0f), Letters(), 0.0f, 30.0f);
    auto end   = Place(Line(), Settings(1.0f), Letters(), 0.0f, 30.0f);
    EXPECT_NEAR(below[usize(1)].position.x(), start[usize(1)].position.x(), 1e-4f);
    EXPECT_NEAR(above[usize(1)].position.x(), end[usize(1)].position.x(), 1e-4f);
}

TEST(PathText, AnUnusablePathHidesEverything) {
    Vec<path::PathPoint> points;
    points.push(Point(Vec3(5, 5, 0)));
    points.push(Point(Vec3(5, 5, 0)));
    auto curve  = path::PathCurve::Build(Definition(false, rstd::move(points)));
    auto placed = Place(curve, Settings(0.5f), Letters(), 0.0f, 30.0f);
    ASSERT_EQ(placed.len(), usize(3));
    for (usize index {}; index < usize(3); ++index) EXPECT_FALSE(placed[index].visible);
}
