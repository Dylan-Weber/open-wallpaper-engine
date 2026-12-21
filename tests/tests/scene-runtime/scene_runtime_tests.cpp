#include <rstd/test/gtest.hpp>

#include <cmath>
#include <cstring>
#include <filesystem>
#include <fstream>

import eigen;
import rstd;
import rstd.cppstd;
import owe.user_property;
import wavsen.audio;
import wescene.fs;
import wescene.json;
import wescene.pkg.parse;
import wescene.scene;
import wescene.scene_user_property;
import wescene.script;
import wescene.text;
import wescene.utils;

using namespace rstd::prelude;
using namespace rstd::literals;
using rstd::cppstd::to_string;
using rstd::sync::Arc;

namespace scene_test
{

class UniformSink {
public:
    explicit UniformSink(owe::UniformOutputId output): m_output(output) {}

    bool Wants(owe::UniformOutputId output) const { return output == m_output; }

    auto Write(owe::UniformOutputId output, owe::UniformValueView value)
        -> rstd::Result<rstd::empty, owe::UniformError> {
        if (! Wants(output)) {
            return rstd::Err(owe::UniformError {
                .message = rstd::string::String::make("unexpected uniform output"_str),
            });
        }
        m_value   = owe::UniformValue(value);
        m_written = true;
        return rstd::Ok(rstd::empty {});
    }

    const owe::UniformValue& Value() const { return m_value; }
    bool                     Written() const { return m_written; }

private:
    owe::UniformOutputId m_output;
    owe::UniformValue    m_value;
    bool                 m_written { false };
};

class EmptyResources {
public:
    auto Texture(rstd::usize) const -> rstd::Option<owe::UniformTextureView> {
        return rstd::None();
    }
    auto Viewport() const -> rstd::array<float, 2> { return { 1920.0f, 1080.0f }; }
    auto TexelSize() const -> rstd::array<float, 2> { return { 1.0f / 1920.0f, 1.0f / 1080.0f }; }
};

class StaticTextureResources {
public:
    auto Texture(rstd::usize index) const -> rstd::Option<owe::UniformTextureView> {
        if (index != rstd::usize()) return rstd::None();
        return rstd::Some(owe::UniformTextureView {
            .has_extent    = true,
            .source_extent = { 512.0f, 512.0f },
            .sample_extent = { 512.0f, 512.0f },
        });
    }
    auto Viewport() const -> rstd::array<float, 2> { return { 1920.0f, 1080.0f }; }
    auto TexelSize() const -> rstd::array<float, 2> { return { 1.0f / 1920.0f, 1.0f / 1080.0f }; }
};

class ShapeSink {
public:
    auto Bind(owe::UniformOutputId, ref<str> name, owe::UniformValueShape shape)
        -> rstd::Result<bool, owe::UniformError> {
        if (name == "g_ModelMatrix"_str) {
            model_shape = shape;
            found_model = true;
        } else if (name == "g_AudioSpectrum16Left"_str) {
            spectrum_shape = shape;
            found_spectrum = true;
        } else if (name == "g_LightsPosition"_str) {
            light_position_shape = shape;
            found_light_position = true;
        } else if (name == "g_TextureReductionScale"_str) {
            texture_reduction_shape = shape;
            found_texture_reduction = true;
        }
        return rstd::Ok(true);
    }

    owe::UniformValueShape model_shape;
    owe::UniformValueShape spectrum_shape;
    owe::UniformValueShape light_position_shape;
    owe::UniformValueShape texture_reduction_shape;
    bool                   found_model { false };
    bool                   found_spectrum { false };
    bool                   found_light_position { false };
    bool                   found_texture_reduction { false };
};

class UpdateContext {
public:
    template<typename Resources>
    UpdateContext(const owe::SceneFrame& frame, const Resources& resources,
                  owe::SceneRenderViewKind view = owe::SceneRenderViewKind::Primary)
        : m_frame(rstd::ref<owe::SceneFrame>::from_raw_parts(rstd::addressof(frame))),
          m_resources(rstd::dyn<owe::UniformResourceView>::from_ref(resources)),
          m_view(view) {}

    auto Frame() const -> rstd::ref<owe::SceneFrame> { return m_frame; }
    auto Resources() const -> rstd::ref<rstd::dyn<owe::UniformResourceView>> { return m_resources; }
    auto RenderView() const -> owe::SceneRenderViewKind { return m_view; }

private:
    rstd::ref<owe::SceneFrame>                     m_frame;
    rstd::ref<rstd::dyn<owe::UniformResourceView>> m_resources;
    owe::SceneRenderViewKind                       m_view;
};

template<typename Source, typename Output>
auto Capture(const owe::SceneFrame& frame, const Source& source, Output output,
             owe::SceneRenderViewKind view = owe::SceneRenderViewKind::Primary)
    -> owe::UniformValue {
    EmptyResources resources;
    UpdateContext  context_impl(frame, resources, view);
    UniformSink    sink_impl(owe::ToUniformOutput(output));
    auto           context = rstd::dyn<owe::UniformUpdateContext>::from_ref(context_impl);
    auto           sink    = rstd::dyn<owe::UniformValueSink>::from_ref(sink_impl);
    auto           result  = source.Evaluate(context.as_ref(), sink.as_mut_ref());
    EXPECT_TRUE(result.is_ok());
    EXPECT_TRUE(sink_impl.Written());
    return sink_impl.Value();
}

} // namespace scene_test

void CheckScriptMusicSelector(ref<str> initial_selection) {
    // Reduced from workshop 3672671570: the selector script lives on a
    // container whose visibility condition only matches the default track.
    auto document = owe::wpscene::ParseSceneDocumentJson(
        R"JSON({
            "camera": {}, "general": {},
            "objects": [
                {
                    "id": 1, "name": "Music selector",
                    "visible": {
                        "value": true,
                        "user": {"name": "bgmselect", "condition": "0"},
                        "script": "const tracks = {'0': 'First', '1': 'Second'}; export function applyUserProperties(changed) { if ('bgmselect' in changed) Object.keys(tracks).forEach(value => { const track = thisScene.getLayer(tracks[value]); if (changed.bgmselect === value) track.play(); else track.stop(); }); }"
                    }
                },
                {"id": 2, "parent": 1, "name": "First", "sound": ["sounds/first.mp3"]},
                {"id": 3, "parent": 1, "name": "Second", "sound": ["sounds/second.mp3"]}
            ]
        })JSON"_str,
        owe::wpscene::kSceneVersionUnknown);
    ASSERT_TRUE(document.is_some());
    auto schema     = owe::ParseJson(R"({
        "type":"combo", "value":"0",
        "options":[{"value":"0"},{"value":"1"},{"value":"2"}]
    })"_str)
                          .unwrap();
    auto property   = initial_selection == "0"_str
                          ? schema.clone()
                          : owe::MergeUserPropertyDescriptor(
                                schema, owe::MakeUserPropertyWirePatch(initial_selection));
    auto properties = rstd::json::Map::make();
    properties.insert(String::make("bgmselect"_str), property.clone());

    owe::fs::VFS                vfs;
    wavsen::audio::SoundManager sound_manager;
    owe::SceneParser            parser;
    auto                        parsed = parser.Parse(
        "script-music-selector"_str,
        ref<owe::wpscene::SceneDocument>::from_raw_parts(rstd::addressof(*document)),
        mut_ref<owe::fs::VFS>::from_raw_parts(rstd::addressof(vfs)),
        mut_ref<wavsen::audio::SoundManager>::from_raw_parts(rstd::addressof(sound_manager)),
        owe::SceneParseOptions {
            .user_properties =
                Some(ref<rstd::json::Map>::from_raw_parts(rstd::addressof(properties))),
        });
    ASSERT_TRUE(parsed.is_ok());
    auto scene  = rstd::move(parsed).unwrap();
    auto first  = scene.scene->RootMut()->FindByName("First"_str);
    auto second = scene.scene->RootMut()->FindByName("Second"_str);
    ASSERT_NE(first, nullptr);
    ASSERT_NE(second, nullptr);
    ASSERT_TRUE(first->SoundControl().is_some());
    ASSERT_TRUE(second->SoundControl().is_some());
    if (initial_selection != "0"_str) {
        EXPECT_FALSE(first->IsPlaying());
        EXPECT_FALSE(second->IsPlaying());
    }

    owe::SceneUserPropertyApplier::ApplyAll(*scene.scene, properties);
    EXPECT_EQ(first->IsPlaying(), initial_selection == "0"_str);
    EXPECT_EQ(second->IsPlaying(), initial_selection == "1"_str);
    for (auto selection : { "1"_str, "2"_str, "0"_str, "1"_str }) {
        property =
            owe::MergeUserPropertyDescriptor(property, owe::MakeUserPropertyWirePatch(selection));
        owe::SceneUserPropertyApplier::Apply(*scene.scene, "bgmselect"_str, property);
        owe::script::TickSceneScripts(*scene.scene, owe::script::FrameInputs {});
        EXPECT_EQ(first->IsPlaying(), selection == "0"_str);
        EXPECT_EQ(second->IsPlaying(), selection == "1"_str);
    }
}

TEST(TransformUniformSource, DescribesModelAsMat4) {
    auto state = Arc<owe::UniformSceneState>::make(Arc<owe::AudioResponseDemand>::make());
    auto camera =
        Arc<owe::SceneCamera>::make(owe::SceneCamera::MakeOrthographic(1.0, 1.0, -1.0, 1.0));
    auto resolver   = Arc<owe::UniformCameraResolver>::make(rstd::move(camera));
    auto scene_node = Arc<owe::SceneNode>::make();
    auto node = Arc<owe::UniformNodeState>::make(rstd::move(scene_node), rstd::move(resolver));
    owe::TransformUniformSource source(rstd::move(state), rstd::move(node));
    scene_test::ShapeSink       sink_impl;
    auto                        sink = rstd::dyn<owe::UniformBindingSink>::from_ref(sink_impl);

    auto result = source.Describe(sink.as_mut_ref());

    ASSERT_TRUE(result.is_ok());
    ASSERT_TRUE(sink_impl.found_model);
    EXPECT_EQ(sink_impl.model_shape.kind, owe::UniformValueKind::Matrix);
    EXPECT_EQ(sink_impl.model_shape.rows, rstd::u32(4));
    EXPECT_EQ(sink_impl.model_shape.columns, rstd::u32(4));
}

TEST(TransformUniformSource, AppliesGeometryTransformAfterNodeTransform) {
    auto state = Arc<owe::UniformSceneState>::make(Arc<owe::AudioResponseDemand>::make());
    auto camera =
        Arc<owe::SceneCamera>::make(owe::SceneCamera::MakeOrthographic(1.0, 1.0, -1.0, 1.0));
    auto resolver = Arc<owe::UniformCameraResolver>::make(rstd::move(camera));
    auto node     = Arc<owe::SceneNode>::make();
    node->SetTranslate({ 100.0f, 200.0f, 0.0f });
    node->SetScale({ 2.0f, 3.0f, 1.0f });
    auto mesh = Arc<owe::SceneMesh>::make();
    mesh->SetGeometryTransform(
        Eigen::Affine3d(Eigen::Translation3d(Eigen::Vector3d(10.0, -20.0, 0.0))).matrix());
    node->AddMesh(mesh.clone());
    auto node_state = Arc<owe::UniformNodeState>::make(node.clone(), rstd::move(resolver));
    owe::TransformUniformSource source(state.clone(), rstd::move(node_state));

    auto model =
        scene_test::Capture(owe::SceneFrame {}, source, owe::TransformUniformOutput::Model);

    ASSERT_GT(model.size().to_primitive(), 13u);
    EXPECT_NEAR(model[usize(12)], 120.0f, 1e-5f);
    EXPECT_NEAR(model[usize(13)], 140.0f, 1e-5f);
}

TEST(TransformUniformSource, NormalModelMatrixDoesNotScaleTangentSpace) {
    auto state = Arc<owe::UniformSceneState>::make(Arc<owe::AudioResponseDemand>::make());
    auto camera =
        Arc<owe::SceneCamera>::make(owe::SceneCamera::MakeOrthographic(1.0, 1.0, -1.0, 1.0));
    auto resolver = Arc<owe::UniformCameraResolver>::make(rstd::move(camera));
    auto node     = Arc<owe::SceneNode>::make();
    node->SetScale({ 0.00636f, 0.00636f, 0.00636f });
    auto node_state = Arc<owe::UniformNodeState>::make(node.clone(), rstd::move(resolver));
    owe::TransformUniformSource source(state.clone(), rstd::move(node_state));

    auto normal_model =
        scene_test::Capture(owe::SceneFrame {}, source, owe::TransformUniformOutput::NormalModel);

    ASSERT_EQ(normal_model.size(), usize(9));
    EXPECT_NEAR(normal_model[usize()], 1.0f, 1e-5f);
    EXPECT_NEAR(normal_model[usize(4)], 1.0f, 1e-5f);
    EXPECT_NEAR(normal_model[usize(8)], 1.0f, 1e-5f);
}

TEST(TransformUniformSource, UsesResolvedPerspectiveCameraEyePosition) {
    auto state  = Arc<owe::UniformSceneState>::make(Arc<owe::AudioResponseDemand>::make());
    auto camera = Arc<owe::SceneCamera>::make(
        owe::SceneCamera::MakePerspective(16.0 / 9.0, 0.1, 10000.0, 60.0));
    camera->SetLookAt(
        Eigen::Vector3d { -0.25, 0.5, 3.25 }, Eigen::Vector3d::Zero(), Eigen::Vector3d::UnitY());
    auto resolver   = Arc<owe::UniformCameraResolver>::make(rstd::move(camera));
    auto scene_node = Arc<owe::SceneNode>::make();
    auto node = Arc<owe::UniformNodeState>::make(rstd::move(scene_node), rstd::move(resolver));
    owe::TransformUniformSource source(rstd::move(state), rstd::move(node));

    auto eye =
        scene_test::Capture(owe::SceneFrame {}, source, owe::TransformUniformOutput::EyePosition);

    ASSERT_EQ(eye.size(), usize(3));
    EXPECT_FLOAT_EQ(eye[usize()], -0.25f);
    EXPECT_FLOAT_EQ(eye[usize(1)], 0.5f);
    EXPECT_FLOAT_EQ(eye[usize(2)], 3.25f);
}

TEST(TransformUniformSource, EffectPassesSeeTheSceneCameraEye) {
    // an effect renders with its own orthographic camera, but Wallpaper Engine gives it the scene's
    // eye (the clock probe reads the camera path's eye from an effect)
    auto state  = Arc<owe::UniformSceneState>::make(Arc<owe::AudioResponseDemand>::make());
    auto camera = Arc<owe::SceneCamera>::make(
        owe::SceneCamera::MakePerspective(16.0 / 9.0, 0.1, 10000.0, 60.0));
    camera->SetLookAt(
        Eigen::Vector3d { 3.0, -1.0, 12.0 }, Eigen::Vector3d::Zero(), Eigen::Vector3d::UnitY());
    auto resolver = Arc<owe::UniformCameraResolver>::make(rstd::move(camera));
    resolver->Add(String::make("effect"_str),
                  Arc<owe::SceneCamera>::make(
                      owe::SceneCamera::MakeOrthographic(1920.0, 1080.0, -5000.0, 5000.0)));
    auto scene_node = Arc<owe::SceneNode>::make();
    scene_node->SetCamera("effect"_str);
    auto node = Arc<owe::UniformNodeState>::make(rstd::move(scene_node), rstd::move(resolver));
    owe::TransformUniformSource source(rstd::move(state), rstd::move(node));

    auto eye =
        scene_test::Capture(owe::SceneFrame {}, source, owe::TransformUniformOutput::EyePosition);

    ASSERT_EQ(eye.size(), usize(3));
    EXPECT_FLOAT_EQ(eye[usize()], 3.0f);
    EXPECT_FLOAT_EQ(eye[usize(1)], -1.0f);
    EXPECT_FLOAT_EQ(eye[usize(2)], 12.0f);
}

TEST(TransformUniformSource, AFlatSceneEyeIsInFrontOfItsMiddle) {
    // Wallpaper Engine's 2D scenes report an eye 2000 in front of the middle of the scene
    // (2560x1440: 1280 720 2000; 1920x1080: 960 540 2000), where owe's orthographic camera sits at
    // depth 0
    auto state  = Arc<owe::UniformSceneState>::make(Arc<owe::AudioResponseDemand>::make());
    auto camera = Arc<owe::SceneCamera>::make(
        owe::SceneCamera::MakeOrthographic(2560.0, 1440.0, -5000.0, 5000.0));
    auto camera_node = Arc<owe::SceneNode>::make(Eigen::Vector3f { 1280.0f, 720.0f, 0.0f },
                                                 Eigen::Vector3f::Ones(),
                                                 Eigen::Vector3f::Zero());
    camera->AttatchNode(camera_node.as_ptr());
    auto resolver   = Arc<owe::UniformCameraResolver>::make(rstd::move(camera));
    auto scene_node = Arc<owe::SceneNode>::make();
    auto node = Arc<owe::UniformNodeState>::make(rstd::move(scene_node), rstd::move(resolver));
    owe::TransformUniformSource source(rstd::move(state), rstd::move(node));

    auto eye =
        scene_test::Capture(owe::SceneFrame {}, source, owe::TransformUniformOutput::EyePosition);

    ASSERT_EQ(eye.size(), usize(3));
    EXPECT_FLOAT_EQ(eye[usize()], 1280.0f);
    EXPECT_FLOAT_EQ(eye[usize(1)], 720.0f);
    EXPECT_FLOAT_EQ(eye[usize(2)], 2000.0f);
}

TEST(TransformUniformSource, UsesConfiguredEyePositionBeforePerspectiveCamera) {
    auto state  = Arc<owe::UniformSceneState>::make(Arc<owe::AudioResponseDemand>::make());
    auto camera = Arc<owe::SceneCamera>::make(
        owe::SceneCamera::MakePerspective(16.0 / 9.0, 0.1, 10000.0, 60.0));
    camera->SetLookAt(
        Eigen::Vector3d { 1.0, 2.0, 3.0 }, Eigen::Vector3d::Zero(), Eigen::Vector3d::UnitY());
    auto resolver   = Arc<owe::UniformCameraResolver>::make(rstd::move(camera));
    auto scene_node = Arc<owe::SceneNode>::make();
    auto node = Arc<owe::UniformNodeState>::make(rstd::move(scene_node), rstd::move(resolver));
    node->eye_position_override = Some(array<float, 3> { 4.0f, 5.0f, 6.0f });
    owe::TransformUniformSource source(rstd::move(state), rstd::move(node));

    auto eye =
        scene_test::Capture(owe::SceneFrame {}, source, owe::TransformUniformOutput::EyePosition);

    ASSERT_EQ(eye.size(), usize(3));
    EXPECT_FLOAT_EQ(eye[usize()], 4.0f);
    EXPECT_FLOAT_EQ(eye[usize(1)], 5.0f);
    EXPECT_FLOAT_EQ(eye[usize(2)], 6.0f);
}

TEST(TransformUniformSource, WorldSpaceSpriteOrientationFollowsCameraAndReflection) {
    using Output = owe::TransformUniformOutput;
    auto state   = Arc<owe::UniformSceneState>::make(Arc<owe::AudioResponseDemand>::make());
    auto camera =
        Arc<owe::SceneCamera>::make(owe::SceneCamera::MakePerspective(1.0, 0.1, 100.0, 60.0));
    auto resolver = Arc<owe::UniformCameraResolver>::make(camera.clone());
    auto node     = Arc<owe::SceneNode>::make();
    node->SetScale({ 2.0f, 3.0f, 4.0f });
    node->SetRotation({ 0.3f, 0.7f, 0.2f });
    auto config = Arc<owe::UniformNodeState>::make(node.clone(), resolver.clone());
    config->vertices_in_world_space = true;
    owe::TransformUniformSource source(state.clone(), config.clone());
    for (const auto& eye : { Eigen::Vector3d(0.0, 0.0, 3.0), Eigen::Vector3d(3.0, 2.0, 1.0) }) {
        camera->SetLookAt(eye, Eigen::Vector3d::Zero(), Eigen::Vector3d::UnitY());
        for (auto view :
             { owe::SceneRenderViewKind::Primary, owe::SceneRenderViewKind::Reflection }) {
            const auto capture_axis = [&](Output output) -> Eigen::Vector3d {
                auto value = scene_test::Capture(owe::SceneFrame {}, source, output, view);
                return { value[usize()], value[usize(1)], value[usize(2)] };
            };
            const Eigen::Vector3d backward = camera->RenderTransforms(view).eye.normalized();
            const auto            right    = capture_axis(Output::OrientationRight);
            const auto            up       = capture_axis(Output::OrientationUp);
            EXPECT_TRUE(capture_axis(Output::OrientationForward).isApprox(backward, 1e-6));
            EXPECT_TRUE(right.cross(up).isApprox(backward, 1e-6));
            EXPECT_NEAR(right.norm(), 1.0, 1e-6);
            EXPECT_NEAR(up.norm(), 1.0, 1e-6);
            EXPECT_TRUE(capture_axis(Output::ViewForward).isApprox(-backward, 1e-6));
        }
    }
}

TEST(TransformUniformSource, LocalSpriteOrientationCancelsParentRotation) {
    using Output = owe::TransformUniformOutput;
    auto state   = Arc<owe::UniformSceneState>::make(Arc<owe::AudioResponseDemand>::make());
    auto camera =
        Arc<owe::SceneCamera>::make(owe::SceneCamera::MakePerspective(1.0, 0.1, 100.0, 60.0));
    camera->SetLookAt({ 3.0, 2.0, 1.0 }, Eigen::Vector3d::Zero(), Eigen::Vector3d::UnitY());
    auto resolver = Arc<owe::UniformCameraResolver>::make(camera.clone());
    auto node     = Arc<owe::SceneNode>::make();
    auto parent   = Arc<owe::SceneNode>::make();
    parent->SetRotation({ -0.2f, 0.4f, 0.1f });
    ASSERT_TRUE(parent->AppendChild(node.clone()));
    node->SetRotation({ 0.3f, 0.7f, 0.2f });
    node->SetScale({ 0.00636f, 0.00636f, 0.00636f });
    auto config = Arc<owe::UniformNodeState>::make(node.clone(), resolver.clone());
    owe::TransformUniformSource source(state.clone(), config.clone());
    const auto                  capture_axis = [&](Output output) -> Eigen::Vector3d {
        auto value = scene_test::Capture(owe::SceneFrame {}, source, output);
        return { value[usize()], value[usize(1)], value[usize(2)] };
    };
    const auto            right  = capture_axis(Output::OrientationRight);
    const auto            up     = capture_axis(Output::OrientationUp);
    const Eigen::Matrix3d model  = node->ModelTrans().block<3, 3>(0, 0);
    const Eigen::Vector3d normal = (model * right).cross(model * up).normalized();
    EXPECT_TRUE(normal.isApprox(-camera->GetDirection(), 1e-6));
    EXPECT_NEAR(right.norm(), 1.0, 1e-6);
    EXPECT_NEAR(up.norm(), 1.0, 1e-6);

    node->SetScale({ 0.00636f, 0.01272f, 0.01908f });
    const auto            scaled_right = capture_axis(Output::OrientationRight);
    const auto            scaled_up    = capture_axis(Output::OrientationUp);
    const Eigen::Matrix3d scaled_model = node->ModelTrans().block<3, 3>(0, 0);
    const Eigen::Vector3d scaled_normal =
        (scaled_model * scaled_right).cross(scaled_model * scaled_up).normalized();
    EXPECT_TRUE(scaled_normal.isApprox(-camera->GetDirection(), 1e-6));

    node->SetScale(Eigen::Vector3f::Zero());
    EXPECT_TRUE(capture_axis(Output::OrientationRight).allFinite());
    EXPECT_TRUE(capture_axis(Output::OrientationUp).allFinite());
}

TEST(AudioUniformSource, ExposesLogicalSpectrumValues) {
    auto state = Arc<owe::UniformSceneState>::make(Arc<owe::AudioResponseDemand>::make());
    owe::scene_audio::Buffers buffers {};
    for (usize band {}; band < usize(16); ++band) {
        buffers.bands16.left[band] = static_cast<float>(band.to_primitive() + 1);
    }
    state->SetAudioSpectrum(buffers);
    owe::AudioUniformSource source(state.clone());

    scene_test::ShapeSink shape_sink_impl;
    auto shape_sink = rstd::dyn<owe::UniformBindingSink>::from_ref(shape_sink_impl);
    auto described  = source.Describe(shape_sink.as_mut_ref());

    ASSERT_TRUE(described.is_ok());
    ASSERT_TRUE(shape_sink_impl.found_spectrum);
    EXPECT_EQ(shape_sink_impl.spectrum_shape.kind, owe::UniformValueKind::Linear);
    EXPECT_EQ(shape_sink_impl.spectrum_shape.min_elements, rstd::u32(16));
    EXPECT_EQ(shape_sink_impl.spectrum_shape.max_elements, rstd::u32(16));

    owe::SceneFrame frame;
    auto value = scene_test::Capture(frame, source, owe::AudioUniformOutput::Spectrum16Left);
    ASSERT_EQ(value.size(), usize(16));
    EXPECT_EQ(value.View().layout.kind, owe::UniformValueKind::Linear);
    for (usize band {}; band < usize(16); ++band) {
        EXPECT_FLOAT_EQ(value[band], static_cast<float>(band.to_primitive() + 1));
    }
}

TEST(LightUniformSource, ExposesLogicalVec3Array) {
    owe::Scene              scene;
    owe::LightUniformSource source(ref<owe::Scene>::from_raw_parts(&scene));
    scene_test::ShapeSink   shape_sink_impl;
    auto shape_sink = rstd::dyn<owe::UniformBindingSink>::from_ref(shape_sink_impl);
    auto described  = source.Describe(shape_sink.as_mut_ref());

    ASSERT_TRUE(described.is_ok());
    ASSERT_TRUE(shape_sink_impl.found_light_position);
    EXPECT_EQ(shape_sink_impl.light_position_shape.kind, owe::UniformValueKind::Linear);
    EXPECT_EQ(shape_sink_impl.light_position_shape.min_elements, rstd::u32(12));
    EXPECT_EQ(shape_sink_impl.light_position_shape.max_elements, rstd::u32(12));

    owe::SceneFrame frame;
    auto            value = scene_test::Capture(frame, source, owe::LightUniformOutput::Position);
    ASSERT_EQ(value.size(), usize(12));
    for (usize index {}; index < value.size(); ++index) EXPECT_FLOAT_EQ(value[index], 0.0f);
}

TEST(SceneNodeFramework, PreservesDoublePrecisionCompositionAndInvalidation) {
    auto            parent = Arc<owe::SceneNode>::make();
    auto            child  = Arc<owe::SceneNode>::make();
    owe::SceneNode  anchor;
    Eigen::Matrix4d frame = Eigen::Matrix4d::Identity();
    frame(0, 3)           = 100000000.125;
    parent->SetLocalFrame(frame);
    parent->SetRotation({ 0.2f, -0.3f, 0.4f });
    child->SetTranslate({ 1.0f, 2.0f, 3.0f });
    child->SetScale({ 2.0f, 3.0f, 4.0f });
    ASSERT_TRUE(parent->AppendChild(child.clone()));
    ASSERT_TRUE(anchor.SetParentAnchor(child.as_ptr()));
    anchor.UpdateTrans();
    Eigen::Matrix4d expected = parent->GetLocalTrans() * child->GetLocalTrans();
    EXPECT_TRUE(child->ModelTrans().isApprox(expected, 1e-14));
    EXPECT_TRUE(anchor.ModelTrans().isApprox(expected, 1e-14));
    auto revision = child->NodeState().WorldRevision();
    anchor.UpdateTrans();
    EXPECT_EQ(child->NodeState().WorldRevision(), revision);
    parent->SetTranslate({ 4.0f, 5.0f, 6.0f });
    anchor.UpdateTrans();
    expected = parent->GetLocalTrans() * child->GetLocalTrans();
    EXPECT_TRUE(anchor.ModelTrans().isApprox(expected, 1e-14));
    EXPECT_EQ(parent->GetChildren().len(), usize(1));
    EXPECT_TRUE(child->GetChildren().is_empty());
}

TEST(SceneNodeFramework, ReparentsAndRejectsCyclesWithoutDuplicateTraversal) {
    auto first  = Arc<owe::SceneNode>::make();
    auto second = Arc<owe::SceneNode>::make();
    auto child  = Arc<owe::SceneNode>::make();
    first->SetTranslate({ 10.0f, 0.0f, 0.0f });
    second->SetTranslate({ 20.0f, 0.0f, 0.0f });
    first->AppendChild(child.clone());
    child->UpdateTrans();
    ASSERT_TRUE(second->AppendChild(child.clone()));
    ASSERT_TRUE(second->AppendChild(child.clone()));
    EXPECT_TRUE(first->GetChildren().is_empty());
    EXPECT_EQ(second->GetChildren().len(), usize(1));
    child->UpdateTrans();
    EXPECT_DOUBLE_EQ(child->ModelTrans()(0, 3), 20.0);
    EXPECT_FALSE(child->AppendChild(second.clone()));
    EXPECT_FALSE(second->SetParentAnchor(child.as_ptr()));
    second->ClearChildren();
    child->UpdateTrans();
    EXPECT_EQ(child->Parent(), nullptr);
    EXPECT_DOUBLE_EQ(child->ModelTrans()(0, 3), 0.0);
}

TEST(SceneNodeFramework, InvalidatesCachedWorldAfterParentDestruction) {
    auto           child = Arc<owe::SceneNode>::make();
    owe::SceneNode anchor;
    child->SetTranslate({ 3.0f, 0.0f, 0.0f });
    {
        owe::SceneNode parent;
        parent.SetTranslate({ 10.0f, 0.0f, 0.0f });
        parent.AppendChild(child.clone());
        anchor.SetParentAnchor(&parent);
        child->UpdateTrans();
        anchor.UpdateTrans();
        EXPECT_DOUBLE_EQ(child->ModelTrans()(0, 3), 13.0);
    }
    EXPECT_EQ(child->Parent(), nullptr);
    EXPECT_EQ(anchor.Parent(), nullptr);
    child->UpdateTrans();
    anchor.UpdateTrans();
    EXPECT_DOUBLE_EQ(child->ModelTrans()(0, 3), 3.0);
    EXPECT_DOUBLE_EQ(anchor.ModelTrans()(0, 3), 0.0);
}

