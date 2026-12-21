module;

#include <cmath>

module wescene.pkg.parse;

import eigen;
import rstd;
import rstd.cppstd;
import wescene.core;
import wescene.particle;
import wescene.particle.program;
import wescene.path;
import wescene.utils;

using namespace rstd::prelude;
using namespace owe;

namespace
{

// The emission count, as Wallpaper Engine keeps it: rate x frame time added to a single-precision float each frame,
// whose whole part is emitted (particles-emission-phase: a double-precision sum emits a frame late at the exact
// multiples, e.g. 4 a second at 30 frames a second gives frames 8, 16, 23, 31 instead of 8, 15, 23, 30).
auto AccumulateEmission(f64 count, float speed, f64 delta) -> f64 {
    if (speed <= 0.0f) return count;
    const float added = speed * static_cast<float>(delta.to_primitive());
    return f64(static_cast<double>(static_cast<float>(count.to_primitive()) + added));
}

auto EmitCount(f64 count, float speed) -> u32 {
    if (speed <= 0.0f) return u32();
    if (! f32(speed).is_finite()) return u32::MAX;
    const float whole = f32(static_cast<float>(count.to_primitive())).floor().to_primitive();
    if (whole < 1.0f) return u32();
    if (static_cast<double>(whole) >= static_cast<double>(u32::MAX.to_primitive())) return u32::MAX;
    return u32(static_cast<rstd::uint32_t>(whole));
}

auto ResolveEmitCount(f64 count, float speed, u32 instantaneous, bool one_per_frame, bool empty)
    -> u32 {
    if (instantaneous > u32() && empty) return instantaneous;
    if (speed <= 0.0f) return u32();
    auto emit = EmitCount(count, speed);
    return one_per_frame && emit > u32(1) ? u32(1) : emit;
}

void CommitEmitCount(f64& count, float speed, u32 requested, u32 emitted, bool one_per_frame) {
    if (requested == u32() || speed <= 0.0f) return;
    if (! f32(speed).is_finite()) {
        count = f64();
        return;
    }
    float remaining = rstd::cmp::max(
        static_cast<float>(count.to_primitive()) - static_cast<float>(emitted.to_primitive()), 0.0f);
    if (emitted < requested) {
        remaining = rstd::cmp::min(1.0f, remaining);
    } else if (one_per_frame) {
        remaining = remaining - f32(remaining).floor().to_primitive();
    }
    count = f64(static_cast<double>(remaining));
}

auto EmitDuration(float speed) noexcept -> f64 {
    return speed > 0.0f ? f64(static_cast<double>(1.0f / speed)) : f64();
}

auto AudioResponseScale(slice<float> audio, const ParticleAudioResponse& response) -> float {
    if (! response.enable || audio.is_empty()) return 1.0f;

    auto clamp_index = [audio](float value) {
        auto index = static_cast<rstd::int32_t>(f32(value).round().to_primitive());
        index      = rstd::cmp::max<rstd::int32_t>(
            rstd::cmp::min(static_cast<rstd::int32_t>(audio.len().to_primitive()) - 1, index), 0);
        return usize(static_cast<rstd::size_t>(index));
    };
    auto first = clamp_index(response.frequency[usize()]);
    auto last  = clamp_index(response.frequency[usize(1)]);
    if (last < first) rstd::swap(first, last);

    float sum = 0.0f;
    for (auto index = first; index <= last; ++index) sum += rstd::cmp::max(audio[index], 0.0f);
    float level = sum / static_cast<float>((last - first + usize(1)).to_primitive());
    float low   = rstd::cmp::min(response.bounds[usize(1)], response.bounds[usize()]);
    float high  = rstd::cmp::max(response.bounds[usize(1)], response.bounds[usize()]);
    if (high > low) level = (level - low) / (high - low);
    level = rstd::cmp::min(1.0f, rstd::cmp::max(0.0f, level));
    level = f32(level).powf(f32(rstd::cmp::max(response.exponent, 0.001f))).to_primitive();
    return rstd::cmp::max(1.0f + level * response.amount, 0.0f);
}

auto ResolveEmitterOrigin(slice<ParticleControlpoint> controlpoints, i32 controlpoint,
                          const rstd::array<float, 3>& authored) -> Eigen::Vector3d {
    Eigen::Vector3d origin {
        static_cast<double>(authored[usize()]),
        static_cast<double>(authored[usize(1)]),
        static_cast<double>(authored[usize(2)]),
    };
    if (controlpoint >= i32() && rstd::as_cast<usize>(controlpoint) < controlpoints.len()) {
        origin += controlpoints[rstd::as_cast<usize>(controlpoint)].offset;
    }
    return origin;
}

void ApplySign(Eigen::Vector3d& value, i32 x, i32 y, i32 z) noexcept {
    if (x != i32())
        value.x() = f64(value.x()).abs().to_primitive() * static_cast<double>(x.to_primitive());
    if (y != i32())
        value.y() = f64(value.y()).abs().to_primitive() * static_cast<double>(y.to_primitive());
    if (z != i32())
        value.z() = f64(value.z()).abs().to_primitive() * static_cast<double>(z.to_primitive());
}

auto ActiveAxisCount(const Eigen::Vector3d& directions) noexcept -> u32 {
    u32 count {};
    for (usize index {}; index < usize(3); ++index) {
        if (f64(directions[index.to_primitive()]).abs().to_primitive() > 1e-6) ++count;
    }
    return rstd::cmp::max(u32(1), count);
}

auto RandomRadius(double min_distance, double max_distance, u32 dimensions) -> double {
    min_distance = rstd::cmp::max(min_distance, 0.0);
    max_distance = rstd::cmp::max(max_distance, min_distance);
    if (dimensions <= u32(1)) {
        return algorism::lerp(Random::get(0.0, 1.0), min_distance, max_distance);
    }

    double dimension = static_cast<double>(dimensions.to_primitive());
    double low       = f64(min_distance).powf(f64(dimension)).to_primitive();
    double high      = f64(max_distance).powf(f64(dimension)).to_primitive();
    return f64(algorism::lerp(Random::get(0.0, 1.0), low, high))
        .powf(f64(1.0 / dimension))
        .to_primitive();
}

auto RandomDirectedUnit(const Eigen::Vector3d& directions) -> Eigen::Vector3d {
    Eigen::Vector3d unit { 0.0, 0.0, 0.0 };
    for (usize retry {}; retry < usize(8); ++retry) {
        for (usize index {}; index < usize(3); ++index) {
            auto component  = index.to_primitive();
            unit[component] = f64(directions[component]).abs().to_primitive() > 1e-6
                                  ? Random::get<std::normal_distribution<>>(0.0, 1.0)
                                  : 0.0;
        }
        double norm = unit.norm();
        if (norm > 1e-6) return unit / norm;
    }
    return { 1.0, 0.0, 0.0 };
}

bool InstanceCanEmit(ref<ParticleFrame> frame) {
    return ! frame->subsystem->InstanceState(frame->instance_index).death;
}

bool TimedEmissionEnabled(ref<ParticleFrame> frame, i32 controlpoint) {
    auto points = frame->subsystem->Controlpoints();
    if (controlpoint >= i32() && rstd::as_cast<usize>(controlpoint) < points.len() &&
        points[rstd::as_cast<usize>(controlpoint)].mouse_driven) {
        return frame->mouse_in_window;
    }
    return true;
}

} // namespace

