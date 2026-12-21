export module wescene.pkg.parse:uniform_source;
export import owe.scene_audio_response;
import rstd;
import wescene.json;
import wescene.pkg.puppet;
import wescene.scene;
import wescene.pkg.scene_obj;
import :global_uniform;
import :particle_runtime;

using namespace rstd::prelude;
using rstd::collections::HashMap;
using rstd::sync::Arc;

export namespace owe
{

enum class BatchedModelUniformOutput : rstd::uint32_t
{
    Models,
    Views,
};

enum class BatchedObjectUniformOutput : rstd::uint32_t
{
    Models,
    Normals,
};

enum class TransformUniformOutput : rstd::uint32_t
{
    ModelInverse,
    Model,
    NormalModel,
    AlternateModel,
    ModelViewProjection,
    ModelViewProjectionInverse,
    EyePosition,
    EffectModel,
    EffectModelViewProjection,
    EffectModelViewProjectionInverse,
    LayerModel,
    EffectTextureViewProjection,
    EffectTextureViewProjectionInverse,
    ViewProjection,
    ViewRight,
    ViewUp,
    ViewForward,
    OrientationRight,
    OrientationUp,
    OrientationForward,
};

enum class FrameUniformOutput : rstd::uint32_t
{
    Time,
    FrameTime,
    DayTime,
    PointerPosition,
    PointerPositionLast,
    ParallaxPosition,
    TexelSize,
    TexelSizeHalf,
    Screen,
    AmbientColor,
    SkylightColor,
};

enum class LightUniformOutput : rstd::uint32_t
{
    Position,
    ColorLegacy,
    ColorRadius,
    DirectionType,
    ConeExponent,
    CastShadow,
    // Lighting V1's own slots (kLightingV1Slots), for the lights the light config counts
    LightingV1ColorRadius,
    LightingV1Position,
    LightingV1DirectionType,
    LightingV1ConeExponent,
    LightingV1CastShadow,
};

// How many lights Lighting V1 lights: Wallpaper Engine's lights every light its light config
// counts, not only the first four (the old arrays' four).
inline constexpr usize kLightingV1Slots { 8 };

enum class ShadowUniformOutput : rstd::uint32_t
{
    // the first shadowed directional light's cascades, as Wallpaper Engine's casters read them
    ViewProjectionMatrices,
    AtlasTransforms,
    // every shadowed light's views (kShadowViewCount), their atlas squares, and each light slot's
    // first view (-1 without a shadow map), for Lighting V1's slots
    Views,
    ViewAtlasTransforms,
    LightViews,
    // each Lighting V1 slot's point light depth terms for the stock point lookup
    PointProjections,
};

inline constexpr usize kShadowViewCount { 24 };

// Wallpaper Engine's shadow quality setting, numbered as its shaders number it
// (LIGHTS_SHADOW_MAPPING_QUALITY). Medium is owe's default.
enum class ShadowQuality : rstd::uint8_t
{
    Low    = 1,
    Medium = 2,
    High   = 3,
    Ultra  = 4,
};

// Each shadow view's square of the atlas: 256 pixels at low and medium shadows, 512 at high, 1024
// at ultra.
constexpr int ShadowTileSize(ShadowQuality quality) {
    return quality == ShadowQuality::Ultra ? 1024 : quality == ShadowQuality::High ? 512 : 256;
}

// How wide a point light's six views are, in degrees: wider than a cube's faces by what the stock
// lookup's compensation (0.47 at low and medium, 0.48 at high, 0.49 at ultra) undoes.
constexpr double PointShadowFieldOfView(ShadowQuality quality) {
    return quality == ShadowQuality::Ultra ? 91.2 : quality == ShadowQuality::High ? 92.0 : 94.0;
}

enum class ColorUniformOutput : rstd::uint32_t
{
    Color4,
    Color,
    Alpha,
};

enum class AudioUniformOutput : rstd::uint32_t
{
    Spectrum16Left,
    Spectrum16Right,
    Spectrum32Left,
    Spectrum32Right,
    Spectrum64Left,
    Spectrum64Right,
};

enum class TextureUniformOutput : rstd::uint32_t
{
    Resolution0    = 0,
    Mipmap0        = 16,
    Rotation0      = 32,
    Translation0   = 48,
    Texel0         = 64,
    ReductionScale = 80,
};

enum class ParticleTrailUniformOutput : rstd::uint32_t
{
    RenderVar0,
};

enum class PuppetUniformOutput : rstd::uint32_t
{
    Bones,
    BlendMap,
};

template<typename Output>
inline auto ToUniformOutput(Output output) -> UniformOutputId {
    return { .value = u32(static_cast<rstd::uint32_t>(output)) };
}

inline auto TextureResolutionOutput(rstd::size_t index) -> UniformOutputId {
    const auto value = static_cast<rstd::uint32_t>(TextureUniformOutput::Resolution0) +
                       static_cast<rstd::uint32_t>(index);
    return { .value = u32(value) };
}

inline auto TextureMipmapOutput(rstd::size_t index) -> UniformOutputId {
    const auto value = static_cast<rstd::uint32_t>(TextureUniformOutput::Mipmap0) +
                       static_cast<rstd::uint32_t>(index);
    return { .value = u32(value) };
}

inline auto TextureRotationOutput(rstd::size_t index) -> UniformOutputId {
    const auto value = static_cast<rstd::uint32_t>(TextureUniformOutput::Rotation0) +
                       static_cast<rstd::uint32_t>(index);
    return { .value = u32(value) };
}

inline auto TextureTranslationOutput(rstd::size_t index) -> UniformOutputId {
    const auto value = static_cast<rstd::uint32_t>(TextureUniformOutput::Translation0) +
                       static_cast<rstd::uint32_t>(index);
    return { .value = u32(value) };
}

inline auto TextureTexelOutput(rstd::size_t index) -> UniformOutputId {
    const auto value = static_cast<rstd::uint32_t>(TextureUniformOutput::Texel0) +
                       static_cast<rstd::uint32_t>(index);
    return { .value = u32(value) };
}

struct UniformCameraParallax {
    bool  enable { false };
    float amount { 0.5f };
    float delay { 0.1f };
    float mouse_influence { 0.0f };
};

struct UniformCameraShake {
    bool  enable { false };
    float amplitude { 0.0f };
    float speed { 0.0f };
    float roughness { 1.0f };

