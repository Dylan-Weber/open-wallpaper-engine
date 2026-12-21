#include <rstd/test/gtest.hpp>

import eigen;
import rstd.cppstd;
import wescene.fs;
import wescene.pkg_fs;
import wescene.pkg.parse;
import wescene.scene;
import wescene.spec_names;

using namespace rstd::prelude;
using namespace rstd::literals;
using rstd::sync::Arc;

namespace
{

std::uint32_t MaxMeshIndex(const owe::Mdl::Mesh& mesh) {
    std::uint32_t max_index = 0;
    for (const auto& tri : mesh.indices) {
        for (std::uint32_t idx : tri) max_index = std::max(max_index, idx);
    }
    return max_index;
}

std::uint32_t CountUvSeamTriangles(const owe::Mdl::Mesh& mesh) {
    std::uint32_t seam_triangles = 0;
    for (const auto& tri : mesh.indices) {
        float min_u = std::numeric_limits<float>::max();
        float max_u = std::numeric_limits<float>::lowest();
        for (std::uint32_t idx : tri) {
            min_u = std::min(min_u, mesh.texcoords[usize(idx)][usize(0)]);
            max_u = std::max(max_u, mesh.texcoords[usize(idx)][usize(0)]);
        }
        if (max_u - min_u > 0.5f) ++seam_triangles;
    }
    return seam_triangles;
}

} // namespace

static auto MakeReplacementPuppet() -> Arc<owe::Puppet> {
    auto  puppet                      = Arc<owe::Puppet>::make();
    auto& bone                        = puppet->bones.emplace_back();
    bone.local_bind.translation().x() = 100.0f;
    auto& reference             = bone.animation_reference.insert(Eigen::Affine3f::Identity());
    reference.translation().x() = 4.0f;
    for (int id : { 1, 2 }) {
        auto& animation  = puppet->anims.emplace_back();
        animation.id     = id;
        animation.fps    = 1.0;
        animation.length = 1;
        animation.mode   = owe::Puppet::PlayMode::Single;
        auto& track      = animation.bone_tracks.emplace_back();
        for (int frame : { 0, 1 }) {
            track.frames.push(owe::Puppet::BoneFrame {
                .position =
                    Eigen::Vector3f(static_cast<float>(id * 20 - 10 + frame * 10), 0.0f, 0.0f),
                .angle = Eigen::Vector3f::Zero(),
                .scale = Eigen::Vector3f::Ones(),
            });
        }
    }
    puppet->prepared();
    return puppet;
}

// A root bone at x 100 and its child 10 further along x.
static auto MakeChainPuppet() -> Arc<owe::Puppet> {
    auto puppet = Arc<owe::Puppet>::make();
    puppet->bones.emplace_back();
    puppet->bones.emplace_back();
    auto& root  = puppet->bones[usize(0)];
    auto& child = puppet->bones[usize(1)];

    root.local_bind.translation().x()  = 100.0f;
    child.local_bind.translation().x() = 10.0f;
    child.bind_parent = child.anim_parent = child.file_parent = 0;
    puppet->prepared();
    return puppet;
}

// What scripts set with setLocalBone*: a bone's pose relative to its parent, which its children
// follow, for the frame it was set in only (as Wallpaper Engine draws it).
TEST(Puppet, LocalBoneTransformsHoldForTheirFrame) {
    owe::PuppetLayer layer(MakeChainPuppet());
    layer.prepared({});
    // the scripts' clock is a float
    const double time = 1.0 / 3.0;
    const double set  = static_cast<float>(time);
    EXPECT_FLOAT_EQ(layer.localBoneTransform(1, time)->translation().x(), 100.0f);
    EXPECT_FLOAT_EQ(layer.localBoneTransform(2, time)->translation().x(), 10.0f);

    Eigen::Affine3f further = Eigen::Affine3f::Identity();
    further.translate(Eigen::Vector3f(20.0f, 0.0f, 0.0f));
    ASSERT_TRUE(layer.setLocalBoneTransform(2, further, set));
    Eigen::Affine3f turned = Eigen::Affine3f::Identity();
    turned.translate(Eigen::Vector3f(100.0f, 0.0f, 0.0f));
    turned.rotate(Eigen::AngleAxisf(1.5707964f, Eigen::Vector3f::UnitZ()));
    ASSERT_TRUE(layer.setLocalBoneTransform(1, turned, set));

    // the child keeps its own local pose and turns with its parent
    auto child = layer.boneTransform(2, time);
    ASSERT_TRUE(child.is_some());
    EXPECT_NEAR(child->translation().x(), 100.0f, 1e-3f);
    EXPECT_NEAR(child->translation().y(), 20.0f, 1e-3f);
    EXPECT_NEAR(layer.localBoneTransform(2, time)->translation().x(), 20.0f, 1e-3f);

    // the next frame starts from the animation again
    auto next = layer.boneTransform(2, time + 1.0 / 30.0);
    EXPECT_NEAR(next->translation().x(), 110.0f, 1e-3f);
    EXPECT_NEAR(next->translation().y(), 0.0f, 1e-3f);
    EXPECT_NEAR(layer.boneTransform(2, time)->translation().x(), 110.0f, 1e-3f);

    EXPECT_FALSE(layer.setLocalBoneTransform(0, turned, set));
    EXPECT_FALSE(layer.setLocalBoneTransform(3, turned, set));
    EXPECT_TRUE(layer.localBoneTransform(3, time).is_none());
}

// setBoneTransform: a bone's place in the puppet's space, for this frame; its parent stays put.
TEST(Puppet, BoneTransformsSetInThePuppetsSpace) {
    owe::PuppetLayer layer(MakeChainPuppet());
    layer.prepared({});
    const double    time   = 0.25;
    Eigen::Affine3f target = Eigen::Affine3f::Identity();
    target.translate(Eigen::Vector3f(50.0f, 60.0f, 0.0f));
    ASSERT_TRUE(layer.setBoneTransform(2, target, time));
    auto pose = layer.boneTransform(2, time);
    ASSERT_TRUE(pose.is_some());
    EXPECT_NEAR(pose->translation().x(), 50.0f, 1e-3f);
    EXPECT_NEAR(pose->translation().y(), 60.0f, 1e-3f);
    EXPECT_NEAR(layer.boneTransform(1, time)->translation().x(), 100.0f, 1e-3f);
    EXPECT_FALSE(layer.setBoneTransform(3, target, time));
}

TEST(Puppet, VisibilityChangesKeepTheSamePlayback) {
    auto                             puppet = MakeReplacementPuppet();
    owe::PuppetLayer                 layer(puppet.clone());
    owe::PuppetLayer::AnimationLayer authored { .id = 1, .visible = false, .layer_id = 42 };
    layer.prepared(slice<owe::PuppetLayer::AnimationLayer>::from_raw_parts(&authored, usize(1)));
    auto playback = layer.AnimationPlayback(i32(42));
    ASSERT_TRUE(playback.is_some());
    EXPECT_TRUE(layer.AnimationPlayback(i32(99)).is_none());
    (*playback)->SetFrame(0.5f);
    EXPECT_FLOAT_EQ(layer.boneTransform(1, 0.0)->translation().x(), 4.0f);
    layer.SetAnimationVisible(i32(42), true);
    EXPECT_FLOAT_EQ(layer.boneTransform(1, 0.0)->translation().x(), 15.0f);
    layer.SetAnimationVisible(i32(42), false);
    EXPECT_FLOAT_EQ(layer.boneTransform(1, 0.0)->translation().x(), 4.0f);
    EXPECT_EQ((*layer.AnimationPlayback(i32(42))).as_ptr(), (*playback).as_ptr());
    EXPECT_FLOAT_EQ((*playback)->Sample().current, 0.5f);
}

TEST(Puppet, RuntimeLayerStateDrivesBoneBlendAndVisibility) {
    auto                             puppet = MakeReplacementPuppet();
    owe::PuppetLayer                 layer(puppet.clone());
    owe::PuppetLayer::AnimationLayer authored { .id = 1, .visible = true };
    layer.prepared(slice<owe::PuppetLayer::AnimationLayer>::from_raw_parts(&authored, usize(1)));
    auto state = Arc<owe::SceneAnimationLayer>::make(String::make("test"_str));
    state->SetPlayback(layer.AnimationPlaybackAt(usize()));
    layer.SetRuntimeAnimationLayer(usize(), state.clone());
    state->SetBlend(0.5f);
    EXPECT_FLOAT_EQ(layer.boneTransform(1, 0.0)->translation().x(), 7.0f);
    state->SetBlend(1.0f);
    EXPECT_FLOAT_EQ(layer.boneTransform(1, 0.0)->translation().x(), 10.0f);
    state->SetVisible(false);
    EXPECT_FLOAT_EQ(layer.boneTransform(1, 0.0)->translation().x(), 4.0f);
}

// A blend shape's weight comes from the animation layers' weight curves (one per shape, a value per
// frame), at their frame: an additive layer adds its value times its blend, the others move the
// weight towards theirs by their blend.
TEST(Puppet, BlendShapeWeightsFollowTheAnimationLayers) {
    auto puppet = MakeReplacementPuppet();
    for (auto& animation : puppet->anims) {
        auto& event = animation.v4_events.emplace_back();
        event.time  = 77.5f;
        auto& curve = event.curves.emplace_back();
        curve.id    = 0;
        for (float value : { 0.0f, 1.0f }) curve.values.push(float(value));
    }
    owe::PuppetLayer                 layer(puppet.clone());
    owe::PuppetLayer::AnimationLayer authored[] = {
        { .id = 1, .blend = 0.5, .layer_id = 1, .additive = true },
        { .id = 2, .blend = 0.5, .layer_id = 2 },
    };
    layer.prepared(slice<owe::PuppetLayer::AnimationLayer>::from_raw_parts(authored, usize(2)));
    for (auto id : { 1, 2 }) (*layer.AnimationPlayback(i32(id)))->SetFrame(0.5f);
    // additive: 0.5 x 0.5; then halfway to the second layer's 0.5
    const auto weights = layer.MorphWeights(0.0);
    ASSERT_EQ(weights.len(), usize(1));
    EXPECT_FLOAT_EQ(weights[usize()], 0.375f);
}

TEST(Puppet, ReplacementLayersBlendSequentiallyFromReference) {
    auto puppet = MakeReplacementPuppet();
    for (bool reverse : { false, true }) {
        owe::PuppetLayer                 layer(puppet.clone());
        owe::PuppetLayer::AnimationLayer authored[] = {
            { .id = reverse ? 2 : 1, .blend = reverse ? 0.25 : 0.5 },
            { .id = reverse ? 1 : 2, .blend = reverse ? 0.5 : 0.25 },
        };
        layer.prepared(slice<owe::PuppetLayer::AnimationLayer>::from_raw_parts(authored, usize(2)));
        for (const auto& playback : layer.AnimationPlaybacks()) {
            playback->SetFrame(i32(1));
            playback->Pause();
        }
        EXPECT_FLOAT_EQ(layer.boneTransform(1, 0.0)->translation().x(), reverse ? 16.5f : 19.0f);
        EXPECT_FLOAT_EQ(layer.boneTransform(1, 100.0)->translation().x(), reverse ? 16.5f : 19.0f);
    }
}

TEST(Puppet, FirstLayerWeightAndVisibilityDoNotSelectAnAbsoluteAnchor) {
    auto puppet = MakeReplacementPuppet();
    for (bool additive : { false, true }) {
        for (bool visible : { false, true }) {
            for (double weight : { 0.0, 0.5, 1.0 }) {
                owe::PuppetLayer                 layer(puppet.clone());
                owe::PuppetLayer::AnimationLayer authored {
                    .id       = 1,
                    .blend    = weight,
                    .visible  = visible,
                    .additive = additive,
                };
                layer.prepared(
                    slice<owe::PuppetLayer::AnimationLayer>::from_raw_parts(&authored, usize(1)));
                EXPECT_FLOAT_EQ(layer.boneTransform(1, 0.0)->translation().x(),
                                visible ? 4.0f + 6.0f * static_cast<float>(weight) : 4.0f);
            }
        }
    }
}

TEST(Puppet, TransformFlagsPreserveMaskedTracksAndAcceptZeroPoses) {
    for (int flag : { 0, 1, 2, 3 }) {
        auto  puppet = MakeReplacementPuppet();
        auto& track  = puppet->anims[usize()].bone_tracks[usize()];
        track.unk    = flag;
        for (auto& frame : track.frames) frame.position.setZero();
        puppet->prepared();
        owe::PuppetLayer                 layer(puppet.clone());
        owe::PuppetLayer::AnimationLayer authored { .id = 1 };
        layer.prepared(
            slice<owe::PuppetLayer::AnimationLayer>::from_raw_parts(&authored, usize(1)));
        EXPECT_FLOAT_EQ(layer.boneTransform(1, 0.0)->translation().x(), (flag & 1) ? 4.0f : 0.0f);
    }
    auto puppet = MakeReplacementPuppet();
    puppet->anims[usize()].bone_tracks[usize()].frames.clear();
    owe::PuppetLayer                 layer(puppet.clone());
    owe::PuppetLayer::AnimationLayer authored { .id = 1 };
    layer.prepared(slice<owe::PuppetLayer::AnimationLayer>::from_raw_parts(&authored, usize(1)));
    EXPECT_FLOAT_EQ(layer.boneTransform(1, 0.0)->translation().x(), 4.0f);
}

