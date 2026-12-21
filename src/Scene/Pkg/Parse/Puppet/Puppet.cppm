module;

export module wescene.pkg.puppet;
export import :bone_physics;
export import :animation_graph;
export import :state_machine;
import eigen;
import wescene.core;
import wescene.scene;
import rstd;

using namespace rstd::prelude;
using rstd::sync::Arc;

export namespace owe

{

class PuppetLayer;

// Root motion (an animation's `flags` and the root bone of its source clip, ANIMATION_2_9.md): which
// parts of the root bone's movement belong to the model instead of its pose.
constexpr rstd::uint32_t kRootMotionTranslateX = 0x800;
constexpr rstd::uint32_t kRootMotionTranslateY = 0x1000;
constexpr rstd::uint32_t kRootMotionTranslateZ = 0x2000;
constexpr rstd::uint32_t kRootMotionYaw        = 0x8000;
constexpr rstd::uint32_t kRootMotionMask       = 0x1F800;

// What the root bone moved and turned (about the vertical axis) in a step.
struct RootMotionStep {
    Eigen::Vector3f translation { Eigen::Vector3f::Zero() };
    float           yaw_degrees { 0.0f };
};

class Puppet {
public:
    enum class PlayMode
    {
        Loop,
        Mirror,
        Single
    };
    static constexpr rstd::uint32_t NO_PARENT = 0xFFFFFFFFu;

    // Bind hierarchy and animation hierarchy are tracked independently.
    //
    // - bind_parent drives prepared(): world_bind = parent.world_bind * local_bind.
    // - anim_parent drives genFrame(): the per-frame pose is composed along the
    //   anim chain, so children inherit their parent's animated motion.
    //
    // MDLV<21 stores the same parent for both. MDLV21 stores a flat bind
    // silhouette (bones are already world-anchored) but keeps the file's parent
    // chain for animation, so eye/lash bones still inherit their parent's blink.
    struct Bone {
        String name;
        // hexpat MDLS Bone.sim_type: 0=static, 1=physics target, 3=IK chain.
        rstd::int32_t           sim_type { 0 };
        rstd::int32_t           draw_order { 0 };
        Eigen::Affine3f         local_bind { Eigen::Affine3f::Identity() };
        Option<Eigen::Affine3f> animation_reference;
        rstd::uint32_t          bind_parent { NO_PARENT };
        rstd::uint32_t          anim_parent { NO_PARENT };
        // Original on-file parent index. MDLV21 flattens bind_parent for
        // skinning while keeping anim_parent on this chain.
        rstd::uint32_t file_parent { NO_PARENT };

        // Per-bone WE bone_simulation JSON (spring/damping/gravity for
        // hair/cloth).
        String simulation_json;

        // prepared
        Eigen::Affine3f world_bind { Eigen::Affine3f::Identity() };
        Eigen::Affine3f inv_bind { Eigen::Affine3f::Identity() };

        // prepared from simulation_json; None when the bone has no physics
        Option<BoneSimulation> simulation;

        // Mean position of vertices weighted to this bone, expressed as an
        // offset from local_bind.translation(). Used to bake frame.scale into
        // a pure-translation g_Bones[i] (matches WE DXBC convention) — the
        // sprite anchored to this bone is approximated as a rigid body
        // centered at this offset, so scale compresses the sprite toward
        // bone.t without producing LBS triangle stretching.
        Eigen::Vector3f vertex_centroid_offset { 0.0f, 0.0f, 0.0f };

        // Per-bone "offset transform" from the MDLS section's `has_offset_trans`
        // block (3-float pos + 4x4 mat). The 3-float pos is the bone's true
        // skinning pivot in puppet-local coords — WE scales around this point,
        // not the computed vertex centroid. Captured even if mdls < 3 so the
        // existing parser path stays valid.
        Eigen::Vector3f file_skin_pivot { 0.0f, 0.0f, 0.0f };
        Eigen::Matrix4f file_skin_mat { Eigen::Matrix4f::Identity() };
        bool            has_file_skin_pivot { false };

        // Per-bone 4x4 from the MDLE section. Format is known; semantics
        // unconfirmed — linear() bit-matches local_bind.linear() but
        // translation() doesn't match world_bind / inv_bind / file_skin_pivot
        // / (local + centroid). Captured raw; no consumer yet.
        Eigen::Affine3f file_world_bind { Eigen::Affine3f::Identity() };
        bool            has_file_world_bind { false };

