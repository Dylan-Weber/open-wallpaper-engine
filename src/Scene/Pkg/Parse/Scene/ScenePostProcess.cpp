module;

#include <rstd/macro.hpp>

module wescene.pkg.parse;
import :scene_context;
import eigen;
import wescene.pkg.spec_names;
import wescene.load_bench;
import wescene.core;
import wescene.types;
import rstd;
import rstd.log;
import wescene.utils;
import wescene.scene;
import wescene.text;
import wescene.script;

using namespace rstd::prelude;
using namespace rstd::literals;
using owe::wpscene::MaterialPassBindItem;
using rstd::sync::Arc;

namespace owe
{

// Wallpaper Engine 2.9's directional light volumetrics (FUN_14018c360, FUN_14028f580, FUN_14018de50):
// volumetricsdirectional.json per light that casts them draws the lit air along each pixel's ray, up
// to the scene's depth, into a small light buffer (an eighth of the screen at low and medium, a
// quarter at high and ultra); low and medium blur it horizontally and vertically, ultra with one
// depth-aware pass, high not at all; volumetricscombine.json (depth-aware from medium) puts it over
// the frame. They come right after the scene's draws (BuildSceneRenderState).
void BuildVolumetricsPasses(SceneParseContext& context, fs::VFS& vfs) {
    auto&      scene   = *context.scene;
    const int  quality = context.layer_resources->shader_environment.volumetrics;
    if (quality < 1) return;
    auto camera = scene.ActiveCamera();
    if (camera.is_none() || ! (*camera)->IsPerspective()) return;
    Vec<ref<SceneLight>> lights;
    for (const auto& light : scene.Lights()) {
        if (light->type() == SceneLightType::Directional && light->desc().cast_volumetrics &&
            light->runtimeVisible() && light->node() != nullptr)
            lights.push(light.as_ref());
    }
    if (lights.is_empty()) return;
    scene.EnableVolumetrics(static_cast<rstd::uint8_t>(quality));

    EffectRenderTargets render_targets;
    for (auto name : array<ref<str>, 4> { "_rt_volumetricsBack"_str,
                                          "_rt_volumetricsLightBuffer"_str,
                                          "_rt_volumetricsLightBufferB"_str,
                                          "_rt_default"_str })
        (void)render_targets.insert(String::make(name), String::make(name));

    auto pp  = Box<ScenePostProcess>::make();
    pp->name = "__volumetrics"_Str;

    // `input` replaces the material's first texture (empty: keep its own); `light` is the light a
    // directional pass draws
    auto add_pass = [&](ref<str> material_path, ref<str> input, ref<str> output_rt,
                        const SceneLight* light, int depth_aware) -> bool {
        auto loaded = ReadJsonFile(vfs, fs::Path(material_path));
        if (loaded.is_err()) {
            rstd_error("volumetrics: parse material json failed");
            return false;
        }
        auto              material_json = rstd::move(loaded).unwrap_unchecked();
        wpscene::Material wpmat;
        if (! wpmat.FromJson(material_json)) {
            rstd_error("volumetrics: Material::FromJson failed");
            return false;
        }
        if (! input.is_empty()) {
            const array<MaterialPassBindItem, 1> binds { MaterialPassBindItem { String::make(input),
                                                                                i32() } };
            ApplyTextureBinds(wpmat, binds.as_slice(), render_targets);
        } else {
            const array<MaterialPassBindItem, 0> binds {};
            ApplyTextureBinds(wpmat, binds.as_slice(), render_targets);
        }
        const bool shadowed = light != nullptr && light->desc().shadow_view >= i32() &&
                              context.layer_resources->shader_environment.shadow_mapping;
        if (light != nullptr) {
            (void)wpmat.combos.insert("QUALITY"_Str, i32(quality));
            (void)wpmat.combos.insert("SHADOW"_Str, i32(shadowed ? 1 : 0));
        }
        if (depth_aware >= 0) (void)wpmat.combos.insert("DEPTHAWARE"_Str, i32(depth_aware));

        ShaderInfo wpShaderInfo;
        wpShaderInfo.baseConstSvs = context.layer_resources->global_base_uniforms.clone();
        auto                   pp_node = Arc<SceneNode>::make();
        UniformNodeConfigDraft svData;
        auto                   material_result = BuildMaterial(vfs,
                                             *context.layer_resources->shader_cache,
                                             context.layer_resources->shader_environment,
                                             wpmat,
                                             scene,
                                             rstd::move(wpShaderInfo),
                                             GeometryStageRequirement::None,
                                             context.load_bench);
        if (material_result.is_err()) {
            rstd_error("volumetrics: BuildMaterial failed");
            return false;
        }
        auto material_build = rstd::move(material_result).unwrap_unchecked();
        SceneMaterial material = rstd::move(material_build.material);
        wpShaderInfo           = rstd::move(material_build.shader_info);
        LoadConstvalue(context, material, wpmat, wpShaderInfo);
        if (light != nullptr) {
            // its color times intensity and scattering with the ray's thickness, and the farthest
            // distance it is lit with whether a shadow map shades it (g_RenderVar0 and 1)
            auto color = light->color();
            if (light->node()->IsColorOverridden())
                color = light->node()->Color() * light->desc().intensity;
            const float scattering = light->desc().volumetrics_scattering;
            (void)material.customShader.constValues.insert(
                "g_RenderVar0"_Str,
                ShaderValue(array<float, 4> { color.x() * scattering,
                                              color.y() * scattering,
                                              color.z() * scattering,
                                              light->desc().volumetrics_density }));
            (void)material.customShader.constValues.insert(
                "g_RenderVar1"_Str,
                ShaderValue(array<float, 4> { light->desc().volumetrics_distance,
                                              shadowed ? 1.0f : 0.0f,
                                              0.0f,
                                              0.0f }));
            // the light's first shadow view (its three cascades follow it)
            (void)material.customShader.constValues.insert(
                "g_OweVolumetricsShadowView"_Str,
                ShaderValue(static_cast<float>(light->desc().shadow_view.to_primitive())));
        }

        auto pp_mesh = Arc<SceneMesh>::make();
        pp_mesh->ChangeMeshDataFrom(*scene.DefaultEffectMesh());
        pp_mesh->AddMaterial(rstd::move(material));
        RegisterMaterialBindings(
            scene, pp_mesh->MaterialSlots().first_mut().unwrap().get_mut(), wpmat, wpShaderInfo);
        pp_node->AddMesh(pp_mesh.clone());
        // the perspective camera's matrices (the light's rays are reconstructed with its inverse) and
        // depth terms; the fullscreen quad's vertices ignore them
        pp_node->SetCamera("global_perspective"_str);
        SetUniformConfig(context, pp_node, rstd::move(svData));
        pp->steps.push(ScenePostProcessStep::Pass(ScenePostProcessPass {
            .node   = rstd::move(pp_node),
            .output = rstd::into(output_rt),
        }));
        return true;
    };

    for (const auto& light : lights)
        if (! add_pass("/assets/materials/util/volumetrics_directional.json"_str,
                       ""_str,
                       "_rt_volumetricsLightBuffer"_str,
                       &*light,
                       -1))
            return;
    // low and medium: a horizontal blur into the second buffer and a vertical one back (the
    // materials' own inputs), ultra: one depth-aware blur into the second, high: none
    ref<str> combined = "_rt_volumetricsLightBuffer"_str;
    if (quality < 3) {
        if (! add_pass("/assets/materials/util/volumetrics_blur_h.json"_str,
                       ""_str,
                       "_rt_volumetricsLightBufferB"_str,
                       nullptr,
                       -1) ||
            ! add_pass("/assets/materials/util/volumetrics_blur_v.json"_str,
                       ""_str,
                       "_rt_volumetricsLightBuffer"_str,
                       nullptr,
                       -1))
            return;
    } else if (quality == 4) {
        if (! add_pass("/assets/materials/util/volumetrics_blur_depthaware.json"_str,
                       ""_str,
                       "_rt_volumetricsLightBufferB"_str,
                       nullptr,
                       -1))
            return;
        combined = "_rt_volumetricsLightBufferB"_str;
    }
    if (! add_pass("/assets/materials/util/volumetrics_combine.json"_str,
                   combined,
                   SpecTex_Default,
                   nullptr,
                   quality > 1 ? 1 : 0))
        return;
    scene.SetVolumetricsProcess(rstd::move(pp));
}

void BuildBloomPostProcess(SceneParseContext& context, fs::VFS& vfs,
                           const wpscene::SceneGeneral& g) {
    auto& scene = *context.scene;

    auto declare_rt = [&](ref<str> name, float inv_scale) {
        SceneRenderTarget rt {};
        rt.width       = i32(2);
        rt.height      = i32(2);
        rt.allowReuse  = true;
        rt.bind.enable = true;
        rt.bind.screen = true;
        rt.bind.scale  = inv_scale;
        scene.RegisterRenderTarget(rstd::into(name), rstd::move(rt));
    };
    declare_rt("_rt_bloom_mip1"_str, 0.25f);
    declare_rt("_rt_bloom_mip2"_str, 0.125f);
    declare_rt("_rt_bloom_mip3"_str, 0.125f);
    declare_rt("_rt_bloom_combine"_str, 1.0f);

    EffectRenderTargets render_targets;
    auto                default_target = String::make(SpecTex_Default);
    (void)render_targets.insert("previous"_Str, default_target.clone());
    (void)render_targets.insert("_rt_default"_Str, rstd::move(default_target));
    for (auto name : array<ref<str>, 4> { "_rt_bloom_mip1"_str,
                                          "_rt_bloom_mip2"_str,
                                          "_rt_bloom_mip3"_str,
                                          "_rt_bloom_combine"_str }) {
        (void)render_targets.insert(String::make(name), String::make(name));
    }

    auto pp  = Box<ScenePostProcess>::make();
    pp->name = "__bloom"_Str;

    auto add_pass = [&](ref<str> mat_relpath,
                        slice<MaterialPassBindItem>
                            binds,
                        ref<str>
                                                                          output_rt,
                        Option<Box<dyn<FnMut<void(wpscene::Material&)>>>> mutate = {}) -> bool {
        auto material_path = rstd::format("/assets/{}", mat_relpath);
        auto loaded        = ReadJsonFile(vfs, fs::Path(material_path.as_str()));
        if (loaded.is_err()) {
            rstd_error("bloom: parse material json failed {}", mat_relpath);
            return false;
        }
        auto              material_json = rstd::move(loaded).unwrap_unchecked();
        wpscene::Material wpmat;
        if (! wpmat.FromJson(material_json)) {
            rstd_error("bloom: Material::FromJson failed: {}", mat_relpath);
            return false;
        }
        ApplyTextureBinds(wpmat, binds, render_targets);
        if (mutate.is_some()) (**mutate)(wpmat);

        ShaderInfo wpShaderInfo;
        wpShaderInfo.baseConstSvs = context.layer_resources->global_base_uniforms.clone();

        auto                   pp_node = Arc<SceneNode>::make();
        SceneMaterial          material;
        UniformNodeConfigDraft svData;
        auto material_result = BuildMaterial(vfs,
                                             *context.layer_resources->shader_cache,
                                             context.layer_resources->shader_environment,
                                             wpmat,
                                             scene,
                                             rstd::move(wpShaderInfo),
                                             GeometryStageRequirement::None,
                                             context.load_bench);
        if (material_result.is_err()) {
            rstd_error("bloom: BuildMaterial failed: {}", mat_relpath);
            return false;
        }
        auto material_build = rstd::move(material_result).unwrap_unchecked();
        material            = rstd::move(material_build.material);
        wpShaderInfo        = rstd::move(material_build.shader_info);
        LoadConstvalue(context, material, wpmat, wpShaderInfo);

        auto pp_mesh = Arc<SceneMesh>::make();
        pp_mesh->ChangeMeshDataFrom(*scene.DefaultEffectMesh());
        pp_mesh->AddMaterial(rstd::move(material));
        RegisterMaterialBindings(
            scene, pp_mesh->MaterialSlots().first_mut().unwrap().get_mut(), wpmat, wpShaderInfo);
        pp_node->AddMesh(pp_mesh.clone());

        // Camera name drives CustomShaderPass color-write mask: empty or
        // "global" cameras strip the A bit (intent: swapchain ignores A
        // for direct local display). But waywallen DMA-BUF forwarding
        // negotiates COLOR_ALPHA_PREMUL; if A=0 reaches the consumer with
        // non-zero RGB, KWin reads it as premultiplied-transparent and
        // composites additively against the desktop -> washed-out tint.
        // Anchor to the existing "effect" cam (2x2 ortho, identity for
        // our NDC fullscreen quads) so A=1.0 from the shader survives.
        pp_node->SetCamera("effect"_str);
        SetUniformConfig(context, pp_node, rstd::move(svData));

        pp->steps.push(ScenePostProcessStep::Pass(ScenePostProcessPass {
            .node   = rstd::move(pp_node),
            .output = rstd::into(output_rt),
        }));
        return true;
    };

    // Scene HDR is authoring metadata, not an output capability. Wallpaper Engine uses
    // this LDR chain for SDR output even when the scene has HDR authoring enabled.
    if (! add_pass("materials/util/downsample_quarter_bloom.json"_str,
                   array<MaterialPassBindItem, 1> { MaterialPassBindItem { "previous"_Str, i32() } }
                       .as_slice(),
                   "_rt_bloom_mip1"_str,
                   Some(Box<dyn<FnMut<void(wpscene::Material&)>>>::make([&](wpscene::Material& m) {
                       (void)m.constantshadervalues.insert(
                           "bloomstrength"_Str,
                           Vec<float>::from(array<float, 1> { g.bloomstrength }.as_slice()));
                       (void)m.constantshadervalues.insert(
                           "bloomthreshold"_Str,
                           Vec<float>::from(array<float, 1> { g.bloomthreshold }.as_slice()));
                       (void)m.constantshadervalues.insert("bloomtint"_Str,
                                                           Vec<float>::from(array<float, 3> {
                                                               g.bloomtint[usize(0)],
                                                               g.bloomtint[usize(1)],
                                                               g.bloomtint[usize(2)],
                                                           }
                                                                                .as_slice()));
                   }))))
        return;

    if (! add_pass(
            "materials/util/downsample_eighth_blur_v.json"_str,
            array<MaterialPassBindItem, 1> { MaterialPassBindItem { "_rt_bloom_mip1"_Str, i32() } }
                .as_slice(),
            "_rt_bloom_mip2"_str))
        return;

    if (! add_pass(
            "materials/util/blur_h_bloom.json"_str,
            array<MaterialPassBindItem, 1> { MaterialPassBindItem { "_rt_bloom_mip2"_Str, i32() } }
                .as_slice(),
            "_rt_bloom_mip3"_str))
        return;

    if (! add_pass(
            "materials/util/combine_ldr.json"_str,
            array<MaterialPassBindItem, 2> { MaterialPassBindItem { "previous"_Str, i32() },
                                             MaterialPassBindItem { "_rt_bloom_mip3"_Str, i32(1) } }
                .as_slice(),
            "_rt_bloom_combine"_str))
        return;

    pp->steps.push(ScenePostProcessStep::Copy(ScenePostProcessCopy {
        .src = "_rt_bloom_combine"_Str,
        .dst = rstd::into(SpecTex_Default),
    }));

    (void)scene.RegisterPostProcess(rstd::move(pp));
}

} // namespace owe