TEST(LightUniformSource, PublishesWorldDirectionAndType) {
    auto parent = Arc<owe::SceneNode>::make();
    parent->SetTranslate({ 10.0f, 20.0f, 30.0f });
    parent->SetRotation({ 0.0f, 0.0f, -0.25f });
    auto node = Arc<owe::SceneNode>::make();
    node->SetTranslate({ 2.0f, 0.0f, 0.0f });
    parent->AppendChild(node.clone());

    owe::SceneLight::Desc desc;
    desc.type        = owe::SceneLightType::Directional;
    desc.color       = { 0.25f, 0.5f, 1.0f };
    desc.intensity   = 2.0f;
    desc.cast_shadow = true;
    owe::Scene scene;
    auto       light = Box<owe::SceneLight>::make(desc);
    light->setNode(node.as_ptr());
    (void)scene.RegisterLight(rstd::move(light));
    owe::LightUniformSource source(ref<owe::Scene>::from_raw_parts(&scene));
    owe::SceneFrame         frame;

    auto position = scene_test::Capture(frame, source, owe::LightUniformOutput::Position);
    ASSERT_EQ(position.size(), usize(12));
    EXPECT_NEAR(position[usize()], 10.0f + 2.0f * std::cos(0.25f), 1e-5f);
    EXPECT_NEAR(position[usize(1)], 20.0f - 2.0f * std::sin(0.25f), 1e-5f);
    EXPECT_NEAR(position[usize(2)], 30.0f, 1e-5f);

    auto direction = scene_test::Capture(frame, source, owe::LightUniformOutput::DirectionType);
    ASSERT_EQ(direction.size(), usize(16));
    EXPECT_NEAR(direction[usize()], -std::cos(0.25f), 1e-5f);
    EXPECT_NEAR(direction[usize(1)], std::sin(0.25f), 1e-5f);
    EXPECT_NEAR(direction[usize(2)], 0.0f, 1e-5f);
    EXPECT_FLOAT_EQ(direction[usize(3)], static_cast<float>(owe::SceneLightType::Directional));

    // the newer kind of light's color is Lighting V1's (the old arrays have the old kind's only)
    auto color = scene_test::Capture(frame, source, owe::LightUniformOutput::LightingV1ColorRadius);
    ASSERT_EQ(color.size(), usize(32));
    EXPECT_FLOAT_EQ(color[usize()], 0.5f);
    EXPECT_FLOAT_EQ(color[usize(1)], 1.0f);
    EXPECT_FLOAT_EQ(color[usize(2)], 2.0f);

    auto cast_shadow = scene_test::Capture(frame, source, owe::LightUniformOutput::CastShadow);
    ASSERT_EQ(cast_shadow.size(), usize(4));
    EXPECT_FLOAT_EQ(cast_shadow[usize()], 1.0f);
}

TEST(LightUniformSource, HiddenAncestorsDoNotConsumeLightSlots) {
    auto parent  = Arc<owe::SceneNode>::make();
    auto hidden  = Arc<owe::SceneNode>::make();
    auto visible = Arc<owe::SceneNode>::make();
    parent->AppendChild(hidden.clone());
    parent->SetVisible(false);

    owe::SceneLight::Desc point_desc;
    point_desc.color = { 1.0f, 0.0f, 0.0f };
    owe::SceneLight::Desc sun_desc;
    sun_desc.type  = owe::SceneLightType::Directional;
    sun_desc.color = { 0.0f, 1.0f, 0.0f };
    owe::Scene scene;
    for (int index = 0; index < 4; ++index) {
        auto point = Box<owe::SceneLight>::make(point_desc);
        point->setNode(hidden.as_ptr());
        (void)scene.RegisterLight(rstd::move(point));
    }
    auto sun = Box<owe::SceneLight>::make(sun_desc);
    sun->setNode(visible.as_ptr());
    (void)scene.RegisterLight(rstd::move(sun));
    owe::LightUniformSource source(ref<owe::Scene>::from_raw_parts(&scene));
    owe::SceneFrame         frame;
    // the old arrays give only the old kind of light's colour; Lighting V1's slots skip hidden
    // lights the same way

    auto color = scene_test::Capture(frame, source, owe::LightUniformOutput::LightingV1ColorRadius);
    EXPECT_FLOAT_EQ(color[usize()], 0.0f);
    EXPECT_FLOAT_EQ(color[usize(1)], 1.0f);
    auto direction = scene_test::Capture(frame, source, owe::LightUniformOutput::DirectionType);
    EXPECT_FLOAT_EQ(direction[usize(3)], static_cast<float>(owe::SceneLightType::Directional));
    parent->SetVisible(true);
    color = scene_test::Capture(frame, source, owe::LightUniformOutput::LightingV1ColorRadius);
    EXPECT_FLOAT_EQ(color[usize()], 1.0f);
    EXPECT_FLOAT_EQ(color[usize(1)], 0.0f);
}

// A tube light takes the light config's tube count, not the point lights': a scene with one tube
// light and no point lights still lights through the newer interface.
TEST(LightUniformSource, ATubeLightTakesTheTubeCount) {
    auto node = Arc<owe::SceneNode>::make();

    owe::SceneLight::Desc desc;
    desc.type      = owe::SceneLightType::Tube;
    desc.color     = { 1.0f, 1.0f, 1.0f };
    desc.intensity = 2.0f;
    owe::Scene scene;
    auto       light = Box<owe::SceneLight>::make(desc);
    light->setNode(node.as_ptr());
    (void)scene.RegisterLight(rstd::move(light));
    owe::LightKindLimits limits;
    limits.tube = u32(1);
    owe::LightUniformSource source(ref<owe::Scene>::from_raw_parts(&scene), Some(limits));
    owe::SceneFrame         frame;

    auto color = scene_test::Capture(frame, source, owe::LightUniformOutput::LightingV1ColorRadius);
    ASSERT_EQ(color.size(), usize(32));
    EXPECT_FLOAT_EQ(color[usize()], 2.0f);
}

// Scripts' thisScene.getCameraTransforms() is the scene's own camera and what scripts set, not
// where a camera path has moved the view (Wallpaper Engine's camera-script-read: a path holds the
// eye 3 to the side, scripts see 0).
TEST(SceneCamera, ScriptsSeeTheScenesCameraNotItsPath) {
    owe::Scene scene;
    auto       camera =
        Arc<owe::SceneCamera>::make(owe::SceneCamera::MakePerspective(1.0, 0.1, 1000.0, 50.0));
    camera->SetLookAt(Eigen::Vector3d(0, 0, 12), Eigen::Vector3d::Zero(), Eigen::Vector3d::UnitY());
    scene.RegisterCamera("global_perspective"_Str, camera.clone());
    ASSERT_TRUE(scene.SetActiveCamera("global_perspective"_str));
    scene.SetScriptCameraTransforms(camera->AuthoredTransforms());

    // a camera path moves the view
    camera->SetLookAt(
        Eigen::Vector3d(3, 0, 12), Eigen::Vector3d(3, 0, 0), Eigen::Vector3d::UnitY());
    auto seen = scene.ScriptCameraTransforms();
    ASSERT_TRUE(seen.is_some());
    EXPECT_DOUBLE_EQ(seen->eye.x(), 0.0);
    EXPECT_DOUBLE_EQ(seen->eye.z(), 12.0);

    // what a script sets, it sees back
    owe::SceneCameraTransforms moved;
    moved.eye    = Eigen::Vector3d(0, 0, 6);
    moved.center = Eigen::Vector3d::Zero();
    scene.SetScriptCameraTransforms(moved);
    EXPECT_DOUBLE_EQ(scene.ScriptCameraTransforms()->eye.z(), 6.0);
}

// Without a camera of its own recorded (a 2D scene), scripts see the active camera.
TEST(SceneCamera, ScriptsSeeTheActiveCameraWithoutASceneCamera) {
    owe::Scene scene;
    auto       camera =
        Arc<owe::SceneCamera>::make(owe::SceneCamera::MakePerspective(1.0, 0.1, 1000.0, 50.0));
    camera->SetLookAt(Eigen::Vector3d(1, 2, 3), Eigen::Vector3d::Zero(), Eigen::Vector3d::UnitY());
    scene.RegisterCamera("global"_Str, camera.clone());
    ASSERT_TRUE(scene.SetActiveCamera("global"_str));
    auto seen = scene.ScriptCameraTransforms();
    ASSERT_TRUE(seen.is_some());
    EXPECT_DOUBLE_EQ(seen->eye.x(), 1.0);
}

// As in Wallpaper Engine: the newer light interface gets as many lights of each kind as the light
// config counts (none without a config), and a hidden light takes no slot. The old arrays get
// their lights whatever the config counts.
TEST(LightUniformSource, LightConfigCountsEachKind) {
    owe::SceneNode node;
    owe::Scene     scene;
    auto           add = [&](owe::SceneLightType type, bool old_kind, bool visible) {
        owe::SceneLight::Desc desc;
        desc.type     = type;
        desc.color    = { 1.0f, 1.0f, 1.0f };
        desc.old_kind = old_kind;
        auto light    = Box<owe::SceneLight>::make(desc);
        light->setNode(&node);
        light->setRuntimeVisible(visible);
        (void)scene.RegisterLight(rstd::move(light));
    };
    add(owe::SceneLightType::Point, false, false);
    add(owe::SceneLightType::Point, false, true);
    add(owe::SceneLightType::Point, true, true);
    add(owe::SceneLightType::Spot, false, true);
    owe::SceneFrame frame;

    owe::LightUniformSource counted(ref<owe::Scene>::from_raw_parts(&scene),
                                    Some(owe::LightKindLimits { .point = u32(1), .spot = u32(1) }));
    auto v1   = scene_test::Capture(frame, counted, owe::LightUniformOutput::LightingV1ColorRadius);
    auto type = scene_test::Capture(frame, counted, owe::LightUniformOutput::DirectionType);
    auto old  = scene_test::Capture(frame, counted, owe::LightUniformOutput::ColorRadius);
    // Lighting V1's own slots: the one point light (the hidden one took no slot), then the spot
    // light; the second point light and the old kind take none
    ASSERT_EQ(v1.size(), usize(32));
    EXPECT_FLOAT_EQ(v1[usize(0)], 1.0f);
    EXPECT_FLOAT_EQ(v1[usize(4)], 1.0f);
    EXPECT_FLOAT_EQ(v1[usize(8)], 0.0f);
    // the old arrays' slots: the lights that light, the type only for one Lighting V1 lights
    EXPECT_FLOAT_EQ(type[usize(7)], -1.0f);
    EXPECT_FLOAT_EQ(type[usize(11)], static_cast<float>(owe::SceneLightType::Spot));
    EXPECT_FLOAT_EQ(old[usize(4)], 1.0f);

    owe::LightUniformSource unconfigured(ref<owe::Scene>::from_raw_parts(&scene),
                                         Some(owe::LightKindLimits {}));
    auto                    none =
        scene_test::Capture(frame, unconfigured, owe::LightUniformOutput::LightingV1ColorRadius);
    for (usize index {}; index < none.size(); ++index) EXPECT_FLOAT_EQ(none[index], 0.0f);
}

// Measured in Wallpaper Engine (model-light-old-kind): the newer light interface leaves lights of
// the old kind out, and they take none of the light config's slots. Of a "point" light and an
// "lpoint" one after it, with one point light in the config, the "lpoint" one lights the model.
TEST(LightUniformSource, OldKindTakesNoLightingV1Slot) {
    owe::SceneNode        node;
    owe::SceneLight::Desc older_desc;
    older_desc.color    = { 0.0f, 0.0f, 1.0f };
    older_desc.old_kind = true;
    owe::SceneLight::Desc newer_desc;
    newer_desc.color = { 1.0f, 0.0f, 0.0f };
    owe::Scene scene;
    for (const auto* desc : { &older_desc, &newer_desc }) {
        auto light = Box<owe::SceneLight>::make(*desc);
        light->setNode(&node);
        (void)scene.RegisterLight(rstd::move(light));
    }
    owe::LightUniformSource source(ref<owe::Scene>::from_raw_parts(&scene),
                                   Some(owe::LightKindLimits { .point = u32(1) }));
    owe::SceneFrame         frame;

    auto v1   = scene_test::Capture(frame, source, owe::LightUniformOutput::LightingV1ColorRadius);
    auto type = scene_test::Capture(frame, source, owe::LightUniformOutput::DirectionType);
    // Lighting V1's first slot is the "lpoint" one's (red)
    EXPECT_FLOAT_EQ(v1[usize(0)], 1.0f);
    EXPECT_FLOAT_EQ(v1[usize(2)], 0.0f);
    EXPECT_FLOAT_EQ(v1[usize(4)], 0.0f);
    EXPECT_FLOAT_EQ(type[usize(3)], -1.0f);
    EXPECT_FLOAT_EQ(type[usize(7)], static_cast<float>(owe::SceneLightType::Point));
}

// Wallpaper Engine's light frames are normalised with its fast inverse square root (the bit trick
// with 0x5f375a86 and one Newton step), which returns 0.99831 for 1: a cascade's axes are that much
// shorter than unit, so its square covers 1 / 0.99831 = 1.0017 times the authored width.
static float WeUnitAxisLength() {
    const float input = 1.0f;
    uint32_t    bits;
    std::memcpy(&bits, &input, sizeof bits);
    bits = 0x5f375a86u - (bits >> 1);
    float y;
    std::memcpy(&y, &bits, sizeof y);
    return y * (1.5f - 0.5f * input * y * y);
}

TEST(ShadowUniformSource, CascadeAxesAreWallpaperEnginesFastInverseSquareRoots) {
    EXPECT_NEAR(WeUnitAxisLength(), 0.9983081f, 1e-7f);
}

TEST(ShadowUniformSource, UsesAuthoredCascadeExtentAndLightObjectFrame) {
    auto camera =
        Arc<owe::SceneCamera>::make(owe::SceneCamera::MakePerspective(1.0, 0.1, 1000.0, 50.0));
    camera->SetLookAt(Eigen::Vector3d::Zero(), -Eigen::Vector3d::UnitZ(), Eigen::Vector3d::UnitY());

    auto                  light_node = Arc<owe::SceneNode>::make();
    owe::SceneLight::Desc desc;
    desc.type                 = owe::SceneLightType::Directional;
    desc.cast_shadow          = true;
    desc.cascade_distances[0] = 10.0f;
    desc.cascade_distances[1] = 20.0f;
    desc.cascade_distances[2] = 40.0f;
    desc.shadow_view          = i32();
    owe::Scene scene;
    auto       light = Box<owe::SceneLight>::make(desc);
    light->setNode(light_node.as_ptr());
    (void)scene.RegisterLight(rstd::move(light));
    // the cascades' squares in a two-column atlas
    auto transforms = Vec<float>::make();
    for (float value : { 0.0f, 0.0f, 0.5f, 0.5f, 0.5f, 0.0f, 0.5f, 0.5f, 0.0f, 0.5f, 0.5f, 0.5f })
        transforms.push(float(value));
    owe::ShadowUniformSource source(
        rstd::move(camera), ref<owe::Scene>::from_raw_parts(&scene), rstd::move(transforms));

    owe::SceneFrame frame;
    auto            matrices =
        scene_test::Capture(frame, source, owe::ShadowUniformOutput::ViewProjectionMatrices);
    ASSERT_EQ(matrices.size(), usize(96));
    const float axis = WeUnitAxisLength();
    EXPECT_NEAR(matrices[usize(8)], 0.2f * axis, 1e-6f);
    EXPECT_NEAR(matrices[usize(5)], 0.2f * axis, 1e-6f);
    EXPECT_NEAR(matrices[usize(2)], -axis / 80.0f, 1e-6f);
    EXPECT_NEAR(matrices[usize(12)], 1.0f * axis, 1e-3f);
    EXPECT_NEAR(matrices[usize(14)], 0.5f * axis, 1e-3f);
    EXPECT_NEAR(matrices[usize(16 + 8)], 0.1f * axis, 1e-6f);
    EXPECT_NEAR(matrices[usize(32 + 8)], 0.05f * axis, 1e-6f);
    EXPECT_FLOAT_EQ(matrices[usize(48)], 0.0f);

    auto atlas = scene_test::Capture(frame, source, owe::ShadowUniformOutput::AtlasTransforms);
    ASSERT_EQ(atlas.size(), usize(12));
    EXPECT_FLOAT_EQ(atlas[usize()], 0.0f);
    EXPECT_FLOAT_EQ(atlas[usize(2)], 0.5f);
    EXPECT_FLOAT_EQ(atlas[usize(4)], 0.5f);
    EXPECT_FLOAT_EQ(atlas[usize(8)], 0.0f);
    EXPECT_FLOAT_EQ(atlas[usize(9)], 0.5f);
}

// Every shadowed light's views sit at its own place in one list, which each light slot points into
// (-1: no shadow map).
// A light's shadow views sit in the slot the light takes, and the slots go to the lights that
// light: Ocarina of Time's sun comes after four torch lights in a hidden layer.
TEST(ShadowUniformSource, HiddenLightsLeaveTheirSlotsToTheOthers) {
    auto camera =
        Arc<owe::SceneCamera>::make(owe::SceneCamera::MakePerspective(1.0, 0.1, 1000.0, 50.0));
    camera->SetLookAt(Eigen::Vector3d::Zero(), -Eigen::Vector3d::UnitZ(), Eigen::Vector3d::UnitY());

    auto torches = Arc<owe::SceneNode>::make();
    torches->SetVisible(false);
    Vec<Arc<owe::SceneNode>>  torch_nodes;
    Vec<Box<owe::SceneLight>> torch_lights;
    owe::SceneLight::Desc     torch;
    torch.type = owe::SceneLightType::Point;
    for (int index = 0; index < 4; ++index) {
        torch_nodes.push(Arc<owe::SceneNode>::make());
        torches->AppendChild(torch_nodes.last_mut().unwrap()->clone());
        torch_lights.push(Box<owe::SceneLight>::make(torch));
        (*torch_lights.last_mut().unwrap())->setNode(torch_nodes.last_mut().unwrap()->as_ptr());
    }
    auto                  sun_node = Arc<owe::SceneNode>::make();
    owe::SceneLight::Desc sun_desc;
    sun_desc.type                 = owe::SceneLightType::Directional;
    sun_desc.cast_shadow          = true;
    sun_desc.cascade_distances[0] = 10.0f;
    sun_desc.shadow_view          = i32(0);
    auto sun                      = Box<owe::SceneLight>::make(sun_desc);
    sun->setNode(sun_node.as_ptr());
    owe::Scene scene;
    for (auto& light : torch_lights) (void)scene.RegisterLight(rstd::move(light));
    (void)scene.RegisterLight(rstd::move(sun));
    auto transforms = Vec<float>::make();
    for (int value = 0; value < 12; ++value) transforms.push(float(value) / 12.0f);
    owe::ShadowUniformSource source(
        rstd::move(camera), ref<owe::Scene>::from_raw_parts(&scene), rstd::move(transforms));

    owe::SceneFrame frame;
    auto slots = scene_test::Capture(frame, source, owe::ShadowUniformOutput::LightViews);
    ASSERT_EQ(slots.size(), usize(8));
    EXPECT_FLOAT_EQ(slots[usize()], 0.0f);
    for (usize slot { 1 }; slot < usize(8); ++slot)
        EXPECT_FLOAT_EQ(slots[slot], -1.0f) << "slot " << slot.to_primitive();
}

TEST(ShadowUniformSource, EachShadowedLightHasItsViews) {
    auto camera =
        Arc<owe::SceneCamera>::make(owe::SceneCamera::MakePerspective(1.0, 0.1, 1000.0, 50.0));
    camera->SetLookAt(Eigen::Vector3d::Zero(), -Eigen::Vector3d::UnitZ(), Eigen::Vector3d::UnitY());

    auto                  point_node = Arc<owe::SceneNode>::make();
    owe::SceneLight::Desc point_desc;
    point_desc.type = owe::SceneLightType::Point;
    owe::Scene scene;
    auto       point = Box<owe::SceneLight>::make(point_desc);
    point->setNode(point_node.as_ptr());
    (void)scene.RegisterLight(rstd::move(point));
    auto                  sun_node = Arc<owe::SceneNode>::make();
    owe::SceneLight::Desc sun_desc;
    sun_desc.type                 = owe::SceneLightType::Directional;
    sun_desc.cast_shadow          = true;
    sun_desc.cascade_distances[0] = 10.0f;
    sun_desc.shadow_view          = i32(2);
    auto sun                      = Box<owe::SceneLight>::make(sun_desc);
    sun->setNode(sun_node.as_ptr());
    (void)scene.RegisterLight(rstd::move(sun));
    auto transforms = Vec<float>::make();
    for (int value = 0; value < 20; ++value) transforms.push(float(value) / 20.0f);
    owe::ShadowUniformSource source(
        rstd::move(camera), ref<owe::Scene>::from_raw_parts(&scene), rstd::move(transforms));

    owe::SceneFrame frame;
    auto slots = scene_test::Capture(frame, source, owe::ShadowUniformOutput::LightViews);
    ASSERT_EQ(slots.size(), usize(8));
    EXPECT_FLOAT_EQ(slots[usize()], -1.0f);
    EXPECT_FLOAT_EQ(slots[usize(1)], 2.0f);
    for (usize slot { 2 }; slot < usize(8); ++slot) EXPECT_FLOAT_EQ(slots[slot], -1.0f);

    auto cascades =
        scene_test::Capture(frame, source, owe::ShadowUniformOutput::ViewProjectionMatrices);
    auto views = scene_test::Capture(frame, source, owe::ShadowUniformOutput::Views);
    ASSERT_EQ(views.size(), usize(24 * 16));
    for (usize value {}; value < usize(32); ++value) EXPECT_FLOAT_EQ(views[value], 0.0f);
    for (usize value {}; value < usize(48); ++value)
        EXPECT_FLOAT_EQ(views[usize(32) + value], cascades[value]);
    EXPECT_FLOAT_EQ(views[usize(80)], 0.0f);

    auto atlas = scene_test::Capture(frame, source, owe::ShadowUniformOutput::ViewAtlasTransforms);
    ASSERT_EQ(atlas.size(), usize(24 * 4));
    for (usize value {}; value < usize(20); ++value)
        EXPECT_FLOAT_EQ(atlas[value], float(value.to_primitive()) / 20.0f);
    EXPECT_FLOAT_EQ(atlas[usize(20)], 0.0f);
}

// A point light's lookup reads its faces' rows a third of its square apart, though the faces are
// drawn floor(tile / 3) rows high: the square's height in its transform is the whole square's (256,
// not 3 * 85), which is what puts Wallpaper Engine's shadow a row higher than a lookup of 255.
TEST(ShadowAtlasTransforms, PointLightsHoldTheirWholeSquare) {
    auto make_viewport = [](int x, int y, int width, int height) {
        return owe::SceneShadowViewport {
            .x              = rstd::f32(float(x)),
            .y              = rstd::f32(float(y + height)),
            .width          = rstd::f32(float(width)),
            .height         = rstd::f32(-float(height)),
            .scissor_x      = rstd::i32(x),
            .scissor_y      = rstd::i32(y),
            .scissor_width  = rstd::u32(unsigned(width)),
            .scissor_height = rstd::u32(unsigned(height)),
        };
    };
    auto point = Vec<owe::SceneShadowViewport>::make();
    for (int face = 0; face < 6; ++face)
        point.push(make_viewport(256 + (face % 2) * 128, (face / 2) * 85, 128, 85));
    auto spot = Vec<owe::SceneShadowViewport>::make();
    spot.push(make_viewport(0, 0, 256, 256));
    auto definitions = Vec<owe::SceneShadowDefinition>::make();
    definitions.push(owe::SceneShadowDefinition {
        .target      = String::make("_rt_shadowAtlas"_str),
        .viewports   = rstd::move(spot),
        .light_id    = rstd::i32(1),
        .view_offset = rstd::u32(0),
        .type        = owe::SceneLightType::Spot,
    });
    definitions.push(owe::SceneShadowDefinition {
        .target      = String::make("_rt_shadowAtlas"_str),
        .viewports   = rstd::move(point),
        .light_id    = rstd::i32(2),
        .view_offset = rstd::u32(1),
        .type        = owe::SceneLightType::Point,
    });

    const auto transforms = owe::ShadowAtlasTransforms(definitions.as_slice(), 512.0f, 256.0f);
    ASSERT_EQ(transforms.len(), usize(7 * 4));
    // the spot's square
    EXPECT_FLOAT_EQ(transforms[usize(2)], 0.5f);
    EXPECT_FLOAT_EQ(transforms[usize(3)], 1.0f);
    // each face of the point light: the whole square's corner and size, 256 of 512 by 256 of 256
    for (usize face {}; face < usize(6); ++face) {
        const usize at = usize(4) + face * usize(4);
        EXPECT_FLOAT_EQ(transforms[at], 0.5f) << face.to_primitive();
        EXPECT_FLOAT_EQ(transforms[at + usize(1)], 0.0f) << face.to_primitive();
        EXPECT_FLOAT_EQ(transforms[at + usize(2)], 0.5f) << face.to_primitive();
        EXPECT_FLOAT_EQ(transforms[at + usize(3)], 1.0f) << face.to_primitive();
    }
}

// A spot light's view looks along it and sees its outer cone, from 0.05 to its radius; nearer is
// deeper, as the casters keep the greater depth.
TEST(ShadowUniformSource, SpotLightSeesItsConeFromNearToRadius) {
    auto camera =
        Arc<owe::SceneCamera>::make(owe::SceneCamera::MakePerspective(1.0, 0.1, 1000.0, 50.0));
    camera->SetLookAt(Eigen::Vector3d::Zero(), -Eigen::Vector3d::UnitZ(), Eigen::Vector3d::UnitY());
    auto                  spot_node = Arc<owe::SceneNode>::make(Eigen::Vector3f(1.0f, 2.0f, 5.0f),
                                                                Eigen::Vector3f::Ones(),
                                                                Eigen::Vector3f(0.3f, 1.2f, 0.0f),
                                                                "spot"_str);
    owe::SceneLight::Desc desc;
    desc.type           = owe::SceneLightType::Spot;
    desc.cast_shadow    = true;
    desc.radius         = 10.0f;
    desc.outer_cone_cos = std::cos(30.0f * 3.14159265f / 180.0f);
    desc.shadow_view    = i32();
    owe::Scene scene;
    auto       spot = Box<owe::SceneLight>::make(desc);
    spot->setNode(spot_node.as_ptr());
    (void)scene.RegisterLight(rstd::move(spot));
    owe::ShadowUniformSource source(
        rstd::move(camera), ref<owe::Scene>::from_raw_parts(&scene), Vec<float>::make());

    owe::SceneFrame frame;
    auto slots = scene_test::Capture(frame, source, owe::ShadowUniformOutput::LightViews);
    EXPECT_FLOAT_EQ(slots[usize()], 0.0f);
    auto            views = scene_test::Capture(frame, source, owe::ShadowUniformOutput::Views);
    Eigen::Matrix4f view_projection;
    for (int value = 0; value < 16; ++value) view_projection.data()[value] = views[usize(value)];

    spot_node->UpdateTrans();
    const Eigen::Matrix4d model    = spot_node->ModelTrans();
    const Eigen::Vector3f position = model.block<3, 1>(0, 3).cast<float>();
    const Eigen::Vector3f forward =
        (model.block<3, 3>(0, 0) * Eigen::Vector3d::UnitX()).normalized().cast<float>();
    const Eigen::Vector3f side    = forward.cross(Eigen::Vector3f::UnitY()).normalized();
    const auto            project = [&](const Eigen::Vector3f& point) {
        const Eigen::Vector4f clip = view_projection * point.homogeneous();
        return Eigen::Vector3f(clip.x() / clip.w(), clip.y() / clip.w(), clip.z() / clip.w());
    };
    const auto ahead = project(position + forward * 5.0f);
    EXPECT_NEAR(ahead.x(), 0.0f, 1e-4f);
    EXPECT_NEAR(ahead.y(), 0.0f, 1e-4f);
    EXPECT_NEAR(ahead.z(), 0.05f * 5.0f / (5.0f * 9.95f), 1e-5f);
    EXPECT_NEAR(project(position + forward * 0.05f).z(), 1.0f, 1e-4f);
    EXPECT_NEAR(project(position + forward * 10.0f).z(), 0.0f, 1e-4f);
    // the cone's edge is the view's edge
    const auto edge =
        project(position + forward * 5.0f + side * (5.0f * std::tan(30.0f * 3.14159265f / 180.0f)));
    EXPECT_NEAR(std::abs(edge.x()), 1.0f, 1e-4f);
    EXPECT_NEAR(edge.y(), 0.0f, 1e-4f);
}

// A point light's six views look down +x, -x, +y, -y, +z and -z from it, turned as the stock point
// lookup (CalculateProjectedCoordsPoint) expects, 94 degrees wide at medium shadows (its 0.47
// compensation); its light slot carries the depth terms the lookup projects with, from
// `lightsourcesize` (at least 0.05) to its radius, nearer deeper.
TEST(ShadowUniformSource, PointLightSeesSixFacesFromItsSizeToRadius) {
    struct Case {
        owe::ShadowQuality quality;
        float              degrees; // half the faces' width
    };
    const Case cases[] { { owe::ShadowQuality::Medium, 47.0f },
                         { owe::ShadowQuality::High, 46.0f },
                         { owe::ShadowQuality::Ultra, 45.6f } };
    for (const auto& [quality, degrees] : cases) {
        auto camera =
            Arc<owe::SceneCamera>::make(owe::SceneCamera::MakePerspective(1.0, 0.1, 1000.0, 50.0));
        camera->SetLookAt(
            Eigen::Vector3d::Zero(), -Eigen::Vector3d::UnitZ(), Eigen::Vector3d::UnitY());
        auto point_node = Arc<owe::SceneNode>::make(Eigen::Vector3f(1.0f, 2.0f, 3.0f),
                                                    Eigen::Vector3f::Ones(),
                                                    Eigen::Vector3f::Zero(),
                                                    "point"_str);
        owe::SceneLight::Desc desc;
        desc.type              = owe::SceneLightType::Point;
        desc.cast_shadow       = true;
        desc.radius            = 10.0f;
        desc.light_source_size = 0.2f;
        desc.shadow_view       = i32(2);
        owe::Scene scene;
        auto       point = Box<owe::SceneLight>::make(desc);
        point->setNode(point_node.as_ptr());
        (void)scene.RegisterLight(rstd::move(point));
        owe::ShadowUniformSource source(rstd::move(camera),
                                        ref<owe::Scene>::from_raw_parts(&scene),
                                        Vec<float>::make(),
                                        quality);

        owe::SceneFrame frame;
        auto slots = scene_test::Capture(frame, source, owe::ShadowUniformOutput::LightViews);
        EXPECT_FLOAT_EQ(slots[usize()], 2.0f);
        const float nearz = 0.2f, farz = 10.0f;
        auto        projections =
            scene_test::Capture(frame, source, owe::ShadowUniformOutput::PointProjections);
        ASSERT_EQ(projections.size(), usize(32));
        EXPECT_NEAR(projections[usize()], nearz / (farz - nearz), 1e-6f);
        EXPECT_NEAR(projections[usize(1)], nearz * farz / (farz - nearz), 1e-6f);
        EXPECT_FLOAT_EQ(projections[usize(2)], -1.0f);
        EXPECT_FLOAT_EQ(projections[usize(3)], 0.0f);

        auto views = scene_test::Capture(frame, source, owe::ShadowUniformOutput::Views);
        const Eigen::Vector3f light(1.0f, 2.0f, 3.0f);
        // each face's direction, sideways and upwards axes
        const float faces[6][3][3] = {
            { { 1, 0, 0 }, { 0, 0, 1 }, { 0, 1, 0 } },  { { -1, 0, 0 }, { 0, 0, -1 }, { 0, 1, 0 } },
            { { 0, 1, 0 }, { 1, 0, 0 }, { 0, 0, 1 } },  { { 0, -1, 0 }, { 1, 0, 0 }, { 0, 0, -1 } },
            { { 0, 0, 1 }, { -1, 0, 0 }, { 0, 1, 0 } }, { { 0, 0, -1 }, { 1, 0, 0 }, { 0, 1, 0 } },
        };
        // the faces are wider than a cube's (94, 92 and 91.2 degrees), as the lookup's 0.47, 0.48
        // and 0.49 compensation at medium, high and ultra shadows undoes
        const float focal = 1.0f / std::tan(degrees * 3.14159265f / 180.0f);
        for (int face = 0; face < 6; ++face) {
            Eigen::Matrix4f view_projection;
            for (int value = 0; value < 16; ++value)
                view_projection.data()[value] = views[usize((2 + face) * 16 + value)];
            const Eigen::Vector3f ahead(faces[face][0][0], faces[face][0][1], faces[face][0][2]);
            const Eigen::Vector3f side(faces[face][1][0], faces[face][1][1], faces[face][1][2]);
            const Eigen::Vector3f up(faces[face][2][0], faces[face][2][1], faces[face][2][2]);
            const Eigen::Vector4f clip =
                view_projection * (light + ahead * 3.0f + side * 0.6f + up * 0.3f).homogeneous();
            EXPECT_NEAR(clip.x() / clip.w(), focal * 0.6f / 3.0f, 1e-4f) << face;
            EXPECT_NEAR(clip.y() / clip.w(), focal * 0.3f / 3.0f, 1e-4f) << face;
            EXPECT_NEAR(clip.z() / clip.w(), nearz * (farz - 3.0f) / (3.0f * (farz - nearz)), 1e-5f)
                << face;
        }
    }
}

