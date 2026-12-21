#include <rstd/test/gtest.hpp>
#include <cstdint>
#include <cstring>
#include <filesystem>
#include <utility>

import eigen;
import rstd.cppstd;
import wescene.fs;
import wescene.pkg.parse;
import wescene.scene;

using namespace rstd::prelude;
using namespace rstd::literals;

namespace
{

// Bytes in the layout of the animation graph that ends a MDLA0007 block (ANIMATION_2_9.md).
struct Bytes {
    Vec<u8> data;

    void u8_(unsigned v) { data.push(u8(v & 255)); }
    void u16_(unsigned v) {
        u8_(v);
        u8_(v >> 8);
    }
    void u32_(std::uint32_t v) {
        for (unsigned shift = 0; shift < 32; shift += 8) u8_(v >> shift);
    }
    void u64_(std::uint64_t v) {
        u32_(static_cast<std::uint32_t>(v));
        u32_(static_cast<std::uint32_t>(v >> 32));
    }
    void f32_(float v) {
        std::uint32_t raw;
        std::memcpy(&raw, &v, sizeof raw);
        u32_(raw);
    }
    void str_(const char* text) {
        for (const char* c = text; *c != 0; ++c) u8_(static_cast<unsigned char>(*c));
        u8_(0);
    }
};

struct Params {
    const char* name;
    float       value, min, max;
};

void WriteGraph(Bytes& b) {
    // one state machine: targets Idle (entry state 0) and Walk (entry state 1)
    b.u32_(1);
    b.u64_(7);
    b.str_("Locomotion");
    b.u32_(0);  // default target
    b.u32_(2);  // targets
    b.u32_(2);  // states
    b.u16_(3);  // transitions
    b.u64_(100);
    b.str_("Idle");
    b.u32_(0);
    b.u64_(101);
    b.str_("Walk");
    b.u32_(1);
    // states: source, rate, reps min/max, flags, first transition, transition count, event start, enter, exit
    b.u64_(200);
    b.str_("idle");
    b.u32_(0);
    b.f32_(1.0f);
    b.u32_(0);
    b.u32_(2);
    b.u32_(0x1);
    b.u16_(0);
    b.u16_(1);
    b.u16_(0);
    b.u8_(1);
    b.u8_(0);
    b.u64_(201);
    b.str_("walk");
    b.u32_(0);
    b.f32_(2.0f);
    b.u32_(1);
    b.u32_(1);
    b.u32_(0x2 | 0x4);
    b.u16_(1);
    b.u16_(2);
    b.u16_(1);
    b.u8_(0);
    b.u8_(1);
    // transitions: trigger, destination, blend, weight, flags, time a, time b, name
    b.u64_(300);
    b.u32_(1);
    b.u32_(1);
    b.f32_(0.25f);
    b.f32_(1.0f);
    b.u32_(0x1000);
    b.f32_(0.0f);
    b.f32_(0.0f);
    b.str_("");
    b.u64_(301);
    b.u32_(0);
    b.u32_(0);
    b.f32_(0.5f);
    b.f32_(3.0f);
    b.u32_(0x1 | 0x400 | 0x40);
    b.f32_(1.5f);
    b.f32_(0.5f);
    b.str_("marker");
    b.u64_(302);
    b.u32_(0xFFFFFFFFu);
    b.u32_(0);
    b.f32_(0.1f);
    b.f32_(1.0f);
    b.u32_(0);
    b.f32_(0.0f);
    b.f32_(0.0f);
    b.str_("");
    // event names: idle's enter, walk's exit
    b.str_("entered idle");
    b.str_("left walk");

    // parameters: default, min, max
    b.u32_(2);
    b.u64_(10);
    b.str_("Speed");
    b.f32_(1.0f);
    b.f32_(0.0f);
    b.f32_(4.0f);
    b.u64_(11);
    b.str_("Lean");
    b.f32_(0.0f);
    b.f32_(-1.0f);
    b.f32_(1.0f);

    // blend animations: a 1D one over Speed and a 2D one over Speed and Lean
    b.u32_(2);
    b.u64_(20);
    b.str_("Gait");
    b.u32_(0);
    b.u32_(0);
    b.u32_(0xFFFFFFFFu);
    b.u32_(3); // samples
    b.u32_(0);
    b.u32_(0); // triangles
    b.u32_(0); // edges
    const std::pair<unsigned, float> gait[] = { { 0u, 0.0f }, { 1u, 0.5f }, { 2u, 1.0f } };
    for (auto [animation, x] : gait) {
        b.u32_(animation);
        b.f32_(x);
        b.f32_(0.0f);
    }
    b.u64_(21);
    b.str_("Lean walk");
    b.u32_(1);
    b.u32_(0);
    b.u32_(1);
    b.u32_(3);
    b.u32_(0);
    b.u32_(1);
    b.u32_(3);
    const float corners[3][2] = { { 0.0f, 0.0f }, { 1.0f, 0.0f }, { 0.0f, 1.0f } };
    for (unsigned animation = 0; animation < 3; ++animation) {
        b.u32_(animation);
        b.f32_(corners[animation][0]);
        b.f32_(corners[animation][1]);
    }
    b.u32_(0);
    b.u32_(1);
    b.u32_(2);
    for (unsigned first = 0; first < 3; ++first) {
        b.u32_(first);
        b.u32_((first + 1) % 3);
    }
}

owe::BlendAnimation OneDimensional() {
    owe::BlendAnimation blend;
    const std::pair<unsigned, float> samples[] = { { 4u, 0.0f }, { 5u, 0.25f }, { 6u, 1.0f } };
    for (auto [animation, x] : samples) {
        blend.samples.push(owe::BlendSample { .animation = animation, .x = x });
    }
    return blend;
}

// a right triangle (0,0) (1,0) (0,1) of animations 3, 4 and 5
owe::BlendAnimation TwoDimensional() {
    owe::BlendAnimation blend;
    blend.two_dimensional = true;
    blend.samples.push(owe::BlendSample { .animation = 3, .x = 0.0f, .y = 0.0f });
    blend.samples.push(owe::BlendSample { .animation = 4, .x = 1.0f, .y = 0.0f });
    blend.samples.push(owe::BlendSample { .animation = 5, .x = 0.0f, .y = 1.0f });
    blend.triangles.push(array<std::uint32_t, 3> { 0u, 1u, 2u });
    blend.edges.push(array<std::uint32_t, 2> { 0u, 1u });
    blend.edges.push(array<std::uint32_t, 2> { 1u, 2u });
    blend.edges.push(array<std::uint32_t, 2> { 2u, 0u });
    return blend;
}

float WeightOf(const Vec<owe::BlendWeight>& weights, std::uint32_t sample) {
    float sum = 0.0f;
    for (const auto& w : weights)
        if (w.sample == sample) sum += w.weight;
    return sum;
}

float Total(const Vec<owe::BlendWeight>& weights) {
    float sum = 0.0f;
    for (const auto& w : weights) sum += w.weight;
    return sum;
}

} // namespace

