module;
#include <stdlib.h>

#include <rstd/enum.hpp>

module wescene.pkg.parse;
import :scene_context;
import eigen;
import wescene.pkg.spec_names;
import wescene.load_bench;
import wescene.core;
import wescene.types;
import rstd;
import rstd.log;
import wescene.utils;
import wescene.scene;
import wescene.text;
import wescene.script;

using namespace rstd::prelude;
using namespace rstd::literals;
using rstd::collections::HashMap;
using rstd::collections::HashSet;
using rstd::slice_::sort_by_key;
using rstd::slice_::sort_unstable_by;
using rstd::sync::Arc;
using namespace owe;
using namespace Eigen;

namespace
{

void ParseCamera(SceneParseContext& context, const wpscene::SceneMetadata& sc) {
    auto& scene   = *context.scene;
    auto& general = sc.general;
    // effect camera
    auto effect_camera = Arc<SceneCamera>::make(SceneCamera::MakeOrthographic(2, 2, -1.0, 1.0));
    context.effect_camera_node = Some(Arc<SceneNode>::make()); // at 0,0,0
    effect_camera->AttachOwnedNode((*context.effect_camera_node).clone());
    scene.RegisterCamera("effect"_Str, rstd::move(effect_camera));
    scene.RootMut()->AppendChild((*context.effect_camera_node).clone());

    // global camera
    auto     projection_extent = scene.OrthographicProjectionExtent();
    auto     global_camera     = Arc<SceneCamera>::make(SceneCamera::MakeOrthographic(
        projection_extent[usize()], projection_extent[usize(1)], -5000.0, 5000.0));
    Vector3f cori { rstd::as_cast<float>(context.layer_resources->ortho_w) / 2.0f,
                    rstd::as_cast<float>(context.layer_resources->ortho_h) / 2.0f,
                    0 },
        cscale { 1.0f, 1.0f, 1.0f }, cangle(Vector3f::Zero());

    context.global_camera_node = Some(Arc<SceneNode>::make(cori, cscale, cangle));
    global_camera->AttachOwnedNode((*context.global_camera_node).clone());
    scene.RegisterCamera("global"_Str, rstd::move(global_camera));
    (void)scene.SetActiveCamera("global"_str);
    scene.RootMut()->AppendChild((*context.global_camera_node).clone());

    scene.SetSceneFov(static_cast<double>(general.fov));
    const bool   override_perspective_fov = general.perspectiveoverridefov > 0.0f;
    const double perspective_fov =
        override_perspective_fov
            ? static_cast<double>(general.perspectiveoverridefov)
            : algorism::CalculatePersperctiveFov(1000.0, projection_extent[usize(1)]);
    const double perspective_distance =
        override_perspective_fov
            ? algorism::CalculatePersperctiveDistance(perspective_fov, projection_extent[usize(1)])
            : 1000.0;
    // WE's perspective camera inside an orthographic scene uses reverse-Z over 5..15000.
    const double perspective_near   = general.isOrtho ? 15000.0 : general.nearz;
    const double perspective_far    = general.isOrtho ? 5.0 : general.farz;
    auto         perspective_camera = Arc<SceneCamera>::make(
        SceneCamera::MakePerspective(rstd::as_cast<double>(context.layer_resources->ortho_w) /
                                         rstd::as_cast<double>(context.layer_resources->ortho_h),
                                     perspective_near,
                                     perspective_far,
                                     perspective_fov));
    perspective_camera->SetFovPolicy(general.isOrtho && ! override_perspective_fov
                                         ? SceneCameraFovPolicy::OrthographicProjection
                                         : SceneCameraFovPolicy::Authored);

    Vector3f cperori                       = cori;
    cperori[2]                             = static_cast<float>(perspective_distance);
    context.global_perspective_camera_node = Some(Arc<SceneNode>::make(cperori, cscale, cangle));
    perspective_camera->AttachOwnedNode((*context.global_perspective_camera_node).clone());
    if (override_perspective_fov && general.isOrtho) {
        const Vector3d eye { cperori.x(), cperori.y(), cperori.z() };
        const Vector3d center { cori.x(), cori.y(), 0.0 };
        perspective_camera->SetLookAt(eye, center, Vector3d::UnitY());
        perspective_camera->SetFitsProjectionHeight(
            static_cast<double>(projection_extent[usize(1)]));
    }
    scene.RegisterCamera("global_perspective"_Str, perspective_camera.clone());
    scene.RootMut()->AppendChild((*context.global_perspective_camera_node).clone());

    // Perspective scene (orthogonalprojection==null). The content is authored
    // in WE world units around the origin and viewed by an explicit eye/center
    // camera, not the 2D pixel-space placement above. Drive global_perspective
    // from scene.camera + general.fov and make it the active camera so every
    // layer (and its composite) renders under the same world-space view.
    if (! general.isOrtho) {
        Vector3d eye { sc.camera.eye[usize(0)], sc.camera.eye[usize(1)], sc.camera.eye[usize(2)] };
        Vector3d center { sc.camera.center[usize(0)],
                          sc.camera.center[usize(1)],
                          sc.camera.center[usize(2)] };
        Vector3d up { sc.camera.up[usize(0)], sc.camera.up[usize(1)], sc.camera.up[usize(2)] };
        perspective_camera->SetLookAt(eye, center, up);
        perspective_camera->SetFov(
            general.perspectiveoverridefov > 0.0f ? general.perspectiveoverridefov : general.fov);
        perspective_camera->SetAspect(rstd::as_cast<double>(context.layer_resources->ortho_w) /
                                      rstd::as_cast<double>(context.layer_resources->ortho_h));
        (void)scene.SetActiveCamera("global_perspective"_str);
        // scripts see this camera, wherever a camera path moves the view
        scene.SetScriptCameraTransforms(perspective_camera->AuthoredTransforms());
        LoadRootCameraPaths(context, sc);
    }
}

void ParseCameraObj(SceneParseContext& context, wpscene::CameraObject& cam) {
    PrepareAnimationBindings(context, cam);
    auto& scene           = *context.scene;
    bool  use_perspective = false;
    auto  perspective     = scene.Camera("global_perspective"_str);
    auto  active          = scene.ActiveCamera();
    if (perspective.is_some() && active.is_some() &&
        (*perspective).as_raw_ptr() == (*active).as_raw_ptr())
        use_perspective = true;

    ref<str> camera_name = use_perspective ? "global_perspective"_str : "global"_str;
    auto     camera      = scene.CameraHandle(camera_name);
    if (camera.is_none()) return;

    auto       camera_owner = rstd::move(*camera);
    SceneNode* default_node =
        use_perspective
            ? (context.global_perspective_camera_node.is_some()
                   ? (*context.global_perspective_camera_node).as_ptr()
                   : nullptr)
            : (context.global_camera_node.is_some() ? (*context.global_camera_node).as_ptr()
                                                    : nullptr);
    if (default_node == nullptr) {
        auto attached = camera_owner->GetAttachedNode();
        if (attached.is_some()) default_node = attached.unwrap();
    }
    if (default_node == nullptr) return;

    double   default_width     = camera_owner->Width();
    double   default_height    = camera_owner->Height();
    double   default_fov       = camera_owner->Fov();
    Vector3f default_translate = default_node->Translate();
    Vector3f default_rotation  = default_node->Rotation();
    Vector3f origin { cam.origin[usize(0)], cam.origin[usize(1)], cam.origin[usize(2)] };
    Vector3f angles { cam.angles[usize(0)], cam.angles[usize(1)], cam.angles[usize(2)] };
    Vector3f path_translate_bias = use_perspective ? Vector3f::Zero() : default_translate;
    Vector3f path_rotation_bias  = use_perspective ? Vector3f::Zero() : default_rotation;

    auto node  = Arc<SceneNode>::make(path_translate_bias + origin,
                                      Vector3f::Ones(),
                                      path_rotation_bias + angles,
                                      cam.name.as_str());
    node->ID() = i32(cam.id);
    if (! cam.visible) node->SetVisible(false);
    if (! cam.visible_user.empty())
        node->SetVisibleUserBinding(ToSceneUserVisibilityBinding(cam.visible_user));

    if (use_perspective) {
        camera_owner->SetAspect(rstd::as_cast<double>(context.layer_resources->ortho_w) /
                                rstd::as_cast<double>(context.layer_resources->ortho_h));
        (void)scene.SetActiveCamera(camera_name);
    }

    auto path               = Arc<SceneCameraPath>::make();
    path->camera_name       = String::make(camera_name);
    path->camera            = Some(camera_owner.clone());
    path->node              = node.as_ptr();
    path->default_translate = default_translate;
    path->default_rotation  = default_rotation;
    path->default_lookat    = camera_owner->IsLookAt();
    if (path->default_lookat) {
        const auto transforms = camera_owner->Transforms();
        path->default_eye     = transforms.eye.cast<float>();
        path->default_center  = transforms.center.cast<float>();
        path->default_up      = transforms.up.cast<float>();
    }
    path->path_translate_bias = path_translate_bias;
    path->path_rotation_bias  = path_rotation_bias;
    path->default_width       = default_width;
    path->default_height      = default_height;
    path->default_fov         = default_fov;
    path->origin_base         = origin;
    path->rotation_base       = angles;
    path->zoom_base           = cam.zoom;
    path->fov_base            = cam.fov;
    path->perspective         = use_perspective;
    path->enabled             = cam.visible;
    if (! cam.visible_user.empty())
        path->visible_user_binding = ToSceneUserVisibilityBinding(cam.visible_user);
    AssignCameraFieldAnimations(context, *node, *path, cam.field_bindings);
    LoadCameraObjectPath(context, cam, *path);
    scene.RegisterCameraPath(path.clone());
    if (! cam.visible_user_key.is_empty()) {
        scene.RegisterCameraPathUserBinding(cam.visible_user_key.clone(), path.clone());
    }

    WireCameraFieldScripts(context,
                           node,
                           camera_owner,
                           path,
                           cam.field_bindings,
                           path_translate_bias,
                           path_rotation_bias);
    RegisterNodeRef(context, cam.id, SceneLayerNodeDraft { cam.parent, Some(node.clone()) });
}

void InitContext(SceneParseContext& context, fs::VFS& vfs, const wpscene::SceneMetadata& sc,
                 array<i32, 2> ortho_extent, Option<ImageReadyCallback> image_ready,
                 TextureMemoryOptions texture_memory) {
    context.vfs = &vfs;
    auto& scene = *context.scene;
    scene.SetImageParser(Arc<dyn<IImageParser>>::make(
        TexImageParser(&vfs, rstd::move(image_ready), rstd::move(texture_memory))));
    context.layer_resources->particle_runtime = Some(Arc<ParticleRuntime>::make());
    GenCardMesh(*scene.DefaultEffectMeshMut(), { 2.0f, 2.0f });

    scene.SetClearColor(sc.general.clearcolor);
    if (auto key = sc.general.user_bindings.get("clearcolor"_str); key.is_some()) {
        scene.SetClearColorUserKey((**key).clone());
    }
    scene.SetOrtho({ i32(ortho_extent[usize()]), i32(ortho_extent[usize(1)]) });
    scene.SetViewportScale(f32(sc.general.zoom));
    context.layer_resources->ortho_w            = ortho_extent[usize()];
    context.layer_resources->ortho_h            = ortho_extent[usize(1)];
    context.layer_resources->orthographic_scene = sc.general.isOrtho;
    context.layer_resources->uniform_state->SetOrthographicImplicitParallax(sc.general.isOrtho);
    context.layer_resources->uniform_state->SetAmbientColor(sc.general.ambientcolor);
    context.layer_resources->uniform_state->SetSkylightColor(sc.general.skylightcolor);

    {
        auto& gb = context.layer_resources->global_base_uniforms;
        (void)gb.insert(rstd::into(G_VIEWUP), ShaderValue(array<float, 3> { 0.0f, 1.0f, 0.0f }));
        (void)gb.insert(rstd::into(G_VIEWRIGHT), ShaderValue(array<float, 3> { 1.0f, 0.0f, 0.0f }));
        (void)gb.insert(rstd::into(G_VIEWFORWARD),
                        ShaderValue(array<float, 3> { 0.0f, 0.0f, -1.0f }));
        (void)gb.insert(rstd::into(G_EYEPOSITION),
                        ShaderValue(array<float, 3> { 0.0f, 0.0f, 0.0f }));
        (void)gb.insert(rstd::into(G_TEXELSIZE),
                        ShaderValue(array<float, 2> { 1.0f / 1920.0f, 1.0f / 1080.0f }));
        (void)gb.insert(
            rstd::into(G_TEXELSIZEHALF),
            ShaderValue(array<float, 2> { 1.0f / 1920.0f / 2.0f, 1.0f / 1080.0f / 2.0f }));
        (void)gb.insert(rstd::into(G_LIGHTAMBIENTCOLOR), ShaderValue(sc.general.ambientcolor));
        (void)gb.insert(rstd::into(G_LIGHTSKYLIGHTCOLOR), ShaderValue(sc.general.skylightcolor));

        if (sc.general.fogdistance) {
            context.layer_resources->shader_environment.fog_distance = true;
            (void)gb.insert(rstd::into(G_FOGDISTANCECOLOR),
                            ShaderValue(sc.general.fogdistancecolor));
            (void)gb.insert(
                rstd::into(G_FOGDISTANCEPARAMS),
                ShaderValue(array<float, 4> {
                    sc.general.fogdistancestart,
                    sc.general.fogdistanceend - sc.general.fogdistancestart,
                    sc.general.fogdistancestartdensity,
                    sc.general.fogdistanceenddensity - sc.general.fogdistancestartdensity,
                }));
        }
        if (sc.general.fogheight) {
            context.layer_resources->shader_environment.fog_height = true;
            (void)gb.insert(rstd::into(G_FOGHEIGHTCOLOR), ShaderValue(sc.general.fogheightcolor));
            (void)gb.insert(rstd::into(G_FOGHEIGHTPARAMS),
                            ShaderValue(array<float, 4> {
                                sc.general.fogheightstart,
                                sc.general.fogheightend - sc.general.fogheightstart,
                                sc.general.fogheightstartdensity,
                                sc.general.fogheightenddensity - sc.general.fogheightstartdensity,
                            }));
        }
    }

    {
        UniformCameraParallax cam_para;
        cam_para.enable          = sc.general.cameraparallax;
        cam_para.amount          = sc.general.cameraparallaxamount;
        cam_para.delay           = sc.general.cameraparallaxdelay;
        cam_para.mouse_influence = sc.general.cameraparallaxmouseinfluence;
        context.layer_resources->uniform_state->CameraParallax() = cam_para;
        sc.general.user_bindings.iter().for_each([&](auto entry) {
            auto [field, key] = entry;
            if (field->as_str() == "cameraparallax"_str ||
                field->as_str() == "cameraparallaxamount"_str ||
                field->as_str() == "cameraparallaxdelay"_str ||
                field->as_str() == "cameraparallaxmouseinfluence"_str) {
                auto state = mut_ref<UniformSceneState>::from_raw_parts(
                    context.layer_resources->uniform_state.as_ptr());
                scene.RegisterUserPropertyBinding(
                    key->clone(),
                    Box<dyn<FnMut<void(ref<Json>)>>>::make(
                        [state, field = field->clone()](ref<Json> property) mutable {
                            state->ApplyUserProperty(field.as_str(), *property);
                        }));
            }
        });
    }
    {
        UniformCameraShake cam_shake;
        cam_shake.enable                                      = sc.general.camerashake;
        cam_shake.amplitude                                   = sc.general.camerashakeamplitude;
        cam_shake.speed                                       = sc.general.camerashakespeed;
        cam_shake.roughness                                   = sc.general.camerashakeroughness;
        context.layer_resources->uniform_state->CameraShake() = cam_shake;
        sc.general.user_bindings.iter().for_each([&](auto entry) {
            auto [field, key] = entry;
            if (field->as_str() == "camerashake"_str ||
                field->as_str() == "camerashakeamplitude"_str ||
                field->as_str() == "camerashakespeed"_str ||
                field->as_str() == "camerashakeroughness"_str) {
                auto state = mut_ref<UniformSceneState>::from_raw_parts(
                    context.layer_resources->uniform_state.as_ptr());
                scene.RegisterUserPropertyBinding(
                    key->clone(),
                    Box<dyn<FnMut<void(ref<Json>)>>>::make(
                        [state, field = field->clone()](ref<Json> property) mutable {
                            state->ApplyUserProperty(field.as_str(), *property);
                        }));
            }
        });
        WireGeneralFieldScripts(context, sc.general.field_bindings);
    }
}

void ParseSoundObjImpl(SceneLayerBuildContext& context, wpscene::SoundObject& obj,
                       Arc<dyn<SceneSoundControl>> control) {
    auto node = Arc<SceneNode>::make(Vector3f(obj.origin.data()),
                                     Vector3f(obj.scale.data()),
                                     Vector3f(obj.angles.data()),
                                     obj.name.as_str());
    context.TrackCreatedNode(node);
    node->ID() = i32(obj.id);
    if (! obj.visible) node->SetVisible(false);
    if (! obj.visible_user.empty())
        node->SetVisibleUserBinding(ToSceneUserVisibilityBinding(obj.visible_user));

    if (! obj.volume_user_key.is_empty()) {
        context.scene->RegisterSoundVolumeBinding(
            obj.volume_user_key.as_str(), control.clone(), context.scene->RegisterNode(*node));
    }
    node->SetSoundControl(rstd::move(control));
    node->SetVolume(obj.volume);

    AssignNodeFieldAnimations(context, *node.as_ptr(), obj.field_bindings);
    WireFieldScripts(context, node, obj.field_bindings);
    RegisterNodeRef(context, obj.id, SceneLayerNodeDraft { obj.parent, Some(node.clone()) });
}

void ParseLightObj(SceneParseContext& context, wpscene::LightObject& light_obj) {
    PrepareAnimationBindings(context, light_obj);
    auto node = Arc<SceneNode>::make(Vector3f(light_obj.origin.data()),
                                     Vector3f(light_obj.scale.data()),
                                     Vector3f(light_obj.angles.data()),
                                     light_obj.name.as_str());

    SceneLight::Desc desc;
    if (light_obj.light == "spot"_str || light_obj.light == "lspot"_str) {
        desc.type = SceneLightType::Spot;
    } else if (light_obj.light == "directional"_str || light_obj.light == "ldirectional"_str) {
        desc.type = SceneLightType::Directional;
    } else if (light_obj.light == "tube"_str || light_obj.light == "ltube"_str) {
        desc.type = SceneLightType::Tube;
    } else {
        desc.type = SceneLightType::Point; // default + point/lpoint
    }
    desc.cookie      = context.layer_resources->light_cookie_ids.contains(i32(light_obj.id));
    desc.old_kind    = light_obj.light == "point"_str;
    desc.color       = Vector3f(light_obj.color.data());
    desc.radius      = light_obj.radius;
    desc.intensity   = light_obj.intensity;
    desc.exponent    = light_obj.exponent;
    desc.attenuation = light_obj.attenuation;
    desc.mindistance = light_obj.mindistance;
    // WE evaluates spot cones against cos(full angle), as stored by the official renderer.
    const float kDegToRad     = f32::consts::PI.to_primitive() / 180.0f;
    desc.inner_cone_cos       = f32(light_obj.innercone * kDegToRad).cos().to_primitive();
    desc.outer_cone_cos       = f32(light_obj.outercone * kDegToRad).cos().to_primitive();
    desc.light_source_size    = light_obj.lightsourcesize;
    desc.cascade_distances[0] = light_obj.cascadedistance0;
    desc.cascade_distances[1] = light_obj.cascadedistance1;
    desc.cascade_distances[2] = light_obj.cascadedistance2;
    desc.cast_shadow          = light_obj.castshadow;
    desc.cast_volumetrics     = light_obj.castvolumetrics;
    if (auto view = context.layer_resources->shadow_views.get(light_obj.id); view.is_some())
        desc.shadow_view = **view;

    auto light = context.scene->RegisterLight(Box<SceneLight>::make(desc));
    light->setNode(node.as_ptr());
    light->setRuntimeVisible(light_obj.visible);
    node->SetBaseColor(desc.color, 1.0f);
    if (! light_obj.visible_user.empty()) {
        light->setVisibleUserBinding(ToSceneUserVisibilityBinding(light_obj.visible_user));
    }

    node->SetAnimationsFollowRelative(true);
    AssignNodeFieldAnimations(context, *node.as_ptr(), light_obj.field_bindings);
    WireFieldScripts(context, node, light_obj.field_bindings);
    RegisterNodeRef(
        context, light_obj.id, SceneLayerNodeDraft { light_obj.parent, Some(node.clone()) });
}

// A sprite layer's mesh: one quad, billboard4.vert (SPRITE) places the corner (u - 0.5, 0.5 - v) in the world
// frame the layer's transform uniform gives, so the positions only have to exist (a unit quad, so the quad
// is bounded like the layer).
Mdl MakeSpriteMdl(ref<str> material) {
    Mdl         mdl;
    Mdl::Mesh   mesh;
    mesh.mat_json_files.push(String::make(material));
    for (const auto& corner : { array<float, 2> { 0.0f, 0.0f },
                                array<float, 2> { 1.0f, 0.0f },
                                array<float, 2> { 1.0f, 1.0f },
                                array<float, 2> { 0.0f, 1.0f } }) {
        mesh.positions.push(array<float, 3> { corner[usize(0)] - 0.5f, 0.5f - corner[usize(1)], 0.0f });
        mesh.texcoords.push(array<float, 2> { corner[usize(0)], corner[usize(1)] });
    }
    mesh.indices.push(array<rstd::uint32_t, 3> { 0u, 1u, 2u });
    mesh.indices.push(array<rstd::uint32_t, 3> { 0u, 2u, 3u });
    mdl.meshes.push(rstd::move(mesh));
    return mdl;
}

void ParseModelObjImpl(SceneLayerBuildContext& context, wpscene::ModelObject& model_obj,
                       const wpscene::SpriteObject* sprite = nullptr) {
    auto& vfs = *context.vfs;

    Mdl  mdl;
    auto read_span = SceneLoadSpan(context.load_bench, &SceneLoadProbeIds::model_read);
    if (sprite != nullptr) {
        mdl = MakeSpriteMdl(model_obj.model.as_str());
    } else if (! MdlParser::Parse(model_obj.model.as_str(), vfs, mdl)) {
        rstd_error("parse model failed: {}", model_obj.model);
        return;
    }
    (void)read_span.finish();

    auto node = Arc<SceneNode>::make(Vector3f(model_obj.origin.data()),
                                     Vector3f(model_obj.scale.data()),
                                     Vector3f(model_obj.angles.data()),
                                     model_obj.name.as_str());
    context.TrackCreatedNode(node);
    const auto node_id = context.scene->RegisterNode(*node);
    node->ID()         = model_obj.id;
    node->SetDrawsAsModel(true);
    node->SetPerspective(model_obj.perspective);
    node->SetReflected(model_obj.reflected);
    node->shadow.cast =
        context.layer_resources->shader_environment.shadow_mapping && model_obj.castshadow;
    if (sprite != nullptr)
        node->SetBaseColor(Vector3f(sprite->color.data()), sprite->alpha);
    if (! model_obj.visible) {
        node->SetVisible(false);
        if (model_obj.id >= i32())
            context.scene->MarkLayerVisibilityElidable(WallpaperLayerId { .value = model_obj.id });
    }
    MarkHiddenLinkSource(context, model_obj.id);
    if (! model_obj.visible_user.empty())
        node->SetVisibleUserBinding(ToSceneUserVisibilityBinding(model_obj.visible_user));

    auto mesh = Arc<SceneMesh>::make();

    UniformNodeConfigDraft svData;
    svData.SetParallaxContract(model_obj.parallax, model_obj.id);
    svData.use_camera_eye_position = true;
    if (sprite != nullptr) {
        // g_AltModelMatrix is the sprite's world frame (see SpriteLayerFrame)
        SpriteLayerParams params;
        params.size            = sprite->size;
        params.orientation     = sprite->orientation;
        params.axis            = sprite->axis;
        params.world_space     = sprite->worldspace;
        params.rotation        = sprite->rotation;
        params.camera_relative = sprite->camerarelative;
        params.orient_to_center = sprite->orienttowardsscreencenter;
        params.pivot           = sprite->pivot;
        svData.sprite          = Some(params);
    }
    if (context.layer_resources->orthographic_scene) {
        svData.eye_position_override = Some(array<float, 3> {
            static_cast<float>(context.layer_resources->ortho_w.to_primitive()) * 0.5f,
            static_cast<float>(context.layer_resources->ortho_h.to_primitive()) * 0.5f,
            2000.0f,
        });
    }
    Option<Arc<PuppetLayer>> model_puppet_layer;
    if (mdl.puppet.is_some() && ! (*mdl.puppet)->bones.is_empty()) {
        model_puppet_layer = Some(MakePuppetLayer(
            (*mdl.puppet).clone(), model_obj.puppet_layers.as_slice(), model_obj.scale));
        RegisterPuppetLayer(context, node.as_ptr(), (*model_puppet_layer).clone());
    }

    for (const auto& mdl_mesh : mdl.meshes) {
        if (mdl_mesh.positions.is_empty()) continue;

        if (mdl_mesh.mat_json_files.is_empty()) continue;
        auto skin_index = rstd::as_cast<usize>(model_obj.skin);
        if (skin_index >= mdl_mesh.mat_json_files.len()) {
            rstd_error("model '{}' skin {} exceeds {} material variants; using skin 0",
                       model_obj.name,
                       model_obj.skin,
                       mdl_mesh.mat_json_files.len());
            skin_index = usize();
        }
        const auto& material_ref = mdl_mesh.mat_json_files[skin_index];

        auto wpmat = MdlParser::ParseMaterial(material_ref, vfs);
        if (! wpmat) continue;
        if (sprite != nullptr && wpmat->shader == "billboard4"_str &&
            wpmat->combos.get("SPRITE"_str).is_none())
            (void)wpmat->combos.insert("SPRITE"_Str, i32(1));
        if (mdl.puppet.is_some() && ! (*mdl.puppet)->bones.is_empty()) {
            MdlParser::AddPuppetMatInfo(*wpmat, mdl);
        }

        SceneMaterial scene_mat;
        ShaderInfo    shader_info;
        shader_info.baseConstSvs = context.layer_resources->global_base_uniforms.clone();
        if (sprite != nullptr) {
            // the layer's colour and alpha tint the quad (billboard4.frag SPRITE: albedo *= g_Color4)
            (void)shader_info.baseConstSvs.insert(
                rstd::into(G_COLOR4),
                ShaderValue(array<float, 4> { sprite->color[usize(0)],
                                              sprite->color[usize(1)],
                                              sprite->color[usize(2)],
                                              sprite->alpha }));
        }
        if (mdl.puppet.is_some() && ! (*mdl.puppet)->bones.is_empty()) {
            MdlParser::AddPuppetShaderInfo(shader_info, mdl);
        }

        auto material_result = BuildMaterial(vfs,
                                             *context.layer_resources->shader_cache,
                                             context.layer_resources->shader_environment,
                                             *wpmat,
                                             *context.scene,
                                             rstd::move(shader_info),
                                             GeometryStageRequirement::None,
                                             context.load_bench);
        if (material_result.is_err()) {
            rstd_error("load model material '{}' failed for '{}'", material_ref, model_obj.name);
            continue;
        }
        auto material_build = rstd::move(material_result).unwrap_unchecked();
        scene_mat           = rstd::move(material_build.material);
        // With the scene's transparent sorting, translucent models draw far to near and write
        // depth as their material says (materials otherwise write none when they blend).
        if (context.scene->TransparentSorting() && wpmat->blending == "translucent"_str &&
            wpmat->depthwrite == "enabled"_str)
            (void)scene_mat.SetDepthWrite(true);
        shader_info = rstd::move(material_build.shader_info);
        LoadConstvalue(context, scene_mat, *wpmat, shader_info);

        // A run of objects of one mesh with this material can be drawn as one instanced draw
        // (OWE_SCENE_BATCH, see BatchObjectMatrices) when the shader's only per-object uniforms are the
        // model and normal matrices; the variant reads them from arrays.
        static const bool batch_objects = [] {
            const char* value = getenv("OWE_SCENE_BATCH");
            return value == nullptr || value[0] != '0';
        }();
        if (batch_objects && sprite == nullptr && ! model_puppet_layer.is_some() &&
            scene_mat.customShader.shader.is_some() &&
            ObjectBatchable(**scene_mat.customShader.shader)) {
            auto batch = wpmat->clone();
            (void)batch.combos.insert("OWE_SCENE_BATCH"_Str,
                                      rstd::as_cast<i32>(owe::kShadowBatchObjects));
            ShaderInfo batch_info;
            batch_info.baseConstSvs = context.layer_resources->global_base_uniforms.clone();
            auto batch_result = BuildMaterial(vfs,
                                              *context.layer_resources->shader_cache,
                                              context.layer_resources->shader_environment,
                                              batch,
                                              *context.scene,
                                              rstd::move(batch_info),
                                              GeometryStageRequirement::None,
                                              context.load_bench);
            if (batch_result.is_ok()) {
                auto built = rstd::move(batch_result).unwrap_unchecked();
                if (context.scene->TransparentSorting() && wpmat->blending == "translucent"_str &&
                    wpmat->depthwrite == "enabled"_str)
                    (void)built.material.SetDepthWrite(true);
                LoadConstvalue(context, built.material, batch, built.shader_info);
                context.scene->ResolveMaterialTextureSources(built.material);
                scene_mat.object_batch_variant =
                    Some(Arc<SceneMaterial>::make(rstd::move(built.material)));
            }
        }

        if (node->shadow.cast) {
            scene_mat.shadow_silent = ! BlendingCastsShadow(wpmat->blending.as_str());
            wpscene::Material shadow_material;
            shadow_material.shader = shader_info.shadow_pass.is_empty()
                                         ? "shadowcaster"_Str
                                         : shader_info.shadow_pass.clone();
            shadow_material.blending =
                wpmat->blending == "alphatocoverage"_str ? "alphatocoverage"_Str : "disabled"_Str;
            shadow_material.depthtest  = "enabled"_Str;
            shadow_material.depthwrite = "enabled"_Str;
            shadow_material.cullmode   = "nocull"_Str;
            shadow_material.textures.resize(rstd::cmp::min(usize(2), wpmat->textures.len()),
                                            String {});
            for (usize index {}; index < shadow_material.textures.len(); ++index) {
                shadow_material.textures[index] = wpmat->textures[index].clone();
            }
            constexpr array<ref<str>, 4> inherited_combos {
                "SKINNING"_str, "MORPHING"_str, "MORPHING_NORMALS"_str, "BONECOUNT"_str
            };
            for (auto combo : inherited_combos) {
                auto value = wpmat->combos.get(combo);
                if (value.is_some())
                    (void)shadow_material.combos.insert(rstd::into(combo), **value);
            }

            // The casters of one mesh can be drawn together, one instance for each object and
            // view (OWE_SHADOW_BATCH, see StartCasterViewsAtTheirLight): those that sample no
            // texture and are neither skinned nor morphed, and cast a shadow.
            bool inherited_enabled {};
            for (auto combo : inherited_combos) {
                auto value = wpmat->combos.get(combo);
                inherited_enabled = inherited_enabled || (value.is_some() && **value != i32(0));
            }
            const bool batchable = wpmat->blending != "alphatocoverage"_str &&
                                   ! scene_mat.shadow_silent && ! inherited_enabled;

            // one caster for each shadowed light, drawn with that light's views
            for (const auto& definition : context.scene->ShadowDefinitions()) {
                auto build_variant = [&](wpscene::Material light_material)
                    -> Option<Arc<SceneMaterial>> {
                    (void)light_material.combos.insert("OWE_SHADOW_VIEW_OFFSET"_Str,
                                                       rstd::as_cast<i32>(definition.view_offset));
                    ShaderInfo shadow_info;
                    shadow_info.baseConstSvs = context.layer_resources->global_base_uniforms.clone();
                    auto shadow_result = BuildMaterial(vfs,
                                                       *context.layer_resources->shader_cache,
                                                       context.layer_resources->shader_environment,
                                                       light_material,
                                                       *context.scene,
                                                       rstd::move(shadow_info),
                                                       GeometryStageRequirement::None,
                                                       context.load_bench);
                    if (shadow_result.is_err()) {
                        rstd_warn("load shadow material '{}' failed for '{}'",
                                  light_material.shader,
                                  model_obj.name);
                        return None();
                    }
                    auto shadow_build = rstd::move(shadow_result).unwrap_unchecked();
                    shadow_build.material.SetPipeline(
                        ShadowCasterPipeline(shadow_build.material.Pipeline()));
                    LoadConstvalue(
                        context, shadow_build.material, light_material, shadow_build.shader_info);
                    context.scene->ResolveMaterialTextureSources(shadow_build.material);
                    return Some(Arc<SceneMaterial>::make(rstd::move(shadow_build.material)));
                };
                auto variant = build_variant(shadow_material.clone());
                if (variant.is_none()) break;
                scene_mat.shadow_variants.push(rstd::move(*variant));
                if (batchable && scene_mat.shadow_batch_variants.len() + usize(1) ==
                                     scene_mat.shadow_variants.len()) {
                    auto batch = shadow_material.clone();
                    batch.textures.clear();
                    (void)batch.combos.insert("OWE_SHADOW_BATCH"_Str,
                                              rstd::as_cast<i32>(owe::kShadowBatchObjects));
                    auto built = build_variant(rstd::move(batch));
                    if (built.is_some()) scene_mat.shadow_batch_variants.push(rstd::move(*built));
                }
            }
        }

        const auto material_slot =
            rstd::as_cast<u32>(usize(mesh->MaterialSlots().len().to_primitive()));
        const auto texcoord_scale = Texture0UvScale(scene_mat);
        mesh->AddMaterial(rstd::move(scene_mat));
        RegisterMaterialBindings(*context.scene,
                                 mesh->MaterialSlots().last_mut().unwrap().get_mut(),
                                 *wpmat,
                                 shader_info,
                                 None(),
                                 node_id);
        WireMaterialShaderValueScripts(context,
                                       node,
                                       mesh->MaterialSlots().last_mut().unwrap().get_mut(),
                                       *wpmat,
                                       shader_info);

        mesh->Submeshes().emplace_back();
        auto& submesh = mesh->Submeshes().last_mut().unwrap().get_mut();
        {
            auto span = SceneLoadSpan(context.load_bench, &SceneLoadProbeIds::model_mesh);
            MdlParser::GenMeshFromMdl(
                submesh, mdl_mesh, { texcoord_scale[usize()], texcoord_scale[usize(1)] });
        }
        submesh.material_slot = material_slot;
        if (model_puppet_layer.is_some())
            MdlParser::BindDrawOrder(submesh, mdl_mesh, (*model_puppet_layer).clone());
    }

    if (mesh->Submeshes().is_empty()) {
        // Drawn as nothing, but still a layer: the scene has registered it, scripts get it and
        // its children hang from it.
        rstd_error("model '{}' has no renderable mesh", model_obj.model);
    } else {
        // Blended model surfaces must follow opaque depth-writing geometry.
        sort_by_key(
            mesh->Submeshes().as_mut_slice().as_mut_ref(), [&](const SceneMesh::Submesh& submesh) {
                const auto blend =
                    mesh->MaterialSlots()[rstd::as_cast<usize>(submesh.material_slot)]
                        ->Pipeline()
                        .blend_mode;
                return u8(blend == BlendMode::Translucent || blend == BlendMode::Additive);
            });
        node->AddMesh(mesh.clone());
        SetUniformConfig(context, node, rstd::move(svData));
    }
    AssignNodeFieldAnimations(context, *node.as_ptr(), model_obj.field_bindings);
    WireFieldScripts(context, node, model_obj.field_bindings);
    if (model_puppet_layer.is_some())
        WirePuppetAnimationScripts(context,
                                   node.as_ptr(),
                                   (*model_puppet_layer).clone(),
                                   model_obj.puppet_layers.as_slice());
    RegisterNodeRef(
        context,
        model_obj.id,
        SceneLayerNodeDraft { model_obj.parent,
                              Some(node.clone()),
                              mdl.puppet.is_some() ? Some((*mdl.puppet).clone()) : None(),
                              model_obj.attachment.clone(),
                              model_puppet_layer.is_some() ? Some((*model_puppet_layer).clone())
                                                           : None() });
}

} // namespace

