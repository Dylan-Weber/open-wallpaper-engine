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

// The forcepath operator ("Force along path", PATHS_2_9.md section 4): a force on particles that
// pushes them along the nearest part of a path, pulls them towards it and slows them there.

namespace
{

namespace particle = owe::particle;
namespace path     = owe::path;
using Vec3         = Eigen::Vector3f;

auto Corner(Vec3 position) -> path::PathPoint {
    return path::PathPoint { .position = position, .mode = path::HandleMode::Corner };
}

// 100 long, along x
auto Line() -> Arc<owe::ParticlePathSource> {
    Vec<path::PathPoint> points;
    points.push(Corner(Vec3(0, 0, 0)));
    points.push(Corner(Vec3(100, 0, 0)));
    return Arc<owe::ParticlePathSource>::make(owe::ParticlePathSource {
        .curve = Arc<path::PathCurve>::make(path::PathCurve::Build(path::PathDefinition {
            .closed = false, .quality = 1, .points = rstd::move(points) })),
        .node  = None(),
    });
}

struct Pushed {
    Vec3 position;
    Vec3 velocity;
    bool alive { false };
};

// One particle born at `at` with velocity `speed`, `frames` frames of a sixtieth of a second under
// a forcepath operator (and nothing that moves it, so only the velocity shows the force).
auto Push(ref<str> operator_json, Vec3 at, Vec3 speed = Vec3::Zero(), int frames = 1,
          Option<Arc<owe::ParticlePathSource>> source = Some(Line())) -> Pushed {
    owe::Scene             scene;
    owe::ParticleSubSystem subsystem(scene,
                                     Arc<owe::SceneMesh>::make(),
                                     u32(8),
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
    auto override  = Arc<owe::wpscene::ParticleInstanceoverride>::make();
    auto modifiers = owe::ParticleInstanceModifiers(
        override.clone(), owe::wpscene::Particle::EFlags { 0 }, true);
    subsystem.SetInstanceModifiers(modifiers.Clone());
    subsystem.SetPathSource(rstd::move(source));
    subsystem.AddInitializer(owe::ParticleParser::GenInitializer(
        owe::ParseJson(R"({"name":"lifetimerandom","min":100,"max":100})"_str).unwrap(), u32(8)));
    auto velocity = rstd::format(R"({{"name":"velocityrandom","min":"{} {} {}","max":"{} {} {}"}})",
                                 f32(speed.x()), f32(speed.y()), f32(speed.z()), f32(speed.x()), f32(speed.y()), f32(speed.z()));
    subsystem.AddInitializer(
        owe::ParticleParser::GenInitializer(owe::ParseJson(velocity.as_str()).unwrap(), u32(8)));
    owe::ParticleBoxEmitterArgs box {};
    box.instantaneous = u32(1);
    box.origin        = { at.x(), at.y(), at.z() };
    subsystem.AddEmitter(Box<dyn<particle::ParticleEmitterProgram>>::make(
        owe::BoxEmitterProgram(subsystem.SpawnPipeline(), rstd::move(box), usize())));
    subsystem.AddOperator(owe::ParticleParser::GenOperator(
        owe::ParseJson(operator_json).unwrap(), modifiers.Clone(), subsystem, usize()));
    subsystem.Finalize();
    for (int frame = 0; frame < frames; ++frame) subsystem.Tick(f64(1.0 / 60.0), false);

    Pushed pushed;
    auto&  storage = subsystem.System().Instance(usize()).Storage();
    const auto states = subsystem.System().Instance(usize()).Binding().Read().States();
    for (usize index {}; index < states.len(); ++index) {
        if (! states[index].active) continue;
        particle::ParticleSlotReader value(storage, particle::ParticleSlot { .index = index });
        pushed.position = Vec3(value.Read(subsystem.Attributes().position));
        pushed.velocity = Vec3(value.Read(subsystem.Attributes().velocity));
        pushed.alive    = true;
    }
    return pushed;
}

constexpr float kStep = 1.0f / 60.0f;

} // namespace

TEST(ForcePath, StrengthPushesAlongThePath) {
    auto pushed = Push(R"({"name":"forcepath","strength":120,"attraction":0})"_str, Vec3(50, 0, 0));
    ASSERT_TRUE(pushed.alive);
    EXPECT_NEAR(pushed.velocity.x(), 120.0f * kStep, 1e-3f);
    EXPECT_NEAR(pushed.velocity.y(), 0.0f, 1e-4f);
    // only the velocity changes: the position is the movement operator's
    EXPECT_NEAR(pushed.position.x(), 50.0f, 1e-4f);
}

TEST(ForcePath, AttractionPullsTowardsTheNearestPointInProportionToTheDistance) {
    auto pushed = Push(R"({"name":"forcepath","strength":0,"attraction":6})"_str, Vec3(50, 20, 0));
    EXPECT_NEAR(pushed.velocity.y(), 6.0f * -20.0f * kStep, 1e-3f);
    EXPECT_NEAR(pushed.velocity.x(), 0.0f, 1e-4f);
    // twice as far, twice the pull
    auto far = Push(R"({"name":"forcepath","strength":0,"attraction":6})"_str, Vec3(50, 40, 0));
    EXPECT_NEAR(far.velocity.y(), 2.0f * pushed.velocity.y(), 1e-3f);
}

TEST(ForcePath, DampingSlowsTheParticleOnItsWay) {
    auto pushed = Push(R"({"name":"forcepath","strength":0,"attraction":0,"damping":3})"_str,
                       Vec3(50, 0, 0),
                       Vec3(60, 0, 0));
    EXPECT_NEAR(pushed.velocity.x(), 60.0f * (1.0f - 3.0f * kStep), 1e-3f);
    // a negative damping is none
    auto none = Push(R"({"name":"forcepath","strength":0,"attraction":0,"damping":-5})"_str,
                     Vec3(50, 0, 0),
                     Vec3(60, 0, 0));
    EXPECT_NEAR(none.velocity.x(), 60.0f, 1e-4f);
}

TEST(ForcePath, TheDefaultsPushAndPullWithTenAndDoNotDamp) {
    auto pushed = Push(R"({"name":"forcepath"})"_str, Vec3(50, 20, 0), Vec3(60, 0, 0));
    EXPECT_NEAR(pushed.velocity.x(), 60.0f + 10.0f * kStep, 1e-3f);
    EXPECT_NEAR(pushed.velocity.y(), 10.0f * -20.0f * kStep, 1e-3f);
}

TEST(ForcePath, TheRadiusLimitsTheReachAndFadesTheForce) {
    const auto json = R"({"name":"forcepath","strength":0,"attraction":10,"radius":20})"_str;
    // beyond the radius: nothing
    auto outside = Push(json, Vec3(50, 25, 0));
    EXPECT_NEAR(outside.velocity.norm(), 0.0f, 1e-6f);
    // 5 away in a radius of 20: three quarters of the pull
    auto inside = Push(json, Vec3(50, 5, 0));
    EXPECT_NEAR(inside.velocity.y(), 0.75f * 10.0f * -5.0f * kStep, 1e-3f);
    // a radius of 0 reaches everywhere
    auto everywhere = Push(R"({"name":"forcepath","strength":0,"attraction":10,"radius":0})"_str,
                           Vec3(50, 400, 0));
    EXPECT_NEAR(everywhere.velocity.y(), 10.0f * -400.0f * kStep, 1e-2f);
}

TEST(ForcePath, StartAfterEndPushesTheOtherWay) {
    auto backward = Push(R"({"name":"forcepath","strength":90,"attraction":0,"start":1,"end":0})"_str,
                         Vec3(50, 0, 0));
    EXPECT_NEAR(backward.velocity.x(), -90.0f * kStep, 1e-3f);
}

TEST(ForcePath, OnlyTheStretchBetweenStartAndEndCounts) {
    // the nearest point of the second half to (10, 0) is its start, 40 away
    auto pushed = Push(R"({"name":"forcepath","strength":0,"attraction":3,"start":0.5,"end":1})"_str,
                       Vec3(10, 0, 0));
    EXPECT_NEAR(pushed.velocity.x(), 3.0f * 40.0f * kStep, 1e-3f);
}

TEST(ForcePath, ForcesAccumulateFrameByFrame) {
    auto pushed = Push(R"({"name":"forcepath","strength":60,"attraction":0})"_str,
                       Vec3(50, 0, 0),
                       Vec3::Zero(),
                       30);
    EXPECT_NEAR(pushed.velocity.x(), 30.0f, 1e-2f);
}

TEST(ForcePath, WithoutAPathNothingHappens) {
    auto pushed = Push(R"({"name":"forcepath","strength":50,"attraction":50})"_str,
                       Vec3(50, 20, 0),
                       Vec3(7, 0, 0),
                       1,
                       None());
    ASSERT_TRUE(pushed.alive);
    EXPECT_NEAR(pushed.velocity.x(), 7.0f, 1e-5f);
    EXPECT_NEAR(pushed.velocity.y(), 0.0f, 1e-5f);
}

TEST(ForcePath, StartAndEndAreHeldToZeroAndOne) {
    // 0..1 is the whole path whatever is written: 40 from (10, 0) to (50, 0) is the nearest point of -1..4
    auto wide = Push(R"({"name":"forcepath","strength":0,"attraction":3,"start":-1,"end":4})"_str, Vec3(10, 20, 0));
    EXPECT_NEAR(wide.velocity.x(), 0.0f, 1e-4f);
    EXPECT_NEAR(wide.velocity.y(), 3.0f * -20.0f * kStep, 1e-3f);
}
