module;

#include <cstddef>

module wescene.pkg.puppet;
import rstd;

using namespace owe;
using namespace rstd::prelude;
using namespace rstd::literals;

namespace
{

usize Ix(rstd::uint32_t v) { return usize(static_cast<std::size_t>(v)); }

rstd::uint32_t U32(usize v) { return static_cast<rstd::uint32_t>(v.to_primitive()); }

constexpr double kEpsilon = 1.0e-9;

// splitmix64: nearby seeds start unrelated sequences
rstd::uint64_t Scramble(rstd::uint64_t seed) {
    seed += 0x9E3779B97F4A7C15ull;
    seed = (seed ^ (seed >> 30)) * 0xBF58476D1CE4E5B9ull;
    seed = (seed ^ (seed >> 27)) * 0x94D049BB133111EBull;
    seed = seed ^ (seed >> 31);
    return seed == 0 ? 1 : seed;
}

} // namespace

StateMachinePlayer::StateMachinePlayer(const StateMachine& machine, Vec<double> cycle_seconds,
                                       rstd::uint64_t seed)
    : m_machine(&machine), m_cycles(rstd::move(cycle_seconds)), m_rng(Scramble(seed)) {
    while (m_cycles.len() < machine.states.len()) m_cycles.push(0.0);
    Start(kNoIndex);
}

float StateMachinePlayer::NextRandom() noexcept {
    m_rng ^= m_rng << 13;
    m_rng ^= m_rng >> 7;
    m_rng ^= m_rng << 17;
    return static_cast<float>(m_rng >> 40) / 16777216.0f;
}

double StateMachinePlayer::Cycle(rstd::uint32_t state) const {
    return Ix(state) < m_cycles.len() ? m_cycles[Ix(state)] : 0.0;
}

auto StateMachinePlayer::RollRepetitions(rstd::uint32_t state) -> rstd::uint32_t {
    const auto& node = m_machine->states[Ix(state)];
    if (node.reps_max <= node.reps_min) return node.reps_min;
    const auto span = node.reps_max - node.reps_min + 1;
    auto       reps = node.reps_min + static_cast<rstd::uint32_t>(NextRandom() * static_cast<float>(span));
    return reps > node.reps_max ? node.reps_max : reps;
}

void StateMachinePlayer::Fire(rstd::uint32_t state, bool enter) {
    if (Ix(state) >= m_machine->states.len()) return;
    const auto&    node  = m_machine->states[Ix(state)];
    rstd::uint32_t begin = node.event_start;
    rstd::uint32_t count = node.enter_events;
    if (! enter) {
        begin += node.enter_events;
        count = node.exit_events;
    }
    for (rstd::uint32_t i = 0; i < count; ++i) {
        const auto at = Ix(begin + i);
        if (at >= m_machine->events.len()) break;
        m_events.push(StateEvent { .name = m_machine->events[at].clone(), .enter = enter });
    }
}

auto StateMachinePlayer::TakeEvents() -> Vec<StateEvent> {
    Vec<StateEvent> out;
    for (auto& event : m_events) out.push(StateEvent { .name = event.name.clone(), .enter = event.enter });
    m_events.clear();
    return out;
}

void StateMachinePlayer::Start(rstd::uint32_t target) {
    m_resume.clear();
    m_events.clear();
    m_fading  = false;
    m_pending = false;
    m_ended   = false;
    m_time    = 0.0;
    if (target == kNoIndex) target = m_machine->default_target;
    m_target = Ix(target) < m_machine->targets.len() ? target : kNoIndex;
    if (m_machine->states.is_empty()) return;
    rstd::uint32_t entry = 0;
    if (m_target != kNoIndex) entry = m_machine->targets[Ix(m_target)].entry_state;
    if (Ix(entry) >= m_machine->states.len()) entry = 0;
    m_state = entry;
    m_reps  = RollRepetitions(entry);
    Fire(entry, true);
}

