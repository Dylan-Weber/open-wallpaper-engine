#include <rstd/test/gtest.hpp>

#include <string>

import rstd.cppstd;
import rstd;
import eigen;
import wescene.json;
import wescene.types;
import wescene.scene;
import wescene.script;
import wescene.testing.json_builder;

using namespace owe::script;
using namespace rstd::prelude;
using namespace rstd::literals;
using rstd::sync::Arc;

// Wallpaper Engine 2.9's camera API for scripts: ICamera and ICameraPath on a camera layer, cameraEvent, and the
// scene's getActiveCamera / setActiveCamera.
namespace
{

double LastScalar(FieldScript* fs) {
    EXPECT_TRUE(fs->last_value().is_Scalar());
    if (! fs->last_value().is_Scalar()) return 0.0;
    return fs->last_value().as_Scalar().value.v;
}

// two camera layers, "camA" and "camB", each with three paths ("A", "B", "C": one second each, ids 100 to 102)
struct CameraScriptRig {
    owe::Scene                scene;
    Arc<owe::SceneCamera>     camera;
    Arc<owe::SceneNode>       layer_a;
    Arc<owe::SceneNode>       layer_b;
    Arc<owe::SceneCameraPath> a { Arc<owe::SceneCameraPath>::make() };
    Arc<owe::SceneCameraPath> b { Arc<owe::SceneCameraPath>::make() };
    JsRuntime                 rt;

    CameraScriptRig()
        : camera(Arc<owe::SceneCamera>::make(
              owe::SceneCamera::MakePerspective(16.0 / 9.0, 0.01, 1000.0, 45.0))),
          layer_a(Arc<owe::SceneNode>::make(Eigen::Vector3f::Zero(), Eigen::Vector3f::Ones(),
                                            Eigen::Vector3f::Zero(), "camA"_str)),
          layer_b(Arc<owe::SceneNode>::make(Eigen::Vector3f::Zero(), Eigen::Vector3f::Ones(),
                                            Eigen::Vector3f::Zero(), "camB"_str)) {
        camera->SetLookAt({ 0.0, 0.0, 5.0 }, { 0.0, 0.0, 0.0 }, { 0.0, 1.0, 0.0 });
        camera->Update();
        scene.RegisterCamera(String::make("default"_str), camera.clone());
        (void)scene.SetActiveCamera("default"_str);
        scene.RootMut()->AppendChild(layer_a.clone());
        scene.RootMut()->AppendChild(layer_b.clone());
        Fill(*a, layer_a);
        Fill(*b, layer_b);
        scene.RegisterCameraPath(a.clone());
        scene.RegisterCameraPath(b.clone());
        rt.SetScene(&scene);
    }

    void Fill(owe::SceneCameraPath& path, const Arc<owe::SceneNode>& node) {
        path.camera_name = String::make("default"_str);
        path.camera      = Some(camera.clone());
        path.node        = node.as_ptr();
        path.perspective = true;
        path.CaptureViewport();
        const char* names[3] = { "A", "B", "C" };
        for (int index = 0; index < 3; ++index) {
            auto eye = Arc<owe::SceneAnimationCurve>::make();
            eye->c2.push({ .frame = i32(), .value = static_cast<float>(20 + 10 * index) });
            eye->c2.push({ .frame = i32(10), .value = static_cast<float>(25 + 10 * index) });
            owe::SceneCameraPathClip clip {
                .fps    = 10.0f,
                .length = i32(10),
                .eye    = Some(rstd::move(eye)),
            };
            clip.id   = i32(100 + index);
            clip.name = rstd::into(rstd::cppstd::as_str(names[index]).unwrap());
            path.queue.push(rstd::move(clip));
        }
    }

    // a script on camera layer A's origin
    FieldScript* Script(const char* name, ref<str> source) {
        String sha = rstd::into(rstd::cppstd::as_str(name).unwrap());
        return rt.MakeFieldScript(source,
                                  sha.as_str(),
                                  FieldKind::Scalar,
                                  owe::MakeObject(),
                                  owe::IntoJson(0),
                                  layer_a.as_ptr());
    }

    void Start() { rt.SetSceneRoot(scene.RootMut().as_raw_ptr()); }
};

} // namespace