void BoxEmitterProgram::Compile(particle::ParticleViewCompiler& compiler) {
    m_pipeline->Compile(compiler);
}

void BoxEmitterProgram::Emit(particle::ParticleEmitterContext& context) {
    auto frame = ParticleFrameFrom(context.Frame());
    if (! InstanceCanEmit(frame)) return;

    auto pending_count = m_index == usize() ? frame->subsystem->TakePendingEmitCount() : u32();

    auto& emitter = frame->subsystem->InstanceStateMut(frame->instance_index).Emitter(m_index);
    emitter.elapsed += frame->emitter_delta;
    if (m_args.duration > 0.0f && emitter.elapsed > f64(m_args.duration) && pending_count == u32())
        return;
    // Cursor-bound emitters run even while stationary, but must not accrue
    // an emission backlog while the cursor is outside this output.
    const bool was_running = emitter.timing_started && emitter.timing_on;
    const bool restarting  = emitter.timing_started && ! emitter.timing_on;
    const bool timing_on =
        AdvanceEmitterTiming(emitter, m_args.timing, frame->emitter_delta.to_primitive());
    // a new on phase fires this emitter's instantaneous count again, and its system's static
    // children's (wallpaper64.exe's emitter pass copies the count back into the pending one)
    const bool new_period = m_args.timing.periodic && restarting && timing_on && ! was_running;
    if (new_period) frame->subsystem->RestartStaticChildren();
    const bool restart =
        new_period || frame->subsystem->InstanceStateMut(frame->instance_index).restart_pending;
    // an emitter that is off keeps no backlog
    if (! timing_on) emitter.timer = f64();
    const bool timed_emission = timing_on && TimedEmissionEnabled(frame, m_args.controlpoint);

    auto  controlpoints = frame->subsystem->Controlpoints();
    auto  origin        = ResolveEmitterOrigin(controlpoints, m_args.controlpoint, m_args.origin);
    float emit_speed = m_args.emit_speed *
                       AudioResponseScale(frame->audio_average.as_slice(), m_args.audio_response);
    if (timed_emission)
        emitter.timer = AccumulateEmission(emitter.timer, emit_speed, frame->emitter_delta);
    auto  timed_emit_count = timed_emission ? ResolveEmitCount(emitter.timer,
                                                               emit_speed,
                                                               m_args.instantaneous,
                                                               m_args.one_per_frame,
                                                               context.Empty() || restart)
                                            : u32();
    timed_emit_count = EmitterTimingAllowance(emitter, m_args.timing, timed_emit_count);
    auto  emit_count       = timed_emit_count.saturating_add(pending_count);
    auto  requests = context.Acquire(rstd::as_cast<usize>(emit_count), EmitDuration(emit_speed));
    auto  columns  = m_pipeline->Bind(context.View());
    for (auto request : requests) {
        Eigen::Vector3d position;
        for (usize component {}; component < usize(3); ++component) {
            position[component.to_primitive()] = algorism::lerp(Random::get(-1.0, 1.0),
                                                                m_args.min_distance[component],
                                                                m_args.max_distance[component]);
        }
        position =
            position.cwiseProduct(Eigen::Vector3f { m_args.directions.data() }.cast<double>());
        columns.positions[request.slot.index] = position.cast<float>();
        columns.positions[request.slot.index] =
            (columns.positions[request.slot.index].cast<double>() + origin).cast<float>();
        double speed = Random::get(m_args.min_speed, m_args.max_speed);
        if (speed != 0.0 && position.squaredNorm() > 1e-12) {
            columns.velocities[request.slot.index] =
                (columns.velocities[request.slot.index].cast<double>() +
                 speed * position.normalized())
                    .cast<float>();
        }
        m_pipeline->Initialize(columns, request, context.Frame());
    }
    auto emitted       = rstd::as_cast<u32>(requests.len());
    auto timed_emitted = emitted.saturating_sub(pending_count);
    emitter.period_emitted = emitter.period_emitted.saturating_add(timed_emitted);
    CommitEmitCount(
        emitter.timer, emit_speed, timed_emit_count, timed_emitted, m_args.one_per_frame);
}

