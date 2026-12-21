module;

#include <cmath>
#include <rstd/macro.hpp>

module wescene.pkg.puppet;
import eigen;
import wescene.core;
import wescene.scene;
import rstd;

using namespace owe;
using namespace Eigen;
using namespace rstd::prelude;
using namespace rstd::literals;
using rstd::sync::Arc;

static bool IsTextureChannelTrack(const Puppet::Animation& animation, const Vec<float>& values) {
    if (animation.length < 0) return false;
    return values.len() == usize(static_cast<size_t>(animation.length) + 1);
}

static float SampleTextureChannelTrack(const Vec<float>&                           values,
                                       const Puppet::Animation::InterpolationInfo& info) {
    if (values.is_empty()) return 0.0f;
    const auto sample = [&](usize frame) {
        const auto index = frame < values.len() ? frame : values.len() - usize(1);
        return values[index];
    };
    return sample(info.frame_a) * static_cast<float>(1.0 - info.t) +
           sample(info.frame_b) * static_cast<float>(info.t);
}

static usize TextureChannelTrackCount(const Puppet::Animation& animation) {
    if (animation.trans.is_none()) return usize();
    const auto& trans = *animation.trans;
    usize       count = IsTextureChannelTrack(animation, trans.main_track) ? usize(1) : usize();
    for (const auto& track : trans.tail_tracks) {
        if (IsTextureChannelTrack(animation, track)) ++count;
    }
    return count;
}

static bool HasAuthoredTrack(const Puppet::BoneTrack& track) {
    constexpr float eps      = 1e-6f;
    auto            non_zero = [](const Eigen::Vector3f& v) {
        return v.cwiseAbs().maxCoeff() > eps;
    };
    auto non_default_scale = [](const Eigen::Vector3f& v) {
        const bool zero = v.cwiseAbs().maxCoeff() <= eps;
        const bool one  = (v - Eigen::Vector3f::Ones()).cwiseAbs().maxCoeff() <= eps;
        return ! zero && ! one;
    };
    for (const auto& frame : track.frames) {
        if (non_zero(frame.position) || non_zero(frame.angle) || non_default_scale(frame.scale))
            return true;
    }
    return false;
}

struct BindLinear {
    Quaterniond rotation;
    Vector3f    scale;
};

static Quaterniond ToQuaternion(Vector3f euler) {
    const array<Vector3d, 3> axis { Vector3d::UnitX(), Vector3d::UnitY(), Vector3d::UnitZ() };
    return AngleAxis<double>(euler.z(), axis[usize(2)]) *
           AngleAxis<double>(euler.y(), axis[usize(1)]) *
           AngleAxis<double>(euler.x(), axis[usize(0)]);
};

static Quaterniond NlerpShortest(const Quaterniond& a, const Quaterniond& b, double t) {
    Quaterniond  result;
    const double signed_t = a.dot(b) < 0.0 ? -t : t;
    result.coeffs()       = a.coeffs() * (1.0 - t) + b.coeffs() * signed_t;
    result.normalize();
    return result;
}

static BindLinear DecomposeBindLinear(const Matrix3f& linear) {
    Matrix3f rot = linear;
    Vector3f scale { rot.col(0).norm(), rot.col(1).norm(), rot.col(2).norm() };
    for (int i = 0; i < 3; ++i) {
        if (scale[i] > 0.000001f) {
            rot.col(i) /= scale[i];
        } else {
            rot.col(i).setZero();
            rot(i, i) = 1.0f;
            scale[i]  = 1.0f;
        }
    }
    if (rot.determinant() < 0.0f) {
        scale.x() = -scale.x();
        rot.col(0) *= -1.0f;
    }

    Quaterniond q { rot.cast<double>() };
    q.normalize();
    return { q, scale };
}

void Puppet::prepared() {
    for (usize i {}; i < bones.len(); ++i) {
        auto& b = bones[i];
        rstd_assert(b.bind_parent < i.to_primitive() || b.noBindParent());
        // vco bracket only applies to world-anchored puppets (MDLV21): each bone
        // is its own sprite root, and anim pivots around vertex_centroid_offset.
        // Chain LBS (MDLV22+) keeps strict parent.world_bind * local_bind.
        if (b.noBindParent()) {
            b.world_bind = b.local_bind;
            if (world_anchored_bones) {
                b.world_bind.pretranslate(b.vertex_centroid_offset);
            }
        } else {
            b.world_bind = bones[usize(b.bind_parent)].world_bind * b.local_bind;
        }
        b.inv_bind   = b.world_bind.inverse();
        b.simulation = BoneSimulation::Parse(b.simulation_json.as_str());
    }
    for (auto& attachment : attachments) {
        attachment.bind_xform = attachment.local_xform;
        if (usize(attachment.bone_index) >= bones.len()) continue;

        Vec<uint32_t> chain;
        uint32_t      bone_index = attachment.bone_index;
        while (bone_index != NO_PARENT && usize(bone_index) < bones.len()) {
            chain.push(uint32_t(bone_index));
            bone_index = bones[usize(bone_index)].file_parent;
        }

        Eigen::Affine3f bone_bind = Eigen::Affine3f::Identity();
        for (usize i = chain.len(); i > usize();) {
            --i;
            bone_bind = bone_bind * bones[usize(chain[i])].local_bind;
        }
        attachment.bind_xform = bone_bind * attachment.local_xform;
    }
    for (auto& anim : anims) {
        anim.frame_time = 1.0f / anim.fps;
        anim.max_time   = static_cast<double>(anim.length) / anim.fps;
        for (auto& t : anim.bone_tracks) {
            for (auto& f : t.frames) {
                f.quaternion = ToQuaternion(f.angle);
            }
        }
    }
}

Option<usize> Puppet::attachmentIndex(ref<str> name) const noexcept {
    for (usize i {}; i < attachments.len(); ++i) {
        if (attachments[i].name == name) return Some(i);
    }
    return None();
}

Option<Eigen::Affine3f> Puppet::attachmentBindTransform(usize index) const noexcept {
    if (index >= attachments.len()) return None();
    Eigen::Affine3f transform = attachments[index].bind_xform;
    return Some(rstd::move(transform));
}

// Wallpaper Engine rebuilds every bone's rest rotation when an animation layer is visible: the columns of the rest matrix are
// normalised with the fast reciprocal square root (0x5f375a86 and one Newton step: a unit column comes out 0.99831 long), the
// quaternion is read off that matrix like glm::quat_cast does, and the matrix is later built from it without normalising. A
// quarter turn is then 0.17 % small and 0.0025 rad short; no rotation stays exact. Measured in the Windows VM with a one-bone
// puppet and stripes, and decompiled (FUN_1401fdf90 / FUN_140214eb0 / FUN_140215730).
static float FastReciprocalSqrt(float x) {
    const float y0 = __builtin_bit_cast(float, 0x5f375a86u - (__builtin_bit_cast(uint32_t, x) >> 1));
    return (1.5f - x * 0.5f * y0 * y0) * y0;
}

static Quaterniond WeRebuiltRotation(const Matrix3f& linear) {
    Matrix3f m = linear;
    for (int c = 0; c < 3; ++c) {
        const float length_squared = m.col(c).squaredNorm();
        if (length_squared > 1e-12f) m.col(c) *= FastReciprocalSqrt(length_squared);
    }
    const float four_x = m(0, 0) - m(1, 1) - m(2, 2);
    const float four_y = m(1, 1) - m(0, 0) - m(2, 2);
    const float four_z = m(2, 2) - m(0, 0) - m(1, 1);
    const float four_w = m(0, 0) + m(1, 1) + m(2, 2);
    int         biggest = 0;
    float       biggest_value = four_w;
    if (four_x > biggest_value) { biggest = 1; biggest_value = four_x; }
    if (four_y > biggest_value) { biggest = 2; biggest_value = four_y; }
    if (four_z > biggest_value) { biggest = 3; biggest_value = four_z; }
    const float root = __builtin_sqrtf(biggest_value + 1.0f) * 0.5f;
    const float mult = 0.25f / root;
    switch (biggest) {
    case 0: return { root, (m(2, 1) - m(1, 2)) * mult, (m(0, 2) - m(2, 0)) * mult, (m(1, 0) - m(0, 1)) * mult };
    case 1: return { (m(2, 1) - m(1, 2)) * mult, root, (m(1, 0) + m(0, 1)) * mult, (m(0, 2) + m(2, 0)) * mult };
    case 2: return { (m(0, 2) - m(2, 0)) * mult, (m(1, 0) + m(0, 1)) * mult, root, (m(2, 1) + m(1, 2)) * mult };
    default: return { (m(1, 0) - m(0, 1)) * mult, (m(0, 2) + m(2, 0)) * mult, (m(2, 1) + m(1, 2)) * mult, root };
    }
}