TEST(TextureUniformSource, PublishesUnreducedTextureScale) {
    owe::TextureUniformSource source;
    scene_test::ShapeSink     binding_sink;
    auto                      bindings = rstd::dyn<owe::UniformBindingSink>::from_ref(binding_sink);
    ASSERT_TRUE(source.Describe(bindings.as_mut_ref()).is_ok());
    ASSERT_TRUE(binding_sink.found_texture_reduction);
    EXPECT_EQ(binding_sink.texture_reduction_shape.scalar, owe::UniformScalarType::Float32);
    EXPECT_EQ(binding_sink.texture_reduction_shape.kind, owe::UniformValueKind::Linear);
    EXPECT_EQ(binding_sink.texture_reduction_shape.min_elements, u32(1));
    EXPECT_EQ(binding_sink.texture_reduction_shape.max_elements, u32(1));

    owe::SceneFrame frame;
    auto scale = scene_test::Capture(frame, source, owe::TextureUniformOutput::ReductionScale);
    ASSERT_EQ(scale.size(), usize(1));
    EXPECT_FLOAT_EQ(scale[usize()], 1.0f);
}

TEST(TextureUniformSource, StaticTextureUsesIdentityTransform) {
    owe::SceneFrame                    frame;
    scene_test::StaticTextureResources resources;
    scene_test::UpdateContext          context_impl(frame, resources);
    owe::TextureUniformSource          source;
    scene_test::UniformSink            sink_impl(owe::TextureRotationOutput(0));
    auto context = rstd::dyn<owe::UniformUpdateContext>::from_ref(context_impl);
    auto sink    = rstd::dyn<owe::UniformValueSink>::from_ref(sink_impl);

    auto result = source.Evaluate(context.as_ref(), sink.as_mut_ref());

    ASSERT_TRUE(result.is_ok());
    ASSERT_TRUE(sink_impl.Written());
    const auto& rotation = sink_impl.Value();
    ASSERT_EQ(rotation.size(), usize(4));
    EXPECT_FLOAT_EQ(rotation[usize()], 1.0f);
    EXPECT_FLOAT_EQ(rotation[usize(1)], 0.0f);
    EXPECT_FLOAT_EQ(rotation[usize(2)], 0.0f);
    EXPECT_FLOAT_EQ(rotation[usize(3)], 1.0f);
}

TEST(TextureUniformSource, PublishesSampleTexelExtent) {
    owe::SceneFrame                    frame;
    scene_test::StaticTextureResources resources;
    scene_test::UpdateContext          context_impl(frame, resources);
    owe::TextureUniformSource          source;
    scene_test::UniformSink            sink_impl(owe::TextureTexelOutput(0));
    auto context = rstd::dyn<owe::UniformUpdateContext>::from_ref(context_impl);
    auto sink    = rstd::dyn<owe::UniformValueSink>::from_ref(sink_impl);

    auto result = source.Evaluate(context.as_ref(), sink.as_mut_ref());

    ASSERT_TRUE(result.is_ok());
    ASSERT_TRUE(sink_impl.Written());
    const auto& texel = sink_impl.Value();
    ASSERT_EQ(texel.size(), usize(4));
    EXPECT_FLOAT_EQ(texel[usize()], 1.0f / 512.0f);
    EXPECT_FLOAT_EQ(texel[usize(1)], 1.0f / 512.0f);
    EXPECT_FLOAT_EQ(texel[usize(2)], 512.0f);
    EXPECT_FLOAT_EQ(texel[usize(3)], 512.0f);
}

TEST(AudioResponseDemand, AggregatesLeasesAndHonorsRuntimeGate) {
    owe::AudioResponseDemand demand;
    std::vector<bool>        changes;
    demand.SetCallback([&changes](bool active) {
        changes.push_back(active);
    });
    ASSERT_EQ(changes, (std::vector<bool> { false }));

    auto first  = rstd::Some(demand.Acquire());
    auto second = rstd::Some(demand.Acquire());
    EXPECT_TRUE(demand.Active());
    EXPECT_EQ(changes, (std::vector<bool> { false, true }));
    first = rstd::None();
    EXPECT_TRUE(demand.Active());
    second = rstd::None();
    EXPECT_FALSE(demand.Active());
    EXPECT_EQ(changes, (std::vector<bool> { false, true, false }));

    auto gated = rstd::Some(demand.Acquire());
    demand.SetEnabled(false);
    demand.SetEnabled(true);
    gated = rstd::None();
    EXPECT_EQ(changes, (std::vector<bool> { false, true, false, true, false, true, false }));
}

TEST(AudioResponseDemand, ReconcilesLeaseOwnerReplacementAtomically) {
    owe::AudioResponseDemand demand;
    std::vector<bool>        changes;
    demand.SetCallback([&changes](bool active) {
        changes.push_back(active);
    });

    auto lease = rstd::Some(demand.Acquire());
    ASSERT_EQ(changes, (std::vector<bool> { false, true }));
    {
        auto reconciliation = demand.BeginReconciliation();
        lease               = rstd::None();
        lease               = rstd::Some(demand.Acquire());
        EXPECT_TRUE(demand.Active());
    }
    EXPECT_EQ(changes, (std::vector<bool> { false, true }));

    {
        auto outer = demand.BeginReconciliation();
        {
            auto inner = demand.BeginReconciliation();
            lease      = rstd::None();
        }
        EXPECT_FALSE(demand.Active());
        EXPECT_EQ(changes, (std::vector<bool> { false, true }));
    }
    EXPECT_EQ(changes, (std::vector<bool> { false, true, false }));

    {
        auto reconciliation = demand.BeginReconciliation();
        lease               = rstd::Some(demand.Acquire());
    }
    EXPECT_EQ(changes, (std::vector<bool> { false, true, false, true }));
}

TEST(SceneAudioAverage, SharesAtomicStateWithStreamOwner) {
    owe::Scene scene;
    auto       stream_owner = scene.AudioAverageHandle();

    stream_owner->Store(usize(3), f32(0.75f));

    EXPECT_FLOAT_EQ(scene.AudioAverage(usize(3)).to_primitive(), 0.75f);
}

TEST(SceneParserSoundScript, UserPropertyCanStartSilentSoundFromVolumeField) {
    auto document = owe::wpscene::ParseSceneDocumentJson(
        R"JSON({
            "camera": {},
            "general": {},
            "objects": [
                {
                    "id": 1,
                    "name": "BGM Controller",
                    "sound": ["sounds/controller.mp3"],
                    "startsilent": true,
                    "volume": {
                        "value": 0.7,
                        "script": "export function applyUserProperties(properties) { if (properties.song_selection) thisScene.getLayer('BGM Target').play(); } export function update(value) { return value * 0.5; }"
                    }
                },
                {
                    "id": 2,
                    "name": "BGM Target",
                    "sound": ["sounds/target.mp3"],
                    "startsilent": true,
                    "volume": 0.7
                }
            ]
        })JSON"_str,
        owe::wpscene::kSceneVersionUnknown);
    ASSERT_TRUE(document.is_some());

    owe::fs::VFS                vfs;
    wavsen::audio::SoundManager sound_manager;
    owe::SceneParser            parser;
    auto                        parsed = parser.Parse(
        "sound-script"_str,
        ref<owe::wpscene::SceneDocument>::from_raw_parts(rstd::addressof(*document)),
        mut_ref<owe::fs::VFS>::from_raw_parts(rstd::addressof(vfs)),
        mut_ref<wavsen::audio::SoundManager>::from_raw_parts(rstd::addressof(sound_manager)));
    ASSERT_TRUE(parsed.is_ok());

    auto scene      = rstd::move(parsed).unwrap();
    auto controller = scene.scene->RootMut()->FindByName("BGM Controller"_str);
    auto target     = scene.scene->RootMut()->FindByName("BGM Target"_str);
    ASSERT_NE(controller, nullptr);
    ASSERT_NE(target, nullptr);
    EXPECT_FALSE(target->IsPlaying());

    auto property = rstd::json::from_str(R"({"type":"combo","value":"0"})"_str).unwrap();
    owe::script::SetSceneUserProperty(*scene.scene, "song_selection"_str, property);
    EXPECT_TRUE(target->IsPlaying());

    owe::script::TickSceneScripts(*scene.scene, owe::script::FrameInputs {});
    EXPECT_FLOAT_EQ(controller->Volume(), 0.35f);
}

TEST(SceneParserBindings, OwnsKeysAndNamesAfterDocumentDestruction) {
    auto document = owe::wpscene::ParseSceneDocumentJson(R"({
        "camera":{},
        "general":{
            "clearcolor":{"value":"0 0 0","user":"background"},
            "cameraparallaxamount":{"value":0.5,"user":"amount"},
            "camerashakeamplitude":{"value":0.5,"user":"shake"}
        },
        "objects":[
            {"id":1,"name":"parent","visible":{"value":false,"user":"enabled"}},
            {"id":2,"name":"child","parent":1,"text":""}
        ]
    })"_str,
                                                         owe::wpscene::kSceneVersionUnknown);
    ASSERT_TRUE(document.is_some());
    owe::fs::VFS                vfs;
    wavsen::audio::SoundManager sound_manager;
    owe::SceneParser            parser;
    auto                        parsed = parser.Parse(
        "binding-lifetime"_str,
        ref<owe::wpscene::SceneDocument>::from_raw_parts(rstd::addressof(*document)),
        mut_ref<owe::fs::VFS>::from_raw_parts(rstd::addressof(vfs)),
        mut_ref<wavsen::audio::SoundManager>::from_raw_parts(rstd::addressof(sound_manager)));
    ASSERT_TRUE(parsed.is_ok());
    auto scene  = rstd::move(parsed).unwrap();
    document    = None();
    auto parent = scene.scene->RootMut()->FindByName("parent"_str);
    auto child  = scene.scene->RootMut()->FindByName("child"_str);
    ASSERT_NE(parent, nullptr);
    ASSERT_NE(child, nullptr);
    EXPECT_EQ(parent->VisibleUserBinding().key, "enabled"_str);
    EXPECT_FALSE(parent->Visible());
    EXPECT_EQ(scene.scene->ClearColorUserKey(), "background"_str);
    auto value = owe::ParseJson("0.75"_str).unwrap();
    EXPECT_TRUE(scene.scene->ApplyUserPropertyBindings("amount"_str, value));
    EXPECT_TRUE(scene.scene->ApplyUserPropertyBindings("shake"_str, value));
    EXPECT_FALSE(scene.scene->ApplyUserPropertyBindings("missing"_str, value));
    scene.scene->ApplyUserNodeVisibilityBindings("enabled"_str,
                                                 owe::ParseJson("true"_str).unwrap());
    EXPECT_TRUE(parent->Visible());
}

namespace
{
// `count` point lights by the origin and then a sun, as Ocarina of Time's courtyard lists its
// torches before its sun.
struct PointsThenSun {
    Vec<Arc<owe::SceneNode>> nodes;
    owe::Scene               scene;

    explicit PointsThenSun(int count, bool sun_shadow = false) {
        owe::SceneLight::Desc point;
        point.type      = owe::SceneLightType::Point;
        point.color     = { 0.0f, 0.0f, 1.0f };
        point.intensity = 1.0f;
        for (int index = 0; index < count; ++index) add(point);
        owe::SceneLight::Desc sun;
        sun.type        = owe::SceneLightType::Directional;
        sun.color       = { 1.0f, 0.5f, 0.25f };
        sun.intensity   = 2.0f;
        sun.cast_shadow = sun_shadow;
        if (sun_shadow) {
            sun.cascade_distances[0] = 10.0f;
            sun.shadow_view          = i32(0);
        }
        add(sun);
    }
    void add(const owe::SceneLight::Desc& desc) {
        nodes.push(Arc<owe::SceneNode>::make());
        auto light = Box<owe::SceneLight>::make(desc);
        light->setNode(nodes.last_mut().unwrap()->as_ptr());
        (void)scene.RegisterLight(rstd::move(light));
    }
    auto refs() { return ref<owe::Scene>::from_raw_parts(&scene); }
};
} // namespace

// Wallpaper Engine lights every light its light config counts through the newer interface, not the
// first four: four point lights listed before a sun, with a config of four points and a
// directional, light with the sun too.
TEST(LightUniformSource, LightingV1LightsEveryLightTheConfigCounts) {
    PointsThenSun        scene(4);
    owe::LightKindLimits limits;
    limits.point       = u32(4);
    limits.directional = u32(1);
    owe::LightUniformSource source(scene.refs(), Some(limits));
    owe::SceneFrame         frame;

    auto types =
        scene_test::Capture(frame, source, owe::LightUniformOutput::LightingV1DirectionType);
    ASSERT_EQ(types.size(), usize(32));
    for (usize slot {}; slot < usize(4); ++slot)
        EXPECT_FLOAT_EQ(types[slot * usize(4) + usize(3)], 0.0f) << "slot " << slot.to_primitive();
    EXPECT_FLOAT_EQ(types[usize(19)], 2.0f);
    for (usize slot { 5 }; slot < usize(8); ++slot)
        EXPECT_FLOAT_EQ(types[slot * usize(4) + usize(3)], -1.0f) << "slot " << slot.to_primitive();

    auto color = scene_test::Capture(frame, source, owe::LightUniformOutput::LightingV1ColorRadius);
    ASSERT_EQ(color.size(), usize(32));
    EXPECT_FLOAT_EQ(color[usize(16)], 2.0f);
    EXPECT_FLOAT_EQ(color[usize(17)], 1.0f);
    EXPECT_FLOAT_EQ(color[usize(18)], 0.5f);
    auto position = scene_test::Capture(frame, source, owe::LightUniformOutput::LightingV1Position);
    ASSERT_EQ(position.size(), usize(24));
}

// A light the config has no more of its kind for takes no slot: the next light that fits takes it.
TEST(LightUniformSource, LightingV1SlotsSkipLightsBeyondTheirKindsCount) {
    PointsThenSun        scene(3);
    owe::LightKindLimits limits;
    limits.point       = u32(2);
    limits.directional = u32(1);
    owe::LightUniformSource source(scene.refs(), Some(limits));
    owe::SceneFrame         frame;

    auto types =
        scene_test::Capture(frame, source, owe::LightUniformOutput::LightingV1DirectionType);
    ASSERT_EQ(types.size(), usize(32));
    EXPECT_FLOAT_EQ(types[usize(3)], 0.0f);
    EXPECT_FLOAT_EQ(types[usize(7)], 0.0f);
    EXPECT_FLOAT_EQ(types[usize(11)], 2.0f);
    EXPECT_FLOAT_EQ(types[usize(15)], -1.0f);
}

// A light's shadow views sit in the slot it takes in the newer interface: the sun after four point
// lights, the fifth slot.
TEST(ShadowUniformSource, ALightsViewsFollowItsLightingV1Slot) {
    auto camera =
        Arc<owe::SceneCamera>::make(owe::SceneCamera::MakePerspective(1.0, 0.1, 1000.0, 50.0));
    camera->SetLookAt(Eigen::Vector3d::Zero(), -Eigen::Vector3d::UnitZ(), Eigen::Vector3d::UnitY());
    PointsThenSun        scene(4, true);
    owe::LightKindLimits limits;
    limits.point       = u32(4);
    limits.directional = u32(1);
    auto transforms    = Vec<float>::make();
    for (int value = 0; value < 12; ++value) transforms.push(float(value) / 12.0f);
    owe::ShadowUniformSource source(rstd::move(camera),
                                    scene.refs(),
                                    rstd::move(transforms),
                                    owe::ShadowQuality::Medium,
                                    Some(limits));

    owe::SceneFrame frame;
    auto slots = scene_test::Capture(frame, source, owe::ShadowUniformOutput::LightViews);
    ASSERT_EQ(slots.size(), usize(8));
    for (usize slot {}; slot < usize(8); ++slot)
        EXPECT_FLOAT_EQ(slots[slot], slot == usize(4) ? 0.0f : -1.0f)
            << "slot " << slot.to_primitive();
}
// namespace

TEST(SceneParserSoundScript, MusicSelectorSwitchesTracksAndBackFromNone) {
    CheckScriptMusicSelector("0"_str);
}

TEST(SceneParserSoundScript, MusicSelectorRestoresNonDefaultAndNoneSelections) {
    CheckScriptMusicSelector("1"_str);
    CheckScriptMusicSelector("2"_str);
}

TEST(SceneParserScript, FractionSliderPreservesAuthoredValue) {
    auto document = owe::wpscene::ParseSceneDocumentJson(
        R"JSON({
            "camera": {},
            "general": {},
            "objects": [{
                "id": 1,
                "name": "Clock Group",
                "scale": {
                    "script": "export var scriptProperties = createScriptProperties().addSlider({name: 'clock_size', value: 0.4, min: 0, max: 1}).finish(); export function update(value) { value.x = scriptProperties.clock_size / 10000; value.y = scriptProperties.clock_size / 10000; return value; }",
                    "scriptproperties": {
                        "clock_size": {"user": "clocksize", "value": 0.4}
                    },
                    "value": "0.00004 0.00004 0.00004"
                }
            }]
        })JSON"_str,
        owe::wpscene::kSceneVersionUnknown);
    ASSERT_TRUE(document.is_some());

    auto user_properties = rstd::json::Map::make();
    user_properties.insert(
        String::make("clocksize"_str),
        owe::ParseJson(R"({"type":"slider","fraction":true,"value":0.4})"_str).unwrap());

    owe::fs::VFS                vfs;
    wavsen::audio::SoundManager sound_manager;
    owe::SceneParser            parser;
    auto                        parsed = parser.Parse(
        "fraction-slider-scale"_str,
        ref<owe::wpscene::SceneDocument>::from_raw_parts(rstd::addressof(*document)),
        mut_ref<owe::fs::VFS>::from_raw_parts(rstd::addressof(vfs)),
        mut_ref<wavsen::audio::SoundManager>::from_raw_parts(rstd::addressof(sound_manager)),
        owe::SceneParseOptions {
            .user_properties =
                Some(ref<rstd::json::Map>::from_raw_parts(rstd::addressof(user_properties))),
        });
    ASSERT_TRUE(parsed.is_ok());

    auto scene = rstd::move(parsed).unwrap();
    auto group = scene.scene->RootMut()->FindByName("Clock Group"_str);
    ASSERT_NE(group, nullptr);

    owe::script::TickSceneScripts(*scene.scene, owe::script::FrameInputs {});
    EXPECT_FLOAT_EQ(group->Scale().x(), 0.00004f);
    EXPECT_FLOAT_EQ(group->Scale().y(), 0.00004f);
}

// engine.canvasSize is the scene's projection already while scripts' init runs (Wallpaper Engine's
// frame-time recorder, whose init places its cells from it, draws them in the top right of a
// 3840x2160 scene); owe's init saw 1920x1080.
TEST(SceneParserScript, InitSeesTheScenesCanvasSize) {
    auto document = owe::wpscene::ParseSceneDocumentJson(
        R"JSON({
            "camera": {},
            "general": {"orthogonalprojection": {"width": 3840, "height": 2160}},
            "objects": [
                {
                    "id": 90,
                    "name": "Controller",
                    "visible": {
                        "value": true,
                        "script": "export function init(value) { thisScene.createLayer({image: 'models/util/solidlayer.json', name: 'Probe', size: new Vec2(2, 2), origin: new Vec3(engine.canvasSize.x, engine.canvasSize.y, 0)}); return value; } export function update(value) { return value; }"
                    }
                }
            ]
        })JSON"_str,
        owe::wpscene::kSceneVersionUnknown);
    ASSERT_TRUE(document.is_some());

    auto assets = owe::fs::make_physical_fs(
        owe::fs::Path(rstd::cppstd::as_str(WAYWALLEN_ASSETS_DIR).unwrap()));
    ASSERT_TRUE(assets.is_ok());
    owe::fs::VFS vfs;
    ASSERT_TRUE(vfs.mount("/assets"_str, rstd::move(assets).unwrap_unchecked()).is_ok());

    wavsen::audio::SoundManager sound_manager;
    owe::SceneParser            parser;
    auto                        parsed = parser.Parse(
        "canvas-size-init"_str,
        ref<owe::wpscene::SceneDocument>::from_raw_parts(rstd::addressof(*document)),
        mut_ref<owe::fs::VFS>::from_raw_parts(rstd::addressof(vfs)),
        mut_ref<wavsen::audio::SoundManager>::from_raw_parts(rstd::addressof(sound_manager)));
    ASSERT_TRUE(parsed.is_ok());

    auto scene = rstd::move(parsed).unwrap();
    auto probe = scene.scene->RootMut()->FindByName("Probe"_str);
    ASSERT_NE(probe, nullptr);
    EXPECT_FLOAT_EQ(probe->Translate().x(), 3840.0f);
    EXPECT_FLOAT_EQ(probe->Translate().y(), 2160.0f);
}

// thisScene.createLayer(configuration, where): where is a zero-based index, or IScene.BEFORE / IScene.AFTER to put the new
// layer right beside thisLayer (the 2.9 weather controller keeps its particle copies in step with the layers they replace).
TEST(SceneParserScript, CreateLayerTakesAnIndexOrBeforeAndAfterThisLayer) {
    auto document = owe::wpscene::ParseSceneDocumentJson(
        R"JSON({
            "camera": {},
            "general": {},
            "objects": [
                {
                    "id": 1,
                    "name": "Driver",
                    "visible": {
                        "value": true,
                        "script": "export function init(value) { const make = name => ({image: 'models/util/solidlayer.json', name, size: new Vec2(2, 2)}); thisScene.createLayer(make('After'), IScene.AFTER); thisScene.createLayer(make('Before'), IScene.BEFORE); thisScene.createLayer(make('First'), 0); thisScene.createLayer(make('Last'), 99); return value; } export function update(value) { return value; }"
                    }
                },
                {"id": 2, "name": "B", "image": "models/util/solidlayer.json"},
                {"id": 3, "name": "C", "image": "models/util/solidlayer.json"}
            ]
        })JSON"_str,
        owe::wpscene::kSceneVersionUnknown);
    ASSERT_TRUE(document.is_some());

    auto assets = owe::fs::make_physical_fs(
        owe::fs::Path(rstd::cppstd::as_str(WAYWALLEN_ASSETS_DIR).unwrap()));
    ASSERT_TRUE(assets.is_ok());
    owe::fs::VFS vfs;
    ASSERT_TRUE(vfs.mount("/assets"_str, rstd::move(assets).unwrap_unchecked()).is_ok());

    wavsen::audio::SoundManager sound_manager;
    owe::SceneParser            parser;
    auto                        parsed = parser.Parse(
        "create-layer-index"_str,
        ref<owe::wpscene::SceneDocument>::from_raw_parts(rstd::addressof(*document)),
        mut_ref<owe::fs::VFS>::from_raw_parts(rstd::addressof(vfs)),
        mut_ref<wavsen::audio::SoundManager>::from_raw_parts(rstd::addressof(sound_manager)));
    ASSERT_TRUE(parsed.is_ok());

    auto scene = rstd::move(parsed).unwrap();
    // After goes right behind Driver, Before right in front of it, First to index 0 (the scene's own camera nodes are
    // children of the root too, so only the order is compared) and Last, past the end, to the end
    auto index_of = [&](const char* name) -> rstd::size_t {
        auto node = scene.scene->RootMut()->FindByName(rstd::cppstd::as_str(name).unwrap());
        EXPECT_NE(node, nullptr) << name;
        if (node == nullptr) return 0;
        auto index = scene.scene->LayerIndex(*node);
        EXPECT_TRUE(index.is_some()) << name;
        return index.is_some() ? index->to_primitive() : 0;
    };
    EXPECT_EQ(index_of("First"), 0u);
    EXPECT_EQ(index_of("Before") + 1, index_of("Driver"));
    EXPECT_EQ(index_of("Driver") + 1, index_of("After"));
    EXPECT_EQ(index_of("After") + 1, index_of("B"));
    EXPECT_EQ(index_of("B") + 1, index_of("C"));
    EXPECT_EQ(index_of("C") + 1, index_of("Last"));
}

TEST(SceneParserScript, DynamicObjectsUseSceneIdentity) {
    auto document = owe::wpscene::ParseSceneDocumentJson(
        R"JSON({
            "camera": {},
            "general": {},
            "objects": [
                {
                    "id": 90,
                    "name": "Controller",
                    "visible": {
                        "value": true,
                        "script": "let created; export function init(value) { created = thisScene.createLayer({size: '2 2'}); created.visible = false; return value; } export function update(value) { return value; }"
                    }
                },
                {"id": 7, "name": "Low"}
            ]
        })JSON"_str,
        owe::wpscene::kSceneVersionUnknown);
    ASSERT_TRUE(document.is_some());

    auto assets = owe::fs::make_physical_fs(
        owe::fs::Path(rstd::cppstd::as_str(WAYWALLEN_ASSETS_DIR).unwrap()));
    ASSERT_TRUE(assets.is_ok());
    owe::fs::VFS vfs;
    ASSERT_TRUE(vfs.mount("/assets"_str, rstd::move(assets).unwrap_unchecked()).is_ok());

    wavsen::audio::SoundManager sound_manager;
    owe::SceneParser            parser;
    auto                        parsed = parser.Parse(
        "dynamic-object-id"_str,
        ref<owe::wpscene::SceneDocument>::from_raw_parts(rstd::addressof(*document)),
        mut_ref<owe::fs::VFS>::from_raw_parts(rstd::addressof(vfs)),
        mut_ref<wavsen::audio::SoundManager>::from_raw_parts(rstd::addressof(sound_manager)));
    ASSERT_TRUE(parsed.is_ok());

    auto scene      = rstd::move(parsed).unwrap();
    auto controller = scene.scene->RootMut()->FindByName("Controller"_str);
    auto dynamic    = scene.scene->RootMut()->FindByName("__createLayer"_str);
    ASSERT_NE(controller, nullptr);
    ASSERT_NE(dynamic, nullptr);
    EXPECT_TRUE(dynamic->Identity().Valid());
    EXPECT_NE(dynamic->Identity().index, controller->Identity().index);
    EXPECT_TRUE(dynamic->WallpaperIdentity().is_none());
    EXPECT_EQ(dynamic->ID(), i32(-1));
    EXPECT_FALSE(dynamic->Visible());
    EXPECT_TRUE(scene.scene->ConsumeRenderGraphDirty());

    EXPECT_TRUE(scene.scene->SetNodeVisible(*dynamic, true));
    EXPECT_TRUE(scene.scene->SetNodeVisible(*dynamic, false));
    EXPECT_FALSE(scene.scene->ConsumeRenderGraphDirty());

    EXPECT_TRUE(scene.scene->SetNodeVisible(*dynamic, true));
    EXPECT_TRUE(scene.scene->ConsumeRenderGraphDirty());
}

// A layer a script creates from a registered model keeps its material's user property bindings:
// Reze's audio visualizer bars have their Alpha bound to "opacity" (0) and Wallpaper Engine draws
// them transparent (material-user-alpha); owe's copies kept Alpha 1.
TEST(SceneParserScript, CreatedLayerKeepsMaterialUserBindings) {
    const auto dir = std::filesystem::temp_directory_path() / "owe-created-user-binding";
    std::filesystem::remove_all(dir);
    std::filesystem::create_directories(dir / "models");
    std::filesystem::create_directories(dir / "materials");
    std::ofstream(dir / "models/faded.json") << R"({"material": "materials/faded.json"})";
    std::ofstream(dir / "materials/faded.json") << R"({"passes": [{"shader": "genericimage2",
        "blending": "translucent", "textures": ["gradient/gradient_rainbow"],
        "constantshadervalues": {"Alpha": {"user": "opacity", "value": 1}}}]})";

    auto document = owe::wpscene::ParseSceneDocumentJson(
        R"JSON({
            "camera": {},
            "general": {},
            "objects": [
                {
                    "id": 90,
                    "name": "Controller",
                    "visible": {
                        "value": true,
                        "script": "engine.registerAsset('models/faded.json'); export function init(value) { thisScene.createLayer('models/faded.json'); return value; } export function update(value) { return value; }"
                    }
                }
            ]
        })JSON"_str,
        owe::wpscene::kSceneVersionUnknown);
    ASSERT_TRUE(document.is_some());

    auto assets = owe::fs::make_physical_fs(
        owe::fs::Path(rstd::cppstd::as_str(WAYWALLEN_ASSETS_DIR).unwrap()));
    auto own =
        owe::fs::make_physical_fs(owe::fs::Path(rstd::cppstd::as_str(dir.string()).unwrap()));
    ASSERT_TRUE(assets.is_ok());
    ASSERT_TRUE(own.is_ok());
    owe::fs::VFS vfs;
    ASSERT_TRUE(vfs.mount("/assets"_str, rstd::move(assets).unwrap_unchecked()).is_ok());
    ASSERT_TRUE(vfs.mount("/assets"_str, rstd::move(own).unwrap_unchecked()).is_ok());

    wavsen::audio::SoundManager sound_manager;
    owe::SceneParser            parser;
    auto                        parsed = parser.Parse(
        "created-user-binding"_str,
        ref<owe::wpscene::SceneDocument>::from_raw_parts(rstd::addressof(*document)),
        mut_ref<owe::fs::VFS>::from_raw_parts(rstd::addressof(vfs)),
        mut_ref<wavsen::audio::SoundManager>::from_raw_parts(rstd::addressof(sound_manager)));
    ASSERT_TRUE(parsed.is_ok());
    auto scene = rstd::move(parsed).unwrap();

    auto property = rstd::json::from_str(R"({"type": "slider", "value": 0})"_str).unwrap();
    (void)owe::SceneUserPropertyApplier::Apply(*scene.scene, "opacity"_str, property);

    auto created = scene.scene->RootMut()->FindByName("models/faded.json"_str);
    ASSERT_NE(created, nullptr);
    ASSERT_NE(created->Mesh(), nullptr);
    auto alpha = created->Mesh()->Material()->customShader.constValues.get("g_UserAlpha"_str);
    ASSERT_TRUE(alpha.is_some());
    EXPECT_FLOAT_EQ((**alpha)[rstd::usize()], 0.0f);
    std::filesystem::remove_all(dir);
}