    auto Sample(float runtime, bool orthographic, float height) const -> Eigen::Vector3d;
};

// Wallpaper Engine 2.9's sprite layer (a billboard in a 3D scene, drawn by billboard4 with SPRITE): the
// properties of the layer that decide the world frame its quad is drawn in (g_AltModelMatrix).
struct SpriteLayerParams {
    float                size { 1.0f };      // the width, in the layer's world units
    i32                  orientation { 0 };  // 0 screen aligned, 1 cylindrical, 2 fixed
    array<float, 3>      axis { 0.0f, 1.0f, 0.0f }; // cylindrical: the turning axis; fixed: the facing
    bool                 world_space { true };      // the axis is a world direction, else the layer's
    float                rotation { 0.0f };         // degrees, about the facing (not cylindrical)
    bool                 camera_relative { false }; // moves with the camera
    bool                 orient_to_center { false };// screen aligned: the top points at the screen's centre
    array<float, 2>      pivot { 0.5f, 0.5f };      // the point of the image at the layer's origin
    float                aspect { 1.0f };           // the image's height over its width
};

// The camera: its axes in the world (view-space rows of the view matrix), eye, view matrix, and whether it is
// orthographic (it then has no eye to face).
struct SpriteLayerView {
    Eigen::Vector3d right { 1.0, 0.0, 0.0 };
    Eigen::Vector3d up { 0.0, 1.0, 0.0 };
    Eigen::Vector3d forward { 0.0, 0.0, -1.0 };
    Eigen::Vector3d eye { 0.0, 0.0, 0.0 };
    Eigen::Matrix4d view { Eigen::Matrix4d::Identity() };
    bool            orthographic { false };
};

// A sprite's world frame (wallpaper64.exe FUN_140284720 and the draw FUN_140285860): the quad's x axis is the
// sprite's right times its width, y its up times its height, z the direction it faces, the translation the
// layer's origin with the pivot's offset. `layer` is the layer's world matrix (axes in the columns).
auto SpriteLayerFrame(const SpriteLayerParams&, const Eigen::Matrix4d& layer, const SpriteLayerView&) -> Eigen::Matrix4d;

struct UniformNodeConfigDraft {
    bool                          configured { false };
    i32                           object_id { 0 };
    wpscene::ParallaxDepthBinding parallax;
    bool                          propagate_parallax_to_children { true };
    bool                          ride_parent_parallax { false };
    bool                          use_camera_eye_position { false };
    Option<array<float, 3>>       eye_position_override;
    bool                          vertices_in_world_space { false };
    Option<Arc<SceneNode>>        effect_projection_node;
    array<float, 2>               effect_projection_size { 0.0f, 0.0f };
    Option<SpriteLayerParams>          sprite; // a sprite layer: g_AltModelMatrix is its world frame