// The pose of one bone with several animations' samples mixed by their shares (a blend animation).
// False when none of them animates the bone.
template<typename Contributions>
static bool MixSamples(const Contributions& contributions, usize bone, Puppet::BoneFrame& out) {
    Vector3f    position = Vector3f::Zero();
    Vector3f    scale    = Vector3f::Zero();
    Quaterniond turn(0.0, 0.0, 0.0, 0.0);
    bool        have_turn = false;
    double      total     = 0.0;
    for (const auto& c : contributions) {
        if (bone >= c.anim->bone_tracks.len()) continue;
        const auto& track = c.anim->bone_tracks[bone];
        if (! track.HasTransformSamples()) continue;
        if (c.info.frame_a >= track.frames.len() || c.info.frame_b >= track.frames.len()) continue;
        const auto&  a = track.frames[c.info.frame_a];
        const auto&  b = track.frames[c.info.frame_b];
        const double t = c.info.t;
        const double w = c.weight;
        position += static_cast<float>(w) * Vector3f(a.position * (1.0 - t) + b.position * t);
        scale += static_cast<float>(w) * Vector3f(a.scale * (1.0 - t) + b.scale * t);
        Quaterniond q = NlerpShortest(a.quaternion, b.quaternion, t);
        if (have_turn && turn.coeffs().dot(q.coeffs()) < 0.0) q.coeffs() = -q.coeffs();
        turn.coeffs() += w * q.coeffs();
        have_turn = true;
        total += w;
    }
    if (total <= 0.0) return false;
    out.position   = position / static_cast<float>(total);
    out.scale      = scale / static_cast<float>(total);
    out.angle      = Vector3f::Zero();
    out.quaternion = turn.normalized();
    return true;
}

slice<Eigen::Affine3f> PuppetLayer::genFrame(double time) noexcept {
    updateInterpolation(time);
    const auto& bones                     = m_puppet->bones;
    const bool  world_anchored_bones      = m_puppet->world_anchored_bones;
    const bool  additive_uses_first_frame = m_puppet->additive_uses_first_frame;
    const float physics_dt                = m_physics.Advance(time);

    bool any_visible_layer = false;
    for (const auto& layer : m_layers) {
        if (layer.anim != nullptr && layer.anim_layer.visible) any_visible_layer = true;
    }

    if (m_bind_rotation.len() != bones.len()) {
        m_bind_rotation.clear();
        m_animation_rotation.clear();
        m_bind_scale.clear();
        m_animation_scale.clear();
        for (usize i {}; i < bones.len(); ++i) {
            const auto& bone = bones[i];
            const auto  bind = DecomposeBindLinear(bone.local_bind.linear());
            const auto& ref  = bone.animation_reference.is_some() ? *bone.animation_reference
                                                                  : bone.local_bind;
            const auto  anim = DecomposeBindLinear(ref.linear());
            m_bind_rotation.push(Quaterniond(bind.rotation));
            m_bind_scale.push(Vector3f(bind.scale));
            m_animation_rotation.push(Quaterniond(anim.rotation));
            m_animation_scale.push(Vector3f(anim.scale));
        }
    }

    // Compose local TRS along the animation hierarchy before applying inverse binds.
    for (usize i {}; i < m_final_affines.len(); ++i) {
        const auto& bone   = bones[i];
        auto&       affine = m_final_affines[i];

        rstd_assert(bone.anim_parent < i.to_primitive() || bone.noAnimParent());
        Affine3f parent = Affine3f::Identity();
        if (! bone.noAnimParent()) {
            parent = m_final_affines[usize(bone.anim_parent)];
            if (world_anchored_bones) {
                // MDLV21 child bind poses are already puppet-local; inherit
                // only the parent's animated delta to avoid double transforms.
                parent = parent * bones[usize(bone.anim_parent)].inv_bind.matrix();
            }
        }

        const Puppet::BoneFrame* replace_base_frame { nullptr };
        for (const auto& layer : m_layers) {
            if (! additive_uses_first_frame || layer.anim == nullptr || ! layer.Visible() ||
                layer.IsAdditiveTransform())
                continue;
            if (i >= layer.anim->bone_tracks.len()) continue;
            const auto& track = layer.anim->bone_tracks[i];
            if (! track.HasTransformSamples() || ! HasAuthoredTrack(track)) continue;
            const double blend = rstd::cmp::max(layer.Blend(), 0.0);
            if (blend <= 0.0) continue;
            replace_base_frame = rstd::addressof(track.frames.first().unwrap().get());
            break;
        }

        // Bind state. vco is a fixed render-time pivot offset for root sprite
        // bones (matches world_bind's pretranslate in prepared()) and is added
        // after layer deltas so the replacement anchor stays in puppet space.
        const BindLinear bind_linear { m_bind_rotation[i], m_bind_scale[i] };
        // Older MDLS stores a separate animation rest pose; the mesh bind pose
        // may still describe the unpacked pieces, not the assembled puppet.
        const auto& animation_reference =
            bone.animation_reference.is_some() ? *bone.animation_reference : bone.local_bind;
        const BindLinear animation_linear { m_animation_rotation[i], m_animation_scale[i] };

        const auto& initial_reference =
            additive_uses_first_frame ? bone.local_bind : animation_reference;
        const auto& initial_linear = additive_uses_first_frame ? bind_linear : animation_linear;
        Vector3f    trans { replace_base_frame != nullptr ? replace_base_frame->position
                                                          : initial_reference.translation() };
        Vector3f    scale { replace_base_frame != nullptr ? replace_base_frame->scale
                                                          : initial_linear.scale };
        Quaterniond quat { replace_base_frame != nullptr ? replace_base_frame->quaternion
                                                         : initial_linear.rotation };
        if (any_visible_layer && replace_base_frame == nullptr) {
            quat = WeRebuiltRotation(initial_reference.linear());
        }
        const Quaterniond ident { Quaterniond::Identity() };

        for (auto& layer : m_layers) {
            auto& alayer = layer.anim_layer;
            if (layer.anim == nullptr || ! layer.Visible()) continue;
            if (i >= layer.anim->bone_tracks.len()) continue;

            auto& info  = layer.interp_info;
            auto& track = layer.anim->bone_tracks[i];
            if (! track.HasTransformSamples() ||
                (additive_uses_first_frame && ! HasAuthoredTrack(track)))
                continue;
            // a blend animation poses with its samples mixed by their shares
            const bool         mixed_pose = ! layer.contributions.is_empty();
            Puppet::BoneFrame  mixed;
            if (mixed_pose) {
                if (! MixSamples(layer.contributions, i, mixed)) continue;
            } else if (info.frame_a >= track.frames.len() || info.frame_b >= track.frames.len()) {
                continue;
            }
            auto& frame_base = track.frames.first().unwrap().get();
            auto& frame_a    = mixed_pose ? mixed : track.frames[info.frame_a];
            auto& frame_b    = mixed_pose ? mixed : track.frames[info.frame_b];

            double t     = mixed_pose ? 0.0 : info.t;
            double one_t = 1.0 - t;
            // Per-bone scalar curves do not mask TRS, including zero-scale eyelid poses.
            double blend = rstd::cmp::max(layer.Blend(), 0.0);
            if (blend <= 0.0) continue;

            if (! additive_uses_first_frame && ! layer.IsAdditiveTransform()) {
                Vector3f position = frame_a.position * one_t + frame_b.position * t;
                // root motion belongs to the model, not the pose: the root bone keeps the flagged
                // axes of its first frame
                if ((layer.anim->flags & kRootMotionMask) != 0 && layer.anim->IsRootMotionBone(i)) {
                    const auto& first = track.frames.first().unwrap().get().position;
                    if ((layer.anim->flags & kRootMotionTranslateX) != 0) position.x() = first.x();
                    if ((layer.anim->flags & kRootMotionTranslateY) != 0) position.y() = first.y();
                    if ((layer.anim->flags & kRootMotionTranslateZ) != 0) position.z() = first.z();
                }
                const Vector3f sampled_scale = frame_a.scale * one_t + frame_b.scale * t;
                trans                        = trans * (1.0 - blend) + position * blend;
                scale                        = scale * (1.0 - blend) + sampled_scale * blend;
                quat                         = NlerpShortest(
                    quat, NlerpShortest(frame_a.quaternion, frame_b.quaternion, t), blend);
                continue;
            }

            // Preserve the legacy first-frame compatibility path until its
            // input conversion is known; it is not the Android reference rule.
            const bool use_reference_pose =
                layer.IsAdditiveTransform() && ! additive_uses_first_frame;
            const auto reference_position =
                use_reference_pose ? animation_reference.translation() : frame_base.position;
            const auto reference_rotation =
                use_reference_pose ? animation_linear.rotation : frame_base.quaternion;
            const auto reference_scale =
                use_reference_pose ? animation_linear.scale : frame_base.scale;

            auto pos_a_delta   = frame_a.position - reference_position;
            auto pos_b_delta   = frame_b.position - reference_position;
            auto scale_a_delta = frame_a.scale - reference_scale;
            auto scale_b_delta = frame_b.scale - reference_scale;

            if (use_reference_pose) {
                const auto        sample = NlerpShortest(frame_a.quaternion, frame_b.quaternion, t);
                const Quaterniond delta  = reference_rotation.conjugate() * sample;
                quat *= NlerpShortest(ident, delta, blend);
            } else {
                // Right-multiplied deltas must be expressed in the reference's local space.
                const auto delta_a = reference_rotation.conjugate() * frame_a.quaternion;
                const auto delta_b = reference_rotation.conjugate() * frame_b.quaternion;
                quat *= delta_a.slerp(t, delta_b).slerp(1.0 - blend, ident);
            }
            trans += blend * (pos_a_delta * one_t + pos_b_delta * t);
            scale += blend * (scale_a_delta * one_t + scale_b_delta * t);
        }
        if (bone.noBindParent() && world_anchored_bones) {
            trans += bone.vertex_centroid_offset;
        }
        affine = Affine3f::Identity();
        affine.pretranslate(trans);
        affine.rotate(quat.cast<float>());
        affine.scale(scale);
        if (bone.simulation.is_some()) {
            affine =
                m_physics.Apply(i, *bone.simulation, parent, affine, physics_dt, m_object_scale);
        }
        if (bone.noAnimParent() && (! m_root_offset.isZero() || m_root_yaw != 0.0f)) {
            Affine3f moved = Affine3f::Identity();
            moved.pretranslate(m_root_offset);
            moved.rotate(AngleAxisf(m_root_yaw, Vector3f::UnitY()));
            affine = moved * affine;
        }
        affine = parent * affine;
    }

    for (usize i {}; i < m_final_affines.len() && i < m_script_bone_overrides.len(); ++i) {
        if (m_script_bone_overrides[i].is_some()) {
            m_final_affines[i] = *m_script_bone_overrides[i];
        }
    }

    for (usize i {}; i < m_final_affines.len(); ++i) {
        m_final_affines[i] *= bones[i].inv_bind.matrix();
    }
    applyLocalOverrides(time);
    return m_final_affines.as_slice();
}