TEST(CameraScript, PathsAndPropertiesAreReadable) {
    CameraScriptRig rig;
    auto*           script = rig.Script("test/camera_read", R"JS(
        export function update(value) {
            const c = thisLayer;
            let m = 0;
            if (c.getPathCount() === 3) m |= 1;
            if (c.getPath(1).name === 'B' && c.getPath('C').id === '102') m |= 2;
            if (c.getPath(5) === null && c.getPath('nope') === null) m |= 4;
            const p = c.getPath(0);
            if (p.fps === 10 && p.frameCount === 10 && Math.abs(p.duration - 1) < 1e-6 && p.rate === 1 &&
                p.visible === true) m |= 8;
            if (c.queuemode === ICamera.QUEUE_SEQUENTIAL && c.repeatsequence === true &&
                c.disableaftercompletion === false && c.backgroundplay === true) m |= 16;
            if (ICamera.QUEUE_RANDOM === 'random' && ICamera.QUEUE_SEQUENTIAL === 'sequential' &&
                CameraEvent.TYPE_PATH_STARTED === 'pathstarted' &&
                CameraEvent.TYPE_PATH_COMPLETED === 'pathcompleted' &&
                CameraEvent.TYPE_ALL_PATHS_COMPLETED === 'allpathscompleted' &&
                CameraEvent.TYPE_CAMERA_ACTIVATED === 'cameraactivated' &&
                CameraEvent.TYPE_CAMERA_DEACTIVATED === 'cameradeactivated') m |= 32;
            if (c.getCurrentPath() === null) m |= 64;
            if (c.isSequenceFinished() === false) m |= 128;
            return m;
        }
    )JS"_str);
    ASSERT_NE(script, nullptr);
    rig.Start();
    rig.rt.TickAll();
    EXPECT_EQ(LastScalar(script), 255.0);
}

TEST(CameraScript, TheCurrentPathIsThePlayingOne) {
    CameraScriptRig rig;
    auto*           script = rig.Script("test/camera_current", R"JS(
        export function update(value) {
            const current = thisLayer.getCurrentPath();
            return current ? 10 + ['A', 'B', 'C'].indexOf(current.name) : -1;
        }
    )JS"_str);
    ASSERT_NE(script, nullptr);
    rig.Start();
    rig.a->Tick(0.0);
    rig.rt.TickAll();
    EXPECT_EQ(LastScalar(script), 10.0);
    rig.a->PlayPath(usize(2));
    rig.a->Tick(0.1);
    rig.rt.TickAll();
    EXPECT_EQ(LastScalar(script), 12.0);
}

TEST(CameraScript, PropertiesWriteThrough) {
    CameraScriptRig rig;
    auto*           script = rig.Script("test/camera_write", R"JS(
        export function update(value) {
            const c = thisLayer;
            c.queuemode = ICamera.QUEUE_RANDOM;
            c.repeatsequence = false;
            c.disableaftercompletion = true;
            c.backgroundplay = false;
            c.getPath(1).rate = 2.5;
            c.getPath(2).visible = false;
            c.getPath(0).name = 'First';
            return 1;
        }
    )JS"_str);
    ASSERT_NE(script, nullptr);
    rig.Start();
    rig.rt.TickAll();
    EXPECT_EQ(LastScalar(script), 1.0);
    EXPECT_EQ(rig.a->queue_mode, owe::SceneCameraPathQueueMode::Random);
    EXPECT_FALSE(rig.a->repeat_sequence);
    EXPECT_TRUE(rig.a->disable_after_completion);
    EXPECT_FALSE(rig.a->background_play);
    EXPECT_FLOAT_EQ(rig.a->queue[usize(1)].rate, 2.5f);
    EXPECT_FALSE(rig.a->queue[usize(2)].visible);
    EXPECT_EQ(rig.a->queue[usize()].name, "First"_str);
    // the other camera layer is not touched
    EXPECT_TRUE(rig.b->repeat_sequence);
}

TEST(CameraScript, PlayQueueAndSkipSteerTheSequence) {
    CameraScriptRig rig;
    auto*           script = rig.Script("test/camera_control", R"JS(
        let done = false;
        let result = 0;
        export function update(value) {
            if (!done) {
                done = true;
                const c = thisLayer;
                result = (c.playPath('C') ? 1 : 0) + (c.playPath('nope') ? 10 : 0) +
                         (c.queuePath(1) ? 100 : 0) + (c.playPath(c.getPath(2)) ? 1000 : 0);
            }
            return result;
        }
    )JS"_str);
    ASSERT_NE(script, nullptr);
    rig.Start();
    rig.a->Tick(0.0);
    rig.rt.TickAll();
    EXPECT_EQ(LastScalar(script), 1101.0);
    auto events = rig.a->TakeEvents();
    ASSERT_EQ(events.len(), usize(1));
    EXPECT_EQ(events[usize()].path, 0);
    rig.a->Tick(0.1);
    events = rig.a->TakeEvents();
    ASSERT_EQ(events.len(), usize(1));
    EXPECT_TRUE(events[usize()].type == owe::SceneCameraEventType::PathStarted);
    EXPECT_EQ(events[usize()].path, 2);
    // the queued path (1) follows path C, where the sequence would have repeated with A
    rig.a->Tick(1.1);
    rig.a->Tick(1.2);
    events = rig.a->TakeEvents();
    ASSERT_EQ(events.len(), usize(2));
    EXPECT_TRUE(events[usize()].type == owe::SceneCameraEventType::PathCompleted);
    EXPECT_TRUE(events[usize(1)].type == owe::SceneCameraEventType::PathStarted);
    EXPECT_EQ(events[usize(1)].path, 1);
}