// A solid layer created by its path has no texture to take a size from: Wallpaper Engine makes it 1
// x 1 (scaled by 20 it is 20 x 20, script-layer-alignment); owe made none.
TEST(SceneParserScript, SolidLayerCreatedByPathIsOneByOne) {
    auto document = owe::wpscene::ParseSceneDocumentJson(
        R"JSON({
            "camera": {},
            "general": {},
            "objects": [
                {
                    "id": 90,
                    "name": "Controller",
                    "visible": {
                        "value": true,
                        "script": "export function init(value) { thisScene.createLayer('models/util/solidlayer.json'); return value; } export function update(value) { return value; }"
                    }
                }
            ]
        })JSON"_str,
        owe::wpscene::kSceneVersionUnknown);
    ASSERT_TRUE(document.is_some());

    auto assets = owe::fs::make_physical_fs(
        owe::fs::Path(rstd::cppstd::as_str(WAYWALLEN_ASSETS_DIR).unwrap()));
    ASSERT_TRUE(assets.is_ok());
    owe::fs::VFS vfs;
    ASSERT_TRUE(vfs.mount("/assets"_str, rstd::move(assets).unwrap_unchecked()).is_ok());

    wavsen::audio::SoundManager sound_manager;
    owe::SceneParser            parser;
    auto                        parsed = parser.Parse(
        "created-solid-layer"_str,
        ref<owe::wpscene::SceneDocument>::from_raw_parts(rstd::addressof(*document)),
        mut_ref<owe::fs::VFS>::from_raw_parts(rstd::addressof(vfs)),
        mut_ref<wavsen::audio::SoundManager>::from_raw_parts(rstd::addressof(sound_manager)));
    ASSERT_TRUE(parsed.is_ok());

    auto scene   = rstd::move(parsed).unwrap();
    auto created = scene.scene->RootMut()->FindByName("models/util/solidlayer.json"_str);
    ASSERT_NE(created, nullptr);
    EXPECT_FLOAT_EQ(created->Size().x(), 1.0f);
    EXPECT_FLOAT_EQ(created->Size().y(), 1.0f);
}

// A layer created by its path takes its texture's size only when its model says "autosize";
// otherwise it is 1 x 1, as a solid layer (Wallpaper Engine draws material-user-alpha's created 64
// x 2 gradient layer, scaled by 5 x 150, as a 5 x 150 line).
TEST(SceneParserScript, CreatedLayerIsOneByOneUnlessAutosize) {
    const auto dir = std::filesystem::temp_directory_path() / "owe-created-size";
    std::filesystem::remove_all(dir);
    std::filesystem::create_directories(dir / "models");
    std::filesystem::create_directories(dir / "materials");
    std::ofstream(dir / "models/plain.json") << R"({"material": "materials/strip.json"})";
    std::ofstream(dir / "models/autosized.json")
        << R"({"autosize": true, "material": "materials/strip.json"})";
    std::ofstream(dir / "materials/strip.json")
        << R"({"passes": [{"shader": "genericimage2", "textures": ["gradient/gradient_rainbow"]}]})";

    auto document = owe::wpscene::ParseSceneDocumentJson(
        R"JSON({
            "camera": {},
            "general": {},
            "objects": [
                {
                    "id": 90,
                    "name": "Controller",
                    "visible": {
                        "value": true,
                        "script": "export function init(value) { thisScene.createLayer('models/plain.json'); thisScene.createLayer('models/autosized.json'); return value; } export function update(value) { return value; }"
                    }
                }
            ]
        })JSON"_str,
        owe::wpscene::kSceneVersionUnknown);
    ASSERT_TRUE(document.is_some());

    auto assets = owe::fs::make_physical_fs(
        owe::fs::Path(rstd::cppstd::as_str(WAYWALLEN_ASSETS_DIR).unwrap()));
    auto own =
        owe::fs::make_physical_fs(owe::fs::Path(rstd::cppstd::as_str(dir.string()).unwrap()));
    ASSERT_TRUE(assets.is_ok());
    ASSERT_TRUE(own.is_ok());
    owe::fs::VFS vfs;
    ASSERT_TRUE(vfs.mount("/assets"_str, rstd::move(assets).unwrap_unchecked()).is_ok());
    ASSERT_TRUE(vfs.mount("/assets"_str, rstd::move(own).unwrap_unchecked()).is_ok());

    wavsen::audio::SoundManager sound_manager;
    owe::SceneParser            parser;
    auto                        parsed = parser.Parse(
        "created-size"_str,
        ref<owe::wpscene::SceneDocument>::from_raw_parts(rstd::addressof(*document)),
        mut_ref<owe::fs::VFS>::from_raw_parts(rstd::addressof(vfs)),
        mut_ref<wavsen::audio::SoundManager>::from_raw_parts(rstd::addressof(sound_manager)));
    ASSERT_TRUE(parsed.is_ok());
    auto scene = rstd::move(parsed).unwrap();

    auto plain = scene.scene->RootMut()->FindByName("models/plain.json"_str);
    ASSERT_NE(plain, nullptr);
    EXPECT_FLOAT_EQ(plain->Size().x(), 1.0f);
    EXPECT_FLOAT_EQ(plain->Size().y(), 1.0f);
    auto autosized = scene.scene->RootMut()->FindByName("models/autosized.json"_str);
    ASSERT_NE(autosized, nullptr);
    EXPECT_FLOAT_EQ(autosized->Size().x(), 64.0f);
    EXPECT_FLOAT_EQ(autosized->Size().y(), 2.0f);
    std::filesystem::remove_all(dir);
}

TEST(SceneParserText, EmptyStaticTextPreservesLayerHierarchy) {
    auto document = owe::wpscene::ParseSceneDocumentJson(
        R"JSON({
            "camera": {},
            "general": {},
            "objects": [
                {
                    "id": 1,
                    "name": "Empty Text Parent",
                    "text": "",
                    "origin": [100, 200, 0],
                    "scale": [2, 3, 1],
                    "size": [400, 300]
                },
                {
                    "id": 2,
                    "name": "Authored Child",
                    "parent": 1,
                    "origin": [10, 20, 0]
                }
            ]
        })JSON"_str,
        owe::wpscene::kSceneVersionUnknown);
    ASSERT_TRUE(document.is_some());

    owe::fs::VFS                vfs;
    wavsen::audio::SoundManager sound_manager;
    owe::SceneParser            parser;
    auto                        parsed = parser.Parse(
        "empty-text-parent"_str,
        ref<owe::wpscene::SceneDocument>::from_raw_parts(rstd::addressof(*document)),
        mut_ref<owe::fs::VFS>::from_raw_parts(rstd::addressof(vfs)),
        mut_ref<wavsen::audio::SoundManager>::from_raw_parts(rstd::addressof(sound_manager)));
    ASSERT_TRUE(parsed.is_ok());

    auto scene  = rstd::move(parsed).unwrap();
    auto parent = scene.scene->RootMut()->FindByName("Empty Text Parent"_str);
    auto child  = scene.scene->RootMut()->FindByName("Authored Child"_str);
    ASSERT_NE(parent, nullptr);
    ASSERT_NE(child, nullptr);
    EXPECT_EQ(child->Parent(), parent);
}

TEST(SceneParserText, ScriptSceneExposesTextWritesWithoutSourceInspection) {
    auto document = owe::wpscene::ParseSceneDocumentJson(
        R"JSON({
            "camera": {},
            "general": {},
            "objects": [
                {
                    "id": 1,
                    "name": "Controller",
                    "text": "controller",
                    "font": "systemfont_arial",
                    "visible": {
                        "value": false,
                        "script": "let target; export function init(value) { target = thisScene['get' + 'Layer']('Value'); return value; } export function update(value) { target['te' + 'xt'] = '31'; return value; }"
                    }
                },
                {
                    "id": 2,
                    "name": "Value",
                    "text": "00",
                    "font": "systemfont_arial"
                }
            ]
        })JSON"_str,
        owe::wpscene::kSceneVersionUnknown);
    ASSERT_TRUE(document.is_some());

    owe::fs::VFS                vfs;
    wavsen::audio::SoundManager sound_manager;
    owe::SceneParser            parser;
    auto                        parsed = parser.Parse(
        "runtime-text-write"_str,
        ref<owe::wpscene::SceneDocument>::from_raw_parts(rstd::addressof(*document)),
        mut_ref<owe::fs::VFS>::from_raw_parts(rstd::addressof(vfs)),
        mut_ref<wavsen::audio::SoundManager>::from_raw_parts(rstd::addressof(sound_manager)));
    ASSERT_TRUE(parsed.is_ok());

    auto scene = rstd::move(parsed).unwrap();
    auto value = scene.scene->RootMut()->FindByName("Value"_str);
    ASSERT_NE(value, nullptr);
    ASSERT_NE(value->Mesh(), nullptr);
    value->Mesh()->ConsumeDirtyFlags();

    owe::script::TickSceneScripts(*scene.scene, owe::script::FrameInputs {});
    EXPECT_NE(value->Mesh()->DirtyFlags(), owe::SceneMeshDirtyNone);
}

// Scripts can start later than the scene (Wallpaper Engine hadn't run Ocarina of Time's 2.6 s in),
// but engine.runtime is the scene's clock all the same (its other wallpapers' scripts read g_Time).
TEST(SceneScripts, StartAtTheScriptStart) {
    auto document = owe::wpscene::ParseSceneDocumentJson(
        R"JSON({
            "camera": {},
            "general": {"orthogonalprojection": {"width": 1920, "height": 1080}},
            "objects": [{
                "id": 1,
                "name": "Mover",
                "origin": {
                    "value": "5 0 0",
                    "script": "export function update(value) { value.x = engine.runtime; return value; }"
                },
                "angles": "0 0 0",
                "scale": "1 1 1"
            }]
        })JSON"_str,
        owe::wpscene::kSceneVersionUnknown);
    ASSERT_TRUE(document.is_some());

    owe::fs::VFS                vfs;
    wavsen::audio::SoundManager sound_manager;
    owe::SceneParser            parser;
    auto                        parsed = parser.Parse(
        "script-delay"_str,
        ref<owe::wpscene::SceneDocument>::from_raw_parts(rstd::addressof(*document)),
        mut_ref<owe::fs::VFS>::from_raw_parts(rstd::addressof(vfs)),
        mut_ref<wavsen::audio::SoundManager>::from_raw_parts(rstd::addressof(sound_manager)));
    ASSERT_TRUE(parsed.is_ok());
    auto  scene = rstd::move(parsed).unwrap();
    auto* mover = scene.scene->RootMut()->FindByName("Mover"_str);
    ASSERT_NE(mover, nullptr);
    scene.scene->SetScriptStart(2.0);

    owe::script::TickSceneScripts(*scene.scene, owe::script::FrameInputs { .runtime = 1.0f });
    EXPECT_FLOAT_EQ(mover->Translate().x(), 5.0f);

    owe::script::TickSceneScripts(*scene.scene, owe::script::FrameInputs { .runtime = 3.5f });
    EXPECT_FLOAT_EQ(mover->Translate().x(), 3.5f);
}

TEST(SceneScripts, DateFollowsTheScriptClock) {
    // a reference's scripts saw the VM's clock: a scene can run its scripts' Date, and
    // engine.timeOfDay, on a given clock that starts with the scene
    auto document = owe::wpscene::ParseSceneDocumentJson(
        R"JSON({
            "camera": {},
            "general": {"orthogonalprojection": {"width": 1920, "height": 1080}},
            "objects": [{
                "id": 1,
                "name": "Clock",
                "origin": {
                    "value": "0 0 0",
                    "script": "export function update(value) { const now = new Date(); value.x = (Date.now() - 1793000000000) / 1000; value.y = (now.getTime() - 1793000000000) / 1000; value.z = engine.timeOfDay * 86400 - (now.getHours() * 3600 + now.getMinutes() * 60 + now.getSeconds() + now.getMilliseconds() / 1000); return value; }"
                },
                "angles": "0 0 0",
                "scale": "1 1 1"
            }]
        })JSON"_str,
        owe::wpscene::kSceneVersionUnknown);
    ASSERT_TRUE(document.is_some());

    owe::fs::VFS                vfs;
    wavsen::audio::SoundManager sound_manager;
    owe::SceneParser            parser;
    auto                        parsed = parser.Parse(
        "script-clock"_str,
        ref<owe::wpscene::SceneDocument>::from_raw_parts(rstd::addressof(*document)),
        mut_ref<owe::fs::VFS>::from_raw_parts(rstd::addressof(vfs)),
        mut_ref<wavsen::audio::SoundManager>::from_raw_parts(rstd::addressof(sound_manager)));
    ASSERT_TRUE(parsed.is_ok());
    auto  scene = rstd::move(parsed).unwrap();
    auto* clock = scene.scene->RootMut()->FindByName("Clock"_str);
    ASSERT_NE(clock, nullptr);
    scene.scene->SetScriptClock(Some(1793000005000.0));

    owe::script::TickSceneScripts(*scene.scene, owe::script::FrameInputs { .runtime = 2.5f });
    EXPECT_NEAR(clock->Translate().x(), 7.5f, 1.0e-3f);
    EXPECT_NEAR(clock->Translate().y(), 7.5f, 1.0e-3f);
    EXPECT_NEAR(clock->Translate().z(), 0.0f, 0.05f);
}

TEST(SceneParserText, AlignmentDoesNotMoveChildFrames) {
    for (auto blend_mode : { "0"_str, "11"_str }) {
        auto document = owe::wpscene::ParseSceneDocumentJson(
            R"JSON({
                "camera": {},
                "general": {"orthogonalprojection": {"width": 1920, "height": 1080}},
                "objects": [
                    {"id": 1, "name": "Parent",
                     "text": {"value": "12:34", "user": "caption"},
                     "font": "systemfont_DejaVu Sans", "pointsize": 12,
                     "horizontalalign": "right", "verticalalign": "top",
                     "origin": {"value": "1000 600 0", "script": "export function update() { return new Vec3(1200, 700, 0); }"},
                     "scale": {"value": "2 3 1", "script": "export function update() { return new Vec3(4, 5, 1); }"},
                     "visible": {"value": true, "script": "export function update(value) { thisLayer.pointsize = 24; thisLayer.horizontalalign = 'left'; thisLayer.verticalalign = 'bottom'; return value; }"}},
                    {"id": 2, "name": "Child", "parent": 1, "text": "12:34",
                     "font": "systemfont_DejaVu Sans", "pointsize": 12,
                     "horizontalalign": "right", "verticalalign": "top",
                     "origin": "-3 4 0"}
                ]
            })JSON"_str,
            owe::wpscene::kSceneVersionUnknown);
        ASSERT_TRUE(document.is_some());
        for (auto& object : document->objects) {
            object.authored.as_object_mut().unwrap()->insert("colorBlendMode"_Str,
                                                             owe::ParseJson(blend_mode).unwrap());
        }
        auto assets = owe::fs::make_physical_fs(
            owe::fs::Path(rstd::cppstd::as_str(WAYWALLEN_ASSETS_DIR).unwrap()));
        ASSERT_TRUE(assets.is_ok());
        owe::fs::VFS vfs;
        ASSERT_TRUE(vfs.mount("/assets"_str, rstd::move(assets).unwrap()).is_ok());
        wavsen::audio::SoundManager sound_manager;
        owe::SceneParser            parser;
        auto                        parsed = parser.Parse(
            "text-parent-alignment"_str,
            ref<owe::wpscene::SceneDocument>::from_raw_parts(rstd::addressof(*document)),
            mut_ref<owe::fs::VFS>::from_raw_parts(rstd::addressof(vfs)),
            mut_ref<wavsen::audio::SoundManager>::from_raw_parts(rstd::addressof(sound_manager)));
        ASSERT_TRUE(parsed.is_ok());
        auto  scene  = rstd::move(parsed).unwrap();
        auto* parent = scene.scene->RootMut()->FindByName("Parent"_str);
        auto* child  = scene.scene->RootMut()->FindByName("Child"_str);
        ASSERT_NE(parent, nullptr);
        ASSERT_NE(child, nullptr);
        EXPECT_EQ(child->Parent(), parent);
        EXPECT_TRUE(parent->Translate().isApprox(Eigen::Vector3f(1000, 600, 0)));
        child->UpdateTrans();
        EXPECT_NEAR(child->ModelTrans()(0, 3), 994.0, 1e-5);
        EXPECT_NEAR(child->ModelTrans()(1, 3), 612.0, 1e-5);
        const Eigen::Matrix4d initial_anchor = parent->GeometryTransform();
        EXPECT_LT(initial_anchor(0, 3), 0.0);
        EXPECT_LT(initial_anchor(1, 3), 0.0);
        EXPECT_TRUE(child->GeometryTransform().isApprox(initial_anchor));

        auto caption = owe::ParseJson(R"({"value":"12:3456789"})"_str).unwrap();
        ASSERT_TRUE(scene.scene->ApplyUserTextBindings("caption"_str, caption));
        EXPECT_LT(parent->GeometryTransform()(0, 3), initial_anchor(0, 3));
        EXPECT_TRUE(child->GeometryTransform().isApprox(initial_anchor));
        child->UpdateTrans();
        EXPECT_NEAR(child->ModelTrans()(0, 3), 994.0, 1e-5);
        EXPECT_NEAR(child->ModelTrans()(1, 3), 612.0, 1e-5);
        EXPECT_EQ(scene.scene->RemoveNodeUserBindings(parent->Identity()), usize(1));
        EXPECT_FALSE(scene.scene->ApplyUserTextBindings("caption"_str, caption));

        owe::script::TickSceneScripts(*scene.scene, owe::script::FrameInputs {});
        EXPECT_TRUE(parent->Translate().isApprox(Eigen::Vector3f(1200, 700, 0)));
        EXPECT_TRUE(parent->Scale().isApprox(Eigen::Vector3f(4, 5, 1)));
        EXPECT_GT(parent->GeometryTransform()(0, 3), -initial_anchor(0, 3));
        EXPECT_GT(parent->GeometryTransform()(1, 3), -initial_anchor(1, 3));
        child->UpdateTrans();
        EXPECT_NEAR(child->ModelTrans()(0, 3), 1188.0, 1e-5);
        EXPECT_NEAR(child->ModelTrans()(1, 3), 720.0, 1e-5);

        parent->SetRotation({ 0.0f, 0.0f, f32::consts::FRAC_PI_2.to_primitive() });
        child->UpdateTrans();
        EXPECT_NEAR(child->ModelTrans()(0, 3), 1180.0, 1e-4);
        EXPECT_NEAR(child->ModelTrans()(1, 3), 688.0, 1e-4);
        const Eigen::Matrix4d draw = parent->ModelTrans() * parent->GeometryTransform();
        EXPECT_NEAR(draw(0, 3), 1200.0 - 5.0 * parent->GeometryTransform()(1, 3), 1e-3);
        EXPECT_NEAR(draw(1, 3), 700.0 + 4.0 * parent->GeometryTransform()(0, 3), 1e-3);
    }
}

TEST(SceneUserTextBinding, AppliesDescriptorPayloadToMatchingBindings) {
    owe::Scene  scene;
    std::string first;
    std::string second;
    scene.RegisterUserTextBinding(String::make("title"_str),
                                  Box<dyn<FnMut<void(ref<str>)>>>::make([&](ref<str> value) {
                                      first = to_string(value);
                                  }));
    scene.RegisterUserTextBinding(String::make("title"_str),
                                  Box<dyn<FnMut<void(ref<str>)>>>::make([&](ref<str> value) {
                                      second = to_string(value);
                                  }));

    auto property = owe::ParseJson(R"({"type":"textinput","value":"updated"})"_str).unwrap();
    EXPECT_TRUE(scene.ApplyUserTextBindings("title"_str, property));
    EXPECT_EQ(first, "updated");
    EXPECT_EQ(second, "updated");
    EXPECT_FALSE(scene.ApplyUserTextBindings("other"_str, property));
}

TEST(SceneUserTextBinding, AppliesEmptyString) {
    owe::Scene  scene;
    std::string value = "default";
    scene.RegisterUserTextBinding(String::make("title"_str),
                                  Box<dyn<FnMut<void(ref<str>)>>>::make([&](ref<str> next) {
                                      value = to_string(next);
                                  }));

    auto property = owe::ParseJson(R"({"type":"textinput","value":""})"_str).unwrap();
    EXPECT_TRUE(scene.ApplyUserTextBindings("title"_str, property));
    EXPECT_TRUE(value.empty());
}

// Wallpaper Engine's text layers take only a string value; a boolean or a number leaves the layer's
// own text (the Pixels wallpaper binds a layer to a heading label whose value is false and shows nothing).
TEST(SceneUserTextBinding, OnlyStringValuesReplaceTheText) {
    owe::Scene  scene;
    std::string value = "authored";
    int         calls = 0;
    scene.RegisterUserTextBinding(String::make("title"_str),
                                  Box<dyn<FnMut<void(ref<str>)>>>::make([&](ref<str> next) {
                                      value = to_string(next);
                                      ++calls;
                                  }));

    for (auto json : { R"({"type":"text","value":false})"_str,
                       R"({"type":"text","value":true})"_str,
                       R"({"type":"bool","value":true})"_str,
                       R"({"type":"slider","value":0.5})"_str,
                       R"({"type":"combo","value":2})"_str,
                       R"(false)"_str,
                       R"(3)"_str }) {
        auto property = owe::ParseJson(json).unwrap();
        EXPECT_FALSE(scene.ApplyUserTextBindings("title"_str, property));
    }
    EXPECT_EQ(calls, 0);
    EXPECT_EQ(value, "authored");

    for (auto json : { R"({"type":"combo","value":"1"})"_str,
                       R"({"type":"color","value":"0.2 0.8 0.4"})"_str,
                       R"({"type":"text","value":"hello"})"_str }) {
        auto property = owe::ParseJson(json).unwrap();
        EXPECT_TRUE(scene.ApplyUserTextBindings("title"_str, property));
    }
    EXPECT_EQ(calls, 3);
    EXPECT_EQ(value, "hello");
}

TEST(SceneUserPropertyBinding, AppliesJsonPayloadToOwnedCallback) {
    owe::Scene scene;
    bool       called = false;
    scene.RegisterUserPropertyBinding(
        String::make("camera"_str),
        Box<dyn<FnMut<void(ref<owe::Json>)>>>::make([&](ref<owe::Json> property) {
            called = property->is_object();
        }));

    auto property = owe::ParseJson(R"({"value":true})"_str).unwrap();
    EXPECT_TRUE(scene.ApplyUserPropertyBindings("camera"_str, property));
    EXPECT_TRUE(called);
    EXPECT_FALSE(scene.ApplyUserPropertyBindings("other"_str, property));
}

TEST(SceneUserPropertyBinding, RemovesOnlyBindingsOwnedByNode) {
    owe::Scene scene;
    auto       first        = Arc<owe::SceneNode>::make();
    auto       second       = Arc<owe::SceneNode>::make();
    auto       first_id     = scene.RegisterNode(*first);
    auto       second_id    = scene.RegisterNode(*second);
    int        first_calls  = 0;
    int        second_calls = 0;
    int        global_calls = 0;
    scene.RegisterUserTextBinding("title"_Str,
                                  Box<dyn<FnMut<void(ref<str>)>>>::make([&](ref<str>) {
                                      ++first_calls;
                                  }),
                                  first_id);
    scene.RegisterUserTextBinding("title"_Str,
                                  Box<dyn<FnMut<void(ref<str>)>>>::make([&](ref<str>) {
                                      ++second_calls;
                                  }),
                                  second_id);
    scene.RegisterUserTextBinding("title"_Str, Box<dyn<FnMut<void(ref<str>)>>>::make([&](ref<str>) {
                                      ++global_calls;
                                  }));
    scene.RegisterUserPropertyBinding(
        "other"_Str,
        Box<dyn<FnMut<void(ref<owe::Json>)>>>::make([&](ref<owe::Json>) {
            ++first_calls;
        }),
        first_id);
    EXPECT_EQ(scene.RemoveNodeUserBindings(first_id), usize(2));
    EXPECT_EQ(scene.RemoveNodeUserBindings(first_id), usize());
    auto value = owe::ParseJson(R"({"value":"updated"})"_str).unwrap();
    EXPECT_TRUE(scene.ApplyUserTextBindings("title"_str, value));
    EXPECT_FALSE(scene.ApplyUserPropertyBindings("other"_str, value));
    EXPECT_EQ(first_calls, 0);
    EXPECT_EQ(second_calls, 1);
    EXPECT_EQ(global_calls, 1);
}

TEST(SceneUserPropertyBinding, DispatchHandlesReentrantRemovalAndRegistration) {
    owe::Scene scene;
    auto       node    = Arc<owe::SceneNode>::make();
    auto       owner   = scene.RegisterNode(*node);
    int        first   = 0;
    int        removed = 0;
    int        added   = 0;
    scene.RegisterUserPropertyBinding(
        "setting"_Str,
        Box<dyn<FnMut<void(ref<owe::Json>)>>>::make([&](ref<owe::Json>) {
            ++first;
            EXPECT_EQ(scene.RemoveNodeUserBindings(owner), usize(2));
            scene.RegisterUserPropertyBinding(
                "setting"_Str, Box<dyn<FnMut<void(ref<owe::Json>)>>>::make([&](ref<owe::Json>) {
                    ++added;
                }));
        }),
        owner);
    scene.RegisterUserPropertyBinding(
        "setting"_Str,
        Box<dyn<FnMut<void(ref<owe::Json>)>>>::make([&](ref<owe::Json>) {
            ++removed;
        }),
        owner);
    auto value = owe::ParseJson(R"({"value":true})"_str).unwrap();
    EXPECT_TRUE(scene.ApplyUserPropertyBindings("setting"_str, value));
    EXPECT_EQ(first, 1);
    EXPECT_EQ(removed, 0);
    EXPECT_EQ(added, 0);
    EXPECT_TRUE(scene.ApplyUserPropertyBindings("setting"_str, value));
    EXPECT_EQ(added, 1);
}

TEST(SceneTransformUpdater, ReceivesRuntimeElapsedTime) {
    owe::Scene scene;
    f64        observed;
    scene.RegisterTransformUpdater(Box<dyn<FnMut<void(f64)>>>::make([&](f64 elapsed) {
        observed = elapsed;
    }));

    scene.PassFrameTime(0.25);
    scene.TickTransformUpdaters();
    EXPECT_DOUBLE_EQ(observed.to_primitive(), 0.25);
}

TEST(TextUniformSource, OwnsTextProjectionOutputs) {
    owe::Scene scene;
    auto       node = Arc<owe::SceneNode>::make();
    auto       camera =
        Arc<owe::SceneCamera>::make(owe::SceneCamera::MakeOrthographic(1920, 1080, -1.0, 1.0));
    auto state    = Arc<owe::text::TextUniformState>::make(node.clone());
    state->camera = Some(camera.clone());

    owe::text::TextUniformSource source(state.clone());
    auto                         value = scene_test::Capture(
        scene.Runtime().Frame(), source, owe::text::TextUniformOutput::ModelViewProjection);

    EXPECT_EQ(value.size().to_primitive(), 16u);
}

TEST(TextOpacityUniformSource, UsesNodeAlphaForDirectText) {
    auto node = Arc<owe::SceneNode>::make();
    node->SetBaseColor(Eigen::Vector3f::Ones(), 0.6f);
    owe::text::TextOpacityUniformSource source(Some(node.clone()));
    auto                                value =
        scene_test::Capture(owe::SceneFrame {}, source, owe::text::TextOpacityOutput::Opacity);
    EXPECT_FLOAT_EQ(value[usize()], 0.6f);

    node->SetUserAlpha(0.0f);
    value = scene_test::Capture(owe::SceneFrame {}, source, owe::text::TextOpacityOutput::Opacity);
    EXPECT_FLOAT_EQ(value[usize()], 0.0f);

    owe::text::TextOpacityUniformSource intermediate(None());
    value = scene_test::Capture(
        owe::SceneFrame {}, intermediate, owe::text::TextOpacityOutput::Opacity);
    EXPECT_FLOAT_EQ(value[usize()], 1.0f);
}

TEST(TextUniformSource, EffectProjectionIncludesGeometryAlignment) {
    auto camera =
        Arc<owe::SceneCamera>::make(owe::SceneCamera::MakeOrthographic(200, 100, -1.0, 1.0));
    auto node  = Arc<owe::SceneNode>::make();
    auto layer = Arc<owe::SceneNode>::make();
    layer->SetTranslate({ 100, 50, 0 });
    layer->SetScale({ 2, 3, 1 });
    layer->SetGeometryTransform(Eigen::Affine3d(Eigen::Translation3d(-20, -10, 0)).matrix());
    auto state               = Arc<owe::text::TextUniformState>::make(node.clone());
    state->camera            = Some(camera.clone());
    state->effect_projection = Some(Arc<owe::text::TextEffectProjectionState>::make(
        owe::text::TextEffectProjectionState { .node = layer.clone(), .size = { 40.0f, 20.0f } }));
    owe::text::TextUniformSource source(state.clone());
    auto                         projected = scene_test::Capture(
        owe::SceneFrame {}, source, owe::text::TextUniformOutput::EffectModelViewProjection);
    ASSERT_EQ(projected.size(), usize(16));
    // in the scene texture's coordinates (NdcToTexture): clip space 0.4, 0.6, 0.6, 0.4
    EXPECT_FLOAT_EQ(projected[usize()], 0.2f);
    EXPECT_FLOAT_EQ(projected[usize(5)], -0.3f);
    EXPECT_FLOAT_EQ(projected[usize(12)], 0.8f);
    EXPECT_FLOAT_EQ(projected[usize(13)], 0.3f);

    auto uniform_state = Arc<owe::UniformSceneState>::make(Arc<owe::AudioResponseDemand>::make());
    auto resolver      = Arc<owe::UniformCameraResolver>::make(camera.clone());
    auto node_state    = Arc<owe::UniformNodeState>::make(node.clone(), resolver.clone());
    node_state->effect_projection_node = Some(layer.clone());
    node_state->effect_projection_size = { 40.0f, 20.0f };
    owe::TransformUniformSource transform_source(uniform_state.clone(), node_state.clone());
    auto effect = scene_test::Capture(owe::SceneFrame {},
                                      transform_source,
                                      owe::TransformUniformOutput::EffectModelViewProjection);
    ASSERT_EQ(effect.size(), projected.size());
    // the layer's clip-space projection, mapped to the scene texture as the text's is
    Eigen::Matrix4d effect_clip;
    for (int i = 0; i < 16; ++i) effect_clip(i % 4, i / 4) = effect[usize(i)];
    const Eigen::Matrix4d effect_texture = owe::text::NdcToTexture() * effect_clip;
    for (int i = 0; i < 16; ++i)
        EXPECT_FLOAT_EQ(float(effect_texture(i % 4, i / 4)), projected[usize(i)]);
    auto model = scene_test::Capture(
        owe::SceneFrame {}, transform_source, owe::TransformUniformOutput::LayerModel);
    ASSERT_EQ(model.size(), usize(16));
    EXPECT_FLOAT_EQ(model[usize(12)], 60.0f);
    EXPECT_FLOAT_EQ(model[usize(13)], 20.0f);
}

TEST(SceneCameraProjection, UsesExplicitProjectionFactories) {
    auto orthographic = owe::SceneCamera::MakeOrthographic(1920.5, 1080.25, -1.0, 1.0);
    EXPECT_FALSE(orthographic.IsPerspective());
    EXPECT_DOUBLE_EQ(orthographic.Width(), 1920.5);
    EXPECT_DOUBLE_EQ(orthographic.Height(), 1080.25);

    auto perspective = owe::SceneCamera::MakePerspective(16.0 / 9.0, 0.01, 1000.0, 45.0);
    EXPECT_TRUE(perspective.IsPerspective());
    EXPECT_DOUBLE_EQ(perspective.Aspect(), 16.0 / 9.0);
    EXPECT_DOUBLE_EQ(perspective.Fov(), 45.0);
}

TEST(SceneCameraProjection, AppliesViewportScaleToOrthographicExtent) {
    owe::Scene scene;
    scene.SetOrtho({ i32(1920), i32(1080) });
    scene.SetViewportScale(f32(1.5f));

    auto extent = scene.OrthographicProjectionExtent();
    EXPECT_DOUBLE_EQ(extent[usize()], 1280.0);
    EXPECT_DOUBLE_EQ(extent[usize(1)], 720.0);

    scene.SetViewportScale(f32());
    extent = scene.OrthographicProjectionExtent();
    EXPECT_DOUBLE_EQ(extent[usize()], 1920.0);
    EXPECT_DOUBLE_EQ(extent[usize(1)], 1080.0);
}

