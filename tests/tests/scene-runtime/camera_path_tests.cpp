#include <rstd/test/gtest.hpp>

#include <string>

import eigen;
import rstd;
import rstd.cppstd;
import wescene.scene;

using namespace rstd::prelude;
using namespace rstd::literals;
using rstd::sync::Arc;

// Wallpaper Engine 2.9's camera path state machine (the camera layer's paths, as scripts see them through
// ICamera and ICameraPath): which path plays, the events it fires and how scripts steer it. Every clip here is one
// second long (10 frames at 10 fps) and moves the eye along z from 20 + 10 * index to 25 + 10 * index, so the eye
// says where a clip is.
namespace
{

using owe::SceneCameraEventType;

// "S0 C0 S1": the events taken since the last call, as a letter (started, Completed, All paths completed,
// activated, Deactivated) and the path's index; no index for the events that have no path
std::string Describe(const Vec<owe::SceneCameraEvent>& events) {
    std::string text;
    for (const auto& event : events) {
        if (! text.empty()) text += ' ';
        switch (event.type) {
        case SceneCameraEventType::PathStarted: text += 'S'; break;
        case SceneCameraEventType::PathCompleted: text += 'C'; break;
        case SceneCameraEventType::AllPathsCompleted: text += 'A'; break;
        case SceneCameraEventType::CameraActivated: text += 'a'; break;
        case SceneCameraEventType::CameraDeactivated: text += 'd'; break;
        }
        if (event.path >= 0) text += std::to_string(event.path);
    }
    return text;
}

std::string Events(owe::SceneCameraPath& path) { return Describe(path.TakeEvents()); }

auto MakeCamera() -> Arc<owe::SceneCamera> {
    auto camera = Arc<owe::SceneCamera>::make(
        owe::SceneCamera::MakePerspective(16.0 / 9.0, 0.01, 1000.0, 45.0));
    camera->SetLookAt({ 0.0, 0.0, 5.0 }, { 0.0, 0.0, 0.0 }, { 0.0, 1.0, 0.0 });
    camera->Update();
    return camera;
}

owe::SceneCameraPathClip MakeClip(int index, float seconds = 1.0f) {
    auto  z   = static_cast<float>(20 + 10 * index);
    auto  eye = Arc<owe::SceneAnimationCurve>::make();
    eye->c2.push({ .frame = i32(), .value = z });
    eye->c2.push({ .frame = i32(static_cast<int>(10.0f * seconds)), .value = z + 5.0f });
    return owe::SceneCameraPathClip {
        .fps    = 10.0f,
        .length = i32(static_cast<int>(10.0f * seconds)),
        .eye    = Some(rstd::move(eye)),
    };
}

// fills `path` (it can be neither copied nor moved) with `count` clips of one second, named "A", "B", ...
void Fill(owe::SceneCameraPath& path, const Arc<owe::SceneCamera>& camera, int count) {
    path.camera      = Some(camera.clone());
    path.perspective = true;
    path.CaptureViewport();
    for (int index = 0; index < count; ++index) {
        auto clip = MakeClip(index);
        clip.id   = i32(100 + index);
        const char name[2] = { static_cast<char>('A' + index), '\0' };
        clip.name          = rstd::into(rstd::cppstd::as_str(name).unwrap());
        path.queue.push(rstd::move(clip));
    }
}

double Z(const Arc<owe::SceneCamera>& camera) { return camera->Transforms().eye.z(); }

} // namespace

