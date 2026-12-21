#include <rstd/test/gtest.hpp>
#include <algorithm>
#include <cmath>

import rstd;
import rstd.cppstd;
import eigen;
import wescene.fs;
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

// The layerpath emitter (PATHS_2_9.md section 2): particles born along a path object, in a random
// or a sequential order, from `start` to `end` of the way along it.

namespace
{

namespace particle = owe::particle;
namespace path     = owe::path;
using Vec3         = Eigen::Vector3f;

auto Corner(Vec3 position) -> path::PathPoint {
    return path::PathPoint { .position = position, .mode = path::HandleMode::Corner };
}

// A path with its object at `origin` in the scene (no node: the path is where it is drawn).
auto MakePath(Vec<path::PathPoint> points, bool closed = false,
              Option<Arc<owe::SceneNode>> node = None()) -> Arc<owe::ParticlePathSource> {
    return Arc<owe::ParticlePathSource>::make(owe::ParticlePathSource {
        .curve = Arc<path::PathCurve>::make(path::PathCurve::Build(path::PathDefinition {
            .closed = closed, .quality = 1, .points = rstd::move(points) })),
        .node  = rstd::move(node),
    });
}

auto Line(float length = 100.0f) -> Arc<owe::ParticlePathSource> {
    Vec<path::PathPoint> points;
    points.push(Corner(Vec3(0, 0, 0)));
    points.push(Corner(Vec3(length, 0, 0)));
    return MakePath(rstd::move(points));
}

auto Square() -> Arc<owe::ParticlePathSource> {
    Vec<path::PathPoint> points;
    points.push(Corner(Vec3(0, 0, 0)));
    points.push(Corner(Vec3(100, 0, 0)));
    points.push(Corner(Vec3(100, 100, 0)));
    points.push(Corner(Vec3(0, 100, 0)));
    return MakePath(rstd::move(points), true);
}

auto NodeAt(Vec3 origin) -> Arc<owe::SceneNode> {
    return Arc<owe::SceneNode>::make(origin, Vec3 { 1, 1, 1 }, Vec3 { Vec3::Zero() });
}

auto LayerPathEmitter(u32 count) -> owe::wpscene::Emitter {
    owe::wpscene::Emitter emitter;
    emitter.name          = String::make("layerpath"_str);
    emitter.instantaneous = count;
    return emitter;
}

struct Born {
    Vec<Vec3> positions;
    Vec<Vec3> velocities;
};

// Emits `emitter`'s instantaneous count along `source` and reads where the particles start.
auto Emit(Option<Arc<owe::ParticlePathSource>> source, owe::wpscene::Emitter emitter,
          Option<Arc<owe::SceneNode>> owner = None(), bool world_space = false) -> Born {
    owe::Scene             scene;
    owe::ParticleSubSystem subsystem(scene,
                                     Arc<owe::SceneMesh>::make(),
                                     u32(512),
                                     f64(1.0),
                                     u32(1),
                                     f64(1.0),
                                     owe::ParticleSubSystem::SpawnType::STATIC,
                                     owe::ParticleAnimationSpec {},
                                     {},
                                     u32(),
                                     f64(),
                                     f64(),
                                     world_space);
    if (owner.is_some()) subsystem.SetOwnerNode((*owner).as_ptr());
    subsystem.SetPathSource(rstd::move(source));
    subsystem.AddInitializer(owe::ParticleParser::GenInitializer(
        owe::ParseJson(R"({"name":"lifetimerandom","min":10,"max":10})"_str).unwrap(), u32(512)));
    subsystem.AddEmitter(owe::ParticleParser::GenEmitter(emitter, subsystem, usize()));
    subsystem.Finalize();
    subsystem.Tick(f64(1.0 / 60.0), false);
    Born born;
    auto& storage = subsystem.System().Instance(usize()).Storage();
    for (usize index {}; index < subsystem.System().Instance(usize()).Binding().Read().States().len();
         ++index) {
        if (! subsystem.System().Instance(usize()).Binding().Read().States()[index].active) continue;
        particle::ParticleSlotReader value(storage, particle::ParticleSlot { .index = index });
        born.positions.push(Vec3(value.Read(subsystem.Attributes().position)));
        born.velocities.push(Vec3(value.Read(subsystem.Attributes().velocity)));
    }
    return born;
}

} // namespace