TEST(Puppet, MixedLayersAndMaskedReplacementPreserveCurrentPose) {
    for (bool reverse : { false, true }) {
        auto                             puppet = MakeReplacementPuppet();
        owe::PuppetLayer                 layer(puppet.clone());
        owe::PuppetLayer::AnimationLayer authored[] = {
            { .id = reverse ? 2 : 1, .blend = reverse ? 0.5 : 1.0, .additive = reverse },
            { .id = reverse ? 1 : 2, .blend = reverse ? 1.0 : 0.5, .additive = ! reverse },
        };
        layer.prepared(slice<owe::PuppetLayer::AnimationLayer>::from_raw_parts(authored, usize(2)));
        EXPECT_FLOAT_EQ(layer.boneTransform(1, 0.0)->translation().x(), reverse ? 10.0f : 23.0f);
    }
    auto puppet                                      = MakeReplacementPuppet();
    puppet->anims[usize(1)].bone_tracks[usize()].unk = 1;
    owe::PuppetLayer                 layer(puppet.clone());
    owe::PuppetLayer::AnimationLayer authored[] = { { .id = 1 }, { .id = 2 } };
    layer.prepared(slice<owe::PuppetLayer::AnimationLayer>::from_raw_parts(authored, usize(2)));
    EXPECT_FLOAT_EQ(layer.boneTransform(1, 0.0)->translation().x(), 10.0f);
}

TEST(Puppet, PartialReplacementInterpolatesRotationAndScaleFromReference) {
    auto  puppet    = MakeReplacementPuppet();
    auto& reference = *puppet->bones[usize()].animation_reference;
    reference.rotate(Eigen::AngleAxisf(0.4f, Eigen::Vector3f::UnitZ()));
    reference.scale(Eigen::Vector3f(2.0f, 3.0f, 1.0f));
    auto& track                                  = puppet->anims[usize()].bone_tracks[usize()];
    track.frames.first_mut().unwrap()->angle.x() = -1.6f;
    track.frames[usize(1)].angle.x()             = 1.2f;
    for (auto& frame : track.frames) frame.scale = Eigen::Vector3f(4.0f, 1.0f, 2.0f);
    puppet->prepared();
    owe::PuppetLayer                 layer(puppet.clone());
    owe::PuppetLayer::AnimationLayer authored { .id = 1, .blend = 0.25 };
    layer.prepared(slice<owe::PuppetLayer::AnimationLayer>::from_raw_parts(&authored, usize(1)));
    Vec<owe::SceneAnimationEvent> events;
    auto                          playback = layer.AnimationPlaybacks()[usize()].clone();
    playback->Advance(0.0, events);
    playback->Advance(0.25, events);
    playback->Pause();
    Eigen::Quaterniond sample;
    sample.coeffs() = (0.75 * track.frames.first().unwrap()->quaternion.coeffs() +
                       0.25 * track.frames[usize(1)].quaternion.coeffs())
                          .normalized();
    const Eigen::Quaterniond reference_rotation(Eigen::AngleAxisd(0.4, Eigen::Vector3d::UnitZ()));
    Eigen::Quaterniond       expected_rotation;
    expected_rotation.coeffs() =
        (0.75 * reference_rotation.coeffs() + 0.25 * sample.coeffs()).normalized();
    Eigen::Affine3f expected = Eigen::Affine3f::Identity();
    expected.translate(Eigen::Vector3f(6.125f, 0.0f, 0.0f));
    expected.rotate(expected_rotation.cast<float>());
    expected.scale(Eigen::Vector3f(2.5f, 2.5f, 1.25f));
    EXPECT_TRUE(layer.boneTransform(1, 0.0)->matrix().isApprox(expected.matrix(), 0.0001f));
}

TEST(Puppet, ArcOwnedLayerExposesBorrowedTransforms) {
    auto              puppet = Arc<owe::Puppet>::make();
    owe::Puppet::Bone bone;
    bone.name = String::make("root"_str);
    puppet->bones.push(rstd::move(bone));
    puppet->prepared();

    owe::PuppetLayer layer(puppet.clone());
    layer.prepared(slice<owe::PuppetLayer::AnimationLayer> {});

    EXPECT_EQ(layer.boneIndex("root"_str), 1u);
    EXPECT_EQ(layer.boneIndex("missing"_str), 0u);
    EXPECT_TRUE(layer.boneTransform(0u, 0.0).is_none());
    auto transform = layer.boneTransform(1u, 0.0);
    ASSERT_TRUE(transform.is_some());
    EXPECT_TRUE(transform->matrix().isApprox(Eigen::Matrix4f::Identity()));
}

TEST(Puppet, SamplesTextureChannelBlendMapFromAnimationPlayback) {
    auto  puppet     = Arc<owe::Puppet>::make();
    auto& animation  = puppet->anims.emplace_back();
    animation.id     = 781;
    animation.name   = String::make("Arona Drool"_str);
    animation.mode   = owe::Puppet::PlayMode::Single;
    animation.fps    = 1.0f;
    animation.length = 2;
    auto& channels   = animation.trans.insert(owe::Puppet::AnimTrans {});
    channels.main_track.push(0.0f);
    channels.main_track.push(1.0f);
    channels.main_track.push(0.0f);
    auto& second = channels.tail_tracks.emplace_back();
    second.push(1.0f);
    second.push(0.5f);
    second.push(0.0f);
    puppet->prepared();

    owe::PuppetLayer                 layer(puppet.clone());
    owe::PuppetLayer::AnimationLayer authored {
        .id      = 781,
        .visible = true,
        .name    = String::make("Arona Drool"_str),
    };
    layer.prepared(slice<owe::PuppetLayer::AnimationLayer>::from_raw_parts(&authored, usize(1)));
    ASSERT_EQ(layer.AnimationPlaybacks().len(), usize(1));
    layer.AnimationPlaybacks()[usize()]->SetFrame(i32(1));
    layer.AnimationPlaybacks()[usize()]->Pause();

    const auto blend_map = layer.TextureChannelBlendMap(0.0);
    ASSERT_EQ(blend_map.len(), usize(4));
    EXPECT_FLOAT_EQ(blend_map[usize()], 1.0f);
    EXPECT_FLOAT_EQ(blend_map[usize(1)], 0.5f);
    EXPECT_FLOAT_EQ(blend_map[usize(2)], 0.0f);
    EXPECT_FLOAT_EQ(blend_map[usize(3)], 0.0f);
}

TEST(Puppet, SharedModelKeepsInstanceTransformsIndependent) {
    auto puppet = Arc<owe::Puppet>::make();
    puppet->bones.emplace_back();
    auto& child                    = puppet->bones.emplace_back();
    child.bind_parent              = 0;
    child.anim_parent              = 0;
    child.file_parent              = 0;
    child.local_bind.translation() = Eigen::Vector3f(0.0f, 5.0f, 0.0f);
    auto& animation                = puppet->anims.emplace_back();
    animation.id                   = 1;
    animation.fps                  = 1.0;
    animation.length               = 1;
    animation.mode                 = owe::Puppet::PlayMode::Single;
    auto& track                    = animation.bone_tracks.emplace_back();
    for (float x : { 10.0f, 20.0f }) {
        track.frames.push(owe::Puppet::BoneFrame {
            .position = Eigen::Vector3f(x, 0.0f, 0.0f),
            .angle    = Eigen::Vector3f::Zero(),
            .scale    = Eigen::Vector3f::Ones(),
        });
    }
    puppet->prepared();
    owe::PuppetLayer                 first(puppet.clone());
    owe::PuppetLayer                 second(puppet.clone());
    owe::PuppetLayer::AnimationLayer authored { .id = 1 };
    auto layers = slice<owe::PuppetLayer::AnimationLayer>::from_raw_parts(&authored, usize(1));
    first.prepared(layers);
    second.prepared(layers);
    first.AnimationPlaybacks()[usize()]->Pause();
    second.AnimationPlaybacks()[usize()]->Pause();
    second.AnimationPlaybacks()[usize()]->SetFrame(i32(1));
    const auto first_frame = first.genFrame(0.0);
    ASSERT_EQ(first_frame.len(), usize(2));
    EXPECT_FLOAT_EQ(first_frame[usize()].translation().x(), 10.0f);
    EXPECT_FLOAT_EQ(first_frame[usize(1)].translation().x(), 10.0f);
    const auto second_frame = second.genFrame(0.0);
    EXPECT_FLOAT_EQ(second_frame[usize()].translation().x(), 20.0f);
    EXPECT_FLOAT_EQ(second_frame[usize(1)].translation().x(), 20.0f);
    EXPECT_FLOAT_EQ(first_frame[usize()].translation().x(), 10.0f);
    EXPECT_FLOAT_EQ(first_frame[usize(1)].translation().x(), 10.0f);

    first.AnimationPlaybacks()[usize()]->SetFrame(i32(1));
    EXPECT_FLOAT_EQ(first.boneTransform(2, 0.0)->translation().y(), 5.0f);
    first.AnimationPlaybacks()[usize()]->SetFrame(i32(0));
    EXPECT_FLOAT_EQ(first.genFrame(0.0)[usize(1)].translation().x(), 10.0f);
    EXPECT_FLOAT_EQ(second_frame[usize(1)].translation().x(), 20.0f);
    first.prepared(slice<owe::PuppetLayer::AnimationLayer> {});
    EXPECT_TRUE(first.genFrame(0.0)[usize(1)].matrix().isApprox(Eigen::Matrix4f::Identity()));
    EXPECT_FLOAT_EQ(second_frame[usize(1)].translation().x(), 20.0f);
}

TEST(Puppet, AdditiveUsesSeparateAnimationReference) {
    auto  puppet                  = Arc<owe::Puppet>::make();
    auto& bone                    = puppet->bones.emplace_back();
    bone.local_bind.translation() = Eigen::Vector3f(100.0f, 200.0f, 0.0f);
    Eigen::Affine3f reference     = Eigen::Affine3f::Identity();
    reference.translate(Eigen::Vector3f(10.0f, 20.0f, 0.0f));
    reference.rotate(Eigen::AngleAxisf(0.25f, Eigen::Vector3f::UnitZ()));
    reference.scale(Eigen::Vector3f(2.0f, 3.0f, 1.0f));
    bone.animation_reference.insert(Eigen::Affine3f(reference));
    for (int id : { 1, 2 }) {
        auto& animation  = puppet->anims.emplace_back();
        animation.id     = id;
        animation.fps    = 1.0f;
        animation.length = 1;
        animation.mode   = owe::Puppet::PlayMode::Single;
        auto& track      = animation.bone_tracks.emplace_back();
        for (int frame : { 0, 1 }) {
            track.frames.push(owe::Puppet::BoneFrame {
                .position = Eigen::Vector3f(10.0f + (id == 2 ? 4.0f * frame : 0.0f), 20.0f, 0.0f),
                .angle    = Eigen::Vector3f(0.0f, 0.0f, 0.25f),
                .scale    = Eigen::Vector3f(2.0f, 3.0f, 1.0f),
            });
        }
    }
    puppet->prepared();
    owe::PuppetLayer                 layer(puppet.clone());
    owe::PuppetLayer::AnimationLayer authored[] = {
        { .id = 1, .blend = 1.0, .visible = true },
        { .id = 2, .blend = 0.5, .visible = true, .additive = true },
    };
    layer.prepared(slice<owe::PuppetLayer::AnimationLayer>::from_raw_parts(authored, usize(2)));
    for (const auto& playback : layer.AnimationPlaybacks()) playback->Pause();
    auto expected = reference * bone.inv_bind;
    EXPECT_TRUE(layer.genFrame(0.0)[usize()].matrix().isApprox(expected.matrix(), 0.0001f));
    layer.AnimationPlaybacks()[usize(1)]->SetFrame(i32(1));
    expected.pretranslate(Eigen::Vector3f(2.0f, 0.0f, 0.0f));
    EXPECT_TRUE(layer.genFrame(0.0)[usize()].matrix().isApprox(expected.matrix(), 0.0001f));
}

TEST(Puppet, LegacyAdditiveOnlyStackUsesEachClipsFirstFrame) {
    auto puppet                                           = Arc<owe::Puppet>::make();
    puppet->additive_uses_first_frame                     = true;
    puppet->bones.emplace_back().local_bind.translation() = Eigen::Vector3f(100.0f, 0.0f, 0.0f);
    for (int id : { 1, 2 }) {
        auto& animation  = puppet->anims.emplace_back();
        animation.id     = id;
        animation.fps    = 1.0f;
        animation.length = 1;
        animation.mode   = owe::Puppet::PlayMode::Single;
        auto& track      = animation.bone_tracks.emplace_back();
        for (int frame : { 0, 1 }) {
            track.frames.push(owe::Puppet::BoneFrame {
                .position = Eigen::Vector3f(10.0f * id + 4.0f * frame, 0.0f, 0.0f),
                .angle    = Eigen::Vector3f::Zero(),
                .scale    = Eigen::Vector3f::Ones(),
            });
        }
    }
    puppet->prepared();
    owe::PuppetLayer                 layer(puppet.clone());
    owe::PuppetLayer::AnimationLayer authored[] = {
        { .id = 1, .blend = 1.0, .visible = true, .additive = true },
        { .id = 2, .blend = 0.5, .visible = true, .additive = true },
    };
    layer.prepared(slice<owe::PuppetLayer::AnimationLayer>::from_raw_parts(authored, usize(2)));
    for (const auto& playback : layer.AnimationPlaybacks()) playback->Pause();
    EXPECT_FLOAT_EQ(layer.genFrame(0.0)[usize()].translation().x(), -90.0f);
    layer.AnimationPlaybacks()[usize(1)]->SetFrame(i32(1));
    EXPECT_FLOAT_EQ(layer.genFrame(0.0)[usize()].translation().x(), -88.0f);
}