TEST(CameraScript, SkipPathAndRestartSequence) {
    CameraScriptRig rig;
    auto*           script = rig.Script("test/camera_skip", R"JS(
        let step = 0;
        export function update(value) {
            step++;
            if (step === 1) thisLayer.skipPath();
            if (step === 2) thisLayer.restartSequence();
            return thisLayer.isSequenceFinished() ? 1 : 0;
        }
    )JS"_str);
    ASSERT_NE(script, nullptr);
    rig.Start();
    rig.a->Tick(0.0);
    (void)rig.a->TakeEvents();
    rig.rt.TickAll();
    rig.a->Tick(0.1);
    EXPECT_EQ(*rig.a->CurrentPath(), usize(1));
    rig.rt.TickAll();
    rig.a->Tick(0.2);
    EXPECT_EQ(*rig.a->CurrentPath(), usize(0));
}

TEST(CameraScript, ThePathObjectControlsItsPlayback) {
    CameraScriptRig rig;
    auto*           script = rig.Script("test/camera_path_object", R"JS(
        let step = 0;
        export function update(value) {
            const p = thisLayer.getPath(0);
            step++;
            if (step === 1) { p.setFrame(4); p.pause(); }
            if (step === 2) { p.play(); }
            if (step === 3) { p.stop(); }
            if (step === 4) { p.restart(); }
            return (p.isPlaying() ? 100 : 0) + p.getFrame();
        }
    )JS"_str);
    ASSERT_NE(script, nullptr);
    rig.Start();
    rig.a->Tick(0.0);
    rig.rt.TickAll();
    EXPECT_EQ(LastScalar(script), 4.0);
    EXPECT_FALSE(rig.a->PathPlaying(usize()));
    rig.rt.TickAll();
    EXPECT_EQ(LastScalar(script), 104.0);
    rig.rt.TickAll();
    EXPECT_EQ(LastScalar(script), 0.0);
    EXPECT_FALSE(rig.a->PathPlaying(usize()));
    (void)rig.a->TakeEvents();
    rig.rt.TickAll();
    EXPECT_EQ(LastScalar(script), 100.0);
    rig.a->Tick(0.1);
    auto events = rig.a->TakeEvents();
    ASSERT_EQ(events.len(), usize(1));
    EXPECT_TRUE(events[usize()].type == owe::SceneCameraEventType::PathStarted);
}

TEST(CameraScript, CameraEventsReachTheLayersCameraEventHandler) {
    CameraScriptRig rig;
    auto*           handler = rig.Script("test/camera_event", R"JS(
        export function cameraEvent(event, value) {
            const code = { pathstarted: 1, pathcompleted: 2, allpathscompleted: 3,
                           cameraactivated: 4, cameradeactivated: 5 }[event.type];
            const index = event.path ? 'ABC'.indexOf(event.path.name) + 1 : 0;
            if (event.path && event.pathid !== event.path.id) return -1;
            if (!event.path && event.pathid !== undefined) return -1;
            return value * 100 + code * 10 + index;
        }
        export function update(value) { return value; }
    )JS"_str);
    auto* animation_only = rig.rt.MakeFieldScript(
        "export function animationEvent(event, value) { return 7; } "
        "export function update(value) { return value; }"_str,
        "test/camera_event_animation_only"_str,
        FieldKind::Scalar,
        owe::MakeObject(),
        owe::IntoJson(0),
        rig.layer_a.as_ptr());
    auto* other_layer = rig.rt.MakeFieldScript(
        "export function cameraEvent(event, value) { return 9; } "
        "export function update(value) { return value; }"_str,
        "test/camera_event_other_layer"_str,
        FieldKind::Scalar,
        owe::MakeObject(),
        owe::IntoJson(0),
        rig.layer_b.as_ptr());
    ASSERT_NE(handler, nullptr);
    ASSERT_NE(animation_only, nullptr);
    ASSERT_NE(other_layer, nullptr);
    rig.Start();

    Vec<owe::SceneAnimationEventDispatch> events;
    auto                                        push = [&](const char* name, int path) {
        events.push({ .node        = rig.layer_a.as_ptr(),
                      .event       = { .name = rstd::into(rstd::cppstd::as_str(name).unwrap()) },
                      .camera      = true,
                      .camera_path = path });
    };
    push("pathstarted", 0);
    push("pathcompleted", 1);
    push("allpathscompleted", -1);
    push("cameraactivated", -1);
    push("cameradeactivated", -1);
    rig.rt.TickAll(events.as_slice());
    EXPECT_EQ(LastScalar(handler), 1122304050.0);
    EXPECT_EQ(LastScalar(animation_only), 0.0);
    EXPECT_EQ(LastScalar(other_layer), 0.0);
}