TEST(SceneCameraPathStateMachine, EventsFollowTheSequenceAndItRepeats) {
    auto                 camera = MakeCamera();
    owe::SceneCameraPath path;
    Fill(path, camera, 3);

    ASSERT_TRUE(path.Tick(0.0));
    EXPECT_EQ(Events(path), "S0");
    EXPECT_DOUBLE_EQ(Z(camera), 20.0);
    ASSERT_TRUE(path.Tick(0.5));
    EXPECT_EQ(Events(path), "");
    EXPECT_DOUBLE_EQ(Z(camera), 22.5);
    // the clip ends in this tick: its completion is the event, the next clip starts in the next tick
    ASSERT_TRUE(path.Tick(1.0));
    EXPECT_EQ(Events(path), "C0");
    EXPECT_DOUBLE_EQ(Z(camera), 25.0);
    ASSERT_TRUE(path.Tick(1.1));
    EXPECT_EQ(Events(path), "S1");
    EXPECT_NEAR(Z(camera), 30.5, 1e-4);
    ASSERT_TRUE(path.Tick(2.1));
    EXPECT_EQ(Events(path), "C1");
    ASSERT_TRUE(path.Tick(2.2));
    EXPECT_EQ(Events(path), "S2");
    ASSERT_TRUE(path.Tick(3.2));
    EXPECT_EQ(Events(path), "C2");
    // repeatsequence (the default): the first clip plays again, from its start
    ASSERT_TRUE(path.Tick(3.3));
    EXPECT_EQ(Events(path), "S0");
    EXPECT_NEAR(Z(camera), 20.5, 1e-4);
    EXPECT_FALSE(path.SequenceFinished());
    ASSERT_TRUE(path.CurrentPath().is_some());
    EXPECT_EQ(*path.CurrentPath(), usize(0));
}

TEST(SceneCameraPathStateMachine, WithoutRepeatTheSequenceFinishesAndHoldsTheLastPose) {
    auto                 camera = MakeCamera();
    owe::SceneCameraPath path;
    Fill(path, camera, 2);
    path.repeat_sequence = false;

    path.Tick(0.0);
    path.Tick(1.0);
    path.Tick(1.1);
    path.Tick(2.1);
    EXPECT_EQ(Events(path), "S0 C0 S1 C1");
    EXPECT_FALSE(path.SequenceFinished());
    ASSERT_TRUE(path.Tick(2.2));
    EXPECT_EQ(Events(path), "A");
    EXPECT_TRUE(path.SequenceFinished());
    // getCurrentPath stays the last one played; the camera holds its end
    ASSERT_TRUE(path.CurrentPath().is_some());
    EXPECT_EQ(*path.CurrentPath(), usize(1));
    EXPECT_DOUBLE_EQ(Z(camera), 35.0);
    ASSERT_TRUE(path.Tick(5.0));
    EXPECT_EQ(Events(path), "");
    EXPECT_DOUBLE_EQ(Z(camera), 35.0);
    // nothing can be queued once it is over
    EXPECT_FALSE(path.QueuePath(usize(0)));

    path.RestartSequence();
    EXPECT_FALSE(path.SequenceFinished());
    path.Tick(5.1);
    EXPECT_EQ(Events(path), "S0");
    EXPECT_NEAR(Z(camera), 20.5, 1e-4);
}

TEST(SceneCameraPathStateMachine, ASequenceThatNeverPlayedAnythingDoesNotFinish) {
    auto                 camera = MakeCamera();
    owe::SceneCameraPath path;
    Fill(path, camera, 2);
    path.repeat_sequence = false;
    for (auto& clip : path.queue) clip.visible = false;
    path.Tick(0.0);
    path.Tick(1.0);
    EXPECT_EQ(Events(path), "");
    EXPECT_FALSE(path.SequenceFinished());
}

TEST(SceneCameraPathStateMachine, HiddenPathsAreSkippedAndCounted) {
    auto                 camera = MakeCamera();
    owe::SceneCameraPath path;
    Fill(path, camera, 3);
    EXPECT_EQ(path.PathCount(), usize(3));
    path.queue[usize(1)].visible = false;
    path.Tick(0.0);
    path.Tick(1.0);
    path.Tick(1.1);
    EXPECT_EQ(Events(path), "S0 C0 S2");
    EXPECT_FALSE(path.PlayPath(usize(1)));
    EXPECT_FALSE(path.QueuePath(usize(1)));
    EXPECT_FALSE(path.PlayPath(usize(7)));
    EXPECT_EQ(Events(path), "");
}