TEST(AnimationGraph, ReadsStateMachinesParametersAndBlendAnimations) {
    Bytes b;
    WriteGraph(b);
    const auto end = static_cast<rstd::int64_t>(b.data.len().to_primitive());
    owe::fs::BinaryReader reader(std::move(b.data));
    owe::AnimationGraph   graph;
    ASSERT_TRUE(owe::MdlParser::ParseAnimationGraph(reader, graph, end));
    EXPECT_EQ(reader.Tell(), end);

    ASSERT_EQ(graph.state_machines.len(), usize(1));
    const auto& machine = graph.state_machines[usize(0)];
    EXPECT_EQ(machine.name.as_str(), "Locomotion"_str);
    EXPECT_EQ(machine.default_target, 0u);
    ASSERT_EQ(machine.targets.len(), usize(2));
    EXPECT_EQ(machine.targets[usize(1)].name.as_str(), "Walk"_str);
    EXPECT_EQ(machine.targets[usize(1)].entry_state, 1u);
    ASSERT_EQ(machine.states.len(), usize(2));
    EXPECT_EQ(machine.states[usize(0)].name.as_str(), "idle"_str);
    EXPECT_EQ(machine.states[usize(0)].reps_max, 2u);
    EXPECT_EQ(machine.states[usize(0)].flags, 0x1u);
    EXPECT_EQ(machine.states[usize(1)].rate, 2.0f);
    EXPECT_TRUE(machine.states[usize(1)].IsBlendSource());
    EXPECT_EQ(machine.states[usize(1)].first_transition, 1);
    EXPECT_EQ(machine.states[usize(1)].transition_count, 2);
    EXPECT_EQ(machine.states[usize(1)].exit_events, 1);
    ASSERT_EQ(machine.transitions.len(), usize(3));
    EXPECT_EQ(machine.transitions[usize(0)].trigger, 1u);
    EXPECT_EQ(machine.transitions[usize(0)].flags & owe::kConsumeRequest, owe::kConsumeRequest);
    EXPECT_EQ(machine.transitions[usize(1)].blend, 0.5f);
    EXPECT_EQ(machine.transitions[usize(1)].weight, 3.0f);
    EXPECT_EQ(machine.transitions[usize(1)].time_a, 1.5f);
    EXPECT_EQ(machine.transitions[usize(1)].name.as_str(), "marker"_str);
    EXPECT_EQ(machine.transitions[usize(2)].trigger, owe::kNoIndex);
    ASSERT_EQ(machine.events.len(), usize(2));
    EXPECT_EQ(machine.events[usize(1)].as_str(), "left walk"_str);

    ASSERT_EQ(graph.parameters.len(), usize(2));
    EXPECT_EQ(graph.parameters[usize(0)].name.as_str(), "Speed"_str);
    EXPECT_EQ(graph.parameters[usize(0)].max, 4.0f);
    EXPECT_EQ(graph.parameters[usize(1)].min, -1.0f);

    ASSERT_EQ(graph.blend_animations.len(), usize(2));
    const auto& gait = graph.blend_animations[usize(0)];
    EXPECT_FALSE(gait.two_dimensional);
    EXPECT_EQ(gait.param_x, 0u);
    ASSERT_EQ(gait.samples.len(), usize(3));
    EXPECT_EQ(gait.samples[usize(1)].animation, 1u);
    EXPECT_EQ(gait.samples[usize(1)].x, 0.5f);
    const auto& lean = graph.blend_animations[usize(1)];
    EXPECT_TRUE(lean.two_dimensional);
    EXPECT_EQ(lean.param_y, 1u);
    EXPECT_EQ(lean.samples.len(), usize(3));
    EXPECT_EQ(lean.triangles.len(), usize(1));
    EXPECT_EQ(lean.edges.len(), usize(3));
    EXPECT_EQ(lean.edges[usize(2)][usize(0)], 2u);

    EXPECT_EQ(*graph.StateMachineNamed("Locomotion"_str), 0u);
    EXPECT_EQ(*graph.ParameterNamed("Lean"_str), 1u);
    EXPECT_EQ(*graph.BlendAnimationNamed("Lean walk"_str), 1u);
    EXPECT_TRUE(graph.ParameterNamed("Nope"_str).is_none());
    EXPECT_EQ(*machine.TargetNamed("Walk"_str), 1u);
}

