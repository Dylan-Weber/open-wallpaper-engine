// Wallpaper Engine 2.9's AMBIENTLIGHTING combo of genericparticle.frag (it needs LIGHTING): a lit
// particle starts from g_LightAmbientColor * colour, and from black without the combo. The host's
// part is the scene's ambient colour reaching the particle draw: the compiled fragment shader has to
// ask for g_LightAmbientColor exactly when both combos are on (the ambient colour is a frame-wide
// uniform every draw that asks for it is given), and the scene has to hold the ambient colour.

#include <rstd/test/gtest.hpp>

#include <cstdint>
#include <filesystem>
#include <fstream>
#include <string>

import rstd.cppstd;
import rstd;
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

bool FragmentReads(const owe::SceneMaterial& material, const char* uniform) {
    for (const auto& stage : material.customShader.variant->Description().stages) {
        if (stage.stage != owe::ShaderType::FRAGMENT) continue;
        if (stage.uniforms.contains_key(rstd::cppstd::as_str(std::string(uniform)).unwrap()))
            return true;
    }
    return false;
}

} // namespace

TEST(ParticleAmbientLighting, LitParticlesAskForTheSceneAmbientColorOnlyWithTheCombo) {
    using namespace rstd::prelude;
    auto document = owe::wpscene::ParseSceneDocumentJson(R"JSON({
        "camera": {},
        "general": {"orthogonalprojection": {"width": 1920, "height": 1080},
                    "ambientcolor": "0.2 0.5 0.9", "skylightcolor": "0.2 0.5 0.9",
                    "lightconfig": {"point": 0, "spot": 0, "tube": 0, "directional": 0}},
        "objects": [{"id": 1, "name": "ambient", "particle": "particles/ambient.json"},
                    {"id": 2, "name": "dark", "particle": "particles/dark.json"},
                    {"id": 3, "name": "unlit", "particle": "particles/unlit.json"}]
    })JSON"_str,
                                                         owe::wpscene::kSceneVersionUnknown);
    ASSERT_TRUE(document.is_some());
    auto assets = owe::fs::make_physical_fs(
        owe::fs::Path(rstd::cppstd::as_str(WAYWALLEN_ASSETS_DIR).unwrap()));
    ASSERT_TRUE(assets.is_ok());
    auto root = std::filesystem::temp_directory_path() /
                ("owe-particle-ambient-" + std::to_string(rstd::process::id().to_primitive()));
    std::filesystem::remove_all(root);
    std::filesystem::create_directories(root / "particles");
    std::filesystem::create_directories(root / "materials");
    for (const char* name : { "ambient", "dark", "unlit" }) {
        std::ofstream(root / "particles" / (std::string(name) + ".json"))
            << R"({"material":"materials/)" << name
            << R"(.json","maxcount":16,"emitter":[{"name":"sphererandom","rate":1}],"initializer":[{"name":"lifetimerandom","min":1,"max":2}]})";
    }
    auto write_material = [&](const char* name, const char* combos) {
        std::ofstream(root / "materials" / (std::string(name) + ".json"))
            << R"({"passes":[{"shader":"genericparticle","depthtest":"disabled","depthwrite":"disabled","blending":"translucent","cullmode":"nocull","combos":)"
            << combos << R"(,"textures":["particle/halo"]}]})";
    };
    write_material("ambient", R"({"LIGHTING":1,"AMBIENTLIGHTING":1})");
    write_material("dark", R"({"LIGHTING":1,"AMBIENTLIGHTING":0})");
    write_material("unlit", R"({"LIGHTING":0,"AMBIENTLIGHTING":1})");
    auto local =
        owe::fs::make_physical_fs(owe::fs::Path(rstd::cppstd::as_str(root.string()).unwrap()));
    ASSERT_TRUE(local.is_ok());
    auto vfs = Box<owe::fs::VFS>::make();
    ASSERT_TRUE(vfs->mount("/assets"_str, rstd::move(assets).unwrap()).is_ok());
    ASSERT_TRUE(vfs->mount("/assets"_str, rstd::move(local).unwrap()).is_ok());
    wavsen::audio::SoundManager sound;
    owe::SceneParser            parser;
    auto                        parsed =
        parser.Parse("particle-ambient"_str,
                     ref<owe::wpscene::SceneDocument>::from_raw_parts(rstd::addressof(*document)),
                     mut_ref<owe::fs::VFS>::from_raw_parts(vfs.get()),
                     mut_ref<wavsen::audio::SoundManager>::from_raw_parts(rstd::addressof(sound)));
    ASSERT_TRUE(parsed.is_ok());
    auto scene = rstd::move(parsed).unwrap();
    scene.scene->InstallExtension(rstd::move(vfs));

    auto material_of = [&](ref<str> name) -> owe::SceneMaterial* {
        auto* node = scene.scene->RootMut()->FindByName(name);
        if (node == nullptr || node->Mesh() == nullptr) return nullptr;
        return node->Mesh()->Material();
    };
    auto* ambient = material_of("ambient"_str);
    auto* dark    = material_of("dark"_str);
    auto* unlit   = material_of("unlit"_str);
    ASSERT_NE(ambient, nullptr);
    ASSERT_NE(dark, nullptr);
    ASSERT_NE(unlit, nullptr);
    ASSERT_TRUE(ambient->customShader.variant.is_some());
    ASSERT_TRUE(dark->customShader.variant.is_some());
    ASSERT_TRUE(unlit->customShader.variant.is_some());
    EXPECT_TRUE(FragmentReads(*ambient, "g_LightAmbientColor"));
    EXPECT_TRUE(FragmentReads(*ambient, "g_LightSkylightColor"));
    EXPECT_FALSE(FragmentReads(*dark, "g_LightAmbientColor"));
    EXPECT_TRUE(FragmentReads(*dark, "g_LightSkylightColor"));
    // AMBIENTLIGHTING requires LIGHTING: an unlit particle reads neither
    EXPECT_FALSE(FragmentReads(*unlit, "g_LightAmbientColor"));
    EXPECT_FALSE(FragmentReads(*unlit, "g_LightSkylightColor"));
    std::filesystem::remove_all(root);
}