bool StateMachinePlayer::TimingAllows(const StateTransition& tr, Mode mode) const {
    switch (tr.flags & kExitTimingMask) {
    case kExitImmediately: return true;
    case kExitAfterCycle: return mode == Mode::CycleEnded || mode == Mode::AllRepsDone;
    case kExitAfterAllReps: return mode == Mode::AllRepsDone;
    case kExitFixedTime: return mode == Mode::FixedTime;
    // no sync marker times are read from the animations: a marker is taken as the cycle's end
    case kExitMarker:
    case kExitMarkerAlt: return mode == Mode::CycleEnded || mode == Mode::AllRepsDone;
    default: return false;
    }
}

auto StateMachinePlayer::Pick(rstd::uint32_t state, rstd::uint32_t trigger, Mode mode)
    -> Option<rstd::uint32_t> {
    const auto&         node = m_machine->states[Ix(state)];
    Vec<rstd::uint32_t> candidates;
    float               total = 0.0f;
    for (rstd::uint32_t i = 0; i < node.transition_count; ++i) {
        const rstd::uint32_t at = static_cast<rstd::uint32_t>(node.first_transition) + i;
        if (Ix(at) >= m_machine->transitions.len()) break;
        const auto& tr = m_machine->transitions[Ix(at)];
        if (tr.trigger != trigger || ! TimingAllows(tr, mode)) continue;
        // a request never takes a transition into the state it is in
        if (trigger != kNoIndex && tr.destination == state) continue;
        if (Ix(tr.destination) >= m_machine->states.len()) continue;
        candidates.push(rstd::uint32_t(at));
        total += tr.weight > 0.0f ? tr.weight : 0.0f;
    }
    if (candidates.is_empty()) return None();
    if (candidates.len() == usize(1) || total <= 0.0f) return Some(rstd::uint32_t(candidates[usize()]));
    float roll = NextRandom() * total;
    for (const auto& at : candidates) {
        const float weight = m_machine->transitions[Ix(at)].weight;
        if (weight <= 0.0f) continue;
        if (roll < weight) return Some(rstd::uint32_t(at));
        roll -= weight;
    }
    return Some(rstd::uint32_t(candidates[candidates.len() - usize(1)]));
}

bool StateMachinePlayer::EntryReached() const {
    return m_target != kNoIndex && Ix(m_target) < m_machine->targets.len() &&
           m_machine->targets[Ix(m_target)].entry_state == m_state;
}

void StateMachinePlayer::Take(const StateTransition& tr) {
    const bool           request = m_pending && tr.trigger != kNoIndex;
    const float          blend   = request && m_request_blend >= 0.0f ? m_request_blend : tr.blend;
    const rstd::uint32_t old     = m_state;
    const rstd::uint32_t dest    = tr.destination;
    const auto&          from    = m_machine->states[Ix(old)];
    const auto&          to      = m_machine->states[Ix(dest)];

    if ((from.flags & kStateResume) != 0) {
        bool stored = false;
        for (auto& entry : m_resume) {
            if (entry.state != old) continue;
            entry.time  = m_time;
            entry.reps  = m_reps;
            stored = true;
        }
        if (! stored) m_resume.push(Resume { .state = old, .time = m_time, .reps = m_reps });
    }
    Fire(old, false);

    const double   old_cycle = Cycle(old);
    const double   new_cycle = Cycle(dest);
    const auto     start_by  = tr.flags & kStartMask;
    double         start     = 0.0;
    switch (start_by) {
    case kStartFixedTime: start = tr.time_b; break;
    case kStartNormalised: start = static_cast<double>(tr.time_b) * new_cycle; break;
    case kStartPreserve:
    case kStartMatchMarker: start = old_cycle > 0.0 ? m_time / old_cycle * new_cycle : 0.0; break;
    default: break;
    }
    rstd::uint32_t reps = RollRepetitions(dest);
    if (start_by == 0 && (to.flags & kStateResume) != 0) {
        for (usize i {}; i < m_resume.len(); ++i) {
            if (m_resume[i].state != dest) continue;
            start = m_resume[i].time;
            reps  = m_resume[i].reps;
            break;
        }
    }

    if (blend > 0.0f) {
        m_fading       = true;
        m_from_state   = old;
        m_from_time    = m_time;
        m_blend_time   = 0.0;
        m_blend_length = blend;
        m_blend_flags  = tr.flags;
    } else {
        m_fading = false;
    }
    m_state = dest;
    m_time  = start < 0.0 ? 0.0 : (start > new_cycle ? new_cycle : start);
    m_reps  = reps;
    m_ended = false;
    Fire(dest, true);

    if ((tr.flags & kConsumeRequest) != 0) {
        m_pending = false;
    } else if (m_pending && EntryReached()) {
        m_pending = false;
    }
}