void SphereEmitterProgram::Compile(particle::ParticleViewCompiler& compiler) {
    m_pipeline->Compile(compiler);
}

void SphereEmitterProgram::Emit(particle::ParticleEmitterContext& context) {
    auto frame = ParticleFrameFrom(context.Frame());
    if (! InstanceCanEmit(frame)) return;

    auto pending_count = m_index == usize() ? frame->subsystem->TakePendingEmitCount() : u32();

    auto& emitter = frame->subsystem->InstanceStateMut(frame->instance_index).Emitter(m_index);
    emitter.elapsed += frame->emitter_delta;
    if (m_args.duration > 0.0f && emitter.elapsed > f64(m_args.duration) && pending_count == u32())
        return;
    const bool was_running = emitter.timing_started && emitter.timing_on;
    const bool restarting  = emitter.timing_started && ! emitter.timing_on;
    const bool timing_on =
        AdvanceEmitterTiming(emitter, m_args.timing, frame->emitter_delta.to_primitive());
    // a new on phase fires this emitter's instantaneous count again, and its system's static
    // children's (wallpaper64.exe's emitter pass copies the count back into the pending one)
    const bool new_period = m_args.timing.periodic && restarting && timing_on && ! was_running;
    if (new_period) frame->subsystem->RestartStaticChildren();
    const bool restart =
        new_period || frame->subsystem->InstanceStateMut(frame->instance_index).restart_pending;
    // an emitter that is off keeps no backlog
    if (! timing_on) emitter.timer = f64();
    const bool timed_emission = timing_on && TimedEmissionEnabled(frame, m_args.controlpoint);

    auto controlpoints = frame->subsystem->Controlpoints();
    auto origin        = ResolveEmitterOrigin(controlpoints, m_args.controlpoint, m_args.origin);
    Eigen::Vector3d directions = Eigen::Vector3f { m_args.directions.data() }.cast<double>();
    auto            dimensions = ActiveAxisCount(directions);
    float emit_speed = m_args.emit_speed *
                       AudioResponseScale(frame->audio_average.as_slice(), m_args.audio_response);
    if (timed_emission)
        emitter.timer = AccumulateEmission(emitter.timer, emit_speed, frame->emitter_delta);
    auto  timed_emit_count = timed_emission ? ResolveEmitCount(emitter.timer,
                                                               emit_speed,
                                                               m_args.instantaneous,
                                                               m_args.one_per_frame,
                                                               context.Empty() || restart)
                                            : u32();
    timed_emit_count = EmitterTimingAllowance(emitter, m_args.timing, timed_emit_count);
    auto  emit_count       = timed_emit_count.saturating_add(pending_count);
    auto  requests = context.Acquire(rstd::as_cast<usize>(emit_count), EmitDuration(emit_speed));
    auto  columns  = m_pipeline->Bind(context.View());
    for (auto request : requests) {
        double          radius = RandomRadius(m_args.min_distance, m_args.max_distance, dimensions);
        Eigen::Vector3d unit   = RandomDirectedUnit(directions);
        Eigen::Vector3d position = radius * unit.cwiseProduct(directions.cwiseAbs());
        ApplySign(position, m_args.sign[usize()], m_args.sign[usize(1)], m_args.sign[usize(2)]);

        columns.positions[request.slot.index] = position.cast<float>();
        columns.positions[request.slot.index] =
            (columns.positions[request.slot.index].cast<double>() + origin).cast<float>();
        double speed = Random::get(m_args.min_speed, m_args.max_speed);
        if (speed != 0.0 && position.squaredNorm() > 1e-12) {
            columns.velocities[request.slot.index] =
                (columns.velocities[request.slot.index].cast<double>() +
                 speed * position.normalized())
                    .cast<float>();
        }
        m_pipeline->Initialize(columns, request, context.Frame());
    }
    auto emitted       = rstd::as_cast<u32>(requests.len());
    auto timed_emitted = emitted.saturating_sub(pending_count);
    emitter.period_emitted = emitter.period_emitted.saturating_add(timed_emitted);
    CommitEmitCount(
        emitter.timer, emit_speed, timed_emit_count, timed_emitted, m_args.one_per_frame);
}

