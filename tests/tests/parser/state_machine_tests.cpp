#include <rstd/test/gtest.hpp>
#include <cstdint>
#include <cstring>
#include <initializer_list>
#include <string>
#include <utility>

import rstd.cppstd;
import eigen;
import wescene.pkg.parse;
import wescene.scene;

using namespace rstd::prelude;
using namespace rstd::literals;
using owe::kNoIndex;

namespace
{

struct Builder {
    owe::StateMachine machine;

    // states must be added in order, each with its transitions right after it
    std::uint32_t State(const char* name, double /*cycle*/, std::uint32_t flags = 0, float rate = 1.0f,
                        std::uint32_t reps_min = 0, std::uint32_t reps_max = 0) {
        owe::StateNode node;
        node.name             = String::make(rstd::cppstd::as_str(std::string(name)).unwrap());
        node.flags            = flags;
        node.rate             = rate;
        node.reps_min         = reps_min;
        node.reps_max         = reps_max;
        node.first_transition = static_cast<std::uint16_t>(machine.transitions.len().to_primitive());
        machine.states.push(rstd::move(node));
        return static_cast<std::uint32_t>(machine.states.len().to_primitive() - 1);
    }
    void Transition(std::uint32_t trigger, std::uint32_t destination, float blend = 0.0f,
                    std::uint32_t flags = 0, float weight = 1.0f, float a = 0.0f, float b = 0.0f) {
        owe::StateTransition tr;
        tr.trigger     = trigger;
        tr.destination = destination;
        tr.blend       = blend;
        tr.flags       = flags;
        tr.weight      = weight;
        tr.time_a      = a;
        tr.time_b      = b;
        machine.transitions.push(rstd::move(tr));
        machine.states[machine.states.len() - usize(1)].transition_count++;
    }
    std::uint32_t Target(const char* name, std::uint32_t entry) {
        owe::StateTarget target;
        target.name        = String::make(rstd::cppstd::as_str(std::string(name)).unwrap());
        target.entry_state = entry;
        machine.targets.push(rstd::move(target));
        return static_cast<std::uint32_t>(machine.targets.len().to_primitive() - 1);
    }
};

constexpr std::uint32_t kIdle = 0, kWalk = 1, kRun = 2;

// states idle (2 s), walk (1 s), run (1 s); targets Idle, Walk, Run entering them.
//  idle: Walk -> walk, blend 0.5
//  walk: Idle -> idle at once; Run -> run after the cycle, blend 0.2
//  run:  Idle -> walk at once (so Idle from run goes through walk)
Builder Locomotion() {
    Builder b;
    b.State("idle", 2.0);
    b.Transition(kWalk, kWalk, 0.5f);
    b.State("walk", 1.0);
    b.Transition(kIdle, kIdle);
    b.Transition(kRun, kRun, 0.2f, owe::kExitAfterCycle);
    b.State("run", 1.0);
    b.Transition(kIdle, kWalk);
    b.Target("Idle", 0);
    b.Target("Walk", 1);
    b.Target("Run", 2);
    return b;
}

Vec<double> Cycles(std::initializer_list<double> values) {
    Vec<double> out;
    for (double v : values) out.push(double(v));
    return out;
}

} // namespace

TEST(StateMachine, StartsInTheDefaultTargetsEntryState) {
    auto b = Locomotion();
    b.machine.default_target = kWalk;
    owe::StateMachinePlayer player(b.machine, Cycles({ 2.0, 1.0, 1.0 }));
    EXPECT_EQ(player.State(), 1u);
    EXPECT_EQ(player.Target(), 1u);
    EXPECT_FALSE(player.RequestPending());
    auto c = player.Contributions();
    ASSERT_EQ(c.len(), usize(1));
    EXPECT_EQ(c[usize(0)].state, 1u);
    EXPECT_FLOAT_EQ(c[usize(0)].weight, 1.0f);
    player.Start(kRun);
    EXPECT_EQ(player.State(), 2u);
}