slice<Eigen::Affine3f> PuppetLayer::Pose(double time) noexcept {
    if (m_pose_valid && m_pose_time == time) return m_final_affines.as_slice();
    auto  pose  = genFrame(time);
    auto  blend = TextureChannelBlendMap(time);
    bool  same  = m_pose_valid && pose.len() == m_pose_published.len() &&
                 blend.len() == m_blend_published.len();
    if (same && pose.len() > usize(0))
        same = __builtin_memcmp(pose.as_raw_ptr(),
                                m_pose_published.as_slice().as_raw_ptr(),
                                pose.len().to_primitive() * sizeof(Eigen::Affine3f)) == 0;
    if (same && blend.len() > usize(0))
        same = __builtin_memcmp(blend.as_raw_ptr(),
                                m_blend_published.as_slice().as_raw_ptr(),
                                blend.len().to_primitive() * sizeof(float)) == 0;
    if (! same) {
        ++m_pose_version;
        m_pose_published.clear();
        for (usize i {}; i < pose.len(); ++i) m_pose_published.push(Eigen::Affine3f(pose[i]));
        m_blend_published.clear();
        for (usize i {}; i < blend.len(); ++i) m_blend_published.push(float(blend[i]));
    }
    m_pose_valid = true;
    m_pose_time  = time;
    return pose;
}

// The scripts' local poses for this frame (setLocalBoneTransform), parents first, each moving its
// bone and the bone's descendants. A frame at another time drops them.
void PuppetLayer::applyLocalOverrides(double time) noexcept {
    if (m_local_overrides.is_empty()) return;
    if (static_cast<float>(time) != m_local_overrides_time) {
        m_local_overrides.clear();
        return;
    }
    const auto& bones = m_puppet->bones;
    auto        pose  = [&](usize index) -> Affine3f {
        return m_final_affines[index] * bones[index].world_bind;
    };
    Vec<bool> moved;
    for (usize i {}; i < bones.len(); ++i) moved.push(false);
    for (usize i {}; i < m_local_overrides.len(); ++i) {
        if (m_local_overrides[i].is_none()) continue;
        const Affine3f parent =
            bones[i].noAnimParent() ? Affine3f::Identity() : pose(usize(bones[i].anim_parent));
        const Affine3f delta = parent * *m_local_overrides[i] * pose(i).inverse();
        // a bone's descendants come after it, as genFrame requires
        for (usize j = i; j < bones.len(); ++j) {
            const auto& bone = bones[j];
            moved[j]         = j == i || (! bone.noAnimParent() && usize(bone.anim_parent) >= i &&
                                          moved[usize(bone.anim_parent)]);
            if (moved[j]) m_final_affines[j] = delta * m_final_affines[j];
        }
    }
}

static constexpr void genInterpolationInfo(Puppet::Animation::InterpolationInfo& info, double& cur,
                                           usize length, double frame_time, double max_time) {
    // an animation of a single frame (no intervals) holds it
    if (length == usize() || frame_time <= 0.0 || max_time <= 0.0) {
        cur          = 0.0;
        info.frame_a = usize();
        info.frame_b = usize();
        info.t       = 0.0;
        return;
    }
    cur          = (f64(cur) % f64(max_time)).to_primitive();
    double _rate = cur / frame_time;

    // `length` is the number of intervals; the track stores `length + 1`
    // frame samples (frame[0]..frame[length], where frame[length] closes
    // the loop). frame_b = frame_a + 1 is always in-range.
    info.frame_a = usize(static_cast<size_t>(_rate)) % length;
    info.frame_b = info.frame_a + usize(1);
    info.t       = _rate - static_cast<double>(info.frame_a.to_primitive());
}

static constexpr void genSingleInterpolationInfo(Puppet::Animation::InterpolationInfo& info,
                                                 double& cur, usize length, double frame_time,
                                                 double max_time) {
    if (length == usize() || frame_time <= 0.0) {
        cur          = 0.0;
        info.frame_a = usize();
        info.frame_b = usize();
        info.t       = 0.0;
        return;
    }

    cur          = rstd::cmp::min(max_time, rstd::cmp::max(0.0, cur));
    double rate  = cur / frame_time;
    auto   frame = usize(static_cast<size_t>(rate));
    if (frame >= length) {
        info.frame_a = length - usize(1);
        info.frame_b = length;
        info.t       = 1.0;
        return;
    }

    info.frame_a = frame;
    info.frame_b = frame + usize(1);
    info.t       = rate - static_cast<double>(frame.to_primitive());
}