TEST(Puppet, ReferenceAdditiveUsesLocalRotationDeltaAndNormalizedLinearBlend) {
    using Eigen::AngleAxisd;
    using Eigen::Quaterniond;
    using Eigen::Vector3d;
    const Quaterniond reference(AngleAxisd(0.7, Vector3d::UnitX()));
    const Quaterniond base(AngleAxisd(0.6, Vector3d::UnitZ()));
    const Quaterniond sample_a =
        AngleAxisd(1.8, Vector3d::UnitY()) * AngleAxisd(-0.4, Vector3d::UnitX());
    const Quaterniond sample_b =
        AngleAxisd(4.4, Vector3d::UnitZ()) * AngleAxisd(1.5, Vector3d::UnitY());
    ASSERT_LT(sample_a.dot(sample_b), 0.0);

    auto            puppet = Arc<owe::Puppet>::make();
    auto&           bone   = puppet->bones.emplace_back();
    Eigen::Affine3f rest   = Eigen::Affine3f::Identity();
    rest.rotate(reference.cast<float>());
    rest.scale(Eigen::Vector3f(2.0f, 3.0f, 1.0f));
    bone.animation_reference.insert(Eigen::Affine3f(rest));
    for (int id : { 1, 2 }) {
        auto& animation  = puppet->anims.emplace_back();
        animation.id     = id;
        animation.fps    = 1.0;
        animation.length = 1;
        animation.mode   = owe::Puppet::PlayMode::Single;
        auto& track      = animation.bone_tracks.emplace_back();
        for (int frame : { 0, 1 }) {
            const Eigen::Vector3f angle = id == 1      ? Eigen::Vector3f(0.0f, 0.0f, 0.6f)
                                          : frame == 0 ? Eigen::Vector3f(-0.4f, 1.8f, 0.0f)
                                                       : Eigen::Vector3f(0.0f, 1.5f, 4.4f);
            track.frames.push(owe::Puppet::BoneFrame {
                .position = Eigen::Vector3f(10.0f, 0.0f, 0.0f),
                .angle    = angle,
                .scale    = Eigen::Vector3f(2.0f, 3.0f, 1.0f),
            });
        }
    }
    puppet->prepared();
    for (double weight : { 0.0, 0.25, 0.5, 1.0 }) {
        for (double t : { 0.0, 0.25, 1.0 }) {
            owe::PuppetLayer                 layer(puppet.clone());
            owe::PuppetLayer::AnimationLayer authored[] = {
                { .id = 1 },
                { .id = 2, .blend = weight, .additive = true },
            };
            layer.prepared(
                slice<owe::PuppetLayer::AnimationLayer>::from_raw_parts(authored, usize(2)));
            Vec<owe::SceneAnimationEvent> events;
            for (const auto& playback : layer.AnimationPlaybacks()) {
                playback->Advance(0.0, events);
                playback->Advance(t, events);
                playback->Pause();
            }
            Quaterniond sample;
            sample.coeffs() = ((1.0 - t) * sample_a.coeffs() - t * sample_b.coeffs()).normalized();
            Quaterniond delta = reference.conjugate() * sample;
            if (delta.w() < 0.0) delta.coeffs() *= -1.0;
            Quaterniond weighted;
            weighted.coeffs() = weight * delta.coeffs();
            weighted.w() += 1.0 - weight;
            weighted.normalize();
            Eigen::Affine3f expected = Eigen::Affine3f::Identity();
            expected.translate(
                Eigen::Vector3f(10.0f + 10.0f * static_cast<float>(weight), 0.0f, 0.0f));
            expected.rotate((base * weighted).cast<float>());
            expected.scale(Eigen::Vector3f(2.0f, 3.0f, 1.0f));
            EXPECT_TRUE(
                layer.genFrame(0.0)[usize()].matrix().isApprox(expected.matrix(), 0.00001f));
            EXPECT_TRUE(
                layer.genFrame(100.0)[usize()].matrix().isApprox(expected.matrix(), 0.00001f));
        }
    }
}

TEST(Puppet, BoneScalarCurvesDoNotMaskTransformSamples) {
    for (bool additive : { false, true }) {
        for (double weight : { 0.0, 0.5, 1.0 }) {
            auto  puppet    = MakeReplacementPuppet();
            auto& animation = puppet->anims[usize()];
            auto& curve     = animation.blend_curves.emplace_back();
            curve.values.push(0.0f);
            curve.values.push(1.0f);
            for (auto& frame : animation.bone_tracks[usize()].frames) frame.scale.y() = 0.0f;
            puppet->prepared();
            owe::PuppetLayer                 layer(puppet.clone());
            owe::PuppetLayer::AnimationLayer authored { .id       = 1,
                                                        .blend    = weight,
                                                        .additive = additive };
            layer.prepared(
                slice<owe::PuppetLayer::AnimationLayer>::from_raw_parts(&authored, usize(1)));
            auto playback = layer.AnimationPlaybacks()[usize()].clone();
            playback->Pause();
            for (int frame : { 0, 1 }) {
                playback->SetFrame(i32(frame));
                const auto pose = layer.boneTransform(1, 0.0);
                ASSERT_TRUE(pose.is_some());
                EXPECT_NEAR(pose->linear()(1, 1), 1.0 - weight, 0.00001);
                EXPECT_NEAR(pose->translation().x(), 4.0 + weight * (6.0 + 10.0 * frame), 0.00001);
            }
        }
    }
}

TEST(MdlMesh, LegacyMissingReferenceSelectsFirstFrameDeltas) {
    const auto pkg_path =
        std::filesystem::path(WAYWALLEN_WORKSHOP_DIR) / "2907385672" / "scene.pkg";
    if (! std::filesystem::exists(pkg_path)) GTEST_SKIP() << "workshop 2907385672 is not available";
    owe::fs::VFS vfs;
    auto         pkg_fs =
        owe::fs::WPPkgFs::open(owe::fs::Path(rstd::cppstd::as_str(pkg_path.string()).unwrap()));
    ASSERT_TRUE(pkg_fs.is_ok());
    ASSERT_TRUE(vfs.mount("/assets"_str, pkg_fs->mount_handle()).is_ok());
    owe::Mdl mdl;
    ASSERT_TRUE(owe::MdlParser::Parse("models/hu tao bos 3_puppet.mdl"_str, vfs, mdl));
    ASSERT_TRUE(mdl.puppet.is_some());
    ASSERT_EQ(mdl.mdls, 2);
    EXPECT_TRUE((*mdl.puppet)->additive_uses_first_frame);
    EXPECT_TRUE((*mdl.puppet)->bones[usize(3)].animation_reference.is_none());
}

TEST(MdlMesh, ReadsLegacyAnimationReferenceWithoutReplacingMeshBind) {
    const auto pkg_path =
        std::filesystem::path(WAYWALLEN_WORKSHOP_DIR) / "3148125112" / "scene.pkg";
    if (! std::filesystem::exists(pkg_path)) GTEST_SKIP() << "workshop 3148125112 is not available";
    owe::fs::VFS vfs;
    auto         pkg_fs =
        owe::fs::WPPkgFs::open(owe::fs::Path(rstd::cppstd::as_str(pkg_path.string()).unwrap()));
    ASSERT_TRUE(pkg_fs.is_ok());
    ASSERT_TRUE(vfs.mount("/assets"_str, pkg_fs->mount_handle()).is_ok());
    owe::Mdl mdl;
    ASSERT_TRUE(owe::MdlParser::Parse("models/人物2_puppet.mdl"_str, vfs, mdl));
    ASSERT_TRUE(mdl.puppet.is_some());
    ASSERT_EQ(mdl.mdls, 2);
    EXPECT_FALSE((*mdl.puppet)->additive_uses_first_frame);
    const auto& bone = (*mdl.puppet)->bones[usize(3)];
    ASSERT_TRUE(bone.animation_reference.is_some());
    EXPECT_FLOAT_EQ(bone.local_bind.translation().x(), 1627.5517578125f);
    EXPECT_FLOAT_EQ(bone.animation_reference->translation().x(), 318.3017578125f);
}

TEST(Puppet, FirstFrameRotationDeltasUseReferenceLocalSpace) {
    auto puppet = Arc<owe::Puppet>::make();
    puppet->bones.emplace_back();
    puppet->additive_uses_first_frame = true;
    auto& animation                   = puppet->anims.emplace_back();
    animation.id                      = 1;
    animation.fps                     = 1.0;
    animation.length                  = 1;
    animation.mode                    = owe::Puppet::PlayMode::Single;
    auto& track                       = animation.bone_tracks.emplace_back();
    track.frames.push(owe::Puppet::BoneFrame {
        .position = Eigen::Vector3f::Zero(),
        .angle    = Eigen::Vector3f(0.6f, -0.4f, 0.2f),
        .scale    = Eigen::Vector3f::Ones(),
    });
    track.frames.push(owe::Puppet::BoneFrame {
        .position = Eigen::Vector3f::Zero(),
        .angle    = Eigen::Vector3f(-0.3f, 0.7f, -0.5f),
        .scale    = Eigen::Vector3f::Ones(),
    });
    puppet->prepared();
    const auto& base = track.frames.first().unwrap()->quaternion;
    const auto& end  = track.frames[usize(1)].quaternion;
    for (bool additive : { false, true }) {
        for (double weight : { 0.25, 0.5, 1.0 }) {
            owe::PuppetLayer::AnimationLayer authored {
                .id       = 1,
                .blend    = weight,
                .additive = additive,
            };
            for (float time : { 0.0f, 0.25f, 1.0f }) {
                owe::PuppetLayer layer(puppet.clone());
                layer.prepared(
                    slice<owe::PuppetLayer::AnimationLayer>::from_raw_parts(&authored, usize(1)));
                Vec<owe::SceneAnimationEvent> events;
                const auto&                   playback = layer.AnimationPlaybacks()[usize()];
                playback->Advance(0.0, events);
                playback->Advance(time, events);
                playback->Pause();
                const auto expected = base.slerp(weight, base.slerp(time, end));
                EXPECT_TRUE(layer.genFrame(0.0)[usize()].linear().isApprox(
                    expected.toRotationMatrix().cast<float>(), 0.00001f));
            }
        }
    }
}

TEST(MdlMesh, StaggeredBodyAnimationsReproduceCapturedPose) {
    const auto pkg_path =
        std::filesystem::path(WAYWALLEN_WORKSHOP_DIR) / "3462491575" / "scene.pkg";
    if (! std::filesystem::exists(pkg_path)) GTEST_SKIP() << "workshop 3462491575 is not available";
    owe::fs::VFS vfs;
    auto         pkg_fs =
        owe::fs::WPPkgFs::open(owe::fs::Path(rstd::cppstd::as_str(pkg_path.string()).unwrap()));
    ASSERT_TRUE(pkg_fs.is_ok());
    ASSERT_TRUE(vfs.mount("/assets"_str, pkg_fs->mount_handle()).is_ok());
    owe::Mdl mdl;
    ASSERT_TRUE(owe::MdlParser::Parse("models/身体_puppet.mdl"_str, vfs, mdl));
    ASSERT_TRUE(mdl.puppet.is_some());
    auto puppet = mdl.puppet->clone();
    puppet->prepared();
    owe::PuppetLayer                 layer(puppet.clone());
    owe::PuppetLayer::AnimationLayer authored[] = { { .id = 729 },
                                                    { .id = 3835, .additive = true },
                                                    { .id = 4400, .additive = true } };
    layer.prepared(slice<owe::PuppetLayer::AnimationLayer>::from_raw_parts(authored, usize(3)));
    auto playbacks = layer.AnimationPlaybacks();
    playbacks[usize(0)]->SetFrame(i32(120));
    playbacks[usize(1)]->SetFrame(i32(96));
    playbacks[usize(2)]->SetFrame(43.2f);
    Vec<owe::SceneAnimationEvent> events;
    for (const auto& playback : playbacks) {
        playback->Advance(0.0, events);
        playback->Advance(1.3582, events);
    }
    const auto pose = layer.genFrame(1.3582);
    // Official frame 92, draw 450. Runtime fitted to the base animation's translation.
    const float translations[][2] = { { 0, 0 },
                                      { 5.5143356f, 14.705261f },
                                      { 8.888123f, 20.167690f },
                                      { 12.198914f, 16.576313f },
                                      { 17.055420f, 13.853511f },
                                      { 17.055412f, 13.853513f },
                                      { 8.888115f, 20.167698f },
                                      { 1.031670f, 10.194763f },
                                      { 1.263428f, 18.676138f },
                                      { 1.263428f, 18.676159f } };
    ASSERT_EQ(pose.len(), usize(10));
    for (usize i {}; i < pose.len(); ++i) {
        EXPECT_NEAR(pose[i].translation().x(), translations[i.to_primitive()][0], 0.02f);
        EXPECT_NEAR(pose[i].translation().y(), translations[i.to_primitive()][1], 0.02f);
    }
    EXPECT_NEAR(pose[usize(7)].matrix()(0, 0), 0.92220455f, 0.0001f);
}

