module;

export module wescene.pkg.puppet:animation_graph;
import rstd;

using namespace rstd::prelude;

// Wallpaper Engine 2.9's animation graph: blend parameters, 1D/2D blend animations and state
// machines, stored after the animations of an MDLA0007 block (wpe-parity-comparer/compare/
// ANIMATION_2_9.md has the layout and where each rule was read from wallpaper64.exe).
export namespace owe
{

constexpr rstd::uint32_t kNoIndex = 0xFFFFFFFFu;

struct BlendParameter {
    rstd::uint64_t id { 0 };
    String         name;
    float          value { 0.0f }; // the default
    float          min { 0.0f };
    float          max { 1.0f };

    // the parameter's value as a position between min (0) and max (1)
    float Normalised(float v) const noexcept;
    float Clamp(float v) const noexcept;
};

struct BlendSample {
    rstd::uint32_t animation { 0 }; // into Puppet::anims
    float          x { 0.0f };      // the sample's place in normalised parameter space
    float          y { 0.0f };
};

struct BlendAnimation {
    rstd::uint64_t id { 0 };
    String         name;
    bool           two_dimensional { false };
    rstd::uint32_t param_x { kNoIndex }; // into AnimationGraph::parameters
    rstd::uint32_t param_y { kNoIndex };
    rstd::uint32_t extra { 0 }; // read, meaning unknown
    // 1D: sorted by x. 2D: the triangulation of the samples and its outline.
    Vec<BlendSample>                     samples;
    Vec<array<rstd::uint32_t, 3>>        triangles;
    Vec<array<rstd::uint32_t, 2>>        edges;
};

// One sample's share of a blend animation's pose.
struct BlendWeight {
    rstd::uint32_t sample { 0 };
    float          weight { 0.0f };
};

// The samples a blend animation plays at the normalised parameter values (x, y), and their
// shares (summing to 1).
auto ComputeBlendWeights(const BlendAnimation&, float x, float y) -> Vec<BlendWeight>;

// Transition flags
constexpr rstd::uint32_t kExitTimingMask   = 0x1F;
constexpr rstd::uint32_t kExitImmediately  = 0x0;
constexpr rstd::uint32_t kExitAfterCycle   = 0x1;
constexpr rstd::uint32_t kExitAfterAllReps = 0x2;
constexpr rstd::uint32_t kExitFixedTime    = 0x4;
constexpr rstd::uint32_t kExitMarker       = 0x8;
constexpr rstd::uint32_t kExitMarkerAlt    = 0x10;
constexpr rstd::uint32_t kStartMask        = 0xF00;
constexpr rstd::uint32_t kStartFixedTime   = 0x100;
constexpr rstd::uint32_t kStartNormalised  = 0x200;
constexpr rstd::uint32_t kStartPreserve    = 0x400;
constexpr rstd::uint32_t kStartMatchMarker = 0x800;
constexpr rstd::uint32_t kConsumeRequest   = 0x1000;
constexpr rstd::uint32_t kEasingMask       = 0x60;
constexpr rstd::uint32_t kEaseIn           = 0x20;
constexpr rstd::uint32_t kEaseOut          = 0x40;
// State flags
constexpr rstd::uint32_t kStateResume       = 0x1;
constexpr rstd::uint32_t kStateBlendSource  = 0x2;
constexpr rstd::uint32_t kStateLoop         = 0x4;

struct StateTarget {
    rstd::uint64_t id { 0 };
    String         name;
    rstd::uint32_t entry_state { 0 };
};

struct StateNode {
    rstd::uint64_t id { 0 };
    String         name;
    rstd::uint32_t source { 0 }; // an animation, or a blend animation with kStateBlendSource
    float          rate { 1.0f };
    rstd::uint32_t reps_min { 0 };
    rstd::uint32_t reps_max { 0 };
    rstd::uint32_t flags { 0 };
    rstd::uint16_t first_transition { 0 };
    rstd::uint16_t transition_count { 0 };
    rstd::uint16_t event_start { 0 };
    rstd::uint8_t  enter_events { 0 };
    rstd::uint8_t  exit_events { 0 };

    bool IsBlendSource() const noexcept { return (flags & kStateBlendSource) != 0; }
};

struct StateTransition {
    rstd::uint64_t id { 0 };
    rstd::uint32_t trigger { kNoIndex }; // the target whose request takes it; kNoIndex: on completion
    rstd::uint32_t destination { 0 };
    float          blend { 0.0f };  // seconds
    float          weight { 1.0f }; // among the transitions of its state with the same trigger
    rstd::uint32_t flags { 0 };
    float          time_a { 0.0f }; // fixed source time (exit) / start value, read as floats
    float          time_b { 0.0f };
    String         name;
};

struct StateMachine {
    rstd::uint64_t id { 0 };
    String         name;
    rstd::uint32_t default_target { kNoIndex };
    Vec<StateTarget>     targets;
    Vec<StateNode>       states;
    Vec<StateTransition> transitions;
    Vec<String>          events; // the states' enter then exit event names, from event_start

    auto TargetNamed(ref<str>) const -> Option<rstd::uint32_t>;
};

struct AnimationGraph {
    Vec<BlendParameter> parameters;
    Vec<BlendAnimation> blend_animations;
    Vec<StateMachine>   state_machines;

    bool IsEmpty() const noexcept {
        return parameters.is_empty() && blend_animations.is_empty() && state_machines.is_empty();
    }
    auto ParameterNamed(ref<str>) const -> Option<rstd::uint32_t>;
    auto BlendAnimationNamed(ref<str>) const -> Option<rstd::uint32_t>;
    auto StateMachineNamed(ref<str>) const -> Option<rstd::uint32_t>;
};

// The easing of a blend (kEaseIn / kEaseOut bits of the transition's flags) at progress p in [0, 1].
float EaseBlend(rstd::uint32_t flags, float p) noexcept;

} // namespace owe
