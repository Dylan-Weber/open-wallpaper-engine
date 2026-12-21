module;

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
using rstd::slice_::sort_unstable_by;
using rstd::sync::Arc;
using namespace owe;
using namespace Eigen;

namespace owe
{

auto LoadJsonFile(fs::VFS& vfs, ref<str> path) -> Option<Json> {
    auto parsed = owe::ReadJsonFile(vfs, fs::Path(path));
    if (parsed.is_err()) {
        auto error = rstd::move(parsed).unwrap_err_unchecked();
        rstd_error("Can't load json {}: {}", path, error.message.as_str());
        return None();
    }
    return Some(rstd::move(parsed).unwrap_unchecked());
}

bool SourceWritesLayerText(ref<str> src) {
    const bool writes_text =
        src.contains(".text"_str) || src.contains("[\"text\"]"_str) || src.contains("['text']"_str);
    if (! writes_text) return false;
    return src.contains("getLayer"_str);
}

bool FieldBindingsWriteLayerText(const wpscene::FieldBindings& fb) {
    for (const auto& binding : fb.Entries()) {
        if (binding.script.is_some() && SourceWritesLayerText(binding.script->source.as_str()))
            return true;
    }
    return false;
}

const wpscene::FieldBindings& SceneObjectFieldBindings(const SceneObjectVar& object) {
    RSTD_MATCH(object) {
        RSTD_CASE(Container, value) { return value.field_bindings; }
        RSTD_CASE(Image, value) { return value.field_bindings; }
        RSTD_CASE(Shape, value) { return value.field_bindings; }
        RSTD_CASE(Particle, value) { return value.field_bindings; }
        RSTD_CASE(Sound, value) { return value.field_bindings; }
        RSTD_CASE(Light, value) { return value.field_bindings; }
        RSTD_CASE(Text, value) { return value.field_bindings; }
        RSTD_CASE(Model, value) { return value.field_bindings; }
        RSTD_CASE(Camera, value) { return value.field_bindings; }
    }
    rstd::unreachable();
}

bool SceneWritesLayerText(slice<SceneObjectVar> scene_objs) {
    for (usize index {}; index < scene_objs.len(); ++index) {
        if (FieldBindingsWriteLayerText(SceneObjectFieldBindings(scene_objs[index]))) return true;
    }
    return false;
}

bool SceneHasScripts(slice<SceneObjectVar> scene_objs) {
    for (usize index {}; index < scene_objs.len(); ++index) {
        for (const auto& binding : SceneObjectFieldBindings(scene_objs[index]).Entries()) {
            if (binding.script.is_some()) return true;
        }
        const auto&                          object = scene_objs[index];
        slice<wpscene::PuppetAnimationLayer> layers;
        if (object.is_Image()) layers = object.as_Image().value.puppet_layers.as_slice();
        if (object.is_Model()) layers = object.as_Model().value.puppet_layers.as_slice();
        for (const auto& layer : layers) {
            for (const auto& binding : layer.field_bindings.Entries()) {
                if (binding.script.is_some()) return true;
            }
        }
    }
    return false;
}

bool AppendLayerCompositePassthroughEffect(fs::VFS& vfs, wpscene::ImageObject& image) {
    wpscene::Material material;
    auto              json = LoadJsonFile(vfs, "/assets/materials/util/effectpassthrough.json"_str);
    if (! json || ! material.FromJson(*json)) {
        rstd_error("parse effectpassthrough.json failed for '{}'", image.name);
        return false;
    }

    wpscene::ImageEffect effect;
    effect.name    = "linked layer composite"_Str;
    effect.visible = true;
    effect.materials.push(rstd::move(material));
    image.effects.push(rstd::move(effect));
    return true;
}

Arc<PuppetLayer> MakePuppetLayer(Arc<Puppet> puppet, slice<wpscene::PuppetAnimationLayer> layers,
                                 const array<float, 3>& scale) {
    auto out = Arc<PuppetLayer>::make(rstd::move(puppet));
    out->SetObjectScale({ scale[usize(0)], scale[usize(1)], scale[usize(2)] });
    Vec<PuppetLayer::AnimationLayer> playback_layers;
    for (const auto& layer : layers) playback_layers.push(layer.playback.Clone());
    out->prepared(playback_layers.as_slice());
    return out;
}

void RegisterPuppetLayer(SceneLayerBuildContext& context, SceneNode* node, Arc<PuppetLayer> layer) {
    if (! node) return;
    for (const auto& playback : layer->AnimationPlaybacks())
        node->RegisterAnimation(playback.clone());
    (void)context.layer_resources->puppet_layers->by_node.insert(node, rstd::move(layer));
}

Option<Arc<PuppetLayer>> LookupPuppetLayer(const Arc<PuppetLayerRegistry>& layers,
                                           SceneNode*                      node) {
    if (! node) return None();
    if (auto layer = layers->by_node.get(node); layer.is_some()) return Some((**layer).clone());
    if (auto fallback = layers->fallback_by_node.get(node); fallback.is_some()) {
        return Some((**fallback).clone());
    }
    return None();
}

SceneNode* RootOf(SceneNode* node) {
    if (! node) return nullptr;
    while (node->Parent()) node = node->Parent();
    return node;
}

void MarkHiddenLinkSource(SceneLayerBuildContext& context, i32 id) {
    if (context.layer_resources->hidden_link_source_ids.contains(i32(id)))
        context.scene->MarkLayerVisibilityElidable(WallpaperLayerId { .value = i32(id) });
}

SceneUserVisibilityBinding
ToSceneUserVisibilityBinding(const wpscene::VisibleUserBinding& binding) {
    SceneUserVisibilityBinding out;
    out.key           = binding.name.clone();
    out.condition     = binding.condition.clone();
    out.has_condition = binding.has_condition;
    return out;
}

array<float, 2> Texture0UvScale(const SceneMaterial& material, bool nopadding) {
    if (nopadding) return { 1.0f, 1.0f };
    auto it = material.customShader.constValues.get(WE_GLTEX_RESOLUTION_NAMES[usize()]);
    if (it.is_none()) return { 1.0f, 1.0f };
    const auto& r = **it;
    if (r.size() < usize(4) || r[usize(0)] == 0.0f || r[usize(1)] == 0.0f) {
        return { 1.0f, 1.0f };
    }
    return { r[usize(2)] / r[usize(0)], r[usize(3)] / r[usize(1)] };
}

array<float, 2> Texture0TexCoordInset(const SceneMaterial& material, bool nopadding) {
    // sprite sheets map the quad into one frame: their inset is unmeasured
    if (material.hasSprite) return { 0.0f, 0.0f };
    auto it = material.customShader.constValues.get(WE_GLTEX_RESOLUTION_NAMES[usize()]);
    if (it.is_none()) return { 0.0f, 0.0f };
    const auto& r = **it;
    if (r.size() < usize(2)) return { 0.0f, 0.0f };
    return ImageLayerTexCoordInset(r[usize(0)], r[usize(1)], nopadding);
}

void InstallImageAlignmentBinding(script::JsRuntime& runtime, SceneNode* node, ref<str> alignment,
                                  const SceneLayerBuildContext::ImageAlignmentSetter& setter) {
    runtime.RegisterImageAlignmentSetter(node, alignment, setter.clone());
}

void RegisterImageAlignmentBinding(SceneLayerBuildContext& context, SceneNode* node,
                                   ref<str>                                     alignment,
                                   SceneLayerBuildContext::ImageAlignmentSetter setter) {
    if (context.script_scene.is_some()) {
        InstallImageAlignmentBinding((*context.script_scene)->runtime(), node, alignment, setter);
    } else if (auto scripts = context.scene->ExtensionMut<script::ScriptScene>();
               scripts.is_some()) {
        InstallImageAlignmentBinding((**scripts).runtime(), node, alignment, setter);
    }
    context.image_alignment_bindings.push(SceneLayerBuildContext::ImageAlignmentBinding {
        .node      = node,
        .alignment = String::make(alignment),
        .setter    = rstd::move(setter),
    });
}

Option<Arc<PuppetLayer>> FindPuppetLayerWithBone(const Arc<PuppetLayerRegistry>& layers,
                                                 SceneNode* node, ref<str> name,
                                                 rstd::uint32_t& index) {
    if (! node) return None();
    if (auto layer = layers->by_node.get(node); layer.is_some()) {
        index = (**layer)->boneIndex(name);
        if (index != 0) return Some((**layer).clone());
    }
    for (auto& child : node->GetChildren()) {
        auto hit = FindPuppetLayerWithBone(layers, child.as_ptr(), name, index);
        if (hit.is_some()) return hit;
    }
    return None();
}

// A bone's angles turn it about z, then y, then x (radians), as puppet animations do.
Matrix3f BoneRotation(const script::BoneVector& angles) {
    return (AngleAxisf(angles.z, Vector3f::UnitZ()) * AngleAxisf(angles.y, Vector3f::UnitY()) *
            AngleAxisf(angles.x, Vector3f::UnitX()))
        .toRotationMatrix();
}

// Each scale axis's length, the first one negative for a mirrored bone.
Vector3f BoneScale(const Affine3f& local) {
    Vector3f scale(
        local.linear().col(0).norm(), local.linear().col(1).norm(), local.linear().col(2).norm());
    if (local.linear().determinant() < 0.0f) scale.x() = -scale.x();
    return scale;
}

// Its origin and angles, each angle between -pi and pi.
script::BoneLocalPose BoneLocalPoseOf(const Affine3f& local) {
    const Vector3f scale = BoneScale(local);
    Matrix3f       rotation;
    for (int axis = 0; axis < 3; ++axis)
        rotation.col(axis) = scale[axis] != 0.0f ? Vector3f(local.linear().col(axis) / scale[axis])
                                                 : Vector3f::Unit(axis);
    const Vector3f origin = local.translation();
    return script::BoneLocalPose {
        .origin = { origin.x(), origin.y(), origin.z() },
        .angles = { f32(rotation(2, 1)).atan2(f32(rotation(2, 2))).to_primitive(),
                    f32(-rotation(2, 0)).clamp(f32(-1.0f), f32(1.0f)).asin().to_primitive(),
                    f32(rotation(1, 0)).atan2(f32(rotation(0, 0))).to_primitive() },
    };
}

// The bone posed at that origin and those angles, keeping its scale.
Affine3f WithBoneLocalPose(const Affine3f& local, const script::BoneLocalPose& pose) {
    Affine3f posed      = Affine3f::Identity();
    posed.linear()      = BoneRotation(pose.angles) * BoneScale(local).asDiagonal();
    posed.translation() = Vector3f(pose.origin.x, pose.origin.y, pose.origin.z);
    return posed;
}

script::ScriptScene& EnsureScriptScene(SceneLayerBuildContext& context) {
    if (auto scripts = context.scene->ExtensionMut<script::ScriptScene>(); scripts.is_some())
        return **scripts;
    if (context.script_scene.is_none()) {
        context.script_scene = Some(Box<script::ScriptScene>::make(
            Some(context.layer_resources->audio_response_demand.clone())));
        if (context.layer_resources->authored_layer_names.is_some())
            (*context.script_scene)
                ->runtime()
                .SetAuthoredLayerNames(context.layer_resources->authored_layer_names->clone());
        auto layers = context.layer_resources->puppet_layers.clone();
        (*context.script_scene)
            ->runtime()
            .SetAnimationLayerResolvers(
                script::JsRuntime::AnimationLayerCreator::make(
                    [layers = layers.clone()](SceneNode*                               node,
                                              script::JsRuntime::AnimationLayerRequest request)
                        -> Option<Arc<SceneAnimationLayer>> {
                        auto layer = LookupPuppetLayer(layers, node);
                        if (layer.is_none()) return None();
                        auto id = request.animation_id.is_some()
                                      ? request.animation_id
                                      : (*layer)->AnimationIdNamed(request.animation.as_str());
                        if (id.is_none()) return None();
                        auto index = (*layer)->AddAnimationLayer(
                            PuppetLayer::AnimationLayer {
                                .id       = *id,
                                .rate     = request.rate,
                                .blend    = request.blend,
                                .visible  = request.visible,
                                .name     = request.name.clone(),
                                .additive = request.additive,
                            },
                            request.single);
                        if (index.is_none()) return None();
                        auto state = Arc<SceneAnimationLayer>::make(request.name.is_empty()
                                                                        ? request.animation.clone()
                                                                        : request.name.clone());
                        state->SetPlayback((*layer)->AnimationPlaybackAt(*index));
                        state->SetBlend(static_cast<float>(request.blend));
                        if (request.rate > 0.0) state->SetRate(static_cast<float>(request.rate));
                        state->SetVisible(request.visible);
                        (*layer)->SetRuntimeAnimationLayer(*index, state.clone());
                        (void)layers->by_state.insert(state.as_ptr().as_raw_ptr(), (*layer).clone());
                        node->RegisterAnimationLayer(state.clone());
                        return Some(rstd::move(state));
                    }),
                script::JsRuntime::AnimationLayerDestroyer::make(
                    [layers = layers.clone()](SceneNode* node, const SceneAnimationLayer& state) {
                        auto layer = LookupPuppetLayer(layers, node);
                        if (auto playback = state.Playback(); layer.is_some() && playback.is_some())
                            (void)(*layer)->RemoveAnimationLayer(**playback);
                        return node->UnregisterAnimationLayer(state);
                    }));
        (*context.script_scene)
            ->runtime()
            .SetAnimationGraphHandler(script::JsRuntime::AnimationGraphHandler::make(
                [layers = layers.clone()](const SceneAnimationLayer&             state,
                                          script::JsRuntime::AnimationGraphCall call)
                    -> script::JsRuntime::AnimationGraphReply {
                    script::JsRuntime::AnimationGraphReply reply;
                    auto owner = layers->by_state.get(rstd::addressof(state));
                    if (owner.is_none()) return reply;
                    auto&       puppet = **owner;
                    const auto  index  = puppet->IndexOfRuntimeLayer(state);
                    if (index.is_none()) return reply;
                    using Kind = script::JsRuntime::AnimationGraphCall::Kind;
                    switch (call.kind) {
                    case Kind::RequestTarget:
                        reply.ok = puppet->RequestTarget(
                            *index,
                            call.name.as_str(),
                            call.force ? RequestPolicy::Force : RequestPolicy::Queue,
                            call.number);
                        break;
                    case Kind::GetTarget: reply.text = puppet->GetTarget(*index); break;
                    case Kind::GetState: reply.text = puppet->GetState(*index); break;
                    case Kind::AvailableTargets:
                        reply.list = puppet->AvailableTargetRequests(
                            *index, call.has_name ? Some(call.name.as_str()) : None());
                        break;
                    case Kind::SetParameter:
                        reply.ok = puppet->SetBlendParameter(*index, call.name.as_str(), call.number);
                        break;
                    case Kind::GetParameter:
                        if (auto value = puppet->GetBlendParameter(*index, call.name.as_str());
                            value.is_some()) {
                            reply.ok     = true;
                            reply.number = *value;
                        }
                        break;
                    case Kind::ResetParameter:
                        reply.ok = puppet->ResetBlendParameter(*index, call.name.as_str());
                        break;
                    case Kind::ResetParameters: reply.ok = puppet->ResetBlendParameters(*index); break;
                    }
                    return reply;
                }));
        (*context.script_scene)
            ->runtime()
            .SetRootMotionHandler(script::JsRuntime::RootMotionHandler::make(
                [layers = layers.clone()](SceneNode*                           node,
                                          script::JsRuntime::RootMotionCall call)
                    -> script::JsRuntime::RootMotionReply {
                    script::JsRuntime::RootMotionReply reply;
                    auto                               puppet = LookupPuppetLayer(layers, node);
                    if (puppet.is_none()) return reply;
                    if (call.kind == script::JsRuntime::RootMotionCall::Kind::Set)
                        (*puppet)->SetRootMotion(call.enabled);
                    const auto delta  = (*puppet)->RootMotionDelta();
                    reply.enabled     = (*puppet)->RootMotionEnabled();
                    reply.translation = { delta.translation.x(), delta.translation.y(),
                                          delta.translation.z() };
                    reply.yaw_degrees = delta.yaw_degrees;
                    return reply;
                }));
        (*context.script_scene)
            ->runtime()
            .SetBoneResolvers(
                script::JsRuntime::BoneIndexResolver::make(
                    [layers = layers.clone()](SceneNode* node, ref<str> name) -> rstd::uint32_t {
                        auto           layer = LookupPuppetLayer(layers, node);
                        rstd::uint32_t index = layer.is_some() ? (*layer)->boneIndex(name) : 0;
                        if (index != 0) return index;

                        if (auto fallback =
                                FindPuppetLayerWithBone(layers, RootOf(node), name, index);
                            fallback.is_some()) {
                            (void)layers->fallback_by_node.insert(node, rstd::move(*fallback));
                            return index;
                        }
                        return 0;
                    }),
                script::JsRuntime::BoneCountResolver::make(
                    [layers = layers.clone()](SceneNode* node) -> rstd::uint32_t {
                        auto layer = LookupPuppetLayer(layers, node);
                        return layer.is_some() ? (*layer)->boneCount() : 0;
                    }),
                script::JsRuntime::BoneTransformResolver::make(
                    [layers = layers.clone()](SceneNode*     node,
                                              rstd::uint32_t index,
                                              double time) -> Option<script::BoneTransformData> {
                        auto layer = LookupPuppetLayer(layers, node);
                        if (layer.is_none()) return None();
                        auto bone = (*layer)->boneTransform(index, time);
                        if (bone.is_none()) return None();

                        node->UpdateTrans();
                        Eigen::Affine3f world         = Eigen::Affine3f::Identity();
                        world.matrix()                = node->ModelTrans().cast<float>();
                        Eigen::Matrix4f           mat = (world * *bone).matrix();
                        script::BoneTransformData data;
                        for (int col = 0; col < 4; ++col) {
                            for (int row = 0; row < 4; ++row) {
                                data.m[col * 4 + row] = mat(row, col);
                            }
                        }
                        return Some(data);
                    }),
                script::JsRuntime::BoneSetTransformResolver::make(
                    [layers = layers.clone()](SceneNode*                       node,
                                              rstd::uint32_t                   index,
                                              const script::BoneTransformData& data) {
                        auto layer = LookupPuppetLayer(layers, node);
                        if (layer.is_none()) return;

                        node->UpdateTrans();
                        Eigen::Matrix4f mat;
                        for (int col = 0; col < 4; ++col) {
                            for (int row = 0; row < 4; ++row) {
                                mat(row, col) = data.m[col * 4 + row];
                            }
                        }
                        Eigen::Affine3f world      = Eigen::Affine3f::Identity();
                        world.matrix()             = node->ModelTrans().cast<float>();
                        Eigen::Affine3f local_bone = world.inverse() * Eigen::Affine3f(mat);
                        (*layer)->setBoneTransform(index, local_bone);
                    }));
        (*context.script_scene)
            ->runtime()
            .SetBoneParentsResolver(script::JsRuntime::BoneParentsResolver::make(
                [layers = layers.clone()](SceneNode* node) -> Vec<rstd::uint32_t> {
                    auto layer = LookupPuppetLayer(layers, node);
                    if (layer.is_none()) return {};
                    return (*layer)->boneParents();
                }));
        (*context.script_scene)
            ->runtime()
            .SetBoneLocalResolvers(
                script::JsRuntime::BoneLocalGetter::make(
                    [layers = layers.clone()](SceneNode*     node,
                                              rstd::uint32_t index,
                                              double time) -> Option<script::BoneLocalPose> {
                        auto layer = LookupPuppetLayer(layers, node);
                        if (layer.is_none()) return None();
                        auto local = (*layer)->localBoneTransform(index, time);
                        if (local.is_none()) return None();
                        return Some(BoneLocalPoseOf(*local));
                    }),
                script::JsRuntime::BoneLocalSetter::make(
                    [layers = layers.clone()](SceneNode*            node,
                                              rstd::uint32_t        index,
                                              script::BoneLocalPose pose,
                                              double                time) {
                        auto layer = LookupPuppetLayer(layers, node);
                        if (layer.is_none()) return;
                        auto local = (*layer)->localBoneTransform(index, time);
                        if (local.is_none()) return;
                        (void)(*layer)->setLocalBoneTransform(
                            index, WithBoneLocalPose(*local, pose), time);
                    }));
        (*context.script_scene)
            ->runtime()
            .SetAttachmentResolvers(
                script::JsRuntime::AttachmentIndexResolver::make(
                    [layers =
                         layers.clone()](SceneNode* node, ref<str> name) -> Option<rstd::uint32_t> {
                        auto layer = LookupPuppetLayer(layers, node);
                        if (layer.is_none()) return None();
                        auto index = (*layer)->attachmentIndex(name);
                        if (index.is_none()) return None();
                        return Some(rstd::uint32_t(index->to_primitive()));
                    }),
                script::JsRuntime::AttachmentTransformResolver::make(
                    [layers = layers.clone()](SceneNode*     node,
                                              rstd::uint32_t index,
                                              double time) -> Option<script::AttachmentTransform> {
                        auto layer = LookupPuppetLayer(layers, node);
                        if (layer.is_none()) return None();
                        auto attachment = (*layer)->attachmentTransform(usize(index), time);
                        if (attachment.is_none()) return None();

                        node->UpdateTrans();
                        const Eigen::Matrix4f       model = node->ModelTrans().cast<float>();
                        const Eigen::Affine3f       world(model * attachment->matrix());
                        const Eigen::Vector3f       origin   = world.translation();
                        const Eigen::Matrix3f       rotation = world.rotation();
                        script::AttachmentTransform transform {
                            .origin = { origin.x(), origin.y(), origin.z() },
                        };
                        for (usize i {}; i < usize(9); ++i) {
                            transform.rotation[i] = rotation.data()[i.to_primitive()];
                        }
                        return Some(rstd::move(transform));
                    }));
        auto to_matrix = [](const Eigen::Matrix4f& from) {
            script::JsRuntime::BoneMatrix out {};
            for (usize i {}; i < usize(16); ++i) out[i] = from.data()[i.to_primitive()];
            return out;
        };
        auto from_matrix = [](const script::JsRuntime::BoneMatrix& from) {
            Eigen::Affine3f out = Eigen::Affine3f::Identity();
            for (usize i {}; i < usize(16); ++i) out.matrix().data()[i.to_primitive()] = from[i];
            return out;
        };
        auto layer_world = [](SceneNode* node) {
            node->UpdateTrans();
            return Eigen::Affine3f(node->ModelTrans().cast<float>());
        };
        (*context.script_scene)
            ->runtime()
            .SetBoneMatrixResolvers(
                script::JsRuntime::BoneMatrixGetter::make(
                    [layers = layers.clone(), to_matrix, layer_world](
                        SceneNode*     node,
                        rstd::uint32_t index,
                        double         time) -> Option<script::JsRuntime::BoneMatrix> {
                        auto layer = LookupPuppetLayer(layers, node);
                        if (layer.is_none()) return None();
                        auto bone = (*layer)->boneTransform(index, time);
                        if (bone.is_none()) return None();
                        return Some(to_matrix((layer_world(node) * *bone).matrix()));
                    }),
                script::JsRuntime::BoneMatrixGetter::make(
                    [layers = layers.clone(),
                     to_matrix](SceneNode*     node,
                                rstd::uint32_t index,
                                double         time) -> Option<script::JsRuntime::BoneMatrix> {
                        auto layer = LookupPuppetLayer(layers, node);
                        if (layer.is_none()) return None();
                        auto local = (*layer)->localBoneTransform(index, time);
                        if (local.is_none()) return None();
                        return Some(to_matrix(local->matrix()));
                    }),
                script::JsRuntime::BoneMatrixSetter::make(
                    [layers = layers.clone(), from_matrix, layer_world](
                        SceneNode*                    node,
                        rstd::uint32_t                index,
                        script::JsRuntime::BoneMatrix world,
                        double                        time) {
                        auto layer = LookupPuppetLayer(layers, node);
                        if (layer.is_none()) return;
                        (void)(*layer)->setBoneTransform(
                            index, layer_world(node).inverse() * from_matrix(world), time);
                    }),
                script::JsRuntime::BoneMatrixSetter::make(
                    [layers = layers.clone(), from_matrix](SceneNode*                    node,
                                                           rstd::uint32_t                index,
                                                           script::JsRuntime::BoneMatrix local,
                                                           double                        time) {
                        auto layer = LookupPuppetLayer(layers, node);
                        if (layer.is_none()) return;
                        (void)(*layer)->setLocalBoneTransform(index, from_matrix(local), time);
                    }));
        (*context.script_scene)
            ->runtime()
            .SetBonePhysicsHandler(script::JsRuntime::BonePhysicsHandler::make(
                [layers = layers.clone()](SceneNode*                        node,
                                          const script::BonePhysicsRequest& request) {
                    auto layer = LookupPuppetLayer(layers, node);
                    if (layer.is_none()) return;
                    if (request.reset) {
                        (*layer)->ResetBonePhysics(request.bone);
                        return;
                    }
                    const auto&           d = request.directional;
                    const auto&           a = request.angular;
                    const Eigen::Vector3f directional(d[usize(0)], d[usize(1)], d[usize(2)]);
                    const Eigen::Vector3f angular(a[usize(0)], a[usize(1)], a[usize(2)]);
                    (*layer)->ApplyBoneImpulse(request.bone, directional, angular);
                }));
        if (context.user_properties.is_some())
            (*context.user_properties)->iter().for_each([&](auto entry) {
                auto [entry_key, entry_value] = entry;
                auto key                      = entry_key->as_str();
                (*context.script_scene)->runtime().SetUserProperty(key, *entry_value);
            });
        for (const auto& binding : context.image_alignment_bindings) {
            InstallImageAlignmentBinding((*context.script_scene)->runtime(),
                                         binding.node,
                                         binding.alignment.as_str(),
                                         binding.setter);
        }
    }
    return **context.script_scene;
}

void SetScriptInitializationOrder(SceneLayerBuildContext& context, script::FieldScript& script,
                                  const SceneNode* node) {
    if (node == nullptr) return;
    auto order = context.script_initialization_orders.get(node->ID());
    if (order.is_none()) return;
    EnsureScriptScene(context).runtime().SetInitializationOrder(script, **order);
}

void TrackFieldScript(SceneLayerBuildContext& context, script::FieldScript* script) {
    if (script && script->initialization_deferred()) context.deferred_scripts.emplace_back(script);
    if (script && ! script->RegisteredAssets().is_empty())
        context.registered_asset_scripts.push(rstd::move(script));
}

Option<float> ScriptValueAsFloat(const script::ScriptValue& value) {
    if (auto* p = (value.is_Scalar() ? &value.as_Scalar().value : nullptr))
        return Some(static_cast<float>(p->v));
    if (auto* p = (value.is_Bool() ? &value.as_Bool().value : nullptr))
        return Some(p->v ? 1.0f : 0.0f);
    if (auto* p = (value.is_Vec2() ? &value.as_Vec2().value : nullptr))
        return Some(static_cast<float>(p->x));
    if (auto* p = (value.is_Vec3() ? &value.as_Vec3().value : nullptr))
        return Some(static_cast<float>(p->x));
    return None();
}

void WirePuppetAnimationScripts(SceneLayerBuildContext& context, SceneNode* node,
                                Arc<PuppetLayer>                     puppet,
                                slice<wpscene::PuppetAnimationLayer> layers) {
    if (! node) return;
    Vec<Arc<SceneAnimationLayer>> states;
    for (usize index {}; index < layers.len(); ++index) {
        const auto& layer = layers[index];
        auto        state = Arc<SceneAnimationLayer>::make(layer.playback.name.clone());
        state->SetPlayback(puppet->AnimationPlaybackAt(index));
        state->SetBlend(static_cast<float>(layer.playback.blend));
        if (layer.playback.rate > 0.0) state->SetRate(static_cast<float>(layer.playback.rate));
        state->SetVisible(layer.playback.visible);
        puppet->SetRuntimeAnimationLayer(index, state.clone());
        (void)context.layer_resources->puppet_layers->by_state.insert(state.as_ptr().as_raw_ptr(),
                                                                 puppet.clone());
        auto bindings = BuildAnimationBindingScope(layer.field_bindings);
        for (const auto& binding : layer.field_bindings.Entries()) {
            if (binding.animation.is_none()) continue;
            auto track = bindings.Resolve(binding);
            if (track.is_none()) continue;
            node->RegisterAnimation(track->playback.clone());
            state->RegisterFieldAnimation(binding.field.clone(), rstd::move(*track));
        }
        node->RegisterAnimationLayer(state.clone());
        states.push(rstd::move(state));
    }
    for (usize index {}; index < layers.len(); ++index) {
        const auto& layer = layers[index];
        auto        state = states[index].clone();
        for (const auto& spec : layer.field_bindings.Entries()) {
            if (spec.script.is_none()) continue;
            if (spec.field != "visible"_str && spec.field != "blend"_str &&
                spec.field != "rate"_str)
                continue;
            auto                                track = state->FieldAnimation(spec.field.as_str());
            Option<Arc<SceneAnimationPlayback>> playback;
            if (track.is_some())
                playback = Some(track->playback.clone());
            else if (spec.field == "visible"_str)
                playback = state->Playback();
            const auto& source  = *spec.script;
            auto&       scripts = EnsureScriptScene(context);
            auto*       field   = scripts.runtime().MakeFieldScript(
                source.source.as_str(),
                utils::genSha1(rstd::as_bytes(source.source.as_str().as_bytes())).as_str(),
                spec.field == "visible"_str ? script::FieldKind::Bool : script::FieldKind::Scalar,
                spec.ScriptProperties(),
                source.initial_value,
                script::ScriptBindingContext::ForAnimationLayer(
                    node, spec.field.as_str(), state.clone(), rstd::move(playback)),
                context.script_initialization);
            if (! field) continue;
            SetScriptInitializationOrder(context, *field, node);
            TrackFieldScript(context, field);
            scripts.AddActuator({ field,
                                  [state = state.clone(),
                                   name  = spec.field.clone()](const script::ScriptValue& value) {
                                      if (auto result = ScriptValueAsFloat(value);
                                          result.is_some()) {
                                          if (name == "visible"_str)
                                              state->SetVisible(*result >= 0.5f);
                                          else if (name == "blend"_str)
                                              state->SetBlend(*result);
                                          else if (name == "rate"_str)
                                              state->SetRate(*result);
                                      }
                                  } });
        }
    }
}

Option<array<float, 2>> ScriptValueAsVec2(const script::ScriptValue& value) {
    auto* vector = (value.is_Vec2() ? &value.as_Vec2().value : nullptr);
    if (vector == nullptr) return None();
    return Some(array<float, 2> {
        static_cast<float>(vector->x),
        static_cast<float>(vector->y),
    });
}

Option<Vector3f> ScriptValueAsVec3(const script::ScriptValue& value, const Vector3f& current) {
    Vector3f next = current;
    if (auto* p = (value.is_Vec3() ? &value.as_Vec3().value : nullptr)) {
        next = Vector3f { static_cast<float>(p->x),
                          static_cast<float>(p->y),
                          static_cast<float>(p->z) };
    } else if (auto* p = (value.is_Vec2() ? &value.as_Vec2().value : nullptr)) {
        next = Vector3f { static_cast<float>(p->x), static_cast<float>(p->y), current.z() };
    } else if (auto* p = (value.is_Scalar() ? &value.as_Scalar().value : nullptr)) {
        next.x() = static_cast<float>(p->v);
    } else
        return None();
    return Some(next);
}

Json ScriptInitialValueForField(ref<str> field, const Json& value) {
    if (field != "angles"_str) return value.clone();

    constexpr float kRadToDeg = 180.0f / f32::consts::PI.to_primitive();
    if (value.is_null()) return Json::Null();
    if (value.is_number()) {
        auto number = value.as_f64();
        return number.is_some() && number->to_primitive() >= f32::MIN.to_primitive() &&
                       number->to_primitive() <= f32::MAX.to_primitive()
                   ? rstd::into<Json>(f32(static_cast<float>(number->to_primitive()) * kRadToDeg))
                   : Json::Null();
    }

    if (value.is_object()) {
        auto out = value.clone();
        for (auto axis : rstd::array<ref<str>, 3> { "x"_str, "y"_str, "z"_str }) {
            auto member = out.get_mut(axis);
            if (member.is_none()) continue;
            auto number = (*member)->as_f64();
            if (number.is_some() && number->to_primitive() >= f32::MIN.to_primitive() &&
                number->to_primitive() <= f32::MAX.to_primitive()) {
                **member =
                    rstd::into<Json>(f32(static_cast<float>(number->to_primitive()) * kRadToDeg));
            }
        }
        return out;
    }

    Vec<float> values;
    if (owe::GetJsonValue(value, values) && ! values.is_empty()) {
        for (auto& axis : values) axis *= kRadToDeg;
        auto out = rstd::json::Array::make();
        for (float axis : values) out.push(rstd::into<Json>(f32(axis)));
        return Json::Array(rstd::move(out));
    }

    return value.clone();
}

} // namespace owe

