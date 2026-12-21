// Wallpaper Engine 2.9's new generic4 combos: UVSCROLLING, MATERIALFOG, DOUBLESIDEDLIGHTING.
//
// They are plain shader combos: the wallpaper's material turns them on, and the shader reads the
// scene's g_Time and g_EyePosition and its own "material" constants (uvscrollspeed,
// materialfogcolor, materialfogparams). These tests check that a generic4 model with each combo
// compiles with it, that the compiled shaders ask for what the combo reads, and that the material's
// values reach the draw.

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

void WriteTriangle(const std::filesystem::path& path, const char* material) {
    // MDLV0017: position, normal, tangent and sign, uv per vertex
    std::string mdl("MDLV0017", 9);
    auto        put = [&](auto value) { mdl.append(reinterpret_cast<const char*>(&value), sizeof value); };
    put(std::int32_t(15));
    put(std::int32_t(1));
    put(std::uint32_t(1));
    mdl += material;
    mdl.push_back('\0');
    put(std::int32_t(0));
    for (float bound : { -1.0f, -1.0f, 0.0f, 1.0f, 1.0f, 0.0f }) put(bound);
    put(std::int32_t(15));
    const float vertices[3][12] = {
        { -1, -1, 0, 0, 0, 1, 1, 0, 0, 1, 0, 0 },
        { 1, -1, 0, 0, 0, 1, 1, 0, 0, 1, 1, 0 },
        { 0, 1, 0, 0, 0, 1, 1, 0, 0, 1, 0.5f, 1 },
    };
    put(std::uint32_t(sizeof vertices));
    for (const auto& vertex : vertices)
        for (float value : vertex) put(value);
    put(std::uint32_t(6));
    for (std::uint16_t index : { 0, 1, 2 }) put(index);
    std::ofstream(path, std::ios::binary) << mdl;
}

// Parses a scene of one model, "Model", whose material is `material_json`, and hands its material
// to `check`.
template<class Check>
void WithModelMaterial(const char* name, const std::string& material_json, Check&& check) {
    auto root = std::filesystem::temp_directory_path() /
                (std::string("owe-model-combo-") + name + "-" +
                 std::to_string(rstd::process::id().to_primitive()));
    std::filesystem::remove_all(root);
    std::filesystem::create_directories(root / "models");
    std::filesystem::create_directories(root / "materials");
    std::ofstream(root / "materials" / "m.json") << material_json;
    WriteTriangle(root / "models" / "m.mdl", "materials/m.json");

    auto document = owe::wpscene::ParseSceneDocumentJson(
        R"JSON({
            "camera": {"center": "0 0 0", "eye": "0 0 12", "up": "0 1 0"},
            "general": {"orthogonalprojection": null, "fov": 50, "nearz": 0.1, "farz": 100},
            "objects": [{"id": 1, "name": "Model", "model": "models/m.mdl", "visible": true}]
        })JSON"_str,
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
        "model-combo"_str,
        rstd::ref<owe::wpscene::SceneDocument>::from_raw_parts(rstd::addressof(*document)),
        rstd::mut_ref<owe::fs::VFS>::from_raw_parts(rstd::addressof(vfs)),
        rstd::mut_ref<wavsen::audio::SoundManager>::from_raw_parts(rstd::addressof(sound_manager)));
    ASSERT_TRUE(parsed.is_ok());
    auto  scene = rstd::move(parsed).unwrap();
    auto* model = scene.scene->RootMut()->FindByName("Model"_str);
    ASSERT_NE(model, nullptr);
    ASSERT_NE(model->Mesh(), nullptr);
    ASSERT_NE(model->Mesh()->Material(), nullptr);
    check(*model->Mesh()->Material());
    std::filesystem::remove_all(root);
}

std::string Generic4(const char* combos, const char* constants) {
    return std::string(R"({"passes": [{"shader": "generic4", "blending": "normal", "cullmode": "nocull",
        "depthtest": "enabled", "depthwrite": "enabled", "combos": )") +
           combos + R"(, "constantshadervalues": )" + constants + R"(, "textures": [null]}]})";
}

bool StageReads(const owe::SceneMaterial& material, owe::ShaderType stage, const char* uniform) {
    for (const auto& s : material.customShader.variant->Description().stages) {
        if (s.stage != stage) continue;
        if (s.uniforms.contains_key(rstd::cppstd::as_str(std::string(uniform)).unwrap())) return true;
    }
    return false;
}

float Constant(const owe::SceneMaterial& material, const char* name, rstd::usize component) {
    auto value = material.customShader.constValues.get(rstd::cppstd::as_str(std::string(name)).unwrap());
    EXPECT_TRUE(value.is_some()) << name;
    if (value.is_none()) return -1e9f;
    EXPECT_GT((*value)->size(), component) << name;
    return (*value)->data()[component.to_primitive()];
}

} // namespace

