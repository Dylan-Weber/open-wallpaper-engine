module;
#include <rstd/enum.hpp>

export module wescene.script;
export import owe.scene_audio_response;
import wescene.core;
import wescene.json;
import rstd;
import wescene.scene;

using namespace rstd::prelude;
using rstd::path::PathBuf;
using rstd::sync::Arc;

export namespace owe::script
{

// --- shared value variant ----------------------------------------------------

// Result of a script's update() call, after coercion. The variant is a
// snapshot of what the JS code returned this frame; the actuator (in the
// renderer) reads it and writes into the bound C++ field.
struct ScalarValue {
    double v { 0.0 };
};
struct Vec2Value {
    double x { 0.0 }, y { 0.0 };
};
struct Vec3Value {
    double x { 0.0 }, y { 0.0 }, z { 0.0 };
};
struct Vec4Value {
    double x { 0.0 }, y { 0.0 }, z { 0.0 }, w { 0.0 };
};
struct ColorValue {
    double r { 0.0 }, g { 0.0 }, b { 0.0 };
};
struct StringValue {
    String s;
};
struct BoolValue {
    bool v { false };
};

class ScriptValue {
    RSTD_ENUM_DEFAULT(ScriptValue, (Empty), (Empty), (Scalar, (ScalarValue value;)),
                      (Bool, (BoolValue value;)), (Vec2, (Vec2Value value;)),
                      (Vec3, (Vec3Value value;)), (Vec4, (Vec4Value value;)),
                      (Color, (ColorValue value;)), (String, (StringValue value;)))
public:
    ScriptValue(ScalarValue value): ScriptValue(Scalar(rstd::move(value))) {}
    ScriptValue(BoolValue value): ScriptValue(Bool(rstd::move(value))) {}
    ScriptValue(Vec2Value value): ScriptValue(Vec2(rstd::move(value))) {}
    ScriptValue(Vec3Value value): ScriptValue(Vec3(rstd::move(value))) {}
    ScriptValue(Vec4Value value): ScriptValue(Vec4(rstd::move(value))) {}
    ScriptValue(ColorValue value): ScriptValue(Color(rstd::move(value))) {}
    ScriptValue(StringValue value): ScriptValue(String(rstd::move(value))) {}
};

struct BoneTransformData {
    float m[16] { 1.0f, 0.0f, 0.0f, 0.0f, 0.0f, 1.0f, 0.0f, 0.0f,
                  0.0f, 0.0f, 1.0f, 0.0f, 0.0f, 0.0f, 0.0f, 1.0f };
    float x() const { return m[12]; }
    float y() const { return m[13]; }
    float z() const { return m[14]; }
};

using BoneTranslation = BoneTransformData;
// A layer script's applyBonePhysicsImpulse or resetBonePhysicsSimulation.
struct BonePhysicsRequest {
    // the bone as the bone index resolver numbers it; None for every bone
    // with physics
    Option<uint32_t> bone;
    bool             reset { false };
    // the impulse: a movement (units a second) and a turn (degrees a sixtieth
    // of a second)
    array<float, 3> directional {};
    array<float, 3> angular {};
};

// A bone's origin or angles: three numbers.
struct BoneVector {
    float x {};
    float y {};
    float z {};
};

// A bone's origin and angles (radians) relative to its parent.
struct BoneLocalPose {
    BoneVector origin;
    BoneVector angles;
};

// Where an attachment of a layer's model or puppet is in the scene: its place,
// and its turn as a column-major 3x3 rotation.
struct AttachmentTransform {
    array<float, 3> origin {};
    array<float, 9> rotation { 1.0f, 0.0f, 0.0f, 0.0f, 1.0f, 0.0f, 0.0f, 0.0f, 1.0f };
};

// What kind of value a FieldScript is expected to produce. Set at parse
// time based on the field name's well-known type — see the per-field-kind
// table in the API doc.
enum class FieldKind
{
    Unknown,
    Scalar,
    Bool,
    Vec2,
    Vec3,
    Vec4,
    Color,
    String
};

// --- frame inputs -----------------------------------------------------------

// One snapshot of host-supplied per-frame state, fed by the renderer into
// `JsRuntime::TickFieldScripts` once per frame. Mirrors the engine.* fields
// the audio-response cluster (and the parallax cluster) actually read.
struct FrameInputs {
    float                frametime { 0.0f };   // seconds since last frame
    float                runtime { 0.0f };     // seconds since wallpaper start
    float                time_of_day { 0.0f }; // 0..1, 0=midnight, 0.5=noon
    float                canvas_w { 1920.0f };
    float                canvas_h { 1080.0f };
    float                screen_w { 1920.0f };
    float                screen_h { 1080.0f };
    scene_audio::Buffers audio;
    // Cursor state. (cursor_x, cursor_y) is normalised viewport coords:
    // x ∈ [0,1] left-to-right, y ∈ [0,1] top-to-bottom. button bits use
    // GLFW numbering (left=0, right=1, middle=2). down is held-state,
    // pressed/released are edge events for this frame only.
    float    cursor_x { 0.0f }, cursor_y { 0.0f };
    bool     cursor_in_window { false };
    uint32_t mouse_buttons_down { 0 };
    uint32_t mouse_buttons_pressed { 0 };
    uint32_t mouse_buttons_released { 0 };
    // the scripts' Date, in milliseconds since 1970 (Scene::SetScriptClock); None: the system clock
    Option<double> clock_ms;
};

struct MediaStatus {
    uint32_t state { 0 };
    String   title;
    String   artist;
    String   album;
    String   album_artist;
    String   art_url;
    String   previous_art_url;
    // mediaStatusChanged: whether the user has media integration on
    bool enabled { true };
    // mediaTimelineChanged: the track's position and length in seconds, for players that report them
    double position { 0 };
    double duration { 0 };
    auto   clone() const -> MediaStatus {
        return { state,
                 title.clone(),
                 artist.clone(),
                 album.clone(),
                 album_artist.clone(),
                 art_url.clone(),
                 previous_art_url.clone(),
                 enabled,
                 position,
                 duration };
    }
};

// --- script properties (configuration) --------------------------------------

// One descriptor produced by createScriptProperties().addX() calls inside
// the JS module. Captured at module-load time and then merged with the
// per-binding `scriptproperties` config from scene.json before exposing
// the resulting `scriptProperties.<name>` accessors back to the script.
struct PropDescriptor {
    enum class Kind
    {
        Slider,
        Checkbox,
        Text,
        Combo,
        Color,
        Delimiter,
        Other
    };
    Kind   kind { Kind::Other };
    String name;
    String label;
    Json   default_value; // captured verbatim
    double min { 0.0 };
    double max { 1.0 };
    bool   integer { false };
};

// --- runtime ----------------------------------------------------------------

class FieldScript;

enum class ScriptPropertyObjectKind
{
    Layer,
    Effect,
    Material,
    AnimationLayer,
};

struct ScriptBindingContext {
    owe::SceneNode*                          layer { nullptr };
    ScriptPropertyObjectKind                 object_kind { ScriptPropertyObjectKind::Layer };
    String                                   property;
    Option<Arc<owe::SceneAnimationPlayback>> animation;
    Option<Arc<owe::SceneAnimationLayer>>    animation_layer;
    Option<owe::SceneImageEffectRef>         effect;
    owe::SceneMaterial*                      material { nullptr };