TEST(SceneCameraPathStateMachine, PathsAreFoundByNameIndexAndId) {
    auto                 camera = MakeCamera();
    owe::SceneCameraPath path;
    Fill(path, camera, 3);
    ASSERT_TRUE(path.FindPath("B"_str).is_some());
    EXPECT_EQ(*path.FindPath("B"_str), usize(1));
    ASSERT_TRUE(path.FindPath("102"_str).is_some());
    EXPECT_EQ(*path.FindPath("102"_str), usize(2));
    EXPECT_TRUE(path.FindPath("nothing"_str).is_none());
}

TEST(SceneCameraPathStateMachine, SkipEndsThePathWithoutCompletingIt) {
    auto                 camera = MakeCamera();
    owe::SceneCameraPath path;
    Fill(path, camera, 3);
    path.Tick(0.0);
    path.Tick(0.3);
    (void)path.TakeEvents();
    path.SkipPath();
    ASSERT_TRUE(path.Tick(0.4));
    EXPECT_EQ(Events(path), "S1");
    EXPECT_NEAR(Z(camera), 30.5, 1e-4);
    EXPECT_EQ(*path.CurrentPath(), usize(1));
}

TEST(SceneCameraPathStateMachine, SkippingTheOnlyPathStartsNothingNew) {
    auto                 camera = MakeCamera();
    owe::SceneCameraPath path;
    Fill(path, camera, 1);
    path.Tick(0.0);
    (void)path.TakeEvents();
    path.SkipPath();
    path.Tick(0.1);
    EXPECT_EQ(Events(path), "");
    EXPECT_EQ(*path.CurrentPath(), usize(0));
}

TEST(SceneCameraPathStateMachine, PlayPathSwitchesAtOnceWithoutCompletingTheOldOne) {
    auto                 camera = MakeCamera();
    owe::SceneCameraPath path;
    Fill(path, camera, 3);
    path.Tick(0.0);
    path.Tick(0.5);
    (void)path.TakeEvents();
    EXPECT_TRUE(path.PlayPath(usize(2)));
    path.Tick(0.6);
    EXPECT_EQ(Events(path), "S2");
    EXPECT_NEAR(Z(camera), 40.5, 1e-4);
    // the one that plays is already playing: no event, no restart
    EXPECT_TRUE(path.PlayPath(usize(2)));
    path.Tick(0.7);
    EXPECT_EQ(Events(path), "");
    EXPECT_NEAR(Z(camera), 41.0, 1e-4);
    // and after it the sequence goes on from it
    path.Tick(1.6);
    EXPECT_EQ(Events(path), "C2");
    path.Tick(1.7);
    EXPECT_EQ(Events(path), "S0");
}

TEST(SceneCameraPathStateMachine, PlayPathPicksAPathUpWhereItWasLeftAndRestartsACompletedOne) {
    auto                 camera = MakeCamera();
    owe::SceneCameraPath path;
    Fill(path, camera, 2);
    path.Tick(0.0);
    path.Tick(0.5);
    EXPECT_TRUE(path.PlayPath(usize(1)));
    path.Tick(0.6);
    path.Tick(1.1);
    (void)path.TakeEvents();
    // path 0 was left at half a second
    EXPECT_NEAR(path.PathFrame(usize(0)), 5.0f, 1e-3);
    EXPECT_TRUE(path.PlayPath(usize(0)));
    path.Tick(1.2);
    EXPECT_NEAR(Z(camera), 22.5 + 0.1 * 5.0, 1e-3);
    // playing the current path again once it has completed starts it over
    path.Tick(2.0);
    EXPECT_EQ(Events(path), "S0 C0");
    EXPECT_TRUE(path.PlayPath(usize(0)));
    path.Tick(2.1);
    EXPECT_EQ(Events(path), "S0");
    EXPECT_NEAR(Z(camera), 20.5, 1e-4);
}