TEST(StateMachine, TimeAdvancesAtTheStatesRate) {
    auto b = Locomotion();
    b.machine.states[usize(0)].rate = 2.0f;
    owe::StateMachinePlayer player(b.machine, Cycles({ 4.0, 1.0, 1.0 }));
    player.Advance(0.5);
    EXPECT_DOUBLE_EQ(player.StateTime(), 1.0);
    player.Advance(1.0);
    EXPECT_DOUBLE_EQ(player.StateTime(), 3.0);
}

TEST(StateMachine, ARequestFollowsTheTransitionAndBlendsBetweenTheStates) {
    auto b = Locomotion();
    owe::StateMachinePlayer player(b.machine, Cycles({ 2.0, 1.0, 1.0 }));
    player.Advance(1.0);
    ASSERT_TRUE(player.RequestTarget(kWalk, owe::RequestPolicy::Queue, -1.0f));
    EXPECT_EQ(player.State(), 1u);
    EXPECT_FALSE(player.RequestPending()); // the target's entry state was reached
    auto start = player.Contributions();
    ASSERT_EQ(start.len(), usize(2));
    EXPECT_EQ(start[usize(0)].state, 1u);
    EXPECT_FLOAT_EQ(start[usize(0)].weight, 0.0f);
    EXPECT_EQ(start[usize(1)].state, 0u);
    EXPECT_DOUBLE_EQ(start[usize(1)].time, 1.0);
    player.Advance(0.25);
    auto half = player.Contributions();
    EXPECT_FLOAT_EQ(half[usize(0)].weight, 0.5f);
    EXPECT_FLOAT_EQ(half[usize(1)].weight, 0.5f);
    EXPECT_DOUBLE_EQ(half[usize(1)].time, 1.25); // the state it left plays on while fading
    player.Advance(0.25);
    auto done = player.Contributions();
    ASSERT_EQ(done.len(), usize(1));
    EXPECT_EQ(done[usize(0)].state, 1u);
    EXPECT_DOUBLE_EQ(done[usize(0)].time, 0.5);
}

TEST(StateMachine, TheRequestsBlendOverridesTheTransitionsAndEasingShapesIt) {
    auto b = Locomotion();
    b.machine.transitions[usize(0)].flags = owe::kEaseIn;
    owe::StateMachinePlayer player(b.machine, Cycles({ 2.0, 1.0, 1.0 }));
    ASSERT_TRUE(player.RequestTarget(kWalk, owe::RequestPolicy::Queue, 2.0f));
    player.Advance(1.0); // half of two seconds, eased in: 0.25
    auto c = player.Contributions();
    ASSERT_EQ(c.len(), usize(2));
    EXPECT_FLOAT_EQ(c[usize(0)].weight, 0.25f);
    player.Advance(1.5);
    EXPECT_EQ(player.Contributions().len(), usize(1));
}

TEST(StateMachine, ATransitionAfterTheCycleWaitsForTheCycleToEnd) {
    auto b = Locomotion();
    owe::StateMachinePlayer player(b.machine, Cycles({ 2.0, 1.0, 1.0 }));
    player.RequestTarget(kWalk, owe::RequestPolicy::Queue, 0.0f);
    player.Advance(0.5);
    ASSERT_TRUE(player.RequestTarget(kRun, owe::RequestPolicy::Queue, -1.0f));
    EXPECT_EQ(player.State(), 1u);
    EXPECT_TRUE(player.RequestPending());
    player.Advance(0.4);
    EXPECT_EQ(player.State(), 1u);
    player.Advance(0.2); // the cycle ended 0.1 s ago
    EXPECT_EQ(player.State(), 2u);
    EXPECT_FALSE(player.RequestPending());
    auto c = player.Contributions();
    ASSERT_EQ(c.len(), usize(2));
    EXPECT_DOUBLE_EQ(c[usize(0)].time, 0.1);
    EXPECT_EQ(c[usize(1)].state, 1u);
}