    ScriptBindingContext() = default;
    ScriptBindingContext(owe::SceneNode* value): layer(value) {}
    ScriptBindingContext(mut_ptr<owe::SceneNode> value): layer(value.as_raw_ptr()) {}

    static auto ForLayer(owe::SceneNode*, ref<str>,
                         Option<Arc<owe::SceneAnimationPlayback>> = None()) -> ScriptBindingContext;
    static auto ForAnimationLayer(owe::SceneNode*, ref<str>, Arc<owe::SceneAnimationPlayback>)
        -> ScriptBindingContext;
    static auto ForAnimationLayer(owe::SceneNode*, ref<str>, Arc<owe::SceneAnimationLayer>,
                                  Option<Arc<owe::SceneAnimationPlayback>>) -> ScriptBindingContext;
    static auto ForEffect(owe::SceneNode*, owe::SceneImageEffectRef, ref<str>,
                          Option<Arc<owe::SceneAnimationPlayback>> = None())
        -> ScriptBindingContext;
    static auto ForMaterial(owe::SceneNode*, owe::SceneMaterial*, ref<str>,
                            Option<Arc<owe::SceneAnimationPlayback>> = None())
        -> ScriptBindingContext;
};

struct LayerAssetReference {
    ref<str>         path;
    Option<ref<str>> workshop_id;
};

enum class FieldScriptInitialization
{
    Automatic,
    Deferred
};

// A mesh a script builds (thisScene.createModelData): shapes of interleaved vertex floats and
// indices, each with its material asset. The vertex format lists IModelData attributes (POSITION 0,
// NORMAL 1, TANGENT 2, UV 3).
struct ModelShapeData {
    Vec<float>    vertices;
    Vec<uint32_t> indices;
    Vec<i32>      format;
    String        material;
    bool          dynamic_vertices { false };
};

struct ModelData {
    String              name;
    Vec<ModelShapeData> shapes;
};

// One JsRuntime per Scene. Each field owns a separate module instance.
// The renderer's frame tick is the single owner; the runtime is not thread-safe.
class JsRuntime : NoCopy, NoMove {
public:
    JsRuntime();
    ~JsRuntime();