TEST(MdlMesh, RayquazaReplacementPreservesSampledBoneChain) {
    const auto pkg_path =
        std::filesystem::path(WAYWALLEN_WORKSHOP_DIR) / "3045001236" / "scene.pkg";
    if (! std::filesystem::exists(pkg_path)) GTEST_SKIP() << "workshop 3045001236 is not available";
    owe::fs::VFS vfs;
    auto         pkg_fs =
        owe::fs::WPPkgFs::open(owe::fs::Path(rstd::cppstd::as_str(pkg_path.string()).unwrap()));
    ASSERT_TRUE(pkg_fs.is_ok());
    ASSERT_TRUE(vfs.mount("/assets"_str, pkg_fs->mount_handle()).is_ok());
    owe::Mdl mdl;
    ASSERT_TRUE(owe::MdlParser::Parse("models/Rayquaza/Rayquaza.mdl"_str, vfs, mdl));
    ASSERT_TRUE(mdl.puppet.is_some());
    auto puppet = mdl.puppet->clone();
    ASSERT_TRUE(puppet->additive_uses_first_frame);
    puppet->prepared();
    int checked_animations = 0;
    for (const auto& animation : puppet->anims) {
        if (animation.id != 160 && animation.id != 161) continue;
        ++checked_animations;
        ASSERT_EQ(animation.bone_tracks.len(), puppet->bones.len());
        owe::PuppetLayer                 layer(puppet.clone());
        owe::PuppetLayer::AnimationLayer authored { .id = animation.id };
        layer.prepared(
            slice<owe::PuppetLayer::AnimationLayer>::from_raw_parts(&authored, usize(1)));
        for (int frame : { 0, 15, 30, 45 }) {
            layer.AnimationPlaybacks()[usize()]->SetFrame(i32(frame));
            layer.AnimationPlaybacks()[usize()]->Pause();
            const auto           actual = layer.genFrame(0.0);
            Vec<Eigen::Affine3f> expected;
            for (usize i {}; i < puppet->bones.len(); ++i) {
                const auto&     bone  = puppet->bones[i];
                const auto&     track = animation.bone_tracks[i];
                Eigen::Affine3f local = bone.local_bind;
                if (track.HasTransformSamples()) {
                    ASSERT_GT(track.frames.len(), usize(frame));
                    const auto& sample = track.frames[usize(frame)];
                    local              = Eigen::Affine3f::Identity();
                    local.translate(sample.position);
                    local.rotate(sample.quaternion.cast<float>());
                    local.scale(sample.scale);
                }
                if (! bone.noAnimParent()) local = expected[usize(bone.anim_parent)] * local;
                expected.push(rstd::move(local));
                const Eigen::Affine3f world = actual[i] * bone.world_bind;
                EXPECT_TRUE(world.matrix().isApprox(expected[i].matrix(), 0.0001f))
                    << "animation " << animation.id << " frame " << frame << " bone "
                    << i.to_primitive() << " " << rstd::cppstd::to_string(bone.name);
            }
        }
    }
    EXPECT_EQ(checked_animations, 2);
}

TEST(Puppet, SortCurvesDoNotScaleBoneTransforms) {
    for (float scalar : { 0.0f, -6100.0f, 9500.0f }) {
        auto puppet = Arc<owe::Puppet>::make();
        puppet->bones.emplace_back();
        auto& animation  = puppet->anims.emplace_back();
        animation.id     = 688;
        animation.mode   = owe::Puppet::PlayMode::Single;
        animation.fps    = 1.0f;
        animation.length = 1;
        auto& track      = animation.bone_tracks.emplace_back();
        track.frames.push(owe::Puppet::BoneFrame {
            .position = Eigen::Vector3f::Zero(),
            .angle    = Eigen::Vector3f::Zero(),
            .scale    = Eigen::Vector3f::Ones(),
        });
        track.frames.push(owe::Puppet::BoneFrame {
            .position = Eigen::Vector3f(4.0f, 0.0f, 0.0f),
            .angle    = Eigen::Vector3f::Zero(),
            .scale    = Eigen::Vector3f(1.0f, 0.5f, 1.0f),
        });
        auto& curve = animation.scalar_curves.emplace_back();
        curve.values.emplace_back(scalar);
        curve.values.emplace_back(scalar);
        puppet->prepared();
        owe::PuppetLayer                 layer(puppet.clone());
        owe::PuppetLayer::AnimationLayer authored {
            .id       = 688,
            .blend    = 0.5,
            .visible  = true,
            .additive = true,
        };
        layer.prepared(
            slice<owe::PuppetLayer::AnimationLayer>::from_raw_parts(&authored, usize(1)));
        layer.AnimationPlaybacks()[usize()]->SetFrame(i32(1));
        layer.AnimationPlaybacks()[usize()]->Pause();
        auto matrices = layer.genFrame(0.0);
        ASSERT_EQ(matrices.len(), usize(1));
        EXPECT_FLOAT_EQ(matrices[usize()].translation().x(), 2.0f);
        EXPECT_FLOAT_EQ(matrices[usize()].linear()(1, 1), 0.75f);
    }
}

TEST(Puppet, DrawOrderUsesPlaybackAndStableIntegerKeys) {
    auto puppet = Arc<owe::Puppet>::make();
    for (int depth : { 100, 200, 300 }) puppet->bones.emplace_back().draw_order = depth;
    auto& animation  = puppet->anims.emplace_back();
    animation.id     = 42;
    animation.mode   = owe::Puppet::PlayMode::Single;
    animation.fps    = 1.0f;
    animation.length = 1;
    for (float target : { 500.0f, -200.0f, 100.0f }) {
        auto& curve = animation.scalar_curves.emplace_back();
        curve.values.push(0.0f);
        curve.values.emplace_back(target);
    }
    puppet->prepared();
    owe::PuppetLayer                 layer(puppet.clone());
    owe::PuppetLayer::AnimationLayer authored { .id = 42, .blend = 0.5, .visible = true };
    layer.prepared(slice<owe::PuppetLayer::AnimationLayer>::from_raw_parts(&authored, usize(1)));
    const owe::PuppetLayer::PartOrder parts[] = { { u32(0), i32(0) },
                                                  { u32(1), i32(0) },
                                                  { u32(2), i32(0) } };
    const auto input = slice<owe::PuppetLayer::PartOrder>::from_raw_parts(parts, usize(3));
    layer.AnimationPlaybacks()[usize()]->Pause();
    layer.AnimationPlaybacks()[usize()]->SetFrame(i32(1));
    auto order = layer.DrawOrder(input);
    ASSERT_EQ(order.len(), usize(3));
    EXPECT_EQ(order[usize(0)], usize(1));
    EXPECT_EQ(order[usize(1)], usize(2));
    EXPECT_EQ(order[usize(2)], usize(0));
    layer.AnimationPlaybacks()[usize()]->SetFrame(i32(0));
    order = layer.DrawOrder(input);
    EXPECT_EQ(order[usize(0)], usize(0));
    EXPECT_EQ(order[usize(1)], usize(1));
    EXPECT_EQ(order[usize(2)], usize(2));
}

TEST(Puppet, DrawOrderKeepsTiesAndAppliesPartOffsets) {
    auto puppet                             = Arc<owe::Puppet>::make();
    puppet->bones.emplace_back().draw_order = 100;
    puppet->prepared();
    owe::PuppetLayer layer(puppet.clone());
    layer.prepared(slice<owe::PuppetLayer::AnimationLayer> {});
    const owe::PuppetLayer::PartOrder parts[] = { { u32(0), i32(0) },
                                                  { u32(0), i32(-200) },
                                                  { u32(0), i32(0) } };
    const auto                        order =
        layer.DrawOrder(slice<owe::PuppetLayer::PartOrder>::from_raw_parts(parts, usize(3)));
    EXPECT_EQ(order[usize(0)], usize(1));
    EXPECT_EQ(order[usize(1)], usize(0));
    EXPECT_EQ(order[usize(2)], usize(2));
}

TEST(Puppet, DrawOrderBoundsAdditiveAgainstCurrentAndSample) {
    auto puppet                             = Arc<owe::Puppet>::make();
    puppet->bones.emplace_back().draw_order = 100;
    puppet->bones.emplace_back().draw_order = 100;
    for (int id : { 1, 2 }) {
        auto& animation  = puppet->anims.emplace_back();
        animation.id     = id;
        animation.fps    = 1.0f;
        animation.length = 1;
        animation.scalar_curves.emplace_back().values.push(id == 1 ? 300.0f : 150.0f);
        animation.scalar_curves.emplace_back().values.push(id == 1 ? 200.0f : 325.0f);
    }
    puppet->prepared();
    owe::PuppetLayer                 layer(puppet.clone());
    owe::PuppetLayer::AnimationLayer authored[] = {
        { .id = 1, .blend = 1.0, .visible = true },
        { .id = 2, .blend = 1.0, .visible = true, .additive = true },
    };
    layer.prepared(slice<owe::PuppetLayer::AnimationLayer>::from_raw_parts(authored, usize(2)));
    const owe::PuppetLayer::PartOrder parts[] = { { u32(0), i32(0) }, { u32(1), i32(0) } };
    const auto                        order =
        layer.DrawOrder(slice<owe::PuppetLayer::PartOrder>::from_raw_parts(parts, usize(2)));
    EXPECT_EQ(order[usize(0)], usize(0));
    EXPECT_EQ(order[usize(1)], usize(1));
}

TEST(MdlMesh, DrawOrderWithoutAnimationPreservesFileOrder) {
    auto puppet = Arc<owe::Puppet>::make();
    puppet->prepared();
    auto layer = Arc<owe::PuppetLayer>::make(puppet.clone());
    layer->prepared(slice<owe::PuppetLayer::AnimationLayer> {});
    owe::Mdl::Mesh source;
    source.parts.push(owe::Mdl::Mesh::Part { 2, 0, 3 });
    owe::SceneMesh::Submesh submesh;
    submesh.draw_ranges.push({ u32(0), u32(3) });
    owe::MdlParser::BindDrawOrder(submesh, source, layer.clone());
    EXPECT_TRUE(submesh.draw_range_order.is_none());
}

TEST(MdlMesh, DrawOrderOwnsFilteredPartMapping) {
    auto puppet = Arc<owe::Puppet>::make();
    for (int depth : { 100, 200, 300 }) puppet->bones.emplace_back().draw_order = depth;
    puppet->anims.emplace_back().scalar_curves.emplace_back();
    puppet->prepared();
    auto layer = Arc<owe::PuppetLayer>::make(puppet.clone());
    layer->prepared(slice<owe::PuppetLayer::AnimationLayer> {});
    owe::SceneMesh::Submesh submesh;
    {
        owe::Mdl::Mesh source;
        source.parts.push(owe::Mdl::Mesh::Part { 2, 0, 3 });
        source.parts.push(owe::Mdl::Mesh::Part { 1, 3, 3 });
        source.parts.push(owe::Mdl::Mesh::Part { 0, 6, 3 });
        submesh.draw_ranges.push({ u32(0), u32(3) });
        submesh.draw_ranges.push({ u32(6), u32(3) });
        owe::MdlParser::BindDrawOrder(submesh, source, layer.clone());
    }
    ASSERT_TRUE(submesh.draw_range_order.is_some());
    const auto order = (*submesh.draw_range_order)->operator()();
    ASSERT_EQ(order.len(), usize(2));
    EXPECT_EQ(order[usize(0)], usize(1));
    EXPECT_EQ(order[usize(1)], usize(0));
}

TEST(MdlMesh, KeepsPuppetPositionsInMdlLocalSpace) {
    owe::Mdl::Mesh source;
    source.positions.push(array<float, 3> { 244.0f, 349.5f, 0.0f });
    source.texcoords.push(array<float, 2> { 0.25f, 0.75f });
    source.indices.push(array<std::uint32_t, 3> { 0u, 0u, 0u });

    owe::SceneMesh::Submesh submesh;
    owe::MdlParser::GenMeshFromMdl(submesh, source);

    ASSERT_EQ(submesh.vertex_arrays.len().to_primitive(), 1u);
    const auto& vertices = submesh.vertex_arrays[usize(usize())];
    ASSERT_NE(vertices.Data(), nullptr);
    EXPECT_FLOAT_EQ(vertices.Data()[0], 244.0f);
    EXPECT_FLOAT_EQ(vertices.Data()[1], 349.5f);
    EXPECT_FLOAT_EQ(vertices.Data()[2], 0.0f);
}