TEST(SceneCameraPathStateMachine, RestartStartsThePathOverEvenWhileItPlays) {
    auto                 camera = MakeCamera();
    owe::SceneCameraPath path;
    Fill(path, camera, 2);
    path.Tick(0.0);
    path.Tick(0.5);
    (void)path.TakeEvents();
    EXPECT_TRUE(path.PlayPath(usize(0), true));
    path.Tick(0.6);
    EXPECT_EQ(Events(path), "S0");
    EXPECT_NEAR(Z(camera), 20.5, 1e-4);
}

TEST(SceneCameraPathStateMachine, QueuePathPlaysAfterTheCurrentPathEnds) {
    auto                 camera = MakeCamera();
    owe::SceneCameraPath path;
    Fill(path, camera, 4);
    path.Tick(0.0);
    (void)path.TakeEvents();
    EXPECT_TRUE(path.QueuePath(usize(2)));
    // the current path goes on to its end
    path.Tick(0.5);
    EXPECT_EQ(Events(path), "");
    EXPECT_EQ(*path.CurrentPath(), usize(0));
    path.Tick(1.0);
    EXPECT_EQ(Events(path), "C0");
    path.Tick(1.1);
    EXPECT_EQ(Events(path), "S2");
    // one place in the queue: the sequence goes on from the queued path
    path.Tick(2.1);
    path.Tick(2.2);
    EXPECT_EQ(Events(path), "C2 S3");
}

TEST(SceneCameraPathStateMachine, TheLastQueuedPathWinsAndSkipTakesIt) {
    auto                 camera = MakeCamera();
    owe::SceneCameraPath path;
    Fill(path, camera, 4);
    path.Tick(0.0);
    (void)path.TakeEvents();
    EXPECT_TRUE(path.QueuePath(usize(1)));
    EXPECT_TRUE(path.QueuePath(usize(3)));
    path.SkipPath();
    path.Tick(0.1);
    EXPECT_EQ(Events(path), "S3");
}

TEST(SceneCameraPathStateMachine, AQueuedPathCanBeTheLastOneBeforeTheSequenceEnds) {
    auto                 camera = MakeCamera();
    owe::SceneCameraPath path;
    Fill(path, camera, 1);
    path.repeat_sequence = false;
    path.Tick(0.0);
    path.Tick(1.0);
    (void)path.TakeEvents();
    // its completion has been seen, the sequence is over only in the next tick: a script's pathcompleted handler
    // can still queue another path
    EXPECT_TRUE(path.QueuePath(usize(0)));
    path.Tick(1.1);
    EXPECT_EQ(Events(path), "S0");
    EXPECT_FALSE(path.SequenceFinished());
}

TEST(SceneCameraPathStateMachine, PauseHoldsAPathAndPlayLetsItGoOn) {
    auto                 camera = MakeCamera();
    owe::SceneCameraPath path;
    Fill(path, camera, 2);
    path.Tick(0.0);
    path.Tick(0.4);
    EXPECT_TRUE(path.PathPlaying(usize(0)));
    path.PausePath(usize(0));
    EXPECT_FALSE(path.PathPlaying(usize(0)));
    path.Tick(5.0);
    EXPECT_NEAR(path.PathFrame(usize(0)), 4.0f, 1e-3);
    EXPECT_NEAR(Z(camera), 22.0, 1e-4);
    EXPECT_EQ(Events(path), "S0");
    EXPECT_TRUE(path.PlayPath(usize(0)));
    path.Tick(5.1);
    EXPECT_TRUE(path.PathPlaying(usize(0)));
    EXPECT_NEAR(path.PathFrame(usize(0)), 5.0f, 1e-3);
    EXPECT_EQ(Events(path), "");
}