TEST(SceneCameraProjection, FillModePreservesAuthoredFovAcrossCameraAttachment) {
    owe::Scene scene;
    scene.SetOrtho({ i32(1920), i32(1080) });
    auto global =
        Arc<owe::SceneCamera>::make(owe::SceneCamera::MakeOrthographic(1920, 1080, -1.0, 1.0));
    auto camera = Arc<owe::SceneCamera>::make(
        owe::SceneCamera::MakePerspective(16.0 / 9.0, 0.01, 10000.0, 50.0));
    auto node = Arc<owe::SceneNode>::make();
    scene.RegisterCamera("global"_Str, global.clone());
    scene.RegisterCamera("global_perspective"_Str, camera.clone());
    camera->SetLookAt({ 0, 0, 6 }, { 0, 0, 0 }, Eigen::Vector3d::UnitY());
    scene.UpdateCameraFillMode(u32(1280), u32(720), owe::FillMode::ASPECTCROP);
    EXPECT_DOUBLE_EQ(camera->Fov(), 50.0);
    camera->AttachOwnedNode(node.clone());
    for (int i = 0; i < 3; ++i) {
        scene.UpdateCameraFillMode(u32(1280), u32(720), owe::FillMode::ASPECTCROP);
        EXPECT_DOUBLE_EQ(camera->Fov(), 50.0);
    }

    camera->SetFovPolicy(owe::SceneCameraFovPolicy::OrthographicProjection);
    camera->SetLookAt({ 0, 0, 6 }, { 0, 0, 0 }, Eigen::Vector3d::UnitY());
    scene.UpdateCameraFillMode(u32(1280), u32(720), owe::FillMode::ASPECTCROP);
    EXPECT_NEAR(camera->Fov(), 56.738092586, 0.0001);
    camera->AttachOwnedNode(node.clone());
    camera->SetFov(30.0);
    scene.UpdateCameraFillMode(u32(1280), u32(720), owe::FillMode::ASPECTCROP);
    EXPECT_NEAR(camera->Fov(), 56.738092586, 0.0001);
    auto cloned = owe::SceneCamera(*camera);
    EXPECT_TRUE(cloned.FovPolicy() == owe::SceneCameraFovPolicy::OrthographicProjection);
}

TEST(SceneCameraState, PublishesStableOwnedMatricesAndProjectionChanges) {
    auto       camera = owe::SceneCamera::MakeOrthographic(200, 100, -1, 1);
    const auto first  = camera.CameraSnapshot();
    EXPECT_TRUE(first.view.isIdentity());
    EXPECT_TRUE(first.view_projection.isApprox(first.projection * first.view));
    EXPECT_EQ(camera.CameraSnapshot().revision, first.revision);
    camera.SetWidth(400);
    const auto changed = camera.CameraSnapshot();
    EXPECT_EQ(changed.revision, first.revision + u64(1));
    EXPECT_DOUBLE_EQ(first.projection(0, 0), 0.01);
    EXPECT_DOUBLE_EQ(changed.projection(0, 0), 0.005);
    auto clone = camera;
    clone.SetHeight(50);
    EXPECT_FALSE(clone.CameraSnapshot().projection.isApprox(changed.projection));
    EXPECT_EQ(camera.CameraSnapshot().revision, changed.revision);
    camera.Clone(clone);
    EXPECT_EQ(camera.CameraSnapshot().revision, changed.revision + u64(1));
}

TEST(SceneCameraState, SharedRegistryTracksRuntimeCamerasAndRetainsNodes) {
    owe::Scene scene;
    auto global = Arc<owe::SceneCamera>::make(owe::SceneCamera::MakeOrthographic(200, 100, -1, 1));
    scene.RegisterCamera("global"_Str, global.clone());
    ASSERT_TRUE(scene.SetActiveCamera("global"_str));
    auto resolver = Arc<owe::UniformCameraResolver>::make(global.clone(), scene.CameraRegistry());
    auto updated_global =
        Arc<owe::SceneCamera>::make(owe::SceneCamera::MakeOrthographic(300, 150, -1, 1));
    scene.RegisterCamera("global"_Str, updated_global.clone());
    EXPECT_EQ(resolver->Active().as_raw_ptr(), updated_global.as_ptr().as_raw_ptr());
    scene.RegisterCamera("global"_Str, global.clone());
    auto node  = Arc<owe::SceneNode>::make();
    auto owner = scene.RegisterNode(*node);
    node->SetCamera("private"_str);
    EXPECT_TRUE(resolver->Resolve(*node).is_none());
    auto                          weak_node = node.downgrade();
    Option<Arc<owe::SceneCamera>> retained;
    {
        auto camera =
            Arc<owe::SceneCamera>::make(owe::SceneCamera::MakeOrthographic(80, 40, -1, 1));
        camera->AttachOwnedNode(node.clone());
        retained = Some(camera.clone());
        ASSERT_TRUE(scene.RegisterNodeCamera(owner, "private"_Str, camera.clone()));
        EXPECT_FALSE(scene.RegisterNodeCamera(owner, "global"_Str, camera.clone()));
        ASSERT_TRUE(resolver->Resolve(*node).is_some());
        EXPECT_EQ((*resolver->Resolve(*node)).as_raw_ptr(), camera.as_ptr().as_raw_ptr());
        ASSERT_TRUE(scene.SetActiveCamera("private"_str));
        EXPECT_EQ(resolver->Active().as_raw_ptr(), camera.as_ptr().as_raw_ptr());
        scene.RegisterLinkedCamera("global"_Str, "private"_Str);
        scene.RegisterRenderGroup(owe::WallpaperLayerId { .value = i32(3) }, "private"_Str);
        rstd::array<owe::SceneNodeId, 2> owners { owner, owner };
        EXPECT_EQ(scene.RemoveNodeCameras(owners.as_slice()).len(), usize(1));
        EXPECT_TRUE(resolver->Resolve(*node).is_none());
        EXPECT_TRUE(scene.ActiveCamera().is_none());
        EXPECT_EQ(resolver->Active().as_raw_ptr(), global.as_ptr().as_raw_ptr());
        EXPECT_TRUE(scene.Camera("global"_str).is_some());
        EXPECT_TRUE(scene.RenderGroupCamera(owe::WallpaperLayerId { .value = i32(3) }).is_none());
        auto replacement =
            Arc<owe::SceneCamera>::make(owe::SceneCamera::MakeOrthographic(50, 25, -1, 1));
        ASSERT_TRUE(scene.RegisterNodeCamera(owner, "private"_Str, replacement.clone()));
        scene.UpdateLinkedCamera("global"_str);
        EXPECT_DOUBLE_EQ(replacement->Width(), 50.0);
        EXPECT_EQ(scene.RemoveNodeCameras(owners.as_slice()).len(), usize(1));
    }
    node = Arc<owe::SceneNode>::make();
    EXPECT_TRUE(static_cast<bool>(weak_node.upgrade()));
    EXPECT_TRUE((*retained)->CameraSnapshot().view.isIdentity());
    retained = None();
    EXPECT_FALSE(static_cast<bool>(weak_node.upgrade()));
}

TEST(SceneCameraState, TracksParentChangesAndPreservesNodeInverse) {
    auto parent = Arc<owe::SceneNode>::make();
    auto child  = Arc<owe::SceneNode>::make();
    parent->AppendChild(child.clone());
    parent->SetTranslate({ 20, 30, 0 });
    child->SetScale({ 9, 9, 1 });
    auto camera = owe::SceneCamera::MakeOrthographic(200, 100, -1, 1);
    camera.AttatchNode(child.as_ptr());
    const auto first = camera.CameraSnapshot();
    EXPECT_TRUE((first.view * child->ModelTrans()).isIdentity(1e-12));
    parent->SetTranslate({ 40, 30, 0 });
    const auto changed = camera.CameraSnapshot();
    EXPECT_EQ(changed.revision, first.revision + u64(1));
    EXPECT_TRUE((changed.view * child->ModelTrans()).isIdentity(1e-12));
    EXPECT_FALSE(first.view.isApprox(changed.view));
    EXPECT_EQ(camera.CameraSnapshot().revision, changed.revision);
}

TEST(SceneCameraState, ReflectionPreservesUpAndDoesNotReplacePrimary) {
    auto                  camera = owe::SceneCamera::MakePerspective(1.5, 0.1, 1000, 60);
    const Eigen::Vector3d eye(2, 4, 10), center(1, 2, 0), up(0, 1, 0);
    camera.SetLookAt(eye, center, up);
    const auto            primary   = camera.CameraSnapshot();
    const auto            reflected = camera.CameraSnapshot(owe::SceneRenderViewKind::Reflection);
    const Eigen::Vector3d reflected_eye(2, -4, 10), reflected_center(1, -2, 0);
    EXPECT_TRUE(reflected.view.isApprox(Eigen::LookAt(reflected_eye, reflected_center, up)));
    EXPECT_TRUE(primary.view.isApprox(Eigen::LookAt(eye, center, up)));
    EXPECT_TRUE(reflected.projection.isApprox(primary.projection));
    EXPECT_TRUE(reflected.view_projection.isApprox(reflected.projection * reflected.view));
    EXPECT_EQ(camera.CameraSnapshot().revision, primary.revision);
    EXPECT_EQ(camera.CameraSnapshot(owe::SceneRenderViewKind::Reflection).revision,
              reflected.revision);
    camera.SetFov(45);
    EXPECT_EQ(camera.CameraSnapshot().revision, primary.revision + u64(1));
    EXPECT_EQ(camera.CameraSnapshot(owe::SceneRenderViewKind::Reflection).revision,
              reflected.revision + u64(1));
}

TEST(SceneCameraState, ReflectionMirrorsATiltedUp) {
    // fantasticcar's camera path tilts its up: Wallpaper Engine's mirror camera mirrors it too
    auto                  camera = owe::SceneCamera::MakePerspective(1.5, 0.1, 1000, 60);
    const Eigen::Vector3d eye(3, 4, 9), center(0, 0, 0), up(-0.25, 0.92, -0.3);
    camera.SetLookAt(eye, center, up);
    const auto            reflected = camera.CameraSnapshot(owe::SceneRenderViewKind::Reflection);
    const Eigen::Vector3d reflected_eye(3, -4, 9), reflected_center(0, 0, 0),
        reflected_up(0.25, 0.92, 0.3);
    EXPECT_TRUE(
        reflected.view.isApprox(Eigen::LookAt(reflected_eye, reflected_center, reflected_up)));
}

TEST(FrameUniformSource, PublishesUpdatedAmbientAndSkylightColors) {
    auto state = Arc<owe::UniformSceneState>::make(Arc<owe::AudioResponseDemand>::make());
    owe::FrameUniformSource source(state.clone());
    state->SetAmbientColor({ 0.85f, 0.85f, 0.85f });
    state->SetSkylightColor({ 0.69f, 0.69f, 0.69f });
    auto ambient =
        scene_test::Capture(owe::SceneFrame {}, source, owe::FrameUniformOutput::AmbientColor);
    ASSERT_EQ(ambient.size(), usize(3));
    EXPECT_FLOAT_EQ(ambient[usize()], 0.85f);
    state->SetAmbientColor({ 0.9f, 0.8f, 0.7f });
    state->SetSkylightColor({ 0.7f, 0.6f, 0.5f });
    ambient =
        scene_test::Capture(owe::SceneFrame {}, source, owe::FrameUniformOutput::AmbientColor);
    auto sky =
        scene_test::Capture(owe::SceneFrame {}, source, owe::FrameUniformOutput::SkylightColor);
    ASSERT_EQ(sky.size(), usize(3));
    EXPECT_FLOAT_EQ(ambient[usize()], 0.9f);
    EXPECT_FLOAT_EQ(ambient[usize(2)], 0.7f);
    EXPECT_FLOAT_EQ(sky[usize()], 0.7f);
    EXPECT_FLOAT_EQ(sky[usize(2)], 0.5f);
}

TEST(SceneParserScript, VisibleScriptsReturnTheLayersVisibility) {
    // Wallpaper Engine shows a layer, a model or a group by what its visible script returns
    auto document = owe::wpscene::ParseSceneDocumentJson(R"JSON({
        "camera": {},
        "general": {"orthogonalprojection": {"width": 1920, "height": 1080}},
        "objects": [
            {"id": 1, "name": "Hidden", "origin": "0 0 0",
             "visible": {"value": true, "script": "export function update(value) { return false; }"}},
            {"id": 2, "name": "Kept", "origin": "0 0 0",
             "visible": {"value": true, "script": "export function update(value) { return value; }"}},
            {"id": 3, "name": "Turned off", "origin": "0 0 0",
             "visible": {"value": true, "script": "export function update(value) { return value; }"}},
            {"id": 4, "name": "Driver",
             "origin": {"value": "0 0 0", "script": "export function update(value) { thisScene.getLayer('Turned off').visible = false; return value; }"}}
        ]
    })JSON"_str,
                                                         owe::wpscene::kSceneVersionUnknown);
    ASSERT_TRUE(document.is_some());
    owe::fs::VFS                vfs;
    wavsen::audio::SoundManager sound_manager;
    owe::SceneParser            parser;
    auto                        parsed =
        parser.Parse("visible-scripts"_str,
                     ref<owe::wpscene::SceneDocument>::from_raw_parts(&*document),
                     mut_ref<owe::fs::VFS>::from_raw_parts(&vfs),
                     mut_ref<wavsen::audio::SoundManager>::from_raw_parts(&sound_manager));
    ASSERT_TRUE(parsed.is_ok());
    auto  scene      = rstd::move(parsed).unwrap();
    auto* hidden     = scene.scene->RootMut()->FindByName("Hidden"_str);
    auto* kept       = scene.scene->RootMut()->FindByName("Kept"_str);
    auto* turned_off = scene.scene->RootMut()->FindByName("Turned off"_str);
    ASSERT_NE(hidden, nullptr);
    ASSERT_NE(kept, nullptr);
    ASSERT_NE(turned_off, nullptr);
    for (int frame = 0; frame < 3; ++frame)
        owe::script::TickSceneScripts(*scene.scene, owe::script::FrameInputs {});
    EXPECT_FALSE(hidden->Visible());
    EXPECT_TRUE(kept->Visible());
    // returning the value it was given doesn't undo another script's change
    EXPECT_FALSE(turned_off->Visible());
}

TEST(SceneParserScript, GeneralLightingPublishesFieldScriptResults) {
    auto document = owe::wpscene::ParseSceneDocumentJson(R"JSON({
        "camera": {},
        "general": {
            "ambientcolor": {"value":"0.85 0.85 0.85", "script": "export function update(value) { return new Vec3(0.9, 0.8, 0.7); }"},
            "skylightcolor": {"value":"0.69 0.69 0.69", "script": "export function update(value) { return new Vec3(0.7, 0.6, 0.5); }"}
        }, "objects": []
    })JSON"_str,
                                                         owe::wpscene::kSceneVersionUnknown);
    ASSERT_TRUE(document.is_some());
    owe::fs::VFS                vfs;
    wavsen::audio::SoundManager sound_manager;
    owe::SceneParser            parser;
    auto                        parsed =
        parser.Parse("general-lighting"_str,
                     ref<owe::wpscene::SceneDocument>::from_raw_parts(&*document),
                     mut_ref<owe::fs::VFS>::from_raw_parts(&vfs),
                     mut_ref<wavsen::audio::SoundManager>::from_raw_parts(&sound_manager));
    ASSERT_TRUE(parsed.is_ok());
    auto scene = rstd::move(parsed).unwrap();
    ASSERT_EQ(scene.scene->GlobalSources().len(), usize(1));
    auto source  = scene.scene->Resolve(scene.scene->GlobalSources()[usize()].source).unwrap();
    auto capture = [&](owe::FrameUniformOutput output) {
        owe::SceneFrame            frame;
        scene_test::EmptyResources resources;
        scene_test::UpdateContext  context_impl(frame, resources);
        scene_test::UniformSink    sink_impl(owe::ToUniformOutput(output));
        auto                       context = dyn<owe::UniformUpdateContext>::from_ref(context_impl);
        auto                       sink    = dyn<owe::UniformValueSink>::from_ref(sink_impl);
        EXPECT_TRUE(source->Evaluate(context.as_ref(), sink.as_mut_ref()).is_ok());
        EXPECT_TRUE(sink_impl.Written());
        return sink_impl.Value();
    };
    EXPECT_FLOAT_EQ(capture(owe::FrameUniformOutput::AmbientColor)[usize()], 0.85f);
    owe::script::TickSceneScripts(*scene.scene, owe::script::FrameInputs {});
    auto ambient = capture(owe::FrameUniformOutput::AmbientColor);
    auto sky     = capture(owe::FrameUniformOutput::SkylightColor);
    ASSERT_EQ(ambient.size(), usize(3));
    ASSERT_EQ(sky.size(), usize(3));
    EXPECT_FLOAT_EQ(ambient[usize()], 0.9f);
    EXPECT_FLOAT_EQ(ambient[usize(2)], 0.7f);
    EXPECT_FLOAT_EQ(sky[usize()], 0.7f);
    EXPECT_FLOAT_EQ(sky[usize(2)], 0.5f);
}

TEST(CameraShake, SamplesThreeAxesAndVectorLengthRoughness) {
    owe::UniformCameraShake shake { true, 3.0f, 0.5f, 0.0f };
    const Eigen::Vector3d   expected(0.162090692, 0.291557827, 0.252441295);
    EXPECT_TRUE(shake.Sample(4.0f, false, 1080).isApprox(expected, 1e-6));
    EXPECT_TRUE(shake.Sample(0.0f, false, 1080).isApprox(Eigen::Vector3d(0.3, 0, 0), 1e-6));
    EXPECT_TRUE(shake.Sample(1.1951633f, false, 1080)
                    .isApprox(Eigen::Vector3d(0.286707908, 0.116352516, 0.088309434), 2e-6));
    EXPECT_TRUE(shake.Sample(15.430774f, false, 1080)
                    .isApprox(Eigen::Vector3d(-0.226311371, -0.272700263, -0.196934554), 2e-6));
    shake.roughness = 0.5f;
    EXPECT_TRUE(shake.Sample(4.0f, false, 1080)
                    .isApprox(Eigen::Vector3d(0.121172355, 0.217956677, 0.188714762), 1e-6));
    shake.roughness = 1.0f;
    EXPECT_TRUE(shake.Sample(4.0f, false, 1080).isApprox(expected, 1e-6));
    shake.roughness = 2.0f;
    EXPECT_TRUE(shake.Sample(4.0f, false, 1080)
                    .isApprox(Eigen::Vector3d(1.66185942, 2.98924088, 2.58819270), 2e-6));
}

TEST(CameraShake, OrthographicHeightZeroSpeedAndDisabledState) {
    owe::UniformCameraShake shake { true, 3.0f, 0.0f, 0.0f };
    EXPECT_TRUE(shake.Sample(30.0f, false, 1920).isApprox(Eigen::Vector3d(0.3, 0, 0), 1e-6));
    EXPECT_TRUE(shake.Sample(30.0f, true, 1920).isApprox(Eigen::Vector3d(57.6, 0, 0), 1e-6));
    shake.speed = 0.5f;
    auto flat   = shake.Sample(4.0f, true, 1920);
    EXPECT_NEAR(flat.x(), 31.1214128, 1e-5);
    EXPECT_NEAR(flat.y(), 55.9791027, 1e-5);
    EXPECT_DOUBLE_EQ(flat.z(), 0.0);
    shake.roughness     = 0.5f;
    const double length = f64(flat.head<2>().norm() / 57.6).powf(f64(0.125)).to_primitive() * 57.6;
    EXPECT_NEAR(shake.Sample(4.0f, true, 1920).norm(), length, 1e-5);
    shake.amplitude = 0.0f;
    EXPECT_TRUE(shake.Sample(4.0f, true, 1920).isZero());
    shake.amplitude = 3.0f;
    shake.enable    = false;
    EXPECT_TRUE(shake.Sample(4.0f, false, 1920).isZero());
}

TEST(SceneCameraState, ViewOffsetPreservesBaseAndNodeAffineInverse) {
    auto parent = Arc<owe::SceneNode>::make();
    auto child  = Arc<owe::SceneNode>::make();
    parent->SetTranslate({ 20, 30, 40 });
    parent->SetRotation({ 0.2f, 0.3f, 0.4f });
    child->SetScale({ 9, 7, 2 });
    parent->AppendChild(child.clone());
    auto camera = owe::SceneCamera::MakeOrthographic(200, 100, -100, 100);
    camera.AttatchNode(child.as_ptr());
    const auto            base     = camera.Transforms();
    const auto            authored = camera.AuthoredTransforms();
    const Eigen::Vector3d offset(2, 3, 4);
    camera.SetViewOffset(offset);
    const Eigen::Matrix4d translated =
        Eigen::Affine3d(Eigen::Translation3d(offset)).matrix() * child->ModelTrans();
    const auto snapshot = camera.CameraSnapshot();
    EXPECT_TRUE((snapshot.view * translated).isIdentity(1e-12));
    EXPECT_TRUE(camera.GetPosition().isApprox(base.eye + offset));
    EXPECT_TRUE(camera.Transforms().eye.isApprox(base.eye));
    EXPECT_TRUE(camera.AuthoredTransforms().eye.isApprox(authored.eye));
    camera.SetViewOffset(offset);
    EXPECT_EQ(camera.CameraSnapshot().revision, snapshot.revision);
    EXPECT_TRUE(camera.GetViewMatrix().isApprox(snapshot.view));
    camera.SetViewOffset(Eigen::Vector3d::Zero());
    EXPECT_TRUE((camera.GetViewMatrix() * child->ModelTrans()).isIdentity(1e-12));
}

TEST(SceneCameraState, ViewOffsetMovesReflectionAndUniformEyeTogether) {
    auto camera =
        Arc<owe::SceneCamera>::make(owe::SceneCamera::MakePerspective(1.5, 0.1, 1000, 60));
    const Eigen::Vector3d eye(2, 4, 10), center(1, 2, 0), up(0, 1, 0), offset(3, 5, 7);
    camera->SetLookAt(eye, center, up);
    camera->SetViewOffset(offset);
    const auto snapshot = camera->CameraSnapshot();
    EXPECT_TRUE(snapshot.view.isApprox(Eigen::LookAt(eye + offset, center + offset, up)));
    EXPECT_TRUE(camera->CameraSnapshot(owe::SceneRenderViewKind::Reflection)
                    .view.isApprox(
                        Eigen::LookAt(Eigen::Vector3d(5, -9, 17), Eigen::Vector3d(4, -7, 7), up)));
    EXPECT_TRUE(camera->GetPosition(owe::SceneRenderViewKind::Reflection)
                    .isApprox(Eigen::Vector3d(5, -9, 17)));
    auto state    = Arc<owe::UniformSceneState>::make(Arc<owe::AudioResponseDemand>::make());
    auto resolver = Arc<owe::UniformCameraResolver>::make(camera.clone());
    auto node     = Arc<owe::UniformNodeState>::make(Arc<owe::SceneNode>::make(), resolver.clone());
    owe::TransformUniformSource source(state.clone(), node.clone());
    auto                        uniform_eye =
        scene_test::Capture(owe::SceneFrame {}, source, owe::TransformUniformOutput::EyePosition);
    ASSERT_EQ(uniform_eye.size(), usize(3));
    EXPECT_FLOAT_EQ(uniform_eye[usize()], 5.0f);
    EXPECT_FLOAT_EQ(uniform_eye[usize(1)], 9.0f);
    EXPECT_FLOAT_EQ(uniform_eye[usize(2)], 17.0f);
    auto vp = scene_test::Capture(
        owe::SceneFrame {}, source, owe::TransformUniformOutput::ViewProjection);
    ASSERT_EQ(vp.size(), usize(16));
    for (usize index {}; index < usize(16); ++index)
        EXPECT_NEAR(vp[index], snapshot.view_projection.data()[index.to_primitive()], 1e-5);
    EXPECT_TRUE(camera->AuthoredTransforms().eye.isApprox(eye));
}

TEST(CameraShake, RuntimeUpdatesLinkedViewAndClearsDisabledOrPreviousCamera) {
    owe::Scene scene;
    auto       camera =
        Arc<owe::SceneCamera>::make(owe::SceneCamera::MakeOrthographic(1080, 1920, -1, 1));
    auto linked = Arc<owe::SceneCamera>::make(*camera);
    auto effect = Arc<owe::SceneCamera>::make(owe::SceneCamera::MakeOrthographic(2, 2, -1, 1));
    scene.RegisterCamera("main"_Str, camera.clone());
    scene.RegisterCamera("linked"_Str, linked.clone());
    scene.RegisterCamera("effect"_Str, effect.clone());
    scene.RegisterLinkedCamera("main"_Str, "linked"_Str);
    ASSERT_TRUE(scene.SetActiveCamera("main"_str));
    auto state = Arc<owe::UniformSceneState>::make(Arc<owe::AudioResponseDemand>::make());
    state->SetOrtho(1080, 1920);
    state->CameraShake() = { true, 3.0f, 0.5f, 0.0f };
    owe::UniformRuntimeSystem runtime(state.clone(), scene, true);
    owe::SceneFrame           frame;
    frame.elapsed  = f64(4.0);
    auto frame_ref = ref<owe::SceneFrame>::from_raw_parts(&frame);
    runtime.Update(frame_ref);
    const auto first = camera->CameraSnapshot();
    EXPECT_TRUE(linked->GetViewMatrix().isApprox(first.view));
    EXPECT_TRUE(effect->GetViewMatrix().isIdentity());
    EXPECT_NEAR(camera->GetPosition().y(), 55.9791027, 1e-5);
    EXPECT_TRUE(scene.ActiveCameraTransforms()->eye.isZero());
    runtime.Update(frame_ref);
    EXPECT_EQ(camera->CameraSnapshot().revision, first.revision);
    const Eigen::Vector3d origin(10, 20, 0);
    ASSERT_TRUE(scene.SetActiveCameraTransforms(
        { origin, origin - Eigen::Vector3d::UnitZ(), Eigen::Vector3d::UnitY() }));
    runtime.Update(frame_ref);
    EXPECT_TRUE(scene.ActiveCameraTransforms()->eye.isApprox(origin));
    EXPECT_TRUE(scene.ScreenToWorld({ 0.5f, 0.5f }).isApprox(camera->GetPosition(), 1e-6));
    state->ApplyUserProperty("camerashakespeed"_str, owe::ParseJson("0"_str).unwrap());
    runtime.Update(frame_ref);
    EXPECT_TRUE(camera->GetPosition().isApprox(origin + Eigen::Vector3d(57.6, 0, 0), 1e-6));
    state->ApplyUserProperty("camerashake"_str, owe::ParseJson("false"_str).unwrap());
    runtime.Update(frame_ref);
    EXPECT_TRUE(camera->GetPosition().isApprox(origin));
    EXPECT_TRUE(linked->GetPosition().isApprox(origin));
    state->CameraShake().enable = true;
    runtime.Update(frame_ref);
    ASSERT_TRUE(scene.SetActiveCamera("effect"_str));
    EXPECT_TRUE(camera->GetPosition().isApprox(origin));
    EXPECT_TRUE(linked->GetPosition().isApprox(origin));
    EXPECT_TRUE(effect->GetPosition().isZero());
}

// Without authored distances the cascades are 3, 10 and 100 wide (Wallpaper Engine's defaults,
// not the camera's far plane), as deep as four times the second; their centres move in whole
// texels of their 256-pixel squares, so the shadow doesn't shimmer as the camera moves.
TEST(ShadowUniformSource, CascadesDefaultToThreeTenAndAHundredInWholeTexels) {
    auto camera =
        Arc<owe::SceneCamera>::make(owe::SceneCamera::MakePerspective(1.0, 0.1, 1000.0, 50.0));
    const Eigen::Vector3d eye(0.013, -0.021, 0.0);
    camera->SetLookAt(eye, eye - Eigen::Vector3d::UnitZ(), Eigen::Vector3d::UnitY());
    auto                  light_node = Arc<owe::SceneNode>::make();
    owe::SceneLight::Desc desc;
    desc.type        = owe::SceneLightType::Directional;
    desc.cast_shadow = true;
    desc.shadow_view = i32();
    owe::Scene scene;
    auto       light = Box<owe::SceneLight>::make(desc);
    light->setNode(light_node.as_ptr());
    (void)scene.RegisterLight(rstd::move(light));
    owe::ShadowUniformSource source(
        camera.clone(), ref<owe::Scene>::from_raw_parts(&scene), Vec<float>::make());

    auto matrices = scene_test::Capture(
        owe::SceneFrame {}, source, owe::ShadowUniformOutput::ViewProjectionMatrices);
    ASSERT_EQ(matrices.size(), usize(96));
    // widths
    const float axis = WeUnitAxisLength();
    EXPECT_NEAR(matrices[usize(8)], 2.0f / 3.0f * axis, 1e-6f);
    EXPECT_NEAR(matrices[usize(16 + 8)], 2.0f / 10.0f * axis, 1e-6f);
    EXPECT_NEAR(matrices[usize(32 + 8)], 2.0f / 100.0f * axis, 1e-6f);
    // depths: four times the second width (and 1.5 times the third, if more)
    EXPECT_NEAR(matrices[usize(2)], -axis / 40.0f, 1e-6f);
    EXPECT_NEAR(matrices[usize(32 + 2)], -axis / 150.0f, 1e-6f);
    // the light's x and y axes see the eye's z and y: each centre is a whole number of texels
    for (usize cascade {}; cascade < usize(3); ++cascade) {
        const float width = cascade == usize() ? 3.0f : cascade == usize(1) ? 10.0f : 100.0f;
        const float texel = width / 256.0f;
        for (usize axis {}; axis < usize(2); ++axis) {
            const float scale  = matrices[cascade * usize(16) + axis * usize(5) +
                                          (axis == usize() ? usize(8) : usize())];
            const float offset = matrices[cascade * usize(16) + usize(12) + axis];
            const float centre = -offset / scale;
            EXPECT_NEAR(centre / texel, std::round(centre / texel), 1e-3f)
                << cascade.to_primitive();
        }
    }
}

TEST(ShadowUniformSource, CascadeCentersUseFinalCameraPosition) {
    auto camera =
        Arc<owe::SceneCamera>::make(owe::SceneCamera::MakePerspective(1.0, 0.1, 1000, 50));
    const Eigen::Vector3d origin(2, 4, 10), offset(3, 5, 7);
    camera->SetLookAt(origin, origin - Eigen::Vector3d::UnitZ(), Eigen::Vector3d::UnitY());
    camera->SetViewOffset(offset);
    auto                  light_node = Arc<owe::SceneNode>::make();
    owe::SceneLight::Desc desc;
    desc.type        = owe::SceneLightType::Directional;
    desc.cast_shadow = true;
    desc.shadow_view = i32();
    owe::Scene scene;
    auto       light = Box<owe::SceneLight>::make(desc);
    light->setNode(light_node.as_ptr());
    (void)scene.RegisterLight(rstd::move(light));
    owe::ShadowUniformSource source(
        camera.clone(), ref<owe::Scene>::from_raw_parts(&scene), Vec<float>::make());
    auto translated = scene_test::Capture(
        owe::SceneFrame {}, source, owe::ShadowUniformOutput::ViewProjectionMatrices);
    camera->SetViewOffset(Eigen::Vector3d::Zero());
    camera->SetLookAt(
        origin + offset, origin + offset - Eigen::Vector3d::UnitZ(), Eigen::Vector3d::UnitY());
    auto explicit_camera = scene_test::Capture(
        owe::SceneFrame {}, source, owe::ShadowUniformOutput::ViewProjectionMatrices);
    ASSERT_EQ(translated.size(), explicit_camera.size());
    for (usize index {}; index < translated.size(); ++index)
        EXPECT_FLOAT_EQ(translated[index], explicit_camera[index]);
}

