module;

#include <algorithm>
#include <cmath>

module wescene.pkg.parse;
import eigen;
import rstd;

using namespace Eigen;
using namespace rstd::prelude;

namespace owe
{

namespace
{

constexpr double kTiny = 1e-12; // wallpaper64.exe compares squared lengths with 9.99e-13

Vector3d Normalized(const Vector3d& value) { return value / std::sqrt(value.squaredNorm()); }

Vector3d AxisOf(const array<float, 3>& axis) {
    return Vector3d(axis[usize(0)], axis[usize(1)], axis[usize(2)]);
}

} // namespace

// The sprite layer's quad frame, as wallpaper64.exe 2.9.74 builds it (FUN_140284720 for the axes, FUN_140285860
// for the pivot and the size). The quad's corners are (u - 0.5, 0.5 - v, 0) in this frame (billboard4.vert,
// SPRITE).
auto SpriteLayerFrame(const SpriteLayerParams& params, const Matrix4d& layer, const SpriteLayerView& view)
    -> Matrix4d {
    const Vector3d layer_x = layer.block<3, 1>(0, 0);
    const Vector3d layer_y = layer.block<3, 1>(0, 1);
    const Vector3d layer_z = layer.block<3, 1>(0, 2);
    // a mirrored layer (a negative determinant) flips the horizontal axis
    const double handed = layer_z.dot(layer_x.cross(layer_y)) >= 0.0 ? 1.0 : -1.0;
    double       width  = layer_x.norm();
    double       height = layer_y.norm();

    Vector3d origin = layer.block<3, 1>(0, 3);
    if (params.camera_relative) origin += view.eye;

    Vector3d right, up, forward;
    if (params.orientation == rstd::i32(1)) {
        // cylindrical: the sprite's up is the axis, it faces the eye round it
        Vector3d axis = AxisOf(params.axis);
        if (! params.world_space)
            axis = axis.x() * layer_x + axis.y() * layer_y + axis.z() * layer_z;
        if (axis.squaredNorm() < kTiny) axis = Vector3d(0, 1, 0);
        axis.normalize();
        Vector3d to_sprite = view.orthographic ? view.forward : Vector3d(origin - view.eye);
        const double distance_squared = to_sprite.squaredNorm();
        to_sprite -= axis * axis.dot(to_sprite);
        if (to_sprite.squaredNorm() < std::max(kTiny, distance_squared * kTiny)) {
            // looking along the axis: no yaw to choose, take a perpendicular
            to_sprite = std::abs(axis.y()) >= 0.999 ? Vector3d(0, 0, 1) : Vector3d(0, 1, 0);
            to_sprite -= axis * axis.dot(to_sprite);
        }
        forward = Normalized(to_sprite);
        up      = axis;
        right   = Normalized(forward.cross(axis)) * handed;
    } else if (params.orientation == rstd::i32(2)) {
        // fixed: faces along the axis (its own z is the axis reversed), lying flat for the default
        Vector3d axis = AxisOf(params.axis);
        Vector3d z    = axis.squaredNorm() >= kTiny ? Vector3d(-Normalized(axis)) : Vector3d(0, -1, 0);
        const Vector3d helper = std::abs(z.y()) >= 0.999 ? Vector3d(0, 0, -1) : Vector3d(0, 1, 0);
        Vector3d r0 = Normalized(z.cross(helper));
        Vector3d u0 = r0.cross(z);
        if (params.world_space) {
            right   = r0 * handed;
            up      = u0;
            forward = z;
        } else {
            // the axes are the layer's: the sizes become the lengths along them
            const Vector3d right_w = r0.x() * layer_x + r0.y() * layer_y + r0.z() * layer_z;
            const Vector3d up_w    = u0.x() * layer_x + u0.y() * layer_y + u0.z() * layer_z;
            width  = right_w.norm();
            height = up_w.norm();
            if (width > 0.0 && height > 0.0) {
                const Vector3d r = right_w / width, u = up_w / height;
                const Vector3d c = r.cross(u);
                if (c.squaredNorm() >= 1e-12) {
                    forward = -Normalized(c) * handed;
                    right   = r;
                    up      = r.cross(forward) * handed;
                } else {
                    right   = r0 * handed;
                    up      = u0;
                    forward = z;
                }
            } else {
                right   = r0 * handed;
                up      = u0;
                forward = z;
            }
        }
    } else {
        // screen aligned: the camera's axes
        Vector3d camera_right = view.right, camera_up = view.up;
        if (params.orient_to_center) {
            // the top turns to the middle of the screen: the sprite's view-space position, reversed
            const Vector4d seen = view.view * Vector4d(origin.x(), origin.y(), origin.z(), 1.0);
            double         dx = -seen.x(), dy = -seen.y();
            const double   length = std::sqrt(dx * dx + dy * dy);
            if (length > 1e-6) {
                dx /= length;
                dy /= length;
                const Vector3d turned_right = dy * view.right - dx * view.up;
                const Vector3d turned_up    = dx * view.right + dy * view.up;
                camera_right                = turned_right;
                camera_up                   = turned_up;
            }
        }
        right   = Normalized(camera_right) * handed;
        up      = Normalized(camera_up);
        forward = Normalized(view.forward);
    }

    if (params.orientation != rstd::i32(1) && params.rotation != 0.0f) {
        const double angle = params.rotation * 0.017453292519943295;
        const double c = std::cos(angle), s = std::sin(angle);
        const Vector3d old_right = right;
        right = c * right + s * up;
        up    = c * up - s * old_right;
    }

    Matrix4d frame = Matrix4d::Identity();
    frame.block<3, 1>(0, 0) = right * (width * params.size);
    frame.block<3, 1>(0, 1) = up * (height * params.size * params.aspect);
    frame.block<3, 1>(0, 2) = forward;
    // the pivot is the point of the image at the origin (the image's top left is (0, 0))
    const double shift_x = 0.5 - params.pivot[usize(0)];
    const double shift_y = params.pivot[usize(1)] - 0.5;
    frame.block<3, 1>(0, 3) = origin + frame.block<3, 1>(0, 0) * shift_x + frame.block<3, 1>(0, 1) * shift_y;
    return frame;
}

} // namespace owe
