// Wallpaper Engine 2.9's sprite layers in 3D scenes: the world frame a sprite's quad is drawn in
// (billboard4.vert with SPRITE reads it as g_AltModelMatrix and places the corner (u - 0.5, 0.5 - v)
// in it). The rules are read from wallpaper64.exe (FUN_140284720, FUN_140285860); see
// wpe-parity-comparer/compare/MATERIALS_2_9.md.

#include <rstd/test/gtest.hpp>

#include <cmath>

import eigen;
import rstd;
import wescene.pkg.parse;

using namespace Eigen;

namespace
{

// A camera at `eye` looking down -z: right +x, up +y, forward -z; its view matrix.
owe::SpriteLayerView LookingDownZ(const Vector3d& eye) {
    owe::SpriteLayerView view;
    view.eye     = eye;
    view.right   = Vector3d(1, 0, 0);
    view.up      = Vector3d(0, 1, 0);
    view.forward = Vector3d(0, 0, -1);
    view.view    = Matrix4d::Identity();
    view.view.block<3, 1>(0, 3) = -eye;
    return view;
}

Matrix4d Layer(const Vector3d& origin, const Vector3d& scale = Vector3d::Ones()) {
    Matrix4d layer = Matrix4d::Identity();
    layer.diagonal().head<3>() = scale;
    layer.block<3, 1>(0, 3)    = origin;
    return layer;
}

void ExpectVec(const Vector3d& actual, const Vector3d& expected, double tolerance = 1e-6) {
    EXPECT_NEAR(actual.x(), expected.x(), tolerance);
    EXPECT_NEAR(actual.y(), expected.y(), tolerance);
    EXPECT_NEAR(actual.z(), expected.z(), tolerance);
}

} // namespace

// A screen aligned sprite faces the camera: x the camera's right times the width, y its up times the
// height (the image's aspect), z the camera's forward, at the layer's origin.
TEST(SpriteLayerFrame, ScreenAlignedFacesTheCamera) {
    owe::SpriteLayerParams params;
    params.aspect = 0.5f;
    auto frame    = owe::SpriteLayerFrame(params, Layer(Vector3d(2, 3, 4)), LookingDownZ(Vector3d(0, 0, 12)));
    ExpectVec(frame.col(0).head<3>(), Vector3d(1, 0, 0));
    ExpectVec(frame.col(1).head<3>(), Vector3d(0, 0.5, 0));
    ExpectVec(frame.col(2).head<3>(), Vector3d(0, 0, -1));
    ExpectVec(frame.col(3).head<3>(), Vector3d(2, 3, 4));
    EXPECT_DOUBLE_EQ(frame(3, 3), 1.0);
}

// The width is the sprite's size times the layer's x scale, the height the image's aspect times the
// size times the layer's y scale.
TEST(SpriteLayerFrame, SizeAndLayerScaleSetTheExtent) {
    owe::SpriteLayerParams params;
    params.size   = 1.5f;
    params.aspect = 2.0f;
    auto frame    = owe::SpriteLayerFrame(params, Layer(Vector3d::Zero(), Vector3d(2, 3, 5)),
                                  LookingDownZ(Vector3d(0, 0, 12)));
    EXPECT_NEAR(frame.col(0).head<3>().norm(), 3.0, 1e-6);
    EXPECT_NEAR(frame.col(1).head<3>().norm(), 3.0 * 1.5 * 2.0, 1e-6);
    EXPECT_NEAR(frame.col(2).head<3>().norm(), 1.0, 1e-6);
}

// A mirrored layer (negative x scale) mirrors the sprite: right flips.
TEST(SpriteLayerFrame, MirroredLayerFlipsTheSprite) {
    owe::SpriteLayerParams params;
    auto frame = owe::SpriteLayerFrame(params, Layer(Vector3d::Zero(), Vector3d(-1, 1, 1)),
                                  LookingDownZ(Vector3d(0, 0, 12)));
    ExpectVec(frame.col(0).head<3>(), Vector3d(-1, 0, 0));
    ExpectVec(frame.col(1).head<3>(), Vector3d(0, 1, 0));
}

// "Camera relative" moves the sprite with the camera (the sun, the stars): the origin is the eye's
// plus the layer's.
TEST(SpriteLayerFrame, CameraRelativeAddsTheEye) {
    owe::SpriteLayerParams params;
    params.camera_relative = true;
    auto frame = owe::SpriteLayerFrame(params, Layer(Vector3d(0, 0, -100)), LookingDownZ(Vector3d(5, 6, 12)));
    ExpectVec(frame.col(3).head<3>(), Vector3d(5, 6, -88));
}

// A rotation turns right and up about the facing (degrees): 90 makes right the old up.
TEST(SpriteLayerFrame, RotationTurnsRightAndUp) {
    owe::SpriteLayerParams params;
    params.rotation = 90.0f;
    auto frame      = owe::SpriteLayerFrame(params, Layer(Vector3d::Zero()), LookingDownZ(Vector3d(0, 0, 12)));
    ExpectVec(frame.col(0).head<3>(), Vector3d(0, 1, 0), 1e-5);
    ExpectVec(frame.col(1).head<3>(), Vector3d(-1, 0, 0), 1e-5);
    ExpectVec(frame.col(2).head<3>(), Vector3d(0, 0, -1), 1e-5);
}