        bool noBindParent() const { return bind_parent == NO_PARENT; }
        bool noAnimParent() const { return anim_parent == NO_PARENT; }
    };

    // Named locator/anchor parsed from the MDAT section between MDLS and MDLA.
    // 64-byte payload is a column-major 4x4 affine transform in the anchored
    // bone's local space; `unk` is the bone index this attachment is wired to.
    // Consumed by ImageObject `attachment = "<name>"` to position child
    // images at named bone offsets (e.g. bangs under a head bone).
    struct Attachment {
        rstd::uint16_t  bone_index { 0 }; // hexpat MDAT Attachment.unk
        String          name;
        Eigen::Affine3f local_xform { Eigen::Affine3f::Identity() };

        Eigen::Affine3f bind_xform { Eigen::Affine3f::Identity() };
    };
    struct BoneFrame {
        Eigen::Vector3f position;
        Eigen::Vector3f angle;
        Eigen::Vector3f scale;

        // prepared
        Eigen::Quaterniond quaternion;
    };
    // One animated channel. Today only BoneTrack exists; the parser leaves
    // a vec slot per bone (dense, in bone order). MorphTrack / SlotTrack
    // are deliberately not declared yet — drop them in as sibling vectors
    // on Animation when V22+ shows up, not as variants over this one.
    struct BoneTrack {
        rstd::uint32_t bone_index { 0 };
        rstd::int32_t  unk { 0 }; // hexpat BoneTrack.unk
        Vec<BoneFrame> frames;

        bool HasTransformSamples() const { return (unk & 1) == 0 && ! frames.is_empty(); }
    };

    // MDLA >= 3 animation payload. Scalar main/tail tracks contain the texture-channel
    // blend curves consumed by puppettexturechannels; alternate wider tracks and the
    // optional prefix remain preserved until their semantics are identified.
    struct AnimTrans {
        Vec<float>      extra_track;
        Vec<float>      main_track;
        Vec<Vec<float>> tail_tracks;
    };

    // Per-bone, per-frame curve (anim.length + 1 samples). Reused by both the
    // mdla>=3 blend_curves block and mdla==6 scalar_curves
    // (draw order values).
    struct BoneFrameCurve {
        Vec<float> values;
    };

    struct AnimV4Curve {
        rstd::uint16_t id;
        Vec<float>     values;
    };

    // mdla>=4 timed morph event. Curves correspond to the MDMP entries at the same time.
    struct AnimV4Event {
        float            time;
        rstd::uint16_t   flags;
        Vec<AnimV4Curve> curves;
    };

    struct AnimSourceClip {
        rstd::uint16_t source_animation_index { 0 };
        rstd::uint32_t start_frame { 0 };
        rstd::uint32_t end_frame { 0 };
        rstd::uint32_t frame_offset { 0 };
        rstd::int32_t  motion_root_bone { -1 };
    };

    // Trailing event list. `event_json` is the WE editor's keyframe payload.
    struct AnimEvent {
        rstd::uint32_t time_value;
        String         event_json;
    };

    struct Animation {
        rstd::int32_t  id;
        rstd::uint32_t unk_after_id { 0 };
        rstd::uint32_t flags { 0 };
        double         fps;
        rstd::int32_t  length;
        PlayMode       mode;
        String         name;

        Vec<BoneTrack> bone_tracks;

        // mdla>=3 trans block (presence gated by trans_flag).
        Option<AnimTrans> trans;
        // MDLA >=3 per-bone scalar data, not TRS weights; retained for interpretation.
        Vec<BoneFrameCurve> blend_curves;
        // mdla>=4 timed events.
        Vec<AnimV4Event> v4_events;
        // mdla>=5 anim AABB.
        array<float, 3> aabb_min {};
        array<float, 3> aabb_max {};
        bool            has_aabb { false };
        // MDLA v6 per-bone draw order curves, sampled independently of TRS.
        Vec<BoneFrameCurve> scalar_curves;
        // Source animation and frame range for editor-created clips.
        Option<AnimSourceClip> source_clip;
        // Trailing event list (all mdla versions).
        Vec<AnimEvent> events;