TEST(LayerPathEmitter, SequentialParticlesSpreadFromEndToEndOfAnOpenPath) {
    auto emitter            = LayerPathEmitter(u32(5));
    emitter.path_sequential = true;
    emitter.path_sequence_count = 5.0f;
    auto born               = Emit(Some(Line()), rstd::move(emitter));
    ASSERT_EQ(born.positions.len(), usize(5));
    for (usize index {}; index < usize(5); ++index) {
        EXPECT_NEAR(born.positions[index].x(), 25.0f * static_cast<float>(index.to_primitive()), 1e-3f);
        EXPECT_NEAR(born.positions[index].y(), 0.0f, 1e-3f);
    }
}

TEST(LayerPathEmitter, TheSequenceRepeatsAfterItsCount) {
    auto emitter                = LayerPathEmitter(u32(7));
    emitter.path_sequential     = true;
    emitter.path_sequence_count = 5.0f;
    auto born                   = Emit(Some(Line()), rstd::move(emitter));
    ASSERT_EQ(born.positions.len(), usize(7));
    EXPECT_NEAR(born.positions[usize(4)].x(), 100.0f, 1e-3f);
    EXPECT_NEAR(born.positions[usize(5)].x(), 0.0f, 1e-3f);
    EXPECT_NEAR(born.positions[usize(6)].x(), 25.0f, 1e-3f);
}

TEST(LayerPathEmitter, AMirroredSequenceGoesThereAndBack) {
    auto emitter                = LayerPathEmitter(u32(6));
    emitter.path_sequential     = true;
    emitter.path_mirror         = true;
    emitter.path_sequence_count = 3.0f;
    auto born                   = Emit(Some(Line()), rstd::move(emitter));
    ASSERT_EQ(born.positions.len(), usize(6));
    const float expected[6] = { 0.0f, 50.0f, 100.0f, 50.0f, 0.0f, 50.0f };
    for (usize index {}; index < usize(6); ++index)
        EXPECT_NEAR(born.positions[index].x(), expected[index.to_primitive()], 1e-3f) << index.to_primitive();
}

TEST(LayerPathEmitter, AClosedLoopDoesNotRepeatItsStartAtTheEnd) {
    auto emitter                = LayerPathEmitter(u32(4));
    emitter.path_sequential     = true;
    emitter.path_sequence_count = 4.0f;
    auto born                   = Emit(Some(Square()), rstd::move(emitter));
    ASSERT_EQ(born.positions.len(), usize(4));
    EXPECT_TRUE(born.positions[usize(0)].isApprox(Vec3(0, 0, 0), 1e-3f));
    EXPECT_TRUE(born.positions[usize(1)].isApprox(Vec3(100, 0, 0), 1e-3f));
    EXPECT_TRUE(born.positions[usize(2)].isApprox(Vec3(100, 100, 0), 1e-3f));
    EXPECT_TRUE(born.positions[usize(3)].isApprox(Vec3(0, 100, 0), 1e-3f));
}

TEST(LayerPathEmitter, AMirroredLoopEndsOnTheStartLikeAnOpenPath) {
    auto emitter                = LayerPathEmitter(u32(3));
    emitter.path_sequential     = true;
    emitter.path_mirror         = true;
    emitter.path_sequence_count = 3.0f;
    auto born                   = Emit(Some(Square()), rstd::move(emitter));
    ASSERT_EQ(born.positions.len(), usize(3));
    // not wrapped: the last spawn is the end of the loop, which is its start
    EXPECT_TRUE(born.positions[usize(0)].isApprox(Vec3(0, 0, 0), 1e-3f));
    EXPECT_TRUE(born.positions[usize(1)].isApprox(Vec3(100, 100, 0), 1e-3f));
    EXPECT_TRUE(born.positions[usize(2)].isApprox(Vec3(0, 0, 0), 1e-3f));
}

TEST(LayerPathEmitter, StartAndEndChooseTheStretchAndItsDirection) {
    auto forward                = LayerPathEmitter(u32(3));
    forward.path_sequential     = true;
    forward.path_sequence_count = 3.0f;
    forward.path_start          = 0.5f;
    forward.path_end            = 1.0f;
    auto born                   = Emit(Some(Line()), rstd::move(forward));
    EXPECT_NEAR(born.positions[usize(0)].x(), 50.0f, 1e-3f);
    EXPECT_NEAR(born.positions[usize(1)].x(), 75.0f, 1e-3f);
    EXPECT_NEAR(born.positions[usize(2)].x(), 100.0f, 1e-3f);

    auto backward                = LayerPathEmitter(u32(3));
    backward.path_sequential     = true;
    backward.path_sequence_count = 3.0f;
    backward.path_start          = 1.0f;
    backward.path_end            = 0.0f;
    auto reversed                = Emit(Some(Line()), rstd::move(backward));
    EXPECT_NEAR(reversed.positions[usize(0)].x(), 100.0f, 1e-3f);
    EXPECT_NEAR(reversed.positions[usize(1)].x(), 50.0f, 1e-3f);
    EXPECT_NEAR(reversed.positions[usize(2)].x(), 0.0f, 1e-3f);
}