TEST(StateMachine, ARequestTakesSeveralTransitionsToReachTheEntryState) {
    auto b = Locomotion();
    owe::StateMachinePlayer player(b.machine, Cycles({ 2.0, 1.0, 1.0 }));
    player.Start(kRun);
    ASSERT_TRUE(player.RequestTarget(kIdle, owe::RequestPolicy::Queue, 0.0f));
    // run -> walk -> idle, all immediate
    EXPECT_EQ(player.State(), 0u);
    EXPECT_FALSE(player.RequestPending());
}

TEST(StateMachine, AskingAgainForTheTargetBeingFollowedChangesNothing) {
    auto b = Locomotion();
    owe::StateMachinePlayer player(b.machine, Cycles({ 2.0, 1.0, 1.0 }));
    player.RequestTarget(kWalk, owe::RequestPolicy::Queue, 0.0f);
    player.RequestTarget(kRun, owe::RequestPolicy::Queue, -1.0f);
    ASSERT_TRUE(player.RequestPending());
    player.Advance(0.5);
    const double time = player.StateTime();
    EXPECT_TRUE(player.RequestTarget(kRun, owe::RequestPolicy::Queue, -1.0f));
    EXPECT_DOUBLE_EQ(player.StateTime(), time);
    EXPECT_FALSE(player.RequestTarget(7, owe::RequestPolicy::Queue, -1.0f));
}

TEST(StateMachine, ForceJumpsToTheEntryStateWithoutFollowingTransitions) {
    auto b = Locomotion();
    owe::StateMachinePlayer player(b.machine, Cycles({ 2.0, 1.0, 1.0 }));
    player.Advance(0.5);
    // idle has no transition to run; force goes there anyway
    ASSERT_TRUE(player.RequestTarget(kRun, owe::RequestPolicy::Force, -1.0f));
    EXPECT_EQ(player.State(), 2u);
    EXPECT_EQ(player.Target(), kRun);
    EXPECT_FALSE(player.RequestPending());
    EXPECT_EQ(player.Contributions().len(), usize(1)); // no blend unless asked for
    player.RequestTarget(kWalk, owe::RequestPolicy::Force, 0.5f);
    EXPECT_EQ(player.Contributions().len(), usize(2));
}

TEST(StateMachine, AQueueRequestWithoutAWayStaysPending) {
    auto b = Locomotion();
    owe::StateMachinePlayer player(b.machine, Cycles({ 2.0, 1.0, 1.0 }));
    ASSERT_TRUE(player.RequestTarget(kRun, owe::RequestPolicy::Queue, -1.0f));
    EXPECT_EQ(player.State(), 0u); // idle has no transition for Run
    EXPECT_TRUE(player.RequestPending());
    player.Advance(5.0);
    EXPECT_EQ(player.State(), 0u);
}

TEST(StateMachine, ACompletionTransitionTakesOverWhenTheCycleEndsAndALastStateHolds) {
    Builder b;
    b.State("a", 1.0);
    b.Transition(kNoIndex, 1);
    b.State("b", 1.0);
    b.Target("A", 0);
    owe::StateMachinePlayer player(b.machine, Cycles({ 1.0, 1.0 }));
    player.Advance(0.9);
    EXPECT_EQ(player.State(), 0u);
    player.Advance(0.2);
    EXPECT_EQ(player.State(), 1u);
    EXPECT_DOUBLE_EQ(player.StateTime(), 0.1);
    player.Advance(10.0);
    EXPECT_EQ(player.State(), 1u);
    EXPECT_DOUBLE_EQ(player.StateTime(), 1.0); // holds its last frame
}

TEST(StateMachine, ALoopingStateRestartsAndRepetitionsDelayTheCompletion) {
    Builder b;
    b.State("loop", 1.0, owe::kStateLoop);
    b.State("twice", 1.0, 0, 1.0f, 2, 2);
    b.Transition(kNoIndex, 0);
    b.Target("Loop", 0);
    b.Target("Twice", 1);
    owe::StateMachinePlayer player(b.machine, Cycles({ 1.0, 1.0 }));
    player.Advance(2.5);
    EXPECT_EQ(player.State(), 0u);
    EXPECT_DOUBLE_EQ(player.StateTime(), 0.5);

    player.Start(1);
    EXPECT_EQ(player.RepetitionsLeft(), 2u);
    player.Advance(2.9); // two repetitions after the first play: three cycles in all
    EXPECT_EQ(player.State(), 1u);
    EXPECT_DOUBLE_EQ(player.StateTime(), 0.9);
    EXPECT_EQ(player.RepetitionsLeft(), 0u);
    player.Advance(0.2);
    EXPECT_EQ(player.State(), 0u); // then the completion transition
}