TEST(SceneCameraPath, EyeLogGivesTheClockAndTheEye) {
    // SceneViewer --camera-eye-log: Wallpaper Engine's camera paths run behind its clock, so a
    // reference's eye (the clock probe's) is matched against owe's eye frame by frame
    owe::Scene scene;
    EXPECT_TRUE(owe::CameraEyeLogEntry(scene).is_none());
    auto camera = Arc<owe::SceneCamera>::make(
        owe::SceneCamera::MakePerspective(16.0 / 9.0, 0.01, 1000.0, 45.0));
    camera->SetLookAt({ 1.5, -2.0, 5.25 }, { 0.0, 0.0, 0.0 }, { 0.0, 1.0, 0.0 });
    camera->Update();
    scene.RegisterCamera(String::make("global"_str), camera.clone());
    ASSERT_TRUE(scene.SetActiveCamera("global"_str));
    scene.PassFrameTime(0.5);
    auto entry = owe::CameraEyeLogEntry(scene);
    ASSERT_TRUE(entry.is_some());
    EXPECT_NEAR((*entry)[usize()], 0.5, 1.0e-9);
    EXPECT_NEAR((*entry)[usize(1)], 1.5, 1.0e-9);
    EXPECT_NEAR((*entry)[usize(2)], -2.0, 1.0e-9);
    EXPECT_NEAR((*entry)[usize(3)], 5.25, 1.0e-9);
}

TEST(SceneCameraPath, UserBindingMutatesRegisteredArc) {
    owe::Scene scene;
    auto       path                = Arc<owe::SceneCameraPath>::make();
    path->visible_user_binding.key = String::make("camera-path"_str);
    scene.RegisterCameraPath(path.clone());
    scene.RegisterCameraPathUserBinding(String::make("camera-path"_str), path.clone());

    auto disabled = owe::ParseJson(R"({"value":false})"_str).unwrap();
    EXPECT_TRUE(scene.ApplyUserCameraPathVisibilityBindings("camera-path"_str, disabled));
    EXPECT_FALSE(path->enabled);

    auto enabled = owe::ParseJson(R"({"value":true})"_str).unwrap();
    EXPECT_TRUE(scene.ApplyUserCameraPathVisibilityBindings("camera-path"_str, enabled));
    EXPECT_TRUE(path->enabled);
}

TEST(SceneCameraPath, HiddenParentDoesNotOverrideCamera) {
    owe::Scene scene;
    auto       camera = Arc<owe::SceneCamera>::make(
        owe::SceneCamera::MakePerspective(16.0 / 9.0, 0.1, 1000.0, 45.0));
    camera->SetLookAt({ 0.0, 0.0, 5.0 }, { 0.0, 0.0, 0.0 }, { 0.0, 1.0, 0.0 });
    camera->Update();
    scene.RegisterCamera(String::make("default"_str), camera.clone());

    auto parent = Arc<owe::SceneNode>::make();
    auto node   = Arc<owe::SceneNode>::make();
    ASSERT_TRUE(parent->AppendChild(node.clone()));
    parent->SetVisible(false);

    auto path            = Arc<owe::SceneCameraPath>::make();
    path->camera         = Some(camera.clone());
    path->camera_name    = String::make("default"_str);
    path->node           = node.as_ptr();
    path->perspective    = true;
    path->origin_base    = { 10.0f, 0.0f, 0.0f };
    path->default_lookat = true;
    path->default_eye    = { 0.0f, 0.0f, 5.0f };
    path->default_center = { 0.0f, 0.0f, 0.0f };
    path->default_up     = { 0.0f, 1.0f, 0.0f };
    path->CaptureViewport();
    scene.RegisterCameraPath(path.clone());

    scene.TickCameraPaths();
    EXPECT_DOUBLE_EQ(camera->Transforms().eye.z(), 5.0);
    parent->SetVisible(true);
    scene.TickCameraPaths();
    EXPECT_DOUBLE_EQ(camera->Transforms().eye.x(), 10.0);
    parent->SetVisible(false);
    scene.TickCameraPaths();
    EXPECT_DOUBLE_EQ(camera->Transforms().eye.z(), 5.0);
    camera->SetLookAt({ 2.0, 0.0, 5.0 }, { 2.0, 0.0, 0.0 }, { 0.0, 1.0, 0.0 });
    camera->Update();
    scene.TickCameraPaths();
    EXPECT_DOUBLE_EQ(camera->Transforms().eye.x(), 2.0);
}

TEST(SceneCameraPath, SequentialQueueSamplesClipAndHoldsEmptyClip) {
    auto camera = Arc<owe::SceneCamera>::make(
        owe::SceneCamera::MakePerspective(16.0 / 9.0, 0.01, 1000.0, 45.0));
    camera->SetLookAt({ 0.0, 0.0, 5.0 }, { 0.0, 0.0, 0.0 }, { 0.0, 1.0, 0.0 });
    camera->Update();

    auto eye = Arc<owe::SceneAnimationCurve>::make();
    eye->c2.push({ .frame = i32(), .value = 5.0f });
    eye->c2.push({ .frame = i32(30), .value = 7.0f });
    auto fov = Arc<owe::SceneAnimationCurve>::make();
    fov->c0.push({ .frame = i32(), .value = 45.0f });
    fov->c0.push({ .frame = i32(30), .value = 60.0f });

    owe::SceneCameraPath path;
    path.camera      = Some(camera.clone());
    path.perspective = true;
    path.CaptureViewport();
    path.queue.push(owe::SceneCameraPathClip {
        .fps    = 30.0f,
        .length = i32(30),
        .eye    = Some(rstd::move(eye)),
        .fov    = Some(rstd::move(fov)),
    });
    path.queue.push(owe::SceneCameraPathClip { .fps = 30.0f, .length = i32(30) });

    ASSERT_TRUE(path.Tick(0.0));
    EXPECT_DOUBLE_EQ(camera->Transforms().eye.z(), 5.0);
    EXPECT_DOUBLE_EQ(camera->Fov(), 45.0);

    ASSERT_TRUE(path.Tick(0.5));
    EXPECT_DOUBLE_EQ(camera->Transforms().eye.z(), 6.0);
    EXPECT_DOUBLE_EQ(camera->Fov(), 52.5);

    ASSERT_TRUE(path.Tick(1.0));
    EXPECT_DOUBLE_EQ(camera->Transforms().eye.z(), 7.0);
    EXPECT_DOUBLE_EQ(camera->Fov(), 60.0);

    ASSERT_TRUE(path.Tick(1.5));
    EXPECT_DOUBLE_EQ(camera->Transforms().eye.z(), 7.0);
    EXPECT_DOUBLE_EQ(camera->Fov(), 60.0);
}

TEST(SceneCameraPath, OrthographicQueueUsesAuthoredFrameAndLoopsHoldClip) {
    auto camera = Arc<owe::SceneCamera>::make(
        owe::SceneCamera::MakeOrthographic(1920.0, 1080.0, -5000.0, 5000.0));
    auto node = Arc<owe::SceneNode>::make();
    node->SetTranslate({ 960.0f, 540.0f, 500.0f });
    camera->AttatchNode(node.as_ptr());
    camera->Update();

    auto eye = Arc<owe::SceneAnimationCurve>::make();
    eye->c0.push({ .frame = i32(), .value = -320.0f });
    eye->c0.push({ .frame = i32(120), .value = 0.0f });
    auto center = eye.clone();
    auto zoom   = Arc<owe::SceneAnimationCurve>::make();
    zoom->c0.push({ .frame = i32(), .value = 4.0f });
    zoom->c0.push({ .frame = i32(120), .value = 1.0f });

    owe::SceneCameraPath path;
    path.camera            = Some(camera.clone());
    path.node              = node.as_ptr();
    path.default_translate = node->Translate();
    path.CaptureViewport();
    path.queue.push(owe::SceneCameraPathClip {
        .fps    = 30.0f,
        .length = i32(120),
        .eye    = Some(rstd::move(eye)),
        .center = Some(rstd::move(center)),
        .zoom   = Some(rstd::move(zoom)),
    });
    path.queue.push(owe::SceneCameraPathClip {
        .fps    = 30.0f,
        .length = i32(60),
        .loop   = true,
    });

    ASSERT_TRUE(path.Tick(0.0));
    EXPECT_DOUBLE_EQ(camera->Transforms().eye.x(), 640.0);
    EXPECT_DOUBLE_EQ(camera->Transforms().center.x(), 640.0);
    EXPECT_DOUBLE_EQ(camera->Transforms().eye.y(), 540.0);
    EXPECT_DOUBLE_EQ(camera->Width(), 480.0);
    ASSERT_TRUE(path.Tick(2.0));
    EXPECT_DOUBLE_EQ(camera->Transforms().eye.x(), 800.0);
    EXPECT_DOUBLE_EQ(camera->Width(), 768.0);
    ASSERT_TRUE(path.Tick(4.0));
    EXPECT_DOUBLE_EQ(camera->Transforms().eye.x(), 960.0);
    EXPECT_DOUBLE_EQ(camera->Width(), 1920.0);
    ASSERT_TRUE(path.Tick(8.0));
    EXPECT_DOUBLE_EQ(camera->Transforms().eye.x(), 960.0);
    EXPECT_DOUBLE_EQ(camera->Transforms().eye.y(), 540.0);
    EXPECT_DOUBLE_EQ(camera->Width(), 1920.0);
    ASSERT_TRUE(path.Tick(100.0));
    EXPECT_DOUBLE_EQ(camera->Transforms().eye.x(), 960.0);

    path.SetEnabled(false);
    ASSERT_TRUE(path.Tick(101.0));
    EXPECT_DOUBLE_EQ(camera->Transforms().eye.x(), 960.0);
    EXPECT_DOUBLE_EQ(camera->Width(), 1920.0);
    path.SetEnabled(true);
    ASSERT_TRUE(path.Tick(102.0));
    EXPECT_DOUBLE_EQ(camera->Transforms().eye.x(), 640.0);
    EXPECT_DOUBLE_EQ(camera->Width(), 480.0);
}

TEST(SceneCameraPath, LoopingClipWrapsWithoutAdvancingQueue) {
    auto camera = Arc<owe::SceneCamera>::make(
        owe::SceneCamera::MakePerspective(16.0 / 9.0, 0.01, 1000.0, 45.0));
    camera->SetLookAt({ 0.0, 0.0, 5.0 }, { 0.0, 0.0, 0.0 }, { 0.0, 1.0, 0.0 });
    camera->Update();
    auto eye = Arc<owe::SceneAnimationCurve>::make();
    eye->c2.push({ .frame = i32(), .value = 5.0f });
    eye->c2.push({ .frame = i32(30), .value = 9.0f });

    owe::SceneCameraPath path;
    path.camera      = Some(camera.clone());
    path.perspective = true;
    path.CaptureViewport();
    path.queue.push(owe::SceneCameraPathClip {
        .fps    = 30.0f,
        .length = i32(30),
        .loop   = true,
        .eye    = Some(rstd::move(eye)),
    });
    path.queue.push(owe::SceneCameraPathClip { .fps = 30.0f, .length = i32(300) });

    ASSERT_TRUE(path.Tick(0.0));
    ASSERT_TRUE(path.Tick(0.5));
    EXPECT_DOUBLE_EQ(camera->Transforms().eye.z(), 7.0);
    ASSERT_TRUE(path.Tick(1.0));
    EXPECT_DOUBLE_EQ(camera->Transforms().eye.z(), 5.0);
    ASSERT_TRUE(path.Tick(12.25));
    EXPECT_NEAR(camera->Transforms().eye.z(), 6.0, 0.0001);
    ASSERT_TRUE(path.Tick(0.0));
    EXPECT_DOUBLE_EQ(camera->Transforms().eye.z(), 5.0);
}

TEST(UniformSourceRuntimeAlpha, Color4UsesBaseColorAndRuntimeAlpha) {
    owe::Scene scene;
    auto       node = Arc<owe::SceneNode>::make();
    node->SetBaseColor({ 0.25f, 0.5f, 0.75f }, 0.8f);
    node->SetUserAlpha(0.125f);

    owe::ColorUniformSource source(node.clone());
    const auto              color =
        scene_test::Capture(scene.Runtime().Frame(), source, owe::ColorUniformOutput::Color4);
    ASSERT_EQ(color.size().to_primitive(), 4u);
    EXPECT_FLOAT_EQ(color[rstd::usize()], 0.25f);
    EXPECT_FLOAT_EQ(color[rstd::usize(1)], 0.5f);
    EXPECT_FLOAT_EQ(color[rstd::usize(2)], 0.75f);
    EXPECT_FLOAT_EQ(color[rstd::usize(3)], 0.125f);
}

TEST(UniformSourceRuntimeAlpha, VisibleTrueRestoresLayerAlpha) {
    owe::Scene scene;
    auto       node = Arc<owe::SceneNode>::make();
    node->SetBaseColor({ 0.0f, 0.0f, 0.0f }, 0.35f);
    owe::ColorUniformSource source(node.clone());

    node->SetVisible(true);
    auto visible =
        scene_test::Capture(scene.Runtime().Frame(), source, owe::ColorUniformOutput::Color4);
    ASSERT_EQ(visible.size().to_primitive(), 4u);
    EXPECT_FLOAT_EQ(visible[rstd::usize(3)], 0.35f);

    node->SetVisible(false);
    auto hidden =
        scene_test::Capture(scene.Runtime().Frame(), source, owe::ColorUniformOutput::Color4);
    ASSERT_EQ(hidden.size().to_primitive(), 4u);
    EXPECT_FLOAT_EQ(hidden[rstd::usize(3)], 0.0f);

    node->SetVisible(true);
    auto restored =
        scene_test::Capture(scene.Runtime().Frame(), source, owe::ColorUniformOutput::Color4);
    ASSERT_EQ(restored.size().to_primitive(), 4u);
    EXPECT_FLOAT_EQ(restored[rstd::usize(3)], 0.35f);
}

TEST(UniformSourceParallax, HostSwitchOnlyRemovesMouseContribution) {
    auto state = Arc<owe::UniformSceneState>::make(Arc<owe::AudioResponseDemand>::make());
    state->CameraParallax() = { true, 0.5f, 0.0f, 0.25f };
    state->SetOrtho(100.0f, 80.0f);
    auto camera =
        Arc<owe::SceneCamera>::make(owe::SceneCamera::MakeOrthographic(100, 80, -1.0, 1.0));
    auto camera_node = Arc<owe::SceneNode>::make(
        Eigen::Vector3f { 10.0f, 20.0f, 0.0f }, Eigen::Vector3f::Ones(), Eigen::Vector3f::Zero());
    camera->AttatchNode(camera_node.as_ptr());
    auto node = Arc<owe::SceneNode>::make(
        Eigen::Vector3f { 30.0f, 50.0f, 0.0f }, Eigen::Vector3f::Ones(), Eigen::Vector3f::Zero());
    auto                  resolver = Arc<owe::UniformCameraResolver>::make(camera.clone());
    owe::UniformNodeState node_state(node.clone(), resolver.clone());
    node_state.parallax.authored = true;
    node_state.parallax.depth    = { 1.0f, 1.0f };
    owe::UniformRuntimeInput input(state.clone());
    owe::FrameUniformSource  frame_source(state.clone());
    auto                     offset = [&] {
        return state->ComputeParallaxOffset(node_state, *camera, owe::SceneRenderViewKind::Primary);
    };
    auto capture = [&](owe::FrameUniformOutput output) {
        return scene_test::Capture(owe::SceneFrame {}, frame_source, output);
    };
    input.SetPointerInput(0.0, 1.0);
    state->Advance(owe::SceneFrame {});
    auto enabled = offset();
    EXPECT_FLOAT_EQ(enabled[usize()], 16.25f);
    EXPECT_FLOAT_EQ(enabled[usize(1)], 20.0f);
    input.SetMouseParallax(false);
    auto disabled = offset();
    EXPECT_FLOAT_EQ(disabled[usize()], 10.0f);
    EXPECT_FLOAT_EQ(disabled[usize(1)], 15.0f);
    auto position = capture(owe::FrameUniformOutput::ParallaxPosition);
    EXPECT_FLOAT_EQ(position[usize()], 0.5f);
    EXPECT_FLOAT_EQ(position[usize(1)], 0.5f);
    input.SetPointerInput(1.0, 0.0);
    state->Advance(owe::SceneFrame {});
    EXPECT_FLOAT_EQ(offset()[usize()], disabled[usize()]);
    EXPECT_FLOAT_EQ(offset()[usize(1)], disabled[usize(1)]);
    auto pointer = capture(owe::FrameUniformOutput::PointerPosition);
    EXPECT_FLOAT_EQ(pointer[usize()], 1.0f);
    EXPECT_FLOAT_EQ(pointer[usize(1)], 0.0f);
    camera_node->SetTranslate(Eigen::Vector3f { 20.0f, 30.0f, 0.0f });
    EXPECT_FLOAT_EQ(offset()[usize()], 5.0f);
    EXPECT_FLOAT_EQ(offset()[usize(1)], 10.0f);
    auto property = owe::ParseJson("0.5"_str).unwrap();
    state->ApplyUserProperty("cameraparallaxmouseinfluence"_str, property);
    EXPECT_FLOAT_EQ(state->MouseParallaxInfluence(), 0.0f);
    EXPECT_FLOAT_EQ(state->CameraParallax().mouse_influence, 0.5f);
    input.SetMouseParallax(true);
    EXPECT_FLOAT_EQ(state->MouseParallaxInfluence(), 0.5f);
    position = capture(owe::FrameUniformOutput::ParallaxPosition);
    EXPECT_FLOAT_EQ(position[usize()], 0.75f);
    EXPECT_FLOAT_EQ(position[usize(1)], 0.75f);
    state->CameraParallax().enable = false;
    position                       = capture(owe::FrameUniformOutput::ParallaxPosition);
    EXPECT_FLOAT_EQ(position[usize()], 0.5f);
    EXPECT_FLOAT_EQ(position[usize(1)], 0.5f);
}

TEST(UniformSourceParallax, APointerOutsideTheWindowParallaxesFromItsEdge) {
    // camera-parallax: with the pointer parked outside the window (the probe reads 2.87, 1.79),
    // Wallpaper Engine's layers move as if it were at the window's corner; the shaders' pointer
    // stays outside
    auto state = Arc<owe::UniformSceneState>::make(Arc<owe::AudioResponseDemand>::make());
    state->CameraParallax() = { true, 0.5f, 0.0f, 0.25f };
    state->SetOrtho(100.0f, 80.0f);
    auto camera =
        Arc<owe::SceneCamera>::make(owe::SceneCamera::MakeOrthographic(100, 80, -1.0, 1.0));
    auto camera_node = Arc<owe::SceneNode>::make(
        Eigen::Vector3f { 10.0f, 20.0f, 0.0f }, Eigen::Vector3f::Ones(), Eigen::Vector3f::Zero());
    camera->AttatchNode(camera_node.as_ptr());
    auto node = Arc<owe::SceneNode>::make(
        Eigen::Vector3f { 30.0f, 50.0f, 0.0f }, Eigen::Vector3f::Ones(), Eigen::Vector3f::Zero());
    auto                  resolver = Arc<owe::UniformCameraResolver>::make(camera.clone());
    owe::UniformNodeState node_state(node.clone(), resolver.clone());
    node_state.parallax.authored = true;
    node_state.parallax.depth    = { 1.0f, 1.0f };
    owe::UniformRuntimeInput input(state.clone());
    owe::FrameUniformSource  frame_source(state.clone());
    auto                     offset = [&] {
        return state->ComputeParallaxOffset(node_state, *camera, owe::SceneRenderViewKind::Primary);
    };
    input.SetPointerInput(1.0, 1.0);
    state->Advance(owe::SceneFrame {});
    const auto corner = offset();
    input.SetPointerInput(2.0, 1.5);
    state->Advance(owe::SceneFrame {});
    const auto outside = offset();
    EXPECT_FLOAT_EQ(outside[usize()], corner[usize()]);
    EXPECT_FLOAT_EQ(outside[usize(1)], corner[usize(1)]);
    auto pointer = scene_test::Capture(
        owe::SceneFrame {}, frame_source, owe::FrameUniformOutput::PointerPosition);
    EXPECT_FLOAT_EQ(pointer[usize()], 2.0f);
    EXPECT_FLOAT_EQ(pointer[usize(1)], 1.5f);
}

TEST(UniformSourceParallax, UserPropertiesDriveEveryParallaxField) {
    auto state = Arc<owe::UniformSceneState>::make(Arc<owe::AudioResponseDemand>::make());
    state->CameraParallax() = { true, 0.03f, 0.1f, 0.36f };

    auto disable = owe::ParseJson(R"({"value":false})"_str).unwrap();
    state->ApplyUserProperty("cameraparallax"_str, disable);
    EXPECT_FALSE(state->CameraParallax().enable);

    auto enable = owe::ParseJson(R"({"value":true})"_str).unwrap();
    state->ApplyUserProperty("cameraparallax"_str, enable);
    EXPECT_TRUE(state->CameraParallax().enable);

    auto amount = owe::ParseJson(R"({"value":0.25})"_str).unwrap();
    state->ApplyUserProperty("cameraparallaxamount"_str, amount);
    EXPECT_FLOAT_EQ(state->CameraParallax().amount, 0.25f);

    for (auto source : { R"({"value":"0.5tail"})"_str, R"({"value":"1e999"})"_str }) {
        auto invalid = owe::ParseJson(source).unwrap();
        state->ApplyUserProperty("cameraparallaxamount"_str, invalid);
        EXPECT_FLOAT_EQ(state->CameraParallax().amount, 0.25f);
    }
    auto numeric_text = owe::ParseJson(R"({"value":"0.5"})"_str).unwrap();
    state->ApplyUserProperty("cameraparallaxamount"_str, numeric_text);
    EXPECT_FLOAT_EQ(state->CameraParallax().amount, 0.5f);

    auto delay = owe::ParseJson(R"({"value":0.5})"_str).unwrap();
    state->ApplyUserProperty("cameraparallaxdelay"_str, delay);
    EXPECT_FLOAT_EQ(state->CameraParallax().delay, 0.5f);

    auto influence = owe::ParseJson(R"({"value":0.75})"_str).unwrap();
    state->ApplyUserProperty("cameraparallaxmouseinfluence"_str, influence);
    EXPECT_FLOAT_EQ(state->CameraParallax().mouse_influence, 0.75f);
}

TEST(UniformSourceParallax, ParentPropagationSelectsAncestorConfiguration) {
    owe::Scene scene;
    scene.SetOrtho({ i32(3840), i32(2160) });

    auto camera_node = Arc<owe::SceneNode>::make(Eigen::Vector3f { 1920.0f, 1080.0f, 0.0f },
                                                 Eigen::Vector3f { 1.0f, 1.0f, 1.0f },
                                                 Eigen::Vector3f::Zero());
    auto camera =
        Arc<owe::SceneCamera>::make(owe::SceneCamera::MakeOrthographic(3840, 2160, -1.0, 1.0));
    camera->AttatchNode(camera_node.as_ptr());
    scene.RegisterCamera(String::make("default"_str), camera.clone());
    ASSERT_TRUE(scene.SetActiveCamera("default"_str));

    auto parent = Arc<owe::SceneNode>::make(Eigen::Vector3f { 1982.0f, 1053.0f, 0.0f },
                                            Eigen::Vector3f { 1.0f, 1.0f, 1.0f },
                                            Eigen::Vector3f::Zero());
    auto child  = Arc<owe::SceneNode>::make(Eigen::Vector3f { -76.0f, -3.0f, 0.0f },
                                            Eigen::Vector3f { 1.0f, 1.0f, 1.0f },
                                            Eigen::Vector3f::Zero());
    auto effect = Arc<owe::SceneNode>::make();
    auto mesh   = Arc<owe::SceneMesh>::make();
    mesh->AddMaterial(owe::SceneMaterial {});
    owe::SceneMesh::Submesh submesh;
    submesh.material_slot = u32();
    mesh->Submeshes().push(std::move(submesh));
    child->AddMesh(mesh.clone());
    parent->AppendChild(child.clone());
    scene.RootMut()->AppendChild(parent.clone());
    scene.RebuildResourceIndex();
    effect->SetParentAnchor(child.as_ptr());

    auto state = Arc<owe::UniformSceneState>::make(Arc<owe::AudioResponseDemand>::make());
    state->SetOrthographicImplicitParallax(true);
    state->CameraParallax() = { true, 0.03f, 0.0f, 0.36f };
    state->SetOrtho(3840.0f, 2160.0f);
    state->SetPointerInput(0.0, 1.0);
    state->Advance(owe::SceneFrame {});

    auto camera_resolver = Arc<owe::UniformCameraResolver>::make(camera.clone());
    camera_resolver->Add(String::make("default"_str), camera.clone());

    auto parent_state = Arc<owe::UniformNodeState>::make(parent.clone(), camera_resolver.clone());
    parent_state->object_id         = i32(1);
    parent_state->parallax.depth    = { -1.56f, -0.79f };
    parent_state->parallax.authored = true;
    auto child_state = Arc<owe::UniformNodeState>::make(child.clone(), camera_resolver.clone());
    child_state->object_id         = i32(2);
    child_state->parallax.depth    = { 1.0f, 1.0f };
    child_state->parallax.authored = true;
    auto effect_state = Arc<owe::UniformNodeState>::make(effect.clone(), camera_resolver.clone());
    effect_state->object_id              = i32(2);
    effect_state->parallax.depth         = { 1.0f, 1.0f };
    effect_state->parallax.authored      = true;
    effect_state->effect_projection_node = Some(child.clone());
    state->SetNodeState({ .index = rstd::u32(1), .generation = rstd::u32(1) },
                        parent_state.clone());
    state->SetNodeState({ .index = rstd::u32(2), .generation = rstd::u32(1) }, child_state.clone());
    state->SetNodeState({ .index = rstd::u32(3), .generation = rstd::u32(1) },
                        effect_state.clone());
    owe::TransformUniformSource source(state.clone(), effect_state.clone());

    auto capture_mvp = [&]() {
        return scene_test::Capture(
            scene.Runtime().Frame(), source, owe::TransformUniformOutput::ModelViewProjection);
    };
    auto expected_translation = [](Eigen::Vector2f base, Eigen::Vector2f depth) {
        const Eigen::Vector2f camera_pos { 1920.0f, 1080.0f };
        const Eigen::Vector2f mouse_vec { 691.2f, 388.8f };
        Eigen::Vector2f       offset = (base - camera_pos + mouse_vec).cwiseProduct(depth) * 0.03f;
        Eigen::Vector2f       final_pos = Eigen::Vector2f { 1906.0f, 1050.0f } + offset;
        return Eigen::Vector2f {
            (final_pos.x() - 1920.0f) / 1920.0f,
            (final_pos.y() - 1080.0f) / 1080.0f,
        };
    };

    auto mvp                = capture_mvp();
    auto expected_inherited = expected_translation({ 1982.0f, 1053.0f }, { -1.56f, -0.79f });
    ASSERT_GT(mvp.size().to_primitive(), 13u);
    EXPECT_NEAR(mvp[rstd::usize(12)], expected_inherited.x(), 1e-5f);
    EXPECT_NEAR(mvp[rstd::usize(13)], expected_inherited.y(), 1e-5f);

    child_state->parallax.depth = { 0.0f, 0.0f };
    mvp                         = capture_mvp();
    EXPECT_NEAR(mvp[rstd::usize(12)], expected_inherited.x(), 1e-5f);
    EXPECT_NEAR(mvp[rstd::usize(13)], expected_inherited.y(), 1e-5f);

    child_state->parallax.depth = { 0.5f, 0.5f };
    mvp                         = capture_mvp();
    EXPECT_NEAR(mvp[rstd::usize(12)], expected_inherited.x(), 1e-5f);
    EXPECT_NEAR(mvp[rstd::usize(13)], expected_inherited.y(), 1e-5f);

    parent_state->parallax.depth = { 0.0f, 0.0f };
    child_state->parallax.depth  = { -0.7f, -0.7f };
    mvp                          = capture_mvp();
    auto expected_frozen         = expected_translation({ 1982.0f, 1053.0f }, { 0.0f, 0.0f });
    EXPECT_NEAR(mvp[rstd::usize(12)], expected_frozen.x(), 1e-5f);
    EXPECT_NEAR(mvp[rstd::usize(13)], expected_frozen.y(), 1e-5f);

    parent_state->parallax.depth  = { 0.321f, 0.321f };
    child_state->parallax.depth   = { 0.321f, 0.321f };
    mvp                           = capture_mvp();
    auto expected_parent_authored = expected_translation({ 1982.0f, 1053.0f }, { 0.321f, 0.321f });
    EXPECT_NEAR(mvp[rstd::usize(12)], expected_parent_authored.x(), 1e-5f);
    EXPECT_NEAR(mvp[rstd::usize(13)], expected_parent_authored.y(), 1e-5f);

    auto layer_camera =
        Arc<owe::SceneCamera>::make(owe::SceneCamera::MakeOrthographic(3840, 2160, -1.0, 1.0));
    layer_camera->AttatchNode(effect.as_ptr());
    effect->AttachLayer(Arc<owe::SceneNodeLayer>::make(
        child.as_ptr(), 3840.0f, 2160.0f, "_rt_effect_composite_test"_str));
    scene.RegisterCamera(String::make("layer"_str), layer_camera.clone());
    camera_resolver->Add(String::make("layer"_str), layer_camera.clone());
    effect->SetCamera("layer"_str);
    mvp = capture_mvp();
    EXPECT_NEAR(mvp[rstd::usize(12)], 0.0f, 1e-5f);
    EXPECT_NEAR(mvp[rstd::usize(13)], 0.0f, 1e-5f);
    child->SetCamera("layer"_str);
    owe::TransformUniformSource child_source(state.clone(), child_state.clone());
    for (bool authored : { false, true }) {
        child_state->parallax.authored = authored;
        state->CameraParallax().enable = false;
        const auto without_parallax =
            scene_test::Capture(scene.Runtime().Frame(),
                                child_source,
                                owe::TransformUniformOutput::ModelViewProjection);
        state->CameraParallax().enable = true;
        const auto with_parallax =
            scene_test::Capture(scene.Runtime().Frame(),
                                child_source,
                                owe::TransformUniformOutput::ModelViewProjection);
        ASSERT_EQ(with_parallax.size(), without_parallax.size());
        for (rstd::usize i {}; i < with_parallax.size(); ++i)
            EXPECT_NEAR(with_parallax[i], without_parallax[i], 1e-5f);
    }
}