    // Deferred scripts compile immediately but evaluate only on initialization.
    // Returns nullptr on compile or immediate module evaluation failure.
    // `node` (nullable) is the SceneNode the script will see as `thisLayer`
    // inside init/update. When null, `thisLayer` falls back to a generic
    // stub (the JS-side default created at bootstrap).
    FieldScript* MakeFieldScript(
        ref<str> source, ref<str> script_sha, FieldKind field_kind, const Json& properties_config,
        const Json& initial_value, ScriptBindingContext context = {},
        FieldScriptInitialization initialization = FieldScriptInitialization::Automatic);

    bool InitializeFieldScript(FieldScript& script);

    // Pending scripts initialize in ascending owner order when SetSceneRoot
    // completes scene assembly. Equal orders retain creation order.
    void SetInitializationOrder(FieldScript& script, rstd::uint64_t order);

    // Preserve the authored scene.json object for getInitialLayerConfig().
    // The package parser supplies this snapshot before pending initializers run.
    void RegisterInitialLayerConfig(owe::SceneNode* node, Json config);

    // The names of every layer the scene authors, including layers left out of the
    // scene tree. With them, `getLayer(name)` returns null for a name no layer has;
    // without them, a missing name returns a handle that resolves once such a layer appears.
    void SetAuthoredLayerNames(rstd::collections::HashSet<String> names);

    // Install the Scene root that backs `thisScene`. `thisScene.getLayer(name)`
    // searches from this node. Call once per scene after parsing finishes.
    void SetScene(owe::Scene* scene);
    void SetSceneRoot(owe::SceneNode* root);
    void InvalidateLayer(owe::SceneNode& node);

    // Wire localStorage to a JSON file. Existing keys load synchronously;
    // subsequent script writes flush back to the file. Pass an empty
    // string to revert to in-memory-only behaviour.
    void SetPersistence(PathBuf path);

    // Push one frame's worth of host state into the runtime. The next
    // FieldScript::Update call will see these values via `engine.*`.
    void SetFrameInputs(const FrameInputs& fi);
    void SetAudioResponseDemand(Option<Arc<AudioResponseDemand>> demand);

    // Patch one Wallpaper Engine user property into engine.userProperties.
    // `property` should be the descriptor object shape used by project.json
    // (`{value: ...}` plus optional metadata).
    void SetUserProperty(ref<str> key, const Json& property);
    // The scene's user properties as it starts: every script's applyUserProperties gets them all in
    // one call (afterwards SetUserProperty passes only the changed one).
    void SetUserProperties(const rstd::json::Map& properties);

    // Merge changed general settings and notify initialized scripts.
    void SetGeneralSettings(const Json& changes);

    // Dispatch Wallpaper Engine media callbacks for the current media
    // snapshot. Call from the renderer owner thread.
    void SetMediaStatus(const MediaStatus& status);