        // prepared
        double max_time;
        double frame_time;
        struct InterpolationInfo {
            usize  frame_a;
            usize  frame_b;
            double t;
        };
        InterpolationInfo getInterpolationInfo(double* cur_time) const;
        // The root bone of the animation's root motion, if it has any
        auto RootMotionBone() const -> Option<usize>;
        bool IsRootMotionBone(usize bone) const {
            auto root = RootMotionBone();
            return root.is_some() && *root == bone;
        }
        // What the root bone does from one time of the animation (seconds) to another, going round
        // the loop when the animation loops (a negative step is the reverse of the forward one).
        auto RootMotionOver(double from, double to) const -> RootMotionStep;
        auto RootMotionBetween(double from, double to) const -> RootMotionStep;
        // as getInterpolationInfo, whatever the animation's own mode
        InterpolationInfo getInterpolationInfoAs(PlayMode, double* cur_time) const;
    };

    // MDLS v3 IK chain configuration. Schema derived from a single corpus
    // sample (hexpat MDLSBlock extras_flag==2 path); fields kept raw.
    struct BoneDir {
        rstd::uint32_t  bone_id;
        array<float, 3> dir;
    };
    struct ChainBoneDir {
        rstd::uint16_t  chain_id;
        rstd::uint32_t  bone_id;
        array<float, 3> dir;
    };
    struct BoneCond {
        rstd::uint16_t cnt;
        rstd::uint32_t id;
        rstd::uint32_t child;
        rstd::uint32_t val;
    };
    struct IkConfig {
        Eigen::Matrix4f               chain_a_target { Eigen::Matrix4f::Identity() };
        uint8_t                       ik_version { 0 };
        array<rstd::uint32_t, 2>      ik_header {};
        Eigen::Matrix4f               chain_b_target { Eigen::Matrix4f::Identity() };
        array<uint8_t, 7>             ik_flags {};
        array<Eigen::Vector3f, 6>     pole_targets {};
        Vec<BoneDir>                  rest_rotations;
        Vec<ChainBoneDir>             ik_targets;
        Option<BoneDir>               ik_target_root;
        BoneCond                      ik_constraint {};
        array<Vec<rstd::uint32_t>, 2> ik_bone_lists;
        rstd::uint32_t                ik_chain_count { 0 };
        array<float, 2>               ik_chain_length {};
        Vec<rstd::uint32_t>           ik_chain_bones;
    };

public:
    Vec<Bone>        bones;
    Vec<Animation>   anims;
    // MDLA0007: blend parameters, blend animations and state machines
    AnimationGraph   graph;
    Vec<Attachment>  attachments;
    Option<IkConfig> ik_config;

    // MDLV21 puppets store bones as world-anchored (each `local_bind.t` is
    // a puppet-local position, not parent-relative) and sprite vertices live
    // at `bind.t + vertex_centroid_offset`. Skinning needs to flatten the
    // parent chain and pivot scale/rotation around the centroid; MDLV22+
    // uses standard chain LBS. Set at parse time from `header.mdlv`.
    bool world_anchored_bones { false };
    bool additive_uses_first_frame { false };

    void                    prepared();
    Option<usize>           attachmentIndex(ref<str> name) const noexcept;
    Option<Eigen::Affine3f> attachmentBindTransform(usize index) const noexcept;
};

class PuppetLayer {
public:
    explicit PuppetLayer(Arc<Puppet>);
    ~PuppetLayer();

    struct AnimationLayer {
        rstd::int32_t id { 0 }; // animation file id (PKGV0001+)
        double        rate { 1.0f };
        double        blend { 1.0f };
        bool          visible { true };
        double        cur_time { 0.0f };

        // Schema-only absorption (renderer reads only id/rate/blend/visible).
        rstd::int32_t layer_id { 0 };     // animationlayers[].id (was unread)
        String        name;               // animationlayers[].name (was unread)
        bool          additive { false }; // PKGV0019+; blend operator
        bool          blendin { false };  // PKGV0021+
        bool          blendout { false }; // PKGV0021+
        double        blendtime { 0.0 };  // PKGV0021+
        // A single play (playSingleAnimation), whatever the animation's own mode.
        bool single { false };

        // A blend animation of the puppet's graph (its id, animationlayers[].blendanimation) in
        // place of the animation `id` names, and the values its parameters start with.
        bool   blend_animation { false };
        double blend_animation_id { 0.0 };
        struct ParameterValue {
            double id { 0.0 };
            float  value { 0.0f };
        };
        Vec<ParameterValue> parameters;
        // A state machine of the graph (its id, animationlayers[].statemachine) and the id of the
        // target it starts at (`target`; none: the machine's default target).
        bool   state_machine { false };
        double state_machine_id { 0.0 };
        bool   has_target { false };
        double target_id { 0.0 };