TEST(UniformSourceParallax, InactiveEffectDoesNotReplaceLayerOrigin) {
    auto camera_node = Arc<owe::SceneNode>::make(Eigen::Vector3f { 1920.0f, 1080.0f, 0.0f },
                                                 Eigen::Vector3f::Ones(),
                                                 Eigen::Vector3f::Zero());
    auto camera =
        Arc<owe::SceneCamera>::make(owe::SceneCamera::MakeOrthographic(3840, 2160, -1.0, 1.0));
    camera->AttatchNode(camera_node.as_ptr());
    auto resolver = Arc<owe::UniformCameraResolver>::make(camera.clone());
    auto state    = Arc<owe::UniformSceneState>::make(Arc<owe::AudioResponseDemand>::make());
    state->SetOrtho(3840.0f, 2160.0f);
    state->CameraParallax() = { true, 0.13f, 0.0f, 0.5f };
    state->SetPointerInput(0.5, 0.5);
    state->Advance(owe::SceneFrame {});

    auto layer       = Arc<owe::SceneNode>::make(Eigen::Vector3f { 2667.97363f, 1349.58765f, 0.0f },
                                                 Eigen::Vector3f::Ones(),
                                                 Eigen::Vector3f::Zero());
    auto effect      = Arc<owe::SceneNode>::make();
    auto layer_state = Arc<owe::UniformNodeState>::make(layer.clone(), resolver.clone());
    auto effect_state      = Arc<owe::UniformNodeState>::make(effect.clone(), resolver.clone());
    layer_state->object_id = effect_state->object_id = i32(887);
    layer_state->parallax = effect_state->parallax = { { 0.6f, 0.6f }, true };
    effect_state->effect_projection_node           = Some(layer.clone());
    state->SetNodeState({ .index = u32(1), .generation = u32(1) }, effect_state.clone());
    state->SetNodeState({ .index = u32(2), .generation = u32(1) }, layer_state.clone());

    for (auto effect_camera : { ""_str, "effect"_str }) {
        effect->SetCamera(effect_camera);
        for (auto layer_camera : { ""_str, "global_perspective"_str }) {
            layer->SetCamera(layer_camera);
            for (const auto source : { layer_state.as_ptr(), effect_state.as_ptr() }) {
                const auto offset = state->ComputeParallaxOffset(
                    *source, *camera, owe::SceneRenderViewKind::Primary);
                EXPECT_NEAR(offset[usize()], (2667.97363f - 1920.0f) * 0.6f * 0.13f, 1e-4f);
                EXPECT_NEAR(offset[usize(1)], (1349.58765f - 1080.0f) * 0.6f * 0.13f, 1e-4f);
            }
        }
    }
}

// Wallpaper 3430271967 blends a framebuffer sample back through a child effect.
// Its implicit parallax origin must match the photo, including after effect toggles.
TEST(UniformSourceParallax, ComposeLayerCameraSharesParentParallaxOrigin) {
    auto camera_node = Arc<owe::SceneNode>::make(Eigen::Vector3f { 1920.0f, 1080.0f, 0.0f },
                                                 Eigen::Vector3f::Ones(),
                                                 Eigen::Vector3f::Zero());
    auto camera =
        Arc<owe::SceneCamera>::make(owe::SceneCamera::MakeOrthographic(3840, 2160, -1.0, 1.0));
    camera->AttatchNode(camera_node.as_ptr());
    auto resolver = Arc<owe::UniformCameraResolver>::make(camera.clone());
    auto state    = Arc<owe::UniformSceneState>::make(Arc<owe::AudioResponseDemand>::make());
    state->SetOrthographicImplicitParallax(true);
    state->SetOrtho(3840.0f, 2160.0f);
    state->CameraParallax() = { true, 0.07f, 0.0f, 1.0f };
    state->SetPointerInput(0.5, 0.5);
    state->Advance(owe::SceneFrame {});

    auto photo   = Arc<owe::SceneNode>::make(Eigen::Vector3f { 1920.0f, 1080.0f, 0.0f },
                                             Eigen::Vector3f { 0.54125f, 0.54125f, 1.0f },
                                             Eigen::Vector3f::Zero());
    auto compose = Arc<owe::SceneNode>::make(Eigen::Vector3f { 1680.87378f, 730.31299f, 0.0f },
                                             Eigen::Vector3f { 5.48290f, 5.48290f, 1.0f },
                                             Eigen::Vector3f::Zero());
    auto effect  = Arc<owe::SceneNode>::make();
    photo->AppendChild(compose.clone());
    effect->SetParentAnchor(compose.as_ptr());
    compose->SetCamera("_rt_node_8_layer_camera"_str);
    auto layer =
        Arc<owe::SceneNodeLayer>::make(compose.as_ptr(), 3840.0f, 2160.0f, "_rt_composite"_str);
    compose->AttachLayer(layer.clone());

    auto photo_state         = Arc<owe::UniformNodeState>::make(photo.clone(), resolver.clone());
    auto compose_state       = Arc<owe::UniformNodeState>::make(compose.clone(), resolver.clone());
    auto effect_state        = Arc<owe::UniformNodeState>::make(effect.clone(), resolver.clone());
    photo_state->object_id   = i32(16);
    compose_state->object_id = effect_state->object_id = i32(94);
    effect_state->effect_projection_node               = Some(compose.clone());
    state->SetNodeState({ .index = u32(1), .generation = u32(1) }, photo_state.clone());
    state->SetNodeState({ .index = u32(2), .generation = u32(1) }, compose_state.clone());
    state->SetNodeState({ .index = u32(3), .generation = u32(1) }, effect_state.clone());

    const auto photo_offset =
        state->ComputeParallaxOffset(*photo_state, *camera, owe::SceneRenderViewKind::Primary);
    for (double pointer : { 0.5, 0.9 }) {
        state->SetPointerInput(pointer, pointer);
        state->Advance(owe::SceneFrame {});
        const auto expected_offset =
            state->ComputeParallaxOffset(*photo_state, *camera, owe::SceneRenderViewKind::Primary);
        for (bool intermediate : { true, false, true }) {
            layer->ConfigureSourceDraw(intermediate);
            const auto compose_offset = state->ComputeParallaxOffset(
                *compose_state, *camera, owe::SceneRenderViewKind::Primary);
            const auto effect_offset = state->ComputeParallaxOffset(
                *effect_state, *camera, owe::SceneRenderViewKind::Primary);
            EXPECT_NEAR(compose_offset[usize()], expected_offset[usize()], 1e-4f);
            EXPECT_NEAR(compose_offset[usize(1)], expected_offset[usize(1)], 1e-4f);
            EXPECT_NEAR(effect_offset[usize()], expected_offset[usize()], 1e-4f);
            EXPECT_NEAR(effect_offset[usize(1)], expected_offset[usize(1)], 1e-4f);
        }
    }

    // Fixture must still discriminate the old bug: origin at compose world
    // position (not photo) yields a clearly different shift at amount 0.07.
    compose->UpdateTrans();
    const Eigen::Vector2f compose_world =
        compose->ModelTrans().block<3, 1>(0, 3).head<2>().cast<float>();
    const Eigen::Vector2f camera_pos = camera->GetPosition().head<2>().cast<float>();
    const Eigen::Vector2f buggy_offset =
        (compose_world - camera_pos).cwiseProduct(Eigen::Vector2f { 1.0f, 1.0f }) * 0.07f;
    const float buggy_delta = std::hypot(buggy_offset.x() - photo_offset[usize()],
                                         buggy_offset.y() - photo_offset[usize(1)]);
    EXPECT_GT(buggy_delta, 1.0f);
}

TEST(UniformSourceParallax, ComposedOriginRespectsPropagationAndAuthoredDepth) {
    auto camera =
        Arc<owe::SceneCamera>::make(owe::SceneCamera::MakeOrthographic(3840, 2160, -1.0, 1.0));
    auto resolver = Arc<owe::UniformCameraResolver>::make(camera.clone());
    auto state    = Arc<owe::UniformSceneState>::make(Arc<owe::AudioResponseDemand>::make());
    state->SetOrthographicImplicitParallax(true);
    state->CameraParallax() = { true, 0.1f, 0.0f, 0.0f };
    auto parent             = Arc<owe::SceneNode>::make(
        Eigen::Vector3f { 100.0f, 200.0f, 0.0f }, Eigen::Vector3f::Ones(), Eigen::Vector3f::Zero());
    auto child = Arc<owe::SceneNode>::make(
        Eigen::Vector3f { 30.0f, 40.0f, 0.0f }, Eigen::Vector3f::Ones(), Eigen::Vector3f::Zero());
    child->SetParentAnchor(parent.as_ptr());
    child->SetCamera("layer"_str);
    auto layer =
        Arc<owe::SceneNodeLayer>::make(child.as_ptr(), 3840.0f, 2160.0f, "_rt_composite"_str);
    child->AttachLayer(layer.clone());
    auto effect             = Arc<owe::SceneNode>::make();
    auto parent_state       = Arc<owe::UniformNodeState>::make(parent.clone(), resolver.clone());
    auto child_state        = Arc<owe::UniformNodeState>::make(child.clone(), resolver.clone());
    auto effect_state       = Arc<owe::UniformNodeState>::make(effect.clone(), resolver.clone());
    parent_state->object_id = i32(1);
    child_state->object_id = effect_state->object_id = i32(2);
    effect_state->effect_projection_node             = Some(child.clone());
    state->SetNodeState({ .index = u32(1), .generation = u32(1) }, parent_state.clone());
    state->SetNodeState({ .index = u32(2), .generation = u32(1) }, child_state.clone());
    state->SetNodeState({ .index = u32(3), .generation = u32(1) }, effect_state.clone());
    auto expect_offset = [&](float x, float y) {
        for (bool intermediate : { true, false, true }) {
            layer->ConfigureSourceDraw(intermediate);
            for (auto source : { child_state.as_ptr(), effect_state.as_ptr() }) {
                const auto offset = state->ComputeParallaxOffset(
                    *source, *camera, owe::SceneRenderViewKind::Primary);
                EXPECT_NEAR(offset[usize()], x, 1e-4f);
                EXPECT_NEAR(offset[usize(1)], y, 1e-4f);
            }
        }
    };
    parent_state->parallax                       = { { 1.0f, 1.0f }, true };
    parent_state->propagate_parallax_to_children = false;
    child_state->parallax                        = { { 0.0f, 0.0f }, true };
    expect_offset(0.0f, 0.0f);
    child_state->parallax.depth = { 0.5f, 0.5f };
    expect_offset(6.5f, 12.0f);
    child_state->parallax.authored = false;
    expect_offset(13.0f, 24.0f);
    parent_state->propagate_parallax_to_children = true;
    child_state->parallax.authored               = true;
    expect_offset(10.0f, 20.0f);
    parent_state->parallax.authored = false;
    expect_offset(6.5f, 12.0f);
    child_state->parallax.depth = { 0.0f, 0.0f };
    expect_offset(0.0f, 0.0f);
    child_state->parallax.authored = false;
    expect_offset(10.0f, 20.0f);
    child->SetPerspective(true);
    expect_offset(13.0f, 24.0f);
    child->SetPerspective(false);
    parent->SetPerspective(true);
    expect_offset(13.0f, 24.0f);
    parent->SetPerspective(false);

    auto ancestor            = Arc<owe::SceneNode>::make();
    auto ancestor_state      = Arc<owe::UniformNodeState>::make(ancestor.clone(), resolver.clone());
    ancestor_state->parallax = { { 2.0f, 2.0f }, true };
    state->SetNodeState({ .index = u32(4), .generation = u32(1) }, ancestor_state.clone());
    parent->SetParentAnchor(ancestor.as_ptr());
    parent->SetCamera("parent_layer"_str);
    parent->AttachLayer(
        Arc<owe::SceneNodeLayer>::make(parent.as_ptr(), 3840.0f, 2160.0f, "_rt_parent"_str));
    parent_state->propagate_parallax_to_children = false;
    expect_offset(13.0f, 24.0f);
    parent_state->propagate_parallax_to_children = true;
    expect_offset(0.0f, 0.0f);
    ancestor_state->parallax.authored = false;
    expect_offset(0.0f, 0.0f);
    child->SetParentAnchor(nullptr);
    expect_offset(3.0f, 4.0f);
    child->SetParentAnchor(parent.as_ptr());
    expect_offset(0.0f, 0.0f);
}

TEST(UniformSourceParallax, OrthographicOmittedDepthUsesImplicitParallax) {
    owe::Scene scene;
    scene.SetOrtho({ i32(1920), i32(1080) });

    auto camera_node = Arc<owe::SceneNode>::make(Eigen::Vector3f { 960.0f, 540.0f, 0.0f },
                                                 Eigen::Vector3f { 1.0f, 1.0f, 1.0f },
                                                 Eigen::Vector3f::Zero());
    auto camera =
        Arc<owe::SceneCamera>::make(owe::SceneCamera::MakeOrthographic(1920, 1080, -1.0, 1.0));
    camera->AttatchNode(camera_node.as_ptr());
    scene.RegisterCamera(String::make("default"_str), camera.clone());
    ASSERT_TRUE(scene.SetActiveCamera("default"_str));

    auto layer = Arc<owe::SceneNode>::make(Eigen::Vector3f { 1200.0f, 700.0f, 0.0f },
                                           Eigen::Vector3f { 1.0f, 1.0f, 1.0f },
                                           Eigen::Vector3f::Zero());
    auto mesh  = Arc<owe::SceneMesh>::make();
    mesh->AddMaterial(owe::SceneMaterial {});
    owe::SceneMesh::Submesh submesh;
    submesh.material_slot = u32();
    mesh->Submeshes().push(std::move(submesh));
    layer->AddMesh(mesh.clone());
    scene.RootMut()->AppendChild(layer.clone());
    scene.RebuildResourceIndex();

    auto state = Arc<owe::UniformSceneState>::make(Arc<owe::AudioResponseDemand>::make());
    state->SetOrthographicImplicitParallax(true);
    state->CameraParallax() = { true, 0.5f, 0.0f, 0.36f };
    state->SetOrtho(1920.0f, 1080.0f);
    state->SetPointerInput(0.0, 1.0);
    state->Advance(owe::SceneFrame {});

    auto camera_resolver = Arc<owe::UniformCameraResolver>::make(camera.clone());
    camera_resolver->Add(String::make("default"_str), camera.clone());

    auto layer_state = Arc<owe::UniformNodeState>::make(layer.clone(), camera_resolver.clone());
    layer_state->object_id         = i32(1);
    layer_state->parallax.depth    = { 0.0f, 0.0f };
    layer_state->parallax.authored = false;
    state->SetNodeState({ .index = rstd::u32(1), .generation = rstd::u32(1) }, layer_state.clone());

    owe::TransformUniformSource source(state.clone(), layer_state.clone());
    state->CameraParallax().enable = false;
    auto mvp_without_parallax      = scene_test::Capture(
        scene.Runtime().Frame(), source, owe::TransformUniformOutput::ModelViewProjection);
    state->CameraParallax().enable = true;
    auto mvp_with_parallax         = scene_test::Capture(
        scene.Runtime().Frame(), source, owe::TransformUniformOutput::ModelViewProjection);
    ASSERT_GT(mvp_without_parallax.size().to_primitive(), 13u);
    ASSERT_GT(mvp_with_parallax.size().to_primitive(), 13u);
    EXPECT_TRUE(std::abs(mvp_without_parallax[rstd::usize(12)] -
                         mvp_with_parallax[rstd::usize(12)]) > 1e-5f ||
                std::abs(mvp_without_parallax[rstd::usize(13)] -
                         mvp_with_parallax[rstd::usize(13)]) > 1e-5f);
}

TEST(UniformSourceParallax, UnregisteredContainerRootDoesNotPoisonChildren) {
    owe::Scene scene;
    scene.SetOrtho({ i32(3840), i32(2160) });

    auto camera_node = Arc<owe::SceneNode>::make(Eigen::Vector3f { 1920.0f, 1080.0f, 0.0f },
                                                 Eigen::Vector3f { 1.0f, 1.0f, 1.0f },
                                                 Eigen::Vector3f::Zero());
    auto camera =
        Arc<owe::SceneCamera>::make(owe::SceneCamera::MakeOrthographic(3840, 2160, -1.0, 1.0));
    camera->AttatchNode(camera_node.as_ptr());
    scene.RegisterCamera(String::make("default"_str), camera.clone());
    ASSERT_TRUE(scene.SetActiveCamera("default"_str));

    auto container = Arc<owe::SceneNode>::make(Eigen::Vector3f { 1982.0f, 1053.0f, 0.0f },
                                               Eigen::Vector3f { 1.0f, 1.0f, 1.0f },
                                               Eigen::Vector3f::Zero());
    auto child     = Arc<owe::SceneNode>::make(Eigen::Vector3f { -76.0f, -3.0f, 0.0f },
                                               Eigen::Vector3f { 1.0f, 1.0f, 1.0f },
                                               Eigen::Vector3f::Zero());
    auto mesh      = Arc<owe::SceneMesh>::make();
    mesh->AddMaterial(owe::SceneMaterial {});
    owe::SceneMesh::Submesh submesh;
    submesh.material_slot = u32();
    mesh->Submeshes().push(std::move(submesh));
    child->AddMesh(mesh.clone());
    container->AppendChild(child.clone());
    scene.RootMut()->AppendChild(container.clone());
    scene.RebuildResourceIndex();

    auto state = Arc<owe::UniformSceneState>::make(Arc<owe::AudioResponseDemand>::make());
    state->SetOrthographicImplicitParallax(true);
    state->CameraParallax() = { true, 0.03f, 0.0f, 0.36f };
    state->SetOrtho(3840.0f, 2160.0f);
    state->SetPointerInput(0.0, 1.0);
    state->Advance(owe::SceneFrame {});

    auto camera_resolver = Arc<owe::UniformCameraResolver>::make(camera.clone());
    camera_resolver->Add(String::make("default"_str), camera.clone());

    auto child_state = Arc<owe::UniformNodeState>::make(child.clone(), camera_resolver.clone());
    child_state->object_id         = i32(2);
    child_state->parallax.depth    = { -1.12f, -1.36f };
    child_state->parallax.authored = true;
    state->SetNodeState({ .index = rstd::u32(2), .generation = rstd::u32(1) }, child_state.clone());

    owe::TransformUniformSource source(state.clone(), child_state.clone());
    auto                        mvp = scene_test::Capture(
        scene.Runtime().Frame(), source, owe::TransformUniformOutput::ModelViewProjection);

    const Eigen::Vector2f camera_pos { 1920.0f, 1080.0f };
    const Eigen::Vector2f mouse_vec { 691.2f, 388.8f };
    const Eigen::Vector2f depth { -1.12f, -1.36f };
    const Eigen::Vector2f base { 1906.0f, 1050.0f };
    const Eigen::Vector2f offset    = (base - camera_pos + mouse_vec).cwiseProduct(depth) * 0.03f;
    const Eigen::Vector2f final_pos = base + offset;
    const Eigen::Vector2f expected {
        (final_pos.x() - 1920.0f) / 1920.0f,
        (final_pos.y() - 1080.0f) / 1080.0f,
    };

    ASSERT_GT(mvp.size().to_primitive(), 13u);
    EXPECT_NEAR(mvp[rstd::usize(12)], expected.x(), 1e-5f);
    EXPECT_NEAR(mvp[rstd::usize(13)], expected.y(), 1e-5f);
}

TEST(UniformSourceParallax, DisablePropagationBlocksInheritance) {
    owe::Scene scene;
    scene.SetOrtho({ i32(3840), i32(2160) });

    auto camera_node = Arc<owe::SceneNode>::make(Eigen::Vector3f { 1920.0f, 1080.0f, 0.0f },
                                                 Eigen::Vector3f { 1.0f, 1.0f, 1.0f },
                                                 Eigen::Vector3f::Zero());
    auto camera =
        Arc<owe::SceneCamera>::make(owe::SceneCamera::MakeOrthographic(3840, 2160, -1.0, 1.0));
    camera->AttatchNode(camera_node.as_ptr());
    scene.RegisterCamera(String::make("default"_str), camera.clone());
    ASSERT_TRUE(scene.SetActiveCamera("default"_str));

    auto parent = Arc<owe::SceneNode>::make(Eigen::Vector3f { 1982.0f, 1053.0f, 0.0f },
                                            Eigen::Vector3f { 1.0f, 1.0f, 1.0f },
                                            Eigen::Vector3f::Zero());
    auto child  = Arc<owe::SceneNode>::make(Eigen::Vector3f { -76.0f, -3.0f, 0.0f },
                                            Eigen::Vector3f { 1.0f, 1.0f, 1.0f },
                                            Eigen::Vector3f::Zero());
    auto mesh   = Arc<owe::SceneMesh>::make();
    mesh->AddMaterial(owe::SceneMaterial {});
    owe::SceneMesh::Submesh submesh;
    submesh.material_slot = u32();
    mesh->Submeshes().push(std::move(submesh));
    child->AddMesh(mesh.clone());
    parent->AppendChild(child.clone());
    scene.RootMut()->AppendChild(parent.clone());
    scene.RebuildResourceIndex();

    auto state = Arc<owe::UniformSceneState>::make(Arc<owe::AudioResponseDemand>::make());
    state->SetOrthographicImplicitParallax(true);
    state->CameraParallax() = { true, 0.03f, 0.0f, 0.36f };
    state->SetOrtho(3840.0f, 2160.0f);
    state->SetPointerInput(0.0, 1.0);
    state->Advance(owe::SceneFrame {});

    auto camera_resolver = Arc<owe::UniformCameraResolver>::make(camera.clone());
    camera_resolver->Add(String::make("default"_str), camera.clone());

    auto parent_state = Arc<owe::UniformNodeState>::make(parent.clone(), camera_resolver.clone());
    parent_state->object_id                      = i32(1);
    parent_state->parallax.depth                 = { -1.56f, -0.79f };
    parent_state->parallax.authored              = true;
    parent_state->propagate_parallax_to_children = false;
    auto child_state = Arc<owe::UniformNodeState>::make(child.clone(), camera_resolver.clone());
    child_state->object_id         = i32(2);
    child_state->parallax.depth    = { 0.0f, 0.0f };
    child_state->parallax.authored = false;
    state->SetNodeState({ .index = rstd::u32(1), .generation = rstd::u32(1) },
                        parent_state.clone());
    state->SetNodeState({ .index = rstd::u32(2), .generation = rstd::u32(1) }, child_state.clone());

    owe::TransformUniformSource source(state.clone(), child_state.clone());
    auto                        capture_mvp = [&]() {
        return scene_test::Capture(
            scene.Runtime().Frame(), source, owe::TransformUniformOutput::ModelViewProjection);
    };

    parent_state->propagate_parallax_to_children = true;
    auto mvp_inherited                           = capture_mvp();

    parent_state->propagate_parallax_to_children = false;
    auto mvp_blocked                             = capture_mvp();

    ASSERT_GT(mvp_inherited.size().to_primitive(), 13u);
    ASSERT_GT(mvp_blocked.size().to_primitive(), 13u);
    EXPECT_TRUE(std::abs(mvp_inherited[rstd::usize(12)] - mvp_blocked[rstd::usize(12)]) > 1e-5f ||
                std::abs(mvp_inherited[rstd::usize(13)] - mvp_blocked[rstd::usize(13)]) > 1e-5f);
}

TEST(UniformSourceParallax, PerspectiveWithoutAuthoredParallaxDepthSkipsShift) {
    owe::Scene scene;
    scene.SetOrtho({ i32(1920), i32(1080) });

    auto camera = Arc<owe::SceneCamera>::make(
        owe::SceneCamera::MakePerspective(16.0 / 9.0, 0.1, 10000.0, 60.0));
    camera->SetLookAt(Eigen::Vector3d { -1.69, 0.62, 9.29 },
                      Eigen::Vector3d { -1.58, 0.60, 8.30 },
                      Eigen::Vector3d::UnitY());
    scene.RegisterCamera(String::make("default"_str), camera.clone());
    ASSERT_TRUE(scene.SetActiveCamera("default"_str));

    auto layer = Arc<owe::SceneNode>::make(Eigen::Vector3f { 0.0f, 0.0f, 3.0f },
                                           Eigen::Vector3f { 0.0025f, 0.0025f, 5.0f },
                                           Eigen::Vector3f::Zero());
    auto mesh  = Arc<owe::SceneMesh>::make();
    mesh->AddMaterial(owe::SceneMaterial {});
    owe::SceneMesh::Submesh submesh;
    submesh.material_slot = u32();
    mesh->Submeshes().push(std::move(submesh));
    layer->AddMesh(mesh.clone());
    scene.RootMut()->AppendChild(layer.clone());
    scene.RebuildResourceIndex();

    auto state = Arc<owe::UniformSceneState>::make(Arc<owe::AudioResponseDemand>::make());
    state->SetOrthographicImplicitParallax(false);
    state->CameraParallax() = { true, 2.0f, 0.0f, 1.0f };
    state->SetOrtho(1920.0f, 1080.0f);
    state->SetPointerInput(0.0, 1.0);
    state->Advance(owe::SceneFrame {});

    auto camera_resolver = Arc<owe::UniformCameraResolver>::make(camera.clone());
    camera_resolver->Add(String::make("default"_str), camera.clone());

    auto layer_state = Arc<owe::UniformNodeState>::make(layer.clone(), camera_resolver.clone());
    layer_state->object_id         = i32(31);
    layer_state->parallax.depth    = { 0.0f, 0.0f };
    layer_state->parallax.authored = false;
    state->SetNodeState({ .index = rstd::u32(1), .generation = rstd::u32(1) }, layer_state.clone());

    owe::TransformUniformSource source(state.clone(), layer_state.clone());
    state->CameraParallax().enable = false;
    auto mvp_without_parallax      = scene_test::Capture(
        scene.Runtime().Frame(), source, owe::TransformUniformOutput::ModelViewProjection);
    state->CameraParallax().enable = true;
    auto mvp_with_parallax         = scene_test::Capture(
        scene.Runtime().Frame(), source, owe::TransformUniformOutput::ModelViewProjection);
    ASSERT_GT(mvp_without_parallax.size().to_primitive(), 13u);
    ASSERT_GT(mvp_with_parallax.size().to_primitive(), 13u);
    EXPECT_NEAR(mvp_without_parallax[rstd::usize(12)], mvp_with_parallax[rstd::usize(12)], 1e-5f);
    EXPECT_NEAR(mvp_without_parallax[rstd::usize(13)], mvp_with_parallax[rstd::usize(13)], 1e-5f);
}

TEST(UniformSourceParallax, PerspectiveWithAuthoredParallaxDepthAppliesShift) {
    owe::Scene scene;
    scene.SetOrtho({ i32(1920), i32(1080) });

    auto camera = Arc<owe::SceneCamera>::make(
        owe::SceneCamera::MakePerspective(16.0 / 9.0, 0.1, 10000.0, 60.0));
    camera->SetLookAt(
        Eigen::Vector3d { 0.0, 0.0, 5.0 }, Eigen::Vector3d::Zero(), Eigen::Vector3d::UnitY());
    scene.RegisterCamera(String::make("default"_str), camera.clone());
    ASSERT_TRUE(scene.SetActiveCamera("default"_str));

    auto layer = Arc<owe::SceneNode>::make(
        Eigen::Vector3f { 1.0f, 2.0f, -3.0f }, Eigen::Vector3f::Ones(), Eigen::Vector3f::Zero());
    auto mesh = Arc<owe::SceneMesh>::make();
    mesh->AddMaterial(owe::SceneMaterial {});
    owe::SceneMesh::Submesh submesh;
    submesh.material_slot = u32();
    mesh->Submeshes().push(std::move(submesh));
    layer->AddMesh(mesh.clone());
    scene.RootMut()->AppendChild(layer.clone());
    scene.RebuildResourceIndex();

    auto state = Arc<owe::UniformSceneState>::make(Arc<owe::AudioResponseDemand>::make());
    state->SetOrthographicImplicitParallax(false);
    state->CameraParallax() = { true, 0.5f, 0.0f, 1.0f };
    state->SetOrtho(1920.0f, 1080.0f);
    state->SetPointerInput(0.0, 1.0);
    state->Advance(owe::SceneFrame {});

    auto camera_resolver = Arc<owe::UniformCameraResolver>::make(camera.clone());
    camera_resolver->Add(String::make("default"_str), camera.clone());

    auto layer_state = Arc<owe::UniformNodeState>::make(layer.clone(), camera_resolver.clone());
    layer_state->object_id         = i32(1);
    layer_state->parallax.depth    = { 1.0f, 1.0f };
    layer_state->parallax.authored = true;
    state->SetNodeState({ .index = rstd::u32(1), .generation = rstd::u32(1) }, layer_state.clone());

    owe::TransformUniformSource source(state.clone(), layer_state.clone());
    state->CameraParallax().enable = false;
    auto mvp_without_parallax      = scene_test::Capture(
        scene.Runtime().Frame(), source, owe::TransformUniformOutput::ModelViewProjection);
    state->CameraParallax().enable = true;
    auto mvp_with_parallax         = scene_test::Capture(
        scene.Runtime().Frame(), source, owe::TransformUniformOutput::ModelViewProjection);
    ASSERT_GT(mvp_without_parallax.size().to_primitive(), 13u);
    ASSERT_GT(mvp_with_parallax.size().to_primitive(), 13u);
    EXPECT_TRUE(std::abs(mvp_without_parallax[rstd::usize(12)] -
                         mvp_with_parallax[rstd::usize(12)]) > 1e-5f ||
                std::abs(mvp_without_parallax[rstd::usize(13)] -
                         mvp_with_parallax[rstd::usize(13)]) > 1e-5f);
}

// A layer scaled to no area (More Physics' sky gradient layer, 0 x 0) still makes its composite in
// Wallpaper Engine: the matrices an effect pass uses must not collapse with the layer's scale
// (owe's were singular, so the composite came out black).
TEST(TransformUniformSource, EffectMatricesOfALayerWithNoAreaStayInvertible) {
    auto camera =
        Arc<owe::SceneCamera>::make(owe::SceneCamera::MakeOrthographic(200, 100, -1.0, 1.0));
    auto node  = Arc<owe::SceneNode>::make();
    auto layer = Arc<owe::SceneNode>::make();
    layer->SetTranslate({ 100, 50, 0 });
    layer->SetScale({ 0, 0, 0 });

    auto uniform_state = Arc<owe::UniformSceneState>::make(Arc<owe::AudioResponseDemand>::make());
    auto resolver      = Arc<owe::UniformCameraResolver>::make(camera.clone());
    auto node_state    = Arc<owe::UniformNodeState>::make(node.clone(), resolver.clone());
    node_state->effect_projection_node = Some(layer.clone());
    node_state->effect_projection_size = { 40.0f, 20.0f };
    owe::TransformUniformSource transform_source(uniform_state.clone(), node_state.clone());

    auto projected = scene_test::Capture(owe::SceneFrame {},
                                         transform_source,
                                         owe::TransformUniformOutput::EffectModelViewProjection);
    ASSERT_EQ(projected.size(), usize(16));
    // as a layer of scale 1 (the existing test shows 0.4 and 0.6 for a scale of 2 and 3)
    EXPECT_FLOAT_EQ(projected[usize()], 0.2f);
    EXPECT_FLOAT_EQ(projected[usize(5)], 0.2f);
    auto inverse =
        scene_test::Capture(owe::SceneFrame {},
                            transform_source,
                            owe::TransformUniformOutput::EffectModelViewProjectionInverse);
    ASSERT_EQ(inverse.size(), usize(16));
    for (usize i {}; i < inverse.size(); ++i) EXPECT_TRUE(std::isfinite(inverse[i]));
    EXPECT_FLOAT_EQ(inverse[usize()], 5.0f);
}