namespace owe
{

void ParseSoundObj(SceneParseContext& context, wpscene::SoundObject& sound,
                   wavsen::audio::SoundManager& manager) {
    PrepareAnimationBindings(context, sound);
    auto control = SoundParser::Parse(sound,
                                      *context.vfs,
                                      manager,
                                      context.scene,
                                      context.layer_resources->sound_unmount.clone());
    ParseSoundObjImpl(context, sound, rstd::move(control));
}

bool ParseSoundObj(SceneLayerBuildContext& context, wpscene::SoundObject& sound) {
    auto& resources = *context.layer_resources;
    if (resources.sound_mount.is_none() || resources.sound_unmount.is_none()) return false;
    PrepareAnimationBindings(context, sound);
    auto prepared = SoundParser::PrepareAsync(
        sound, *context.vfs, context.scene, (*resources.sound_unmount).clone());
    auto control = prepared.control.clone();
    context.pending_sounds.push(rstd::move(prepared));
    ParseSoundObjImpl(context, sound, rstd::move(control));
    return true;
}

void ParseModelObj(SceneParseContext& context, wpscene::ModelObject& model) {
    PrepareAnimationBindings(context, model);
    ParseModelObjImpl(context, model);
}

// A sprite layer is drawn as a one-quad model of its material (the layer's own fields stand in for the model
// object's).
void ParseSpriteObj(SceneParseContext& context, wpscene::SpriteObject& sprite) {
    PrepareAnimationBindings(context, sprite.field_bindings);
    wpscene::ModelObject model;
    model.id                = sprite.id;
    model.name              = sprite.name.clone();
    model.origin            = sprite.origin;
    model.scale             = sprite.scale;
    model.angles            = sprite.angles;
    model.parallax          = sprite.parallax;
    model.visible           = sprite.visible;
    model.locktransforms    = sprite.locktransforms;
    model.muteineditor      = sprite.muteineditor;
    model.nointerpolation   = sprite.nointerpolation;
    model.parent            = sprite.parent;
    model.dependencies      = sprite.dependencies.clone();
    model.instance          = sprite.instance.clone();
    model.field_bindings    = sprite.field_bindings.clone();
    model.model             = sprite.sprite.clone();
    model.attachment        = sprite.attachment.clone();
    model.castshadow        = false;
    model.visible_user      = sprite.visible_user.clone();
    model.visible_user_key  = sprite.visible_user_key.clone();
    ParseModelObjImpl(context, model, &sprite);
}

void ParseModelObj(SceneLayerBuildContext& context, wpscene::ModelObject& model) {
    PrepareAnimationBindings(context, model);
    ParseModelObjImpl(context, model);
}

Option<Arc<SceneNode>> InstantiateScriptModel(SceneParseContext& context, SceneNode* owner,
                                              const script::ModelData& model) {
    auto& vfs  = *context.vfs;
    auto  node = Arc<SceneNode>::make(
        Vector3f::Zero(), Vector3f::Ones(), Vector3f::Zero(), model.name.as_str());
    const i32 id = context.NextSyntheticObjectId();
    node->ID()   = id;
    node->SetPerspective(true);
    auto mesh = Arc<SceneMesh>::make(true);

    UniformNodeConfigDraft svData;
    svData.use_camera_eye_position = true;
    if (context.layer_resources->orthographic_scene) {
        svData.eye_position_override = Some(array<float, 3> {
            static_cast<float>(context.layer_resources->ortho_w.to_primitive()) * 0.5f,
            static_cast<float>(context.layer_resources->ortho_h.to_primitive()) * 0.5f,
            2000.0f,
        });
    }

    for (const auto& shape : model.shapes) {
        // the vertex format lists IModelData attributes: POSITION 0, NORMAL 1, TANGENT 2, UV 3
        // the script's floats are packed tight, so no attribute is padded to four floats
        Vec<VertexAttrSpec> specs;
        for (auto attribute : shape.format) {
            VertexAttrSpec spec = VAttr::Position;
            if (attribute == i32(0))
                spec = VAttr::Position;
            else if (attribute == i32(1))
                spec = VAttr::Normal;
            else if (attribute == i32(2))
                spec = VAttr::Tangent4;
            else if (attribute == i32(3))
                spec = VAttr::TexCoord;
            else
                continue;
            spec.padding = false;
            specs.push(rstd::move(spec));
        }
        if (specs.is_empty()) continue;
        auto  attributes = MakeAttrSet(specs.as_slice());
        usize stride {};
        for (const auto& attribute : attributes)
            stride += SceneVertexArray::RealAttributeSize(attribute);
        if (stride == usize() || shape.vertices.is_empty()) continue;
        auto wpmat = MdlParser::ParseMaterial(shape.material.as_str(), vfs);
        if (! wpmat) {
            rstd_error("script model material '{}' failed to load", shape.material);
            continue;
        }
        ShaderInfo shader_info;
        shader_info.baseConstSvs = context.layer_resources->global_base_uniforms.clone();
        auto material_result     = BuildMaterial(vfs,
                                                 *context.layer_resources->shader_cache,
                                                 context.layer_resources->shader_environment,
                                                 *wpmat,
                                                 *context.scene,
                                                 rstd::move(shader_info),
                                                 GeometryStageRequirement::None,
                                                 context.load_bench);
        if (material_result.is_err()) {
            rstd_error("script model material '{}' failed to build", shape.material);
            continue;
        }
        auto material_build = rstd::move(material_result).unwrap_unchecked();
        auto scene_mat      = rstd::move(material_build.material);
        shader_info         = rstd::move(material_build.shader_info);
        LoadConstvalue(context, scene_mat, *wpmat, shader_info);

        const auto material_slot =
            rstd::as_cast<u32>(usize(mesh->MaterialSlots().len().to_primitive()));
        mesh->AddMaterial(rstd::move(scene_mat));
        RegisterMaterialBindings(*context.scene,
                                 mesh->MaterialSlots().last_mut().unwrap().get_mut(),
                                 *wpmat,
                                 shader_info);

        mesh->Submeshes().emplace_back();
        auto& submesh         = mesh->Submeshes().last_mut().unwrap().get_mut();
        submesh.material_slot = material_slot;
        SceneVertexArray vertex(rstd::move(attributes), shape.vertices.len() / stride);
        vertex.SetVertexs(usize(), shape.vertices.as_slice());
        submesh.vertex_arrays.emplace_back(rstd::move(vertex));
        submesh.index_arrays.emplace_back(SceneIndexArray(shape.indices.as_slice()));
    }
    if (mesh->Submeshes().is_empty()) {
        rstd_error("script model '{}' has no renderable shape", model.name);
        return None();
    }
    node->AddMesh(mesh.clone());
    SetUniformConfig(context, node, rstd::move(svData));
    RegisterNodeRef(context, id, SceneLayerNodeDraft { .node = Some(node.clone()) });
    // attached as a layer a script creates from an asset (InstantiateResolvedAsset)
    auto draft = context.layer_build.node_id_map.remove(id);
    if (draft.is_none() || draft->node.is_none()) return None();
    SceneNode* parent =
        owner && owner->Parent() ? owner->Parent() : context.scene->RootMut().as_raw_ptr();
    auto created  = (*draft->node).clone();
    created->ID() = i32(-1);
    parent->AppendChild(created.clone());
    context.scene->RegisterLayerCompanions(*created, draft->ordered_before_nodes.as_slice());
    return Some(rstd::move(created));
}

void IndexSceneDocument(SceneParseContext& context, ref<wpscene::SceneDocument> document,
                        slice<SceneObjectVar> objects) {
    context.layer_resources->scene_has_scripts       = SceneHasScripts(objects);
    context.layer_resources->scene_layer_text_writes = SceneWritesLayerText(objects);
    HashSet<String> layer_names;
    // Cookie lights are known before any material is built: their texture and LIGHTS_COOKIE
    // reach every lit material.
    auto           cookie_slots = document->metadata.general.lightconfig.spotcookie;
    Option<String> cookie_texture;
    for (const auto& object : objects) {
        if (! object.is_Light() || cookie_slots == u32()) continue;
        const auto& light = object.as_Light().value;
        if (! light.usecookie || (light.light != "spot"_str && light.light != "lspot"_str))
            continue;
        (void)context.layer_resources->light_cookie_ids.insert(i32(light.id));
        cookie_texture = Some(light.cookie.clone());
        cookie_slots   = cookie_slots - u32(1);
    }
    context.scene->SetLightCookieTexture(rstd::move(cookie_texture));
    for (const auto& record : document->objects) {
        const auto& metadata = record.metadata;
        if (metadata.kind == wpscene::SceneObjectKind::Unknown || ! metadata.has_id) continue;
        (void)layer_names.insert(metadata.name.clone());
        (void)context.initial_layer_configs.insert(metadata.id, record.authored.clone());
        (void)context.script_initialization_orders.insert(
            metadata.id,
            static_cast<rstd::uint64_t>(context.layer_build.node_id_order.len().to_primitive()));
        context.layer_build.node_id_order.emplace_back(metadata.id);
        (void)context.layer_resources->object_parent_ids.insert(metadata.id, metadata.parent);
        if (metadata.solid) context.layer_resources->solid_layer_ids.insert(i32(metadata.id));
    }
    // Scripts of the general settings may have started the runtime already.
    if (context.script_scene.is_some())
        (*context.script_scene)->runtime().SetAuthoredLayerNames(layer_names.clone());
    context.layer_resources->authored_layer_names = Some(rstd::move(layer_names));
}

SceneParseContext
BuildContext(Scene& scene, fs::VFS& vfs, ref<str> scene_id, const wpscene::SceneMetadata& sc,
             array<i32, 2> ortho_extent, Option<ref<rstd::json::Map>> user_properties,
             Option<rstd::path::PathBuf> shader_cache_dir, GeometryShaderLimits geometry_limits,
             slice<SceneShadowLight> shadow_lights, ShadowQuality shadow_quality,
             bool geometry_shader_supported, Option<ImageReadyCallback> image_ready,
             TextureMemoryOptions texture_memory, bool alpha_to_coverage_discard) {
    SceneParseContext context(scene, vfs);
    PrepareAnimationBindings(context, sc.general.field_bindings);
    InitContext(
        context, vfs, sc, ortho_extent, rstd::move(image_ready), rstd::move(texture_memory));
    ParseCamera(context, sc);
    context.layer_resources->pkg_version = sc.pkg_version;
    context.scene->SetTransparentSorting(sc.general.transparentsorting);
    context.user_properties               = user_properties;
    context.layer_resources->shader_cache = Arc<ShaderCache>::make(rstd::move(shader_cache_dir));
    context.layer_resources->geometry_shader_limits            = geometry_limits;
    context.layer_resources->geometry_shader_supported         = geometry_shader_supported;
    context.layer_resources->shader_environment.shadow_mapping = ! shadow_lights.is_empty();
    context.layer_resources->shader_environment.shadow_quality = shadow_quality;
    context.layer_resources->shader_environment.alpha_to_coverage_discard = alpha_to_coverage_discard;
    context.layer_resources->shader_environment.point_lights   = sc.general.lightconfig.point;
    context.layer_resources->shader_environment.spot_lights    = sc.general.lightconfig.spot;
    context.layer_resources->shader_environment.directional_lights =
        sc.general.lightconfig.directional;
    context.layer_resources->shader_environment.tube_lights = sc.general.lightconfig.tube;

    context.scene->RegisterRenderTarget(String::make(SpecTex_Default),
                                        SceneRenderTarget {
                                            .width             = context.layer_resources->ortho_w,
                                            .height            = context.layer_resources->ortho_h,
                                            .withDepth         = true,
                                            .bind              = { .enable = true, .screen = true },
                                            .preserve_on_write = true,
                                        });
    context.scene->RegisterRenderTarget(
        String::make(WE_MIP_MAPPED_FRAME_BUFFER),
        SceneRenderTarget {
            .width                  = context.layer_resources->ortho_w,
            .height                 = context.layer_resources->ortho_h,
            .has_mipmap             = true,
            .bind                   = { .enable = true, .name = rstd::into(SpecTex_Default) },
            .initialize_transparent = true,
        });

    if (context.layer_resources->shader_environment.shadow_mapping) {
        // a square of the atlas for each spot light, each cascade and each point light, in rows
        // of a near square: the spots' first, the points' last
        const int  tile       = ShadowTileSize(shadow_quality);
        const auto squares_of = [](SceneLightType type) {
            return type == SceneLightType::Directional ? 3 : 1;
        };
        int squares {};
        for (const auto& light : shadow_lights) squares += squares_of(light.type);
        const int columns =
            static_cast<int>(f32(static_cast<float>(squares)).sqrt().ceil().to_primitive());
        const int rows = (squares + columns - 1) / columns;
        context.scene->RegisterRenderTarget(
            String::make(WE_SHADOW_ATLAS_PREFIX),
            SceneRenderTarget {
                .width             = i32(columns * tile),
                .height            = i32(rows * tile),
                .kind              = SceneRenderTargetKind::DepthSampled,
                .depth_clear_value = 0.0f,
                .sample =
                    TextureSample {
                        .wrapS          = TextureWrap::CLAMP_TO_BORDER,
                        .wrapT          = TextureWrap::CLAMP_TO_BORDER,
                        .magFilter      = TextureFilter::LINEAR,
                        .minFilter      = TextureFilter::LINEAR,
                        .compare_enable = true,
                        .compare_op     = CompareOp::Greater,
                        .border_color   = TextureBorderColor::TransparentBlack,
                    },
            });
        struct Corner {
            int x;
            int y;
        };
        int        next_square {};
        const auto place = [&] {
            const Corner corner { (next_square % columns) * tile, (next_square / columns) * tile };
            ++next_square;
            return corner;
        };
        // a region of the atlas, drawn upside down as the lookups read it
        const auto viewport = [](int x, int y, int width, int height) {
            return SceneShadowViewport {
                .x              = f32(static_cast<float>(x)),
                .y              = f32(static_cast<float>(y + height)),
                .width          = f32(static_cast<float>(width)),
                .height         = f32(-static_cast<float>(height)),
                .scissor_x      = i32(x),
                .scissor_y      = i32(y),
                .scissor_width  = u32(static_cast<unsigned>(width)),
                .scissor_height = u32(static_cast<unsigned>(height)),
            };
        };
        int        next_view {};
        const auto by_kind = [&](SceneLightType kind) {
            auto lights = Vec<SceneShadowLight>::make();
            for (const auto& light : shadow_lights)
                if (light.type == kind) lights.push(SceneShadowLight(light));
            return lights;
        };
        auto ordered = by_kind(SceneLightType::Spot);
        for (auto& light : by_kind(SceneLightType::Directional)) ordered.push(rstd::move(light));
        for (auto& light : by_kind(SceneLightType::Point)) ordered.push(rstd::move(light));
        for (const auto& light : ordered) {
            auto viewports = Vec<SceneShadowViewport>::make();
            if (light.type == SceneLightType::Spot) {
                const auto [x, y] = place();
                viewports.push(viewport(x, y, tile, tile));
            } else if (light.type == SceneLightType::Directional) {
                for (int cascade = 0; cascade < 3; ++cascade) {
                    const auto [x, y] = place();
                    viewports.push(viewport(x, y, tile, tile));
                }
            } else {
                // +x -x, +y -y, +z -z in two columns and three rows
                const auto [x, y] = place();
                const int width   = tile / 2;
                const int height  = tile / 3;
                for (int face = 0; face < 6; ++face)
                    viewports.push(
                        viewport(x + (face % 2) * width, y + (face / 2) * height, width, height));
            }
            const int views = static_cast<int>(viewports.len().to_primitive());
            if (views == 0 || next_view + views > static_cast<int>(kShadowViewCount.to_primitive()))
                continue;
            (void)context.layer_resources->shadow_views.insert(light.id, i32(next_view));
            context.scene->RegisterShadowDefinition(SceneShadowDefinition {
                .target      = String::make(WE_SHADOW_ATLAS_PREFIX),
                .viewports   = rstd::move(viewports),
                .light_id    = light.id,
                .view_offset = u32(static_cast<unsigned>(next_view)),
                .type        = light.type,
            });
            next_view += views;
        }
    }

    context.scene->SetSceneId(String::make(scene_id));
    return context;
}

void ParseContainerObj(SceneParseContext& context, const wpscene::ContainerObject& obj) {
    PrepareAnimationBindings(context, obj);
    auto node  = Arc<SceneNode>::make(Vector3f(obj.origin.data()),
                                      Vector3f(obj.scale.data()),
                                      Vector3f(obj.angles.data()),
                                      obj.name.as_str());
    node->ID() = i32(obj.id);
    if (obj.parallax.authored || obj.disable_propagation ||
        ! wpscene::IsZeroParallaxDepth(obj.parallax.depth)) {
        ApplyParallaxUniformConfig(context, node, obj.parallax, obj.id, ! obj.disable_propagation);
    }
    if (! obj.visible) (void)context.scene->SetNodeVisible(*node, false);
    if (! obj.visible_user.empty())
        node->SetVisibleUserBinding(ToSceneUserVisibilityBinding(obj.visible_user));
    AssignNodeFieldAnimations(context, *node, obj.field_bindings);
    WireFieldScripts(context, node, obj.field_bindings);
    RegisterNodeRef(context,
                    obj.id,
                    SceneLayerNodeDraft {
                        obj.parent,
                        Some(node.clone()),
                        None(),
                        obj.attachment.clone(),
                        None(),
                    });
}

void ProcessContainers(SceneParseContext& context, mut_ref<SceneObjectVar[]> scene_objs) {
    for (usize index {}; index < scene_objs.len(); ++index) {
        auto& object = scene_objs[index];
        if (object.is_Container()) ParseContainerObj(context, object.as_Container().value);
    }
}

void ProcessObjects(SceneParseContext& context, mut_ref<SceneObjectVar[]> scene_objs,
                    wavsen::audio::SoundManager* sm, ProcessOpts opts,
                    SceneLoadBenchRecorderView load_bench) {
    context.sound_manager = sm;
    IndexSystemMediaImageFallbacks(context, scene_objs.as_ref());

    for (usize index {}; index < scene_objs.len(); ++index) {
        auto& object = scene_objs[index];
        RSTD_MATCH(object) {
            RSTD_CASE(Container) { continue; }
            RSTD_CASE(Image, value) {
                if (! (opts.kinds & ProcessOpts::Image)) continue;
                auto span = SceneLoadSpan(load_bench, &SceneLoadProbeIds::parse_object_image);
                ParseImageObj(context, value);
            }
            RSTD_CASE(Shape, value) {
                if (! (opts.kinds & ProcessOpts::Image)) continue;
                auto span = SceneLoadSpan(load_bench, &SceneLoadProbeIds::parse_object_image);
                ParseShapeObj(context, value);
            }
            RSTD_CASE(Particle, value) {
                if (! (opts.kinds & ProcessOpts::Particle)) continue;
                auto span = SceneLoadSpan(load_bench, &SceneLoadProbeIds::parse_object_particle);
                ParseParticleObj(context, value);
            }
            RSTD_CASE(Sound, value) {
                if (! (opts.kinds & ProcessOpts::Sound) || ! sm) continue;
                auto span = SceneLoadSpan(load_bench, &SceneLoadProbeIds::parse_object_sound);
                ParseSoundObj(context, value, *sm);
            }
            RSTD_CASE(Light, value) {
                if (! (opts.kinds & ProcessOpts::Light)) continue;
                auto span = SceneLoadSpan(load_bench, &SceneLoadProbeIds::parse_object_light);
                ParseLightObj(context, value);
            }
            RSTD_CASE(Text, value) {
                if (! (opts.kinds & ProcessOpts::Text)) continue;
                auto span = SceneLoadSpan(load_bench, &SceneLoadProbeIds::parse_object_text);
                ParseTextObj(context, value);
            }
            RSTD_CASE(Model, value) {
                if (! (opts.kinds & ProcessOpts::Model)) continue;
                auto span = SceneLoadSpan(load_bench, &SceneLoadProbeIds::parse_object_model);
                ParseModelObj(context, value);
            }
            RSTD_CASE(Sprite, value) {
                if (! (opts.kinds & ProcessOpts::Model)) continue;
                auto span = SceneLoadSpan(load_bench, &SceneLoadProbeIds::parse_object_model);
                ParseSpriteObj(context, value);
            }
            RSTD_CASE(Camera, value) {
                auto span = SceneLoadSpan(load_bench, &SceneLoadProbeIds::parse_object_camera);
                ParseCameraObj(context, value);
            }
        }
    }

    ResolveRegisteredAssets(context);
}

} // namespace owe