TEST(LayerPathEmitter, WithoutALaterEndAllSpawnAtTheStart) {
    // the example movementpath scene: end 0, start 0: every particle begins at progress 0
    auto emitter   = LayerPathEmitter(u32(20));
    emitter.path_end = 0.0f;
    auto born      = Emit(Some(Line()), rstd::move(emitter));
    ASSERT_EQ(born.positions.len(), usize(20));
    for (const auto& position : born.positions) EXPECT_NEAR(position.x(), 0.0f, 1e-3f);
}

TEST(LayerPathEmitter, RandomParticlesLandAnywhereAlongThePath) {
    auto emitter = LayerPathEmitter(u32(300));
    auto born    = Emit(Some(Line()), rstd::move(emitter));
    ASSERT_EQ(born.positions.len(), usize(300));
    float min = 1e9f, max = -1e9f, sum = 0.0f;
    for (const auto& position : born.positions) {
        min = std::min(min, position.x());
        max = std::max(max, position.x());
        sum += position.x();
        EXPECT_NEAR(position.y(), 0.0f, 1e-3f);
    }
    EXPECT_GE(min, -1e-3f);
    EXPECT_LE(max, 100.0f + 1e-3f);
    EXPECT_LT(min, 10.0f);
    EXPECT_GT(max, 90.0f);
    EXPECT_NEAR(sum / 300.0f, 50.0f, 10.0f);
}

TEST(LayerPathEmitter, TheExponentBiasesRandomParticlesTowardsTheStart) {
    auto emitter          = LayerPathEmitter(u32(300));
    emitter.path_exponent = 8.0f;
    auto born             = Emit(Some(Line()), rstd::move(emitter));
    float sum = 0.0f;
    for (const auto& position : born.positions) sum += position.x();
    // pow(u, 8) averages 1/9
    EXPECT_NEAR(sum / static_cast<float>(born.positions.len().to_primitive()), 100.0f / 9.0f, 6.0f);
}

TEST(LayerPathEmitter, ParticlesStartAtRestUnlessTheEmitterGivesThemSpeed) {
    auto still = LayerPathEmitter(u32(3));
    auto born  = Emit(Some(Line()), rstd::move(still));
    for (const auto& velocity : born.velocities) EXPECT_NEAR(velocity.norm(), 0.0f, 1e-6f);

    auto moving      = LayerPathEmitter(u32(3));
    moving.speedmin  = 40.0f;
    moving.speedmax  = 40.0f;
    auto along       = Emit(Some(Line()), rstd::move(moving));
    for (const auto& velocity : along.velocities) EXPECT_TRUE(velocity.isApprox(Vec3(40, 0, 0), 1e-4f));
}

TEST(LayerPathEmitter, TheDirectionIsRelativeToTheTangentAndTheSideOfThePath) {
    auto make = [](Vec3 direction) {
        auto emitter           = LayerPathEmitter(u32(1));
        emitter.speedmin       = 50.0f;
        emitter.speedmax       = 50.0f;
        emitter.path_direction = { direction.x(), direction.y(), direction.z() };
        return Emit(Some(Line()), rstd::move(emitter)).velocities[usize(0)];
    };
    // along: the tangent; side: tangent x z; depth: tangent x side
    EXPECT_TRUE(make(Vec3(1, 0, 0)).isApprox(Vec3(50, 0, 0), 1e-4f));
    EXPECT_TRUE(make(Vec3(0, 1, 0)).isApprox(Vec3(0, -50, 0), 1e-4f));
    EXPECT_TRUE(make(Vec3(0, 0, 1)).isApprox(Vec3(0, 0, -50), 1e-4f));
    // the direction is normalised, and a zero one is the tangent
    EXPECT_TRUE(make(Vec3(4, 0, 0)).isApprox(Vec3(50, 0, 0), 1e-4f));
    EXPECT_TRUE(make(Vec3(0, 0, 0)).isApprox(Vec3(50, 0, 0), 1e-4f));
}

TEST(LayerPathEmitter, TheSpeedIsDrawnBetweenTheMinimumAndTheMaximum) {
    auto emitter     = LayerPathEmitter(u32(200));
    emitter.speedmin = 10.0f;
    emitter.speedmax = 30.0f;
    auto born        = Emit(Some(Line()), rstd::move(emitter));
    float min = 1e9f, max = 0.0f;
    for (const auto& velocity : born.velocities) {
        min = std::min(min, velocity.x());
        max = std::max(max, velocity.x());
    }
    EXPECT_GE(min, 10.0f - 1e-3f);
    EXPECT_LE(max, 30.0f + 1e-3f);
    EXPECT_GT(max - min, 10.0f);
}