TEST(MdlMesh, PackedAttributesPreserveIntegerBitsAndPadding) {
    owe::Mdl::Mesh source;
    source.positions.push(array<float, 3> { 1.0f, 2.0f, 3.0f });
    source.normals.push(array<float, 3> { 0.0f, 1.0f, 0.0f });
    source.tangents.push(array<float, 4> { 1.0f, 0.0f, 0.0f, -1.0f });
    const array<uint32_t, 4> bones { 1u, 17u, 255u, 4096u };
    source.blend_indices.push(array<uint32_t, 4>(bones));
    source.texcoords.push(array<float, 2> { 0.25f, 0.75f });
    source.indices.push(array<uint32_t, 3> { 0u, 0u, 0u });

    owe::SceneMesh::Submesh submesh;
    owe::MdlParser::GenMeshFromMdl(submesh, source);
    const auto& vertices         = submesh.vertex_arrays[usize(usize())];
    auto        component_offset = [&](ref<str> name) {
        return (vertices.AttributeOffset(name).unwrap() / usize(sizeof(float))).to_primitive();
    };
    const auto blend   = component_offset(owe::VAttr::BlendIndices.name);
    const auto weights = component_offset(owe::VAttr::BlendWeights.name);
    for (usize component {}; component < usize(4); ++component) {
        EXPECT_EQ(rstd::bit_cast<uint32_t>(vertices.Data()[blend + component.to_primitive()]),
                  bones[component]);
        EXPECT_FLOAT_EQ(vertices.Data()[weights + component.to_primitive()],
                        component == usize() ? 1.0f : 0.0f);
    }
    const auto normal = component_offset(owe::VAttr::Normal.name);
    EXPECT_FLOAT_EQ(vertices.Data()[normal + 1], 1.0f);
    EXPECT_FLOAT_EQ(vertices.Data()[normal + 3], 0.0f);
    const auto tangent = component_offset(owe::VAttr::Tangent4.name);
    EXPECT_FLOAT_EQ(vertices.Data()[tangent + 3], -1.0f);
    const auto uv = component_offset(owe::VAttr::TexCoord.name);
    EXPECT_FLOAT_EQ(vertices.Data()[uv], 0.25f);
    EXPECT_FLOAT_EQ(vertices.Data()[uv + 1], 0.75f);
}

TEST(MdlMesh, ExplicitUvScalePreservesSecondaryCoordinatesAndSource) {
    for (bool parts : { false, true }) {
        for (int secondary : { 0, 1, 2 }) {
            owe::Mdl::Mesh source;
            source.positions.push(array<float, 3> { 1.0f, 2.0f, 3.0f });
            source.texcoords.push(array<float, 2> { 0.5f, 0.75f });
            source.indices.push(array<rstd::uint32_t, 3> { 0u, 0u, 0u });
            if (parts) source.parts.push(owe::Mdl::Mesh::Part { 0, 0, 3 });
            if (secondary == 1) source.part_uv2.push(array<float, 2> { 0.125f, 0.25f });
            if (secondary == 2) source.texcoord2.push(array<float, 2> { 0.125f, 0.25f });

            for (const auto scale :
                 { array<float, 2> { 0.5f, 0.25f }, array<float, 2> { 1.0f, 1.0f } }) {
                owe::SceneMesh::Submesh submesh;
                owe::MdlParser::GenMeshFromMdl(submesh, source, scale);
                ASSERT_EQ(submesh.vertex_arrays.len(), usize(1));
                const auto& vertex = submesh.vertex_arrays[usize()];
                const auto  uv     = vertex.AttributeOffset(owe::VAttr::TexCoord.name).unwrap() /
                                     usize(sizeof(float));
                EXPECT_FLOAT_EQ(vertex.Data()[uv.to_primitive()], 0.5f * scale[usize()]);
                EXPECT_FLOAT_EQ(vertex.Data()[uv.to_primitive() + 1], 0.75f * scale[usize(1)]);
                EXPECT_FLOAT_EQ(vertex.Data()[0], 1.0f);
                EXPECT_FLOAT_EQ(vertex.Data()[1], 2.0f);
                EXPECT_FLOAT_EQ(vertex.Data()[2], 3.0f);
                if (secondary != 0) {
                    const auto uv4 =
                        vertex.AttributeOffset(owe::VAttr::TexCoordVec4.name).unwrap() /
                        usize(sizeof(float));
                    EXPECT_FLOAT_EQ(vertex.Data()[uv4.to_primitive()], 0.5f * scale[usize()]);
                    EXPECT_FLOAT_EQ(vertex.Data()[uv4.to_primitive() + 1], 0.75f * scale[usize(1)]);
                    EXPECT_FLOAT_EQ(vertex.Data()[uv4.to_primitive() + 2], 0.125f);
                    EXPECT_FLOAT_EQ(vertex.Data()[uv4.to_primitive() + 3], 0.25f);
                }
                EXPECT_FLOAT_EQ(source.texcoords[usize()][usize()], 0.5f);
                EXPECT_FLOAT_EQ(source.texcoords[usize()][usize(1)], 0.75f);
            }
        }
    }
}

TEST(MdlMesh, MaskUvScaleMatchesMainMeshWithoutChangingPartSelection) {
    owe::Mdl::Mesh source;
    source.positions.push(array<float, 3> { 1.0f, 2.0f, 3.0f });
    source.texcoords.push(array<float, 2> { 0.5f, 0.75f });
    source.part_uv2.push(array<float, 2> { 0.125f, 0.25f });
    source.indices.push(array<rstd::uint32_t, 3> { 0u, 0u, 0u });
    source.indices.push(array<rstd::uint32_t, 3> { 0u, 0u, 0u });
    source.parts.push(owe::Mdl::Mesh::Part { 12, 0, 3 });
    source.parts.push(owe::Mdl::Mesh::Part { 34, 3, 3 });
    Vec<rstd::uint32_t> selected;
    selected.push(1u);
    for (const auto scale : { array<float, 2> { 0.5f, 0.25f }, array<float, 2> { 1.0f, 1.0f } }) {
        owe::SceneMesh::Submesh main, mask;
        owe::MdlParser::GenMeshFromMdl(main, source, scale);
        owe::MdlParser::GenMaskSubmeshFromMdl(mask, source, selected.as_slice(), scale);
        ASSERT_EQ(mask.draw_ranges.len(), usize(1));
        EXPECT_EQ(mask.draw_ranges[usize()].first_index, u32(3));
        EXPECT_EQ(mask.draw_ranges[usize()].index_count, u32(3));
        const auto& vertex  = mask.vertex_arrays[usize()];
        const auto& primary = main.vertex_arrays[usize()];
        const auto  uv =
            vertex.AttributeOffset(owe::VAttr::TexCoord.name).unwrap() / usize(sizeof(float));
        EXPECT_FLOAT_EQ(vertex.Data()[uv.to_primitive()], 0.5f * scale[usize()]);
        EXPECT_FLOAT_EQ(vertex.Data()[uv.to_primitive() + 1], 0.75f * scale[usize(1)]);
        EXPECT_FLOAT_EQ(vertex.Data()[uv.to_primitive()], primary.Data()[uv.to_primitive()]);
        EXPECT_FLOAT_EQ(vertex.Data()[uv.to_primitive() + 1],
                        primary.Data()[uv.to_primitive() + 1]);
    }
}

TEST(MdlMesh, FindsMeshByNormalizedMaterialReference) {
    owe::Mdl mdl;
    mdl.meshes.push(owe::Mdl::Mesh {});
    mdl.meshes.push(owe::Mdl::Mesh {});
    mdl.meshes[usize()].mat_json_files.push(String::make("materials/main.json"_str));
    mdl.meshes[usize(1)].mat_json_files.push(String::make("overlay"_str));

    auto main = owe::MdlParser::FindMeshByMaterial(mdl, "materials/main"_str);
    ASSERT_TRUE(main.is_some());
    EXPECT_EQ(*main, usize());

    auto overlay = owe::MdlParser::FindMeshByMaterial(mdl, "materials/overlay.json"_str);
    ASSERT_TRUE(overlay.is_some());
    EXPECT_EQ(*overlay, usize(1));
    EXPECT_TRUE(owe::MdlParser::FindMeshByMaterial(mdl, "missing"_str).is_none());
}

TEST(MdlMesh, Mdlv23LargeStaticMeshUsesUint32GlobalIndices) {
    const std::filesystem::path pkg_path =
        std::filesystem::path(WAYWALLEN_WORKSHOP_DIR) / "3557068717" / "scene.pkg";
    if (! std::filesystem::exists(pkg_path)) {
        GTEST_SKIP() << "workshop 3557068717 is not available";
    }

    owe::fs::VFS vfs;
    auto         assets_fs = owe::fs::make_physical_fs(
        owe::fs::Path(rstd::cppstd::as_str(WAYWALLEN_ASSETS_DIR).unwrap()));
    if (assets_fs.is_ok()) {
        ASSERT_TRUE(vfs.mount("/assets"_str, std::move(assets_fs).unwrap_unchecked()).is_ok());
    }
    auto pkg_fs =
        owe::fs::WPPkgFs::open(owe::fs::Path(rstd::cppstd::as_str(pkg_path.string()).unwrap()));
    ASSERT_TRUE(pkg_fs.is_ok());
    ASSERT_TRUE(vfs.mount("/assets"_str, pkg_fs->mount_handle()).is_ok());

    owe::Mdl mdl;
    ASSERT_TRUE(owe::MdlParser::Parse("models/球体01/球体01.mdl"_str, vfs, mdl));
    ASSERT_FALSE(mdl.meshes.is_empty());

    const auto& mesh = mdl.meshes[usize()];
    ASSERT_EQ(mdl.header.mdlv, 23);
    ASSERT_EQ(mesh.positions.len(), usize(520192));
    ASSERT_EQ(mesh.texcoords.len(), mesh.positions.len());
    ASSERT_EQ(mesh.indices.len(), usize(260096));
    ASSERT_LT(MaxMeshIndex(mesh), mesh.positions.len().to_primitive());
    EXPECT_EQ(mesh.indices.first().unwrap().get(), (array<std::uint32_t, 3> { 0u, 1u, 2u }));
    EXPECT_EQ(mesh.indices[usize(1)], (array<std::uint32_t, 3> { 0u, 2u, 3u }));
    EXPECT_EQ(mesh.indices.last().unwrap().get(),
              (array<std::uint32_t, 3> { 520188u, 520190u, 520191u }));
    EXPECT_EQ(CountUvSeamTriangles(mesh), 0u);

    owe::SceneMesh::Submesh submesh;
    owe::MdlParser::GenMeshFromMdl(submesh, mesh);
    ASSERT_EQ(submesh.vertex_arrays.len().to_primitive(), 1u);
    ASSERT_EQ(submesh.index_arrays.len().to_primitive(), 1u);
    EXPECT_TRUE(submesh.draw_ranges.is_empty());

    const auto& index_array = submesh.index_arrays[usize(usize())];
    ASSERT_EQ(index_array.DataCount(), rstd::usize(780288));
    EXPECT_EQ(index_array.Data()[0], 0u);
    EXPECT_EQ(index_array.Data()[1], 1u);
    EXPECT_EQ(index_array.Data()[2], 2u);
    EXPECT_EQ(index_array.Data()[780285], 520188u);
    EXPECT_EQ(index_array.Data()[780286], 520190u);
    EXPECT_EQ(index_array.Data()[780287], 520191u);
}

TEST(MdlMesh, Mdlv23ReadsPerMeshMaterialSkins) {
    const std::filesystem::path pkg_path =
        std::filesystem::path(WAYWALLEN_WORKSHOP_DIR) / "1979606285" / "scene.pkg";
    if (! std::filesystem::exists(pkg_path)) {
        GTEST_SKIP() << "workshop 1979606285 is not available";
    }

    owe::fs::VFS vfs;
    auto         assets_fs = owe::fs::make_physical_fs(
        owe::fs::Path(rstd::cppstd::as_str(WAYWALLEN_ASSETS_DIR).unwrap()));
    if (assets_fs.is_ok()) {
        ASSERT_TRUE(vfs.mount("/assets"_str, std::move(assets_fs).unwrap_unchecked()).is_ok());
    }
    auto pkg_fs =
        owe::fs::WPPkgFs::open(owe::fs::Path(rstd::cppstd::as_str(pkg_path.string()).unwrap()));
    ASSERT_TRUE(pkg_fs.is_ok());
    ASSERT_TRUE(vfs.mount("/assets"_str, pkg_fs->mount_handle()).is_ok());

    owe::Mdl mdl;
    ASSERT_TRUE(owe::MdlParser::Parse("models/prism/prism.mdl"_str, vfs, mdl));
    ASSERT_EQ(mdl.header.mdlv, 23);
    ASSERT_EQ(mdl.header.skin_count, 2u);
    ASSERT_EQ(mdl.header.mesh_count, 1u);
    ASSERT_EQ(mdl.meshes.len(), usize(1));

    const auto& mesh = mdl.meshes[usize()];
    ASSERT_EQ(mesh.mat_json_files.len(), usize(2));
    EXPECT_EQ(mesh.mat_json_files.first().unwrap()->as_str(), "materials/prism/prism.json"_str);
    EXPECT_EQ(mesh.mat_json_files[usize(1)].as_str(), "materials/prism/prism_main.json"_str);
    EXPECT_EQ(mesh.positions.len(), usize(60));
    EXPECT_EQ(mesh.indices.len(), usize(32));
}