TEST(StateMachine, CompletionTransitionsAreChosenByTheirWeights) {
    Builder b;
    b.State("a", 1.0);
    b.Transition(kNoIndex, 1, 0.0f, 0, 1.0f);
    b.Transition(kNoIndex, 2, 0.0f, 0, 3.0f);
    b.State("b", 1.0);
    b.State("c", 1.0);
    b.Target("A", 0);
    int to_c = 0;
    for (std::uint64_t seed = 1; seed <= 400; ++seed) {
        owe::StateMachinePlayer player(b.machine, Cycles({ 1.0, 1.0, 1.0 }), seed * 7919);
        player.Advance(1.0);
        if (player.State() == 2u) ++to_c;
        else EXPECT_EQ(player.State(), 1u);
    }
    EXPECT_NEAR(to_c, 300, 40);

    // a weight of zero is never taken
    Builder z;
    z.State("a", 1.0);
    z.Transition(kNoIndex, 1, 0.0f, 0, 0.0f);
    z.Transition(kNoIndex, 2, 0.0f, 0, 1.0f);
    z.State("b", 1.0);
    z.State("c", 1.0);
    z.Target("A", 0);
    for (std::uint64_t seed = 1; seed <= 50; ++seed) {
        owe::StateMachinePlayer player(z.machine, Cycles({ 1.0, 1.0, 1.0 }), seed);
        player.Advance(1.0);
        EXPECT_EQ(player.State(), 2u);
    }
}

TEST(StateMachine, ConsumingTheRequestEndsItBeforeTheEntryStateIsReached) {
    Builder b;
    b.State("a", 1.0);
    b.Transition(1, 2, 0.0f, owe::kConsumeRequest); // Go: to c, though Go's entry state is b
    b.State("b", 1.0);
    b.State("c", 1.0);
    b.Target("A", 0);
    b.Target("Go", 1);
    owe::StateMachinePlayer player(b.machine, Cycles({ 1.0, 1.0, 1.0 }));
    player.RequestTarget(1, owe::RequestPolicy::Queue, 0.0f);
    EXPECT_EQ(player.State(), 2u);
    EXPECT_FALSE(player.RequestPending());
}

TEST(StateMachine, EnterAndExitEventsFireInOrder) {
    auto b = Locomotion();
    b.machine.events.push(String::make("left idle"_str));
    b.machine.events.push(String::make("walking"_str));
    // idle: no enter events, one exit; walk: one enter event
    b.machine.states[usize(0)].event_start = 0;
    b.machine.states[usize(0)].exit_events = 1;
    b.machine.states[usize(1)].event_start = 1;
    b.machine.states[usize(1)].enter_events = 1;
    owe::StateMachinePlayer player(b.machine, Cycles({ 2.0, 1.0, 1.0 }));
    EXPECT_EQ(player.TakeEvents().len(), usize(0));
    player.RequestTarget(kWalk, owe::RequestPolicy::Queue, 0.0f);
    auto events = player.TakeEvents();
    ASSERT_EQ(events.len(), usize(2));
    EXPECT_EQ(events[usize(0)].name.as_str(), "left idle"_str);
    EXPECT_FALSE(events[usize(0)].enter);
    EXPECT_EQ(events[usize(1)].name.as_str(), "walking"_str);
    EXPECT_TRUE(events[usize(1)].enter);
    EXPECT_EQ(player.TakeEvents().len(), usize(0));
}