    void SetParallaxContract(wpscene::ParallaxDepthBinding binding, i32 owner = i32(),
                             bool propagate_to_children = true);
};

class UniformCameraResolver {
public:
    explicit UniformCameraResolver(Arc<SceneCamera> active_camera)
        : m_active_camera(rstd::move(active_camera)) {}
    UniformCameraResolver(Arc<SceneCamera> active_camera, Arc<SceneCameraRegistry> cameras)
        : m_cameras(Some(rstd::move(cameras))), m_active_camera(rstd::move(active_camera)) {}

    void Add(String name, Arc<SceneCamera> camera);

    auto Resolve(const SceneNode& node) const -> Option<mut_ref<SceneCamera>>;
    auto Active() const -> mut_ref<SceneCamera>;

private:
    Option<Arc<SceneCameraRegistry>>  m_cameras;
    HashMap<String, Arc<SceneCamera>> m_local_cameras;
    Arc<SceneCamera>                  m_active_camera;
};

struct UniformNodeState {
    Arc<SceneNode>                node;
    Arc<UniformCameraResolver>    camera_resolver;
    i32                           object_id { 0 };
    wpscene::ParallaxDepthBinding parallax;
    bool                          propagate_parallax_to_children { true };
    bool                          ride_parent_parallax { false };
    bool                          use_camera_eye_position { false };
    Option<array<float, 3>>       eye_position_override;
    bool                          vertices_in_world_space { false };
    Option<Arc<SceneNode>>        effect_projection_node;
    array<float, 2>               effect_projection_size { 0.0f, 0.0f };
    Option<SpriteLayerParams>          sprite;

    UniformNodeState(Arc<SceneNode> value, Arc<UniformCameraResolver> resolver)
        : node(rstd::move(value)), camera_resolver(rstd::move(resolver)) {}
};

struct UniformFrameInputs {
    array<float, 2>      pointer { 0.5f, 0.5f };
    array<float, 2>      pointer_last { 0.5f, 0.5f };
    scene_audio::Buffers audio;
};

class UniformSceneState {
public:
    explicit UniformSceneState(Arc<AudioResponseDemand> demand)
        : m_audio_demand(rstd::move(demand)) {}

    void SetNodeState(SceneNodeId, Arc<UniformNodeState>);
    void RegisterNodeParallaxContract(const SceneNode&, i32, const wpscene::ParallaxDepthBinding&);
    bool RemoveNodeState(SceneNodeId);
    void RemoveNodeParallaxContract(const SceneNode&);
    bool SetEffectProjectionSize(SceneNodeId, array<float, 2>);
    bool SetObjectParallaxDepth(i32, array<float, 2>);
    bool SetNodeParallaxDepth(const SceneNode&, array<float, 2>);
    bool ApplyObjectParallaxDepth(i32, const Json&);
    auto NodeParallaxDepth(const SceneNode&) const -> Option<array<float, 2>>;
    auto FindNodeState(const SceneNode*) const -> const UniformNodeState*;
    auto ComputeParallaxOffset(const UniformNodeState&, const SceneCamera&,
                               SceneRenderViewKind) const -> array<float, 2>;

    UniformCameraParallax&       CameraParallax() noexcept { return m_camera_parallax; }
    const UniformCameraParallax& CameraParallax() const noexcept { return m_camera_parallax; }
    float                        MouseParallaxInfluence() const noexcept {
        return m_mouse_parallax ? m_camera_parallax.mouse_influence : 0.0f;
    }
    void                      SetMouseParallax(bool enabled) { m_mouse_parallax = enabled; }
    UniformCameraShake&       CameraShake() noexcept { return m_camera_shake; }
    const UniformCameraShake& CameraShake() const noexcept { return m_camera_shake; }
    const UniformFrameInputs& Inputs() const noexcept { return m_inputs; }
    array<float, 2>           Ortho() const noexcept { return m_ortho; }
    array<float, 3>           AmbientColor() const { return m_ambient_color; }
    array<float, 3>           SkylightColor() const { return m_skylight_color; }
    void                      SetAmbientColor(array<float, 3> color) { m_ambient_color = color; }
    void                      SetSkylightColor(array<float, 3> color) { m_skylight_color = color; }

