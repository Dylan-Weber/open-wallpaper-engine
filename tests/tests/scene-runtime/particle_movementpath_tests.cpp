#include <rstd/test/gtest.hpp>
#include <algorithm>
#include <cmath>

import rstd;
import rstd.cppstd;
import eigen;
import wescene.json;
import wescene.particle;
import wescene.particle.program;
import wescene.path;
import wescene.pkg.parse;
import wescene.scene;
import wescene.types;
import wescene.utils;

using namespace rstd::prelude;
using rstd::sync::Arc;
using namespace rstd::literals;

// The movementpath operator ("Move along path", PATHS_2_9.md section 3): particles that ride a path
// object by distance, by progress a second, or over their lifetime, and what they do at its end.

namespace
{

namespace particle = owe::particle;
namespace path     = owe::path;
using Vec3         = Eigen::Vector3f;

auto Corner(Vec3 position) -> path::PathPoint {
    return path::PathPoint { .position = position, .mode = path::HandleMode::Corner };
}

auto MakePath(Vec<path::PathPoint> points, bool closed = false) -> Arc<owe::ParticlePathSource> {
    return Arc<owe::ParticlePathSource>::make(owe::ParticlePathSource {
        .curve = Arc<path::PathCurve>::make(path::PathCurve::Build(path::PathDefinition {
            .closed = closed, .quality = 1, .points = rstd::move(points) })),
        .node  = None(),
    });
}

// 100 long, along x
auto Line() -> Arc<owe::ParticlePathSource> {
    Vec<path::PathPoint> points;
    points.push(Corner(Vec3(0, 0, 0)));
    points.push(Corner(Vec3(100, 0, 0)));
    return MakePath(rstd::move(points));
}

// 400 long, round the square
auto Square() -> Arc<owe::ParticlePathSource> {
    Vec<path::PathPoint> points;
    points.push(Corner(Vec3(0, 0, 0)));
    points.push(Corner(Vec3(100, 0, 0)));
    points.push(Corner(Vec3(100, 100, 0)));
    points.push(Corner(Vec3(0, 100, 0)));
    return MakePath(rstd::move(points), true);
}

struct Ride {
    Vec<Vec3> positions;
    Vec<Vec3> velocities;
};

// A layerpath emitter that births `count` particles at progress `born` and a movementpath operator
// with `operator_json`; reads the particles after `frames` frames of a sixtieth of a second.
struct Setup {
    Arc<owe::ParticlePathSource> source { Line() };
    // how the particle is born: a layerpath emitter at this progress, or a box at `origin`
    float born { 0.0f };
    bool  box { false };
    Vec3  origin { 0, 0, 0 };
    u32   count { u32(1) };
    float lifetime { 100.0f };
    // more operators, which run after the movementpath one
    Vec<String> others;
};

auto RideFor(Setup setup, ref<str> operator_json, int frames) -> Ride {
    owe::Scene             scene;
    owe::ParticleSubSystem subsystem(scene,
                                     Arc<owe::SceneMesh>::make(),
                                     u32(64),
                                     f64(1.0),
                                     u32(1),
                                     f64(1.0),
                                     owe::ParticleSubSystem::SpawnType::STATIC,
                                     owe::ParticleAnimationSpec {},
                                     {},
                                     u32(),
                                     f64(),
                                     f64(),
                                     true);
    auto owner = Arc<owe::SceneNode>::make(Vec3 { Vec3::Zero() }, Vec3 { 1, 1, 1 }, Vec3 { Vec3::Zero() });
    subsystem.SetOwnerNode(owner.as_ptr());
    auto override = Arc<owe::wpscene::ParticleInstanceoverride>::make();
    auto modifiers = owe::ParticleInstanceModifiers(
        override.clone(), owe::wpscene::Particle::EFlags { 0 }, true);
    subsystem.SetInstanceModifiers(modifiers.Clone());
    subsystem.SetPathSource(Some(setup.source.clone()));
    auto lifetime = rstd::format(
        R"({{"name":"lifetimerandom","min":{},"max":{}}})", f32(setup.lifetime), f32(setup.lifetime));
    subsystem.AddInitializer(
        owe::ParticleParser::GenInitializer(owe::ParseJson(lifetime.as_str()).unwrap(), u32(64)));
    if (setup.box) {
        owe::ParticleBoxEmitterArgs box {};
        box.instantaneous = setup.count;
        box.origin        = { setup.origin.x(), setup.origin.y(), setup.origin.z() };
        subsystem.AddEmitter(Box<dyn<particle::ParticleEmitterProgram>>::make(
            owe::BoxEmitterProgram(subsystem.SpawnPipeline(), rstd::move(box), usize())));
    } else {
        owe::wpscene::Emitter emitter;
        emitter.name          = String::make("layerpath"_str);
        emitter.instantaneous = setup.count;
        emitter.rate          = 0.0f;
        emitter.path_start    = setup.born;
        emitter.path_end      = setup.born;
        subsystem.AddEmitter(owe::ParticleParser::GenEmitter(emitter, subsystem, usize()));
    }
    usize index {};
    subsystem.AddOperator(owe::ParticleParser::GenOperator(
        owe::ParseJson(operator_json).unwrap(), modifiers.Clone(), subsystem, index++));
    for (const auto& other : setup.others)
        subsystem.AddOperator(owe::ParticleParser::GenOperator(
            owe::ParseJson(other.as_str()).unwrap(), modifiers.Clone(), subsystem, index++));
    subsystem.Finalize();
    for (int frame = 0; frame < frames; ++frame) subsystem.Tick(f64(1.0 / 60.0), false);

    Ride ride;
    auto& storage = subsystem.System().Instance(usize()).Storage();
    const auto states = subsystem.System().Instance(usize()).Binding().Read().States();
    for (usize index {}; index < states.len(); ++index) {
        if (! states[index].active) continue;
        particle::ParticleSlotReader value(storage, particle::ParticleSlot { .index = index });
        ride.positions.push(Vec3(value.Read(subsystem.Attributes().position)));
        ride.velocities.push(Vec3(value.Read(subsystem.Attributes().velocity)));
    }
    return ride;
}

} // namespace