TEST(MdlPuppet, Mdlv23ReadsMultiCurveMorphEvents) {
    const std::filesystem::path pkg_path =
        std::filesystem::path(WAYWALLEN_WORKSHOP_DIR) / "3686252018" / "scene.pkg";
    if (! std::filesystem::exists(pkg_path)) {
        GTEST_SKIP() << "workshop 3686252018 is not available";
    }

    owe::fs::VFS vfs;
    auto         assets_fs = owe::fs::make_physical_fs(
        owe::fs::Path(rstd::cppstd::as_str(WAYWALLEN_ASSETS_DIR).unwrap()));
    if (assets_fs.is_ok()) {
        ASSERT_TRUE(vfs.mount("/assets"_str, std::move(assets_fs).unwrap_unchecked()).is_ok());
    }
    auto pkg_fs =
        owe::fs::WPPkgFs::open(owe::fs::Path(rstd::cppstd::as_str(pkg_path.string()).unwrap()));
    ASSERT_TRUE(pkg_fs.is_ok());
    ASSERT_TRUE(vfs.mount("/assets"_str, pkg_fs->mount_handle()).is_ok());

    owe::Mdl mdl;
    ASSERT_TRUE(owe::MdlParser::Parse("models/sheet_puppet.mdl"_str, vfs, mdl));
    ASSERT_EQ(mdl.mdla, 6);
    ASSERT_TRUE(mdl.puppet.is_some());

    const auto& anims = (*mdl.puppet)->anims;
    ASSERT_EQ(anims.len(), usize(17));
    const auto& left_eye = anims[usize()];
    ASSERT_EQ(left_eye.name.as_str(), "Left eye"_str);
    ASSERT_EQ(left_eye.v4_events.len(), usize(1));

    const auto& event = left_eye.v4_events.first().unwrap().get();
    EXPECT_EQ(event.flags, 0);
    ASSERT_EQ(event.curves.len(), usize(6));
    for (usize i {}; i < event.curves.len(); ++i) {
        const auto& curve = event.curves[i];
        EXPECT_EQ(curve.id, i.to_primitive());
        ASSERT_EQ(curve.values.len(), usize(211));
        EXPECT_FLOAT_EQ(curve.values.first().unwrap().get(), 1.0f);
    }

    // the sheet's blend shapes: six, moving 179 vertices (its blink is shape 1457), and each
    // animation's weight curves come with the same scale
    ASSERT_EQ(mdl.meshes.len(), usize(1));
    const auto& sheet = mdl.meshes[usize()];
    EXPECT_FLOAT_EQ(sheet.morph_scale, event.time);
    EXPECT_EQ(sheet.morph_vertex_count, 179u);
    ASSERT_EQ(sheet.morph_shapes.len(), event.curves.len());
    EXPECT_EQ(sheet.morph_shapes[usize(2)].id, 1457u);
    EXPECT_EQ(sheet.morph_shapes[usize(2)].name.as_str(), "Shape 1457"_str);
    EXPECT_EQ(sheet.morph_shapes[usize(2)].offsets.len(), usize(179));
    EXPECT_EQ(sheet.morph_shapes[usize(2)].alpha.len(), usize(179));
}


// Wallpaper Engine's December 2026 editor saves models as MDLV0026: after the meshes come eight
// bytes (zero in every model seen) before the skeleton (MDLS) or the end, and the animations are
// MDLA0007. Ocarina of Time's characters were saved again so.
TEST(MdlPuppet, Mdlv26ReadsTheSkeletonAndAnimations) {
    const std::filesystem::path pkg_path =
        std::filesystem::path(WAYWALLEN_WORKSHOP_DIR) / "3737268876" / "scene.pkg";
    if (! std::filesystem::exists(pkg_path)) {
        GTEST_SKIP() << "workshop 3737268876 is not available";
    }

    owe::fs::VFS vfs;
    auto         assets_fs = owe::fs::make_physical_fs(
        owe::fs::Path(rstd::cppstd::as_str(WAYWALLEN_ASSETS_DIR).unwrap()));
    if (assets_fs.is_ok()) {
        ASSERT_TRUE(vfs.mount("/assets"_str, std::move(assets_fs).unwrap_unchecked()).is_ok());
    }
    auto pkg_fs =
        owe::fs::WPPkgFs::open(owe::fs::Path(rstd::cppstd::as_str(pkg_path.string()).unwrap()));
    ASSERT_TRUE(pkg_fs.is_ok());
    ASSERT_TRUE(vfs.mount("/assets"_str, pkg_fs->mount_handle()).is_ok());

    owe::Mdl mdl;
    ASSERT_TRUE(owe::MdlParser::Parse("models/link_child/link_child.mdl"_str, vfs, mdl));
    if (mdl.header.mdlv != 26) GTEST_SKIP() << "workshop 3737268876 has mdlv " << mdl.header.mdlv;
    EXPECT_EQ(mdl.header.mesh_count, 13u);
    ASSERT_EQ(mdl.meshes.len(), usize(13));
    EXPECT_EQ(mdl.mdls, 4);
    ASSERT_TRUE(mdl.puppet.is_some());
    EXPECT_EQ((*mdl.puppet)->bones.len(), usize(31));
    // MDLA0007: each animation's scalar curves flag (as MDLA0006), and twelve more bytes before
    // the block's final padding
    EXPECT_EQ(mdl.mdla, 7);
    const auto& anims = (*mdl.puppet)->anims;
    ASSERT_EQ(anims.len(), usize(5));
    EXPECT_EQ(anims.first().unwrap()->name.as_str(), "Link Child_arm|glance_bone"_str);
    EXPECT_EQ(anims[usize(3)].name.as_str(), "Link Child_arm|surprise_bone"_str);
    // a clip made in the editor from another one, with two events
    EXPECT_EQ(anims.last().unwrap()->name.as_str(), "Glance"_str);
    EXPECT_EQ(anims.last().unwrap()->events.len(), usize(2));
    for (const auto& anim : anims) EXPECT_EQ(anim.bone_tracks.len(), usize(31));
}
TEST(MdlMesh, BlockVersionsUseBoundedDecimalPrefixes) {
    struct Case {
        ref<str>    text;
        Option<int> version;
    };
    const Case cases[] = {
        { "0000"_str, Some(0) },
        { "0001"_str, Some(1) },
        { "9999"_str, Some(9999) },
        { " +2x"_str, Some(2) },
        { "-1xx"_str, Some(-1) },
        { "\v3\0x"_str, Some(3) },
        { "xxxx"_str, None() },
        { " +xx"_str, None() },
        { "\0"
          "123"_str,
          None() },
        { "    "_str, None() },
    };
    auto         temporary = rstd::fs::TempDir::make("owe-mdl-version"_str).unwrap();
    auto         root      = rstd::path::PathBuf::from(temporary.path().as_os_str().to_os_string());
    owe::fs::VFS vfs;
    auto         mount = owe::fs::make_physical_fs(temporary.path());
    ASSERT_TRUE(mount.is_ok());
    ASSERT_TRUE(vfs.mount("/assets"_str, rstd::move(mount).unwrap()).is_ok());
    for (auto block : { "MDLA"_str, "MDMP"_str, "MDLE"_str }) {
        for (const auto& test : cases) {
            Vec<u8> bytes;
            auto    append = [&](ref<str> text) {
                for (auto byte : text.as_bytes()) bytes.push(rstd::move(byte));
            };
            auto append_u32 = [&](unsigned value) {
                for (unsigned shift = 0; shift < 32; shift += 8)
                    bytes.push(u8((value >> shift) & 255));
            };
            append("MDLV0014\0"_str);
            append_u32(0);
            append_u32(1);
            append_u32(0);
            append("MDLS0001\0"_str);
            append_u32(38);
            append_u32(0);
            append(block);
            append(test.text);
            bytes.push(u8());
            if (block != "MDLA"_str || test.version != Some(0)) {
                append_u32(static_cast<unsigned>(bytes.len().to_primitive()) +
                           (block == "MDMP"_str ? 4u : 8u));
                if (block != "MDMP"_str) append_u32(0);
            }
            bytes.push(u8());
            ASSERT_TRUE(
                rstd::fs::write(root.join("test.mdl"_str).as_path(), bytes.as_slice()).is_ok());
            owe::Mdl   mdl;
            const bool parsed = owe::MdlParser::Parse("test.mdl"_str, vfs, mdl);
            EXPECT_EQ(parsed, test.version.is_some());
            if (test.version.is_some()) {
                EXPECT_EQ(block == "MDLA"_str   ? mdl.mdla
                          : block == "MDMP"_str ? mdl.mdmp
                                                : mdl.mdle,
                          *test.version);
            }
        }
    }
}

// Vertex flag 0x10000 makes the position four floats (as wallpaper64.exe sizes the vertex: 16
// bytes for it, 12 for 0x1). The fourth is the vertex's blend shape (morph) index; the normal and
// texture coordinates come after it.
TEST(MdlMesh, FourFloatPositionsKeepTheirMorphIndex) {
    auto    temporary = rstd::fs::TempDir::make("owe-mdl-position4"_str).unwrap();
    auto    root      = rstd::path::PathBuf::from(temporary.path().as_os_str().to_os_string());
    Vec<u8> bytes;
    auto    append = [&](ref<str> text) {
        for (auto byte : text.as_bytes()) bytes.push(rstd::move(byte));
    };
    auto put = [&](auto value) {
        const auto* raw = reinterpret_cast<const unsigned char*>(&value);
        for (usize i {}; i < usize(sizeof value); ++i) bytes.push(u8(raw[i.to_primitive()]));
    };
    const std::uint32_t flag = 0x10000 | 0x2 | 0x8;
    append("MDLV0017\0"_str);
    put(std::int32_t(flag));
    put(std::int32_t(1));
    put(std::uint32_t(1));
    append("materials/a.json\0"_str);
    put(std::int32_t(0));
    for (float bound : { 0.0f, 0.0f, 0.0f, 1.0f, 1.0f, 0.0f }) put(bound);
    put(flag);
    // position (x, y, z, morph index), normal, uv
    const float vertices[3][9] = {
        { 1, 2, 3, 0, 0, 0, 1, 0.25f, 0.5f },
        { 4, 5, 6, 7, 0, 0, 1, 0.75f, 0.5f },
        { 7, 8, 9, 2, 0, 0, 1, 0.5f, 1.0f },
    };
    put(std::uint32_t(sizeof vertices));
    for (const auto& vertex : vertices)
        for (float value : vertex) put(value);
    put(std::uint32_t(6));
    for (std::uint16_t index : { 0, 1, 2 }) put(index);
    ASSERT_TRUE(rstd::fs::write(root.join("p4.mdl"_str).as_path(), bytes.as_slice()).is_ok());
    owe::fs::VFS vfs;
    auto         mount = owe::fs::make_physical_fs(temporary.path());
    ASSERT_TRUE(mount.is_ok());
    ASSERT_TRUE(vfs.mount("/assets"_str, rstd::move(mount).unwrap()).is_ok());
    owe::Mdl mdl;
    ASSERT_TRUE(owe::MdlParser::Parse("p4.mdl"_str, vfs, mdl));
    ASSERT_EQ(mdl.meshes.len(), usize(1));
    const auto& mesh = mdl.meshes[usize()];
    ASSERT_EQ(mesh.positions.len(), usize(3));
    EXPECT_FLOAT_EQ(mesh.positions[usize(1)][usize(0)], 4.0f);
    EXPECT_FLOAT_EQ(mesh.positions[usize(1)][usize(2)], 6.0f);
    ASSERT_EQ(mesh.morph_indices.len(), usize(3));
    EXPECT_FLOAT_EQ(mesh.morph_indices[usize(0)], 0.0f);
    EXPECT_FLOAT_EQ(mesh.morph_indices[usize(1)], 7.0f);
    ASSERT_EQ(mesh.normals.len(), usize(3));
    EXPECT_FLOAT_EQ(mesh.normals[usize(1)][usize(2)], 1.0f);
    EXPECT_FLOAT_EQ(mesh.normals[usize(1)][usize(0)], 0.0f);
    EXPECT_FLOAT_EQ(mesh.texcoords[usize(1)][usize(0)], 0.75f);
}