    void SetOrtho(float width, float height) { m_ortho = { width, height }; }
    void SetOrthographicImplicitParallax(bool enabled) {
        m_orthographic_implicit_parallax = enabled;
    }
    void SetPointerInput(double, double);
    void SetAudioSpectrum(const scene_audio::Buffers&);
    void Advance(const SceneFrame&);
    void ApplyUserProperty(ref<str>, const Json&);
    auto AcquireAudioResponse() const -> Box<dyn<UniformBindingLease>> {
        return m_audio_demand->Acquire();
    }

private:
    static u64 Key(SceneNodeId node) {
        const auto generation = static_cast<rstd::uint64_t>(node.generation.to_primitive());
        const auto index      = static_cast<rstd::uint64_t>(node.index.to_primitive());
        return u64((generation << 32U) | index);
    }

    HashMap<u64, Arc<UniformNodeState>>              m_nodes;
    HashMap<const SceneNode*, Arc<UniformNodeState>> m_nodes_by_address;
    HashMap<i32, Vec<Arc<UniformNodeState>>>         m_nodes_by_object;
    HashMap<i32, array<float, 2>>                    m_object_parallax_depths;
    HashMap<const SceneNode*, i32>                   m_parallax_owners;
    HashMap<i32, usize>                              m_parallax_owner_counts;
    HashMap<const SceneNode*, array<float, 2>>       m_node_parallax_depths;

    auto LogicalParallaxState(const UniformNodeState&) const -> const UniformNodeState*;
    auto ParentParallaxState(const UniformNodeState&) const -> const UniformNodeState*;

    UniformFrameInputs       m_inputs;
    UniformCameraParallax    m_camera_parallax;
    UniformCameraShake       m_camera_shake;
    array<float, 3>          m_ambient_color {};
    array<float, 3>          m_skylight_color {};
    bool                     m_orthographic_implicit_parallax { false };
    bool                     m_mouse_parallax { true };
    array<float, 2>          m_ortho { 1920.0f, 1080.0f };
    array<float, 2>          m_pointer_input { 0.5f, 0.5f };
    Arc<AudioResponseDemand> m_audio_demand;
};

class UniformRuntimeInput {
public:
    explicit UniformRuntimeInput(Arc<UniformSceneState> state): m_state(rstd::move(state)) {}

    void SetPointerInput(double x, double y) { m_state->SetPointerInput(x, y); }
    void SetMouseParallax(bool enabled) { m_state->SetMouseParallax(enabled); }
    void SetAudioSpectrum(const scene_audio::Buffers& buffers) {
        m_state->SetAudioSpectrum(buffers);
    }

private:
    Arc<UniformSceneState> m_state;
};

class UniformRuntimeSystem {
public:
    UniformRuntimeSystem(Arc<UniformSceneState> state, Scene& scene, bool orthographic)
        : m_state(rstd::move(state)), m_scene(scene), m_orthographic(orthographic) {}

    void Update(ref<SceneFrame> frame);

private:
    Arc<UniformSceneState> m_state;
    Scene&                 m_scene;
    bool                   m_orthographic;
};

class TransformUniformSource {
public:
    TransformUniformSource(Arc<UniformSceneState> state, Arc<UniformNodeState> node)
        : m_state(rstd::move(state)), m_node(rstd::move(node)) {}

    auto Describe(mut_ref<dyn<UniformBindingSink>>) const -> Result<empty, UniformError>;
    auto Version(ref<dyn<UniformUpdateContext>>) const -> u64;
    auto Evaluate(ref<dyn<UniformUpdateContext>>, mut_ref<dyn<UniformValueSink>>) const
        -> Result<empty, UniformError>;
    auto AcquireBindingLease() const -> Option<Box<dyn<UniformBindingLease>>> { return None(); }

private:
    Arc<UniformSceneState> m_state;
    Arc<UniformNodeState>  m_node;
};

// The model matrices of the objects of one batched shadow-caster draw, in g_OweModelMatrices, and
// the number of views each of them is drawn into, g_OweShadowViews (see StartCasterViewsAtTheirLight).
// An object that is not shown gets a matrix that collapses it.
class BatchedModelUniformSource {
public:
    BatchedModelUniformSource(Arc<UniformSceneState> state, Vec<SceneNode*> nodes, u32 views)
        : m_state(rstd::move(state)), m_nodes(rstd::move(nodes)), m_views(views) {}