TEST(AnimationGraph, AnEmptyGraphIsThreeZeroCounts) {
    Bytes b;
    for (int i = 0; i < 3; ++i) b.u32_(0);
    const auto            end = static_cast<rstd::int64_t>(b.data.len().to_primitive());
    owe::fs::BinaryReader reader(std::move(b.data));
    owe::AnimationGraph   graph;
    ASSERT_TRUE(owe::MdlParser::ParseAnimationGraph(reader, graph, end));
    EXPECT_TRUE(graph.IsEmpty());
}

TEST(AnimationGraph, ATruncatedGraphIsRefused) {
    Bytes b;
    WriteGraph(b);
    Vec<u8> cut;
    for (usize i {}; i < b.data.len() - usize(30); ++i) cut.push(u8(b.data[i]));
    const auto            end = static_cast<rstd::int64_t>(cut.len().to_primitive());
    owe::fs::BinaryReader reader(std::move(cut));
    owe::AnimationGraph   graph;
    EXPECT_FALSE(owe::MdlParser::ParseAnimationGraph(reader, graph, end));
}

TEST(AnimationGraph, ParametersNormaliseAndClampToTheirRange) {
    owe::BlendParameter p { .min = -1.0f, .max = 3.0f };
    EXPECT_FLOAT_EQ(p.Normalised(-1.0f), 0.0f);
    EXPECT_FLOAT_EQ(p.Normalised(1.0f), 0.5f);
    EXPECT_FLOAT_EQ(p.Normalised(3.0f), 1.0f);
    EXPECT_FLOAT_EQ(p.Clamp(9.0f), 3.0f);
    EXPECT_FLOAT_EQ(p.Clamp(-9.0f), -1.0f);
    EXPECT_FLOAT_EQ(p.Clamp(0.5f), 0.5f);
}