TEST(MovementPath, ADistanceSpeedIsPathUnitsASecond) {
    // 40 units a second along a path of 100: 1.5 s = 90 frames to 60 units
    auto ride = RideFor(Setup {},
                        R"({"name":"movementpath","travelmode":0,"speedmin":40,"speedmax":40,"endbehavior":1})"_str,
                        90);
    ASSERT_EQ(ride.positions.len(), usize(1));
    EXPECT_NEAR(ride.positions[usize(0)].x(), 60.0f, 0.1f);
    EXPECT_NEAR(ride.positions[usize(0)].y(), 0.0f, 1e-3f);
    // the particle takes the path's speed
    EXPECT_NEAR(ride.velocities[usize(0)].x(), 40.0f, 0.5f);
}

TEST(MovementPath, ADistanceSpeedDoesNotDependOnTheLengthOfTheScale) {
    // a longer path is the same speed in units: 200 long, 40 a second, 1 s: 40 units
    Vec<path::PathPoint> points;
    points.push(Corner(Vec3(0, 0, 0)));
    points.push(Corner(Vec3(200, 0, 0)));
    Setup setup;
    setup.source = MakePath(rstd::move(points));
    auto ride    = RideFor(rstd::move(setup),
                        R"({"name":"movementpath","travelmode":0,"speedmin":40,"speedmax":40,"endbehavior":1})"_str,
                        60);
    EXPECT_NEAR(ride.positions[usize(0)].x(), 40.0f, 0.1f);
}

TEST(MovementPath, AProgressSpeedIsPercentOfThePathASecond) {
    // 50 % a second: after a second, half the path
    auto ride = RideFor(Setup {},
                        R"({"name":"movementpath","travelmode":1,"speedmin":50,"speedmax":50,"endbehavior":1})"_str,
                        60);
    EXPECT_NEAR(ride.positions[usize(0)].x(), 50.0f, 0.1f);
}