// Wallpaper Engine 2.9's vertex flag 0x8000000 is a_Color4u: four bytes after the texture
// coordinates (wallpaper64.exe's attribute table: the name, the flag, the size 4 and a float4 in the
// shader), which generic4, billboard4 and foliage4 read with VERTEXCOLOR.
TEST(MdlMesh, ByteVertexColorsBecomeTheColor4uAttribute) {
    auto    temporary = rstd::fs::TempDir::make("owe-mdl-color4u"_str).unwrap();
    auto    root      = rstd::path::PathBuf::from(temporary.path().as_os_str().to_os_string());
    Vec<u8> bytes;
    auto    append = [&](ref<str> text) {
        for (auto byte : text.as_bytes()) bytes.push(rstd::move(byte));
    };
    auto put = [&](auto value) {
        const auto* raw = reinterpret_cast<const unsigned char*>(&value);
        for (usize i {}; i < usize(sizeof value); ++i) bytes.push(u8(raw[i.to_primitive()]));
    };
    const std::uint32_t flag = 0x8000000 | 0x2 | 0x8;
    append("MDLV0017\0"_str);
    put(std::int32_t(flag));
    put(std::int32_t(1));
    put(std::uint32_t(1));
    append("materials/a.json\0"_str);
    put(std::int32_t(0));
    for (float bound : { 0.0f, 0.0f, 0.0f, 1.0f, 1.0f, 0.0f }) put(bound);
    put(flag);
    // position, normal, uv, then the colour's four bytes (r, g, b, a)
    const float                 vertices[3][8] = {
        { 1, 2, 3, 0, 0, 1, 0.25f, 0.5f },
        { 4, 5, 6, 0, 0, 1, 0.75f, 0.5f },
        { 7, 8, 9, 0, 0, 1, 0.5f, 1.0f },
    };
    const std::uint8_t colors[3][4] = { { 255, 0, 0, 255 }, { 0, 128, 0, 64 }, { 10, 20, 30, 0 } };
    put(std::uint32_t(3 * (sizeof vertices[0] + 4)));
    for (int v = 0; v < 3; ++v) {
        for (float value : vertices[v]) put(value);
        for (std::uint8_t value : colors[v]) put(value);
    }
    put(std::uint32_t(6));
    for (std::uint16_t index : { 0, 1, 2 }) put(index);
    ASSERT_TRUE(rstd::fs::write(root.join("c4.mdl"_str).as_path(), bytes.as_slice()).is_ok());
    owe::fs::VFS vfs;
    auto         mount = owe::fs::make_physical_fs(temporary.path());
    ASSERT_TRUE(mount.is_ok());
    ASSERT_TRUE(vfs.mount("/assets"_str, rstd::move(mount).unwrap()).is_ok());
    owe::Mdl mdl;
    ASSERT_TRUE(owe::MdlParser::Parse("c4.mdl"_str, vfs, mdl));
    ASSERT_EQ(mdl.meshes.len(), usize(1));
    const auto& mesh = mdl.meshes[usize()];
    ASSERT_EQ(mesh.positions.len(), usize(3));
    // the other attributes keep their place around the colour
    EXPECT_FLOAT_EQ(mesh.positions[usize(2)][usize(0)], 7.0f);
    EXPECT_FLOAT_EQ(mesh.normals[usize(1)][usize(2)], 1.0f);
    EXPECT_FLOAT_EQ(mesh.texcoords[usize(1)][usize(0)], 0.75f);

    owe::SceneMesh::Submesh submesh;
    owe::MdlParser::GenMeshFromMdl(submesh, mesh);
    const auto& array  = submesh.vertex_arrays[usize()];
    auto        offset = array.AttributeOffset(owe::VAttr::Color4u.name);
    ASSERT_TRUE(offset.is_some());
    const auto base = (offset.unwrap() / usize(sizeof(float))).to_primitive();
    size_t     stride = 0;
    for (auto& attribute : array.Attributes())
        stride += owe::SceneVertexArray::RealAttributeSize(attribute).to_primitive();
    for (int v = 0; v < 3; ++v) {
        for (int c = 0; c < 4; ++c)
            EXPECT_NEAR(array.Data()[v * stride + base + c], colors[v][c] / 255.0f, 1e-6f)
                << "vertex " << v << " component " << c;
    }
}

// The MDMP section holds each mesh's blend shapes (as wallpaper64.exe's MDL loader reads it): a
// shape count, the offsets' scale and how many vertices they move, then each shape's id, name and
// length-prefixed offsets (three int16 a vertex, over 32767), and the blocks the mesh's flag_a
// names (0x1000: an int16 alpha a vertex).
TEST(MdlMesh, BlendShapesAreReadPerMesh) {
    auto    temporary = rstd::fs::TempDir::make("owe-mdl-mdmp"_str).unwrap();
    auto    root      = rstd::path::PathBuf::from(temporary.path().as_os_str().to_os_string());
    Vec<u8> bytes;
    auto    append = [&](ref<str> text) {
        for (auto byte : text.as_bytes()) bytes.push(rstd::move(byte));
    };
    auto put = [&](auto value) {
        const auto* raw = reinterpret_cast<const unsigned char*>(&value);
        for (usize i {}; i < usize(sizeof value); ++i) bytes.push(u8(raw[i.to_primitive()]));
    };
    const std::uint32_t flag = 0x10000 | 0x8;
    append("MDLV0017\0"_str);
    put(std::int32_t(flag));
    put(std::int32_t(1));
    put(std::uint32_t(1));
    append("materials/a.json\0"_str);
    put(std::uint32_t(0x1000)); // flag_a: the shapes have an alpha
    for (float bound : { 0.0f, 0.0f, 0.0f, 1.0f, 1.0f, 0.0f }) put(bound);
    put(flag);
    const float vertices[3][6] = { { 0, 0, 0, 0, 0, 0 },
                                   { 1, 0, 0, 1, 1, 0 },
                                   { 0, 1, 0, 2, 0, 1 } };
    put(std::uint32_t(sizeof vertices));
    for (const auto& vertex : vertices)
        for (float value : vertex) put(value);
    put(std::uint32_t(6));
    for (std::uint16_t index : { 0, 1, 2 }) put(index);

    append("MDMP0001\0"_str);
    const usize end_at = bytes.len();
    put(std::uint32_t(0));
    put(std::uint16_t(1));
    put(10.0f);
    put(std::uint32_t(2));
    put(std::uint32_t(7));
    put(std::uint32_t(0));
    append("Shape 7\0"_str);
    put(std::uint32_t(12));
    for (std::int16_t value : { 100, -200, 300, 0, 0, 32767 }) put(value);
    put(std::uint32_t(4));
    for (std::int16_t value : { 32767, 16384 }) put(value);
    const auto end = static_cast<std::uint32_t>(bytes.len().to_primitive());
    for (usize i {}; i < usize(4); ++i)
        bytes[end_at + i] = u8((end >> (8 * i.to_primitive())) & 255);

    ASSERT_TRUE(rstd::fs::write(root.join("shapes.mdl"_str).as_path(), bytes.as_slice()).is_ok());
    owe::fs::VFS vfs;
    auto         mount = owe::fs::make_physical_fs(temporary.path());
    ASSERT_TRUE(mount.is_ok());
    ASSERT_TRUE(vfs.mount("/assets"_str, rstd::move(mount).unwrap()).is_ok());
    owe::Mdl mdl;
    ASSERT_TRUE(owe::MdlParser::Parse("shapes.mdl"_str, vfs, mdl));
    ASSERT_EQ(mdl.meshes.len(), usize(1));
    const auto& mesh = mdl.meshes[usize()];
    EXPECT_FLOAT_EQ(mesh.morph_scale, 10.0f);
    EXPECT_EQ(mesh.morph_vertex_count, 2u);
    ASSERT_EQ(mesh.morph_shapes.len(), usize(1));
    const auto& shape = mesh.morph_shapes[usize()];
    EXPECT_EQ(shape.id, 7u);
    EXPECT_EQ(shape.name.as_str(), "Shape 7"_str);
    ASSERT_EQ(shape.offsets.len(), usize(2));
    EXPECT_EQ(shape.offsets[usize()][usize(1)], -200);
    EXPECT_EQ(shape.offsets[usize(1)][usize(2)], 32767);
    ASSERT_EQ(shape.alpha.len(), usize(2));
    EXPECT_EQ(shape.alpha[usize(1)], 16384);
}

// The shapes move the vertices whose morph index is set, by scale x weight x offset / 32767.
TEST(MdlMesh, BlendShapesMoveTheirVertices) {
    owe::Mdl::Mesh mesh;
    for (float x : { 0.0f, 1.0f, 2.0f }) mesh.positions.push(array<float, 3> { x, 0.0f, 0.0f });
    for (float index : { 0.0f, 2.0f, 1.0f }) mesh.morph_indices.push(float(index));
    mesh.flag_a             = 0x1000;
    mesh.morph_scale        = 10.0f;
    mesh.morph_vertex_count = 2;
    for (int shape = 0; shape < 2; ++shape) {
        auto& entry = mesh.morph_shapes.emplace_back();
        entry.offsets.push(
            array<rstd::int16_t, 3> { rstd::int16_t(32767), rstd::int16_t(0), rstd::int16_t(0) });
        entry.offsets.push(array<rstd::int16_t, 3> {
            rstd::int16_t(0), rstd::int16_t(shape == 0 ? -32767 : 0), rstd::int16_t(0) });
    }
    auto morph = owe::MdlParser::MakeMorph(mesh, { 100.0f, 0.0f, 0.0f });
    ASSERT_TRUE(morph.is_some());
    const float weights[] = { 0.5f, 0.25f };
    const auto  moved =
        owe::MdlParser::MorphPositions(**morph, slice<float>::from_raw_parts(weights, usize(2)));
    ASSERT_EQ(moved.len(), usize(9));
    EXPECT_FLOAT_EQ(moved[usize(0)], 100.0f); // not morphed
    // index 2: the shapes' second offsets
    EXPECT_FLOAT_EQ(moved[usize(3)], 101.0f);
    EXPECT_FLOAT_EQ(moved[usize(4)], -5.0f);
    // index 1: their first ones, 10 x (0.5 + 0.25)
    EXPECT_FLOAT_EQ(moved[usize(6)], 109.5f);
    EXPECT_FALSE(owe::MdlParser::MakeMorph(owe::Mdl::Mesh {}, {}).is_some());
}

// genericimage4's MORPHING: each shape multiplies a morphed vertex's alpha by
// alpha x weight + (1 - weight), the alpha over 32767; vertices without a morph index keep 1.
TEST(MdlMesh, BlendShapesMultiplyTheirVertexAlpha) {
    owe::Mdl::Mesh mesh;
    for (float x : { 0.0f, 1.0f, 2.0f }) mesh.positions.push(array<float, 3> { x, 0.0f, 0.0f });
    for (float index : { 0.0f, 1.0f, 2.0f }) mesh.morph_indices.push(float(index));
    mesh.flag_a                      = 0x1000;
    mesh.morph_scale                 = 10.0f;
    mesh.morph_vertex_count          = 2;
    const rstd::int16_t alphas[2][2] = { { 0, 16384 }, { 32767, 0 } };
    for (const auto& shape_alpha : alphas) {
        auto& shape = mesh.morph_shapes.emplace_back();
        for (int vertex = 0; vertex < 2; ++vertex) {
            shape.offsets.push(array<rstd::int16_t, 3> {});
            shape.alpha.push(rstd::int16_t(shape_alpha[vertex]));
        }
    }
    auto morph = owe::MdlParser::MakeMorph(mesh, {});
    ASSERT_TRUE(morph.is_some());
    const float weights[] = { 1.0f, 0.5f };
    const auto  alpha =
        owe::MdlParser::MorphAlpha(**morph, slice<float>::from_raw_parts(weights, usize(2)));
    ASSERT_EQ(alpha.len(), usize(3));
    EXPECT_FLOAT_EQ(alpha[usize(0)], 1.0f);
    EXPECT_FLOAT_EQ(alpha[usize(1)], 0.0f);                          // 0 x (1 x 0.5 + 0.5)
    EXPECT_NEAR(alpha[usize(2)], 16384.0f / 32767.0f * 0.5f, 1e-6f); // 0.5 x (0 x 0.5 + 0.5)
    const float none[] = { 0.0f, 0.0f };
    for (float value :
         owe::MdlParser::MorphAlpha(**morph, slice<float>::from_raw_parts(none, usize(2))))
        EXPECT_FLOAT_EQ(value, 1.0f);
}

// wallpaper64.exe fills the morph texture only for a mesh whose flag_a has 0x1000 (the editor
// always sets it): without it the shapes' texels stay zero, so they move nothing and their weight
// fades the vertices out (alpha 0) - as the puppet-morph-alpha probe shows.
TEST(MdlMesh, BlendShapesWithoutTheAlphaFlagOnlyFade) {
    owe::Mdl::Mesh mesh;
    for (float x : { 0.0f, 1.0f }) mesh.positions.push(array<float, 3> { x, 0.0f, 0.0f });
    for (float index : { 0.0f, 1.0f }) mesh.morph_indices.push(float(index));
    mesh.flag_a             = 0;
    mesh.morph_scale        = 10.0f;
    mesh.morph_vertex_count = 1;
    auto& shape             = mesh.morph_shapes.emplace_back();
    shape.offsets.push(
        array<rstd::int16_t, 3> { rstd::int16_t(0), rstd::int16_t(32767), rstd::int16_t(0) });
    auto morph = owe::MdlParser::MakeMorph(mesh, {});
    ASSERT_TRUE(morph.is_some());
    const float weights[] = { 0.75f };
    const auto  weight    = slice<float>::from_raw_parts(weights, usize(1));
    const auto  moved     = owe::MdlParser::MorphPositions(**morph, weight);
    ASSERT_EQ(moved.len(), usize(6));
    EXPECT_FLOAT_EQ(moved[usize(4)], 0.0f);
    const auto alpha = owe::MdlParser::MorphAlpha(**morph, weight);
    EXPECT_FLOAT_EQ(alpha[usize(0)], 1.0f);
    EXPECT_FLOAT_EQ(alpha[usize(1)], 0.25f);
}

