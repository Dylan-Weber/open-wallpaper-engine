// Wallpaper Engine 2.9's sprite layers in 3D scenes: a scene object with a "sprite" key (the path of a
// billboard4 material with the SPRITE combo) becomes a quad of that material, tinted by its colour and
// alpha. Where the quad is drawn (its world frame) is SpriteLayerFrame's job, tested in
// sprite_frame_tests.cpp.

#include <rstd/test/gtest.hpp>

#include <cstdint>
#include <filesystem>
#include <fstream>
#include <string>

import rstd.cppstd;
import rstd;
import eigen;
import wavsen.audio;
import wescene.fs;
import wescene.json;
import wescene.pkg.parse;
import wescene.pkg_fs;
import wescene.pkg.scene_obj;
import wescene.scene;
import wescene.spec_names;
import wescene.types;

using namespace rstd::literals;

namespace
{

constexpr const char* kSprite = R"JSON({
    "camera": {"center": "0 0 0", "eye": "0 0 12", "up": "0 1 0"},
    "general": {"orthogonalprojection": null, "fov": 50, "nearz": 0.1, "farz": 100},
    "objects": [{"id": 1, "name": "Sun", "sprite": "materials/sun.json", "origin": "1 2 -20",
                 "size": 4, "color": "1 0.5 0.25", "alpha": 0.75, "orientation": 1,
                 "axis": "0 1 0", "worldspace": false, "rotation": 30,
                 "camerarelative": true, "orienttowardsscreencenter": true,
                 "occlusion": false, "occlusiontestscale": 3, "pivot": "0.25 0.75",
                 "visible": true}]
})JSON";

} // namespace

TEST(SpriteLayer, ASpriteObjectBecomesAQuadOfItsMaterial) {
    auto root = std::filesystem::temp_directory_path() /
                ("owe-sprite-layer-" + std::to_string(rstd::process::id().to_primitive()));
    std::filesystem::remove_all(root);
    std::filesystem::create_directories(root / "materials");
    std::ofstream(root / "materials" / "sun.json") << R"({"passes": [{"shader": "billboard4",
        "blending": "additive", "cullmode": "nocull", "depthtest": "disabled", "depthwrite": "disabled",
        "combos": {"SPRITE": 1, "LIGHTING": 0, "FOG": 0}, "textures": ["particle/halo"]}]})";

    auto document = owe::wpscene::ParseSceneDocumentJson(rstd::cppstd::as_str(std::string(kSprite)).unwrap(),
                                                         owe::wpscene::kSceneVersionUnknown);
    ASSERT_TRUE(document.is_some());
    auto assets = owe::fs::make_physical_fs(
        owe::fs::Path(rstd::cppstd::as_str(WAYWALLEN_ASSETS_DIR).unwrap()));
    ASSERT_TRUE(assets.is_ok());
    auto own =
        owe::fs::make_physical_fs(owe::fs::Path(rstd::cppstd::as_str(root.string()).unwrap()));
    ASSERT_TRUE(own.is_ok());
    owe::fs::VFS vfs;
    ASSERT_TRUE(vfs.mount("/assets"_str, std::move(assets).unwrap_unchecked()).is_ok());
    ASSERT_TRUE(vfs.mount("/assets"_str, std::move(own).unwrap_unchecked()).is_ok());
    wavsen::audio::SoundManager sound_manager;
    owe::SceneParser            parser;
    auto                        parsed = parser.Parse(
        "sprite-layer"_str,
        rstd::ref<owe::wpscene::SceneDocument>::from_raw_parts(rstd::addressof(*document)),
        rstd::mut_ref<owe::fs::VFS>::from_raw_parts(rstd::addressof(vfs)),
        rstd::mut_ref<wavsen::audio::SoundManager>::from_raw_parts(rstd::addressof(sound_manager)));
    ASSERT_TRUE(parsed.is_ok());
    auto  scene = rstd::move(parsed).unwrap();
    auto* sun   = scene.scene->RootMut()->FindByName("Sun"_str);
    ASSERT_NE(sun, nullptr);
    ASSERT_NE(sun->Mesh(), nullptr);
    ASSERT_EQ(sun->Mesh()->Submeshes().len(), rstd::usize(1));
    // one quad: four vertices with a position and a texture coordinate (billboard4.vert SPRITE reads no more)
    const auto& vertices = sun->Mesh()->Submeshes()[rstd::usize(0)].vertex_arrays[rstd::usize(0)];
    EXPECT_TRUE(vertices.AttributeOffset(owe::VAttr::Position.name).is_some());
    EXPECT_TRUE(vertices.AttributeOffset(owe::VAttr::TexCoord.name).is_some());
    ASSERT_NE(sun->Mesh()->Material(), nullptr);
    auto& material = *sun->Mesh()->Material();
    ASSERT_TRUE(material.customShader.variant.is_some());
    const auto& combos = material.customShader.variant->Description().resolved_combos;
    ASSERT_TRUE(combos.get("SPRITE"_str).is_some());
    EXPECT_EQ(*combos.get("SPRITE"_str).unwrap(), "1"_str);
    // the layer's colour and alpha tint the quad (g_Color4)
    auto color = material.customShader.constValues.get("g_Color4"_str);
    ASSERT_TRUE(color.is_some());
    ASSERT_EQ((*color)->size(), rstd::usize(4));
    EXPECT_FLOAT_EQ((*color)->data()[0], 1.0f);
    EXPECT_FLOAT_EQ((*color)->data()[1], 0.5f);
    EXPECT_FLOAT_EQ((*color)->data()[2], 0.25f);
    EXPECT_FLOAT_EQ((*color)->data()[3], 0.75f);
    std::filesystem::remove_all(root);
}