TEST(MovementPath, OverLifetimeTakesTheLapsInTheParticlesLife) {
    // one lap in 2 s of life: after 1 s, half way
    Setup setup;
    setup.lifetime = 2.0f;
    auto ride      = RideFor(rstd::move(setup),
                        R"({"name":"movementpath","travelmode":2,"laps":1,"endbehavior":1})"_str,
                        60);
    EXPECT_NEAR(ride.positions[usize(0)].x(), 50.0f, 1.0f);
}

TEST(MovementPath, LapsLoopAtTheEnd) {
    // three laps in 3 s: after 1.5 s, one and a half laps: half the path again
    Setup setup;
    setup.lifetime = 3.0f;
    auto ride      = RideFor(rstd::move(setup),
                        R"({"name":"movementpath","travelmode":2,"laps":3,"endbehavior":2})"_str,
                        90);
    EXPECT_NEAR(ride.positions[usize(0)].x(), 50.0f, 1.5f);
}

TEST(MovementPath, StopHoldsTheParticleAtTheEnd) {
    auto ride = RideFor(Setup {},
                        R"({"name":"movementpath","travelmode":1,"speedmin":100,"speedmax":100,"endbehavior":1})"_str,
                        120);
    ASSERT_EQ(ride.positions.len(), usize(1));
    EXPECT_NEAR(ride.positions[usize(0)].x(), 100.0f, 1e-3f);
    EXPECT_NEAR(ride.velocities[usize(0)].norm(), 0.0f, 1e-3f);
}

TEST(MovementPath, LoopStartsOverAndMirrorTurnsBack) {
    // 100 % a second: after 1.25 s a loop is a quarter along, a mirror a quarter back from the end
    auto loop = RideFor(Setup {},
                        R"({"name":"movementpath","travelmode":1,"speedmin":100,"speedmax":100,"endbehavior":2})"_str,
                        75);
    EXPECT_NEAR(loop.positions[usize(0)].x(), 25.0f, 1.5f);
    auto mirror = RideFor(Setup {},
                          R"({"name":"movementpath","travelmode":1,"speedmin":100,"speedmax":100,"endbehavior":3})"_str,
                          75);
    EXPECT_NEAR(mirror.positions[usize(0)].x(), 75.0f, 1.5f);
    // and a second 0.5 s on it is still going back
    auto later = RideFor(Setup {},
                         R"({"name":"movementpath","travelmode":1,"speedmin":100,"speedmax":100,"endbehavior":3})"_str,
                         90);
    EXPECT_NEAR(later.positions[usize(0)].x(), 50.0f, 1.5f);
    EXPECT_LT(later.velocities[usize(0)].x(), 0.0f);
}

TEST(MovementPath, DieRemovesTheParticleAtTheEnd) {
    auto early = RideFor(Setup {},
                         R"({"name":"movementpath","travelmode":1,"speedmin":100,"speedmax":100,"endbehavior":4})"_str,
                         30);
    EXPECT_EQ(early.positions.len(), usize(1));
    auto late = RideFor(Setup {},
                        R"({"name":"movementpath","travelmode":1,"speedmin":100,"speedmax":100,"endbehavior":4})"_str,
                        90);
    EXPECT_EQ(late.positions.len(), usize());
}

TEST(MovementPath, ReleaseSendsTheParticleOnWithItsPathVelocityAndTheGravity) {
    // at 130 units a second the particle reaches the end of 100 during the 47th frame, where its step is cut
    // short at the end: it leaves with what that step covered, a part of its speed, and falls from there
    auto ride = RideFor(Setup {},
                        R"({"name":"movementpath","travelmode":0,"speedmin":130,"speedmax":130,"endbehavior":5,"gravity":"0 -60 0"})"_str,
                        90);
    ASSERT_EQ(ride.positions.len(), usize(1));
    EXPECT_GT(ride.positions[usize(0)].x(), 100.0f + 3.0f);
    EXPECT_LT(ride.positions[usize(0)].x(), 100.0f + 130.0f * 43.0f / 60.0f);
    EXPECT_LT(ride.positions[usize(0)].y(), -3.0f);
    EXPECT_GT(ride.velocities[usize(0)].x(), 1.0f);
    EXPECT_LT(ride.velocities[usize(0)].x(), 130.0f);
    // it does not come back to the path
    auto later = RideFor(Setup {},
                         R"({"name":"movementpath","travelmode":0,"speedmin":130,"speedmax":130,"endbehavior":5,"gravity":"0 -60 0"})"_str,
                         150);
    EXPECT_GT(later.positions[usize(0)].x(), ride.positions[usize(0)].x());
    EXPECT_LT(later.positions[usize(0)].y(), ride.positions[usize(0)].y());
}