    auto Describe(mut_ref<dyn<UniformBindingSink>>) const -> Result<empty, UniformError>;
    auto Version(ref<dyn<UniformUpdateContext>>) const -> u64;
    auto Evaluate(ref<dyn<UniformUpdateContext>>, mut_ref<dyn<UniformValueSink>>) const
        -> Result<empty, UniformError>;
    auto AcquireBindingLease() const -> Option<Box<dyn<UniformBindingLease>>> { return None(); }

private:
    Arc<UniformSceneState> m_state;
    Vec<SceneNode*>        m_nodes;
    u32                    m_views;
};

// The model and normal matrices of the objects of one batched scene draw (g_OweInstanceModel and
// g_OweInstanceNormal).
// Whether a scene shader's only per-object uniforms are the model and normal matrices, so that a run of
// objects of one mesh can be drawn as one instanced draw (OWE_SCENE_BATCH).
bool ObjectBatchable(const SceneShader& shader);

class BatchedObjectUniformSource {
public:
    BatchedObjectUniformSource(Arc<UniformSceneState> state, Vec<SceneNode*> nodes)
        : m_state(rstd::move(state)), m_nodes(rstd::move(nodes)) {}

    auto Describe(mut_ref<dyn<UniformBindingSink>>) const -> Result<empty, UniformError>;
    auto Version(ref<dyn<UniformUpdateContext>>) const -> u64;
    auto Evaluate(ref<dyn<UniformUpdateContext>>, mut_ref<dyn<UniformValueSink>>) const
        -> Result<empty, UniformError>;
    auto AcquireBindingLease() const -> Option<Box<dyn<UniformBindingLease>>> { return None(); }

private:
    Arc<UniformSceneState> m_state;
    Vec<SceneNode*>        m_nodes;
};

class FrameUniformSource {
public:
    explicit FrameUniformSource(Arc<UniformSceneState> state): m_state(rstd::move(state)) {}

    auto Describe(mut_ref<dyn<UniformBindingSink>>) const -> Result<empty, UniformError>;
    auto Version(ref<dyn<UniformUpdateContext>>) const -> u64;
    auto Evaluate(ref<dyn<UniformUpdateContext>>, mut_ref<dyn<UniformValueSink>>) const
        -> Result<empty, UniformError>;
    auto AcquireBindingLease() const -> Option<Box<dyn<UniformBindingLease>>> { return None(); }

private:
    Arc<UniformSceneState> m_state;
};

class AudioUniformSource {
public:
    explicit AudioUniformSource(Arc<UniformSceneState> state): m_state(rstd::move(state)) {}

    auto Describe(mut_ref<dyn<UniformBindingSink>>) const -> Result<empty, UniformError>;
    auto Version(ref<dyn<UniformUpdateContext>>) const -> u64;
    auto Evaluate(ref<dyn<UniformUpdateContext>>, mut_ref<dyn<UniformValueSink>>) const
        -> Result<empty, UniformError>;
    auto AcquireBindingLease() const -> Option<Box<dyn<UniformBindingLease>>>;

private:
    Arc<UniformSceneState> m_state;
};

class ColorUniformSource {
public:
    explicit ColorUniformSource(Arc<SceneNode> node): m_node(rstd::move(node)) {}

    auto Describe(mut_ref<dyn<UniformBindingSink>>) const -> Result<empty, UniformError>;
    auto Version(ref<dyn<UniformUpdateContext>>) const -> u64;
    auto Evaluate(ref<dyn<UniformUpdateContext>>, mut_ref<dyn<UniformValueSink>>) const
        -> Result<empty, UniformError>;
    auto AcquireBindingLease() const -> Option<Box<dyn<UniformBindingLease>>> { return None(); }

private:
    Arc<SceneNode> m_node;
};

// How many lights of each kind the newer light interface (Lighting V1) gets: the scene's
// general.lightconfig, all 0 without one.
struct LightKindLimits {
    u32 point {};
    u32 spot {};
    u32 directional {};
    u32 tube {};
};

class LightUniformSource {
public:
    // Without limits, every light shows through the newer interface too.
    explicit LightUniformSource(ref<Scene> scene, Option<LightKindLimits> limits = None())
        : m_scene(scene), m_limits(rstd::move(limits)) {}