TEST(LayerPathEmitter, ThePathObjectsPlaceMovesTheParticles) {
    auto points = Vec<path::PathPoint> {};
    points.push(Corner(Vec3(0, 0, 0)));
    points.push(Corner(Vec3(100, 0, 0)));
    auto source = MakePath(rstd::move(points), false, Some(NodeAt(Vec3(10, 20, 0))));
    auto make   = [&]() {
        auto emitter                = LayerPathEmitter(u32(2));
        emitter.path_sequential     = true;
        emitter.path_sequence_count = 2.0f;
        return emitter;
    };
    // the particles' space is the world when there is no owner
    auto world = Emit(Some(source.clone()), make(), None(), true);
    EXPECT_TRUE(world.positions[usize(0)].isApprox(Vec3(10, 20, 0), 1e-3f));
    EXPECT_TRUE(world.positions[usize(1)].isApprox(Vec3(110, 20, 0), 1e-3f));
    // in the particle object's own space the object's place is taken away
    auto local = Emit(Some(source.clone()), make(), Some(NodeAt(Vec3(30, 0, 0))), false);
    EXPECT_TRUE(local.positions[usize(0)].isApprox(Vec3(-20, 20, 0), 1e-3f));
    EXPECT_TRUE(local.positions[usize(1)].isApprox(Vec3(80, 20, 0), 1e-3f));
    // a system that simulates in world space ignores its owner
    auto simulated = Emit(Some(source.clone()), make(), Some(NodeAt(Vec3(30, 0, 0))), true);
    EXPECT_TRUE(simulated.positions[usize(0)].isApprox(Vec3(10, 20, 0), 1e-3f));
}

TEST(LayerPathEmitter, ThePathObjectsTurnTurnsTheTangentAndTheVelocity) {
    auto points = Vec<path::PathPoint> {};
    points.push(Corner(Vec3(0, 0, 0)));
    points.push(Corner(Vec3(100, 0, 0)));
    // a quarter turn about z: the path now runs up
    auto turned = Arc<owe::SceneNode>::make(
        Vec3 { 0, 0, 0 }, Vec3 { 1, 1, 1 }, Vec3 { 0, 0, 1.5707964f });
    auto source  = MakePath(rstd::move(points), false, Some(turned.clone()));
    auto emitter = LayerPathEmitter(u32(1));
    emitter.path_end = 0.0f;
    emitter.speedmin = 10.0f;
    emitter.speedmax = 10.0f;
    auto born = Emit(Some(rstd::move(source)), rstd::move(emitter), None(), true);
    EXPECT_NEAR(born.velocities[usize(0)].x(), 0.0f, 1e-3f);
    EXPECT_NEAR(std::fabs(born.velocities[usize(0)].y()), 10.0f, 1e-3f);
}

TEST(LayerPathEmitter, NothingIsBornWithoutAUsablePath) {
    auto none = Emit(None(), LayerPathEmitter(u32(5)));
    EXPECT_EQ(none.positions.len(), usize());
    Vec<path::PathPoint> flat;
    flat.push(Corner(Vec3(3, 3, 0)));
    flat.push(Corner(Vec3(3, 3, 0)));
    auto empty = Emit(Some(MakePath(rstd::move(flat))), LayerPathEmitter(u32(5)));
    EXPECT_EQ(empty.positions.len(), usize());
}

TEST(LayerPathEmitter, SequenceCountRoundsUpAndNeverDropsBelowOne) {
    auto fractional                = LayerPathEmitter(u32(3));
    fractional.path_sequential     = true;
    fractional.path_sequence_count = 2.2f; // 3 steps
    auto born                      = Emit(Some(Line()), rstd::move(fractional));
    EXPECT_NEAR(born.positions[usize(1)].x(), 50.0f, 1e-3f);
    EXPECT_NEAR(born.positions[usize(2)].x(), 100.0f, 1e-3f);
    auto single                = LayerPathEmitter(u32(2));
    single.path_sequential     = true;
    single.path_sequence_count = 0.0f;
    auto one                   = Emit(Some(Line()), rstd::move(single));
    EXPECT_NEAR(one.positions[usize(0)].x(), 0.0f, 1e-3f);
    EXPECT_NEAR(one.positions[usize(1)].x(), 0.0f, 1e-3f);
}