TEST(MovementPath, AutomaticLoopsAWholeClosedPathAndStopsOtherwise) {
    // 100 % a second on the square: after 1.5 s half way round
    auto closed = RideFor(Setup { .source = Square() },
                          R"({"name":"movementpath","travelmode":1,"speedmin":100,"speedmax":100})"_str,
                          90);
    EXPECT_NEAR(closed.positions[usize(0)].x(), 100.0f, 1.5f);
    EXPECT_NEAR(closed.positions[usize(0)].y(), 100.0f, 1.5f);
    // a part of the closed path, or an open path, stops at its end
    auto open = RideFor(Setup {},
                        R"({"name":"movementpath","travelmode":1,"speedmin":100,"speedmax":100})"_str,
                        90);
    EXPECT_NEAR(open.positions[usize(0)].x(), 100.0f, 1e-3f);
    auto part = RideFor(Setup { .source = Square() },
                        R"({"name":"movementpath","travelmode":1,"speedmin":100,"speedmax":100,"end":0.5})"_str,
                        90);
    EXPECT_NEAR(part.positions[usize(0)].x(), 100.0f, 1.5f);
    EXPECT_NEAR(part.positions[usize(0)].y(), 100.0f, 1.5f);
}

TEST(MovementPath, ARangeKeepsTheParticleBetweenStartAndEnd) {
    // from 0.25 to 0.75 of the path, looping, 100 % a second: after 1 s it is where it began
    Setup setup;
    setup.born = 0.25f;
    auto ride  = RideFor(rstd::move(setup),
                        R"({"name":"movementpath","travelmode":1,"speedmin":100,"speedmax":100,"start":0.25,"end":0.75,"endbehavior":2})"_str,
                        60);
    EXPECT_GE(ride.positions[usize(0)].x(), 25.0f - 1.5f);
    EXPECT_LE(ride.positions[usize(0)].x(), 75.0f + 1.5f);
    // and when start is after end, it runs backwards
    Setup back;
    back.born = 1.0f;
    auto reverse = RideFor(rstd::move(back),
                           R"({"name":"movementpath","travelmode":1,"speedmin":50,"speedmax":50,"start":1,"end":0,"endbehavior":1})"_str,
                           60);
    EXPECT_NEAR(reverse.positions[usize(0)].x(), 50.0f, 1.0f);
}

TEST(MovementPath, ExactSnapsOntoThePathAndAdditiveKeepsTheOffset) {
    // born 10 above the path, at 30 along it
    Setup exact;
    exact.box    = true;
    exact.origin = Vec3(30, 10, 0);
    auto snapped = RideFor(rstd::move(exact),
                           R"({"name":"movementpath","travelmode":1,"speedmin":0,"speedmax":0,"endbehavior":1})"_str,
                           10);
    EXPECT_NEAR(snapped.positions[usize(0)].x(), 30.0f, 1e-3f);
    EXPECT_NEAR(snapped.positions[usize(0)].y(), 0.0f, 1e-3f);

    Setup additive;
    additive.box    = true;
    additive.origin = Vec3(30, 10, 0);
    auto kept       = RideFor(rstd::move(additive),
                        R"({"name":"movementpath","mode":1,"travelmode":1,"speedmin":50,"speedmax":50,"endbehavior":1})"_str,
                        60);
    // it moved half the path along, 10 above it
    EXPECT_NEAR(kept.positions[usize(0)].x(), 30.0f + 50.0f, 1.5f);
    EXPECT_NEAR(kept.positions[usize(0)].y(), 10.0f, 1e-3f);
}