// A mesh with blend shapes gets a vertex colour, white and opaque until the shapes' alpha is
// applied, and its material the VERTEXCOLOR combo that multiplies it in.
TEST(MdlMesh, BlendShapeMeshesCarryAVertexColour) {
    owe::Mdl::Mesh mesh;
    for (float x : { 0.0f, 1.0f }) mesh.positions.push(array<float, 3> { x, 0.0f, 0.0f });
    mesh.indices.push(array<uint32_t, 3> { 0u, 1u, 0u });
    {
        owe::SceneMesh::Submesh plain;
        owe::MdlParser::GenMeshFromMdl(plain, mesh);
        EXPECT_TRUE(plain.vertex_arrays[usize()].AttributeOffset(owe::VAttr::Color.name).is_none());
        owe::wpscene::Material material;
        owe::MdlParser::AddMorphMatInfo(material, mesh);
        EXPECT_TRUE(material.combos.get("VERTEXCOLOR"_str).is_none());
    }
    for (float index : { 1.0f, 0.0f }) mesh.morph_indices.push(float(index));
    mesh.flag_a             = 0x1000;
    mesh.morph_scale        = 1.0f;
    mesh.morph_vertex_count = 1;
    auto& shape             = mesh.morph_shapes.emplace_back();
    shape.offsets.push(array<rstd::int16_t, 3> {});
    shape.alpha.push(rstd::int16_t(0));

    owe::SceneMesh::Submesh submesh;
    owe::MdlParser::GenMeshFromMdl(submesh, mesh);
    const auto& vertices = submesh.vertex_arrays[usize()];
    const auto  color    = vertices.AttributeOffset(owe::VAttr::Color.name);
    ASSERT_TRUE(color.is_some());
    const auto offset = *color / usize(sizeof(float));
    for (usize vertex {}; vertex < usize(2); ++vertex)
        for (usize component {}; component < usize(4); ++component)
            EXPECT_FLOAT_EQ(
                vertices.Data()[(vertex * vertices.OneSize() + offset + component).to_primitive()],
                1.0f);
    owe::wpscene::Material material;
    owe::MdlParser::AddMorphMatInfo(material, mesh);
    ASSERT_TRUE(material.combos.get("VERTEXCOLOR"_str).is_some());
    EXPECT_EQ(**material.combos.get("VERTEXCOLOR"_str), i32(1));
}

TEST(MdlMesh, NativeMaterialPathsShareResolutionAndPreserveDefaults) {
    auto temporary = rstd::fs::TempDir::make("owe-mdl-material"_str).unwrap();
    auto root      = rstd::path::PathBuf::from(temporary.path().as_os_str().to_os_string());
    ASSERT_TRUE(
        rstd::fs::write(
            root.join("main.json"_str).as_path(),
            R"({/* authored material */"passes":[{"shader":"genericimage","textures":["diffuse"]}]})"_bytes)
            .is_ok());
    owe::fs::VFS vfs;
    auto         mount = owe::fs::make_physical_fs(temporary.path());
    ASSERT_TRUE(mount.is_ok());
    ASSERT_TRUE(vfs.mount("/assets/materials"_str, rstd::move(mount).unwrap()).is_ok());
    auto short_ref = owe::MdlParser::ParseMaterial("main"_str, vfs);
    auto full_ref  = owe::MdlParser::ParseMaterial("materials/main.json"_str, vfs);
    ASSERT_TRUE(short_ref.is_some());
    ASSERT_TRUE(full_ref.is_some());
    EXPECT_EQ(short_ref->shader, full_ref->shader);
    EXPECT_EQ(short_ref->shader, "genericimage"_str);
    EXPECT_EQ(short_ref->depthtest, "enabled"_str);
    EXPECT_EQ(short_ref->depthwrite, "enabled"_str);
    EXPECT_EQ(short_ref->cullmode, "back"_str);
    ASSERT_EQ(short_ref->textures.len(), usize(1));
    EXPECT_EQ(short_ref->textures[usize()], "diffuse"_str);
    EXPECT_TRUE(owe::MdlParser::ParseMaterial("missing"_str, vfs).is_none());
}

// LittleBigPlanet (3081593255) has animations of no length (a single frame); looping or mirroring
// one divided by its length of 0.
TEST(Puppet, AnimationsOfNoLengthHoldTheirOnlyFrame) {
    for (auto mode : { owe::Puppet::PlayMode::Loop, owe::Puppet::PlayMode::Mirror }) {
        auto  puppet     = Arc<owe::Puppet>::make();
        auto& bone       = puppet->bones.emplace_back();
        bone.local_bind  = Eigen::Affine3f::Identity();
        auto& animation  = puppet->anims.emplace_back();
        animation.id     = 1;
        animation.fps    = 30.0;
        animation.length = 0;
        animation.mode   = mode;
        auto& track      = animation.bone_tracks.emplace_back();
        track.frames.push(owe::Puppet::BoneFrame {
            .position = Eigen::Vector3f(7.0f, 0.0f, 0.0f),
            .angle    = Eigen::Vector3f::Zero(),
            .scale    = Eigen::Vector3f::Ones(),
        });
        puppet->prepared();

        owe::PuppetLayer                 layer(puppet.clone());
        owe::PuppetLayer::AnimationLayer authored { .id = 1 };
        layer.prepared(
            slice<owe::PuppetLayer::AnimationLayer>::from_raw_parts(&authored, usize(1)));
        for (double time : { 0.0, 0.5, 2.0 }) {
            EXPECT_FLOAT_EQ(layer.boneTransform(1, time)->translation().x(), 7.0f);
        }
    }
}

TEST(Puppet, BoneParentsUseBoneIndexNumbering) {
    auto puppet = Arc<owe::Puppet>::make();
    for (rstd::uint32_t parent : { owe::Puppet::NO_PARENT, 0u, 0u }) {
        auto& bone       = puppet->bones.emplace_back();
        bone.file_parent = parent;
        bone.bind_parent = parent;
        bone.anim_parent = parent;
    }
    puppet->prepared();
    owe::PuppetLayer layer(puppet.clone());

    const auto parents = layer.boneParents();
    ASSERT_EQ(parents.len(), usize(3));
    EXPECT_EQ(parents[usize(0)], 0u);
    EXPECT_EQ(parents[usize(1)], 1u);
    EXPECT_EQ(parents[usize(2)], 1u);
}

TEST(Puppet, LayerFindsAttachmentsByName) {
    auto  puppet     = Arc<owe::Puppet>::make();
    auto& bone       = puppet->bones.emplace_back();
    bone.local_bind  = Eigen::Affine3f(Eigen::Translation3f(0.0f, 10.0f, 0.0f));
    auto& attachment = puppet->attachments.emplace_back();
    attachment.name  = String::make("Head"_str);
    puppet->prepared();
    owe::PuppetLayer layer(puppet.clone());

    ASSERT_TRUE(layer.attachmentIndex("Head"_str).is_some());
    EXPECT_EQ(layer.attachmentIndex("Head"_str)->to_primitive(), 0u);
    EXPECT_TRUE(layer.attachmentIndex("missing"_str).is_none());
}

// Scripts' createAnimationLayer, playSingleAnimation and destroyAnimationLayer: the other layers
// keep their playbacks (scripts and the scene hold them), and a single play stops at its end
// whatever the animation's own mode.
TEST(Puppet, AnimationLayersCanBeAddedAndRemoved) {
    auto puppet                  = MakeReplacementPuppet();
    puppet->anims[usize(1)].mode = owe::Puppet::PlayMode::Loop;
    puppet->anims[usize(1)].name = String::make("wave"_str);
    owe::PuppetLayer                 layer(puppet.clone());
    owe::PuppetLayer::AnimationLayer authored { .id = 1, .layer_id = 42 };
    layer.prepared(slice<owe::PuppetLayer::AnimationLayer>::from_raw_parts(&authored, usize(1)));
    auto first = (*layer.AnimationPlayback(i32(42))).clone();
    first->SetFrame(0.5f);
    EXPECT_EQ(layer.AnimationIdNamed("wave"_str), Some(rstd::int32_t(2)));
    EXPECT_TRUE(layer.AnimationIdNamed("missing"_str).is_none());

    auto index = layer.AddAnimationLayer(
        owe::PuppetLayer::AnimationLayer { .id = 2, .name = String::make("Wave"_str) }, true);
    ASSERT_TRUE(index.is_some());
    auto added = layer.AnimationPlaybackAt(*index);
    ASSERT_TRUE(added.is_some());
    EXPECT_EQ((*layer.AnimationPlayback(i32(42))).as_ptr(), first.as_ptr());
    EXPECT_FLOAT_EQ(first->Sample().current, 0.5f);
    ASSERT_EQ(layer.AnimationPlaybacks().len(), usize(2));
    EXPECT_EQ((*added)->Name(), "Wave"_str);
    // the later replacement layer poses the bone: animation 2 at its frame 0
    EXPECT_FLOAT_EQ(layer.boneTransform(1, 0.0)->translation().x(), 30.0f);
    Vec<owe::SceneAnimationEvent> events;
    (*added)->Advance(0.0, events);
    (*added)->Advance(5.0, events);
    EXPECT_FALSE((*added)->IsPlaying());
    EXPECT_FALSE(
        layer.AddAnimationLayer(owe::PuppetLayer::AnimationLayer { .id = 9 }, false).is_some());

    EXPECT_TRUE(layer.RemoveAnimationLayer(**added));
    ASSERT_EQ(layer.AnimationPlaybacks().len(), usize(1));
    EXPECT_EQ(layer.AnimationPlaybacks()[usize()].as_ptr(), first.as_ptr());
    EXPECT_FLOAT_EQ(layer.boneTransform(1, 0.0)->translation().x(), 15.0f);
    EXPECT_FALSE(layer.RemoveAnimationLayer(**added));
}

// Wallpaper Engine rebuilds a bone's rest rotation when an animation layer is visible: the matrix's columns are normalised with
// the fast reciprocal square root (0x5f375a86 and one Newton step, which leaves them 0.9983 as long as they were unit), the
// quaternion is taken from that matrix (glm::quat_cast) and turned back into a matrix without normalising. A quarter turn
// comes out 0.17 % small and 0.0008 rad short, so Gun Girl's puppet is drawn about 1.5 px narrower with a layer at blend 0.
static auto MakeTurnedPuppet(float angle) -> Arc<owe::Puppet> {
    auto  puppet = Arc<owe::Puppet>::make();
    auto& bone   = puppet->bones.emplace_back();
    bone.local_bind.linear() = Eigen::AngleAxisf(angle, Eigen::Vector3f::UnitZ()).toRotationMatrix();
    auto& reference          = bone.animation_reference.insert(Eigen::Affine3f::Identity());
    reference.linear()       = bone.local_bind.linear();
    auto& animation          = puppet->anims.emplace_back();
    animation.id             = 1;
    animation.fps            = 1.0;
    animation.length         = 1;
    animation.mode           = owe::Puppet::PlayMode::Single;
    auto& track              = animation.bone_tracks.emplace_back();
    for (int frame : { 0, 1 }) {
        track.frames.push(owe::Puppet::BoneFrame {
            .position = Eigen::Vector3f::Zero(),
            .angle    = Eigen::Vector3f(0.0f, 0.0f, angle),
            .scale    = Eigen::Vector3f::Ones(),
        });
    }
    puppet->prepared();
    return puppet;
}

static auto BoneColumnScale(float angle, bool visible) -> Eigen::Vector2f {
    auto                             puppet = MakeTurnedPuppet(angle);
    owe::PuppetLayer                 layer(puppet.clone());
    owe::PuppetLayer::AnimationLayer authored {
        .id = 1, .blend = 0.0, .visible = visible, .additive = true,
    };
    layer.prepared(slice<owe::PuppetLayer::AnimationLayer>::from_raw_parts(&authored, usize(1)));
    const auto linear = layer.boneTransform(1, 0.0)->linear();
    // the bone's pose matrix: its column length and how far its angle is from the one the file gives
    return { linear.col(0).norm(), std::atan2(linear(1, 0), linear(0, 0)) - angle };
}

TEST(Puppet, VisibleLayerRebuildsRestRotationThroughFastReciprocalSqrt) {
    constexpr float half_turn = 1.5707964f;
    // layer hidden: the bind's own matrix, exact
    auto hidden = BoneColumnScale(half_turn, false);
    EXPECT_NEAR(hidden.x(), 1.0f, 1e-6f);
    EXPECT_NEAR(hidden.y(), 0.0f, 1e-6f);
    // layer visible at blend 0: Wallpaper Engine's rebuilt matrix (measured 0.17 % small on stripes in the VM)
    auto quarter = BoneColumnScale(half_turn, true);
    EXPECT_NEAR(quarter.x(), 0.99831f, 2e-5f);
    EXPECT_NEAR(quarter.y(), -0.000847f, 5e-5f);
    // the error grows with the angle: tiny at 0.1 rad, 0.064 % at 1 rad, 0.25 % at a half turn
    EXPECT_NEAR(BoneColumnScale(0.1f, true).x(), 0.99999f, 2e-5f);
    EXPECT_NEAR(BoneColumnScale(1.0f, true).x(), 0.99936f, 2e-5f);
    EXPECT_NEAR(BoneColumnScale(3.1415927f, true).x(), 0.99746f, 2e-5f);
    // no rotation, no error
    EXPECT_NEAR(BoneColumnScale(0.0f, true).x(), 1.0f, 1e-6f);
}