    auto Describe(mut_ref<dyn<UniformBindingSink>>) const -> Result<empty, UniformError>;
    auto Version(ref<dyn<UniformUpdateContext>>) const -> u64;
    auto Evaluate(ref<dyn<UniformUpdateContext>>, mut_ref<dyn<UniformValueSink>>) const
        -> Result<empty, UniformError>;
    auto AcquireBindingLease() const -> Option<Box<dyn<UniformBindingLease>>> { return None(); }

private:
    ref<Scene>              m_scene;
    Option<LightKindLimits> m_limits;
};

// Each shadow view's square of an atlas `width` by `height` pixels, in its texture coordinates (x,
// y, width, height) for views from `view_offset` on. A point light's six views all hold the one
// square of the six, whole: the lookup picks its face itself, a half of it across and a third down
// (0.5 and 0.3333 of the square), though the faces are drawn floor(tile / 3) rows high, so the
// third of the square is a row and a third tall to the lookup and a row to the casters.
auto ShadowAtlasTransforms(slice<SceneShadowDefinition> definitions, float width, float height)
    -> Vec<float>;

class ShadowUniformSource {
public:
    // `scene`'s lights and `limits` as LightUniformSource has them, so each light's views go in its
    // Lighting V1 slot; `atlas_transforms` holds each view's square of the atlas (x, y, width,
    // height, in its texture coordinates).
    ShadowUniformSource(Arc<SceneCamera> camera, ref<Scene> scene, Vec<float> atlas_transforms,
                        ShadowQuality           quality = ShadowQuality::Medium,
                        Option<LightKindLimits> limits  = None())
        : m_camera(rstd::move(camera)),
          m_scene(scene),
          m_atlas_transforms(rstd::move(atlas_transforms)),
          m_quality(quality),
          m_limits(rstd::move(limits)) {}

    auto Describe(mut_ref<dyn<UniformBindingSink>>) const -> Result<empty, UniformError>;
    auto Version(ref<dyn<UniformUpdateContext>>) const -> u64;
    auto Evaluate(ref<dyn<UniformUpdateContext>>, mut_ref<dyn<UniformValueSink>>) const
        -> Result<empty, UniformError>;
    auto AcquireBindingLease() const -> Option<Box<dyn<UniformBindingLease>>> { return None(); }

private:
    Arc<SceneCamera>        m_camera;
    ref<Scene>              m_scene;
    Vec<float>              m_atlas_transforms;
    ShadowQuality           m_quality;
    Option<LightKindLimits> m_limits;
};

class TextureUniformSource {
public:
    auto Describe(mut_ref<dyn<UniformBindingSink>>) const -> Result<empty, UniformError>;
    auto Version(ref<dyn<UniformUpdateContext>>) const -> u64;
    auto Evaluate(ref<dyn<UniformUpdateContext>>, mut_ref<dyn<UniformValueSink>>) const
        -> Result<empty, UniformError>;
    auto AcquireBindingLease() const -> Option<Box<dyn<UniformBindingLease>>> { return None(); }
};

class ParticleTrailUniformSource {
public:
    explicit ParticleTrailUniformSource(Arc<ParticleTrailUniformState> state)
        : m_state(rstd::move(state)) {}

    auto Describe(mut_ref<dyn<UniformBindingSink>>) const -> Result<empty, UniformError>;
    auto Version(ref<dyn<UniformUpdateContext>>) const -> u64;
    auto Evaluate(ref<dyn<UniformUpdateContext>>, mut_ref<dyn<UniformValueSink>>) const
        -> Result<empty, UniformError>;
    auto AcquireBindingLease() const -> Option<Box<dyn<UniformBindingLease>>>;

private:
    Arc<ParticleTrailUniformState> m_state;
};

class PuppetUniformSource {
public:
    explicit PuppetUniformSource(Arc<PuppetLayer> layer): m_layer(rstd::move(layer)) {}

    auto Describe(mut_ref<dyn<UniformBindingSink>>) const -> Result<empty, UniformError>;
    auto Version(ref<dyn<UniformUpdateContext>>) const -> u64;
    auto Evaluate(ref<dyn<UniformUpdateContext>>, mut_ref<dyn<UniformValueSink>>) const
        -> Result<empty, UniformError>;
    auto AcquireBindingLease() const -> Option<Box<dyn<UniformBindingLease>>> { return None(); }

private:
    Arc<PuppetLayer> m_layer;
};

} // namespace owe