TEST(StateMachine, AResumingStateContinuesWhereItWasLeft) {
    Builder b;
    b.State("a", 1.0, owe::kStateResume);
    b.Transition(1, 1);
    b.State("b", 1.0);
    b.Transition(0, 0);
    b.Target("A", 0);
    b.Target("B", 1);
    owe::StateMachinePlayer player(b.machine, Cycles({ 4.0, 4.0 }));
    player.Advance(1.5);
    player.RequestTarget(1, owe::RequestPolicy::Queue, 0.0f);
    EXPECT_EQ(player.State(), 1u);
    EXPECT_DOUBLE_EQ(player.StateTime(), 0.0);
    player.RequestTarget(0, owe::RequestPolicy::Queue, 0.0f);
    EXPECT_EQ(player.State(), 0u);
    EXPECT_DOUBLE_EQ(player.StateTime(), 1.5);
}

TEST(StateMachine, TransitionsStartTheDestinationWhereTheirFlagsSay) {
    for (auto [flags, expected] : std::initializer_list<std::pair<std::uint32_t, double>> {
             { 0, 0.0 },
             { owe::kStartFixedTime, 0.6 },
             { owe::kStartNormalised, 1.0 },
             { owe::kStartPreserve, 0.5 },
         }) {
        Builder b;
        b.State("a", 1.0);
        b.Transition(1, 1, 0.0f, flags, 1.0f, 0.0f, flags == owe::kStartFixedTime ? 0.6f : 0.25f);
        b.State("b", 1.0);
        b.Target("A", 0);
        b.Target("B", 1);
        owe::StateMachinePlayer player(b.machine, Cycles({ 2.0, 4.0 }));
        player.Advance(1.0); // halfway through a two second cycle
        player.RequestTarget(1, owe::RequestPolicy::Queue, 0.0f);
        // preserve: halfway through b's four seconds is 2; normalised 0.25 of four is 1
        const double want = flags == owe::kStartPreserve ? 2.0 : expected;
        EXPECT_NEAR(player.StateTime(), want, 1e-6) << "flags " << flags;
    }
}

TEST(StateMachine, AFixedTimeTransitionFiresAtThatSourceTime) {
    Builder b;
    b.State("a", 2.0);
    b.Transition(1, 1, 0.0f, owe::kExitFixedTime, 1.0f, 0.3f);
    b.State("b", 1.0);
    b.Target("A", 0);
    b.Target("B", 1);
    owe::StateMachinePlayer player(b.machine, Cycles({ 2.0, 1.0 }));
    ASSERT_TRUE(player.RequestTarget(1, owe::RequestPolicy::Queue, -1.0f));
    EXPECT_EQ(player.State(), 0u);
    player.Advance(0.25);
    EXPECT_EQ(player.State(), 0u);
    player.Advance(0.1);
    EXPECT_EQ(player.State(), 1u);
    EXPECT_NEAR(player.StateTime(), 0.05, 1e-6); // the exit time is a float
}

TEST(StateMachine, AvailableTargetsAreTheOnesTheTransitionsCanReach) {
    auto b = Locomotion();
    owe::StateMachinePlayer player(b.machine, Cycles({ 2.0, 1.0, 1.0 }));
    auto                    from_idle = player.AvailableTargets(kNoIndex);
    // idle: itself (Idle), Walk by its transition; Run has no way from idle
    ASSERT_EQ(from_idle.len(), usize(2));
    EXPECT_EQ(from_idle[usize(0)], kIdle);
    EXPECT_EQ(from_idle[usize(1)], kWalk);
    // from the entry state of Walk: all three
    auto from_walk = player.AvailableTargets(kWalk);
    EXPECT_EQ(from_walk.len(), usize(3));
}

// ---- a state machine on a puppet's animation layer ----