TEST(SceneCameraPathStateMachine, StopGoesToTheFirstFrameAndPauses) {
    auto                 camera = MakeCamera();
    owe::SceneCameraPath path;
    Fill(path, camera, 2);
    path.Tick(0.0);
    path.Tick(0.4);
    path.StopPath(usize(0));
    EXPECT_FLOAT_EQ(path.PathFrame(usize(0)), 0.0f);
    EXPECT_FALSE(path.PathPlaying(usize(0)));
    path.Tick(3.0);
    EXPECT_FLOAT_EQ(path.PathFrame(usize(0)), 0.0f);
    EXPECT_DOUBLE_EQ(Z(camera), 20.0);
}

TEST(SceneCameraPathStateMachine, ResetKeepsThePlayOrPauseState) {
    auto                 camera = MakeCamera();
    owe::SceneCameraPath path;
    Fill(path, camera, 2);
    path.Tick(0.0);
    path.Tick(0.4);
    path.ResetPath(usize(0));
    EXPECT_FLOAT_EQ(path.PathFrame(usize(0)), 0.0f);
    EXPECT_TRUE(path.PathPlaying(usize(0)));
    path.Tick(0.5);
    EXPECT_NEAR(path.PathFrame(usize(0)), 1.0f, 1e-3);
    path.PausePath(usize(0));
    path.ResetPath(usize(0));
    EXPECT_FALSE(path.PathPlaying(usize(0)));
    EXPECT_FLOAT_EQ(path.PathFrame(usize(0)), 0.0f);
}

TEST(SceneCameraPathStateMachine, SetFrameJumpsAndKeepsThePlayOrPauseState) {
    auto                 camera = MakeCamera();
    owe::SceneCameraPath path;
    Fill(path, camera, 2);
    path.Tick(0.0);
    path.SetPathFrame(usize(0), 8.0f);
    EXPECT_TRUE(path.PathPlaying(usize(0)));
    path.Tick(0.1);
    EXPECT_NEAR(path.PathFrame(usize(0)), 9.0f, 1e-3);
    EXPECT_NEAR(Z(camera), 24.5, 1e-4);
    // beyond the ends it stops at them
    path.SetPathFrame(usize(0), -3.0f);
    EXPECT_FLOAT_EQ(path.PathFrame(usize(0)), 0.0f);
    path.SetPathFrame(usize(0), 99.0f);
    EXPECT_FLOAT_EQ(path.PathFrame(usize(0)), 10.0f);
    // the last frame of a path that plays completes it in the next tick
    (void)path.TakeEvents();
    path.Tick(0.2);
    EXPECT_EQ(Events(path), "C0");
}

TEST(SceneCameraPathStateMachine, SetFrameOnACompletedPathLeavesItPausedAtTheFrame) {
    auto                 camera = MakeCamera();
    owe::SceneCameraPath path;
    Fill(path, camera, 2);
    path.repeat_sequence = false;
    path.Tick(0.0);
    path.Tick(1.0);
    EXPECT_EQ(Events(path), "S0 C0");
    path.SetPathFrame(usize(0), 3.0f);
    EXPECT_FALSE(path.PathPlaying(usize(0)));
    path.Tick(1.1);
    // a paused path holds the sequence where it is
    EXPECT_NEAR(path.PathFrame(usize(0)), 3.0f, 1e-3);
    EXPECT_EQ(Events(path), "");
}

TEST(SceneCameraPathStateMachine, RateScalesAPathsSpeed) {
    auto                 camera = MakeCamera();
    owe::SceneCameraPath path;
    Fill(path, camera, 2);
    path.queue[usize()].rate = 2.0f;
    path.Tick(0.0);
    path.Tick(0.25);
    EXPECT_NEAR(Z(camera), 22.5, 1e-4);
    path.Tick(0.5);
    EXPECT_EQ(Events(path), "S0 C0");
    path.Tick(0.6);
    EXPECT_EQ(Events(path), "S1");
    EXPECT_NEAR(Z(camera), 30.5, 1e-4);
    // a path with rate 0 stands still
    path.queue[usize(1)].rate = 0.0f;
    path.Tick(3.0);
    EXPECT_NEAR(path.PathFrame(usize(1)), 1.0f, 1e-3);
    EXPECT_EQ(Events(path), "");
}