void LayerImageEmitterProgram::Compile(particle::ParticleViewCompiler& compiler) {
    m_pipeline->Compile(compiler);
}

void LayerImageEmitterProgram::Emit(particle::ParticleEmitterContext& context) {
    auto frame = ParticleFrameFrom(context.Frame());
    if (! InstanceCanEmit(frame)) return;

    auto pending_count = m_index == usize() ? frame->subsystem->TakePendingEmitCount() : u32();

    auto& emitter = frame->subsystem->InstanceStateMut(frame->instance_index).Emitter(m_index);
    emitter.elapsed += frame->emitter_delta;
    if (m_args.duration > 0.0f && emitter.elapsed > f64(m_args.duration) && pending_count == u32())
        return;
    const bool timed_emission = TimedEmissionEnabled(frame, m_args.controlpoint);

    float emit_speed = m_args.emit_speed *
                       AudioResponseScale(frame->audio_average.as_slice(), m_args.audio_response);
    if (timed_emission)
        emitter.timer = AccumulateEmission(emitter.timer, emit_speed, frame->emitter_delta);
    auto  timed_emit_count = timed_emission ? ResolveEmitCount(emitter.timer,
                                                               emit_speed,
                                                               m_args.instantaneous,
                                                               m_args.one_per_frame,
                                                               context.Empty())
                                            : u32();
    auto  emit_count       = timed_emit_count.saturating_add(pending_count);
    auto& source           = **m_args.source;
    // a layer (times the pixel) less than half opaque gives the image nothing to emit from
    const bool visible  = source.alpha >= 0.5f;
    auto       requests = context.Acquire(rstd::as_cast<usize>(visible ? emit_count : u32()),
                                          EmitDuration(emit_speed));
    auto       columns  = m_pipeline->Bind(context.View());
    source.node->UpdateTrans();
    const Eigen::Matrix4d model = source.node->ModelTrans();
    for (auto request : requests) {
        Eigen::Vector4d point(0.0, 0.0, 0.0, 1.0);
        Eigen::Vector3f color = source.color;
        if (! source.points.is_empty()) {
            auto pick = static_cast<usize>(Random::get(0.0, 1.0) *
                                           static_cast<double>(source.points.len().to_primitive()));
            if (pick >= source.points.len()) pick = source.points.len() - usize(1);
            const auto& pixel = source.points[pick];
            point.x()         = pixel.x;
            point.y()         = pixel.y;
            color             = pixel.color.cwiseProduct(source.color);
        } else {
            point.x() =
                algorism::lerp(Random::get(0.0, 1.0), -source.half_width, source.half_width);
            point.y() =
                algorism::lerp(Random::get(0.0, 1.0), -source.half_height, source.half_height);
        }
        Eigen::Vector3f world = (model * point).head<3>().cast<float>();
        columns.positions[request.slot.index] =
            frame->world_space ? world : frame->subsystem->OwnerWorldToLocal(world);
        columns.colors[request.slot.index]         = color;
        columns.initial_colors[request.slot.index] = color;
        m_pipeline->Initialize(columns, request, context.Frame());
    }
    auto emitted       = rstd::as_cast<u32>(requests.len());
    auto timed_emitted = emitted.saturating_sub(pending_count);
    CommitEmitCount(
        emitter.timer, emit_speed, timed_emit_count, timed_emitted, m_args.one_per_frame);
}