namespace
{

// One bone and animations holding it at x 10, 20 and 40; a machine (id 30) with states idle (animation 0)
// and walk (animation 1), targets Idle (id 40) and Walk (id 41) and a one second blend from idle to walk;
// and a blend animation (id 20) over Speed (0 to 1) of the three animations.
auto MakeMachinePuppet() -> rstd::sync::Arc<owe::Puppet> {
    auto puppet = rstd::sync::Arc<owe::Puppet>::make();
    puppet->bones.emplace_back();
    const float held[] = { 10.0f, 20.0f, 40.0f };
    for (int number = 0; number < 3; ++number) {
        auto& animation  = puppet->anims.emplace_back();
        animation.id     = number + 1;
        animation.fps    = 1.0;
        animation.length = 2; // two seconds
        animation.mode   = owe::Puppet::PlayMode::Loop;
        auto& track      = animation.bone_tracks.emplace_back();
        for (int frame : { 0, 1, 2 }) {
            (void)frame;
            track.frames.push(owe::Puppet::BoneFrame {
                .position = Eigen::Vector3f(held[number], 0.0f, 0.0f),
                .angle    = Eigen::Vector3f::Zero(),
                .scale    = Eigen::Vector3f::Ones(),
            });
        }
    }
    owe::BlendParameter speed;
    speed.id   = 5;
    speed.name = String::make("Speed"_str);
    puppet->graph.parameters.push(rstd::move(speed));
    owe::BlendAnimation gait;
    gait.id      = 20;
    gait.name    = String::make("Gait"_str);
    gait.param_x = 0;
    const float at[] = { 0.0f, 0.5f, 1.0f };
    for (unsigned number = 0; number < 3; ++number)
        gait.samples.push(owe::BlendSample { .animation = number, .x = at[number] });
    puppet->graph.blend_animations.push(rstd::move(gait));

    Builder b;
    b.machine.id = 30;
    b.machine.name = String::make("Locomotion"_str);
    b.State("idle", 2.0);
    b.machine.states[usize(0)].source = 0;
    b.Transition(1, 1, 1.0f);
    b.State("walk", 2.0);
    b.machine.states[usize(1)].source = 1;
    b.Target("Idle", 0);
    b.Target("Walk", 1);
    b.machine.targets[usize(0)].id = 40;
    b.machine.targets[usize(1)].id = 41;
    puppet->graph.state_machines.push(rstd::move(b.machine));
    puppet->prepared();
    return puppet;
}

float BoneX(owe::PuppetLayer& layer, double time) { return layer.boneTransform(1, time)->translation().x(); }

} // namespace

TEST(StateMachineLayer, PosesWithItsStatesAndBlendsOnARequest) {
    auto             puppet = MakeMachinePuppet();
    owe::PuppetLayer layer(puppet.clone());
    owe::PuppetLayer::AnimationLayer authored { .state_machine = true, .state_machine_id = 30 };
    layer.prepared(slice<owe::PuppetLayer::AnimationLayer>::from_raw_parts(&authored, usize(1)));
    EXPECT_EQ(layer.GetState(usize(0)).as_str(), "idle"_str);
    EXPECT_EQ(layer.GetTarget(usize(0)).as_str(), ""_str);
    EXPECT_FLOAT_EQ(BoneX(layer, 0.0), 10.0f);
    ASSERT_TRUE(layer.RequestTarget(usize(0), "Walk"_str, owe::RequestPolicy::Queue, -1.0f));
    EXPECT_EQ(layer.GetState(usize(0)).as_str(), "walk"_str);
    EXPECT_EQ(layer.GetTarget(usize(0)).as_str(), "Walk"_str);
    EXPECT_FLOAT_EQ(BoneX(layer, 0.0), 10.0f);  // the blend has not moved yet
    EXPECT_FLOAT_EQ(BoneX(layer, 0.5), 15.0f);  // halfway through the second
    EXPECT_FLOAT_EQ(BoneX(layer, 1.0), 20.0f);
    EXPECT_FLOAT_EQ(BoneX(layer, 3.0), 20.0f);
    EXPECT_FALSE(layer.RequestTarget(usize(0), "Run"_str, owe::RequestPolicy::Queue, -1.0f));
    EXPECT_FALSE(layer.RequestTarget(usize(5), "Walk"_str, owe::RequestPolicy::Queue, -1.0f));
}