TEST(SceneCameraPathStateMachine, ALoopingPathNeverCompletes) {
    auto                 camera = MakeCamera();
    owe::SceneCameraPath path;
    Fill(path, camera, 2);
    path.queue[usize()].loop = true;
    path.Tick(0.0);
    path.Tick(2.25);
    path.Tick(7.5);
    EXPECT_EQ(Events(path), "S0");
    EXPECT_EQ(*path.CurrentPath(), usize(0));
    EXPECT_TRUE(path.PathPlaying(usize(0)));
    // only skipping leaves it
    path.SkipPath();
    path.Tick(7.6);
    EXPECT_EQ(Events(path), "S1");
}

TEST(SceneCameraPathStateMachine, RandomOrderDealsEveryPathOncePerRoundWithoutRepeatingOne) {
    auto                 camera = MakeCamera();
    owe::SceneCameraPath path;
    Fill(path, camera, 4);
    path.queue_mode = owe::SceneCameraPathQueueMode::Random;
    double      time = 0.0;
    path.Tick(time);
    Vec<int> order;
    for (int tick = 0; tick < 24; ++tick) {
        for (const auto& event : path.TakeEvents())
            if (event.type == SceneCameraEventType::PathStarted) order.push(int(event.path));
        // a path's end, then the next one's start
        time += 1.0;
        path.Tick(time);
        time += 0.1;
        path.Tick(time);
    }
    ASSERT_TRUE(order.len() >= usize(12));
    for (usize round {}; round + usize(4) <= order.len(); round = round + usize(4)) {
        int seen = 0;
        for (usize index {}; index < usize(4); ++index) seen |= 1 << order[round + index];
        EXPECT_EQ(seen, 15) << "round " << std::to_string(round.to_primitive());
    }
    for (usize index { 1 }; index < order.len(); ++index) EXPECT_NE(order[index], order[index - usize(1)]);
}

TEST(SceneCameraPathStateMachine, RestartSequenceStartsFromTheFirstPathAndForgetsProgress) {
    auto                 camera = MakeCamera();
    owe::SceneCameraPath path;
    Fill(path, camera, 3);
    path.Tick(0.0);
    path.Tick(1.0);
    path.Tick(1.1);
    path.Tick(1.5);
    (void)path.TakeEvents();
    EXPECT_NEAR(path.PathFrame(usize(1)), 5.0f, 1e-3);
    path.RestartSequence();
    path.Tick(1.6);
    EXPECT_EQ(Events(path), "S0");
    EXPECT_NEAR(Z(camera), 20.5, 1e-4);
    EXPECT_FLOAT_EQ(path.PathFrame(usize(1)), 0.0f);
}

TEST(SceneCameraPathStateMachine, TimeGoingBackStartsTheSequenceOver) {
    auto                 camera = MakeCamera();
    owe::SceneCameraPath path;
    Fill(path, camera, 2);
    path.Tick(0.0);
    path.Tick(1.0);
    path.Tick(1.1);
    (void)path.TakeEvents();
    ASSERT_TRUE(path.Tick(0.0));
    EXPECT_EQ(Events(path), "S0");
    EXPECT_DOUBLE_EQ(Z(camera), 20.0);
}

TEST(SceneCameraPathStateMachine, AnEmptyClipHoldsTheViewAndStillCompletes) {
    auto                 camera = MakeCamera();
    owe::SceneCameraPath path;
    Fill(path, camera, 1);
    path.queue.push(owe::SceneCameraPathClip { .fps = 10.0f, .length = i32(10) });
    path.Tick(0.0);
    path.Tick(1.0);
    path.Tick(1.1);
    path.Tick(2.1);
    EXPECT_EQ(Events(path), "S0 C0 S1 C1");
    EXPECT_NEAR(Z(camera), 25.0, 1e-4);
}