    using BoneIndexResolver = Box<dyn<FnMut<uint32_t(owe::SceneNode*, ref<str>)>>>;
    using BoneCountResolver = Box<dyn<FnMut<uint32_t(owe::SceneNode*)>>>;
    using BoneTransformResolver =
        Box<dyn<FnMut<Option<BoneTransformData>(owe::SceneNode*, uint32_t, double)>>>;
    using BoneSetTransformResolver =
        Box<dyn<FnMut<void(owe::SceneNode*, uint32_t, const BoneTransformData&)>>>;
    void SetBoneResolvers(BoneIndexResolver index_resolver, BoneCountResolver count_resolver,
                          BoneTransformResolver    transform_resolver,
                          BoneSetTransformResolver set_transform_resolver);
    // Each bone's parent, numbered as the bone index resolver numbers bones
    // (0 for a root); empty when the node has no bones.
    using BoneParentsResolver = Box<dyn<FnMut<Vec<uint32_t>(owe::SceneNode*)>>>;
    void SetBoneParentsResolver(BoneParentsResolver resolver);
    // A bone's local pose, numbered as the bone index resolver numbers bones, at the scripts'
    // time; the setter poses it for that frame.
    using BoneLocalGetter =
        Box<dyn<FnMut<Option<BoneLocalPose>(owe::SceneNode*, uint32_t, double)>>>;
    using BoneLocalSetter = Box<dyn<FnMut<void(owe::SceneNode*, uint32_t, BoneLocalPose, double)>>>;
    void SetBoneLocalResolvers(BoneLocalGetter getter, BoneLocalSetter setter);
    // A bone's place as a column-major 4x4 matrix, numbered as the bone index resolver numbers
    // bones: in the scene (world), or relative to its parent (local). The setters place it for
    // the frame at the scripts' time.
    using BoneMatrix       = array<float, 16>;
    using BoneMatrixGetter = Box<dyn<FnMut<Option<BoneMatrix>(owe::SceneNode*, uint32_t, double)>>>;
    using BoneMatrixSetter = Box<dyn<FnMut<void(owe::SceneNode*, uint32_t, BoneMatrix, double)>>>;
    void SetBoneMatrixResolvers(BoneMatrixGetter world, BoneMatrixGetter local,
                                BoneMatrixSetter set_world, BoneMatrixSetter set_local);

    // A node's attachments, numbered from 0: the index of a name, and an
    // attachment's transform in the scene at a time.
    using AttachmentIndexResolver = Box<dyn<FnMut<Option<uint32_t>(owe::SceneNode*, ref<str>)>>>;
    using AttachmentTransformResolver =
        Box<dyn<FnMut<Option<AttachmentTransform>(owe::SceneNode*, uint32_t, double)>>>;
    void SetAttachmentResolvers(AttachmentIndexResolver     index_resolver,
                                AttachmentTransformResolver transform_resolver);

    // createAnimationLayer / playSingleAnimation: the animation by name or id, and the new layer's
    // settings; the creator adds the layer to the node and gives it, or None.
    struct AnimationLayerRequest {
        String                animation;
        Option<rstd::int32_t> animation_id;
        String                name;
        double                rate { 1.0 };
        double                blend { 1.0 };
        bool                  visible { true };
        bool                  additive { false };
        bool                  single { false };
    };
    using AnimationLayerCreator = Box<
        dyn<FnMut<Option<Arc<owe::SceneAnimationLayer>>(owe::SceneNode*, AnimationLayerRequest)>>>;
    // destroyAnimationLayer: false when the layer isn't one of the node's animation layers.
    using AnimationLayerDestroyer =
        Box<dyn<FnMut<bool(owe::SceneNode*, const owe::SceneAnimationLayer&)>>>;
    void SetAnimationLayerResolvers(AnimationLayerCreator   creator,
                                    AnimationLayerDestroyer destroyer);
    // The state machine and blend parameter calls of IAnimationLayer (requestTarget, getTarget,
    // getState, getAvailableTargetRequests, set/get/resetBlendParameter(s)). The handler answers for
    // the layer: `ok` is the call's boolean (a request taken, a parameter the layer uses), `text`
    // the target or state, `list` the targets, `number` a parameter's value. Without a handler every
    // call answers false or empty, as a layer with no state machine does.
    struct AnimationGraphCall {
        enum class Kind
        {
            RequestTarget,
            GetTarget,
            GetState,
            AvailableTargets,
            SetParameter,
            GetParameter,
            ResetParameter,
            ResetParameters
        };
        Kind   kind { Kind::GetState };
        String name;
        bool   has_name { false };
        float  number { 0.0f }; // the blend of a request (-1: the transitions' own), a parameter's value
        bool   force { false }; // the request's policy
    };
    struct AnimationGraphReply {
        bool        ok { false };
        float       number { 0.0f };
        String      text;
        Vec<String> list;
    };
    using AnimationGraphHandler =
        Box<dyn<FnMut<AnimationGraphReply(const owe::SceneAnimationLayer&, AnimationGraphCall)>>>;
    void SetAnimationGraphHandler(AnimationGraphHandler handler);