TEST(StateMachineLayer, TheLayersTargetStartsTheMachine) {
    auto             puppet = MakeMachinePuppet();
    owe::PuppetLayer layer(puppet.clone());
    owe::PuppetLayer::AnimationLayer authored { .state_machine = true, .state_machine_id = 30, .has_target = true, .target_id = 41 };
    layer.prepared(slice<owe::PuppetLayer::AnimationLayer>::from_raw_parts(&authored, usize(1)));
    EXPECT_EQ(layer.GetState(usize(0)).as_str(), "walk"_str);
    EXPECT_FLOAT_EQ(BoneX(layer, 0.0), 20.0f);
}

TEST(StateMachineLayer, AForcedRequestJumpsAtOnceAndTheTargetsCanBeListed) {
    auto             puppet = MakeMachinePuppet();
    owe::PuppetLayer layer(puppet.clone());
    owe::PuppetLayer::AnimationLayer authored { .state_machine = true, .state_machine_id = 30 };
    layer.prepared(slice<owe::PuppetLayer::AnimationLayer>::from_raw_parts(&authored, usize(1)));
    auto available = layer.AvailableTargetRequests(usize(0), None());
    ASSERT_EQ(available.len(), usize(2));
    EXPECT_EQ(available[usize(1)].as_str(), "Walk"_str);
    // nothing leads back from walk
    auto from_walk = layer.AvailableTargetRequests(usize(0), Some("Walk"_str));
    ASSERT_EQ(from_walk.len(), usize(1));
    EXPECT_EQ(from_walk[usize(0)].as_str(), "Walk"_str);
    ASSERT_TRUE(layer.RequestTarget(usize(0), "Walk"_str, owe::RequestPolicy::Force, -1.0f));
    EXPECT_FLOAT_EQ(BoneX(layer, 0.0), 20.0f);
    ASSERT_TRUE(layer.RequestTarget(usize(0), "Idle"_str, owe::RequestPolicy::Force, -1.0f));
    EXPECT_FLOAT_EQ(BoneX(layer, 0.0), 10.0f);
    EXPECT_TRUE(layer.AvailableTargetRequests(usize(0), Some("Nope"_str)).is_empty());
}

TEST(StateMachineLayer, AStateCanPlayABlendAnimationWhoseParametersTheScriptsSet) {
    auto puppet = MakeMachinePuppet();
    auto& machine = puppet->graph.state_machines[usize(0)];
    machine.states[usize(1)].source = 0; // the blend animation "Gait"
    machine.states[usize(1)].flags |= owe::kStateBlendSource;
    machine.transitions[usize(0)].blend = 0.0f;
    owe::PuppetLayer layer(puppet.clone());
    owe::PuppetLayer::AnimationLayer authored { .state_machine = true, .state_machine_id = 30 };
    layer.prepared(slice<owe::PuppetLayer::AnimationLayer>::from_raw_parts(&authored, usize(1)));
    ASSERT_TRUE(layer.RequestTarget(usize(0), "Walk"_str, owe::RequestPolicy::Queue, -1.0f));
    EXPECT_FLOAT_EQ(BoneX(layer, 0.0), 10.0f); // Speed starts at 0: the first sample
    ASSERT_TRUE(layer.SetBlendParameter(usize(0), "Speed"_str, 0.75f));
    EXPECT_FLOAT_EQ(BoneX(layer, 0.0), 30.0f);
    // idle doesn't play it, but the machine does: reading works on the layer
    EXPECT_FLOAT_EQ(*layer.GetBlendParameter(usize(0), "Speed"_str), 0.75f);
}

TEST(StateMachineLayer, ALayerWithoutAMachineRefusesRequests) {
    auto             puppet = MakeMachinePuppet();
    owe::PuppetLayer layer(puppet.clone());
    owe::PuppetLayer::AnimationLayer authored { .id = 1 };
    layer.prepared(slice<owe::PuppetLayer::AnimationLayer>::from_raw_parts(&authored, usize(1)));
    EXPECT_FALSE(layer.RequestTarget(usize(0), "Walk"_str, owe::RequestPolicy::Queue, -1.0f));
    EXPECT_EQ(layer.GetState(usize(0)).as_str(), ""_str);
    EXPECT_TRUE(layer.AvailableTargetRequests(usize(0), None()).is_empty());
}