TEST(SceneCameraPathStateMachine, SetEnabledResetsTheSequence) {
    auto                 camera = MakeCamera();
    owe::SceneCameraPath path;
    Fill(path, camera, 2);
    path.Tick(0.0);
    path.Tick(1.0);
    (void)path.TakeEvents();
    path.SetEnabled(false);
    path.Tick(1.5);
    path.SetEnabled(true);
    path.Tick(2.0);
    EXPECT_EQ(Events(path), "S0");
    EXPECT_DOUBLE_EQ(Z(camera), 20.0);
}

// --- the scene: which camera layer is active, background play, disable after completion ---------------------------------------------

namespace
{

struct TwoCameraLayers {
    owe::Scene                     scene;
    Arc<owe::SceneCamera>          camera { MakeCamera() };
    Arc<owe::SceneNode>            node_a { Arc<owe::SceneNode>::make() };
    Arc<owe::SceneNode>            node_b { Arc<owe::SceneNode>::make() };
    Arc<owe::SceneCameraPath>      a { Arc<owe::SceneCameraPath>::make() };
    Arc<owe::SceneCameraPath>      b { Arc<owe::SceneCameraPath>::make() };

    TwoCameraLayers() {
        scene.RegisterCamera(String::make("default"_str), camera.clone());
        (void)scene.SetActiveCamera("default"_str);
        for (auto* pair : { &a, &b }) {
            auto& path       = **pair;
            path.camera_name = String::make("default"_str);
            Fill(path, camera, 2);
        }
        a->node = node_a.as_ptr();
        b->node = node_b.as_ptr();
        scene.RegisterCameraPath(a.clone());
        scene.RegisterCameraPath(b.clone());
    }

    void Step(double seconds) {
        scene.PassFrameTime(seconds);
        scene.TickCameraPaths();
    }
};

} // namespace

TEST(SceneCameraLayers, TheLastVisibleCameraLayerIsTheActiveCameraAsBefore) {
    TwoCameraLayers rig;
    auto            active = rig.scene.ActiveCameraPath();
    ASSERT_TRUE(active.is_some());
    EXPECT_EQ((*active).as_ptr(), rig.b.as_ptr());
    rig.b->SetEnabled(false);
    active = rig.scene.ActiveCameraPath();
    ASSERT_TRUE(active.is_some());
    EXPECT_EQ((*active).as_ptr(), rig.a.as_ptr());
    rig.a->SetEnabled(false);
    EXPECT_TRUE(rig.scene.ActiveCameraPath().is_none());
}

TEST(SceneCameraLayers, SetActiveCameraMakesALayerTheOneThatDrivesTheCamera) {
    TwoCameraLayers rig;
    rig.scene.TickCameraPaths();
    EXPECT_DOUBLE_EQ(Z(rig.camera), 20.0);
    // both clips are at the start; b is the one that drives
    EXPECT_TRUE(rig.scene.SetActiveCameraPath(Some(rig.a.clone())));
    auto active = rig.scene.ActiveCameraPath();
    ASSERT_TRUE(active.is_some());
    EXPECT_EQ((*active).as_ptr(), rig.a.as_ptr());
    // a layer that is not visible cannot be made active
    rig.b->SetEnabled(false);
    EXPECT_FALSE(rig.scene.SetActiveCameraPath(Some(rig.b.clone())));
    EXPECT_EQ((*rig.scene.ActiveCameraPath()).as_ptr(), rig.a.as_ptr());
    // null gives back the default: the last visible layer
    rig.b->SetEnabled(true);
    EXPECT_TRUE(rig.scene.SetActiveCameraPath(None()));
    EXPECT_EQ((*rig.scene.ActiveCameraPath()).as_ptr(), rig.b.as_ptr());
}