    // A model layer's `rootmotion` switch and the root motion of the last frame.
    struct RootMotionCall {
        enum class Kind
        {
            Get,
            Set
        };
        Kind kind { Kind::Get };
        bool enabled { true };
    };
    struct RootMotionReply {
        bool            enabled { true };
        array<float, 3> translation {};
        float           yaw_degrees { 0.0f };
    };
    using RootMotionHandler = Box<dyn<FnMut<RootMotionReply(owe::SceneNode*, RootMotionCall)>>>;
    void SetRootMotionHandler(RootMotionHandler handler);

    using BonePhysicsHandler = Box<dyn<FnMut<void(owe::SceneNode*, const BonePhysicsRequest&)>>>;
    void SetBonePhysicsHandler(BonePhysicsHandler handler);

    // Drive every alive FieldScript once. Invokes their cached `update`
    // export and stores the coerced return into FieldScript::last_value().
    // Exceptions are caught and logged once per script_sha.
    void TickAll(slice<owe::SceneAnimationEventDispatch> animation_events = {});
    // Start a tick on the engine thread and return at once; WaitTick collects it. The events must outlive the tick.
    void TickAllAsync(slice<owe::SceneAnimationEventDispatch> animation_events = {});
    void WaitTick();
    bool AsyncTickAllowed();
    // The camera as scripts started early are to see it (see BeginSceneScripts).
    void SetCameraSnapshot(bool has, const owe::SceneCameraTransforms& transforms, double scene_fov);

    // Walk every live FieldScript created by this runtime. Caller-provided
    // function gets a non-owning pointer; the renderer uses this to push
    // last_value() into per-field actuators.
    using EachFn = void (*)(FieldScript*, void*);
    void ForEachScript(EachFn fn, void* user);
    bool Empty() const noexcept;

    // Wire a text-content setter for a given SceneNode. When a script does
    // `thisLayer.text = "..."` on a wrapper whose opaque is `node`, the JS
    // setter dispatches into this callback. Used by text layers to receive
    // text writes from scripts bound to non-text fields (e.g. clock
    // scripts attached to `visible`).
    using TextSetter      = Arc<dyn<FnMut<void(ref<str>)>>>;
    using PointSizeGetter = Arc<dyn<FnMut<double()>>>;
    using PointSizeSetter = Arc<dyn<FnMut<bool(double)>>>;
    using TextAlignSetter = Arc<dyn<FnMut<bool(ref<str>)>>>;
    void RegisterTextSetter(owe::SceneNode* node, TextSetter setter, ref<str> initial_text);
    void RegisterTextAlignSetters(owe::SceneNode* node, String horizontal, String vertical,
                                  double point_size, TextAlignSetter set_horizontal,
                                  TextAlignSetter         set_vertical,
                                  Option<PointSizeGetter> get_point_size = {},
                                  Option<PointSizeSetter> set_point_size = {});
    using NodeOriginGetter = Arc<dyn<FnMut<Vec3Value()>>>;
    using NodeOriginSetter = Arc<dyn<FnMut<void(Vec3Value)>>>;
    void RegisterNodeOriginAccessors(owe::SceneNode* node, NodeOriginGetter getter,
                                     NodeOriginSetter setter);
    using NodeParallaxDepthGetter = Arc<dyn<FnMut<Option<Vec2Value>(owe::SceneNode*)>>>;
    using NodeParallaxDepthSetter = Arc<dyn<FnMut<void(owe::SceneNode*, Vec2Value)>>>;
    void SetNodeParallaxDepthAccessors(NodeParallaxDepthGetter getter,
                                       NodeParallaxDepthSetter setter);
    using ImageAlignmentSetter = Arc<dyn<FnMut<void(owe::SceneNode*, ref<str>)>>>;
    void RegisterImageAlignmentSetter(owe::SceneNode* node, ref<str> alignment,
                                      ImageAlignmentSetter setter);