        auto Clone() const -> AnimationLayer;
    };

    void prepared(slice<AnimationLayer>);
    // The blend parameters of the animation layer at `index` (a blend animation's): the value
    // clamped to the parameter's range; false for a parameter the layer doesn't use.
    bool SetBlendParameter(usize index, ref<str> name, float value);
    auto GetBlendParameter(usize index, ref<str> name) const -> Option<float>;
    bool ResetBlendParameter(usize index, ref<str> name);
    bool ResetBlendParameters(usize index);
    // The samples the layer at `index` poses with, as animation numbers (into the puppet's
    // animations) and shares; one sample of share 1 for an ordinary animation, none for a layer
    // that doesn't play.
    struct SampleShare {
        usize animation;
        float weight;
    };
    auto PlayingSamples(usize index) const -> Vec<SampleShare>;
    // The state machine of the layer at `index` (animationlayers[].statemachine). False when the
    // layer has none or doesn't have the target. `blend` < 0: the transitions' own durations.
    bool RequestTarget(usize index, ref<str> target, RequestPolicy policy, float blend);
    // The target last asked for and the state playing; empty for a layer with no machine.
    auto GetTarget(usize index) const -> String;
    auto GetState(usize index) const -> String;
    auto AvailableTargetRequests(usize index, Option<ref<str>> from) const -> Vec<String>;
    // The enter and exit events its states fired since the last call.
    auto TakeAnimationEvents(usize index) -> Vec<StateEvent>;
    // Scripts' createAnimationLayer / destroyAnimationLayer. The other layers keep their playbacks
    // and their runtime states.
    auto AnimationIdNamed(ref<str> name) const -> Option<rstd::int32_t>;
    auto AddAnimationLayer(AnimationLayer layer, bool single) -> Option<usize>;
    bool RemoveAnimationLayer(const SceneAnimationPlayback& playback);

    // Borrowed until this instance is evaluated, prepared, or destroyed again.
    slice<Eigen::Affine3f>  genFrame(double time) noexcept;
    // The pose for the frame at `time`, generated once per time, and a version that changes only
    // when the bone matrices or the texture channel blend map do: a puppet that holds its pose
    // is not evaluated and uploaded again.
    slice<Eigen::Affine3f> Pose(double time) noexcept;
    auto                   PoseVersion() const noexcept -> rstd::uint64_t { return m_pose_version; }
    rstd::uint32_t          boneIndex(ref<str> name) const noexcept;
    rstd::uint32_t          boneCount() const noexcept;
    Vec<rstd::uint32_t>     boneParents() const;
    Option<Eigen::Affine3f> boneTransform(rstd::uint32_t index, double time) noexcept;
    void setBoneTransform(rstd::uint32_t index, const Eigen::Affine3f& transform) noexcept;
    // A bone's pose relative to its parent's (to the puppet's for a root), numbered as
    // boneTransform numbers bones.
    Option<Eigen::Affine3f> localBoneTransform(rstd::uint32_t index, double time) noexcept;
    // Poses a bone relative to its parent for the frame at `time` only (the scripts' clock, a
    // float); its children move with it. False for a bone the puppet doesn't have.
    bool setLocalBoneTransform(rstd::uint32_t index, const Eigen::Affine3f& local,
                               double time) noexcept;
    // Places a bone in the puppet's space for the frame at `time`, as boneTransform gives it.
    bool setBoneTransform(rstd::uint32_t index, const Eigen::Affine3f& pose, double time) noexcept;
    Option<Eigen::Affine3f> attachmentTransform(usize index, double time) noexcept;
    Option<usize>           attachmentIndex(ref<str> name) const noexcept;
    auto AnimationPlaybacks() const noexcept -> slice<Arc<SceneAnimationPlayback>>;
    auto AnimationPlayback(i32 layer_id) const -> Option<Arc<SceneAnimationPlayback>>;
    auto AnimationPlaybackAt(usize index) const -> Option<Arc<SceneAnimationPlayback>>;
    void SetRuntimeAnimationLayer(usize index, Arc<SceneAnimationLayer> state);
    // The layer a script's animation layer handle (the runtime state set above) stands for.
    auto IndexOfRuntimeLayer(const SceneAnimationLayer& state) const -> Option<usize>;
    void SetAnimationVisible(i32 layer_id, bool visible);
    // applyBonePhysicsImpulse and resetBonePhysicsSimulation; `bone` as
    // boneIndex numbers it, None for every bone with physics
    void ApplyBoneImpulse(Option<rstd::uint32_t> bone, const Eigen::Vector3f& directional,
                          const Eigen::Vector3f& angular);
    void ResetBonePhysics(Option<rstd::uint32_t> bone);
    // the object's scale, for the bone physics (BonePhysics::Apply)
    void SetObjectScale(const Eigen::Vector3f& scale) { m_object_scale = scale; }
    auto TextureChannelBlendMap(double time) noexcept -> slice<float>;
    // Each blend shape's weight at `time` (its mesh's first), from the layers' weight curves.
    auto MorphWeights(double time) noexcept -> Vec<float>;

