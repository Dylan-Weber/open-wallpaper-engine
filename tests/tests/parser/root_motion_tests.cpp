#include <rstd/test/gtest.hpp>
#include <cmath>
#include <cstdint>

import eigen;
import rstd.cppstd;
import wescene.pkg.parse;
import wescene.scene;

using namespace rstd::prelude;
using namespace rstd::literals;

namespace
{

constexpr double kHalfPi = 1.5707963267948966;

// One bone and one two second animation (fps 1, frames 0, 1, 2) whose root bone (0) moves 10 along x
// and 4 along y a second and turns 90 degrees about y a second; `flags` choose what is root motion.
auto MakeWalker(std::uint32_t flags, int root_bone = 0, std::uint32_t mode_loop = 1)
    -> rstd::sync::Arc<owe::Puppet> {
    auto puppet = rstd::sync::Arc<owe::Puppet>::make();
    puppet->bones.emplace_back();
    auto& animation  = puppet->anims.emplace_back();
    animation.id     = 1;
    animation.fps    = 1.0;
    animation.length = 2;
    animation.flags  = flags;
    animation.mode   = mode_loop != 0 ? owe::Puppet::PlayMode::Loop : owe::Puppet::PlayMode::Single;
    if (root_bone >= 0) {
        auto& clip             = animation.source_clip.insert(owe::Puppet::AnimSourceClip {});
        clip.motion_root_bone = root_bone;
    }
    auto& track = animation.bone_tracks.emplace_back();
    for (int frame : { 0, 1, 2 }) {
        track.frames.push(owe::Puppet::BoneFrame {
            .position = Eigen::Vector3f(10.0f * frame, 4.0f * frame, 0.0f),
            .angle    = Eigen::Vector3f(0.0f, static_cast<float>(kHalfPi * frame), 0.0f),
            .scale    = Eigen::Vector3f::Ones(),
        });
    }
    puppet->prepared();
    return puppet;
}

struct Walker {
    rstd::sync::Arc<owe::Puppet> puppet;
    owe::PuppetLayer             layer;
    Walker(std::uint32_t flags, int root_bone = 0, double blend = 1.0)
        : puppet(MakeWalker(flags, root_bone)), layer(puppet.clone()) {
        owe::PuppetLayer::AnimationLayer authored { .id = 1, .blend = blend, .layer_id = 7 };
        layer.prepared(slice<owe::PuppetLayer::AnimationLayer>::from_raw_parts(&authored, usize(1)));
    }
    // the animation is at `frame` (seconds at fps 1) when the pose for `time` is made
    void At(double frame, double time) {
        (*layer.AnimationPlayback(i32(7)))->SetFrame(static_cast<float>(frame));
        (void)layer.Pose(time);
    }
};

} // namespace

TEST(RootMotion, TheFlaggedTranslationAxesOfTheRootBoneAreTheDelta) {
    Walker w(owe::kRootMotionTranslateX);
    w.At(0.5, 0.0);
    w.At(1.5, 1.0);
    const auto delta = w.layer.RootMotionDelta();
    EXPECT_NEAR(delta.translation.x(), 10.0f, 1e-4f);
    EXPECT_NEAR(delta.translation.y(), 0.0f, 1e-4f); // not flagged
    EXPECT_NEAR(delta.translation.z(), 0.0f, 1e-4f);
    EXPECT_NEAR(delta.yaw_degrees, 0.0f, 1e-4f);

    Walker both(owe::kRootMotionTranslateX | owe::kRootMotionTranslateY);
    both.At(0.0, 0.0);
    both.At(0.5, 0.5);
    EXPECT_NEAR(both.layer.RootMotionDelta().translation.x(), 5.0f, 1e-4f);
    EXPECT_NEAR(both.layer.RootMotionDelta().translation.y(), 2.0f, 1e-4f);
}

TEST(RootMotion, TheDeltaIsOfTheLastStepAndStartsAtZero) {
    Walker w(owe::kRootMotionTranslateX);
    w.At(0.5, 0.0);
    EXPECT_NEAR(w.layer.RootMotionDelta().translation.x(), 0.0f, 1e-6f); // no step yet
    w.At(1.0, 0.5);
    EXPECT_NEAR(w.layer.RootMotionDelta().translation.x(), 5.0f, 1e-4f);
    w.At(1.0, 0.75); // paused
    EXPECT_NEAR(w.layer.RootMotionDelta().translation.x(), 0.0f, 1e-6f);
}

TEST(RootMotion, ALoopWrapsAroundTheEndOfTheAnimation) {
    Walker w(owe::kRootMotionTranslateX);
    w.At(1.5, 0.0);
    w.At(0.5, 1.0); // 1.5 -> 2 (5), then 0 -> 0.5 (5)
    EXPECT_NEAR(w.layer.RootMotionDelta().translation.x(), 10.0f, 1e-4f);
}

TEST(RootMotion, AnAnimationWithoutFlagsOrARootBoneHasNone) {
    Walker unflagged(0);
    unflagged.At(0.0, 0.0);
    unflagged.At(1.0, 1.0);
    EXPECT_NEAR(unflagged.layer.RootMotionDelta().translation.x(), 0.0f, 1e-6f);
    Walker rootless(owe::kRootMotionTranslateX, -1);
    rootless.At(0.0, 0.0);
    rootless.At(1.0, 1.0);
    EXPECT_NEAR(rootless.layer.RootMotionDelta().translation.x(), 0.0f, 1e-6f);
}

TEST(RootMotion, TheYawIsTheRootsTurnAboutTheVerticalAxisInDegrees) {
    Walker w(owe::kRootMotionYaw);
    w.At(0.0, 0.0);
    w.At(1.0, 1.0);
    EXPECT_NEAR(std::fabs(w.layer.RootMotionDelta().yaw_degrees), 90.0f, 1e-2f);
    EXPECT_NEAR(w.layer.RootMotionDelta().translation.x(), 0.0f, 1e-6f);
}

TEST(RootMotion, TheLayersBlendScalesTheDelta) {
    Walker w(owe::kRootMotionTranslateX, 0, 0.5);
    w.At(0.0, 0.0);
    w.At(1.0, 1.0);
    EXPECT_NEAR(w.layer.RootMotionDelta().translation.x(), 5.0f, 1e-4f);
}

TEST(RootMotion, TheModelMovesByTheMotionTheAnimationTookOutOfItsPose) {
    Walker w(owe::kRootMotionTranslateX);
    w.At(0.0, 0.0);
    w.At(1.0, 1.0);
    // the root bone itself stays where the animation starts; the model has moved by its motion
    EXPECT_NEAR(w.layer.boneTransform(1, 1.0)->translation().x(), 10.0f, 1e-4f);
    w.At(1.5, 1.5);
    EXPECT_NEAR(w.layer.boneTransform(1, 1.5)->translation().x(), 15.0f, 1e-4f);
    // y is not root motion: it stays in the pose
    EXPECT_NEAR(w.layer.boneTransform(1, 1.5)->translation().y(), 6.0f, 1e-4f);
}

TEST(RootMotion, TurningItOffKeepsTheModelWhereItIsButTheDeltaStaysReadable) {
    Walker w(owe::kRootMotionTranslateX);
    w.layer.SetRootMotion(false);
    EXPECT_FALSE(w.layer.RootMotionEnabled());
    w.At(0.0, 0.0);
    w.At(1.0, 1.0);
    EXPECT_NEAR(w.layer.RootMotionDelta().translation.x(), 10.0f, 1e-4f);
    EXPECT_NEAR(w.layer.boneTransform(1, 1.0)->translation().x(), 0.0f, 1e-4f);
}