    using LayerFactory =
        Arc<dyn<FnMut<Option<Arc<owe::SceneNode>>(owe::SceneNode*, LayerAssetReference)>>>;
    void SetLayerFactory(LayerFactory factory);
    using LayerConfigFactory = Arc<dyn<FnMut<Option<Arc<owe::SceneNode>>(owe::SceneNode*, Json)>>>;
    void SetLayerConfigFactory(LayerConfigFactory factory);
    // Makes the layer of a script-built mesh (createLayer({model})); its shapes become the layer's
    // submeshes.
    using ModelLayerFactory =
        Arc<dyn<FnMut<Option<Arc<owe::SceneNode>>(owe::SceneNode*, const ModelData&)>>>;
    void SetModelLayerFactory(ModelLayerFactory factory);
    void ClearModelLayerFactory();
    void ClearLayerFactory();
    void ClearLayerConfigFactory();

private:
    friend class ScriptScene;
    bool OwnsDeferredFieldScript(const FieldScript& script) const noexcept;
    bool DiscardDeferredFieldScript(FieldScript& script);
    void PruneInactiveFieldScripts();
    void InvalidateLayerPointer(owe::SceneNode* node);

public:
    // Same exposure rule as FieldScript::Impl above: opaque outside the
    // module, but visible to peer module impl files.
    struct Impl;
    Box<Impl> m_impl;
};

class FieldScript : NoCopy, NoMove {
public:
    FieldScript();
    ~FieldScript();

    FieldKind          field_kind() const noexcept;
    const ScriptValue& last_value() const noexcept;
    bool               alive() const noexcept;
    bool               initialization_deferred() const noexcept;
    ref<str>           script_sha() const noexcept;
    slice<String>      RegisteredAssets() const noexcept;
    Option<ref<str>>   WorkshopId() const noexcept;

    // Impl is intentionally exposed inside the wescene.script module so
    // JsRuntime::Impl (in the same module) can mutate it directly. Treated
    // as opaque by every other consumer; see Script.cpp.
    struct Impl;
    Box<Impl> m_impl;
};

// --- per-Scene script runtime + actuators -----------------------------------

// Where on a SceneNode the transform-style script value should be written.
// Used by MakeNodeTransformApply to manufacture the corresponding closure.
enum class NodeTransformTarget
{
    Translate, // Vec3 → SceneNode m_translate (origin field)
    Scale,     // Vec3 → SceneNode m_scale (scale field)
    Rotation,  // Vec3 → SceneNode m_rotation (angles field)
};

// One write-back binding from script.last_value() to whatever subsystem
// owns the bound field. The closure does the type coercion + write; the
// generic ScriptScene::Tick has no idea what 'apply' does.
using ScriptApply = Box<dyn<FnMut<void(const ScriptValue&)>>>;

struct Actuator {
    Actuator(FieldScript* value, ScriptApply callback)
        : script(value), apply(rstd::move(callback)) {}
    template<typename F>
    Actuator(FieldScript* value, F&& callback)
        : script(value), apply(ScriptApply::make(rstd::forward<F>(callback))) {}
    FieldScript* script { nullptr };
    ScriptApply  apply;
};

// Build the closure that drives a SceneNode transform field. Encapsulates
// the Vec3/Vec2/Scalar/Bool coercion table so callers stay one-liners.
// Captures `node` as Arc so actuator lifetime follows the SceneNode allocation.
ScriptApply MakeNodeTransformApply(Arc<owe::SceneNode> node, NodeTransformTarget target);

// Build the closure that drives a SceneNode alpha field.
ScriptApply MakeNodeAlphaApply(Arc<owe::SceneNode> node);

// Build the closure that drives a SceneNode volume field.
ScriptApply MakeNodeVolumeApply(Arc<owe::SceneNode> node);

// Build the closure that drives a SceneNode color field.
ScriptApply MakeNodeColorApply(Arc<owe::SceneNode> node);

// The scene gate. While the scripts of the next frame run on the engine thread alongside the render thread, only one of
// the two may touch the scene at a time. The render thread holds the gate whenever it does (it takes it at the start of
// every message it handles and when it starts the scripts); the engine thread takes it for every native callback and for
// the parts of a tick that read the scene, so pure script computation runs concurrently and any host call waits. A thread
// that calls into the engine gives up its gate first (otherwise it would wait for the engine while the engine waits for it).
// Holds nest per thread. Inactive (a plain mutex nobody takes) unless scripts are running asynchronously.
class SceneGate {
public:
    // The gate proper: everything but layer transforms.
    static void Acquire();
    static void Release();
    // The transform gate: the layers' origin, angles and scale. The render thread lets go of it while it records a frame
    // (recording does not read them), so the scripts can read and write transforms then and only then.
    static void AcquireTransforms();
    static void ReleaseTransforms();
    // The render thread's side: both gates.
    static void AcquireRender();
    static void ReleaseRender();
    // Lets go of the transform gate for the recording of a frame, and takes it back at the same depth.
    static int  SuspendTransforms();
    static void ResumeTransforms(int depth);
    static void ReleaseAll();
    static bool Active() noexcept;
    // Takes both gates for the life of the object when scripts are running asynchronously.
    class Hold {
    public:
        Hold();
        ~Hold();
        Hold(const Hold&)            = delete;
        Hold& operator=(const Hold&) = delete;

