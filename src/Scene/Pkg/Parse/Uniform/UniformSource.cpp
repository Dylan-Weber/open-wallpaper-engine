module;

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstring>

module wescene.pkg.parse;
import eigen;
import owe.scene_audio_response;
import rstd;
import wescene.scene;
import wescene.pkg.spec_names;
import wescene.utils;

using namespace Eigen;
using namespace rstd::prelude;
using namespace rstd::literals;
using rstd::sync::Arc;

namespace owe
{

namespace
{

template<typename T>
struct ArcUniformBindingLease {
    Arc<T> state;

    void KeepAlive() const {}
};

template<typename T>
auto MakeArcUniformBindingLease(const Arc<T>& state) -> Option<Box<dyn<UniformBindingLease>>> {
    return Some(
        Box<dyn<UniformBindingLease>>::make(ArcUniformBindingLease<T> { .state = state.clone() }));
}

auto UserScalar(const Json& property) -> Option<float> {
    const auto& value = SceneUserPropertyPayload(property);
    if (auto number = value.as_f64(); number.is_some()) {
        return Some(static_cast<float>(number->to_primitive()));
    }
    if (auto boolean = value.as_bool(); boolean.is_some()) return Some(*boolean ? 1.0f : 0.0f);
    if (auto string = value.as_str(); string.is_some()) {
        return ParseJsonFloat(*string).ok();
    }
    return None();
}

class UniformWriter {
public:
    explicit UniformWriter(mut_ref<dyn<UniformValueSink>> sink): m_sink(sink) {}

    template<typename Output>
    bool Wants(Output output) {
        return m_sink->Wants(ToUniformOutput(output));
    }
    bool Wants(UniformOutputId output) { return m_sink->Wants(output); }

    template<typename Output, typename Value>
    void Write(Output output, const Value& value) {
        Write(ToUniformOutput(output), value);
    }

    template<typename Value>
    void Write(UniformOutputId output, const Value& value) {
        auto uniform = UniformValue(value);
        WriteView(output, uniform.View());
    }

    void Write(UniformOutputId output, const UniformValue& value) {
        WriteView(output, value.View());
    }

    void WriteView(UniformOutputId output, UniformValueView value) {
        if (m_failed || ! m_sink->Wants(output)) return;
        auto result = m_sink->Write(output, value);
        if (result.is_err()) {
            m_error  = rstd::move(result).unwrap_err_unchecked().message;
            m_failed = true;
        }
    }