Puppet::Animation::InterpolationInfo
Puppet::Animation::getInterpolationInfo(double* cur_time) const {
    return getInterpolationInfoAs(mode, cur_time);
}

Puppet::Animation::InterpolationInfo
Puppet::Animation::getInterpolationInfoAs(PlayMode mode, double* cur_time) const {
    InterpolationInfo _info;
    auto&             _cur_time = *cur_time;

    if (mode == PlayMode::Loop) {
        const auto frame_count = usize(static_cast<size_t>(length));
        genInterpolationInfo(_info, _cur_time, frame_count, frame_time, max_time);
    } else if (mode == PlayMode::Single) {
        const auto frame_count = usize(static_cast<size_t>(length));
        genSingleInterpolationInfo(_info, _cur_time, frame_count, frame_time, max_time);
    } else if (mode == PlayMode::Mirror) {
        // Frames 0..length stored; mirror cycle is 0,1,..,length,length-1,..,0
        // (2*length intervals). Map any f in [0, 2*length] back into [0, length].
        const auto frame_count = usize(static_cast<size_t>(length));
        const auto _get_frame  = [frame_count](usize frame) {
            return frame <= frame_count ? frame : (frame_count * usize(2) - frame);
        };
        genInterpolationInfo(_info, _cur_time, frame_count * usize(2), frame_time, max_time * 2.0);
        _info.frame_a = _get_frame(_info.frame_a);
        _info.frame_b = _get_frame(_info.frame_b);
    }

    return _info;
}

auto Puppet::Animation::RootMotionBone() const -> Option<usize> {
    if ((flags & kRootMotionMask) == 0 || source_clip.is_none() || source_clip->motion_root_bone < 0)
        return None();
    const auto bone = usize(static_cast<size_t>(source_clip->motion_root_bone));
    if (bone >= bone_tracks.len() || ! bone_tracks[bone].HasTransformSamples()) return None();
    return Some(usize(bone));
}

namespace
{

constexpr double kPi = 3.14159265358979323846;

// where the root bone is and which way it faces (about the vertical axis) at `time`
struct RootPose {
    Vector3f position { Vector3f::Zero() };
    double   heading { 0.0 };
};

RootPose SampleRoot(const Puppet::Animation& anim, usize bone, double time) {
    double at   = time;
    auto   info = anim.getInterpolationInfoAs(Puppet::PlayMode::Single, &at);
    const auto& track = anim.bone_tracks[bone];
    RootPose    pose;
    if (info.frame_a >= track.frames.len() || info.frame_b >= track.frames.len()) return pose;
    const auto& a = track.frames[info.frame_a];
    const auto& b = track.frames[info.frame_b];
    pose.position = a.position * static_cast<float>(1.0 - info.t) + b.position * static_cast<float>(info.t);
    const Quaterniond turn    = NlerpShortest(a.quaternion, b.quaternion, info.t);
    const Vector3d    forward = turn * Vector3d::UnitZ();
    pose.heading              = std::atan2(forward.x(), forward.z());
    return pose;
}

} // namespace

auto Puppet::Animation::RootMotionBetween(double from, double to) const -> RootMotionStep {
    RootMotionStep step;
    auto           bone = RootMotionBone();
    if (bone.is_none()) return step;
    const RootPose a = SampleRoot(*this, *bone, from);
    const RootPose b = SampleRoot(*this, *bone, to);
    const Vector3f d = b.position - a.position;
    step.translation = Vector3f((flags & kRootMotionTranslateX) != 0 ? d.x() : 0.0f,
                                (flags & kRootMotionTranslateY) != 0 ? d.y() : 0.0f,
                                (flags & kRootMotionTranslateZ) != 0 ? d.z() : 0.0f);
    if ((flags & kRootMotionYaw) != 0) {
        double turn = b.heading - a.heading;
        while (turn > kPi) turn -= 2.0 * kPi;
        while (turn < -kPi) turn += 2.0 * kPi;
        step.yaw_degrees = static_cast<float>(turn * 180.0 / kPi);
    }
    return step;
}

auto Puppet::Animation::RootMotionOver(double from, double to) const -> RootMotionStep {
    RootMotionStep step;
    if (RootMotionBone().is_none() || max_time <= 0.0 || from == to) return step;
    auto add = [&](const RootMotionStep& part, double scale) {
        step.translation += part.translation * static_cast<float>(scale);
        step.yaw_degrees += part.yaw_degrees * static_cast<float>(scale);
    };
    if (mode != PlayMode::Loop) {
        const double a = rstd::cmp::min(max_time, rstd::cmp::max(0.0, from));
        const double b = rstd::cmp::min(max_time, rstd::cmp::max(0.0, to));
        add(RootMotionBetween(a, b), 1.0);
        return step;
    }
    // a loop, played forward (its position wraps, or keeps growing): the rest of the cycle it
    // leaves, whole cycles, then the part of the one it ends in
    const double first = std::floor(from / max_time);
    double       loops = std::floor(to / max_time) - first;
    const double a     = from - first * max_time;
    const double b     = to - std::floor(to / max_time) * max_time;
    if (loops <= 0.0 && b < a) loops = 1.0;
    if (loops <= 0.0) {
        add(RootMotionBetween(a, b), 1.0);
        return step;
    }
    add(RootMotionBetween(a, max_time), 1.0);
    add(RootMotionBetween(0.0, max_time), loops - 1.0);
    add(RootMotionBetween(0.0, b), 1.0);
    return step;
}

auto PuppetLayer::AnimationLayer::Clone() const -> AnimationLayer {
    return AnimationLayer {
        .id        = id,
        .rate      = rate,
        .blend     = blend,
        .visible   = visible,
        .cur_time  = cur_time,
        .layer_id  = layer_id,
        .name      = name.clone(),
        .additive  = additive,
        .blendin   = blendin,
        .blendout  = blendout,
        .blendtime = blendtime,
        .single    = single,
        .blend_animation    = blend_animation,
        .blend_animation_id = blend_animation_id,
        .parameters         = parameters.clone(),
        .state_machine      = state_machine,
        .state_machine_id   = state_machine_id,
        .has_target         = has_target,
        .target_id          = target_id,
    };
}

static ref<str> PuppetAnimationMode(Puppet::PlayMode mode) {
    switch (mode) {
    case Puppet::PlayMode::Loop: return "loop"_str;
    case Puppet::PlayMode::Mirror: return "mirror"_str;
    case Puppet::PlayMode::Single: return "single"_str;
    }
    rstd::unreachable();
}