TEST(BlendWeights, OneDimensionalHoldsTheEndsAndInterpolatesBetween) {
    const auto blend = OneDimensional();
    auto       below = owe::ComputeBlendWeights(blend, -0.5f, 0.0f);
    ASSERT_EQ(below.len(), usize(1));
    EXPECT_EQ(below[usize(0)].sample, 0u);
    EXPECT_FLOAT_EQ(below[usize(0)].weight, 1.0f);
    auto above = owe::ComputeBlendWeights(blend, 1.0f, 0.0f);
    ASSERT_EQ(above.len(), usize(1));
    EXPECT_EQ(above[usize(0)].sample, 2u);

    // 0.125 is halfway between samples 0 (0) and 1 (0.25)
    auto first = owe::ComputeBlendWeights(blend, 0.125f, 0.0f);
    EXPECT_FLOAT_EQ(WeightOf(first, 0), 0.5f);
    EXPECT_FLOAT_EQ(WeightOf(first, 1), 0.5f);
    EXPECT_FLOAT_EQ(WeightOf(first, 2), 0.0f);
    // 0.625 is halfway between 1 (0.25) and 2 (1)
    auto second = owe::ComputeBlendWeights(blend, 0.625f, 0.0f);
    EXPECT_FLOAT_EQ(WeightOf(second, 1), 0.5f);
    EXPECT_FLOAT_EQ(WeightOf(second, 2), 0.5f);
    // exactly on a sample
    auto on = owe::ComputeBlendWeights(blend, 0.25f, 0.0f);
    EXPECT_FLOAT_EQ(WeightOf(on, 1), 1.0f);
}

TEST(BlendWeights, TwoDimensionalUsesBarycentricsOfTheTriangleThatHoldsThePoint) {
    const auto blend  = TwoDimensional();
    auto       centre = owe::ComputeBlendWeights(blend, 0.25f, 0.25f);
    EXPECT_FLOAT_EQ(WeightOf(centre, 0), 0.5f);
    EXPECT_FLOAT_EQ(WeightOf(centre, 1), 0.25f);
    EXPECT_FLOAT_EQ(WeightOf(centre, 2), 0.25f);
    EXPECT_FLOAT_EQ(Total(centre), 1.0f);
    auto corner = owe::ComputeBlendWeights(blend, 0.0f, 1.0f);
    EXPECT_NEAR(WeightOf(corner, 2), 1.0f, 1e-6f);
    // a point on the hypotenuse
    auto edge = owe::ComputeBlendWeights(blend, 0.5f, 0.5f);
    EXPECT_NEAR(WeightOf(edge, 1), 0.5f, 1e-6f);
    EXPECT_NEAR(WeightOf(edge, 2), 0.5f, 1e-6f);
    EXPECT_NEAR(WeightOf(edge, 0), 0.0f, 1e-6f);
}

TEST(BlendWeights, TwoDimensionalOutsideTheHullProjectsOntoTheNearestEdge) {
    const auto blend = TwoDimensional();
    // right of the hypotenuse's middle: nearest point (0.5, 0.5)
    auto outside = owe::ComputeBlendWeights(blend, 1.0f, 1.0f);
    ASSERT_EQ(outside.len(), usize(2));
    EXPECT_FLOAT_EQ(WeightOf(outside, 1), 0.5f);
    EXPECT_FLOAT_EQ(WeightOf(outside, 2), 0.5f);
    // below the bottom edge, a quarter along it: samples 0 and 1
    auto below = owe::ComputeBlendWeights(blend, 0.25f, -1.0f);
    EXPECT_FLOAT_EQ(WeightOf(below, 0), 0.75f);
    EXPECT_FLOAT_EQ(WeightOf(below, 1), 0.25f);
    // past a corner: that corner alone
    auto beyond = owe::ComputeBlendWeights(blend, 3.0f, -3.0f);
    EXPECT_FLOAT_EQ(WeightOf(beyond, 1), 1.0f);
}

TEST(BlendWeights, EasingsReachTheEndsAndDifferInTheMiddle) {
    EXPECT_FLOAT_EQ(owe::EaseBlend(0, 0.0f), 0.0f);
    EXPECT_FLOAT_EQ(owe::EaseBlend(0, 0.5f), 0.5f);
    EXPECT_FLOAT_EQ(owe::EaseBlend(owe::kEaseIn, 0.5f), 0.25f);
    EXPECT_FLOAT_EQ(owe::EaseBlend(owe::kEaseOut, 0.5f), 0.75f);
    EXPECT_FLOAT_EQ(owe::EaseBlend(owe::kEaseIn | owe::kEaseOut, 0.25f), 0.15625f);
    for (auto flags : { 0u, owe::kEaseIn, owe::kEaseOut, owe::kEaseIn | owe::kEaseOut }) {
        EXPECT_FLOAT_EQ(owe::EaseBlend(flags, 1.0f), 1.0f);
        EXPECT_FLOAT_EQ(owe::EaseBlend(flags, 2.0f), 1.0f);
    }
}