TEST(CameraScript, TheValueACameraEventReturnsIsTheNewPropertyValue) {
    CameraScriptRig rig;
    auto*           handler = rig.Script("test/camera_event_value", R"JS(
        export function cameraEvent(event, value) { return value + 5; }
        export function update(value) { return value; }
    )JS"_str);
    ASSERT_NE(handler, nullptr);
    rig.Start();
    Vec<owe::SceneAnimationEventDispatch> events;
    events.push({ .node        = rig.layer_a.as_ptr(),
                  .event       = { .name = "pathstarted"_Str },
                  .camera      = true,
                  .camera_path = 2 });
    rig.rt.TickAll(events.as_slice());
    EXPECT_EQ(LastScalar(handler), 5.0);
    rig.rt.TickAll();
    EXPECT_EQ(LastScalar(handler), 5.0);
}

TEST(CameraScript, ACameraEventListenerNeedsTheSequentialFrameOrder) {
    // a script with a cameraEvent handler needs the frame's order: the camera paths tick before it reads the events
    CameraScriptRig rig;
    auto*           handler = rig.Script("test/camera_event_order", R"JS(
        export function cameraEvent(event, value) { return value + 1; }
        export function update(value) { return value; }
    )JS"_str);
    ASSERT_NE(handler, nullptr);
    EXPECT_FALSE(rig.rt.AsyncTickAllowed());
}

TEST(CameraScript, ScenesActiveCameraCanBeReadAndSet) {
    CameraScriptRig rig;
    auto*           script = rig.Script("test/camera_active", R"JS(
        let step = 0;
        export function update(value) {
            step++;
            const a = thisScene.getLayer('camA');
            const b = thisScene.getLayer('camB');
            const active = thisScene.getActiveCamera();
            if (step === 1) return active === b ? 1 : 0;
            if (step === 2) return thisScene.setActiveCamera(a) === true && thisScene.getActiveCamera() === a ? 2 : 0;
            if (step === 3) return thisScene.setActiveCamera('camB') === true && thisScene.getActiveCamera() === b ? 3 : 0;
            if (step === 4) return thisScene.setActiveCamera(a) && thisScene.setActiveCamera(null) &&
                                   thisScene.getActiveCamera() === b ? 4 : 0;
            if (step === 5) return thisScene.setActiveCamera(b) === false ? 5 : 0;
            if (step === 6) return thisScene.setActiveCamera('nowhere') === false ? 6 : 0;
            return 0;
        }
    )JS"_str);
    ASSERT_NE(script, nullptr);
    rig.Start();
    for (int step = 1; step <= 4; ++step) {
        rig.rt.TickAll();
        EXPECT_EQ(LastScalar(script), static_cast<double>(step)) << "step " << std::to_string(step);
    }
    // a hidden camera layer cannot be made the active one
    rig.b->SetEnabled(false);
    rig.rt.TickAll();
    EXPECT_EQ(LastScalar(script), 5.0);
    rig.rt.TickAll();
    EXPECT_EQ(LastScalar(script), 6.0);
}

TEST(CameraScript, NoCameraLayerHasNoActiveCamera) {
    owe::Scene scene;
    JsRuntime  rt;
    rt.SetScene(&scene);
    auto* script = rt.MakeFieldScript(
        "export function update(value) { return thisScene.getActiveCamera() === null ? 1 : 0; }"_str,
        "test/camera_none"_str,
        FieldKind::Scalar,
        owe::MakeObject(),
        owe::IntoJson(0));
    ASSERT_NE(script, nullptr);
    rt.SetSceneRoot(scene.RootMut().as_raw_ptr());
    rt.TickAll();
    EXPECT_EQ(LastScalar(script), 1.0);
}

TEST(CameraScript, ALayerThatIsNoCameraHasNoPaths) {
    CameraScriptRig rig;
    auto            plain = Arc<owe::SceneNode>::make(Eigen::Vector3f::Zero(), Eigen::Vector3f::Ones(),
                                                      Eigen::Vector3f::Zero(), "plain"_str);
    rig.scene.RootMut()->AppendChild(plain.clone());
    auto* script = rig.rt.MakeFieldScript(
        "export function update(value) { return thisLayer.getPathCount() * 10 + "
        "(thisLayer.getPath(0) === null ? 1 : 0) + (thisLayer.playPath(0) ? 100 : 0); }"_str,
        "test/camera_plain_layer"_str,
        FieldKind::Scalar,
        owe::MakeObject(),
        owe::IntoJson(0),
        plain.as_ptr());
    ASSERT_NE(script, nullptr);
    rig.Start();
    rig.rt.TickAll();
    EXPECT_EQ(LastScalar(script), 1.0);
}