void LayerPathEmitterProgram::Compile(particle::ParticleViewCompiler& compiler) {
    m_pipeline->Compile(compiler);
    m_motion = compiler.Write(m_args.motion);
}

void LayerPathEmitterProgram::Emit(particle::ParticleEmitterContext& context) {
    auto frame = ParticleFrameFrom(context.Frame());
    if (! InstanceCanEmit(frame)) return;

    auto pending_count = m_index == usize() ? frame->subsystem->TakePendingEmitCount() : u32();

    auto& emitter = frame->subsystem->InstanceStateMut(frame->instance_index).Emitter(m_index);
    emitter.elapsed += frame->emitter_delta;
    if (m_args.duration > 0.0f && emitter.elapsed > f64(m_args.duration) && pending_count == u32())
        return;
    const bool was_running = emitter.timing_started && emitter.timing_on;
    const bool restarting  = emitter.timing_started && ! emitter.timing_on;
    const bool timing_on =
        AdvanceEmitterTiming(emitter, m_args.timing, frame->emitter_delta.to_primitive());
    const bool new_period = m_args.timing.periodic && restarting && timing_on && ! was_running;
    if (new_period) frame->subsystem->RestartStaticChildren();
    const bool restart =
        new_period || frame->subsystem->InstanceStateMut(frame->instance_index).restart_pending;
    if (! timing_on) emitter.timer = f64();
    const bool timed_emission = timing_on && TimedEmissionEnabled(frame, m_args.controlpoint);

    float emit_speed = m_args.emit_speed *
                       AudioResponseScale(frame->audio_average.as_slice(), m_args.audio_response);
    if (timed_emission)
        emitter.timer = AccumulateEmission(emitter.timer, emit_speed, frame->emitter_delta);
    auto  timed_emit_count = timed_emission ? ResolveEmitCount(emitter.timer,
                                                               emit_speed,
                                                               m_args.instantaneous,
                                                               m_args.one_per_frame,
                                                               context.Empty() || restart)
                                            : u32();
    timed_emit_count = EmitterTimingAllowance(emitter, m_args.timing, timed_emit_count);
    auto emit_count  = timed_emit_count.saturating_add(pending_count);
    // a path that is not there, or too short to follow (1e-6), gives nothing to emit along
    const bool usable = m_args.source.is_some() && (*m_args.source)->curve->Valid();
    auto requests = context.Acquire(rstd::as_cast<usize>(usable ? emit_count : u32()),
                                    EmitDuration(emit_speed));
    auto columns  = m_pipeline->Bind(context.View());
    if (usable && requests.len() > usize()) {
        auto&       source = **m_args.source;
        const auto& curve  = *source.curve;
        auto        motion = context.View().Write(m_motion);
        const Eigen::Matrix4f space = source.SpawnMatrix(*frame);

        // the number of places in a sequence
        double places = std::ceil(static_cast<double>(m_args.sequence_count));
        if (! std::isfinite(places) || places < 1.0) places = 1.0;
        // a closed path walked all the way round does not end where it began
        const bool wrap = ! m_args.mirror && curve.Closed() &&
                          std::fabs(m_args.end - m_args.start) >= 0.999999f;
        Eigen::Vector3f direction { m_args.direction[usize()],
                                    m_args.direction[usize(1)],
                                    m_args.direction[usize(2)] };
        if (direction.squaredNorm() > 1.19e-7f) direction.normalize();
        else direction = Eigen::Vector3f::UnitX();

        for (auto request : requests) {
            const double cursor = rstd::cmp::min(rstd::cmp::max(emitter.path_cursor, 0.0), places - 1.0);
            double       along {};
            if (m_args.sequential) {
                const double divisor = places - (wrap ? 0.0 : 1.0);
                along                = divisor > 1.0 ? cursor / divisor : cursor;
            } else {
                // an exponent over 1 crowds the start, under 1 the end
                along = std::pow(Random::get(0.0, 1.0), static_cast<double>(m_args.exponent));
            }
            along = rstd::cmp::min(rstd::cmp::max(along, 0.0), 1.0);
            const float progress = static_cast<float>((1.0 - along) * m_args.start + along * m_args.end);

            Eigen::Vector3f position = Eigen::Vector3f::Zero();
            Eigen::Vector3f tangent  = Eigen::Vector3f::UnitX();
            if (auto at = curve.Evaluate(progress, false); at.is_some()) {
                // [G] a tangent the path's matrix squashes away leaves the particle's place on the
                // path with the path's own direction
                if (auto placed = path::TransformEvaluation(space, *at); placed.is_some()) {
                    position = (*placed).position;
                    tangent  = (*placed).tangent;
                } else {
                    position = (space * Eigen::Vector4f((*at).position.x(),
                                                        (*at).position.y(),
                                                        (*at).position.z(),
                                                        1.0f)).head<3>();
                    tangent  = (*at).tangent;
                }
            }
            // the particle's frame: the side is across the path's z axis (the x axis if that is
            // along the path), and the depth across both
            Eigen::Vector3f side = tangent.cross(Eigen::Vector3f(space.block<3, 1>(0, 2)));
            if (side.squaredNorm() <= 1e-12f)
                side = Eigen::Vector3f(space.block<3, 1>(0, 0)).cross(tangent);
            side = side.squaredNorm() > 1e-12f ? Eigen::Vector3f(side.normalized())
                                               : Eigen::Vector3f(Eigen::Vector3f::UnitY());
            const Eigen::Vector3f up = tangent.cross(side);

            const float speed = static_cast<float>(Random::get(0.0, 1.0)) *
                                    (m_args.max_speed - m_args.min_speed) +
                                m_args.min_speed;
            Eigen::Vector3f velocity =
                speed * (direction.x() * tangent + direction.y() * side + direction.z() * up);
            if (! velocity.allFinite()) velocity = Eigen::Vector3f::Zero();

            columns.positions[request.slot.index]  = position;
            columns.velocities[request.slot.index] = velocity;
            // a movementpath operator starts the particle where it was born
            motion[request.slot.index].progress = progress;
            m_pipeline->Initialize(columns, request, context.Frame());

            if (m_args.sequential && places > 1.0) {
                emitter.path_cursor += static_cast<double>(emitter.path_step);
                if (m_args.mirror) {
                    if (emitter.path_cursor < places - 1.0) {
                        if (emitter.path_cursor <= 0.0) emitter.path_step = 1.0f;
                    } else {
                        emitter.path_step = -1.0f;
                    }
                } else if (emitter.path_cursor >= places) {
                    emitter.path_cursor = 0.0;
                }
            }
        }
    }
    auto emitted       = rstd::as_cast<u32>(requests.len());
    auto timed_emitted = emitted.saturating_sub(pending_count);
    emitter.period_emitted = emitter.period_emitted.saturating_add(timed_emitted);
    CommitEmitCount(
        emitter.timer, emit_speed, timed_emit_count, timed_emitted, m_args.one_per_frame);
}