    private:
        bool m_took { false };
    };
};

// Owns one JsRuntime + the actuator list for one Scene. Constructed and
// populated by the parser, then installed as a Scene extension.
class ScriptScene : NoCopy, NoMove {
public:
    explicit ScriptScene(Option<Arc<AudioResponseDemand>> demand = rstd::None());
    ~ScriptScene();

    JsRuntime& runtime() noexcept;
    void       AddActuator(Actuator a);
    bool       DiscardDeferredFieldScript(FieldScript& script);
    bool       empty() const noexcept;

    // Push the host's per-frame state, drive every FieldScript, drain
    // results into actuators. Call once per frame, before the renderer
    // begins drawing.
    void Tick(const FrameInputs& fi, slice<owe::SceneAnimationEventDispatch> animation_events = {});
    void ApplyActuators();

    // Tick(), split in two so the scripts can run while the render thread waits for the GPU: BeginTick pushes the inputs
    // and starts the scripts on the engine thread; FinishTick waits for them and applies their results. The events are
    // kept alive until then.
    void BeginTick(const FrameInputs& fi, Vec<owe::SceneAnimationEventDispatch> animation_events);
    void FinishTick();
    bool TickPending() const noexcept;

    struct Impl;
    Box<Impl> m_impl;
};

// Attach a ScriptScene to a Scene. Takes ownership and replaces any previous attachment.
void InstallScriptScene(owe::Scene& scene, Box<ScriptScene> script_scene);

// Convenience tick: looks up the ScriptScene attached to `scene` and
// drives one frame. No-op when no ScriptScene is installed (image-only
// pkgs, scenes without script bindings).
void TickSceneScripts(owe::Scene& scene, const FrameInputs& fi);

// Start the scripts of the next frame early, so that they run on the engine thread while the render thread finishes the
// previous frame (the state they read is the same: nothing changes the scene between a frame's submission and the next
// prepare). The next TickSceneScripts then collects the results instead of running the scripts. Returns whether the
// scripts were started (and the frame's node field animations ticked, which prepare() then skips).
bool BeginSceneScripts(owe::Scene& scene, const FrameInputs& fi);

// Patch `engine.userProperties` on the ScriptScene attached to `scene`.
// No-op when the scene has no script runtime.
void SetSceneUserProperty(owe::Scene& scene, ref<str> key, const Json& property);
void SetSceneUserProperties(owe::Scene& scene, const rstd::json::Map& properties);

void SetSceneMediaStatus(owe::Scene& scene, const MediaStatus& status);

// Forward `SetPersistence` to the ScriptScene attached to `scene`. No-op
// when the scene has no script runtime.
void SetScenePersistence(owe::Scene& scene, PathBuf path);

} // namespace owe::script