void PuppetLayer::prepared(slice<AnimationLayer> alayers) {
    m_layers.clear();
    m_layers.reserve(alayers.len());
    for (usize i {}; i < alayers.len(); ++i) m_layers.emplace_back();
    m_playbacks.clear();
    m_playbacks.reserve(alayers.len());
    m_texture_channel_blend_map.clear();

    usize texture_channel_count {};
    for (const auto& animation : m_puppet->anims) {
        texture_channel_count =
            rstd::cmp::max(texture_channel_count, TextureChannelTrackCount(animation));
    }
    const usize blend_map_size = ((texture_channel_count + usize(3)) / usize(4)) * usize(4);
    m_texture_channel_blend_map.reserve(blend_map_size);
    for (usize index {}; index < blend_map_size; ++index) m_texture_channel_blend_map.push(0.0f);

    const auto&           anims         = m_puppet->anims;
    const AnimationLayer* additive_base = nullptr;
    bool                  has_replace   = false;
    // The animation a layer plays: its own, or for a blend animation the first sample's.
    auto sample_animation = [&](const StateNode& node) -> const Puppet::Animation* {
        usize source = usize(static_cast<size_t>(node.source));
        if (node.IsBlendSource()) {
            const auto& blends = m_puppet->graph.blend_animations;
            if (source >= blends.len() || blends[source].samples.is_empty()) return nullptr;
            source = usize(static_cast<size_t>(blends[source].samples[usize()].animation));
        }
        return source < anims.len() ? rstd::addressof(anims[source]) : nullptr;
    };
    auto resolve = [&](const AnimationLayer& layer, Option<usize>* blend,
                       Option<usize>* machine) -> const Puppet::Animation* {
        if (layer.state_machine) {
            const auto& machines = m_puppet->graph.state_machines;
            for (usize m {}; m < machines.len(); ++m) {
                if (static_cast<double>(machines[m].id) != layer.state_machine_id) continue;
                if (machines[m].states.is_empty()) return nullptr;
                rstd::uint32_t entry = 0;
                rstd::uint32_t target = machines[m].default_target;
                if (layer.has_target) {
                    target = kNoIndex;
                    for (usize t {}; t < machines[m].targets.len(); ++t)
                        if (static_cast<double>(machines[m].targets[t].id) == layer.target_id)
                            target = static_cast<rstd::uint32_t>(t.to_primitive());
                }
                if (target != kNoIndex && usize(static_cast<size_t>(target)) < machines[m].targets.len())
                    entry = machines[m].targets[usize(static_cast<size_t>(target))].entry_state;
                if (usize(static_cast<size_t>(entry)) >= machines[m].states.len()) entry = 0;
                if (machine != nullptr) *machine = Some(m);
                return sample_animation(machines[m].states[usize(static_cast<size_t>(entry))]);
            }
            return nullptr;
        }
        if (layer.blend_animation) {
            const auto& blends = m_puppet->graph.blend_animations;
            for (usize b {}; b < blends.len(); ++b) {
                if (static_cast<double>(blends[b].id) != layer.blend_animation_id) continue;
                if (blends[b].samples.is_empty()) return nullptr;
                const auto first = usize(static_cast<size_t>(blends[b].samples[usize()].animation));
                if (first >= anims.len()) return nullptr;
                if (blend != nullptr) *blend = Some(b);
                return rstd::addressof(anims[first]);
            }
            return nullptr;
        }
        for (const auto& anim : anims) {
            if (layer.id == anim.id) return rstd::addressof(anim);
        }
        return nullptr;
    };
    auto exists = [&](const auto& layer) { return resolve(layer, nullptr, nullptr) != nullptr; };
    for (usize i {}; i < alayers.len(); ++i) {
        const auto& layer = alayers[i];
        if (! layer.visible || ! exists(layer)) continue;
        if (layer.additive) {
            if (! has_replace && additive_base == nullptr && layer.blend > 0.0) {
                additive_base = rstd::addressof(layer);
            }
            continue;
        }
        has_replace   = true;
        additive_base = nullptr;
    }

    for (usize i = alayers.len(); i != usize();) {
        --i;
        const auto&              layer     = alayers[i];
        auto                     out_layer = layer.Clone();
        Option<usize>            blend_index;
        Option<usize>            machine_index;
        const Puppet::Animation* matched = resolve(layer, &blend_index, &machine_index);
        const bool               ok      = matched != nullptr;

        Option<Arc<SceneAnimationPlayback>> playback;
        if (ok) {
            auto clip  = Arc<SceneAnimationClip>::make(SceneAnimationClipSpec {
                .name =
                    ! out_layer.name.is_empty() ? out_layer.name.clone() : matched->name.clone(),
                .mode = String::make(out_layer.single ? "single"_str
                                                      : PuppetAnimationMode(matched->mode)),
                .fps  = static_cast<float>(matched->fps),
                .end  = i32(matched->length),
            });
            auto value = Arc<SceneAnimationPlayback>::make(rstd::move(clip), out_layer.rate <= 0.0);
            if (out_layer.rate > 0.0) value->SetRate(static_cast<float>(out_layer.rate));
            playback = Some(rstd::move(value));
        }

        Vec<float> parameter_values;
        if (blend_index.is_some() || machine_index.is_some()) {
            for (const auto& parameter : m_puppet->graph.parameters)
                parameter_values.push(float(parameter.value));
            for (const auto& given : layer.parameters) {
                const auto& parameters = m_puppet->graph.parameters;
                for (usize p {}; p < parameters.len(); ++p) {
                    if (static_cast<double>(parameters[p].id) == given.id)
                        parameter_values[p] = parameters[p].Clamp(given.value);
                }
            }
        }

        m_layers[i] = Layer {
            .anim_layer           = rstd::move(out_layer),
            .anim                 = ok ? matched : nullptr,
            .playback             = rstd::move(playback),
            .legacy_absolute_base = m_puppet->additive_uses_first_frame && ok &&
                                    rstd::addressof(layer) == additive_base,
            .blend_index          = rstd::move(blend_index),
            .parameter_values     = rstd::move(parameter_values),
            .machine_index        = rstd::move(machine_index),
        };
        if (m_layers[i].machine_index.is_some()) {
            const auto& machine = m_puppet->graph.state_machines[*m_layers[i].machine_index];
            Vec<double> cycles;
            for (const auto& node : machine.states) {
                const auto* anim = sample_animation(node);
                cycles.push(double(anim != nullptr ? anim->max_time : 0.0));
            }
            rstd::uint32_t target = machine.default_target;
            if (layer.has_target) {
                target = kNoIndex;
                for (usize t {}; t < machine.targets.len(); ++t)
                    if (static_cast<double>(machine.targets[t].id) == layer.target_id)
                        target = static_cast<rstd::uint32_t>(t.to_primitive());
            }
            auto player = StateMachinePlayer(machine, rstd::move(cycles), 0x9E3779B97F4A7C15ull + i.to_primitive());
            player.Start(target);
            m_layers[i].machine = Some(rstd::move(player));
        }
    }
    for (const auto& layer : m_layers) {
        if (layer.playback.is_some()) m_playbacks.push((*layer.playback).clone());
    }
}

auto PuppetLayer::AnimationIdNamed(ref<str> name) const -> Option<rstd::int32_t> {
    for (const auto& animation : m_puppet->anims) {
        if (animation.name == name) return Some(rstd::int32_t(animation.id));
    }
    return None();
}

auto PuppetLayer::AddAnimationLayer(AnimationLayer layer, bool single) -> Option<usize> {
    bool known = false;
    for (const auto& animation : m_puppet->anims) known = known || animation.id == layer.id;
    if (! known) return None();
    layer.single = single;
    Vec<AnimationLayer>                      layers;
    Vec<Option<Arc<SceneAnimationPlayback>>> playbacks;
    Vec<Option<Arc<SceneAnimationLayer>>>    states;
    for (const auto& current : m_layers) {
        layers.push(current.anim_layer.Clone());
        playbacks.push(current.playback.is_some() ? Some((*current.playback).clone()) : None());
        states.push(current.state.is_some() ? Some((*current.state).clone()) : None());
    }
    layers.push(rstd::move(layer));
    prepared(layers.as_slice());
    for (usize index {}; index < playbacks.len(); ++index) {
        if (playbacks[index].is_some() && m_layers[index].playback.is_some())
            m_layers[index].playback = Some((*playbacks[index]).clone());
        if (states[index].is_some()) m_layers[index].state = Some((*states[index]).clone());
    }
    m_playbacks.clear();
    for (const auto& current : m_layers)
        if (current.playback.is_some()) m_playbacks.push((*current.playback).clone());
    return Some(m_layers.len() - usize(1));
}

bool PuppetLayer::RemoveAnimationLayer(const SceneAnimationPlayback& playback) {
    Vec<AnimationLayer>                      layers;
    Vec<Option<Arc<SceneAnimationPlayback>>> playbacks;
    Vec<Option<Arc<SceneAnimationLayer>>>    states;
    bool                                     found = false;
    for (const auto& current : m_layers) {
        if (current.playback.is_some() &&
            (*current.playback).as_ptr().as_raw_ptr() == rstd::addressof(playback)) {
            found = true;
            continue;
        }
        layers.push(current.anim_layer.Clone());
        playbacks.push(current.playback.is_some() ? Some((*current.playback).clone()) : None());
        states.push(current.state.is_some() ? Some((*current.state).clone()) : None());
    }
    if (! found) return false;
    prepared(layers.as_slice());
    for (usize index {}; index < playbacks.len(); ++index) {
        if (playbacks[index].is_some() && m_layers[index].playback.is_some())
            m_layers[index].playback = Some((*playbacks[index]).clone());
        if (states[index].is_some()) m_layers[index].state = Some((*states[index]).clone());
    }
    m_playbacks.clear();
    for (const auto& current : m_layers)
        if (current.playback.is_some()) m_playbacks.push((*current.playback).clone());
    return true;
}