TEST(MovementPath, AParticleNotBornOnThePathStartsAtTheNearestPoint) {
    Setup setup;
    setup.box    = true;
    setup.origin = Vec3(30, 10, 0);
    // at 10 units a second, a second on, 10 along from 30
    auto ride = RideFor(rstd::move(setup),
                        R"({"name":"movementpath","travelmode":0,"speedmin":10,"speedmax":10,"endbehavior":1})"_str,
                        60);
    EXPECT_NEAR(ride.positions[usize(0)].x(), 40.0f, 0.5f);
    EXPECT_NEAR(ride.positions[usize(0)].y(), 0.0f, 1e-3f);
}

TEST(MovementPath, WithoutAPathTheParticlesStayWhereTheyAreBorn) {
    owe::Scene             scene;
    owe::ParticleSubSystem subsystem(scene,
                                     Arc<owe::SceneMesh>::make(),
                                     u32(8),
                                     f64(1.0),
                                     u32(1),
                                     f64(1.0),
                                     owe::ParticleSubSystem::SpawnType::STATIC,
                                     owe::ParticleAnimationSpec {});
    auto override  = Arc<owe::wpscene::ParticleInstanceoverride>::make();
    auto modifiers = owe::ParticleInstanceModifiers(
        override.clone(), owe::wpscene::Particle::EFlags { 0 }, true);
    subsystem.AddInitializer(owe::ParticleParser::GenInitializer(
        owe::ParseJson(R"({"name":"lifetimerandom","min":100,"max":100})"_str).unwrap(), u32(8)));
    owe::ParticleBoxEmitterArgs box {};
    box.instantaneous = u32(1);
    box.origin        = { 5.0f, 6.0f, 0.0f };
    subsystem.AddEmitter(Box<dyn<particle::ParticleEmitterProgram>>::make(
        owe::BoxEmitterProgram(subsystem.SpawnPipeline(), rstd::move(box), usize())));
    subsystem.AddOperator(owe::ParticleParser::GenOperator(
        owe::ParseJson(R"({"name":"movementpath","travelmode":1,"speedmin":50,"speedmax":50})"_str).unwrap(),
        modifiers.Clone(),
        subsystem,
        usize()));
    subsystem.Finalize();
    for (int frame = 0; frame < 30; ++frame) subsystem.Tick(f64(1.0 / 60.0), false);
    auto positions = subsystem.System().Instance(usize()).Binding().Read().Positions();
    ASSERT_EQ(positions.len(), usize(1));
    EXPECT_NEAR(positions[usize()].x(), 5.0f, 1e-3f);
    EXPECT_NEAR(positions[usize()].y(), 6.0f, 1e-3f);
}

// Wallpaper Engine keeps only the first of the movement and movementpath operators of a particle
// system (its editor warns "Only the first Movement or Move along path operator is used").
TEST(MovementPath, OnlyTheFirstMovementOrMovementPathOperatorIsKept) {
    auto json = owe::ParseJson(R"JSON([
        {"name":"alphafade"},
        {"name":"movement"},
        {"name":"movementpath"},
        {"name":"movement"},
        {"name":"turbulence"}])JSON"_str)
                    .unwrap();
    Vec<owe::Json> operators;
    for (const auto& element : **json.as_array()) operators.push(element.clone());
    auto kept = owe::ParticleParser::FirstMovementOnly(operators.as_slice());
    ASSERT_EQ(kept.len(), usize(3));
    EXPECT_EQ(kept[usize(0)], usize(0));
    EXPECT_EQ(kept[usize(1)], usize(1));
    EXPECT_EQ(kept[usize(2)], usize(4));
    // the path operator first: the plain one after it goes
    auto reversed = owe::ParseJson(R"JSON([{"name":"movementpath"},{"name":"movement"}])JSON"_str).unwrap();
    Vec<owe::Json> two;
    for (const auto& element : **reversed.as_array()) two.push(element.clone());
    auto only = owe::ParticleParser::FirstMovementOnly(two.as_slice());
    ASSERT_EQ(only.len(), usize(1));
    EXPECT_EQ(only[usize(0)], usize(0));
}