// UVSCROLLING (generic4.vert): v_TexCoord += g_Time * u_UVScrollSpeed, u_UVScrollSpeed being the
// material's "uvscrollspeed".
TEST(ModelCombos, UvScrollingReadsTimeAndTheMaterialsSpeed) {
    WithModelMaterial("uv", Generic4(R"({"LIGHTING": 0, "UVSCROLLING": 1})", R"({"uvscrollspeed": "0.05 -0.1"})"),
                      [](const owe::SceneMaterial& material) {
                          ASSERT_TRUE(material.customShader.variant.is_some());
                          const auto& combos = material.customShader.variant->Description().resolved_combos;
                          ASSERT_TRUE(combos.get("UVSCROLLING"_str).is_some());
                          EXPECT_EQ(*combos.get("UVSCROLLING"_str).unwrap(), "1"_str);
                          EXPECT_TRUE(StageReads(material, owe::ShaderType::VERTEX, "g_Time"));
                          EXPECT_TRUE(StageReads(material, owe::ShaderType::VERTEX, "u_UVScrollSpeed"));
                          EXPECT_FLOAT_EQ(Constant(material, "u_UVScrollSpeed", rstd::usize(0)), 0.05f);
                          EXPECT_FLOAT_EQ(Constant(material, "u_UVScrollSpeed", rstd::usize(1)), -0.1f);
                      });
}

// Without the combo the vertex shader reads neither.
TEST(ModelCombos, WithoutUvScrollingTheVertexShaderIgnoresTimeAndSpeed) {
    WithModelMaterial("uv-off", Generic4(R"({"LIGHTING": 0})", R"({})"), [](const owe::SceneMaterial& material) {
        ASSERT_TRUE(material.customShader.variant.is_some());
        EXPECT_FALSE(StageReads(material, owe::ShaderType::VERTEX, "u_UVScrollSpeed"));
    });
}

// MATERIALFOG (generic4.frag, common_fog.h): the fragment shader mixes u_MaterialFogColor in by
// the distance from g_EyePosition (v_ViewDir), the material's "materialfogcolor" (rgb and strength)
// and "materialfogparams" (near/far fog, near/far distance).
TEST(ModelCombos, MaterialFogReadsTheMaterialsColorAndParams) {
    WithModelMaterial("fog",
                      Generic4(R"({"LIGHTING": 0, "FOG": 0, "MATERIALFOG": 1})",
                               R"({"materialfogcolor": "1 0.5 0 0.75", "materialfogparams": "0 1 8 18"})"),
                      [](const owe::SceneMaterial& material) {
                          ASSERT_TRUE(material.customShader.variant.is_some());
                          const auto& combos = material.customShader.variant->Description().resolved_combos;
                          ASSERT_TRUE(combos.get("MATERIALFOG"_str).is_some());
                          EXPECT_EQ(*combos.get("MATERIALFOG"_str).unwrap(), "1"_str);
                          EXPECT_TRUE(StageReads(material, owe::ShaderType::VERTEX, "g_EyePosition"));
                          EXPECT_TRUE(StageReads(material, owe::ShaderType::FRAGMENT, "u_MaterialFogColor"));
                          EXPECT_TRUE(StageReads(material, owe::ShaderType::FRAGMENT, "u_MaterialFogParams"));
                          EXPECT_FLOAT_EQ(Constant(material, "u_MaterialFogColor", rstd::usize(1)), 0.5f);
                          EXPECT_FLOAT_EQ(Constant(material, "u_MaterialFogColor", rstd::usize(3)), 0.75f);
                          EXPECT_FLOAT_EQ(Constant(material, "u_MaterialFogParams", rstd::usize(2)), 8.0f);
                          EXPECT_FLOAT_EQ(Constant(material, "u_MaterialFogParams", rstd::usize(3)), 18.0f);
                      });
}

// DOUBLESIDEDLIGHTING only changes the shader's N.L (|N.L|): the lit variant has to compile with it.
TEST(ModelCombos, DoubleSidedLightingCompilesWithLighting) {
    WithModelMaterial("double", Generic4(R"({"LIGHTING": 1, "DOUBLESIDEDLIGHTING": 1})", R"({})"),
                      [](const owe::SceneMaterial& material) {
                          ASSERT_TRUE(material.customShader.variant.is_some());
                          const auto& combos = material.customShader.variant->Description().resolved_combos;
                          ASSERT_TRUE(combos.get("DOUBLESIDEDLIGHTING"_str).is_some());
                          EXPECT_EQ(*combos.get("DOUBLESIDEDLIGHTING"_str).unwrap(), "1"_str);
                      });
}