    struct PartOrder {
        u32 bone;
        i32 offset;
    };
    auto DrawOrder(slice<PartOrder>) const -> Vec<usize>;
    bool HasDrawOrderAnimation() const;

    void updateInterpolation(double time) noexcept;

    // Root motion: what the root bones of the playing animations moved in the last step, in the
    // puppet's space, and whether the model follows it (the layers' `rootmotion`). The animations
    // keep the flagged axes of their root bone still in the pose.
    auto RootMotionDelta() const noexcept -> RootMotionStep { return m_root_step; }
    void SetRootMotion(bool enabled) noexcept {
        m_root_motion = enabled;
        m_pose_valid  = false;
    }
    bool RootMotionEnabled() const noexcept { return m_root_motion; }

private:
    void applyLocalOverrides(double time) noexcept;

    struct Layer {
        AnimationLayer                       anim_layer;
        const Puppet::Animation*             anim { nullptr };
        Option<Arc<SceneAnimationPlayback>>  playback;
        Option<Arc<SceneAnimationLayer>>     state;
        bool                                 legacy_absolute_base { false };
        Puppet::Animation::InterpolationInfo interp_info {};
        // A blend animation: its index in the puppet's graph, the parameters' values (one per
        // graph parameter), and the samples it poses with at the moment.
        Option<usize> blend_index;
        Vec<float>    parameter_values;
        struct Contribution {
            const Puppet::Animation*             anim { nullptr };
            Puppet::Animation::InterpolationInfo info {};
            float                                weight { 0.0f };
            usize                                animation_index {};
        };
        Vec<Contribution> contributions;
        Option<double>    root_position; // where the animation was at the last step
        // A state machine: its index in the graph and the player following it.
        Option<usize>                    machine_index;
        Option<StateMachinePlayer>       machine;
        double                           machine_time { -1.0 };

        bool IsAdditiveTransform() const { return anim_layer.additive && ! legacy_absolute_base; }
        bool Visible() const { return state.is_some() ? (*state)->Visible() : anim_layer.visible; }
        double Blend() const { return state.is_some() ? (*state)->Blend() : anim_layer.blend; }

        operator bool() const noexcept { return anim != nullptr; };
    };

    Vec<Layer>                       m_layers;
    Vec<Arc<SceneAnimationPlayback>> m_playbacks;
    Vec<float>                       m_texture_channel_blend_map;
    Vec<Eigen::Affine3f>             m_final_affines;
    Vec<Option<Eigen::Affine3f>>     m_script_bone_overrides;
    // What scripts set this frame (setLocalBoneTransform), by bone, and the frame's time.
    Vec<Option<Eigen::Affine3f>> m_local_overrides;
    float                        m_local_overrides_time { 0.0f };
    BonePhysics                  m_physics;
    // root motion: the step of the last frame, how far the model has gone since, and the time of that frame
    RootMotionStep  m_root_step;
    Eigen::Vector3f m_root_offset { Eigen::Vector3f::Zero() };
    float           m_root_yaw { 0.0f };
    bool            m_root_motion { true };
    bool            m_root_started { false };
    double          m_root_time { 0.0 };
    Eigen::Vector3f              m_object_scale { Eigen::Vector3f::Ones() };
    Arc<Puppet>                  m_puppet;
    // The bind and animation-reference rotations and scales of each bone, decomposed once: they
    // are fixed by the puppet and genFrame ran the decomposition for every bone every frame.
    bool                 m_pose_valid { false };
    double               m_pose_time { 0.0 };
    rstd::uint64_t       m_pose_version { 0 };
    Vec<Eigen::Affine3f> m_pose_published;
    Vec<float>           m_blend_published;
    Vec<Eigen::Quaterniond> m_bind_rotation, m_animation_rotation;
    Vec<Eigen::Vector3f>    m_bind_scale, m_animation_scale;
};

} // namespace owe