// The layer's properties are the ISpriteLayer script API's names (wallpaper64.exe registers size, color,
// alpha, brightness, orientation, axis, worldspace, rotation, camerarelative, orienttowardsscreencenter,
// occlusion, occlusiontestscale), and a left-out one keeps wallpaper64.exe's default (the layer's
// constructor FUN_1402843f0: size 1, white, alpha 1, screen aligned, axis up, world space, camera
// relative off, occlusion on with scale 2, pivot in the middle).
TEST(SpriteLayer, ObjectFieldsAndDefaults) {
    auto document = owe::wpscene::ParseSceneDocumentJson(rstd::cppstd::as_str(std::string(kSprite)).unwrap(),
                                                         owe::wpscene::kSceneVersionUnknown);
    ASSERT_TRUE(document.is_some());
    owe::fs::VFS vfs;
    auto         objects = owe::wpscene::DecodeSceneObjects(
        rstd::ref<owe::wpscene::SceneDocument>::from_raw_parts(rstd::addressof(*document)),
        rstd::mut_ref<owe::fs::VFS>::from_raw_parts(rstd::addressof(vfs)));
    ASSERT_EQ(objects.len(), rstd::usize(1));
    ASSERT_TRUE(objects[rstd::usize(0)].is_Sprite());
    const auto& sprite = objects[rstd::usize(0)].as_Sprite().value;
    EXPECT_EQ(sprite.sprite, "materials/sun.json"_str);
    EXPECT_FLOAT_EQ(sprite.size, 4.0f);
    EXPECT_FLOAT_EQ(sprite.color[rstd::usize(1)], 0.5f);
    EXPECT_FLOAT_EQ(sprite.alpha, 0.75f);
    EXPECT_EQ(sprite.orientation, rstd::i32(1));
    EXPECT_FALSE(sprite.worldspace);
    EXPECT_FLOAT_EQ(sprite.rotation, 30.0f);
    EXPECT_TRUE(sprite.camerarelative);
    EXPECT_TRUE(sprite.orienttowardsscreencenter);
    EXPECT_FALSE(sprite.occlusion);
    EXPECT_FLOAT_EQ(sprite.occlusiontestscale, 3.0f);
    EXPECT_FLOAT_EQ(sprite.pivot[rstd::usize(0)], 0.25f);
    EXPECT_FLOAT_EQ(sprite.pivot[rstd::usize(1)], 0.75f);

    auto plain = owe::wpscene::ParseSceneDocumentJson(
        R"JSON({"camera": {}, "general": {}, "objects": [{"id": 2, "name": "Plain", "sprite": "materials/x.json"}]})JSON"_str,
        owe::wpscene::kSceneVersionUnknown);
    ASSERT_TRUE(plain.is_some());
    auto plain_objects = owe::wpscene::DecodeSceneObjects(
        rstd::ref<owe::wpscene::SceneDocument>::from_raw_parts(rstd::addressof(*plain)),
        rstd::mut_ref<owe::fs::VFS>::from_raw_parts(rstd::addressof(vfs)));
    ASSERT_EQ(plain_objects.len(), rstd::usize(1));
    ASSERT_TRUE(plain_objects[rstd::usize(0)].is_Sprite());
    const auto& defaults = plain_objects[rstd::usize(0)].as_Sprite().value;
    EXPECT_FLOAT_EQ(defaults.size, 1.0f);
    EXPECT_FLOAT_EQ(defaults.alpha, 1.0f);
    EXPECT_EQ(defaults.orientation, rstd::i32(0));
    EXPECT_FLOAT_EQ(defaults.axis[rstd::usize(1)], 1.0f);
    EXPECT_TRUE(defaults.worldspace);
    EXPECT_FALSE(defaults.camerarelative);
    EXPECT_TRUE(defaults.occlusion);
    EXPECT_FLOAT_EQ(defaults.occlusiontestscale, 2.0f);
    EXPECT_FLOAT_EQ(defaults.pivot[rstd::usize(0)], 0.5f);
}