bool StateMachinePlayer::Follow(Mode mode, rstd::uint32_t trigger) {
    bool         any   = false;
    const usize  limit = m_machine->states.len() + usize(1);
    usize        hops {};
    while (true) {
        auto pick = Pick(m_state, trigger, mode);
        if (pick.is_none()) return any;
        // a copy: the player may be handed the transition of another state next
        Take(m_machine->transitions[Ix(*pick)]);
        any = true;
        if (trigger == kNoIndex || ! m_pending) return true;
        // on the way to the target the next hops are taken at once
        mode = Mode::Immediate;
        if (++hops >= limit) return true;
    }
}

bool StateMachinePlayer::RequestTarget(rstd::uint32_t target, RequestPolicy policy, float blend) {
    if (Ix(target) >= m_machine->targets.len() || m_machine->states.is_empty()) return false;
    if (policy == RequestPolicy::Force) {
        const auto entry = m_machine->targets[Ix(target)].entry_state;
        if (Ix(entry) >= m_machine->states.len()) return false;
        m_target  = target;
        m_pending = false;
        StateTransition jump;
        jump.destination = entry;
        jump.blend       = blend > 0.0f ? blend : 0.0f;
        Take(jump);
        return true;
    }
    // asking again for the target being followed changes nothing
    if (m_pending && m_target == target) return true;
    m_target        = target;
    m_pending       = true;
    m_request_blend = blend;
    if (EntryReached()) {
        m_pending = false;
        return true;
    }
    Mode mode = Mode::Immediate;
    if (m_ended) mode = m_reps > 0 ? Mode::CycleEnded : Mode::AllRepsDone;
    Follow(mode, target);
    return true;
}

bool StateMachinePlayer::StepCycleEnd() {
    if (m_pending) {
        const Mode mode = m_reps > 0 ? Mode::CycleEnded : Mode::AllRepsDone;
        if (Follow(mode, m_target)) return true;
    }
    if (m_reps > 0) {
        --m_reps;
        m_time = 0.0;
        return true;
    }
    if (Follow(Mode::AllRepsDone, kNoIndex)) return true;
    const auto& node = m_machine->states[Ix(m_state)];
    if ((node.flags & kStateLoop) != 0 && Cycle(m_state) > 0.0) {
        m_time = 0.0;
        m_reps = RollRepetitions(m_state);
        return true;
    }
    m_ended = true;
    m_time  = Cycle(m_state);
    return false;
}