TEST(SceneCameraLayers, ActivationAndDeactivationAreDispatchedToTheLayersScripts) {
    TwoCameraLayers rig;
    rig.scene.TickCameraPaths();
    // the first camera is the scene's own start, not a change
    for (const auto& event : rig.scene.ConsumeAnimationEvents()) EXPECT_FALSE(event.camera && event.event.name == "cameraactivated"_str);
    ASSERT_TRUE(rig.scene.SetActiveCameraPath(Some(rig.a.clone())));
    rig.Step(0.1);
    auto events = rig.scene.ConsumeAnimationEvents();
    Vec<std::string> seen;
    for (const auto& event : events) {
        if (! event.camera) continue;
        auto  name = std::string(rstd::cppstd::as_string_view(event.event.name.as_str()));
        auto* who  = event.node == rig.node_a.as_ptr() ? "a" : event.node == rig.node_b.as_ptr() ? "b" : "?";
        seen.push(std::string(who) + ":" + name);
    }
    ASSERT_EQ(seen.len(), usize(2));
    EXPECT_EQ(seen[usize()], "b:cameradeactivated");
    EXPECT_EQ(seen[usize(1)], "a:cameraactivated");
}

TEST(SceneCameraLayers, PathEventsReachTheLayersNodeInOrder) {
    TwoCameraLayers rig;
    rig.scene.TickCameraPaths();
    rig.Step(1.0);
    rig.Step(0.1);
    Vec<std::string> seen;
    for (const auto& event : rig.scene.ConsumeAnimationEvents()) {
        if (! event.camera) continue;
        auto name = std::string(rstd::cppstd::as_string_view(event.event.name.as_str()));
        auto who  = event.node == rig.node_a.as_ptr() ? "a" : "b";
        seen.push(std::string(who) + ":" + name + ":" + std::to_string(event.camera_path));
    }
    // the layers' events of the last frame only (the ones before it went unread, as they do without scripts)
    ASSERT_EQ(seen.len(), usize(2));
    EXPECT_EQ(seen[usize()], "a:pathstarted:1");
    EXPECT_EQ(seen[usize(1)], "b:pathstarted:1");
}

TEST(SceneCameraLayers, BackgroundPlayDecidesWhetherAnInactiveLayersPathsGoOn) {
    TwoCameraLayers rig;
    rig.scene.TickCameraPaths();
    rig.Step(0.5);
    // default: backgroundplay is true, the layer that does not drive plays too
    EXPECT_NEAR(rig.a->PathFrame(usize()), 5.0f, 1e-3);
    EXPECT_NEAR(rig.b->PathFrame(usize()), 5.0f, 1e-3);
    rig.a->background_play = false;
    rig.Step(0.25);
    EXPECT_NEAR(rig.a->PathFrame(usize()), 5.0f, 1e-3);
    EXPECT_NEAR(rig.b->PathFrame(usize()), 7.5f, 1e-3);
    // it plays on once it is the one that drives, from where it stood
    ASSERT_TRUE(rig.scene.SetActiveCameraPath(Some(rig.a.clone())));
    rig.Step(0.25);
    EXPECT_NEAR(rig.a->PathFrame(usize()), 7.5f, 1e-3);
    EXPECT_NEAR(Z(rig.camera), 23.75, 1e-3);
}

TEST(SceneCameraLayers, DisableAfterCompletionHidesTheLayerWhenTheSequenceEnds) {
    TwoCameraLayers rig;
    rig.b->repeat_sequence         = false;
    rig.b->disable_after_completion = true;
    rig.scene.TickCameraPaths();
    for (int step = 0; step < 6; ++step) rig.Step(1.0);
    EXPECT_FALSE(rig.b->enabled);
    EXPECT_FALSE(rig.node_b->Visible());
    // the other layer drives the camera now
    EXPECT_EQ((*rig.scene.ActiveCameraPath()).as_ptr(), rig.a.as_ptr());
}

TEST(SceneCameraLayers, WithoutRepeatTheLayerKeepsItsViewWhenDisableAfterCompletionIsOff) {
    TwoCameraLayers rig;
    rig.b->repeat_sequence = false;
    rig.scene.TickCameraPaths();
    for (int step = 0; step < 8; ++step) rig.Step(1.0);
    EXPECT_TRUE(rig.b->SequenceFinished());
    EXPECT_TRUE(rig.b->enabled);
}