TEST(LayerPathEmitter, ReadsItsSettingsFromTheParticleFile) {
    auto json = owe::ParseJson(R"JSON({"name":"layerpath","start":2,"end":-1,"exponent":0,
        "sequencecount":0.5,"speedmin":3,"speedmax":9,"direction":"0 2 0","sequential":true,
        "limitbehavior":"mirror","rate":30})JSON"_str)
                    .unwrap();
    owe::wpscene::Emitter emitter;
    ASSERT_TRUE(emitter.FromJson(json));
    EXPECT_FLOAT_EQ(emitter.path_start, 1.0f);
    EXPECT_FLOAT_EQ(emitter.path_end, 0.0f);
    EXPECT_FLOAT_EQ(emitter.path_exponent, 0.0001f);
    EXPECT_FLOAT_EQ(emitter.path_sequence_count, 1.0f);
    EXPECT_FLOAT_EQ(emitter.speedmin, 3.0f);
    EXPECT_FLOAT_EQ(emitter.speedmax, 9.0f);
    EXPECT_FLOAT_EQ(emitter.path_direction[usize(0)], 0.0f);
    EXPECT_FLOAT_EQ(emitter.path_direction[usize(1)], 1.0f);
    EXPECT_TRUE(emitter.path_sequential);
    EXPECT_TRUE(emitter.path_mirror);

    owe::wpscene::Emitter defaults;
    ASSERT_TRUE(defaults.FromJson(owe::ParseJson(R"JSON({"name":"layerpath"})JSON"_str).unwrap()));
    EXPECT_FLOAT_EQ(defaults.path_start, 0.0f);
    EXPECT_FLOAT_EQ(defaults.path_end, 1.0f);
    EXPECT_FLOAT_EQ(defaults.path_exponent, 1.0f);
    EXPECT_FLOAT_EQ(defaults.path_sequence_count, 32.0f);
    EXPECT_FLOAT_EQ(defaults.path_direction[usize(0)], 1.0f);
    EXPECT_FALSE(defaults.path_sequential);
    EXPECT_FALSE(defaults.path_mirror);
}

// The particle object names its path in dependencies, {type: "path", id, index: 0}.
TEST(ParticleObjectPath, TheDependencyNamesThePathObject) {
    auto temporary = rstd::fs::TempDir::make("owe-path-dependency"_str).unwrap();
    auto root      = rstd::path::PathBuf::from(temporary.path().as_os_str().to_os_string());
    ASSERT_TRUE(rstd::fs::create_dir(root.join("particles"_str).as_path()).is_ok());
    ASSERT_TRUE(
        rstd::fs::write(
            root.join("particles/p.json"_str).as_path(),
            R"({"material":"materials/m.json","maxcount":16,"emitter":[{"name":"layerpath","rate":1}]})"_bytes)
            .is_ok());
    ASSERT_TRUE(rstd::fs::create_dir(root.join("materials"_str).as_path()).is_ok());
    ASSERT_TRUE(
        rstd::fs::write(
            root.join("materials/m.json"_str).as_path(),
            R"({"passes":[{"shader":"genericparticle","depthtest":"disabled","depthwrite":"disabled","blending":"additive","cullmode":"nocull","textures":["particle/halo"]}]})"_bytes)
            .is_ok());
    auto assets = owe::fs::make_physical_fs(
        owe::fs::Path(rstd::cppstd::as_str(WAYWALLEN_ASSETS_DIR).unwrap()));
    ASSERT_TRUE(assets.is_ok());
    auto local = owe::fs::make_physical_fs(temporary.path());
    ASSERT_TRUE(local.is_ok());
    auto vfs = Box<owe::fs::VFS>::make();
    ASSERT_TRUE(vfs->mount("/assets"_str, rstd::move(assets).unwrap()).is_ok());
    ASSERT_TRUE(vfs->mount("/assets"_str, rstd::move(local).unwrap()).is_ok());
    auto read = [&](ref<str> text) {
        owe::wpscene::ParticleObject object;
        auto json = owe::ParseJson(text).unwrap();
        EXPECT_TRUE(object.FromJson(json, *vfs));
        return rstd::move(object.path_layer);
    };
    auto named = read(
        R"({"particle":"particles/p.json","dependencies":[{"type":"emitterimage","id":3,"index":0},{"type":"path","id":26,"index":0}]})"_str);
    ASSERT_TRUE(named.is_some());
    EXPECT_EQ(*named, i32(26));
    // only index 0 counts
    EXPECT_TRUE(read(
                    R"({"particle":"particles/p.json","dependencies":[{"type":"path","id":26,"index":1}]})"_str)
                    .is_none());
    EXPECT_TRUE(read(R"({"particle":"particles/p.json"})"_str).is_none());
}