uint32_t PuppetLayer::boneIndex(ref<str> name) const noexcept {
    for (usize i {}; i < m_puppet->bones.len(); ++i) {
        if (m_puppet->bones[i].name == name) {
            return static_cast<uint32_t>(i.to_primitive()) + 1;
        }
    }
    return 0;
}

// Each bone's parent in boneIndex's numbering: 0 for a root.
Vec<uint32_t> PuppetLayer::boneParents() const {
    Vec<uint32_t> parents;
    for (const auto& bone : m_puppet->bones) {
        parents.push(bone.file_parent == Puppet::NO_PARENT ? uint32_t(0) : bone.file_parent + 1);
    }
    return parents;
}

auto PuppetLayer::AnimationPlayback(i32 layer_id) const -> Option<Arc<SceneAnimationPlayback>> {
    for (const auto& layer : m_layers) {
        if (i32(layer.anim_layer.layer_id) == layer_id && layer.playback.is_some())
            return Some((*layer.playback).clone());
    }
    return None();
}

auto PuppetLayer::AnimationPlaybackAt(usize index) const -> Option<Arc<SceneAnimationPlayback>> {
    if (index >= m_layers.len() || m_layers[index].playback.is_none()) return None();
    return Some((*m_layers[index].playback).clone());
}

void PuppetLayer::SetAnimationVisible(i32 layer_id, bool visible) {
    for (auto& layer : m_layers) {
        if (i32(layer.anim_layer.layer_id) != layer_id) continue;
        if (layer.state.is_some())
            (*layer.state)->SetVisible(visible);
        else
            layer.anim_layer.visible = visible;
    }
}

void PuppetLayer::SetRuntimeAnimationLayer(usize index, Arc<SceneAnimationLayer> state) {
    if (index < m_layers.len()) m_layers[index].state = Some(rstd::move(state));
}

auto PuppetLayer::IndexOfRuntimeLayer(const SceneAnimationLayer& state) const -> Option<usize> {
    for (usize i {}; i < m_layers.len(); ++i) {
        if (m_layers[i].state.is_some() &&
            (*m_layers[i].state).as_ptr().as_raw_ptr() == rstd::addressof(state))
            return Some(usize(i));
    }
    return None();
}

// Whether `bone` (as boneIndex numbers it; None for every bone) is bone `i`.
static bool NamesBone(Option<uint32_t> bone, usize i) {
    return bone.is_none() || (*bone != 0 && usize(*bone - 1) == i);
}

void PuppetLayer::ApplyBoneImpulse(Option<uint32_t> bone, const Vector3f& directional,
                                   const Vector3f& angular) {
    for (usize i {}; i < m_puppet->bones.len(); ++i) {
        const auto& simulation = m_puppet->bones[i].simulation;
        if (simulation.is_none() || ! NamesBone(bone, i)) continue;
        m_physics.Impulse(i, *simulation, directional, angular);
    }
}

void PuppetLayer::ResetBonePhysics(Option<uint32_t> bone) {
    for (usize i {}; i < m_puppet->bones.len(); ++i) {
        if (NamesBone(bone, i)) m_physics.Reset(i);
    }
}

Option<Eigen::Affine3f> PuppetLayer::boneTransform(uint32_t index, double time) noexcept {
    if (index == 0) return None();
    const usize zero_based(index - 1);
    if (zero_based >= m_puppet->bones.len()) return None();
    auto frame = genFrame(time);
    if (zero_based >= frame.len()) return None();
    Eigen::Affine3f transform = frame[zero_based] * m_puppet->bones[zero_based].world_bind;
    return Some(rstd::move(transform));
}

Option<Eigen::Affine3f> PuppetLayer::localBoneTransform(uint32_t index, double time) noexcept {
    if (index == 0) return None();
    const usize zero_based(index - 1);
    const auto& bones = m_puppet->bones;
    if (zero_based >= bones.len()) return None();
    auto     frame = genFrame(time);
    Affine3f local = frame[zero_based] * bones[zero_based].world_bind;
    if (! bones[zero_based].noAnimParent()) {
        const usize parent(bones[zero_based].anim_parent);
        local = (frame[parent] * bones[parent].world_bind).inverse() * local;
    }
    return Some(rstd::move(local));
}

bool PuppetLayer::setBoneTransform(uint32_t index, const Eigen::Affine3f& pose,
                                   double time) noexcept {
    if (index == 0) return false;
    const usize zero_based(index - 1);
    const auto& bones = m_puppet->bones;
    if (zero_based >= bones.len()) return false;
    Affine3f local = pose;
    if (! bones[zero_based].noAnimParent()) {
        auto        frame = genFrame(time);
        const usize parent(bones[zero_based].anim_parent);
        local = (frame[parent] * bones[parent].world_bind).inverse() * pose;
    }
    return setLocalBoneTransform(index, local, time);
}

bool PuppetLayer::setLocalBoneTransform(uint32_t index, const Eigen::Affine3f& local,
                                        double time) noexcept {
    if (index == 0 || usize(index - 1) >= m_puppet->bones.len()) return false;
    const float frame_time = static_cast<float>(time);
    if (m_local_overrides.is_empty() || frame_time != m_local_overrides_time) {
        m_local_overrides.clear();
        for (usize i {}; i < m_puppet->bones.len(); ++i) m_local_overrides.push(None());
        m_local_overrides_time = frame_time;
    }
    (void)m_local_overrides[usize(index - 1)].insert(local);
    return true;
}

Option<usize> PuppetLayer::attachmentIndex(ref<str> name) const noexcept {
    return m_puppet->attachmentIndex(name);
}

Option<Eigen::Affine3f> PuppetLayer::attachmentTransform(usize index, double time) noexcept {
    if (index >= m_puppet->attachments.len()) return None();
    const auto& attachment = m_puppet->attachments[index];
    const usize bone_index(attachment.bone_index);
    if (bone_index >= m_puppet->bones.len()) return None();

    auto frame = genFrame(time);
    if (bone_index >= frame.len()) return None();
    Eigen::Affine3f transform = frame[bone_index] * attachment.bind_xform;
    return Some(rstd::move(transform));
}

auto PuppetLayer::AnimationPlaybacks() const noexcept -> slice<Arc<SceneAnimationPlayback>> {
    return m_playbacks.as_slice();
}

auto PuppetLayer::MorphWeights(double time) noexcept -> Vec<float> {
    updateInterpolation(time);
    Vec<float> weights;
    for (const auto& layer : m_layers) {
        if (layer.anim == nullptr || ! layer.anim_layer.visible || layer.anim->v4_events.is_empty())
            continue;
        const double blend = rstd::cmp::max(layer.anim_layer.blend, 0.0);
        if (blend <= 0.0) continue;
        const auto& info = layer.interp_info;
        for (const auto& curve : layer.anim->v4_events[usize()].curves) {
            const usize shape(curve.id);
            while (weights.len() <= shape) weights.push(0.0f);
            if (curve.values.is_empty()) continue;
            const usize last  = curve.values.len() - usize(1);
            const auto  value = [&](usize frame) {
                return static_cast<double>(curve.values[rstd::cmp::min(frame, last)]);
            };
            const double sampled =
                value(info.frame_a) * (1.0 - info.t) + value(info.frame_b) * info.t;
            const double current = weights[shape];
            weights[shape] = static_cast<float>(layer.anim_layer.additive
                                                    ? current + blend * sampled
                                                    : current * (1.0 - blend) + sampled * blend);
        }
    }
    return weights;
}