// A screen aligned sprite right of the screen's centre, oriented towards it, has its top turned to the
// left (towards the centre) and its right turned up.
TEST(SpriteLayerFrame, OrientTowardsScreenCenterTurnsTheTopToTheCenter) {
    owe::SpriteLayerParams params;
    params.orient_to_center = true;
    auto frame = owe::SpriteLayerFrame(params, Layer(Vector3d(2, 0, 0)), LookingDownZ(Vector3d(0, 0, 12)));
    ExpectVec(frame.col(1).head<3>().normalized(), Vector3d(-1, 0, 0), 1e-5);
    ExpectVec(frame.col(0).head<3>().normalized(), Vector3d(0, 1, 0), 1e-5);
    // a sprite on the centre has nothing to turn to
    auto centred = owe::SpriteLayerFrame(params, Layer(Vector3d(0, 0, 0)), LookingDownZ(Vector3d(0, 0, 12)));
    ExpectVec(centred.col(0).head<3>(), Vector3d(1, 0, 0));
    ExpectVec(centred.col(1).head<3>(), Vector3d(0, 1, 0));
}

// The pivot is the point of the image that sits at the layer's origin (the image's top left is (0, 0)):
// pivot (0, 0) puts the origin at the top left, so the sprite extends right and down.
TEST(SpriteLayerFrame, PivotShiftsTheQuad) {
    owe::SpriteLayerParams params;
    params.size   = 2.0f;
    params.pivot  = rstd::array<float, 2> { 0.0f, 0.0f };
    auto frame    = owe::SpriteLayerFrame(params, Layer(Vector3d(1, 1, 0)), LookingDownZ(Vector3d(0, 0, 12)));
    // half the width (1) to the right, half the height (1) down
    ExpectVec(frame.col(3).head<3>(), Vector3d(2, 0, 0));
}

// A cylindrical sprite turns only about its axis (up by default) to face the eye: seen from +x it
// faces +x, so its right is -z, and its top stays up.
TEST(SpriteLayerFrame, CylindricalTurnsAboutItsAxisOnly) {
    owe::SpriteLayerParams params;
    params.orientation = rstd::i32(1);
    owe::SpriteLayerView view;
    view.eye = Vector3d(10, 5, 0); // above the sprite too: the tilt does not matter
    auto frame = owe::SpriteLayerFrame(params, Layer(Vector3d::Zero()), view);
    ExpectVec(frame.col(1).head<3>(), Vector3d(0, 1, 0));
    ExpectVec(frame.col(0).head<3>(), Vector3d(0, 0, -1));
    ExpectVec(frame.col(2).head<3>(), Vector3d(-1, 0, 0));
    // an axis along the line of sight has no yaw to choose: it still gives an orthonormal frame
    view.eye = Vector3d(0, 10, 0);
    auto looking_down = owe::SpriteLayerFrame(params, Layer(Vector3d::Zero()), view);
    EXPECT_NEAR(looking_down.col(0).head<3>().dot(looking_down.col(1).head<3>()), 0.0, 1e-9);
    EXPECT_NEAR(looking_down.col(2).head<3>().dot(looking_down.col(1).head<3>()), 0.0, 1e-9);
}

// A fixed sprite does not turn: it faces its axis (up by default, so it lies flat, its top towards -z).
TEST(SpriteLayerFrame, FixedSpriteLiesAlongItsAxis) {
    owe::SpriteLayerParams params;
    params.orientation = rstd::i32(2);
    auto frame = owe::SpriteLayerFrame(params, Layer(Vector3d::Zero()), LookingDownZ(Vector3d(0, 3, 12)));
    // billboard4 lights it with the normal -z axis: up
    ExpectVec(-frame.col(2).head<3>(), Vector3d(0, 1, 0));
    ExpectVec(frame.col(0).head<3>(), Vector3d(1, 0, 0));
    ExpectVec(frame.col(1).head<3>(), Vector3d(0, 0, -1));
    // and the camera moving does not change it
    auto elsewhere = owe::SpriteLayerFrame(params, Layer(Vector3d::Zero()), LookingDownZ(Vector3d(-8, 1, 2)));
    EXPECT_TRUE(elsewhere.isApprox(frame, 1e-9));
}

// A fixed sprite whose axis is the layer's (not world space) follows the layer's rotation.
TEST(SpriteLayerFrame, FixedSpriteAxisCanFollowTheLayer) {
    owe::SpriteLayerParams params;
    params.orientation = rstd::i32(2);
    params.axis        = rstd::array<float, 3> { 0.0f, 0.0f, 1.0f };
    params.world_space = false;
    // the layer turned 90 degrees about y: its z axis points along +x
    Matrix4d layer = Matrix4d::Identity();
    layer.block<3, 3>(0, 0) = AngleAxisd(M_PI / 2, Vector3d::UnitY()).toRotationMatrix();
    auto frame = owe::SpriteLayerFrame(params, layer, LookingDownZ(Vector3d(0, 0, 12)));
    ExpectVec(-frame.col(2).head<3>(), Vector3d(1, 0, 0), 1e-9);
    params.world_space = true;
    auto world = owe::SpriteLayerFrame(params, layer, LookingDownZ(Vector3d(0, 0, 12)));
    ExpectVec(-world.col(2).head<3>(), Vector3d(0, 0, 1), 1e-9);
}