// A tube light (ltube) runs from its origin 2 units along its x axis, scaled and turned with the
// light (model-light-tube: scale 4 makes it 8 units long, a quarter turn about z points it up).
TEST(LightUniformSource, PublishesTheSegmentOfATubeLight) {
    auto node = Arc<owe::SceneNode>::make();
    node->SetTranslate({ 1.0f, 2.0f, 3.0f });
    node->SetScale({ 4.0f, 1.0f, 1.0f });
    node->SetRotation({ 0.0f, 0.0f, 0.5f * 3.14159265f });

    owe::SceneLight::Desc desc;
    desc.type   = owe::SceneLightType::Tube;
    desc.color  = { 1.0f, 1.0f, 1.0f };
    desc.radius = 20.0f;
    owe::Scene scene;
    auto       light = Box<owe::SceneLight>::make(desc);
    light->setNode(node.as_ptr());
    (void)scene.RegisterLight(rstd::move(light));
    owe::LightUniformSource source(ref<owe::Scene>::from_raw_parts(&scene));
    owe::SceneFrame         frame;

    auto position = scene_test::Capture(frame, source, owe::LightUniformOutput::Position);
    EXPECT_NEAR(position[usize()], 1.0f, 1e-5f);
    EXPECT_NEAR(position[usize(1)], 2.0f, 1e-5f);
    EXPECT_NEAR(position[usize(2)], 3.0f, 1e-5f);

    auto segment = scene_test::Capture(frame, source, owe::LightUniformOutput::DirectionType);
    EXPECT_NEAR(segment[usize()], 0.0f, 1e-4f);
    EXPECT_NEAR(segment[usize(1)], 8.0f, 1e-4f);
    EXPECT_NEAR(segment[usize(2)], 0.0f, 1e-4f);
    EXPECT_FLOAT_EQ(segment[usize(3)], static_cast<float>(owe::SceneLightType::Tube));
}

// A script can build a mesh of its own (thisScene.createModelData) and show it as a layer; it later
// rewrites the vertices with applyData. More Physics draws its cloth this way.
TEST(SceneParserScript, ScriptBuiltModelBecomesAMeshLayerWhoseVerticesItRewrites) {
    const auto dir = std::filesystem::temp_directory_path() / "owe-script-model-data";
    std::filesystem::remove_all(dir);
    std::filesystem::create_directories(dir / "materials");
    std::ofstream(dir / "materials/mesh.json") << R"({"passes": [{"shader": "genericimage2",
        "blending": "translucent", "textures": ["gradient/gradient_rainbow"]}]})";

    auto document = owe::wpscene::ParseSceneDocumentJson(
        R"JSON({
            "camera": {},
            "general": {},
            "objects": [
                {
                    "id": 90,
                    "name": "Controller",
                    "visible": {
                        "value": true,
                        "script": "const material = engine.registerAsset('materials/mesh.json'); let data; let frame = 0; export function init(value) { const v = new Float32Array(32); for (let i = 0; i < 4; ++i) { v[i * 8] = i; v[i * 8 + 7] = i; } data = thisScene.createModelData({boundingBoxMins: new Vec3(-1, -1, -1), boundingBoxMaxs: new Vec3(5, 5, 5), shapes: [{vertexBuffer: v, indexBuffer: new Uint16Array([0, 1, 2, 0, 2, 3]), vertexFormat: [IModelData.POSITION, IModelData.NORMAL, IModelData.UV], material: material, isVertexBufferDynamic: true}]}); const layer = thisScene.createLayer({name: 'built', model: data}); layer.origin = new Vec3(10, 20, 0); return value; } export function update(value) { const v = new Float32Array(32); v[0] = 42; data.applyData({shapes: [{vertexBuffer: v}]}); return value; }"
                    }
                }
            ]
        })JSON"_str,
        owe::wpscene::kSceneVersionUnknown);
    ASSERT_TRUE(document.is_some());

    auto assets = owe::fs::make_physical_fs(
        owe::fs::Path(rstd::cppstd::as_str(WAYWALLEN_ASSETS_DIR).unwrap()));
    auto own =
        owe::fs::make_physical_fs(owe::fs::Path(rstd::cppstd::as_str(dir.string()).unwrap()));
    ASSERT_TRUE(assets.is_ok());
    ASSERT_TRUE(own.is_ok());
    owe::fs::VFS vfs;
    ASSERT_TRUE(vfs.mount("/assets"_str, rstd::move(assets).unwrap_unchecked()).is_ok());
    ASSERT_TRUE(vfs.mount("/assets"_str, rstd::move(own).unwrap_unchecked()).is_ok());

    wavsen::audio::SoundManager sound_manager;
    owe::SceneParser            parser;
    auto                        parsed = parser.Parse(
        "script-model-data"_str,
        ref<owe::wpscene::SceneDocument>::from_raw_parts(rstd::addressof(*document)),
        mut_ref<owe::fs::VFS>::from_raw_parts(rstd::addressof(vfs)),
        mut_ref<wavsen::audio::SoundManager>::from_raw_parts(rstd::addressof(sound_manager)));
    ASSERT_TRUE(parsed.is_ok());
    auto scene = rstd::move(parsed).unwrap();

    auto built = scene.scene->RootMut()->FindByName("built"_str);
    ASSERT_NE(built, nullptr);
    EXPECT_TRUE(built->Visible());
    EXPECT_FLOAT_EQ(built->Translate().x(), 10.0f);
    ASSERT_TRUE(built->Mesh());
    EXPECT_TRUE(built->Mesh()->Dynamic());
    ASSERT_EQ(built->Mesh()->Submeshes().len(), usize(1));
    const auto& submesh = built->Mesh()->Submeshes()[usize()];
    ASSERT_EQ(submesh.vertex_arrays.len(), usize(1));
    ASSERT_EQ(submesh.index_arrays.len(), usize(1));
    EXPECT_EQ(submesh.vertex_arrays[usize()].VertexCount(), usize(4));
    EXPECT_EQ(submesh.index_arrays[usize()].DataCount(), usize(6));
    // the first vertex's position x, before and after the update
    EXPECT_FLOAT_EQ(submesh.vertex_arrays[usize()].Data()[0], 0.0f);
    owe::script::TickSceneScripts(*scene.scene, owe::script::FrameInputs {});
    EXPECT_FLOAT_EQ(built->Mesh()->Submeshes()[usize()].vertex_arrays[usize()].Data()[0], 42.0f);
    EXPECT_TRUE(built->Mesh()->Dirty().load());

    std::filesystem::remove_all(dir);
}

// A script's mesh can carry 4-float texture coordinates (IModelData.UV_VEC4, a_TexCoordVec4) and a vertex colour
// (IModelData.COLOR, a_Color4u) as well as position, normal and signed tangent: the 2.9 reactive fog's volume is
// 18 floats a vertex. Their vertex format used to drop the last two, reading the buffer with a stride of 10.
TEST(SceneParserScript, ScriptMeshesTakeUvVec4AndColorAttributes) {
    const auto dir = std::filesystem::temp_directory_path() / "owe-script-model-attributes";
    std::filesystem::remove_all(dir);
    std::filesystem::create_directories(dir / "materials");
    std::ofstream(dir / "materials/mesh.json") << R"({"passes": [{"shader": "genericimage2",
        "blending": "translucent", "textures": ["gradient/gradient_rainbow"]}]})";

    auto document = owe::wpscene::ParseSceneDocumentJson(
        R"JSON({
            "camera": {},
            "general": {},
            "objects": [
                {
                    "id": 90,
                    "name": "Controller",
                    "visible": {
                        "value": true,
                        "script": "const material = engine.registerAsset('materials/mesh.json'); export function init(value) { const v = new Float32Array(18 * 3); for (let i = 0; i < 3; ++i) { v[i * 18] = i; v[i * 18 + 13] = 7 + i; v[i * 18 + 17] = 9; } const data = thisScene.createModelData({boundingBoxMins: new Vec3(-1, -1, -1), boundingBoxMaxs: new Vec3(5, 5, 5), shapes: [{vertexBuffer: v, indexBuffer: new Uint16Array([0, 1, 2]), vertexFormat: [IModelData.POSITION, IModelData.NORMAL, IModelData.TANGENT_SIGNED, IModelData.UV_VEC4, IModelData.COLOR], material: material}]}); thisScene.createLayer({name: 'fog', model: data}); return value; } export function update(value) { return value; }"
                    }
                }
            ]
        })JSON"_str,
        owe::wpscene::kSceneVersionUnknown);
    ASSERT_TRUE(document.is_some());

    auto assets = owe::fs::make_physical_fs(
        owe::fs::Path(rstd::cppstd::as_str(WAYWALLEN_ASSETS_DIR).unwrap()));
    auto own =
        owe::fs::make_physical_fs(owe::fs::Path(rstd::cppstd::as_str(dir.string()).unwrap()));
    ASSERT_TRUE(assets.is_ok());
    ASSERT_TRUE(own.is_ok());
    owe::fs::VFS vfs;
    ASSERT_TRUE(vfs.mount("/assets"_str, rstd::move(assets).unwrap_unchecked()).is_ok());
    ASSERT_TRUE(vfs.mount("/assets"_str, rstd::move(own).unwrap_unchecked()).is_ok());

    wavsen::audio::SoundManager sound_manager;
    owe::SceneParser            parser;
    auto                        parsed = parser.Parse(
        "script-model-attributes"_str,
        ref<owe::wpscene::SceneDocument>::from_raw_parts(rstd::addressof(*document)),
        mut_ref<owe::fs::VFS>::from_raw_parts(rstd::addressof(vfs)),
        mut_ref<wavsen::audio::SoundManager>::from_raw_parts(rstd::addressof(sound_manager)));
    ASSERT_TRUE(parsed.is_ok());
    auto scene = rstd::move(parsed).unwrap();

    auto fog = scene.scene->RootMut()->FindByName("fog"_str);
    ASSERT_NE(fog, nullptr);
    ASSERT_TRUE(fog->Mesh());
    ASSERT_EQ(fog->Mesh()->Submeshes().len(), usize(1));
    const auto& array = fog->Mesh()->Submeshes()[usize()].vertex_arrays[usize()];
    EXPECT_EQ(array.VertexCount(), usize(3));
    // five attributes, 18 floats a vertex, the vertex's first float where the script put it
    EXPECT_EQ(array.Data()[18], 1.0f);
    EXPECT_EQ(array.Data()[36], 2.0f);
    EXPECT_EQ(array.Data()[18 + 13], 8.0f);
    EXPECT_EQ(array.Data()[18 + 17], 9.0f);

    std::filesystem::remove_all(dir);
}

TEST(SceneParserScript, ScriptModelDataIsReplacedAndDestroyedAndLayersAreFoundById) {
    const auto dir = std::filesystem::temp_directory_path() / "owe-script-model-data-replace";
    std::filesystem::remove_all(dir);
    std::filesystem::create_directories(dir / "materials");
    std::ofstream(dir / "materials/mesh.json") << R"({"passes": [{"shader": "genericimage2",
        "blending": "translucent", "textures": ["gradient/gradient_rainbow"]}]})";

    auto document = owe::wpscene::ParseSceneDocumentJson(
        R"JSON({
            "camera": {},
            "general": {},
            "objects": [
                {
                    "id": 90,
                    "name": "Controller",
                    "visible": {
                        "value": true,
                        "script": "const material = engine.registerAsset('materials/mesh.json'); let data; let frame = 0; export function init(value) { const v = new Float32Array(32); for (let i = 0; i < 4; ++i) { v[i * 8] = i; v[i * 8 + 7] = i; } data = thisScene.createModelData({boundingBoxMins: new Vec3(-1, -1, -1), boundingBoxMaxs: new Vec3(5, 5, 5), shapes: [{vertexBuffer: v, indexBuffer: new Uint16Array([0, 1, 2, 0, 2, 3]), vertexFormat: [IModelData.POSITION, IModelData.NORMAL, IModelData.UV], material: material, isVertexBufferDynamic: true}]}); const layer = thisScene.createLayer({name: 'built', model: data}); layer.origin = new Vec3(10, 20, 0); return value; } export function update(value) { const v = new Float32Array(32); v[0] = 77; data.replaceData({shapes: [{vertexBuffer: v}]}); thisScene.getLayerByID('91').origin = new Vec3(7, 8, 0); thisScene.destroyModelData(data); const w = new Float32Array(32); w[0] = 99; data.applyData({shapes: [{vertexBuffer: w}]}); return value; }"
                    }
                },
                { "id": 91, "name": "Target", "image": "models/util/solidlayer.json", "origin": "0 0 0", "size": "10 10", "visible": true }
            ]
        })JSON"_str,
        owe::wpscene::kSceneVersionUnknown);
    ASSERT_TRUE(document.is_some());

    auto assets = owe::fs::make_physical_fs(
        owe::fs::Path(rstd::cppstd::as_str(WAYWALLEN_ASSETS_DIR).unwrap()));
    auto own =
        owe::fs::make_physical_fs(owe::fs::Path(rstd::cppstd::as_str(dir.string()).unwrap()));
    ASSERT_TRUE(assets.is_ok());
    ASSERT_TRUE(own.is_ok());
    owe::fs::VFS vfs;
    ASSERT_TRUE(vfs.mount("/assets"_str, rstd::move(assets).unwrap_unchecked()).is_ok());
    ASSERT_TRUE(vfs.mount("/assets"_str, rstd::move(own).unwrap_unchecked()).is_ok());

    wavsen::audio::SoundManager sound_manager;
    owe::SceneParser            parser;
    auto                        parsed = parser.Parse(
        "script-model-data-replace"_str,
        ref<owe::wpscene::SceneDocument>::from_raw_parts(rstd::addressof(*document)),
        mut_ref<owe::fs::VFS>::from_raw_parts(rstd::addressof(vfs)),
        mut_ref<wavsen::audio::SoundManager>::from_raw_parts(rstd::addressof(sound_manager)));
    ASSERT_TRUE(parsed.is_ok());
    auto scene = rstd::move(parsed).unwrap();

    auto built = scene.scene->RootMut()->FindByName("built"_str);
    ASSERT_NE(built, nullptr);
    EXPECT_TRUE(built->Visible());
    EXPECT_FLOAT_EQ(built->Translate().x(), 10.0f);
    ASSERT_TRUE(built->Mesh());
    EXPECT_TRUE(built->Mesh()->Dynamic());
    ASSERT_EQ(built->Mesh()->Submeshes().len(), usize(1));
    const auto& submesh = built->Mesh()->Submeshes()[usize()];
    ASSERT_EQ(submesh.vertex_arrays.len(), usize(1));
    ASSERT_EQ(submesh.index_arrays.len(), usize(1));
    EXPECT_EQ(submesh.vertex_arrays[usize()].VertexCount(), usize(4));
    EXPECT_EQ(submesh.index_arrays[usize()].DataCount(), usize(6));
    owe::script::TickSceneScripts(*scene.scene, owe::script::FrameInputs {});
    // replaceData took the new vertices, and destroyModelData made the applyData after it do nothing
    EXPECT_FLOAT_EQ(built->Mesh()->Submeshes()[usize()].vertex_arrays[usize()].Data()[0], 77.0f);
    auto target = scene.scene->RootMut()->FindByName("Target"_str);
    ASSERT_NE(target, nullptr);
    EXPECT_FLOAT_EQ(target->Translate().x(), 7.0f);
    EXPECT_FLOAT_EQ(target->Translate().y(), 8.0f);

    std::filesystem::remove_all(dir);
}

// A script's applyUserProperties is first called with every user property at once (Wallpaper Engine
// passes all of them when the script starts, only the changed ones afterwards). owe called it for
// the scene's properties one at a time, before the script existed or never, so a script that reads
// two properties (the Outer Wilds sun's supernova loop and its duration) saw the second one missing
// and switched itself off.
TEST(SceneParserScript, ApplyUserPropertiesFirstGetsEveryPropertyAtOnce) {
    auto document = owe::wpscene::ParseSceneDocumentJson(
        R"JSON({
            "camera": {},
            "general": {},
            "objects": [{
                "id": 1,
                "name": "Reader",
                "scale": {
                    "script": "let both = false; export function applyUserProperties(p) { if (p.loop_on !== undefined && p.loop_length !== undefined) both = true; } export function update(value) { value.x = both ? 3 : 1; return value; }",
                    "value": "1 1 1"
                }
            }]
        })JSON"_str,
        owe::wpscene::kSceneVersionUnknown);
    ASSERT_TRUE(document.is_some());

    auto user_properties = rstd::json::Map::make();
    user_properties.insert(String::make("loop_on"_str),
                           owe::ParseJson(R"({"type":"bool","value":true})"_str).unwrap());
    user_properties.insert(String::make("loop_length"_str),
                           owe::ParseJson(R"({"type":"slider","value":1320})"_str).unwrap());

    owe::fs::VFS                vfs;
    wavsen::audio::SoundManager sound_manager;
    owe::SceneParser            parser;
    auto                        parsed = parser.Parse(
        "apply-user-properties-first"_str,
        ref<owe::wpscene::SceneDocument>::from_raw_parts(rstd::addressof(*document)),
        mut_ref<owe::fs::VFS>::from_raw_parts(rstd::addressof(vfs)),
        mut_ref<wavsen::audio::SoundManager>::from_raw_parts(rstd::addressof(sound_manager)),
        owe::SceneParseOptions {
            .user_properties =
                Some(ref<rstd::json::Map>::from_raw_parts(rstd::addressof(user_properties))),
        });
    ASSERT_TRUE(parsed.is_ok());

    auto scene  = rstd::move(parsed).unwrap();
    auto reader = scene.scene->RootMut()->FindByName("Reader"_str);
    ASSERT_NE(reader, nullptr);
    // the app applies all the properties after loading
    owe::SceneUserPropertyApplier::ApplyAll(*scene.scene, user_properties);
    owe::script::TickSceneScripts(*scene.scene, owe::script::FrameInputs {});
    EXPECT_FLOAT_EQ(reader->Scale().x(), 3.0f);
}

// A script that creates a layer from a model layer's initial configuration (More Physics spawns its
// spheres this way) gets another model layer of the same model; owe made a plain 2 x 2 solid layer
// of it (hundreds of white squares).
TEST(SceneParserScript, ACreatedLayerFromAModelConfigurationIsAModelLayer) {
    auto document = owe::wpscene::ParseSceneDocumentJson(
        R"JSON({
            "camera": {},
            "general": {},
            "objects": [
                {
                    "id": 90,
                    "name": "Controller",
                    "visible": {
                        "value": true,
                        "script": "export function init(value) { const config = thisScene.getInitialLayerConfig(thisScene.getLayer('Source')); config.name = 'Copy'; const copy = thisScene.createLayer(config); copy.origin = new Vec3(5, 6, 7); return value; } export function update(value) { return value; }"
                    }
                },
                {
                    "id": 7,
                    "name": "Source",
                    "model": "models/cube.mdl",
                    "origin": "1 2 3"
                }
            ]
        })JSON"_str,
        owe::wpscene::kSceneVersionUnknown);
    ASSERT_TRUE(document.is_some());

    auto assets = owe::fs::make_physical_fs(
        owe::fs::Path(rstd::cppstd::as_str(WAYWALLEN_ASSETS_DIR).unwrap()));
    // the tests run from the repository root or from tests/
    std::string fixture = WAYWALLEN_FIXTURE_DIR "/script-model";
    if (! std::filesystem::exists(fixture)) fixture = "fixtures/script-model";
    auto own = owe::fs::make_physical_fs(owe::fs::Path(rstd::cppstd::as_str(fixture).unwrap()));
    ASSERT_TRUE(assets.is_ok());
    ASSERT_TRUE(own.is_ok());
    owe::fs::VFS vfs;
    ASSERT_TRUE(vfs.mount("/assets"_str, rstd::move(assets).unwrap_unchecked()).is_ok());
    ASSERT_TRUE(vfs.mount("/assets"_str, rstd::move(own).unwrap_unchecked()).is_ok());

    wavsen::audio::SoundManager sound_manager;
    owe::SceneParser            parser;
    auto                        parsed = parser.Parse(
        "copy-model-layer"_str,
        ref<owe::wpscene::SceneDocument>::from_raw_parts(rstd::addressof(*document)),
        mut_ref<owe::fs::VFS>::from_raw_parts(rstd::addressof(vfs)),
        mut_ref<wavsen::audio::SoundManager>::from_raw_parts(rstd::addressof(sound_manager)));
    ASSERT_TRUE(parsed.is_ok());
    auto scene = rstd::move(parsed).unwrap();

    usize models {};
    usize solids {};
    bool  moved = false;
    for (const auto& child : scene.scene->RootMut()->GetChildren()) {
        if ((child->Name() == "Source"_str || child->Name() == "Copy"_str) &&
            child->Mesh() != nullptr) {
            ++models;
            if (child->Translate().x() == 5.0f) moved = true;
        }
        if (child->Name() == "__createLayer"_str) ++solids;
    }
    EXPECT_EQ(models, usize(2));
    EXPECT_EQ(solids, usize());
    EXPECT_TRUE(moved);
}

// A script can read the scene's field of view (thisScene.fov) and set a camera layer's
// (thisLayer.fov): More Physics' camera layer says 60 and its script copies the scene's 80 into it
// in init, so the view is drawn with 80.
TEST(SceneParserScript, ACameraLayerTakesTheScenesFieldOfViewFromItsScript) {
    auto document = owe::wpscene::ParseSceneDocumentJson(
        R"JSON({
            "camera": {"center": "0 0 0", "eye": "0 0 12", "up": "0 1 0"},
            "general": {"orthogonalprojection": null, "fov": 80},
            "objects": [{
                "id": 5,
                "name": "cam",
                "camera": "default",
                "origin": "0 0 6",
                "angles": {
                    "script": "export function init() { thisLayer.fov = thisScene.fov; } export function update(value) { return value; }",
                    "value": "0 0 0"
                },
                "fov": 60,
                "zoom": 1
            }]
        })JSON"_str,
        owe::wpscene::kSceneVersionUnknown);
    ASSERT_TRUE(document.is_some());

    owe::fs::VFS                vfs;
    wavsen::audio::SoundManager sound_manager;
    owe::SceneParser            parser;
    auto                        parsed = parser.Parse(
        "camera-layer-fov-script"_str,
        ref<owe::wpscene::SceneDocument>::from_raw_parts(rstd::addressof(*document)),
        mut_ref<owe::fs::VFS>::from_raw_parts(rstd::addressof(vfs)),
        mut_ref<wavsen::audio::SoundManager>::from_raw_parts(rstd::addressof(sound_manager)));
    ASSERT_TRUE(parsed.is_ok());
    auto scene = rstd::move(parsed).unwrap();

    owe::script::TickSceneScripts(*scene.scene, owe::script::FrameInputs {});
    scene.scene->Runtime().Advance(rstd::f64(1.0));
    scene.scene->TickCameraPaths();
    auto camera = scene.scene->ActiveCamera();
    ASSERT_TRUE(camera.is_some());
    EXPECT_DOUBLE_EQ((**camera).Fov(), 80.0);
}

// The old four-light arrays (generic2, lit genericimage2 layers, custom shaders) get only the old
// kind of light; lpoint and the other newer kinds reach Lighting V1 alone (model-light-legacy:
// Wallpaper Engine lights a generic2 wall with its "point" light and not its "lpoint" one).
TEST(LightUniformSource, NewerLightKindsStayOutOfTheOldArrays) {
    auto                  newer = Arc<owe::SceneNode>::make();
    auto                  older = Arc<owe::SceneNode>::make();
    owe::SceneLight::Desc newer_desc;
    newer_desc.color                 = { 1.0f, 0.0f, 0.0f };
    newer_desc.radius                = 8.0f;
    owe::SceneLight::Desc older_desc = newer_desc;
    older_desc.color                 = { 0.0f, 0.0f, 1.0f };
    older_desc.old_kind              = true;
    owe::Scene scene;
    auto       newer_light = Box<owe::SceneLight>::make(newer_desc);
    auto       older_light = Box<owe::SceneLight>::make(older_desc);
    newer_light->setNode(newer.as_ptr());
    older_light->setNode(older.as_ptr());
    (void)scene.RegisterLight(rstd::move(newer_light));
    (void)scene.RegisterLight(rstd::move(older_light));
    owe::LightUniformSource source(ref<owe::Scene>::from_raw_parts(&scene));
    owe::SceneFrame         frame;

    auto old_arrays = scene_test::Capture(frame, source, owe::LightUniformOutput::ColorRadius);
    EXPECT_FLOAT_EQ(old_arrays[usize(0)], 0.0f);
    EXPECT_FLOAT_EQ(old_arrays[usize(6)], 1.0f);
    auto lighting_v1 =
        scene_test::Capture(frame, source, owe::LightUniformOutput::LightingV1ColorRadius);
    EXPECT_FLOAT_EQ(lighting_v1[usize(0)], 1.0f);
    // the newer interface leaves the old kind out (model-light-old-kind)
    EXPECT_FLOAT_EQ(lighting_v1[usize(6)], 0.0f);
}

// A spot light projecting its cookie tells Lighting V1 so in its cone's w.
TEST(LightUniformSource, MarksCookieSpotLights) {
    auto                  node = Arc<owe::SceneNode>::make();
    owe::SceneLight::Desc desc;
    desc.type   = owe::SceneLightType::Spot;
    desc.cookie = true;
    owe::Scene scene;
    auto       light = Box<owe::SceneLight>::make(desc);
    light->setNode(node.as_ptr());
    (void)scene.RegisterLight(rstd::move(light));
    owe::LightUniformSource source(ref<owe::Scene>::from_raw_parts(&scene));
    owe::SceneFrame         frame;
    auto cones = scene_test::Capture(frame, source, owe::LightUniformOutput::ConeExponent);
    EXPECT_FLOAT_EQ(cones[usize(3)], 1.0f);
}

// Wallpaper Engine's getLayer returns nothing for a name no layer has, so scripts can test for a
// layer; a layer that exists but was left out of the tree (hidden) still gets a handle.
TEST(SceneParserScriptLookup, GetLayerOfAMissingNameReturnsNull) {
    auto document = owe::wpscene::ParseSceneDocumentJson(
        R"JSON({
            "camera": {},
            "general": {},
            "objects": [
                {
                    "id": 1,
                    "name": "Probe",
                    "origin": {
                        "value": "0 0 0",
                        "script": "export function update(value) { return new Vec3(thisScene.getLayer('nonexistent') === null ? 1 : 0, thisScene.getLayer('hidden') ? 1 : 0, 0); }"
                    }
                },
                { "id": 2, "name": "hidden", "light": "point", "visible": false }
            ]
        })JSON"_str,
        owe::wpscene::kSceneVersionUnknown);
    ASSERT_TRUE(document.is_some());

    owe::fs::VFS                vfs;
    wavsen::audio::SoundManager sound_manager;
    owe::SceneParser            parser;
    auto                        parsed = parser.Parse(
        "script-lookup"_str,
        ref<owe::wpscene::SceneDocument>::from_raw_parts(rstd::addressof(*document)),
        mut_ref<owe::fs::VFS>::from_raw_parts(rstd::addressof(vfs)),
        mut_ref<wavsen::audio::SoundManager>::from_raw_parts(rstd::addressof(sound_manager)));
    ASSERT_TRUE(parsed.is_ok());
    auto scene = rstd::move(parsed).unwrap();
    owe::script::TickSceneScripts(*scene.scene, owe::script::FrameInputs {});

    auto probe = scene.scene->RootMut()->FindByName("Probe"_str);
    ASSERT_NE(probe, nullptr);
    EXPECT_FLOAT_EQ(probe->Translate().x(), 1.0f);
    EXPECT_FLOAT_EQ(probe->Translate().y(), 1.0f);
}

// Vertically centred text sits half its font's descent below the origin in Wallpaper Engine (text-metrics;
// DejaVu Sans hhea descent 483 / 2048 em, so about 0.118 em at 4 units a point); top and bottom aligned text
// keeps its edge on the origin.
TEST(SceneParserText, CentredTextSitsBelowItsOrigin) {
    auto document = owe::wpscene::ParseSceneDocumentJson(
        R"JSON({
            "camera": {},
            "general": {"orthogonalprojection": {"width": 1920, "height": 1080}},
            "objects": [
                {"id": 1, "name": "Centred", "text": "H", "font": "systemfont_DejaVu Sans",
                 "pointsize": 100, "horizontalalign": "center", "verticalalign": "center",
                 "origin": "500 500 0"},
                {"id": 2, "name": "Top", "text": "H", "font": "systemfont_DejaVu Sans",
                 "pointsize": 100, "horizontalalign": "center", "verticalalign": "top",
                 "origin": "1000 500 0"}
            ]
        })JSON"_str,
        owe::wpscene::kSceneVersionUnknown);
    ASSERT_TRUE(document.is_some());
    auto assets = owe::fs::make_physical_fs(
        owe::fs::Path(rstd::cppstd::as_str(WAYWALLEN_ASSETS_DIR).unwrap()));
    ASSERT_TRUE(assets.is_ok());
    owe::fs::VFS vfs;
    ASSERT_TRUE(vfs.mount("/assets"_str, rstd::move(assets).unwrap()).is_ok());
    wavsen::audio::SoundManager sound_manager;
    owe::SceneParser            parser;
    auto                        parsed = parser.Parse(
        "text-centred"_str,
        ref<owe::wpscene::SceneDocument>::from_raw_parts(rstd::addressof(*document)),
        mut_ref<owe::fs::VFS>::from_raw_parts(rstd::addressof(vfs)),
        mut_ref<wavsen::audio::SoundManager>::from_raw_parts(rstd::addressof(sound_manager)));
    ASSERT_TRUE(parsed.is_ok());
    auto  scene   = rstd::move(parsed).unwrap();
    auto* centred = scene.scene->RootMut()->FindByName("Centred"_str);
    auto* top     = scene.scene->RootMut()->FindByName("Top"_str);
    ASSERT_NE(centred, nullptr);
    ASSERT_NE(top, nullptr);
    EXPECT_NEAR(centred->GeometryTransform()(0, 3), 0.0, 1e-5);
    EXPECT_NEAR(centred->GeometryTransform()(1, 3), -49.5, 1e-3);
    EXPECT_NEAR(top->GeometryTransform()(1, 3), -top->Size().y() * 0.5, 1e-3);
}

TEST(SceneCameraPath, ACameraLayerAScriptHidesGivesTheScenesViewBack) {
    // camera-layer-restore: a script's init hides a visible camera layer, and Wallpaper Engine
    // shows the scene's view
    auto document = owe::wpscene::ParseSceneDocumentJson(
        R"JSON({
            "camera": { "center": "0 0 0", "eye": "0 1 5", "up": "0 1 0" },
            "general": { "orthogonalprojection": null, "fov": 50 },
            "objects": [
                { "id": 2, "name": "Cam Close", "camera": "default", "origin": "0 0 2",
                  "angles": "0 0 0", "fov": 75 }
            ]
        })JSON"_str,
        owe::wpscene::kSceneVersionUnknown);
    ASSERT_TRUE(document.is_some());
    owe::fs::VFS                vfs;
    wavsen::audio::SoundManager sound_manager;
    owe::SceneParser            parser;
    auto                        parsed = parser.Parse(
        "camera-hidden-by-script"_str,
        ref<owe::wpscene::SceneDocument>::from_raw_parts(rstd::addressof(*document)),
        mut_ref<owe::fs::VFS>::from_raw_parts(rstd::addressof(vfs)),
        mut_ref<wavsen::audio::SoundManager>::from_raw_parts(rstd::addressof(sound_manager)));
    ASSERT_TRUE(parsed.is_ok());
    auto scene  = rstd::move(parsed).unwrap();
    auto camera = scene.scene->ActiveCamera();
    ASSERT_TRUE(camera.is_some());
    scene.scene->TickCameraPaths();
    EXPECT_DOUBLE_EQ((**camera).Fov(), 75.0);
    auto* layer = scene.scene->RootMut()->FindByName("Cam Close"_str);
    ASSERT_NE(layer, nullptr);
    scene.scene->SetNodeVisible(*layer, false);
    scene.scene->TickCameraPaths();
    EXPECT_DOUBLE_EQ((**camera).Fov(), 50.0);
    EXPECT_FLOAT_EQ(static_cast<float>((**camera).GetPosition().y()), 1.0f);
    EXPECT_FLOAT_EQ(static_cast<float>((**camera).GetPosition().z()), 5.0f);
}