namespace
{

// One bone and three animations that hold it at x 10, 20 and 40, and a blend animation (id 20)
// over the parameter "Speed" (0 to 1) with those animations at 0, 0.5 and 1.
auto MakeBlendPuppet() -> rstd::sync::Arc<owe::Puppet> {
    auto puppet = rstd::sync::Arc<owe::Puppet>::make();
    puppet->bones.emplace_back();
    const float held[] = { 10.0f, 20.0f, 40.0f };
    for (int number = 0; number < 3; ++number) {
        auto& animation  = puppet->anims.emplace_back();
        animation.id     = number + 1;
        animation.fps    = 1.0;
        animation.length = 1;
        animation.mode   = owe::Puppet::PlayMode::Loop;
        auto& track      = animation.bone_tracks.emplace_back();
        for (int frame : { 0, 1 }) {
            (void)frame;
            track.frames.push(owe::Puppet::BoneFrame {
                .position = Eigen::Vector3f(held[number], 0.0f, 0.0f),
                .angle    = Eigen::Vector3f::Zero(),
                .scale    = Eigen::Vector3f::Ones(),
            });
        }
    }
    owe::BlendParameter speed;
    speed.id    = 5;
    speed.name  = String::make("Speed"_str);
    speed.value = 0.5f;
    puppet->graph.parameters.push(rstd::move(speed));
    owe::BlendParameter unused;
    unused.id   = 6;
    unused.name = String::make("Unused"_str);
    puppet->graph.parameters.push(rstd::move(unused));
    owe::BlendAnimation blend;
    blend.id      = 20;
    blend.name    = String::make("Gait"_str);
    blend.param_x = 0;
    const float at[] = { 0.0f, 0.5f, 1.0f };
    for (unsigned number = 0; number < 3; ++number)
        blend.samples.push(owe::BlendSample { .animation = number, .x = at[number] });
    puppet->graph.blend_animations.push(rstd::move(blend));
    puppet->prepared();
    return puppet;
}

float BoneX(owe::PuppetLayer& layer) { return layer.boneTransform(1, 0.0)->translation().x(); }

} // namespace

TEST(BlendAnimationLayer, PosesWithTheSamplesMixedByTheParameter) {
    auto             puppet = MakeBlendPuppet();
    owe::PuppetLayer layer(puppet.clone());
    owe::PuppetLayer::AnimationLayer authored { .blend_animation = true, .blend_animation_id = 20 };
    layer.prepared(slice<owe::PuppetLayer::AnimationLayer>::from_raw_parts(&authored, usize(1)));
    // the parameter starts at its default, 0.5: the middle sample alone
    EXPECT_FLOAT_EQ(BoneX(layer), 20.0f);
    ASSERT_TRUE(layer.SetBlendParameter(usize(0), "Speed"_str, 0.25f));
    EXPECT_FLOAT_EQ(BoneX(layer), 15.0f);
    ASSERT_TRUE(layer.SetBlendParameter(usize(0), "Speed"_str, 0.75f));
    EXPECT_FLOAT_EQ(BoneX(layer), 30.0f);
    auto samples = layer.PlayingSamples(usize(0));
    ASSERT_EQ(samples.len(), usize(2));
    EXPECT_EQ(samples[usize(0)].animation, usize(1));
    EXPECT_FLOAT_EQ(samples[usize(1)].weight, 0.5f);
}

