module;

export module wescene.pkg.puppet:state_machine;
import rstd;
import :animation_graph;

using namespace rstd::prelude;

// Plays a state machine of the animation graph (ANIMATION_2_9.md): the state it is in, the
// request it follows, the blend between the state it left and the one it is in. Data in, data
// out: the owner advances it by time and poses with Contributions().
export namespace owe
{

struct StateEvent {
    String name;
    bool   enter { true };
};

// How a request is followed (IAnimationLayer.REQUEST_POLICY_*): queue goes by the transitions,
// force jumps to the target's entry state.
enum class RequestPolicy
{
    Queue,
    Force
};

// One playing state: where it is, and its share of the pose.
struct StateContribution {
    rstd::uint32_t state { 0 };
    double         time { 0.0 }; // seconds into the state's source at rate 1
    float          weight { 1.0f };
};

class StateMachinePlayer {
public:
    // `cycle_seconds`: each state's source length in seconds at rate 1.
    StateMachinePlayer(const StateMachine&, Vec<double> cycle_seconds, rstd::uint64_t seed = 1);

    // Enters the entry state of `target` (kNoIndex: the machine's default target).
    void Start(rstd::uint32_t target);
    // blend < 0: the transitions' own blend durations. False for a target the machine doesn't have.
    bool RequestTarget(rstd::uint32_t target, RequestPolicy policy, float blend);
    void Advance(double seconds);

    auto State() const noexcept -> rstd::uint32_t { return m_state; }
    // the last target asked for (the default at the start), kNoIndex for none
    auto Target() const noexcept -> rstd::uint32_t { return m_target; }
    bool RequestPending() const noexcept { return m_pending; }
    auto StateTime() const noexcept -> double { return m_time; }
    auto RepetitionsLeft() const noexcept -> rstd::uint32_t { return m_reps; }
    // The targets reachable from the current state (or from the entry state of `from`, unless
    // kNoIndex) by the transitions of that target alone.
    auto AvailableTargets(rstd::uint32_t from) const -> Vec<rstd::uint32_t>;
    // The state it is in, then the one fading out while a blend runs.
    auto Contributions() const -> Vec<StateContribution>;
    auto TakeEvents() -> Vec<StateEvent>;

private:
    enum class Mode
    {
        Immediate,
        CycleEnded,
        AllRepsDone,
        FixedTime
    };

    bool   TimingAllows(const StateTransition&, Mode) const;
    auto   Pick(rstd::uint32_t state, rstd::uint32_t trigger, Mode) -> Option<rstd::uint32_t>;
    bool   Follow(Mode, rstd::uint32_t trigger);
    void   Take(const StateTransition&);
    void   Fire(rstd::uint32_t state, bool enter);
    bool   EntryReached() const;
    double Cycle(rstd::uint32_t state) const;
    float  NextRandom() noexcept;
    auto   RollRepetitions(rstd::uint32_t state) -> rstd::uint32_t;
    bool   StepCycleEnd();

    struct Resume {
        rstd::uint32_t state;
        double         time;
        rstd::uint32_t reps;
    };

    const StateMachine* m_machine;
    Vec<double>         m_cycles;
    rstd::uint64_t      m_rng;
    rstd::uint32_t      m_state { 0 };
    double              m_time { 0.0 };
    rstd::uint32_t      m_reps { 0 };
    bool                m_ended { false }; // the cycle ended and the state holds its last frame
    rstd::uint32_t      m_target { kNoIndex };
    bool                m_pending { false };
    float               m_request_blend { -1.0f };
    bool                m_fading { false };
    rstd::uint32_t      m_from_state { 0 };
    double              m_from_time { 0.0 };
    double              m_blend_time { 0.0 };
    double              m_blend_length { 0.0 };
    rstd::uint32_t      m_blend_flags { 0 };
    Vec<Resume>         m_resume;
    Vec<StateEvent>     m_events;
};

} // namespace owe