namespace owe
{

void WireFieldScripts(SceneLayerBuildContext& context, const Arc<SceneNode>& node_sp,
                      const wpscene::FieldBindings&                             fb,
                      Option<Arc<dyn<FnMut<void(const script::ScriptValue&)>>>> origin_apply,
                      Option<Arc<dyn<FnMut<void(const script::ScriptValue&)>>>> scale_apply) {
    SceneNode* node = node_sp.as_ptr();

    auto parallax_binding = fb.Get("parallaxDepth"_str);
    if (parallax_binding.is_some() && (**parallax_binding).user.is_some() && node->ID() != i32() &&
        ! context.parallax_depth_user_binding_ids.contains(node->ID())) {
        context.parallax_depth_user_binding_ids.insert(node->ID());
        auto state = context.layer_resources->uniform_state.clone();
        context.scene->RegisterUserPropertyBinding(
            (**parallax_binding).user->clone(),
            Box<dyn<FnMut<void(ref<Json>)>>>::make(
                [state = state.clone(), object_id = node->ID()](ref<Json> property) mutable {
                    (void)state->ApplyObjectParallaxDepth(object_id, *property);
                }),
            context.scene->RegisterNode(*node));
    }
    auto& ss = EnsureScriptScene(context);
    auto& rt = ss.runtime();

    for (const auto& binding : fb.Entries()) {
        if (binding.script.is_none()) continue;
        const auto&                 sb    = *binding.script;
        auto                        field = binding.field.as_str();
        script::NodeTransformTarget tgt   = script::NodeTransformTarget::Translate;
        script::FieldKind           kind;
        bool                        has_actuator = true;
        bool                        is_alpha     = false;
        bool                        is_color     = false;
        bool                        is_volume    = false;
        bool                        is_parallax  = false;
        if (field == "origin"_str) {
            tgt  = script::NodeTransformTarget::Translate;
            kind = script::FieldKind::Vec3;
        } else if (field == "scale"_str) {
            tgt  = script::NodeTransformTarget::Scale;
            kind = script::FieldKind::Vec3;
        } else if (field == "angles"_str) {
            tgt  = script::NodeTransformTarget::Rotation;
            kind = script::FieldKind::Vec3;
        } else if (field == "visible"_str) {
            kind = script::FieldKind::Bool;
        } else if (field == "alpha"_str) {
            kind     = script::FieldKind::Scalar;
            is_alpha = true;
        } else if (field == "color"_str) {
            kind     = script::FieldKind::Vec3;
            is_color = true;
        } else if (field == "volume"_str) {
            kind      = script::FieldKind::Scalar;
            is_volume = true;
        } else if (field == "parallaxDepth"_str) {
            kind        = script::FieldKind::Vec2;
            is_parallax = true;
        } else {
            // text/rate/intensity/... are wired elsewhere or not yet supported.
            continue;
        }
        auto sha           = utils::genSha1(rstd::as_bytes(sb.source.as_str().as_bytes()));
        auto initial_value = ScriptInitialValueForField(field, sb.initial_value);
        Option<Arc<SceneAnimationPlayback>> animation;
        if (binding.animation.is_some())
            animation = Some(ResolveAnimationTrack(context, binding).playback.clone());
        auto* fs = rt.MakeFieldScript(sb.source.as_str(),
                                      sha.as_str(),
                                      kind,
                                      binding.ScriptProperties(),
                                      initial_value,
                                      script::ScriptBindingContext::ForLayer(
                                          node, binding.field.as_str(), rstd::move(animation)),
                                      context.script_initialization);
        if (! fs) continue;
        SetScriptInitializationOrder(context, *fs, node);
        TrackFieldScript(context, fs);
        if (! has_actuator) continue;
        if (field == "visible"_str) {
            // What the script returns shows or hides the node. Only a change of the returned value
            // does: a script that returns the value it is given doesn't undo another script's
            // `layer.visible = ...`.
            ss.AddActuator(
                { fs,
                  [scene = context.scene, node, last = sb.initial_value.as_bool().unwrap_or(true)](
                      const script::ScriptValue& value) mutable {
                      auto shown = ScriptValueAsFloat(value);
                      if (! shown) return;
                      const bool visible = *shown != 0.0f;
                      if (visible == last) return;
                      last = visible;
                      scene->SetNodeVisible(*node, visible);
                  } });
            continue;
        }
        if (is_alpha)
            ss.AddActuator({ fs, script::MakeNodeAlphaApply(node_sp.clone()) });
        else if (is_color)
            ss.AddActuator({ fs, script::MakeNodeColorApply(node_sp.clone()) });
        else if (is_volume)
            ss.AddActuator({ fs, script::MakeNodeVolumeApply(node_sp.clone()) });
        else if (is_parallax) {
            auto state = context.layer_resources->uniform_state.clone();
            ss.AddActuator({ fs,
                             [state     = state.clone(),
                              object_id = node->ID()](const script::ScriptValue& value) mutable {
                                 auto depth = ScriptValueAsVec2(value);
                                 if (depth.is_some())
                                     (void)state->SetObjectParallaxDepth(object_id, *depth);
                             } });
        } else if (field == "origin"_str && origin_apply)
            ss.AddActuator({ fs, [apply = origin_apply->clone()](const script::ScriptValue& value) {
                                apply->operator()(value);
                            } });
        else if (field == "scale"_str && scale_apply)
            ss.AddActuator({ fs, [apply = scale_apply->clone()](const script::ScriptValue& value) {
                                apply->operator()(value);
                            } });
        else
            ss.AddActuator({ fs, script::MakeNodeTransformApply(node_sp.clone(), tgt) });
    }
}

// An effect's `visible` can be driven by a script, the same way a layer's
// can. The effect is already registered with the scene, so the actuator
// only has to flip its runtime visibility; the render graph rebuild is
// handled by Scene::SetImageEffectRuntimeVisible.
void WireImageEffectVisibilityScript(SceneLayerBuildContext& context, SceneNode* node,
                                     const wpscene::ImageEffect& effect, SceneEffectId effect_id) {
    const auto* binding = effect.visible_binding();
    if (binding == nullptr || binding->script.is_none() || ! effect_id.Valid()) return;
    const auto& sb = *binding->script;

    auto& ss  = EnsureScriptScene(context);
    auto& rt  = ss.runtime();
    auto  sha = utils::genSha1(rstd::as_bytes(sb.source.as_str().as_bytes()));
    Option<Arc<SceneAnimationPlayback>> animation;
    if (binding->animation.is_some()) {
        auto track = ResolveAnimationTrack(context, *binding);
        node->RegisterAnimation(track.playback.clone());
        animation = Some(rstd::move(track.playback));
    }
    auto* fs =
        rt.MakeFieldScript(sb.source.as_str(),
                           sha.as_str(),
                           script::FieldKind::Bool,
                           binding->ScriptProperties(),
                           sb.initial_value,
                           script::ScriptBindingContext::ForEffect(
                               node, { .id = effect_id }, "visible"_str, rstd::move(animation)),
                           context.script_initialization);
    if (! fs) return;
    SetScriptInitializationOrder(context, *fs, node);
    TrackFieldScript(context, fs);

    auto* scene = context.scene;
    ss.AddActuator({ fs, [scene, effect_id](const script::ScriptValue& value) {
                        auto flag = ScriptValueAsFloat(value);
                        if (! flag) return;
                        (void)scene->SetImageEffectRuntimeVisible({ .id = effect_id },
                                                                  *flag >= 0.5f);
                    } });
}

void WireGeneralFieldScripts(SceneLayerBuildContext& context, const wpscene::FieldBindings& fb) {
    auto& ss = EnsureScriptScene(context);
    auto& rt = ss.runtime();

    for (const auto& binding : fb.Entries()) {
        if (binding.script.is_none()) continue;
        const auto&       sb    = *binding.script;
        auto              field = binding.field.as_str();
        script::FieldKind kind  = script::FieldKind::Scalar;
        if (field == "camerashake"_str) {
            kind = script::FieldKind::Bool;
        } else if (field == "ambientcolor"_str || field == "skylightcolor"_str) {
            kind = script::FieldKind::Vec3;
        } else if (field != "fov"_str && field != "camerashakeamplitude"_str &&
                   field != "camerashakespeed"_str && field != "camerashakeroughness"_str) {
            continue;
        }

        auto sha = utils::genSha1(rstd::as_bytes(sb.source.as_str().as_bytes()));
        Option<Arc<SceneAnimationPlayback>> animation;
        if (binding.animation.is_some()) {
            auto track = ResolveAnimationTrack(context, binding);
            if (context.global_camera_node.is_some())
                (**context.global_camera_node).RegisterAnimation(track.playback.clone());
            animation = Some(rstd::move(track.playback));
        }
        auto* fs = rt.MakeFieldScript(sb.source.as_str(),
                                      sha.as_str(),
                                      kind,
                                      binding.ScriptProperties(),
                                      sb.initial_value,
                                      script::ScriptBindingContext::ForLayer(
                                          nullptr, binding.field.as_str(), rstd::move(animation)),
                                      context.script_initialization);
        if (! fs) continue;
        TrackFieldScript(context, fs);

        auto  state      = context.layer_resources->uniform_state.clone();
        auto  field_name = binding.field.clone();
        auto* scene      = context.scene;
        ss.AddActuator(
            { fs,
              [state = state.clone(), scene, field_name = rstd::move(field_name)](
                  const script::ScriptValue& value) mutable {
                  if (field_name == "ambientcolor"_str || field_name == "skylightcolor"_str) {
                      const auto current = field_name == "ambientcolor"_str
                                               ? state->AmbientColor()
                                               : state->SkylightColor();
                      auto       color   = ScriptValueAsVec3(value, Vector3f(current.data()));
                      if (color.is_none() || ! color->allFinite()) return;
                      const array<float, 3> result { color->x(), color->y(), color->z() };
                      if (field_name == "ambientcolor"_str)
                          state->SetAmbientColor(result);
                      else
                          state->SetSkylightColor(result);
                      return;
                  }
                  auto scalar = ScriptValueAsFloat(value);
                  if (! scalar) return;
                  if (field_name == "fov"_str) {
                      auto camera = scene->CameraHandle("global_perspective"_str);
                      if (camera.is_some() && f32(*scalar).is_finite() && *scalar > 0.0f &&
                          *scalar < 180.0f && (**camera).Fov() != *scalar) {
                          (**camera).SetFov(*scalar);
                          (**camera).Update();
                          scene->UpdateLinkedCamera("global_perspective"_str);
                      }
                      return;
                  }
                  auto& shake = state->CameraShake();
                  if (field_name == "camerashake"_str)
                      shake.enable = *scalar >= 0.5f;
                  else if (field_name == "camerashakeamplitude"_str)
                      shake.amplitude = *scalar;
                  else if (field_name == "camerashakespeed"_str)
                      shake.speed = *scalar;
                  else if (field_name == "camerashakeroughness"_str)
                      shake.roughness = *scalar;
              } });
    }
}

void WireCameraFieldScripts(SceneLayerBuildContext& context, const Arc<SceneNode>& node_sp,
                            const Arc<SceneCamera>& camera, const Arc<SceneCameraPath>& camera_path,
                            const wpscene::FieldBindings& fb, const Vector3f& translate_bias,
                            const Vector3f& rotation_bias) {
    SceneNode* node = node_sp.as_ptr();
    auto&      ss   = EnsureScriptScene(context);
    auto&      rt   = ss.runtime();

    for (const auto& binding : fb.Entries()) {
        if (binding.script.is_none()) continue;
        const auto&       sb    = *binding.script;
        auto              field = binding.field.as_str();
        script::FieldKind kind  = script::FieldKind::Vec3;
        if (field == "visible"_str) {
            kind = script::FieldKind::Bool;
        } else if (field != "origin"_str && field != "angles"_str) {
            continue;
        }

        auto  sha           = utils::genSha1(rstd::as_bytes(sb.source.as_str().as_bytes()));
        auto  initial_value = ScriptInitialValueForField(field, sb.initial_value);
        auto* fs            = rt.MakeFieldScript(
            sb.source.as_str(),
            sha.as_str(),
            kind,
            binding.ScriptProperties(),
            initial_value,
            script::ScriptBindingContext::ForLayer(
                node, binding.field.as_str(), node->FieldAnimation(binding.field.as_str())),
            context.script_initialization);
        if (! fs) continue;
        SetScriptInitializationOrder(context, *fs, node);
        TrackFieldScript(context, fs);

        if (field == "visible"_str) {
            auto path = camera_path.clone();
            ss.AddActuator({ fs, [node, path = rstd::move(path)](const script::ScriptValue& value) {
                                if (! value.is_Bool()) return;
                                const bool visible = value.as_Bool().value.v;
                                node->SetVisible(visible);
                                path->SetEnabled(visible);
                            } });
        } else if (field == "origin"_str) {
            auto path         = camera_path.clone();
            auto camera_owner = camera.clone();
            ss.AddActuator(
                { fs,
                  [node, camera_owner = camera_owner.clone(), path = path.clone(), translate_bias](
                      const script::ScriptValue& value) {
                      Vector3f current = path->origin_base;
                      auto     next    = ScriptValueAsVec3(value, current);
                      if (next) {
                          path->origin_base = *next;
                          node->SetTranslate(translate_bias + *next);
                          camera_owner->Update();
                      }
                  } });
        } else if (field == "angles"_str) {
            auto path         = camera_path.clone();
            auto camera_owner = camera.clone();
            ss.AddActuator(
                { fs,
                  [node, camera_owner = camera_owner.clone(), path = path.clone(), rotation_bias](
                      const script::ScriptValue& value) {
                      constexpr float kRadToDeg = 180.0f / f32::consts::PI.to_primitive();
                      constexpr float kDegToRad = f32::consts::PI.to_primitive() / 180.0f;
                      Vector3f        current   = path->rotation_base;
                      current *= kRadToDeg;
                      auto next = ScriptValueAsVec3(value, current);
                      if (next) {
                          path->rotation_base = *next * kDegToRad;
                          node->SetRotation(rotation_bias + *next * kDegToRad);
                          camera_owner->Update();
                      }
                  } });
        }
    }
}

} // namespace owe