TEST(BlendAnimationLayer, ParametersClampAndOnlyTheOnesTheBlendReadsCount) {
    auto             puppet = MakeBlendPuppet();
    owe::PuppetLayer layer(puppet.clone());
    owe::PuppetLayer::AnimationLayer authored { .blend_animation = true, .blend_animation_id = 20 };
    layer.prepared(slice<owe::PuppetLayer::AnimationLayer>::from_raw_parts(&authored, usize(1)));
    ASSERT_TRUE(layer.SetBlendParameter(usize(0), "Speed"_str, 9.0f));
    EXPECT_FLOAT_EQ(*layer.GetBlendParameter(usize(0), "Speed"_str), 1.0f);
    EXPECT_FLOAT_EQ(BoneX(layer), 40.0f);
    ASSERT_TRUE(layer.SetBlendParameter(usize(0), "Speed"_str, -3.0f));
    EXPECT_FLOAT_EQ(BoneX(layer), 10.0f);
    // not read by this blend animation, or not there at all
    EXPECT_FALSE(layer.SetBlendParameter(usize(0), "Unused"_str, 0.5f));
    EXPECT_FALSE(layer.SetBlendParameter(usize(0), "Missing"_str, 0.5f));
    EXPECT_TRUE(layer.GetBlendParameter(usize(0), "Unused"_str).is_none());
    // a layer that isn't a blend animation
    EXPECT_FALSE(layer.SetBlendParameter(usize(3), "Speed"_str, 0.5f));
    EXPECT_TRUE(layer.ResetBlendParameter(usize(0), "Speed"_str));
    EXPECT_FLOAT_EQ(*layer.GetBlendParameter(usize(0), "Speed"_str), 0.5f);
    ASSERT_TRUE(layer.SetBlendParameter(usize(0), "Speed"_str, 0.0f));
    EXPECT_TRUE(layer.ResetBlendParameters(usize(0)));
    EXPECT_FLOAT_EQ(BoneX(layer), 20.0f);
}

TEST(BlendAnimationLayer, TheLayersOwnParameterValuesStartIt) {
    auto             puppet = MakeBlendPuppet();
    owe::PuppetLayer layer(puppet.clone());
    owe::PuppetLayer::AnimationLayer authored { .blend_animation = true, .blend_animation_id = 20 };
    authored.parameters.push(owe::PuppetLayer::AnimationLayer::ParameterValue { .id = 5, .value = 1.0f });
    layer.prepared(slice<owe::PuppetLayer::AnimationLayer>::from_raw_parts(&authored, usize(1)));
    EXPECT_FLOAT_EQ(BoneX(layer), 40.0f);
}

TEST(BlendAnimationLayer, AnUnknownBlendAnimationPlaysNothing) {
    auto             puppet = MakeBlendPuppet();
    owe::PuppetLayer layer(puppet.clone());
    owe::PuppetLayer::AnimationLayer authored { .blend_animation = true, .blend_animation_id = 99 };
    layer.prepared(slice<owe::PuppetLayer::AnimationLayer>::from_raw_parts(&authored, usize(1)));
    EXPECT_TRUE(layer.PlayingSamples(usize(0)).is_empty());
    EXPECT_FALSE(layer.SetBlendParameter(usize(0), "Speed"_str, 0.5f));
}

// The model of the anim-blend-spaces compare wallpaper (tests/compare/make/mdl.py writes it): seven
// animations saved as MDLA0007, then a graph of three parameters and two blend animations.
TEST(AnimationGraph, AMdla7ModelKeepsItsAnimationsAndItsGraph) {
    const std::filesystem::path root = "tests/compare/wallpapers/anim-blend-spaces";
    if (! std::filesystem::exists(root / "models/strip_puppet.mdl")) GTEST_SKIP() << "no wallpaper";
    owe::fs::VFS vfs;
    auto         mount = owe::fs::make_physical_fs(
        owe::fs::Path(rstd::cppstd::as_str(root.string()).unwrap()));
    ASSERT_TRUE(mount.is_ok());
    ASSERT_TRUE(vfs.mount("/assets"_str, std::move(mount).unwrap_unchecked()).is_ok());
    owe::Mdl mdl;
    ASSERT_TRUE(owe::MdlParser::Parse("models/strip_puppet.mdl"_str, vfs, mdl));
    EXPECT_EQ(mdl.mdla, 7);
    ASSERT_TRUE(mdl.puppet.is_some());
    const auto& puppet = **mdl.puppet;
    EXPECT_EQ(puppet.anims.len(), usize(7));
    EXPECT_EQ(puppet.anims[usize(6)].name.as_str(), "g"_str);
    EXPECT_EQ(puppet.graph.parameters.len(), usize(3));
    ASSERT_EQ(puppet.graph.blend_animations.len(), usize(2));
    EXPECT_FALSE(puppet.graph.blend_animations[usize(0)].two_dimensional);
    EXPECT_EQ(puppet.graph.blend_animations[usize(0)].id, 20u);
    EXPECT_TRUE(puppet.graph.blend_animations[usize(1)].two_dimensional);
    EXPECT_EQ(puppet.graph.blend_animations[usize(1)].triangles.len(), usize(1));
}