auto PuppetLayer::TextureChannelBlendMap(double time) noexcept -> slice<float> {
    updateInterpolation(time);
    for (auto& value : m_texture_channel_blend_map) value = 0.0f;

    for (const auto& layer : m_layers) {
        if (layer.anim == nullptr || ! layer.Visible() || layer.anim->trans.is_none()) continue;

        const auto& animation = *layer.anim;
        const auto& trans     = *animation.trans;
        usize       channel {};
        auto        apply = [&](const Vec<float>& track) {
            if (! IsTextureChannelTrack(animation, track)) return;
            if (channel >= m_texture_channel_blend_map.len()) return;

            const float sample = SampleTextureChannelTrack(track, layer.interp_info);
            const float blend  = static_cast<float>(rstd::cmp::max(layer.Blend(), 0.0));
            auto&       value  = m_texture_channel_blend_map[channel];
            if (layer.anim_layer.additive) {
                value += sample * blend;
            } else {
                const float weight = rstd::cmp::min(1.0f, blend);
                value              = value * (1.0f - weight) + sample * weight;
            }
            ++channel;
        };

        apply(trans.main_track);
        for (const auto& track : trans.tail_tracks) apply(track);
    }
    return m_texture_channel_blend_map.as_slice();
}

// The samples a state of a state machine poses with: its animation, or the samples of its blend
// animation, each at `time` seconds (the state's own clock), their shares times `weight`.
static void AddStateSamples(const Puppet& puppet, const StateNode& node, double time, float weight,
                            const Vec<float>& parameters, auto&& emit) {
    const auto& graph = puppet.graph;
    auto        push  = [&](usize index, double at, float share) {
        if (index >= puppet.anims.len() || share <= 0.0f) return;
        emit(index, at, share);
    };
    if (! node.IsBlendSource()) {
        push(usize(static_cast<size_t>(node.source)), time, weight);
        return;
    }
    const auto source = usize(static_cast<size_t>(node.source));
    if (source >= graph.blend_animations.len()) return;
    const auto& blend = graph.blend_animations[source];
    if (blend.samples.is_empty()) return;
    auto value = [&](rstd::uint32_t parameter) {
        const auto at = usize(static_cast<size_t>(parameter));
        if (at >= parameters.len() || at >= graph.parameters.len()) return 0.0f;
        return graph.parameters[at].Normalised(parameters[at]);
    };
    const auto weights = ComputeBlendWeights(
        blend, value(blend.param_x), blend.two_dimensional ? value(blend.param_y) : 0.0f);
    const auto first = usize(static_cast<size_t>(blend.samples[usize()].animation));
    const double length = first < puppet.anims.len() ? puppet.anims[first].max_time : 0.0;
    const double phase  = length > 0.0 ? (time > length ? 1.0 : time / length) : 0.0;
    for (const auto& share : weights) {
        const auto index = usize(static_cast<size_t>(
            blend.samples[usize(static_cast<size_t>(share.sample))].animation));
        if (index >= puppet.anims.len()) continue;
        push(index, phase * puppet.anims[index].max_time, weight * share.weight);
    }
}

void PuppetLayer::updateInterpolation(double time) noexcept {
    if (! m_root_started || time != m_root_time) {
        m_root_step    = RootMotionStep {};
        m_root_time    = time;
        m_root_started = true;
    }
    for (auto& layer : m_layers) {
        if (layer) {
            double position   = layer.playback.is_some() ? (*layer.playback)->PositionSeconds()
                                                         : layer.anim_layer.cur_time;
            // root motion: what the root bone did since the last step, scaled by the layer's share
            if (layer.contributions.is_empty() && layer.machine.is_none() &&
                layer.anim->RootMotionBone().is_some()) {
                if (layer.root_position.is_some() && *layer.root_position != position &&
                    layer.Visible()) {
                    const auto step = layer.anim->RootMotionOver(*layer.root_position, position);
                    const float share = static_cast<float>(rstd::cmp::max(layer.Blend(), 0.0));
                    m_root_step.translation += step.translation * share;
                    m_root_step.yaw_degrees += step.yaw_degrees * share;
                    if (m_root_motion) {
                        m_root_offset += step.translation * share;
                        m_root_yaw += step.yaw_degrees * share * 0.017453292519943295f;
                    }
                }
                layer.root_position = Some(double(position));
            }
            layer.interp_info = layer.anim->getInterpolationInfo(&position);
            layer.contributions.clear();
            if (layer.machine.is_some()) {
                // a state machine: time passes only while the layer shows
                const double step = layer.machine_time < 0.0 || time < layer.machine_time
                                        ? 0.0
                                        : time - layer.machine_time;
                layer.machine_time = time;
                const double rate = layer.state.is_some() ? static_cast<double>((*layer.state)->Rate())
                                                          : layer.anim_layer.rate;
                if (layer.Visible() && step > 0.0 && rate > 0.0) layer.machine->Advance(step * rate);
                const auto& machine = m_puppet->graph.state_machines[*layer.machine_index];
                for (const auto& share : layer.machine->Contributions()) {
                    AddStateSamples(
                        *m_puppet, machine.states[usize(static_cast<size_t>(share.state))],
                        share.time, share.weight, layer.parameter_values,
                        [&](usize index, double at, float weight) {
                            const auto& anim = m_puppet->anims[index];
                            layer.contributions.push(Layer::Contribution {
                                .anim = rstd::addressof(anim),
                                .info = anim.getInterpolationInfoAs(Puppet::PlayMode::Single, &at),
                                .weight = weight,
                                .animation_index = index,
                            });
                        });
                }
                continue;
            }
            if (layer.blend_index.is_none()) continue;
            // a blend animation: its first sample sets the clock, the others play at the same
            // fraction of their own length
            const auto& graph = m_puppet->graph;
            const auto& blend = graph.blend_animations[*layer.blend_index];
            auto        value = [&](rstd::uint32_t parameter) {
                if (parameter >= layer.parameter_values.len().to_primitive()) return 0.0f;
                return graph.parameters[usize(static_cast<size_t>(parameter))].Normalised(
                    layer.parameter_values[usize(static_cast<size_t>(parameter))]);
            };
            const auto weights = ComputeBlendWeights(
                blend, value(blend.param_x), blend.two_dimensional ? value(blend.param_y) : 0.0f);
            const double length = layer.anim->max_time;
            const double phase  = length > 0.0 ? position / length : 0.0;
            for (const auto& share : weights) {
                const auto index = usize(static_cast<size_t>(
                    blend.samples[usize(static_cast<size_t>(share.sample))].animation));
                if (index >= m_puppet->anims.len() || share.weight <= 0.0f) continue;
                const auto& anim = m_puppet->anims[index];
                double      at   = phase * anim.max_time;
                layer.contributions.push(Layer::Contribution {
                    .anim            = rstd::addressof(anim),
                    .info            = anim.getInterpolationInfo(&at),
                    .weight          = share.weight,
                    .animation_index = index,
                });
            }
        }
    }
}

// Whether the layer's blend animation (or the blend animations of its machine's states) reads the
// graph parameter `number`.
static bool ReadsParameter(const AnimationGraph& graph, const Option<usize>& blend_index,
                           const Option<usize>& machine_index, rstd::uint32_t number) {
    auto reads = [&](const BlendAnimation& blend) {
        return number == blend.param_x || (blend.two_dimensional && number == blend.param_y);
    };
    if (blend_index.is_some()) return reads(graph.blend_animations[*blend_index]);
    if (machine_index.is_none()) return false;
    for (const auto& state : graph.state_machines[*machine_index].states) {
        const auto source = usize(static_cast<size_t>(state.source));
        if (state.IsBlendSource() && source < graph.blend_animations.len() &&
            reads(graph.blend_animations[source]))
            return true;
    }
    return false;
}

bool PuppetLayer::SetBlendParameter(usize index, ref<str> name, float value) {
    if (index >= m_layers.len()) return false;
    auto& layer = m_layers[index];
    if (layer.blend_index.is_none() && layer.machine_index.is_none()) return false;
    const auto& graph = m_puppet->graph;
    auto        slot  = graph.ParameterNamed(name);
    if (slot.is_none() || ! ReadsParameter(graph, layer.blend_index, layer.machine_index, *slot))
        return false;
    const auto at              = usize(static_cast<size_t>(*slot));
    layer.parameter_values[at] = graph.parameters[at].Clamp(value);
    return true;
}