void StateMachinePlayer::Advance(double seconds) {
    if (! (seconds > 0.0) || m_machine->states.is_empty()) return;
    double remaining = seconds;
    auto   fade      = [&](double dt) {
        if (! m_fading) return;
        m_blend_time += dt;
        const auto&  from  = m_machine->states[Ix(m_from_state)];
        const double cycle = Cycle(m_from_state);
        const double moved = m_from_time + dt * (from.rate > 0.0f ? from.rate : 0.0f);
        m_from_time        = moved > cycle ? cycle : moved;
        if (m_blend_time >= m_blend_length) m_fading = false;
    };
    for (int guard = 0; guard < 256 && remaining > kEpsilon; ++guard) {
        const auto&  node  = m_machine->states[Ix(m_state)];
        const double rate  = node.rate > 0.0f ? node.rate : 0.0f;
        const double cycle = Cycle(m_state);
        if (m_ended || rate <= 0.0) {
            fade(remaining);
            remaining = 0.0;
            break;
        }
        // the next place it stops: the end of the cycle, or a fixed time the request waits for
        double stop  = cycle;
        bool   fixed = false;
        if (m_pending) {
            for (rstd::uint32_t i = 0; i < node.transition_count; ++i) {
                const auto at = Ix(static_cast<rstd::uint32_t>(node.first_transition) + i);
                if (at >= m_machine->transitions.len()) break;
                const auto& tr = m_machine->transitions[at];
                if (tr.trigger != m_target || (tr.flags & kExitTimingMask) != kExitFixedTime) continue;
                const double when = tr.time_a;
                if (when > m_time + kEpsilon && when < stop) {
                    stop  = when;
                    fixed = true;
                }
            }
        }
        const double need = (stop - m_time) / rate;
        if (need > remaining + kEpsilon) {
            m_time += remaining * rate;
            fade(remaining);
            remaining = 0.0;
            break;
        }
        const double used = need > 0.0 ? need : 0.0;
        m_time            = stop;
        fade(used);
        remaining -= used;
        if (fixed) {
            Follow(Mode::FixedTime, m_target);
        } else {
            StepCycleEnd();
        }
    }
    if (remaining > kEpsilon) fade(remaining);
}

auto StateMachinePlayer::AvailableTargets(rstd::uint32_t from) const -> Vec<rstd::uint32_t> {
    Vec<rstd::uint32_t> out;
    rstd::uint32_t      start = m_state;
    if (from != kNoIndex) {
        if (Ix(from) >= m_machine->targets.len()) return out;
        start = m_machine->targets[Ix(from)].entry_state;
    }
    if (Ix(start) >= m_machine->states.len()) return out;
    for (usize t {}; t < m_machine->targets.len(); ++t) {
        const auto entry = m_machine->targets[t].entry_state;
        Vec<bool>  seen;
        for (usize s {}; s < m_machine->states.len(); ++s) seen.push(false);
        Vec<rstd::uint32_t> stack;
        stack.push(rstd::uint32_t(start));
        seen[Ix(start)] = true;
        bool reachable  = false;
        while (! stack.is_empty()) {
            const auto state = stack[stack.len() - usize(1)];
            stack.pop();
            if (state == entry) {
                reachable = true;
                break;
            }
            const auto& node = m_machine->states[Ix(state)];
            for (rstd::uint32_t i = 0; i < node.transition_count; ++i) {
                const auto at = Ix(static_cast<rstd::uint32_t>(node.first_transition) + i);
                if (at >= m_machine->transitions.len()) break;
                const auto& tr = m_machine->transitions[at];
                if (tr.trigger != U32(t) || Ix(tr.destination) >= m_machine->states.len()) continue;
                if (seen[Ix(tr.destination)]) continue;
                seen[Ix(tr.destination)] = true;
                stack.push(rstd::uint32_t(tr.destination));
            }
        }
        if (reachable) out.push(U32(t));
    }
    return out;
}

auto StateMachinePlayer::Contributions() const -> Vec<StateContribution> {
    Vec<StateContribution> out;
    float                  share = 1.0f;
    if (m_fading && m_blend_length > 0.0) {
        share = EaseBlend(m_blend_flags, static_cast<float>(m_blend_time / m_blend_length));
    }
    out.push(StateContribution { .state = m_state, .time = m_time, .weight = share });
    if (m_fading) {
        out.push(StateContribution { .state = m_from_state, .time = m_from_time, .weight = 1.0f - share });
    }
    return out;
}