    auto Finish() -> Result<empty, UniformError> {
        if (m_failed) return Err(UniformError { .message = rstd::move(m_error) });
        return Ok(empty {});
    }

private:
    mut_ref<dyn<UniformValueSink>> m_sink;
    String                         m_error;
    bool                           m_failed { false };
};

template<typename Output>
auto Bind(mut_ref<dyn<UniformBindingSink>> sink, Output output, ref<str> name,
          UniformValueShape shape) -> Result<empty, UniformError> {
    auto result = sink->Bind(ToUniformOutput(output), name, shape);
    if (result.is_err()) return Err(rstd::move(result).unwrap_err_unchecked());
    return Ok(empty {});
}

auto Bind(mut_ref<dyn<UniformBindingSink>> sink, UniformOutputId output, ref<str> name,
          UniformValueShape shape) -> Result<empty, UniformError> {
    auto result = sink->Bind(output, name, shape);
    if (result.is_err()) return Err(rstd::move(result).unwrap_err_unchecked());
    return Ok(empty {});
}

auto BindGlobalProducer(mut_ref<dyn<UniformBindingSink>> sink, GlobalUniformProducer producer)
    -> Result<empty, UniformError> {
    for (const auto& field : GlobalUniformFields()) {
        if (field.producer != producer) continue;
        auto result = Bind(sink, field.output, field.name, field.shape);
        if (result.is_err()) return result;
        if (! field.alias.is_empty()) {
            result = Bind(sink, field.output, field.alias, field.shape);
            if (result.is_err()) return result;
        }
    }
    return Ok(empty {});
}

template<typename Output>
struct BindingEntry {
    Output            output;
    ref<str>          name;
    UniformValueShape shape;
};

template<typename Output, rstd::size_t N>
auto BindEntries(mut_ref<dyn<UniformBindingSink>>      sink,
                 const array<BindingEntry<Output>, N>& entries) -> Result<empty, UniformError> {
    for (const auto& entry : entries) {
        auto result = Bind(sink, entry.output, entry.name, entry.shape);
        if (result.is_err()) return result;
    }
    return Ok(empty {});
}

// A layer scaled to no area (the sky's gradient layer is 0 x 0) still makes its composite: the
// matrices an effect pass reads take its collapsed axes as scale 1, or they would be singular.
Matrix4d RestoreCollapsedAxes(Matrix4d matrix) {
    for (int column = 0; column < 3; ++column) {
        if (f64(matrix.col(column).head<3>().norm()).to_primitive() < 1e-4)
            matrix.col(column).head<3>() = Vector3d::Unit(column);
    }
    return matrix;
}

} // namespace

void UniformNodeConfigDraft::SetParallaxContract(wpscene::ParallaxDepthBinding binding, i32 owner,
                                                 bool propagate_to_children) {
    object_id                      = owner;
    parallax                       = rstd::move(binding);
    propagate_parallax_to_children = propagate_to_children;
}

void UniformCameraResolver::Add(String name, Arc<SceneCamera> camera) {
    (void)m_local_cameras.insert(rstd::move(name), rstd::move(camera));
}

auto UniformCameraResolver::Active() const -> mut_ref<SceneCamera> {
    if (m_cameras.is_some()) {
        auto name = (*m_cameras)->ActiveName();
        if (name.is_some()) {
            auto active = (*m_cameras)->CameraMut(*name);
            if (active.is_some()) return *active;
        }
    }
    return m_active_camera.deref_mut();
}

auto UniformCameraResolver::Resolve(const SceneNode& node) const -> Option<mut_ref<SceneCamera>> {
    auto name = node.Camera();
    if (name.is_empty()) {
        if (! node.Perspective()) return Some(Active());
        name = "global_perspective"_str;
    }
    auto local = m_local_cameras.get(name);
    if (local.is_some()) return Some((**local).deref_mut());
    return m_cameras.is_some() ? (*m_cameras)->CameraMut(name) : None();
}

void UniformSceneState::SetNodeState(SceneNodeId id, Arc<UniformNodeState> state) {
    RegisterNodeParallaxContract(*state->node, state->object_id, state->parallax);
    (void)m_nodes_by_address.insert(rstd::addressof(*state->node), state.clone());
    if (state->object_id != i32()) {
        if (auto current = m_object_parallax_depths.get(state->object_id); current.is_some()) {
            state->parallax.depth    = { (**current)[usize()], (**current)[usize(1)] };
            state->parallax.authored = true;
        }
        auto owners = m_nodes_by_object.get_mut(state->object_id);
        if (owners.is_none()) {
            (void)m_nodes_by_object.insert(state->object_id, Vec<Arc<UniformNodeState>>::make());
            owners = m_nodes_by_object.get_mut(state->object_id);
        }
        (*owners)->push(state.clone());
    } else if (auto current = m_node_parallax_depths.get(state->node.as_ptr()); current.is_some()) {
        state->parallax.depth    = { (**current)[usize()], (**current)[usize(1)] };
        state->parallax.authored = true;
    }
    (void)m_nodes.insert(Key(id), rstd::move(state));
}

void UniformSceneState::RegisterNodeParallaxContract(const SceneNode& node, i32 object_id,
                                                     const wpscene::ParallaxDepthBinding& binding) {
    auto previous = m_parallax_owners.get(rstd::addressof(node));
    if (previous.is_none() || **previous != object_id) {
        if (previous.is_some()) RemoveNodeParallaxContract(node);
        if (object_id != i32()) {
            auto count = m_parallax_owner_counts.get_mut(object_id);
            if (count.is_none())
                (void)m_parallax_owner_counts.insert(object_id, usize(1));
            else
                ++**count;
        }
    }
    (void)m_parallax_owners.insert(rstd::addressof(node), object_id);
    if (! binding.authored) return;
    const auto& depth = binding.depth;
    if (object_id != i32()) {
        if (! m_object_parallax_depths.contains_key(object_id))
            (void)m_object_parallax_depths.insert(object_id, depth);
        return;
    }
    if (! m_node_parallax_depths.contains_key(rstd::addressof(node)))
        (void)m_node_parallax_depths.insert(rstd::addressof(node), depth);
}

void UniformSceneState::RemoveNodeParallaxContract(const SceneNode& node) {
    auto owner = m_parallax_owners.remove(rstd::addressof(node));
    (void)m_node_parallax_depths.remove(rstd::addressof(node));
    if (owner.is_none() || *owner == i32()) return;
    auto count = m_parallax_owner_counts.get_mut(*owner);
    if (count.is_none()) return;
    if (**count > usize(1)) {
        --**count;
        return;
    }
    (void)m_parallax_owner_counts.remove(*owner);
    (void)m_object_parallax_depths.remove(*owner);
}

bool UniformSceneState::RemoveNodeState(SceneNodeId id) {
    auto state = m_nodes.remove(Key(id));
    if (state.is_none()) return false;
    auto* node    = (*state)->node.as_ptr().as_raw_ptr();
    auto  current = m_nodes_by_address.get(node);
    if (current.is_some() && (**current).as_ptr() == (*state).as_ptr()) {
        (void)m_nodes_by_address.remove(node);
        RemoveNodeParallaxContract(*node);
    }
    if ((*state)->object_id != i32()) {
        auto states = m_nodes_by_object.get_mut((*state)->object_id);
        if (states.is_some()) {
            (*states)->retain([&](const Arc<UniformNodeState>& item) {
                return item.as_ptr() != (*state).as_ptr();
            });
            if ((*states)->is_empty()) (void)m_nodes_by_object.remove((*state)->object_id);
        }
    }
    return true;
}

bool UniformSceneState::SetEffectProjectionSize(SceneNodeId id, array<float, 2> size) {
    auto found = m_nodes.get_mut(Key(id));
    if (found.is_none()) return false;
    (**found)->effect_projection_size = size;
    return true;
}

bool UniformSceneState::SetObjectParallaxDepth(i32 object_id, array<float, 2> depth) {
    if (auto current = m_object_parallax_depths.get_mut(object_id); current.is_some()) {
        **current = depth;
    } else {
        (void)m_object_parallax_depths.insert(object_id, depth);
    }
    auto states = m_nodes_by_object.get_mut(object_id);
    if (states.is_none()) return true;

    // A logical layer may own a world node, private effect writers, and a detached final writer.
    // Updating the owner group atomically keeps every pass on the same depth revision.
    for (usize index {}; index < (*states)->len(); ++index) {
        (**states)[index]->parallax.depth    = { depth[usize()], depth[usize(1)] };
        (**states)[index]->parallax.authored = true;
    }
    return true;
}

bool UniformSceneState::SetNodeParallaxDepth(const SceneNode& node, array<float, 2> depth) {
    auto owner = m_parallax_owners.get(rstd::addressof(node));
    if (owner.is_some() && **owner != i32()) return SetObjectParallaxDepth(**owner, depth);

    if (auto current = m_node_parallax_depths.get_mut(rstd::addressof(node)); current.is_some()) {
        **current = depth;
    } else {
        (void)m_node_parallax_depths.insert(rstd::addressof(node), depth);
    }
    auto state = m_nodes_by_address.get(rstd::addressof(node));
    if (state.is_some()) {
        (**state)->parallax.depth    = { depth[usize()], depth[usize(1)] };
        (**state)->parallax.authored = true;
    }
    return owner.is_some() || state.is_some();
}

bool UniformSceneState::ApplyObjectParallaxDepth(i32 object_id, const Json& property) {
    const auto&     value = SceneUserPropertyPayload(property);
    array<float, 2> depth {};
    // A slider (a number, or a string of one number) sets both components; reading it as a pair would log "Wrong size
    // of the array" for the string and give a number the pair (n, 0)
    bool pair = value.as_array().is_some();
    if (auto text = value.as_str(); text.is_some()) {
        auto bytes = text->as_bytes();
        for (usize index {}; index < bytes.len(); ++index)
            if (bytes[index] == u8(32) || bytes[index] == u8(9)) pair = true;
    }
    if (pair && owe::GetJsonValue(value, depth)) return SetObjectParallaxDepth(object_id, depth);

    auto scalar = UserScalar(property);
    if (scalar.is_none()) return false;
    return SetObjectParallaxDepth(object_id, { *scalar, *scalar });
}

auto UniformSceneState::NodeParallaxDepth(const SceneNode& node) const -> Option<array<float, 2>> {
    auto owner = m_parallax_owners.get(rstd::addressof(node));
    if (owner.is_some() && **owner != i32()) {
        auto depth = m_object_parallax_depths.get(**owner);
        if (depth.is_some()) return Some((*depth)->clone());
    }
    auto depth = m_node_parallax_depths.get(rstd::addressof(node));
    if (depth.is_some()) return Some(array<float, 2> { (**depth)[usize()], (**depth)[usize(1)] });
    auto state = m_nodes_by_address.get(rstd::addressof(node));
    return state.is_some() ? Some((**state)->parallax.depth) : None();
}

auto UniformSceneState::FindNodeState(const SceneNode* node) const -> const UniformNodeState* {
    if (node == nullptr) return nullptr;
    auto found = m_nodes_by_address.get(node);
    if (found.is_none()) return nullptr;
    return rstd::addressof(***found);
}

void UniformSceneState::SetPointerInput(double x, double y) {
    m_pointer_input = { static_cast<float>(x), static_cast<float>(y) };
}

void UniformSceneState::SetAudioSpectrum(const scene_audio::Buffers& buffers) {
    m_inputs.audio = buffers;
}

auto UniformSceneState::LogicalParallaxState(const UniformNodeState& state) const
    -> const UniformNodeState* {
    const UniformNodeState* current = rstd::addressof(state);
    if (state.effect_projection_node.is_some()) {
        if (auto* found = FindNodeState(rstd::addressof(**state.effect_projection_node));
            found != nullptr) {
            current = found;
        }
    } else if (state.object_id != i32()) {
        auto group = m_nodes_by_object.get(state.object_id);
        if (group.is_some()) {
            for (usize index {}; index < (*group)->len(); ++index) {
                const auto& candidate = (**group)[index];
                // Inactive effects can have no camera yet, but their origin is not the layer's.
                if (candidate->effect_projection_node.is_none() &&
                    candidate->node->Camera().is_empty()) {
                    current = rstd::addressof(*candidate);
                    break;
                }
            }
        }
    }
    // Effect toggles change camera routing, not the implicit origin of a composed surface.
    bool inherit_origin =
        ! current->parallax.authored && current->node->HasLayer() && ! current->node->Perspective();
    const UniformNodeState* cursor    = current;
    auto                    remaining = m_nodes.len();
    while (remaining != usize()) {
        auto* parent = ParentParallaxState(*cursor);
        if (parent == nullptr) break;
        --remaining;
        if (! parent->propagate_parallax_to_children) break;
        cursor = parent;
        if (parent->parallax.authored) {
            current        = parent;
            inherit_origin = false;
        } else if (inherit_origin) {
            if (parent->node->Perspective()) {
                inherit_origin = false;
            } else if (! parent->node->HasLayer()) {
                current        = parent;
                inherit_origin = false;
            }
        }
    }
    return current;
}

auto UniformSceneState::ParentParallaxState(const UniformNodeState& current) const
    -> const UniformNodeState* {
    for (auto* parent = current.node->Parent(); parent != nullptr; parent = parent->Parent()) {
        if (auto* found = FindNodeState(parent); found != nullptr) return found;
    }
    return nullptr;
}

auto UniformSceneState::ComputeParallaxOffset(const UniformNodeState& state,
                                              const SceneCamera&      camera,
                                              SceneRenderViewKind view) const -> array<float, 2> {
    const auto* source = LogicalParallaxState(state);

    array<float, 2> depth_values;
    if (source->parallax.authored) {
        depth_values = source->parallax.depth;
        if (wpscene::IsZeroParallaxDepth(depth_values)) return { 0.0f, 0.0f };
    } else if (m_orthographic_implicit_parallax) {
        depth_values = wpscene::kImplicitOrthographicParallaxDepth;
    } else {
        return { 0.0f, 0.0f };
    }

    source->node->UpdateTrans();
    const Vector3f node_position = source->node->ModelTrans().block<3, 1>(0, 3).cast<float>();
    const Vector2f depth { depth_values[usize(0)], depth_values[usize(1)] };
    const auto     ortho_values = Ortho();
    const Vector2f ortho { ortho_values[usize(0)], ortho_values[usize(1)] };
    // the parallax follows the pointer only as far as the window's edge (camera-parallax); shaders
    // see it outside
    const Vector2f pointer =
        Vector2f(Inputs().pointer.data()).cwiseMax(Vector2f::Zero()).cwiseMin(Vector2f::Ones());
    const Vector2f pointer_offset  = Scaling(1.0f, -1.0f) * (Vector2f { 0.5f, 0.5f } - pointer);
    const Vector2f mouse           = pointer_offset.cwiseProduct(ortho) * MouseParallaxInfluence();
    const Vector3f camera_position = camera.GetPosition(view).cast<float>();
    const Vector2f offset =
        (node_position.head<2>() - camera_position.head<2>() + mouse).cwiseProduct(depth) *
        CameraParallax().amount;
    return { offset.x(), offset.y() };
}

auto UniformCameraShake::Sample(float runtime, bool orthographic, float height) const -> Vector3d {
    if (! enable) return Vector3d::Zero();
    const float time  = runtime * (speed * speed);
    const float power = f32(roughness).powf(f32(3.0f)).to_primitive();
    Vector3f    offset { f32(time).cos().to_primitive(),
                         f32(time * 1.333f).sin().to_primitive(),
                         f32(time).sin().to_primitive() };
    float       scale = amplitude * 0.1f;
    if (orthographic) {
        offset.z() = 0.0f;
        scale *= height * 0.1f;
    }
    if (power > 0.001f && power != 1.0f) {
        const float length = offset.norm();
        offset = (offset * (1.0f / length)) * f32(length).powf(f32(power)).to_primitive();
    }
    offset *= scale;
    return offset.allFinite() ? Vector3d(offset.cast<double>()) : Vector3d::Zero();
}

void UniformRuntimeSystem::Update(ref<SceneFrame> frame) {
    m_state->Advance(*frame);
    m_scene.SetActiveCameraViewOffset(
        m_state->CameraShake().Sample(static_cast<float>(frame->elapsed.to_primitive()),
                                      m_orthographic,
                                      m_state->Ortho()[usize(1)]));
}

void UniformSceneState::Advance(const SceneFrame& frame) {
    m_inputs.pointer_last = m_inputs.pointer;
    const double delay    = rstd::cmp::max(static_cast<double>(m_camera_parallax.delay), 0.0);
    if (delay <= 0.0) {
        m_inputs.pointer = m_pointer_input;
        return;
    }

    // Delay 0 snaps. Small delay stays a follow; the rate reaches 0 at 3.
    // Delay 2 is still a follow, not a two-second time constant.
    constexpr double kDelayRange   = 3.0;
    constexpr double kResponseRate = 10.0;
    const double     rate          = kResponseRate * rstd::cmp::max(1.0 - delay / kDelayRange, 0.0);
    if (rate <= 0.0) return;

    const double t = rstd::cmp::min(rate * rstd::cmp::max(frame.delta.to_primitive(), 0.0), 1.0);
    for (usize index {}; index < m_inputs.pointer.len(); ++index) {
        const auto current = m_inputs.pointer[index];
        m_inputs.pointer[index] =
            static_cast<float>(current + (m_pointer_input[index] - current) * t);
    }
}

void UniformSceneState::ApplyUserProperty(ref<str> field, const Json& property) {
    auto value = UserScalar(property);
    if (value.is_none()) return;
    if (field == "cameraparallax"_str) {
        m_camera_parallax.enable = *value >= 0.5f;
    } else if (field == "cameraparallaxamount"_str) {
        m_camera_parallax.amount = *value;
    } else if (field == "cameraparallaxdelay"_str) {
        m_camera_parallax.delay = *value;
    } else if (field == "cameraparallaxmouseinfluence"_str) {
        m_camera_parallax.mouse_influence = *value;
    } else if (field == "camerashake"_str) {
        m_camera_shake.enable = *value >= 0.5f;
    } else if (field == "camerashakeamplitude"_str) {
        m_camera_shake.amplitude = *value;
    } else if (field == "camerashakespeed"_str) {
        m_camera_shake.speed = *value;
    } else if (field == "camerashakeroughness"_str) {
        m_camera_shake.roughness = *value;
    }
}

auto TransformUniformSource::Describe(mut_ref<dyn<UniformBindingSink>> sink) const
    -> Result<empty, UniformError> {
    using Output = TransformUniformOutput;
    auto model   = Bind(sink, Output::Model, G_M, UniformValueShape::Matrix(u32(4), u32(4)));
    if (model.is_err()) return model;

    const array<BindingEntry<Output>, 19> entries {
        BindingEntry<Output> {
            Output::ModelInverse, G_MI, UniformValueShape::Matrix(u32(4), u32(4)) },
        BindingEntry<Output> {
            Output::NormalModel, G_NORMALMODELMATRIX, UniformValueShape::Matrix(u32(3), u32(3)) },
        BindingEntry<Output> {
            Output::AlternateModel, G_AM, UniformValueShape::Matrix(u32(4), u32(4)) },
        BindingEntry<Output> {
            Output::ModelViewProjection, G_MVP, UniformValueShape::Matrix(u32(4), u32(4)) },
        BindingEntry<Output> {
            Output::ModelViewProjectionInverse, G_MVPI, UniformValueShape::Matrix(u32(4), u32(4)) },
        BindingEntry<Output> {
            Output::EyePosition, G_EYEPOSITION, UniformValueShape::Float(u32(3)) },
        BindingEntry<Output> {
            Output::EffectModel, G_EFFECTMODELMATRIX, UniformValueShape::Matrix(u32(4), u32(4)) },
        BindingEntry<Output> {
            Output::EffectModelViewProjection, G_EMVP, UniformValueShape::Matrix(u32(4), u32(4)) },
        BindingEntry<Output> { Output::EffectModelViewProjectionInverse,
                               G_EFFECTMODELVIEWPROJECTIONMATRIXINVERSE,
                               UniformValueShape::Matrix(u32(4), u32(4)) },
        BindingEntry<Output> {
            Output::LayerModel, G_LAYERMODELMATRIX, UniformValueShape::Matrix(u32(4), u32(4)) },
        BindingEntry<Output> { Output::EffectTextureViewProjection,
                               G_ETVP,
                               UniformValueShape::Matrix(u32(4), u32(4)) },
        BindingEntry<Output> { Output::EffectTextureViewProjectionInverse,
                               G_ETVPI,
                               UniformValueShape::Matrix(u32(4), u32(4)) },
        BindingEntry<Output> {
            Output::ViewProjection, G_VP, UniformValueShape::Matrix(u32(4), u32(4)) },
        BindingEntry<Output> { Output::ViewRight, G_VIEWRIGHT, UniformValueShape::Float(u32(3)) },
        BindingEntry<Output> { Output::ViewUp, G_VIEWUP, UniformValueShape::Float(u32(3)) },
        BindingEntry<Output> {
            Output::ViewForward, G_VIEWFORWARD, UniformValueShape::Float(u32(3)) },
        BindingEntry<Output> {
            Output::OrientationRight, G_ORIENTATIONRIGHT, UniformValueShape::Float(u32(3)) },
        BindingEntry<Output> {
            Output::OrientationUp, G_ORIENTATIONUP, UniformValueShape::Float(u32(3)) },
        BindingEntry<Output> {
            Output::OrientationForward, G_ORIENTATIONFORWARD, UniformValueShape::Float(u32(3)) },
    };
    return BindEntries(sink, entries);
}

auto TransformUniformSource::Version(ref<dyn<UniformUpdateContext>> context) const -> u64 {
    return context->Frame()->revision;
}


namespace
{
// A particle draw that refracts samples the framebuffer snapshot at its own screen position, moved by at most the
// refraction offset. Tells the snapshot copies of the node's draw which part of the screen that is, so they copy no
// more. Anything not understood leaves the copies whole: a shader other than genericparticle's point form, trails,
// sprite sheets, lighting, a perspective projection, an unknown texture size or refraction amount.
// The rows (screen fractions, top 0) a clip-space y range covers: a framebuffer's row runs against clip y.
void SnapshotRows(double min_y, double max_y, double& v0, double& v1) {
    auto fraction = [](double ndc) { return std::clamp(ndc * 0.5 + 0.5, 0.0, 1.0); };
    v0 = 1.0 - fraction(max_y), v1 = 1.0 - fraction(min_y);
}

// A blend-mode image layer (genericimage with BLENDMODE) reads the snapshot at its own pixel, so the part of the
// screen its mesh covers is all it needs. Not for layers whose vertices move in the shader, nor reflection.
void UpdateImageSnapshotFootprint(SceneNode& node, const Matrix4d& mvp) {
    auto& gates = node.SnapshotGates();
    auto  whole = [&] {
        for (auto gate : gates) vrento::vulkan::copy_gate_whole(gate);
    };
    auto* mesh = node.Mesh();
    if (mesh == nullptr || mesh->Submeshes().len() != usize(1) || mesh->MaterialSlots().is_empty())
        return whole();
    const auto& submesh = mesh->Submeshes()[usize(0)];
    if (submesh.vertex_arrays.len() != usize(1) ||
        submesh.material_slot.to_primitive() >= mesh->MaterialSlots().len().to_primitive())
        return whole();
    const auto& vertices = submesh.vertex_arrays[usize(0)];
    auto&       material = *mesh->MaterialSlots()[usize(submesh.material_slot.to_primitive())];
    if (! material.customShader.shader || ! material.customShader.variant) return whole();
    const auto name = (**material.customShader.shader).name.as_str();
    if (name != "genericimage2"_str && name != "genericimage3"_str && name != "genericimage4"_str)
        return whole();
    const auto& combos = material.customShader.variant->Description().resolved_combos;
    auto        combo  = [&](ref<str> n) {
        auto found = combos.get(n);
        return found.is_some() && (**found).as_str() != "0"_str;
    };
    if (! combo(WE_CB_BLENDMODE) || combo(WE_CB_REFLECTION) || combo(WE_CB_LIGHTING) ||
        combo(WE_CB_SKINNING) || combo(WE_CB_MORPHING) || combo("PRELIGHTING"_str) ||
        vertices.AttributeOffset(WE_IN_BLENDINDICES).is_some())
        return whole();
    const auto position = vertices.AttributeOffset(WE_IN_POSITION);
    const auto stride   = vertices.OneSize().to_primitive();
    const auto count    = vertices.VertexCount().to_primitive();
    if (position.is_none() || stride == 0 || count == 0) return whole();
    const auto   position_at = (*position).to_primitive() / sizeof(float);
    const float* data        = vertices.Data();
    double       min_x = 1e30, max_x = -1e30, min_y = 1e30, max_y = -1e30;
    for (rstd::uint64_t i = 0; i < count; ++i) {
        const float*          v = data + i * stride;
        const Eigen::Vector4d clip =
            mvp * Eigen::Vector4d(v[position_at], v[position_at + 1], v[position_at + 2], 1.0);
        // a vertex behind the eye: the covered area is not the hull of the projected corners
        if (! std::isfinite(clip.x()) || ! std::isfinite(clip.y()) || ! (clip.w() > 1e-6))
            return whole();
        const double x = clip.x() / clip.w(), y = clip.y() / clip.w();
        min_x = std::min(min_x, x), max_x = std::max(max_x, x);
        min_y = std::min(min_y, y), max_y = std::max(max_y, y);
    }
    const double guard = 0.01;
    min_x -= guard, max_x += guard, min_y -= guard, max_y += guard;
    auto         fraction = [](double ndc) { return std::clamp(ndc * 0.5 + 0.5, 0.0, 1.0); };
    double       v0, v1;
    SnapshotRows(min_y, max_y, v0, v1);
    for (auto gate : gates)
        vrento::vulkan::copy_gate_rect(
            gate, float(fraction(min_x)), float(v0), float(fraction(max_x)), float(v1));
}

void UpdateSnapshotFootprint(SceneNode& node, const Matrix4d& mvp) {
    auto& gates = node.SnapshotGates();
    if (gates.is_empty()) return;
    auto whole = [&] {
        for (auto gate : gates) vrento::vulkan::copy_gate_whole(gate);
    };
    auto* mesh = node.Mesh();
    if (mesh != nullptr && mesh->Primitive() == MeshPrimitive::TRIANGLE)
        return UpdateImageSnapshotFootprint(node, mvp);
    if (mesh == nullptr || mesh->Primitive() != MeshPrimitive::POINT ||
        mesh->Submeshes().len() != usize(1) || mesh->MaterialSlots().is_empty())
        return whole();
    const auto& submesh = mesh->Submeshes()[usize(0)];
    if (submesh.vertex_arrays.len() != usize(1) ||
        submesh.material_slot.to_primitive() >= mesh->MaterialSlots().len().to_primitive())
        return whole();
    const auto& vertices = submesh.vertex_arrays[usize(0)];
    if (! vertices.GetOption(WE_CB_GS_ENABLED)) return whole();
    auto& material = *mesh->MaterialSlots()[usize(submesh.material_slot.to_primitive())];
    if (! material.customShader.shader || ! material.customShader.variant ||
        (**material.customShader.shader).name.as_str() != "genericparticle"_str)
        return whole();
    const auto& combos = material.customShader.variant->Description().resolved_combos;
    auto        combo  = [&](ref<str> name) {
        auto found = combos.get(name);
        return found.is_some() && (**found).as_str() != "0"_str;
    };
    if (! combo("REFRACT"_str) || combo(WE_CB_LIGHTING)) return whole();
    const bool sprite_sheet = combo(WE_CB_SPRITESHEET), trail = combo(WE_CB_TRAILRENDERER);
    // the material's value, else the shader's default; the range of the uniform is [-1, 1] if neither is known
    double refract_amount = 1.0;
    if (auto set = material.customShader.constValues.get("g_RefractAmount"_str);
        set.is_some() && (**set).size() >= usize(1))
        refract_amount = std::abs(double((**set)[usize(0)]));
    else if (auto fallback = (**material.customShader.shader).default_uniforms.get("g_RefractAmount"_str);
             fallback.is_some() && (**fallback).size() >= usize(1))
        refract_amount = std::abs(double((**fallback)[usize(0)]));
    if (! std::isfinite(refract_amount)) return whole();
    // the sprite's height over its width: a sprite sheet's frame says (g_RenderVar1.w), else the texture's
    double ratio {};
    if (sprite_sheet) {
        auto frame = material.customShader.constValues.get("g_RenderVar1"_str);
        if (frame.is_none() || (**frame).size() < usize(4)) return whole();
        ratio = double((**frame)[usize(3)]);
    } else {
        if (material.texture_metadata.is_empty() || ! material.texture_metadata[usize(0)].has_extent)
            return whole();
        const auto extent = material.texture_metadata[usize(0)].source_extent;
        if (! (extent[usize(0)] > 0.0f) || ! (extent[usize(1)] > 0.0f)) return whole();
        ratio = double(extent[usize(1)]) / double(extent[usize(0)]);
    }
    if (! (ratio > 0.0) || ! std::isfinite(ratio)) return whole();
    // a trail stretches the sprite along its velocity: the length is clamped to g_RenderVar0 (x scales the speed,
    // y is the longest, z the shortest)
    double trail_scale {}, trail_longest {}, trail_shortest {};
    if (trail) {
        auto var = material.customShader.constValues.get("g_RenderVar0"_str);
        if (var.is_none() || (**var).size() < usize(3)) return whole();
        trail_scale = double((**var)[usize(0)]), trail_longest = double((**var)[usize(1)]),
        trail_shortest = double((**var)[usize(2)]);
        if (! std::isfinite(trail_scale + trail_longest + trail_shortest)) return whole();
    }
    // an orthographic projection: the clip w is 1 for every vertex
    const double eps = 1e-9;
    if (std::abs(mvp(3, 0)) > eps || std::abs(mvp(3, 1)) > eps || std::abs(mvp(3, 2)) > eps ||
        std::abs(mvp(3, 3) - 1.0) > eps)
        return whole();
    const auto position = vertices.AttributeOffset(WE_IN_POSITION);
    const auto texcoord = vertices.AttributeOffset(WE_IN_TEXCOORDVEC4);
    const auto stride   = vertices.OneSize().to_primitive();
    const auto velocity = vertices.AttributeOffset(WE_IN_TEXCOORDVEC4C1);
    if (position.is_none() || texcoord.is_none() || stride == 0 || (trail && velocity.is_none()))
        return whole();
    const auto   count = vertices.VertexCount().to_primitive();
    const float* data  = vertices.Data();
    if (count == 0) return whole();
    const auto position_at = (*position).to_primitive() / sizeof(float);
    const auto texcoord_at = (*texcoord).to_primitive() / sizeof(float);
    const auto velocity_at = trail ? (*velocity).to_primitive() / sizeof(float) : 0;
    // a quad's corners lie within half its diagonal of its centre (right and up are unit and perpendicular); a margin
    // covers a texture size that is not the sprite's own (padding)
    const double plain_radius = 0.5 * std::sqrt(1.0 + ratio * ratio) * 1.5;
    const double scale_x = mvp.block<1, 3>(0, 0).norm(), scale_y = mvp.block<1, 3>(1, 0).norm();
    double       min_x = 1e30, max_x = -1e30, min_y = 1e30, max_y = -1e30;
    for (rstd::uint64_t i = 0; i < count; ++i) {
        const float* vertex = data + i * stride;
        const double size   = std::abs(double(vertex[texcoord_at + 3]));
        double       radius = plain_radius;
        if (trail) {
            const double speed = std::sqrt(double(vertex[velocity_at]) * vertex[velocity_at] +
                                           double(vertex[velocity_at + 1]) * vertex[velocity_at + 1] +
                                           double(vertex[velocity_at + 2]) * vertex[velocity_at + 2]);
            const double up    = std::max(trail_shortest, std::min(speed * trail_scale, trail_longest));
            radius             = 0.5 * (1.0 + std::abs(up) * ratio) * 1.5;
        }
        const Eigen::Vector4d clip =
            mvp * Eigen::Vector4d(vertex[position_at], vertex[position_at + 1], vertex[position_at + 2], 1.0);
        if (! std::isfinite(clip.x()) || ! std::isfinite(clip.y()) || ! std::isfinite(size))
            return whole();
        min_x = std::min(min_x, clip.x() - size * radius * scale_x);
        max_x = std::max(max_x, clip.x() + size * radius * scale_x);
        min_y = std::min(min_y, clip.y() - size * radius * scale_y);
        max_y = std::max(max_y, clip.y() + size * radius * scale_y);
    }
    // the refraction offset moves the sample by at most the amount per axis of each of the two normal components,
    // in units of the screen (0..1): in clip units twice that; three times the amount covers a normal beyond 1
    const double margin = 6.0 * refract_amount;
    min_x -= margin, max_x += margin, min_y -= margin, max_y += margin;
    // clip to screen fractions
    auto fraction = [](double ndc) { return std::clamp(ndc * 0.5 + 0.5, 0.0, 1.0); };
    const double u0 = fraction(min_x), u1 = fraction(max_x);
    double       v0, v1;
    SnapshotRows(min_y, max_y, v0, v1);
    for (auto gate : gates) vrento::vulkan::copy_gate_rect(gate, float(u0), float(v0), float(u1), float(v1));
}
} // namespace

auto TransformUniformSource::Evaluate(ref<dyn<UniformUpdateContext>> context,
                                      mut_ref<dyn<UniformValueSink>> sink) const
    -> Result<empty, UniformError> {
    auto camera_ref = m_node->camera_resolver->Resolve(*m_node->node);
    if (camera_ref.is_none()) return Ok(empty {});

    using Output = TransformUniformOutput;
    UniformWriter writer(sink);
    auto&         node        = *m_node->node;
    auto&         camera      = **camera_ref;
    const auto    render_view = context->RenderView();
    node.UpdateTrans();

    const bool req_mi           = writer.Wants(Output::ModelInverse);
    const bool req_m            = writer.Wants(Output::Model);
    const bool req_normal_model = writer.Wants(Output::NormalModel);
    const bool req_am           = writer.Wants(Output::AlternateModel);
    const bool req_mvp          = writer.Wants(Output::ModelViewProjection);
    const bool req_mvpi         = writer.Wants(Output::ModelViewProjectionInverse);
    const bool req_emvp         = writer.Wants(Output::EffectModelViewProjection);
    const bool req_emvpi        = writer.Wants(Output::EffectModelViewProjectionInverse);
    const bool req_effect_model = writer.Wants(Output::EffectModel) || req_emvp || req_emvpi ||
                                  writer.Wants(Output::LayerModel);
    const bool req_orientation  = writer.Wants(Output::OrientationRight) ||
                                  writer.Wants(Output::OrientationUp) ||
                                  writer.Wants(Output::OrientationForward);
    const bool req_view_axes    = writer.Wants(Output::ViewRight) || writer.Wants(Output::ViewUp) ||
                                  writer.Wants(Output::ViewForward);

    const Matrix4d view_projection   = camera.GetViewProjectionMatrix(render_view);
    auto           active_camera_ref = m_node->camera_resolver->Active();

    writer.Write(Output::ViewProjection, ShaderValue::fromMatrix(view_projection));
    if (m_node->eye_position_override.is_some()) {
        writer.Write(Output::EyePosition, *m_node->eye_position_override);
    } else if (m_node->use_camera_eye_position || camera.IsPerspective()) {
        const Vector3f position = camera.GetPosition(render_view).cast<float>();
        writer.Write(Output::EyePosition,
                     array<float, 3> { position.x(), position.y(), position.z() });
    } else {
        // an orthographic pass (an effect's, a 2D layer's) sees the scene camera's eye, as in
        // Wallpaper Engine. A 2D scene's is 2000 in front of its middle (measured with the clock
        // probe), where owe's orthographic camera sits at depth 0
        auto&    scene_camera = *active_camera_ref;
        Vector3f position     = scene_camera.GetPosition(render_view).cast<float>();
        if (! scene_camera.IsPerspective()) position.z() += 2000.0f;
        writer.Write(Output::EyePosition,
                     array<float, 3> { position.x(), position.y(), position.z() });
    }

    if (req_m || req_normal_model || req_am || req_mvp || req_mi || req_mvpi || req_effect_model ||
        req_orientation || req_view_axes) {
        Matrix4d model = m_node->vertices_in_world_space ? Matrix4d::Identity() : node.ModelTrans();
        const auto& parallax = m_state->CameraParallax();
        auto        attached = camera.GetAttachedNode();
        // A layer camera renders the complete local surface; its outer draw owns parallax.
        const bool layer_camera = attached.is_some() && (*attached)->HasLayer();
        // the layer's own frame is what a layer camera renders: a layer scaled to no area still has
        // one
        if (layer_camera) model = RestoreCollapsedAxes(model);
        const bool apply_model_parallax =
            node.Camera() != "effect"_str && parallax.enable && ! layer_camera;
        array<float, 2> shift {};
        if (apply_model_parallax) {
            shift = m_state->ComputeParallaxOffset(*m_node, camera, render_view);
            if (shift[usize(0)] != 0.0f || shift[usize(1)] != 0.0f) {
                model = Affine3d(Translation3d(Vector3d(shift[usize(0)], shift[usize(1)], 0.0)))
                            .matrix() *
                        model;
            }
        }

        model *= node.GeometryTransform();
        if (auto* mesh = node.Mesh(); mesh != nullptr) model *= mesh->GeometryTransform();

        if (req_orientation || req_view_axes) {
            const Matrix3d view       = camera.CameraSnapshot(render_view).view.block<3, 3>(0, 0);
            const Matrix3d model_axes = model.block<3, 3>(0, 0);
            const auto     write_axis = [&](Output output, const Vector3d& axis) {
                writer.Write(output,
                             array<float, 3> { static_cast<float>(axis.x()),
                                               static_cast<float>(axis.y()),
                                               static_cast<float>(axis.z()) });
            };
            write_axis(Output::ViewRight, view.row(0).normalized());
            write_axis(Output::ViewUp, view.row(1).normalized());
            write_axis(Output::ViewForward, -view.row(2).normalized());
            if (req_orientation) {
                // Sprite tangents are local; world-space particles must not inherit emitter
                // rotation.
                const Vector3d backward = view.row(2).normalized();
                Vector3d       up       = model_axes.col(1);
                up -= backward * backward.dot(up);
                if (up.squaredNorm() <= 1e-20) up = view.row(1).normalized();
                Vector3d forward = model_axes.transpose() * backward;
                up               = model_axes.transpose() * up;
                Vector3d right   = up.cross(forward);
                if (forward.squaredNorm() > 1e-20 && right.squaredNorm() > 1e-20) {
                    forward.normalize();
                    right.normalize();
                    up = forward.cross(right).normalized();
                } else {
                    right   = Vector3d::UnitX();
                    up      = Vector3d::UnitY();
                    forward = Vector3d::UnitZ();
                }
                write_axis(Output::OrientationRight, right);
                write_axis(Output::OrientationUp, up);
                write_axis(Output::OrientationForward, forward);
            }
        }

        if (req_m) writer.Write(Output::Model, ShaderValue::fromMatrix(model));
        if (req_normal_model) {
            Matrix3d normal_model = model.block<3, 3>(0, 0);
            if (f64(normal_model.determinant()).abs().to_primitive() > 1e-12) {
                normal_model = normal_model.inverse().transpose();
                for (Eigen::Index row {}; row < normal_model.rows(); ++row) {
                    normal_model.row(row).normalize();
                }
            } else {
                normal_model.setIdentity();
            }
            writer.Write(Output::NormalModel, ShaderValue::fromMatrix(normal_model));
        }
        if (req_am) writer.Write(Output::AlternateModel, ShaderValue::fromMatrix(model));
        if (req_mi) writer.Write(Output::ModelInverse, ShaderValue::fromMatrix(model.inverse()));
        if (req_mvp || req_mvpi) {
            const Matrix4d mvp = view_projection * model;
            if (req_mvp) writer.Write(Output::ModelViewProjection, ShaderValue::fromMatrix(mvp));
            if (req_mvp && render_view == SceneRenderViewKind::Primary)
                UpdateSnapshotFootprint(node, mvp);
            if (req_mvpi)
                writer.Write(Output::ModelViewProjectionInverse,
                             ShaderValue::fromMatrix(mvp.inverse()));
        }
        if (req_effect_model) {
            Matrix4d layer_model  = model;
            Matrix4d effect_model = model;
            if (m_node->effect_projection_node.is_some()) {
                auto& source = **m_node->effect_projection_node;
                source.UpdateTrans();
                layer_model =
                    RestoreCollapsedAxes(source.ModelTrans()) * source.GeometryTransform();
                effect_model = layer_model;
                if (m_node->effect_projection_size[usize(0)] > 0.0f &&
                    m_node->effect_projection_size[usize(1)] > 0.0f) {
                    effect_model =
                        effect_model *
                        Affine3d(
                            Scaling(
                                static_cast<double>(m_node->effect_projection_size[usize(0)]) * 0.5,
                                static_cast<double>(m_node->effect_projection_size[usize(1)]) * 0.5,
                                1.0))
                            .matrix();
                }
                // Screen compose can bind g_EffectModel / g_LayerModel instead of
                // g_Model. Keep those matrices on the same shift as the layer.
                if (apply_model_parallax && (shift[usize(0)] != 0.0f || shift[usize(1)] != 0.0f)) {
                    const auto parallax_model =
                        Affine3d(Translation3d(Vector3d(shift[usize(0)], shift[usize(1)], 0.0)))
                            .matrix();
                    layer_model  = parallax_model * layer_model;
                    effect_model = parallax_model * effect_model;
                }
            }
            writer.Write(Output::LayerModel, ShaderValue::fromMatrix(layer_model));
            writer.Write(Output::EffectModel, ShaderValue::fromMatrix(effect_model));
            if (req_emvp || req_emvpi) {
                const Matrix4d effect_view =
                    active_camera_ref->GetViewProjectionMatrix(render_view);
                const Matrix4d effect_mvp = effect_view * effect_model;
                if (req_emvp)
                    writer.Write(Output::EffectModelViewProjection,
                                 ShaderValue::fromMatrix(effect_mvp));
                if (req_emvpi)
                    writer.Write(Output::EffectModelViewProjectionInverse,
                                 ShaderValue::fromMatrix(effect_mvp.inverse()));
            }
        }
    }

    return writer.Finish();
}

// The model matrix of a node as TransformUniformSource writes it (parallax and geometry transforms
// included), None for a node that is hidden or has no camera (its draw is not seen).
auto BatchedModelMatrix(const UniformSceneState& state, SceneNode& node, SceneRenderViewKind render_view)
    -> Option<Matrix4d> {
    bool shown = true;
    for (auto* up = &node; up != nullptr; up = up->Parent()) shown &= up->Visible();
    const auto* node_state = state.FindNodeState(&node);
    if (! shown || node_state == nullptr) return None();
    auto camera_ref = node_state->camera_resolver->Resolve(node);
    if (camera_ref.is_none()) return None();
    auto& camera = **camera_ref;
    node.UpdateTrans();
    Matrix4d model = node_state->vertices_in_world_space ? Matrix4d::Identity() : node.ModelTrans();
    const auto& parallax     = state.CameraParallax();
    auto        attached     = camera.GetAttachedNode();
    const bool  layer_camera = attached.is_some() && (*attached)->HasLayer();
    if (layer_camera) model = RestoreCollapsedAxes(model);
    if (node.Camera() != "effect"_str && parallax.enable && ! layer_camera) {
        const auto shift = state.ComputeParallaxOffset(*node_state, camera, render_view);
        if (shift[usize(0)] != 0.0f || shift[usize(1)] != 0.0f)
            model = Affine3d(Translation3d(Vector3d(shift[usize(0)], shift[usize(1)], 0.0))).matrix() *
                    model;
    }
    model *= node.GeometryTransform();
    if (auto* mesh = node.Mesh(); mesh != nullptr) model *= mesh->GeometryTransform();
    return Some(rstd::move(model));
}

bool ObjectBatchable(const SceneShader& shader) {
    if (! shader.reflection) return false;
    // every uniform that depends on the object, but the model and normal matrices (the batch's arrays)
    const array<ref<str>, 19> per_object { G_MI,
                                           G_AM,
                                           G_MVP,
                                           G_MVPI,
                                           G_EFFECTMODELMATRIX,
                                           G_EFFECTMODELVIEWPROJECTIONMATRIXINVERSE,
                                           G_EMVP,
                                           G_ETVP,
                                           G_ETVPI,
                                           G_LAYERMODELMATRIX,
                                           G_ORIENTATIONFORWARD,
                                           G_ORIENTATIONRIGHT,
                                           G_ORIENTATIONUP,
                                           G_VIEWFORWARD,
                                           G_VIEWRIGHT,
                                           G_VIEWUP,
                                           G_COLOR4,
                                           G_COLOR,
                                           G_ALPHA };
    bool                    has_model = false;
    for (const auto& block : (*shader.reflection)->Reflected().blocks)
        for (const auto& [name, member] : block.member_map.iter()) {
            if (name->as_str() == G_M) has_model = true;
            if (name->as_str() == G_BONES || name->as_str() == G_BONESALPHA) return false;
            for (const auto& forbidden : per_object)
                if (name->as_str() == forbidden) return false;
        }
    return has_model;
}

auto BatchedModelUniformSource::Describe(mut_ref<dyn<UniformBindingSink>> sink) const
    -> Result<empty, UniformError> {
    using Output = BatchedModelUniformOutput;
    auto models = Bind(sink,
                       Output::Models,
                       "g_OweModelMatrices"_str,
                       UniformValueShape::MatrixArray(
                           u32(4), u32(4), usize(kShadowBatchObjects), usize(kShadowBatchObjects)));
    if (models.is_err()) return models;
    return Bind(sink, Output::Views, "g_OweShadowViews"_str, UniformValueShape::Float(u32(1)));
}

auto BatchedModelUniformSource::Version(ref<dyn<UniformUpdateContext>> context) const -> u64 {
    return context->Frame()->revision;
}

auto BatchedModelUniformSource::Evaluate(ref<dyn<UniformUpdateContext>> context,
                                         mut_ref<dyn<UniformValueSink>> sink) const
    -> Result<empty, UniformError> {
    using Output = BatchedModelUniformOutput;
    UniformWriter writer(sink);
    const auto    render_view = context->RenderView();
    Vec<float>    values;
    // the whole array, as the shader declares it: the objects past the batch's are not read
    values.resize(usize(kShadowBatchObjects) * usize(16), 0.0f);
    for (usize index {}; index < m_nodes.len(); ++index) {
        auto model = BatchedModelMatrix(*m_state, *m_nodes[index], render_view);
        if (model.is_none()) continue;
        const Eigen::Matrix4f matrix = model->cast<float>();
        for (int value = 0; value < 16; ++value)
            values[index * usize(16) + usize(value)] = matrix.data()[value];
    }
    writer.Write(Output::Models,
                 UniformValue::fromMatrixArray(values.as_slice().as_raw_ptr(),
                                               u32(4),
                                               u32(4),
                                               usize(kShadowBatchObjects),
                                               UniformMatrixStorage::ColumnMajor));
    writer.Write(Output::Views, static_cast<float>(m_views.to_primitive()));
    return writer.Finish();
}

// The model and normal matrices of the objects of one batched scene draw (g_OweInstanceModel and
// g_OweInstanceNormal, see BatchObjectMatrices). An object that is not shown gets a collapsed matrix.
auto BatchedObjectUniformSource::Describe(mut_ref<dyn<UniformBindingSink>> sink) const
    -> Result<empty, UniformError> {
    using Output = BatchedObjectUniformOutput;
    auto models = Bind(sink,
                       Output::Models,
                       "g_OweInstanceModel"_str,
                       UniformValueShape::MatrixArray(u32(4),
                                                      u32(4),
                                                      usize(kShadowBatchObjects),
                                                      usize(kShadowBatchObjects)));
    if (models.is_err()) return models;
    return Bind(sink,
                Output::Normals,
                "g_OweInstanceNormal"_str,
                UniformValueShape::MatrixArray(
                    u32(3), u32(3), usize(kShadowBatchObjects), usize(kShadowBatchObjects)));
}

auto BatchedObjectUniformSource::Version(ref<dyn<UniformUpdateContext>> context) const -> u64 {
    return context->Frame()->revision;
}

auto BatchedObjectUniformSource::Evaluate(ref<dyn<UniformUpdateContext>> context,
                                          mut_ref<dyn<UniformValueSink>> sink) const
    -> Result<empty, UniformError> {
    using Output = BatchedObjectUniformOutput;
    UniformWriter writer(sink);
    const auto    render_view = context->RenderView();
    Vec<float>    models, normals;
    models.resize(usize(kShadowBatchObjects) * usize(16), 0.0f);
    normals.resize(usize(kShadowBatchObjects) * usize(9), 0.0f);
    for (usize index {}; index < m_nodes.len(); ++index) {
        auto model = BatchedModelMatrix(*m_state, *m_nodes[index], render_view);
        if (model.is_none()) continue;
        const Eigen::Matrix4f matrix = model->cast<float>();
        for (int value = 0; value < 16; ++value)
            models[index * usize(16) + usize(value)] = matrix.data()[value];
        // as TransformUniformSource writes NormalModel
        Matrix3d normal = model->block<3, 3>(0, 0);
        if (f64(normal.determinant()).abs().to_primitive() > 1e-12) {
            normal = normal.inverse().transpose();
            for (Eigen::Index row {}; row < normal.rows(); ++row) normal.row(row).normalize();
        } else {
            normal.setIdentity();
        }
        const Eigen::Matrix3f normal_f = normal.cast<float>();
        for (int value = 0; value < 9; ++value)
            normals[index * usize(9) + usize(value)] = normal_f.data()[value];
    }
    writer.Write(Output::Models,
                 UniformValue::fromMatrixArray(models.as_slice().as_raw_ptr(),
                                               u32(4),
                                               u32(4),
                                               usize(kShadowBatchObjects),
                                               UniformMatrixStorage::ColumnMajor));
    writer.Write(Output::Normals,
                 UniformValue::fromMatrixArray(normals.as_slice().as_raw_ptr(),
                                               u32(3),
                                               u32(3),
                                               usize(kShadowBatchObjects),
                                               UniformMatrixStorage::ColumnMajor));
    return writer.Finish();
}

auto FrameUniformSource::Describe(mut_ref<dyn<UniformBindingSink>> sink) const
    -> Result<empty, UniformError> {
    using Output = FrameUniformOutput;
    auto global  = BindGlobalProducer(sink, GlobalUniformProducer::Frame);
    if (global.is_err()) return global;
    const array<BindingEntry<Output>, 5> entries {
        BindingEntry<Output> { Output::TexelSize, G_TEXELSIZE, UniformValueShape::Float(u32(2)) },
        BindingEntry<Output> {
            Output::TexelSizeHalf, G_TEXELSIZEHALF, UniformValueShape::Float(u32(2)) },
        BindingEntry<Output> { Output::Screen, G_SCREEN, UniformValueShape::Float(u32(3)) },
        BindingEntry<Output> {
            Output::AmbientColor, G_LIGHTAMBIENTCOLOR, UniformValueShape::Float(u32(3)) },
        BindingEntry<Output> {
            Output::SkylightColor, G_LIGHTSKYLIGHTCOLOR, UniformValueShape::Float(u32(3)) },
    };
    return BindEntries(sink, entries);
}

auto FrameUniformSource::Version(ref<dyn<UniformUpdateContext>> context) const -> u64 {
    return context->Frame()->revision;
}

auto FrameUniformSource::Evaluate(ref<dyn<UniformUpdateContext>> context,
                                  mut_ref<dyn<UniformValueSink>> sink) const
    -> Result<empty, UniformError> {
    using Output = FrameUniformOutput;
    UniformWriter writer(sink);
    const auto    frame  = context->Frame();
    const auto&   inputs = m_state->Inputs();

    writer.Write(Output::Time, static_cast<float>(frame->elapsed.to_primitive()));
    writer.Write(Output::FrameTime, static_cast<float>(frame->delta.to_primitive()));
    writer.Write(Output::DayTime, 0.0f);
    writer.Write(Output::AmbientColor, m_state->AmbientColor());
    writer.Write(Output::SkylightColor, m_state->SkylightColor());
    writer.Write(Output::PointerPosition, inputs.pointer);
    writer.Write(Output::PointerPositionLast, inputs.pointer_last);
    if (writer.Wants(Output::TexelSize) || writer.Wants(Output::TexelSizeHalf) ||
        writer.Wants(Output::Screen)) {
        auto       resources = context->Resources();
        const auto texel     = resources->TexelSize();
        const auto viewport  = resources->Viewport();
        writer.Write(Output::TexelSize, texel);
        writer.Write(Output::TexelSizeHalf,
                     array<float, 2> { texel[usize(0)] * 0.5f, texel[usize(1)] * 0.5f });
        const float aspect =
            viewport[usize(1)] > 0.0f ? viewport[usize(0)] / viewport[usize(1)] : 1.0f;
        writer.Write(Output::Screen,
                     array<float, 3> { viewport[usize(0)], viewport[usize(1)], aspect });
    }

    Vector2f    parallax_position { 0.5f, 0.5f };
    const auto& parallax = m_state->CameraParallax();
    if (parallax.enable) {
        const Vector2f centered =
            Vector2f(inputs.pointer.data()).cwiseMax(Vector2f::Zero()).cwiseMin(Vector2f::Ones()) -
            Vector2f { 0.5f, 0.5f };
        parallax_position = Vector2f { 0.5f, 0.5f } +
                            (Scaling(1.0f, -1.0f) * centered) * m_state->MouseParallaxInfluence();
    }
    writer.Write(Output::ParallaxPosition,
                 array<float, 2> { parallax_position.x(), parallax_position.y() });
    return writer.Finish();
}

auto AudioUniformSource::Describe(mut_ref<dyn<UniformBindingSink>> sink) const
    -> Result<empty, UniformError> {
    return BindGlobalProducer(sink, GlobalUniformProducer::Audio);
}

auto AudioUniformSource::Version(ref<dyn<UniformUpdateContext>> context) const -> u64 {
    return context->Frame()->revision;
}

auto AudioUniformSource::AcquireBindingLease() const -> Option<Box<dyn<UniformBindingLease>>> {
    return Some(m_state->AcquireAudioResponse());
}

auto ParticleTrailUniformSource::AcquireBindingLease() const
    -> Option<Box<dyn<UniformBindingLease>>> {
    return MakeArcUniformBindingLease(m_state);
}

auto AudioUniformSource::Evaluate(ref<dyn<UniformUpdateContext>>,
                                  mut_ref<dyn<UniformValueSink>> sink) const
    -> Result<empty, UniformError> {
    using Output = AudioUniformOutput;
    UniformWriter writer(sink);
    const auto&   inputs      = m_state->Inputs();
    auto          write_audio = [&](Output output, slice<float> values) {
        if (writer.Wants(output))
            writer.Write(output, UniformValue(values.as_raw_ptr(), values.len()));
    };
    write_audio(Output::Spectrum16Left, inputs.audio.bands16.left.as_slice());
    write_audio(Output::Spectrum16Right, inputs.audio.bands16.right.as_slice());
    write_audio(Output::Spectrum32Left, inputs.audio.bands32.left.as_slice());
    write_audio(Output::Spectrum32Right, inputs.audio.bands32.right.as_slice());
    write_audio(Output::Spectrum64Left, inputs.audio.bands64.left.as_slice());
    write_audio(Output::Spectrum64Right, inputs.audio.bands64.right.as_slice());
    return writer.Finish();
}

auto ColorUniformSource::Describe(mut_ref<dyn<UniformBindingSink>> sink) const
    -> Result<empty, UniformError> {
    using Output = ColorUniformOutput;
    // g_UserAlpha and g_Brightness are material settings, not the layer's alpha and brightness.
    const array<BindingEntry<Output>, 3> entries {
        BindingEntry<Output> { Output::Color4, G_COLOR4, UniformValueShape::Float(u32(4)) },
        BindingEntry<Output> { Output::Color, G_COLOR, UniformValueShape::Float(u32(3)) },
        BindingEntry<Output> { Output::Alpha, G_ALPHA, UniformValueShape::Float(u32(1)) },
    };
    return BindEntries(sink, entries);
}

auto ColorUniformSource::Version(ref<dyn<UniformUpdateContext>> context) const -> u64 {
    return context->Frame()->revision;
}

auto ColorUniformSource::Evaluate(ref<dyn<UniformUpdateContext>>,
                                  mut_ref<dyn<UniformValueSink>> sink) const
    -> Result<empty, UniformError> {
    using Output = ColorUniformOutput;
    UniformWriter writer(sink);
    const auto&   node         = *m_node;
    const bool    has_alpha    = writer.Wants(Output::Alpha);
    const bool    has_color4   = writer.Wants(Output::Color4);
    const bool    has_color    = writer.Wants(Output::Color);
    auto          write_color4 = [&](const Vector3f& color, float alpha) {
        writer.Write(Output::Color4, array<float, 4> { color.x(), color.y(), color.z(), alpha });
    };
    auto write_color = [&](const Vector3f& color) {
        writer.Write(Output::Color, array<float, 3> { color.x(), color.y(), color.z() });
    };
    if (node.IsAlphaOverridden()) {
        if (has_alpha) writer.Write(Output::Alpha, node.EffectiveAlpha());
        if (has_color4)
            write_color4(node.IsColorOverridden() ? node.Color() : node.BaseColor(),
                         node.EffectiveAlpha());
        if (has_color && node.IsColorOverridden()) write_color(node.Color());
    } else if (node.IsColorOverridden()) {
        if (has_color4) write_color4(node.Color(), node.BaseAlpha());
        if (has_color) write_color(node.Color());
    }
    return writer.Finish();
}

namespace
{

// Whether a light lights now (the render scene's shadow maps follow the same rule).
bool LightsNow(const SceneLight& light) { return SceneLightLightsNow(light); }

// The lights that take the shaders' light slots, by index in `lights`: those that light now, in
// order, up to `slots`.
Vec<usize> LightingSlots(slice<ref<SceneLight>> lights, usize slots) {
    auto lighting = Vec<usize>::make();
    for (usize index {}; index < lights.len() && lighting.len() < slots; ++index) {
        if (LightsNow(*lights[index])) lighting.push(usize(index));
    }
    return lighting;
}

// Lighting V1's slots, by index in `lights`: the lights that light now and that the light config
// still has a light of their kind for, in order, up to kLightingV1Slots. The old kind of light
// takes none (the newer interface leaves it out); without limits, every light that lights.
Vec<usize> LightingV1Slots(slice<ref<SceneLight>> lights, const Option<LightKindLimits>& limits) {
    auto left     = limits;
    auto lighting = Vec<usize>::make();
    for (usize index {}; index < lights.len() && lighting.len() < kLightingV1Slots; ++index) {
        const auto& light = *lights[index];
        if (! LightsNow(light) || light.desc().old_kind) continue;
        if (left.is_some()) {
            const auto type  = light.type();
            u32*       count = type == SceneLightType::Spot          ? &left->spot
                               : type == SceneLightType::Directional ? &left->directional
                               : type == SceneLightType::Tube        ? &left->tube
                                                                     : &left->point;
            if (*count == u32()) continue;
            *count = *count - u32(1);
        }
        lighting.push(usize(index));
    }
    return lighting;
}

// What a light puts in a slot: its world position; color and radius; direction (a tube's segment)
// and type; cone, exponent and cookie; whether it casts a shadow.
struct LightSlot {
    array<float, 3> position {};
    array<float, 4> color_radius {};
    array<float, 4> direction_type {};
    array<float, 4> cone_exponent {};
    float           cast_shadow {};
};

LightSlot SlotValues(const SceneLight& light) {
    LightSlot values;
    auto&     node = *light.node();
    node.UpdateTrans();
    const auto transform = node.ModelTrans();
    const auto position  = transform.block<3, 1>(0, 3).cast<float>();
    auto       color     = light.color();
    if (node.IsColorOverridden()) color = node.Color() * light.desc().intensity;
    values.position                 = { position.x(), position.y(), position.z() };
    values.color_radius             = { color.x(), color.y(), color.z(), light.radius() };
    Eigen::Vector3d local_direction = Eigen::Vector3d::UnitX();
    if (light.type() != SceneLightType::Spot) local_direction = -local_direction;
    Eigen::Vector3f direction =
        (transform.block<3, 3>(0, 0) * local_direction).normalized().cast<float>();
    // A tube light publishes its segment, scaled and turned with the light, in place of a
    // direction.
    if (light.type() == SceneLightType::Tube)
        direction = (transform.block<3, 3>(0, 0) * (2.0 * Eigen::Vector3d::UnitX())).cast<float>();
    values.direction_type = {
        direction.x(), direction.y(), direction.z(), static_cast<float>(light.type())
    };
    values.cone_exponent = { light.desc().inner_cone_cos,
                             light.desc().outer_cone_cos,
                             light.desc().exponent,
                             light.desc().cookie ? 1.0f : 0.0f };
    values.cast_shadow   = light.desc().cast_shadow ? 1.0f : 0.0f;
    return values;
}

// The scene's lights, in its order: the slots go to them as the helpers above say.
Vec<ref<SceneLight>> SceneLights(const Scene& scene) {
    auto lights = Vec<ref<SceneLight>>::make();
    for (const auto& light : scene.Lights()) lights.push(light.as_ref());
    return lights;
}

} // namespace

auto LightUniformSource::Describe(mut_ref<dyn<UniformBindingSink>> sink) const
    -> Result<empty, UniformError> {
    return BindGlobalProducer(sink, GlobalUniformProducer::Light);
}

auto LightUniformSource::Version(ref<dyn<UniformUpdateContext>> context) const -> u64 {
    return context->Frame()->revision;
}

auto LightUniformSource::Evaluate(ref<dyn<UniformUpdateContext>>,
                                  mut_ref<dyn<UniformValueSink>> sink) const
    -> Result<empty, UniformError> {
    using Output = LightUniformOutput;
    UniformWriter                                     writer(sink);
    constexpr usize                                   max_lights { 4 };
    array<float, 12>                                  positions {};
    array<float, 16>                                  colors_radius {};
    array<float, 12>                                  colors_legacy {};
    array<float, 16>                                  directions_type {};
    array<float, 16>                                  cones_exponent {};
    array<float, 4>                                   cast_shadow {};
    array<float, kLightingV1Slots.to_primitive() * 3> v1_positions {};
    array<float, kLightingV1Slots.to_primitive() * 4> v1_colors_radius {};
    array<float, kLightingV1Slots.to_primitive() * 4> v1_directions_type {};
    array<float, kLightingV1Slots.to_primitive() * 4> v1_cones_exponent {};
    array<float, kLightingV1Slots.to_primitive()>     v1_cast_shadow {};
    for (usize index {}; index < max_lights; ++index)
        directions_type[index * usize(4) + usize(3)] = -1.0f;
    const auto lights = SceneLights(*m_scene);
    for (usize index {}; index < kLightingV1Slots; ++index)
        v1_directions_type[index * usize(4) + usize(3)] = -1.0f;

    const auto v1    = LightingV1Slots(lights.as_slice(), m_limits);
    auto       in_v1 = [&](usize light) {
        for (usize slot {}; slot < v1.len(); ++slot)
            if (v1[slot] == light) return true;
        return false;
    };
    // the old arrays' four slots go to the lights that light now, in order: one hidden, or in a
    // hidden layer, takes none (Ocarina of Time's four torch lights, in a hidden layer, took every
    // slot from its sun)
    const auto lighting = LightingSlots(lights.as_slice(), max_lights);
    for (usize index {}; index < lighting.len(); ++index) {
        const auto& light  = *lights[lighting[index]];
        const auto  values = SlotValues(light);
        for (usize component {}; component < usize(3); ++component)
            positions[index * usize(3) + component] = values.position[component];
        for (usize component {}; component < usize(4); ++component) {
            // The old arrays get the old kind of light's colors only.
            if (light.desc().old_kind)
                colors_radius[index * usize(4) + component] = values.color_radius[component];
            directions_type[index * usize(4) + component] = values.direction_type[component];
            cones_exponent[index * usize(4) + component]  = values.cone_exponent[component];
        }
        // the type only for a light Lighting V1 lights
        if (! in_v1(lighting[index])) directions_type[index * usize(4) + usize(3)] = -1.0f;
        cast_shadow[index] = values.cast_shadow;
        if (index < usize(3) && light.desc().old_kind) {
            const float radius = values.color_radius[usize(3)];
            for (usize component {}; component < usize(3); ++component)
                colors_legacy[index * usize(4) + component] =
                    values.color_radius[component] * radius * radius;
        }
    }
    // Lighting V1's own slots: every light the light config counts
    for (usize slot {}; slot < v1.len(); ++slot) {
        const auto values = SlotValues(*lights[v1[slot]]);
        for (usize component {}; component < usize(3); ++component)
            v1_positions[slot * usize(3) + component] = values.position[component];
        for (usize component {}; component < usize(4); ++component) {
            v1_colors_radius[slot * usize(4) + component]   = values.color_radius[component];
            v1_directions_type[slot * usize(4) + component] = values.direction_type[component];
            v1_cones_exponent[slot * usize(4) + component]  = values.cone_exponent[component];
        }
        v1_cast_shadow[slot] = values.cast_shadow;
    }
    writer.Write(Output::Position, positions);
    writer.Write(Output::ColorLegacy, colors_legacy);
    writer.Write(Output::ColorRadius, colors_radius);
    writer.Write(Output::DirectionType, directions_type);
    writer.Write(Output::ConeExponent, cones_exponent);
    writer.Write(Output::CastShadow, cast_shadow);
    writer.Write(Output::LightingV1Position, v1_positions);
    writer.Write(Output::LightingV1ColorRadius, v1_colors_radius);
    writer.Write(Output::LightingV1DirectionType, v1_directions_type);
    writer.Write(Output::LightingV1ConeExponent, v1_cones_exponent);
    writer.Write(Output::LightingV1CastShadow, v1_cast_shadow);
    return writer.Finish();
}

auto ShadowUniformSource::Describe(mut_ref<dyn<UniformBindingSink>> sink) const
    -> Result<empty, UniformError> {
    return BindGlobalProducer(sink, GlobalUniformProducer::Shadow);
}

auto ShadowUniformSource::Version(ref<dyn<UniformUpdateContext>> context) const -> u64 {
    return context->Frame()->revision;
}

namespace
{
// Wallpaper Engine's fast inverse square root (the bit trick with 0x5f375a86 and one Newton step).
// It returns 0.99831 for 1, so every axis it normalises comes out that much too short.
float FastInverseSquareRoot(float value) {
    uint32_t bits;
    std::memcpy(&bits, &value, sizeof bits);
    bits = 0x5f375a86u - (bits >> 1);
    float estimate;
    std::memcpy(&estimate, &bits, sizeof estimate);
    return estimate * (1.5f - 0.5f * value * estimate * estimate);
}

// A directional light's three cascades, ahead of the camera (`forward`, normalized).
auto CascadeMatrices(const SceneLight& light, const Vector3d& eye, const Vector3d& forward,
                     int tile) -> Option<array<float, 48>> {
    auto* light_node = light.node();
    if (light_node == nullptr) return None();
    light_node->UpdateTrans();
    const Matrix3d  light_frame = light_node->ModelTrans().block<3, 3>(0, 0);
    Eigen::Vector3d view_x      = light_frame.col(2);
    Eigen::Vector3d view_y      = light_frame.col(1);
    Eigen::Vector3d view_z      = light_frame.col(0);
    if (! view_x.allFinite() || ! view_y.allFinite() || ! view_z.allFinite() ||
        view_x.squaredNorm() <= 1e-12 || view_y.squaredNorm() <= 1e-12 ||
        view_z.squaredNorm() <= 1e-12) {
        return None();
    }
    view_x.normalize();
    view_y.normalize();
    view_z.normalize();
    const Vector3d shine = -view_z;

    // Wallpaper Engine's view matrices have axes 0.99831 long (its fast inverse square root's
    // answer for 1), so each cascade's square covers 1.0017 times the width asked for. The centre's
    // snapping uses the light's unit axes (casters thinner than a texel show it: which texel
    // centres they cover differs by a fraction of a texel otherwise).
    const double axis_length = static_cast<double>(FastInverseSquareRoot(1.0f));

    // Wallpaper Engine's cascades: as wide as the light's cascade distances (3, 10 and 100 by
    // default), centred half their width ahead of the camera (less so along the light), moved
    // in whole texels of their squares, and as deep as four times the second distance.
    array<float, 48> matrix_values {};
    constexpr double defaults[3] { 3.0, 10.0, 100.0 };
    double           widths[3] {};
    for (int cascade = 0; cascade < 3; ++cascade) {
        const float authored = light.desc().cascade_distances[cascade];
        widths[cascade]      = authored > 0.0f ? static_cast<double>(authored) : defaults[cascade];
    }
    const double   depths[3] { widths[1] * 4.0,
                               widths[1] * 4.0,
                               std::max(widths[2] * 1.5, widths[1] * 4.0) };
    const Vector3d ahead = forward - shine * (forward.dot(shine) * 0.5);
    for (usize cascade {}; cascade < usize(3); ++cascade) {
        const double half   = widths[cascade.to_primitive()] * 0.5;
        const double texel  = widths[cascade.to_primitive()] / static_cast<double>(tile);
        Vector3d     center = eye + ahead * half;
        center -= view_x * std::fmod(view_x.dot(center), texel);
        center -= view_y * std::fmod(view_y.dot(center), texel);
        Eigen::Matrix4d view   = Eigen::Matrix4d::Identity();
        view.block<1, 3>(0, 0) = (view_x * axis_length).transpose();
        view.block<1, 3>(1, 0) = (view_y * axis_length).transpose();
        view.block<1, 3>(2, 0) = (view_z * axis_length).transpose();
        view(0, 3)             = -axis_length * view_x.dot(center);
        view(1, 3)             = -axis_length * view_y.dot(center);
        view(2, 3)             = -axis_length * view_z.dot(center);

        const double          depth = depths[cascade.to_primitive()];
        const Eigen::Matrix4f matrix =
            (Eigen::Ortho(-half, half, -half, half, -depth * 0.5, depth * 0.5) * view)
                .cast<float>();
        for (usize value {}; value < usize(16); ++value) {
            matrix_values[cascade * usize(16) + value] = matrix.data()[value.to_primitive()];
        }
    }
    return Some(rstd::move(matrix_values));
}

// The nearest a light's shadow view sees (Wallpaper Engine's 0.05).
constexpr double kShadowNear = 0.05;

// A view from `position` along `forward`, sideways and upwards as Wallpaper Engine turns its
// shadow views.
auto ShadowView(const Vector3d& position, const Vector3d& forward) -> Matrix4d {
    const Vector3d world   = std::abs(forward.y()) > 0.99 ? Vector3d::UnitZ() : Vector3d::UnitY();
    const Vector3d side    = forward.cross(world).normalized();
    const Vector3d up      = side.cross(forward);
    Matrix4d       view    = Matrix4d::Identity();
    view.block<1, 3>(0, 0) = side.transpose();
    view.block<1, 3>(1, 0) = up.transpose();
    view.block<1, 3>(2, 0) = (-forward).transpose();
    view(0, 3)             = -side.dot(position);
    view(1, 3)             = -up.dot(position);
    view(2, 3)             = forward.dot(position);
    return view;
}

// A square perspective of `fov` radians, nearer deeper: depth 1 at `nearz`, 0 at `farz` (the
// casters keep the greater depth).
auto ShadowPerspective(double fov, double nearz, double farz) -> Matrix4d {
    const double focal      = 1.0 / std::tan(fov * 0.5);
    Matrix4d     projection = Matrix4d::Zero();
    projection(0, 0)        = focal;
    projection(1, 1)        = focal;
    projection(2, 2)        = nearz / (farz - nearz);
    projection(2, 3)        = nearz * farz / (farz - nearz);
    projection(3, 2)        = -1.0;
    return projection;
}

// A spot light's view of its outer cone, from kShadowNear to its radius.
auto SpotMatrix(const SceneLight& light) -> Option<array<float, 16>> {
    auto* node = light.node();
    if (node == nullptr) return None();
    node->UpdateTrans();
    const Matrix4d transform = node->ModelTrans();
    const Vector3d position  = transform.block<3, 1>(0, 3);
    Vector3d       forward   = transform.block<3, 3>(0, 0) * Vector3d::UnitX();
    if (! forward.allFinite() || forward.squaredNorm() <= 1e-12) return None();
    forward.normalize();
    const double farz = rstd::cmp::max(static_cast<double>(light.radius()), kShadowNear + 0.01);
    const double cone =
        std::acos(std::clamp(static_cast<double>(light.desc().outer_cone_cos), -1.0, 1.0));
    const double          degree = 3.14159265358979323846 / 180.0;
    const double          fov    = std::clamp(2.0 * cone, 1.0 * degree, 179.0 * degree);
    const Eigen::Matrix4f matrix =
        (ShadowPerspective(fov, kShadowNear, farz) * ShadowView(position, forward)).cast<float>();
    array<float, 16> values {};
    for (usize value {}; value < usize(16); ++value)
        values[value] = matrix.data()[value.to_primitive()];
    return Some(rstd::move(values));
}

// A point light's nearest and farthest shadow depths: from its size (at least kShadowNear) to its
// radius.
auto PointDepths(const SceneLight& light) -> array<double, 2> {
    const double nearz = std::max(kShadowNear, static_cast<double>(light.desc().light_source_size));
    const double farz  = std::max(static_cast<double>(light.radius()), nearz + 0.01);
    return { nearz, farz };
}

// Wallpaper Engine scales every light's penumbra by 0.7, and a point light's by half of that more
// (a cube's faces see the same penumbra at half the angle).
constexpr double kPcssPenumbraScale      = 0.7;
constexpr double kPcssPointPenumbraScale = 0.35;

// The farthest a soft shadow's filter reaches, in texels of the atlas, at high shadows and at ultra.
constexpr double PcssMaxRadius(ShadowQuality quality) {
    return quality == ShadowQuality::Ultra ? 24.0 : 12.0;
}

// How much of its face's width and height a point light's view fills: its focal compensation, or
// less where a soft shadow's filter, up to penumbra * 0.35 * the largest radius texels from each
// edge, needs the room (Wallpaper Engine shrinks the views' x and y scales to
// 1 - (2 * radius + 2) / size, the radius no more than a quarter of the face less two texels).
auto PointFaceScale(const SceneLight& light, ShadowQuality quality, double focal)
    -> array<double, 2> {
    const double tile   = static_cast<double>(ShadowTileSize(quality));
    const double radius = static_cast<double>(light.desc().penumbra) * kPcssPointPenumbraScale *
                          PcssMaxRadius(quality);
    if (! (radius > 0.0)) return { focal, focal };
    // a face is the tile's half wide and (whole texels of) its third high
    const double size[2] { std::floor(tile / 2.0), std::floor(tile / 3.0) };
    array<double, 2> scale { focal, focal };
    for (usize axis {}; axis < usize(2); ++axis) {
        const double reach = std::min(radius, (size[axis.to_primitive()] - 2.0) * 0.25);
        scale[axis] = std::min(focal, 1.0 - (2.0 * reach + 2.0) / size[axis.to_primitive()]);
    }
    return scale;
}

// A point light's six views, +x -x, +y -y, +z -z, turned as the stock point lookup
// (CalculateProjectedCoordsPoint) reads them, `fov` degrees wide (see PointShadowFieldOfView),
// filling `scale` of each face.
auto PointMatrices(const SceneLight& light, double fov, array<double, 2> scale)
    -> Option<array<float, 96>> {
    auto* node = light.node();
    if (node == nullptr) return None();
    node->UpdateTrans();
    const Vector3d position = node->ModelTrans().block<3, 1>(0, 3);
    // each face's sideways, upwards and backwards axes (it looks down its -z)
    static const double faces[6][3][3] = {
        { { 0, 0, 1 }, { 0, 1, 0 }, { -1, 0, 0 } },  { { 0, 0, -1 }, { 0, 1, 0 }, { 1, 0, 0 } },
        { { 1, 0, 0 }, { 0, 0, 1 }, { 0, -1, 0 } },  { { 1, 0, 0 }, { 0, 0, -1 }, { 0, 1, 0 } },
        { { -1, 0, 0 }, { 0, 1, 0 }, { 0, 0, -1 } }, { { 1, 0, 0 }, { 0, 1, 0 }, { 0, 0, 1 } },
    };
    const auto     depths     = PointDepths(light);
    const double   degree     = 3.14159265358979323846 / 180.0;
    Matrix4d projection = ShadowPerspective(fov * degree, depths[usize()], depths[usize(1)]);
    projection(0, 0)    = scale[usize()];
    projection(1, 1)    = scale[usize(1)];
    array<float, 96> values {};
    for (int face = 0; face < 6; ++face) {
        Matrix4d view = Matrix4d::Identity();
        for (int row = 0; row < 3; ++row) {
            const Vector3d axis(faces[face][row][0], faces[face][row][1], faces[face][row][2]);
            view.block<1, 3>(row, 0) = axis.transpose();
            view(row, 3)             = -axis.dot(position);
        }
        const Eigen::Matrix4f matrix = (projection * view).cast<float>();
        for (int value = 0; value < 16; ++value)
            values[usize(face * 16 + value)] = matrix.data()[value];
    }
    return Some(rstd::move(values));
}
} // namespace

auto ShadowAtlasTransforms(slice<SceneShadowDefinition> definitions, float width, float height)
    -> Vec<float> {
    auto transforms = Vec<float>::make();
    for (const auto& definition : definitions) {
        transforms.resize(usize(definition.view_offset.to_primitive() * 4), 0.0f);
        const bool point = definition.type == SceneLightType::Point;
        for (const auto& viewport : definition.viewports) {
            // a point light's lookup picks its face itself, from its faces' two columns and three
            // rows of the square, so each of its views is the square's corner and size
            const auto& corner = point ? definition.viewports[usize()] : viewport;
            const float columns = point ? 2.0f : 1.0f;
            const float square_width =
                columns * static_cast<float>(viewport.scissor_width.to_primitive());
            // the faces are floor(tile / 3) rows high; the square is as tall as it is wide
            const float square_height =
                point ? square_width : static_cast<float>(viewport.scissor_height.to_primitive());
            transforms.push(static_cast<float>(corner.scissor_x.to_primitive()) / width);
            transforms.push(static_cast<float>(corner.scissor_y.to_primitive()) / height);
            transforms.push(square_width / width);
            transforms.push(square_height / height);
        }
    }
    return transforms;
}

auto ShadowUniformSource::Evaluate(ref<dyn<UniformUpdateContext>>,
                                   mut_ref<dyn<UniformValueSink>> sink) const
    -> Result<empty, UniformError> {
    using Output = ShadowUniformOutput;
    UniformWriter writer(sink);

    // kShadowViewCount views
    array<float, 24 * 16>                             views {};
    array<float, 24 * 4>                              atlas {};
    array<float, 96>                                  cascades {};
    array<float, 12>                                  cascade_atlas {};
    array<float, kLightingV1Slots.to_primitive()>     slots {};
    array<float, kLightingV1Slots.to_primitive() * 4> point_projections {};
    array<float, kLightingV1Slots.to_primitive() * 4> pcss_params {};
    const bool                                        soft = PcssActive(m_quality, m_pcss);
    for (usize slot {}; slot < kLightingV1Slots; ++slot) slots[slot] = -1.0f;
    for (usize value {};
         value < rstd::cmp::min(kShadowViewCount * usize(4), m_atlas_transforms.len());
         ++value)
        atlas[value] = m_atlas_transforms[value];

    const auto      camera_transform = m_camera->RenderTransforms();
    Eigen::Vector3d forward          = camera_transform.center - camera_transform.eye;
    const bool      camera_ok        = forward.allFinite() && forward.squaredNorm() > 1e-12;
    if (camera_ok) forward.normalize();

    const auto lights = SceneLights(*m_scene);
    bool       have_cascades {};
    // a light's views go in the Lighting V1 slot it takes in LightUniformSource
    const auto lighting = LightingV1Slots(lights.as_slice(), m_limits);
    for (usize slot {}; slot < lighting.len(); ++slot) {
        const auto& light = *lights[lighting[slot]];
        const auto  first = light.desc().shadow_view;
        if (first < i32()) continue;
        const auto view = usize(rstd::as_cast<rstd::size_t>(first.to_primitive()));
        if (light.type() == SceneLightType::Point) {
            if (view + usize(6) > kShadowViewCount) continue;
            const double fov = PointShadowFieldOfView(m_quality);
            const double focal =
                1.0 / std::tan(fov * 0.5 * 3.14159265358979323846 / 180.0);
            const auto scale = soft ? PointFaceScale(light, m_quality, focal)
                                    : array<double, 2> { focal, focal };
            auto matrices = PointMatrices(light, fov, scale);
            if (matrices.is_none()) continue;
            if (soft) {
                pcss_params[slot * usize(4)] =
                    light.desc().penumbra * static_cast<float>(kPcssPointPenumbraScale);
                pcss_params[slot * usize(4) + usize(1)] = static_cast<float>(scale[usize()]);
                pcss_params[slot * usize(4) + usize(2)] = static_cast<float>(scale[usize(1)]);
            }
            for (usize value {}; value < usize(96); ++value)
                views[view * usize(16) + value] = (*matrices)[value];
            // the lookup's projection: depth = (z * x + y) / (z * z' + w), nearer deeper
            const auto   depths                = PointDepths(light);
            const double nearz                 = depths[usize()];
            const double farz                  = depths[usize(1)];
            point_projections[slot * usize(4)] = static_cast<float>(nearz / (farz - nearz));
            point_projections[slot * usize(4) + usize(1)] =
                static_cast<float>(nearz * farz / (farz - nearz));
            point_projections[slot * usize(4) + usize(2)] = -1.0f;
            slots[slot] = static_cast<float>(first.to_primitive());
            continue;
        }
        if (light.type() == SceneLightType::Spot) {
            if (view >= kShadowViewCount) continue;
            auto matrix = SpotMatrix(light);
            if (matrix.is_none()) continue;
            for (usize value {}; value < usize(16); ++value)
                views[view * usize(16) + value] = (*matrix)[value];
            // the depth terms of its view, as a point light's
            const double spot_far = std::max(static_cast<double>(light.radius()), kShadowNear + 0.01);
            point_projections[slot * usize(4)] =
                static_cast<float>(kShadowNear / (spot_far - kShadowNear));
            point_projections[slot * usize(4) + usize(1)] =
                static_cast<float>(kShadowNear * spot_far / (spot_far - kShadowNear));
            point_projections[slot * usize(4) + usize(2)] = -1.0f;
            if (soft) {
                // the cone's tangent against tan(60 degrees), as the penumbra reaches the cone's edge
                const double cone = std::acos(
                    std::clamp(static_cast<double>(light.desc().outer_cone_cos), -1.0, 1.0));
                const double reach = std::clamp(std::tan(cone) / std::sqrt(3.0), 0.0, 1.0);
                pcss_params[slot * usize(4)] = static_cast<float>(
                    reach * static_cast<double>(light.desc().penumbra) * kPcssPenumbraScale);
            }
            slots[slot] = static_cast<float>(first.to_primitive());
            continue;
        }
        if (light.type() != SceneLightType::Directional || ! camera_ok) continue;
        if (view + usize(3) > kShadowViewCount) continue;
        auto matrices =
            CascadeMatrices(light, camera_transform.eye, forward, ShadowTileSize(m_quality));
        if (matrices.is_none()) continue;
        for (usize value {}; value < usize(48); ++value)
            views[view * usize(16) + value] = (*matrices)[value];
        slots[slot] = static_cast<float>(first.to_primitive());
        if (soft) {
            // each cascade's depth over its width: its filter is as wide as the depth between the
            // blocker and the receiver says, of the width of the square it fills
            constexpr double defaults[3] { 3.0, 10.0, 100.0 };
            double           widths[3] {};
            for (int cascade = 0; cascade < 3; ++cascade) {
                const float authored = light.desc().cascade_distances[cascade];
                widths[cascade]      = authored > 0.0f ? static_cast<double>(authored)
                                                       : defaults[cascade];
            }
            const double depths[3] { widths[1] * 4.0,
                                     widths[1] * 4.0,
                                     std::max(widths[2] * 1.5, widths[1] * 4.0) };
            pcss_params[slot * usize(4)] = static_cast<float>(
                static_cast<double>(light.desc().penumbra) * kPcssPenumbraScale);
            for (int cascade = 0; cascade < 3; ++cascade)
                pcss_params[slot * usize(4) + usize(1 + cascade)] =
                    static_cast<float>(depths[cascade] / widths[cascade]);
        }
        if (! have_cascades) {
            for (usize value {}; value < usize(48); ++value) cascades[value] = (*matrices)[value];
            for (usize value {}; value < usize(12); ++value)
                cascade_atlas[value] = atlas[view * usize(4) + value];
            have_cascades = true;
        }
    }

    writer.Write(ToUniformOutput(Output::ViewProjectionMatrices),
                 UniformValue::fromMatrixArray(
                     cascades.data(), u32(4), u32(4), usize(6), UniformMatrixStorage::ColumnMajor));
    writer.Write(Output::AtlasTransforms, cascade_atlas);
    writer.Write(
        ToUniformOutput(Output::Views),
        UniformValue::fromMatrixArray(
            views.data(), u32(4), u32(4), kShadowViewCount, UniformMatrixStorage::ColumnMajor));
    writer.Write(Output::ViewAtlasTransforms, atlas);
    writer.Write(Output::LightViews, slots);
    writer.Write(Output::PointProjections, point_projections);
    writer.Write(Output::PcssParams, pcss_params);
    return writer.Finish();
}

auto TextureUniformSource::Describe(mut_ref<dyn<UniformBindingSink>> sink) const
    -> Result<empty, UniformError> {
    auto reduction = Bind(sink,
                          TextureUniformOutput::ReductionScale,
                          "g_TextureReductionScale"_str,
                          UniformValueShape::Float(u32(1)));
    if (reduction.is_err()) return reduction;
    for (usize index {}; index < WE_GLTEX_NAMES.len(); ++index) {
        auto resolution = Bind(sink,
                               TextureResolutionOutput(index.to_primitive()),
                               WE_GLTEX_RESOLUTION_NAMES[index],
                               UniformValueShape::Float(u32(4)));
        if (resolution.is_err()) return resolution;
        auto mipmap = Bind(sink,
                           TextureMipmapOutput(index.to_primitive()),
                           WE_GLTEX_MIPMAPINFO_NAMES[index],
                           UniformValueShape::Float(u32(1)));
        if (mipmap.is_err()) return mipmap;
        auto rotation = Bind(sink,
                             TextureRotationOutput(index.to_primitive()),
                             WE_GLTEX_ROTATION_NAMES[index],
                             UniformValueShape::Float(u32(4)));
        if (rotation.is_err()) return rotation;
        auto translation = Bind(sink,
                                TextureTranslationOutput(index.to_primitive()),
                                WE_GLTEX_TRANSLATION_NAMES[index],
                                UniformValueShape::Float(u32(2)));
        if (translation.is_err()) return translation;
        auto texel = Bind(sink,
                          TextureTexelOutput(index.to_primitive()),
                          WE_GLTEX_TEXEL_NAMES[index],
                          UniformValueShape::Float(u32(4)));
        if (texel.is_err()) return texel;
    }
    return Ok(empty {});
}

auto TextureUniformSource::Version(ref<dyn<UniformUpdateContext>> context) const -> u64 {
    return context->Frame()->revision;
}

auto TextureUniformSource::Evaluate(ref<dyn<UniformUpdateContext>> context,
                                    mut_ref<dyn<UniformValueSink>> sink) const
    -> Result<empty, UniformError> {
    UniformWriter writer(sink);
    // Authored pixel offsets use unreduced texture coordinates; no global reduction is applied.
    writer.Write(TextureUniformOutput::ReductionScale, 1.0f);
    auto resources = context->Resources();
    for (usize index {}; index < WE_GLTEX_NAMES.len(); ++index) {
        auto texture = resources->Texture(index);
        if (texture.is_none()) continue;
        if (texture->has_extent) {
            writer.Write(TextureResolutionOutput(index.to_primitive()),
                         array<float, 4> { texture->source_extent[usize(0)],
                                           texture->source_extent[usize(1)],
                                           texture->sample_extent[usize(0)],
                                           texture->sample_extent[usize(1)] });
            const auto width  = texture->sample_extent[usize(0)];
            const auto height = texture->sample_extent[usize(1)];
            writer.Write(TextureTexelOutput(index.to_primitive()),
                         array<float, 4> { width > 0.0f ? 1.0f / width : 0.0f,
                                           height > 0.0f ? 1.0f / height : 0.0f,
                                           width,
                                           height });
        }
        if (texture->has_mipmap) {
            writer.Write(TextureMipmapOutput(index.to_primitive()), texture->mipmap_level);
        }
        writer.Write(TextureRotationOutput(index.to_primitive()), texture->rotation);
        writer.Write(TextureTranslationOutput(index.to_primitive()), texture->translation);
    }
    return writer.Finish();
}

auto ParticleTrailUniformSource::Describe(mut_ref<dyn<UniformBindingSink>> sink) const
    -> Result<empty, UniformError> {
    return Bind(sink,
                ParticleTrailUniformOutput::RenderVar0,
                G_RENDERVAR0,
                UniformValueShape::Float(u32(4)));
}

auto ParticleTrailUniformSource::Version(ref<dyn<UniformUpdateContext>> context) const -> u64 {
    return context->Frame()->revision;
}

auto ParticleTrailUniformSource::Evaluate(ref<dyn<UniformUpdateContext>>,
                                          mut_ref<dyn<UniformValueSink>> sink) const
    -> Result<empty, UniformError> {
    UniformWriter writer(sink);
    writer.Write(ParticleTrailUniformOutput::RenderVar0, m_state->render_var);
    return writer.Finish();
}

auto PuppetUniformSource::Describe(mut_ref<dyn<UniformBindingSink>> sink) const
    -> Result<empty, UniformError> {
    auto bones = Bind(sink,
                      PuppetUniformOutput::Bones,
                      G_BONES,
                      UniformValueShape::MatrixArray(u32(4), u32(4), usize(1), usize(256)));
    if (bones.is_err()) return Err(rstd::move(bones).unwrap_err_unchecked());
    return Bind(sink,
                PuppetUniformOutput::BlendMap,
                G_BLENDMAP,
                UniformValueShape::FloatRange(u32(4), u32(1024)));
}

auto PuppetUniformSource::Version(ref<dyn<UniformUpdateContext>> context) const -> u64 {
    // The pose is generated here, once per frame, and Evaluate reuses it.
    m_layer->Pose(context->Frame()->elapsed.to_primitive());
    return u64(m_layer->PoseVersion());
}

auto PuppetUniformSource::Evaluate(ref<dyn<UniformUpdateContext>> context,
                                   mut_ref<dyn<UniformValueSink>> sink) const
    -> Result<empty, UniformError> {
    UniformWriter writer(sink);
    const double  time = context->Frame()->elapsed.to_primitive();
    if (writer.Wants(PuppetUniformOutput::Bones)) {
        auto matrices = m_layer->Pose(time);
        if (! matrices.is_empty()) {
            // Written from the pose itself: no copy of up to 256 matrices into a value.
            writer.WriteView(ToUniformOutput(PuppetUniformOutput::Bones),
                             UniformValueView { matrices[usize()].data(),
                                                matrices.len() * usize(16),
                                                UniformValueLayout::Matrix(
                                                    u32(4),
                                                    u32(4),
                                                    matrices.len(),
                                                    UniformMatrixStorage::ColumnMajor) });
        }
    }
    if (writer.Wants(PuppetUniformOutput::BlendMap)) {
        auto blend_map = m_layer->TextureChannelBlendMap(time);
        if (! blend_map.is_empty()) {
            auto layout           = UniformValueLayout::Linear(blend_map.len());
            layout.zero_fill_tail = true;
            writer.WriteView(ToUniformOutput(PuppetUniformOutput::BlendMap),
                             UniformValueView { blend_map.as_raw_ptr(), blend_map.len(), layout });
        }
    }
    return writer.Finish();
}

} // namespace owe