auto PuppetLayer::GetBlendParameter(usize index, ref<str> name) const -> Option<float> {
    if (index >= m_layers.len()) return None();
    const auto& layer = m_layers[index];
    if (layer.blend_index.is_none() && layer.machine_index.is_none()) return None();
    const auto& graph = m_puppet->graph;
    auto        slot  = graph.ParameterNamed(name);
    if (slot.is_none() || ! ReadsParameter(graph, layer.blend_index, layer.machine_index, *slot))
        return None();
    return Some(float(layer.parameter_values[usize(static_cast<size_t>(*slot))]));
}

bool PuppetLayer::ResetBlendParameter(usize index, ref<str> name) {
    auto current = GetBlendParameter(index, name);
    if (current.is_none()) return false;
    const auto& graph = m_puppet->graph;
    const auto  at    = usize(static_cast<size_t>(*graph.ParameterNamed(name)));
    m_layers[index].parameter_values[at] = graph.parameters[at].value;
    m_pose_valid                         = false;
    return true;
}

bool PuppetLayer::ResetBlendParameters(usize index) {
    if (index >= m_layers.len() ||
        (m_layers[index].blend_index.is_none() && m_layers[index].machine_index.is_none()))
        return false;
    const auto& parameters = m_puppet->graph.parameters;
    for (usize p {}; p < parameters.len(); ++p)
        m_layers[index].parameter_values[p] = parameters[p].value;
    m_pose_valid = false;
    return true;
}

auto PuppetLayer::PlayingSamples(usize index) const -> Vec<SampleShare> {
    Vec<SampleShare> out;
    if (index >= m_layers.len() || ! m_layers[index]) return out;
    const auto& layer = m_layers[index];
    if (layer.blend_index.is_some() || layer.machine_index.is_some()) {
        for (const auto& c : layer.contributions)
            out.push(SampleShare { .animation = c.animation_index, .weight = c.weight });
        return out;
    }
    for (usize a {}; a < m_puppet->anims.len(); ++a) {
        if (rstd::addressof(m_puppet->anims[a]) == layer.anim)
            out.push(SampleShare { .animation = a, .weight = 1.0f });
    }
    return out;
}

bool PuppetLayer::HasDrawOrderAnimation() const {
    for (const auto& animation : m_puppet->anims) {
        if (! animation.scalar_curves.is_empty()) return true;
    }
    return false;
}

auto PuppetLayer::DrawOrder(slice<PartOrder> parts) const -> Vec<usize> {
    Vec<double> values;
    values.reserve(m_puppet->bones.len());
    for (const auto& bone : m_puppet->bones) values.emplace_back(bone.draw_order);
    for (const auto& layer : m_layers) {
        if (! layer.anim || ! layer.Visible()) continue;
        const double weight = rstd::cmp::min(1.0, rstd::cmp::max(0.0, layer.Blend()));
        if (weight == 0.0) continue;
        double     position = layer.playback.is_some() ? (*layer.playback)->PositionSeconds()
                                                       : layer.anim_layer.cur_time;
        const auto info     = layer.anim->getInterpolationInfo(&position);
        for (usize bone {}; bone < values.len() && bone < layer.anim->scalar_curves.len(); ++bone) {
            if (bone < layer.anim->bone_tracks.len() &&
                (layer.anim->bone_tracks[bone].unk & 3) == 1)
                continue;
            const auto& curve = layer.anim->scalar_curves[bone].values;
            if (curve.is_empty()) continue;
            // Draw order is sampled at the current keyframe, without TRS interpolation.
            const auto frame =
                rstd::cmp::min(info.t == 1.0 ? info.frame_b : info.frame_a, curve.len() - usize(1));
            const double sample = curve[frame];
            auto&        value  = values[bone];
            if (layer.anim_layer.additive) {
                const double next = value + weight * (sample - m_puppet->bones[bone].draw_order);
                value = rstd::cmp::min(rstd::cmp::max(sample, value),
                                       rstd::cmp::max(rstd::cmp::min(sample, value), next));
            } else {
                value += weight * (sample - value);
            }
        }
    }
    Vec<i32>   keys;
    Vec<usize> order;
    keys.reserve(parts.len());
    order.reserve(parts.len());
    for (usize index {}; index < parts.len(); ++index) {
        const auto&  part  = parts[index];
        const usize  bone  = rstd::as_cast<usize>(part.bone);
        const double value = (bone < values.len() ? values[bone] : 0.0) +
                             static_cast<double>(part.offset.to_primitive());
        const double key = f64(value).is_nan()
                               ? 0.0
                               : rstd::cmp::min(2147483647.0, rstd::cmp::max(-2147483648.0, value));
        keys.push(i32(static_cast<rstd::int32_t>(key)));
        order.emplace_back(index);
    }
    rstd::slice_::sort_unstable_by(order.as_mut_slice().as_mut_ref(), [&](usize left, usize right) {
        if (keys[left] != keys[right]) return keys[left] < keys[right];
        return left < right;
    });
    return order;
}

PuppetLayer::PuppetLayer(Arc<Puppet> pup): m_puppet(rstd::move(pup)) {
    m_final_affines.reserve(m_puppet->bones.len());
    m_script_bone_overrides.reserve(m_puppet->bones.len());
    for (usize i {}; i < m_puppet->bones.len(); ++i) {
        m_final_affines.emplace_back(Affine3f::Identity());
        m_script_bone_overrides.emplace_back(None());
    }
    m_physics.Resize(m_puppet->bones.len());
}
PuppetLayer::~PuppetLayer() = default;

rstd::uint32_t PuppetLayer::boneCount() const noexcept {
    return m_puppet ? static_cast<rstd::uint32_t>(m_puppet->bones.len().to_primitive()) : 0;
}

void PuppetLayer::setBoneTransform(rstd::uint32_t         index,
                                   const Eigen::Affine3f& transform) noexcept {
    if (index == 0) return;
    const usize zero_based(index - 1);
    if (zero_based >= m_script_bone_overrides.len()) return;
    m_script_bone_overrides[zero_based] = Some(Eigen::Affine3f(transform));
}

bool PuppetLayer::RequestTarget(usize index, ref<str> target, RequestPolicy policy, float blend) {
    if (index >= m_layers.len() || m_layers[index].machine.is_none()) return false;
    auto&       layer   = m_layers[index];
    const auto& machine = m_puppet->graph.state_machines[*layer.machine_index];
    auto        number  = machine.TargetNamed(target);
    if (number.is_none()) return false;
    m_pose_valid = false;
    return layer.machine->RequestTarget(*number, policy, blend);
}

auto PuppetLayer::GetTarget(usize index) const -> String {
    if (index >= m_layers.len() || m_layers[index].machine.is_none()) return String::make(""_str);
    const auto& layer  = m_layers[index];
    const auto  target = layer.machine->Target();
    const auto& machine = m_puppet->graph.state_machines[*layer.machine_index];
    if (usize(static_cast<size_t>(target)) >= machine.targets.len()) return String::make(""_str);
    return machine.targets[usize(static_cast<size_t>(target))].name.clone();
}

auto PuppetLayer::GetState(usize index) const -> String {
    if (index >= m_layers.len() || m_layers[index].machine.is_none()) return String::make(""_str);
    const auto& layer   = m_layers[index];
    const auto& machine = m_puppet->graph.state_machines[*layer.machine_index];
    return machine.states[usize(static_cast<size_t>(layer.machine->State()))].name.clone();
}

auto PuppetLayer::AvailableTargetRequests(usize index, Option<ref<str>> from) const -> Vec<String> {
    Vec<String> out;
    if (index >= m_layers.len() || m_layers[index].machine.is_none()) return out;
    const auto& layer   = m_layers[index];
    const auto& machine = m_puppet->graph.state_machines[*layer.machine_index];
    rstd::uint32_t start = kNoIndex;
    if (from.is_some()) {
        auto number = machine.TargetNamed(*from);
        if (number.is_none()) return out;
        start = *number;
    }
    for (const auto& number : layer.machine->AvailableTargets(start))
        out.push(machine.targets[usize(static_cast<size_t>(number))].name.clone());
    return out;
}

auto PuppetLayer::TakeAnimationEvents(usize index) -> Vec<StateEvent> {
    if (index >= m_layers.len() || m_layers[index].machine.is_none()) return {};
    return m_layers[index].machine->TakeEvents();
}
