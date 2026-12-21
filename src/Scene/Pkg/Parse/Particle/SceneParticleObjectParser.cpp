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
import rstd.cppstd;
import wescene.utils;
import wescene.path;
import wescene.scene;
import wescene.text;
import wescene.script;

using namespace rstd::prelude;
using namespace rstd::literals;
using rstd::sync::Arc;
using namespace owe;
using namespace Eigen;

namespace owe
{

float ParticleTextureRatio(const SceneMaterial& material) {
    auto it = material.customShader.constValues.get(WE_GLTEX_RESOLUTION_NAMES[usize()]);
    if (it.is_none()) return 1.0f;
    const auto& r = **it;
    if (r.size() < usize(2) || r[usize(0)] == 0.0f) return 1.0f;
    return r[usize(1)] / r[usize(0)];
}

struct ParticleRenderDesc {
    bool rope { false };
    bool rope_trail { false };
    bool trail { false };
};

ParticleRenderDesc DescribeParticleRender(const wpscene::ParticleRender& render) {
    ParticleRenderDesc desc;
    desc.rope       = render.name == "rope"_str;
    desc.rope_trail = render.name == "ropetrail"_str;
    desc.trail      = render.name.as_str()->ends_with("trail"_str);
    return desc;
}

bool ShaderComboEnabled(const wpscene::Material& material, const ShaderInfo& info, ref<str> name) {
    auto material_combo = material.combos.get(name);
    if (material_combo.is_some()) return **material_combo != i32();

    auto combo = info.combos.get(name);
    return combo.is_some() && (**combo).as_str() != "0"_str;
}

i32 LimitRopeSubdivision(i32 requested, const ParticleObjectParseServices& services,
                         const wpscene::Material& material, const ShaderInfo& info) {
    if (requested <= i32()) return i32();

    const bool lighting     = ShaderComboEnabled(material, info, "LIGHTING"_str);
    const bool refract      = ShaderComboEnabled(material, info, "REFRACT"_str);
    const bool fog          = ShaderComboEnabled(material, info, "FOG"_str);
    const bool fog_distance = ShaderComboEnabled(material, info, "FOG_DIST"_str) ||
                              (fog && services.shader_environment.fog_distance);
    const bool fog_height   = ShaderComboEnabled(material, info, "FOG_HEIGHT"_str) ||
                              (fog && services.shader_environment.fog_height);

    // genericropeparticle always emits position (4), UV (2), and color (4).
    u32 output_components { 10 };
    if (fog_distance || fog_height || lighting) output_components += u32(4);
    if (lighting) output_components += u32(6);
    if (refract) output_components += u32(7);

    const auto& limits                 = services.geometry_shader_limits;
    const auto  vertices_by_components = limits.max_total_output_components / output_components;
    const auto  max_vertices = rstd::cmp::min(vertices_by_components, limits.max_output_vertices);
    const auto  max_subdivision = max_vertices > u32(4) ? (max_vertices - u32(4)) / u32(2) : u32();
    const auto  limited =
        rstd::as_cast<i32>(rstd::cmp::min(max_subdivision, rstd::as_cast<u32>(requested)));
    if (limited != requested) {
        rstd_warn("rope subdivision reduced from {} to {} for geometry shader limits",
                  requested,
                  limited);
    }
    return limited;
}

ParticleAnimationMode ToAnimMode(ref<str> str) {
    if (str == "randomframe"_str)
        return ParticleAnimationMode::RANDOMONE;
    else if (str == "sequence"_str)
        return ParticleAnimationMode::SEQUENCE;
    else {
        return ParticleAnimationMode::SEQUENCE;
    }
}

bool ParticleShaderUsesGeometryStage(fs::VFS& vfs, ref<str> shader,
                                     bool geometry_shader_supported) {
    if (! geometry_shader_supported) return false;
    auto geometry = rstd::format("/assets/shaders/{}.geom", shader);
    return vfs.metadata(fs::Path(geometry.as_str())).is_ok();
}

void ApplyParticleOverride(wpscene::ParticleInstanceoverride& state, ref<str> field,
                           slice<float> values) {
    auto write_scalar = [&](float& destination) {
        if (auto first = values.first(); first.is_some()) destination = first->get();
    };
    auto write_vec3 = [&](array<float, 3>& destination, float scale) -> bool {
        if (values.len() < usize(3)) return false;
        destination = { values[usize()] * scale,
                        values[usize(1)] * scale,
                        values[usize(2)] * scale };
        return true;
    };

    auto parse_index = [&](ref<str> prefix) -> Option<usize> {
        auto suffix = field.strip_prefix(prefix);
        if (suffix.is_none()) return None();
        auto parsed = rstd::from_str<usize>(*suffix);
        if (parsed.is_err()) return None();
        auto index = rstd::move(parsed).unwrap_unchecked();
        return index < usize(8) ? Some(index) : None();
    };

    if (field == "alpha"_str)
        write_scalar(state.alpha);
    else if (field == "size"_str)
        write_scalar(state.size);
    else if (field == "lifetime"_str)
        write_scalar(state.lifetime);
    else if (field == "rate"_str)
        write_scalar(state.rate);
    else if (field == "speed"_str)
        write_scalar(state.speed);
    else if (field == "count"_str)
        write_scalar(state.count);
    else if (field == "brightness"_str)
        write_scalar(state.brightness);
    else if (field == "color"_str) {
        write_vec3(state.color, 255.0f);
        state.overColor = true;
    } else if (field == "colorn"_str) {
        write_vec3(state.colorn, 1.0f);
        state.overColorn = true;
    } else if (auto index = parse_index("controlpointangle"_str); index.is_some()) {
        write_vec3(state.controlpointangle[*index], 1.0f);
    } else if (auto index = parse_index("controlpoint"_str); index.is_some()) {
        array<float, 3> point {};
        if (write_vec3(point, 1.0f)) state.controlpoint[*index] = Some(point);
    }
}

Vec<float> ReadParticleOverride(const wpscene::ParticleInstanceoverride& state, ref<str> field) {
    auto scalar = [](float value) {
        Vec<float> out;
        out.push(float(value));
        return out;
    };
    auto vec3 = [](const array<float, 3>& value, float scale) {
        Vec<float> out;
        out.push(value[usize(0)] * scale);
        out.push(value[usize(1)] * scale);
        out.push(value[usize(2)] * scale);
        return out;
    };
    if (field == "alpha"_str) return scalar(state.alpha);
    if (field == "size"_str) return scalar(state.size);
    if (field == "lifetime"_str) return scalar(state.lifetime);
    if (field == "rate"_str) return scalar(state.rate);
    if (field == "speed"_str) return scalar(state.speed);
    if (field == "count"_str) return scalar(state.count);
    if (field == "brightness"_str) return scalar(state.brightness);
    if (field == "color"_str) return vec3(state.color, 1.0f / 255.0f);
    if (field == "colorn"_str) return vec3(state.colorn, 1.0f);
    return {};
}

struct ParticleOverrideControl {
    Arc<wpscene::ParticleInstanceoverride> state;
    String                                 field;

    void Apply(slice<float> values) { ApplyParticleOverride(*state, field.as_str(), values); }
};

struct ParticleNodeControl {
    Arc<wpscene::ParticleInstanceoverride> state;
    Arc<ParticlePlaybackState>             playback;

    Vec<float> Get(ref<str> field) const { return ReadParticleOverride(*state, field); }
    void       Apply(ref<str> field, slice<float> values) {
        ApplyParticleOverride(*state, field, values);
    }
    void Play() {
        playback->playing.store(true, rstd::sync::atomic::Ordering::Release);
        playback->reset_sequence.fetch_add(u32(1), rstd::sync::atomic::Ordering::AcqRel);
    }
    void Stop() {
        playback->playing.store(false, rstd::sync::atomic::Ordering::Release);
        playback->reset_sequence.fetch_add(u32(1), rstd::sync::atomic::Ordering::AcqRel);
    }
    void Pause() { playback->playing.store(false, rstd::sync::atomic::Ordering::Release); }
    bool IsPlaying() const { return playback->playing.load(rstd::sync::atomic::Ordering::Acquire); }
    void Emit(u32 count) const {
        auto pending = playback->pending_emit_count.load(rstd::sync::atomic::Ordering::Relaxed);
        while (! playback->pending_emit_count.compare_exchange_weak(
            pending,
            pending.saturating_add(count),
            rstd::sync::atomic::Ordering::Release,
            rstd::sync::atomic::Ordering::Relaxed)) {
        }
    }
};

void LoadControlPoint(SceneLayerBuildContext& context, ParticleSubSystem& system,
                      const wpscene::Particle& particle, ParticleInstanceModifiers modifiers) {
    auto points = system.ControlpointsMut();
    auto count  = rstd::cmp::min(points.len(), particle.controlpoints.len());
    for (usize index {}; index < count; ++index) {
        auto source_index         = index;
        points[index].base_offset = Eigen::Vector3d { particle.controlpoints[source_index]
                                                          .offset.clone()
                                                          .map([](float value) {
                                                              return static_cast<double>(value);
                                                          })
                                                          .data() };
        points[index].offset     = points[index].base_offset;
        points[index].link_mouse = particle.controlpoints[source_index]
                                       .flags[wpscene::ParticleControlpoint::FlagEnum::link_mouse];
        points[index].worldspace = particle.controlpoints[source_index]
                                       .flags[wpscene::ParticleControlpoint::FlagEnum::worldspace];
    }
    system.SetInstanceModifiers(modifiers.Clone());
    if (! modifiers.ControlpointsEnabled()) return;
    const auto& field_bindings = modifiers.ControlpointFieldBindings();
    if (! field_bindings) return;
    for (usize index {}; index < points.len(); ++index) {
        auto field   = rstd::format("controlpointangle{}", index);
        auto binding = field_bindings->Get(field.as_str());
        if (binding.is_some() && (**binding).animation.is_some())
            system.SetControlpointAngleTrack(index, ResolveAnimationTrack(context, **binding));
    }
}
void LoadInitializer(ParticleSubSystem& system, const wpscene::Particle& particle,
                     ParticleInstanceModifiers modifiers) {
    u32 implicit_sequence_count { 2 };
    for (const auto& emitter : particle.emitters) {
        if (emitter.max_emit_per_period > u32()) {
            implicit_sequence_count = emitter.max_emit_per_period;
            break;
        }
    }
    for (const auto& initializer : particle.initializers) {
        auto instruction = ParticleParser::GenInitializer(initializer, implicit_sequence_count);
        auto count       = instruction.SequenceCount();
        if (count.is_some()) system.SetRopeSequenceCount(*count);
        system.AddInitializer(rstd::move(instruction));
    }
    if (modifiers.Enabled()) {
        system.AddInitializer(ParticleParser::GenOverride(rstd::move(modifiers)));
    }
}
void LoadOperator(ParticleSubSystem& system, const wpscene::Particle& particle,
                  ParticleInstanceModifiers modifiers) {
    usize index {};
    for (const auto& operation : particle.operators) {
        system.AddOperator(
            ParticleParser::GenOperator(operation, modifiers.Clone(), system, index++));
    }
}
void LoadEmitter(ParticleSubSystem& system, const wpscene::Particle& particle,
                 const ParticleInstanceModifiers&     modifiers,
                 const Option<Arc<LayerImageSource>>& layer_image) {
    usize emitter_index {};
    for (const auto& em : particle.emitters) {
        auto newEm = em.clone();
        newEm.rate *= modifiers.Count();
        system.AddEmitter(ParticleParser::GenEmitter(
            newEm,
            system,
            emitter_index++,
            layer_image.is_some() ? Some((*layer_image).clone()) : None()));
    }
}

// Wallpaper Engine's layer-image points (FUN_1401d3ae0): the image is rendered into a target of
// nx x ny texels, nx = max(2, w/4) and ny = max(2, h/4) (w, h scaled to fit 3840x2160 if larger;
// a side under 4 counts as 4), and each target texel that is opaque enough gives a point at
// int(s * (i + 0.5) - w/2), int(s * (j + 0.5) - h/2) from the middle, with the one scale
// s = w / nx for both axes. So the thin side of a narrow image has two nodes, not a lattice of 4.
struct LayerImageGrid {
    int   nodes_x, nodes_y;
    int   width, height; // the image's sides, at least 4
    float scale;
};

LayerImageGrid LayerImageGridOf(int width, int height) {
    width            = width < 4 ? 4 : width;
    height           = height < 4 ? 4 : height;
    int target_width = width, target_height = height;
    if (width > 3840 || height > 2160) {
        const float ratio = static_cast<float>(width) / static_cast<float>(height);
        if (ratio < 1.7777778f) {
            target_height = 2160;
            target_width  = static_cast<int>(ratio * 2160.0f);
        } else {
            target_width  = 3840;
            target_height = static_cast<int>(3840.0f / ratio);
        }
    }
    const int nodes_x = target_width / 4 < 2 ? 2 : target_width / 4;
    const int nodes_y = target_height / 4 < 2 ? 2 : target_height / 4;
    return {
        nodes_x, nodes_y, width, height, static_cast<float>(width) / static_cast<float>(nodes_x)
    };
}

// node (i, j)'s place from the image's middle (y up), whole texels as in Wallpaper Engine
LayerImagePoint LayerImageNode(const LayerImageGrid& grid, int i, int j) {
    const float half = grid.scale * 0.5f;
    const float x =
        (grid.scale * static_cast<float>(i) - static_cast<float>(grid.width / 2)) + half;
    const float y =
        (grid.scale * static_cast<float>(j) - static_cast<float>(grid.height / 2)) + half;
    return LayerImagePoint { .x = static_cast<float>(static_cast<int>(x)),
                             .y = -static_cast<float>(static_cast<int>(y)) };
}

Vec<LayerImagePoint> LayerImageLattice(const unsigned char* data, int width, int height,
                                       int channels, bool bgra, float layer_alpha) {
    Vec<LayerImagePoint> points;
    if (width <= 0 || height <= 0) return points;
    const auto grid = LayerImageGridOf(width, height);
    // the target texel (i, j) is the average of the source texels under it (an image under 4 across
    // is stretched over its 4, the edge texels repeating)
    const float to_x  = static_cast<float>(width) / static_cast<float>(grid.width);
    const float to_y  = static_cast<float>(height) / static_cast<float>(grid.height);
    auto        range = [](float from, float to, float scale, int limit) {
        int low  = static_cast<int>(from * scale);
        low      = low < limit ? low : limit - 1;
        int high = static_cast<int>(std::ceil(to * scale));
        high     = high > limit ? limit : high;
        return std::pair { low, high > low ? high : low + 1 };
    };
    for (int j {}; j < grid.nodes_y; ++j) {
        const auto [top, bottom] = range(grid.scale * static_cast<float>(j),
                                         grid.scale * static_cast<float>(j + 1),
                                         to_y,
                                         height);
        for (int i {}; i < grid.nodes_x; ++i) {
            const auto [left, right] = range(grid.scale * static_cast<float>(i),
                                             grid.scale * static_cast<float>(i + 1),
                                             to_x,
                                             width);
            float sum[4] {};
            for (int y = top; y < bottom; ++y) {
                for (int x = left; x < right; ++x) {
                    const auto* pixel =
                        data + (static_cast<std::size_t>(y) * static_cast<std::size_t>(width) +
                                static_cast<std::size_t>(x)) *
                                   static_cast<std::size_t>(channels);
                    for (int c {}; c < 3; ++c) sum[c] += static_cast<float>(pixel[c]);
                    sum[3] += channels == 4 ? static_cast<float>(pixel[3]) : 255.0f;
                }
            }
            const float scale =
                1.0f / (255.0f * static_cast<float>((right - left) * (bottom - top)));
            if (sum[3] * scale * layer_alpha < 0.5f) continue;
            auto point  = LayerImageNode(grid, i, j);
            point.color = Eigen::Vector3f(sum[bgra ? 2 : 0], sum[1], sum[bgra ? 0 : 2]) * scale;
            points.push(rstd::move(point));
        }
    }
    return points;
}

Vec<LayerImagePoint> SolidLayerLattice(int width, int height) {
    Vec<LayerImagePoint> points;
    if (width <= 0 || height <= 0) return points;
    const auto grid = LayerImageGridOf(width, height);
    for (int j {}; j < grid.nodes_y; ++j)
        for (int i {}; i < grid.nodes_x; ++i) points.push(LayerImageNode(grid, i, j));
    return points;
}

// The lattice of a layer's texture (LayerImageLattice), for one stored as 8-bit colour with or
// without alpha; None for a format not read (the layer then emits from its texture's rectangle).
Option<Vec<LayerImagePoint>> LayerImagePixels(const TexImageParser& textures, ref<str> name,
                                              float layer_alpha) {
    auto parsed = textures.Parse(name);
    if (parsed.is_err()) return None();
    const auto image = rstd::move(parsed).unwrap_unchecked();
    int        channels {};
    switch (image->header.format) {
    case TextureFormat::RGBA8:
    case TextureFormat::BGRA8: channels = 4; break;
    case TextureFormat::RGB8: channels = 3; break;
    default: return None();
    }
    if (image->content->slots.is_empty() || image->content->slots[usize()].mipmaps.is_empty())
        return None();
    const auto& base = image->content->slots[usize()].mipmaps[usize()];
    if (! base.data || base.width <= 0 || base.height <= 0) return None();
    return Some(LayerImageLattice(reinterpret_cast<const unsigned char*>(base.data.get()),
                                  base.width,
                                  base.height,
                                  channels,
                                  image->header.format == TextureFormat::BGRA8,
                                  layer_alpha));
}

// The layer a layerimage emitter emits from, by the object id of the particle object's emitterimage
// dependency: its rectangle (a solid layer's size; for another image the size of its texture, whose
// pixels are not read), colour and opacity (particles-layerimage).
Option<Arc<LayerImageSource>> BuildLayerImageSource(SceneParseContext& context, i32 id) {
    auto node_ref = context.layer_build.node_id_map.get(id);
    auto config   = context.initial_layer_configs.get(id);
    if (node_ref.is_none() || (*node_ref)->node.is_none() || config.is_none()) return None();
    const Json&     json = **config;
    array<float, 2> size { 0.0f, 0.0f };
    array<float, 3> color { 1.0f, 1.0f, 1.0f };
    float           alpha { 1.0f };
    owe::GetJsonValue(json, "size"_str, size, false);
    owe::GetJsonValue(json, "color"_str, color, false);
    owe::GetJsonValue(json, "alpha"_str, alpha, false);
    Option<Vec<LayerImagePoint>> texture_pixels;
    if (! context.layer_resources->solid_layer_ids.contains(id)) {
        TexImageParser textures(context.vfs);
        String         model, material, texture;
        owe::GetJsonValue(json, "image"_str, model, false);
        auto model_json = ReadAssetJsonFile(*context.vfs, model.as_str());
        if (model_json.is_ok()) owe::GetJsonValue(*model_json, "material"_str, material, false);
        auto material_json = ReadAssetJsonFile(*context.vfs, material.as_str());
        if (material_json.is_ok()) {
            if (auto passes = material_json->get("passes"_str); passes.is_some()) {
                if (auto list = (*passes)->as_array(); list.is_some()) {
                    for (const auto& pass : **list) {
                        auto names = pass.get("textures"_str);
                        if (names.is_none()) break;
                        auto entries = (*names)->as_array();
                        if (entries.is_none()) break;
                        for (const auto& entry : **entries) {
                            if (auto name = entry.as_str(); name.is_some())
                                texture = String::make(*name);
                            break;
                        }
                        break;
                    }
                }
            }
        }
        if (! texture.is_empty()) {
            auto header = textures.ParseHeader(texture.as_str());
            if (header.is_ok()) {
                auto description = rstd::move(header).unwrap_unchecked();
                size             = { static_cast<float>(description.width),
                                     static_cast<float>(description.height) };
            }
            texture_pixels = LayerImagePixels(textures, texture.as_str(), alpha);
        }
    }
    // a solid layer (or one with no texture) emits from the lattice of its size
    if (texture_pixels.is_none() && size[usize()] >= 1.0f && size[usize(1)] >= 1.0f)
        texture_pixels = Some(
            SolidLayerLattice(static_cast<int>(size[usize()]), static_cast<int>(size[usize(1)])));
    LayerImageSource source {
        .node        = (*(*node_ref)->node).clone(),
        .half_width  = size[usize()] * 0.5,
        .half_height = size[usize(1)] * 0.5,
        .color       = Eigen::Vector3f(color[usize()], color[usize(1)], color[usize(2)]),
        .alpha       = alpha,
    };
    if (texture_pixels.is_some()) {
        source.points = rstd::move(*texture_pixels);
        if (source.points.is_empty()) source.alpha = 0.0f; // nothing in the image to emit from
    }
    return Some(Arc<LayerImageSource>::make(rstd::move(source)));
}

// The path object a particle object's path dependency names: its curve from the scene file's
// "path" and its node, which takes the curve into the particles' space (the path objects are
// nodes by the time particles are built).
Option<Arc<ParticlePathSource>> BuildPathSource(SceneParseContext& context, i32 id) {
    auto node_ref = context.layer_build.node_id_map.get(id);
    auto config   = context.initial_layer_configs.get(id);
    if (node_ref.is_none() || (*node_ref)->node.is_none() || config.is_none()) return None();
    // the curve the layers of the path share: an animated path's shape changes under the particles too
    auto shared = ResolveSharedPath(context, id);
    if (shared.is_none()) return None();
    return Some(Arc<ParticlePathSource>::make(ParticlePathSource {
        .curve = (*shared).curve.clone(),
        .node  = Some((*(*node_ref)->node).clone()),
    }));
}

ParticleSubSystem::SpawnType ParseSpawnType(ref<str> str) {
    using ST = ParticleSubSystem::SpawnType;
    ST type { ST::STATIC };
    if (str == "eventfollow"_str) {
        type = ST::EVENT_FOLLOW;
    } else if (str == "eventspawn"_str) {
        type = ST::EVENT_SPAWN;
    } else if (str == "eventdeath"_str) {
        type = ST::EVENT_DEATH;
    }
    return type;
};

struct ParticleChildPtr {
    wpscene::ParticleChild*                        child { nullptr };
    SceneNode*                                     node_parent { nullptr };
    ParticleSubSystem*                             particle_parent { nullptr };
    Option<Arc<ParticlePlaybackState>>             playback;
    Option<Arc<wpscene::ParticleInstanceoverride>> instance_override;

    // Effective world scale at node_parent. Particle child origins are
    // pre-divided by this so the shader's MVP scale recovers the authored
    // parent-relative world-pixel offset.
    Eigen::Vector3f world_scale { 1.f, 1.f, 1.f };
};

// The plane Wallpaper Engine 2.9's particle shaders (GS_ENABLED) dot with the clip position to get
// each particle's near fade (smoothstep(0, 1, nearFade) scales its alpha). All zero hides every
// particle.
// PROVISIONAL until measured against Wallpaper Engine 2.9: vec4(0, 0, 0, 1) makes the fade clip.w,
// which is 1 in an orthographic scene (no fade) and the view depth in a perspective one (a fade
// only within one unit of the eye). `perspective` and `camera_near` are what a camera-based
// formula would need; change the value here only.
array<float, 4> ParticleNearFadePlane(bool perspective, float camera_near) {
    (void)perspective;
    (void)camera_near;
    return { 0.0f, 0.0f, 0.0f, 1.0f };
}

void SetParticleUniformConfig(ParticleObjectParseOutput& output, const Arc<SceneNode>& node,
                              UniformNodeConfigDraft config) {
    config.configured = true;
    for (auto& entry : output.uniform_configs) {
        if (entry.node.as_ptr() != node.as_ptr()) continue;
        entry.config = rstd::move(config);
        return;
    }
    output.uniform_configs.push(SceneUniformConfigDraft {
        .node   = node.clone(),
        .config = rstd::move(config),
    });
}

void BuildParticleObjectNode(ParticleObjectParseServices& services,
                             ParticleObjectParseOutput& output, wpscene::ParticleObject& wppartobj,
                             ParticleChildPtr child_ptr = {}) {
    struct ChildData {
        ChildData() = default;
        ChildData(const wpscene::ParticleChild& o)
            : type(o.type.as_str()),
              maxcount(o.maxcount),
              controlpointstartindex(o.controlpointstartindex),
              probability(o.probability) {}
        ref<str>    type { "static"_str };
        i32         maxcount { 20 };
        Option<i32> controlpointstartindex;
        float       probability { 1.0f };
    };

    wpscene::Particle*     p_particle_obj { nullptr };
    Option<Arc<SceneNode>> spNodeOpt;
    ChildData              child_data;

    bool is_child = child_ptr.child != nullptr;
    if (is_child) {
        p_particle_obj = &(child_ptr.child->obj);
        // ParticleChild::origin is a WE world-pixel offset from the parent
        // particle. SceneNode hierarchy composes T(local) * S(parent) so
        // the local translation gets multiplied by parent scale at render
        // time; pre-divide so the world translation matches the JSON.
        Vector3f corigin(child_ptr.child->origin.data());
        for (int i = 0; i < 3; ++i) {
            float s = child_ptr.world_scale[i];
            if (f32(s).abs().to_primitive() > 1e-6f) corigin[i] /= s;
        }
        spNodeOpt  = Some(Arc<SceneNode>::make(corigin,
                                               Vector3f(child_ptr.child->scale.data()),
                                               Vector3f(child_ptr.child->angles.data()),
                                               child_ptr.child->name.as_str()));
        child_data = ChildData(*child_ptr.child);

    } else {
        p_particle_obj = &wppartobj.particleObj;
        spNodeOpt      = Some(Arc<SceneNode>::make(Vector3f(wppartobj.origin.data()),
                                                   Vector3f(wppartobj.scale.data()),
                                                   Vector3f(wppartobj.angles.data()),
                                                   wppartobj.name.as_str()));
        auto& spNode   = *spNodeOpt;
        spNode->ID()   = wppartobj.id;
        if (! wppartobj.visible) {
            spNode->SetVisible(false);
            if (wppartobj.id >= i32())
                services.scene->MarkLayerVisibilityElidable(
                    WallpaperLayerId { .value = wppartobj.id });
        }
        if (! wppartobj.visible_user.empty())
            spNode->SetVisibleUserBinding(ToSceneUserVisibilityBinding(wppartobj.visible_user));
    }
    auto& spNode = *spNodeOpt;
    services.construction_context.TrackCreatedNode(spNode);
    const auto node_owner = services.scene->RegisterNode(*spNode);
    spNode->SetReflected(wppartobj.reflected);

    // Effective world scale at this SceneNode: parent's world scale times
    // this node's local scale. Propagated to child particle nodes.
    Eigen::Vector3f node_world_scale = child_ptr.world_scale.cwiseProduct(spNode->Scale());

    auto playback_state = is_child && child_ptr.playback.is_some()
                              ? (*child_ptr.playback).clone()
                              : Arc<ParticlePlaybackState>::make();

    auto& particle_obj = *p_particle_obj;
    auto& vfs          = *services.vfs;
    if (is_child && child_ptr.instance_override.is_none()) {
        rstd_error("particle child '{}' has no instance override state", child_ptr.child->name);
        return;
    }
    auto override_state =
        is_child ? (*child_ptr.instance_override).clone()
                 : Arc<wpscene::ParticleInstanceoverride>::make(wppartobj.instanceoverride.clone());
    auto modifiers =
        ParticleInstanceModifiers(override_state.clone(), particle_obj.flags, ! is_child);
    const auto& override = *override_state;

    const auto& wppartRenderer    = particle_obj.renderers.first().unwrap().get();
    auto        render_desc       = DescribeParticleRender(wppartRenderer);
    bool        render_rope       = render_desc.rope;
    bool        render_rope_trail = render_desc.rope_trail;
    bool        rope_shader       = render_rope || render_rope_trail;
    bool        hastrail          = render_desc.trail;

    if (rope_shader) particle_obj.material.shader = "genericropeparticle"_Str;

    // wppartobj.origin[1] = context.layer_resources->ortho_h - wppartobj.origin[1];

    if (particle_obj.flags[wpscene::Particle::FlagEnum::perspective]) {
        spNode->SetCamera("global_perspective"_str);
    }

    SceneMaterial          material;
    UniformNodeConfigDraft svData;

    if (! is_child) {
        svData.SetParallaxContract(wppartobj.parallax, wppartobj.id);
    }
    svData.use_camera_eye_position = particle_obj.flags[wpscene::Particle::FlagEnum::perspective];
    svData.vertices_in_world_space = particle_obj.flags[wpscene::Particle::FlagEnum::wordspace];

    ShaderInfo shaderInfo;
    shaderInfo.baseConstSvs = services.global_base_uniforms.clone();
    (void)shaderInfo.baseConstSvs.insert(
        rstd::into(G_PARTICLENEARFADEPLANE),
        ShaderValue(ParticleNearFadePlane(
            particle_obj.flags[wpscene::Particle::FlagEnum::perspective], 0.0f)));
    (void)shaderInfo.baseConstSvs.insert(rstd::into(G_ORIENTATIONUP),
                                         ShaderValue(array<float, 3> { 0.0f, 1.0f, 0.0f }));
    (void)shaderInfo.baseConstSvs.insert(rstd::into(G_ORIENTATIONRIGHT),
                                         ShaderValue(array<float, 3> { 1.0f, 0.0f, 0.0f }));
    (void)shaderInfo.baseConstSvs.insert(rstd::into(G_ORIENTATIONFORWARD),
                                         ShaderValue(array<float, 3> { 0.0f, 0.0f, 1.0f }));
    (void)shaderInfo.baseConstSvs.insert(rstd::into(G_VIEWUP),
                                         ShaderValue(array<float, 3> { 0.0f, 1.0f, 0.0f }));
    (void)shaderInfo.baseConstSvs.insert(rstd::into(G_VIEWRIGHT),
                                         ShaderValue(array<float, 3> { 1.0f, 0.0f, 0.0f }));
    (void)shaderInfo.baseConstSvs.insert(rstd::into(G_EYEPOSITION),
                                         ShaderValue(array<float, 3> {
                                             rstd::as_cast<float>(services.ortho_w) / 2.0f,
                                             rstd::as_cast<float>(services.ortho_h) / 2.0f,
                                             1000.0f,
                                         }));

    u32 maxcount = rstd::cmp::min(u32(20000), particle_obj.maxcount);

    Option<Arc<ParticleTrailUniformState>> trail_uniform_state;
    if (hastrail) {
        double          in_SegmentUVTimeOffset = 0.0;
        // a rope trail's is its segments less a half (Wallpaper Engine: 0x140236990); a sprite trail's
        // the particle count less one
        double in_SegmentMaxCount =
            render_rope_trail
                ? static_cast<double>(
                      RopeTrailSegmentMaxCount(wppartRenderer.segments.to_primitive()))
                : rstd::as_cast<double>(maxcount) - 1.0;
        array<float, 4> render_var {
            (float)wppartRenderer.length,
            (float)wppartRenderer.maxlength,
            (float)in_SegmentUVTimeOffset,
            (float)in_SegmentMaxCount,
        };
        (void)shaderInfo.baseConstSvs.insert(rstd::into(G_RENDERVAR0), ShaderValue(render_var));
        if (render_rope_trail) {
            trail_uniform_state = Some(Arc<ParticleTrailUniformState>::make(
                ParticleTrailUniformState { .render_var = render_var }));
        }
        (void)shaderInfo.combos.insert(rstd::into(WE_CB_TRAILRENDERER), "1"_Str);
        if (! render_rope_trail)
            (void)shaderInfo.combos.insert(rstd::into(WE_CB_THICK_FORMAT), "1"_Str);
    }
    // a plain rope blends each segment from one particle's colour to the next (particles-rope-color)
    if (render_rope) (void)shaderInfo.combos.insert(rstd::into(WE_CB_THICK_FORMAT), "1"_Str);
    if (rope_shader) {
        i32 subdiv = rstd::as_cast<i32>(f32(wppartRenderer.subdivision).round().to_primitive());
        subdiv     = LimitRopeSubdivision(subdiv, services, particle_obj.material, shaderInfo);
        (void)shaderInfo.combos.insert("TRAILSUBDIVISION"_Str, rstd::format("{}", subdiv));
    }

    auto animationmode = ToAnimMode(particle_obj.animationmode.as_str());
    if (animationmode == ParticleAnimationMode::SEQUENCE &&
        ! particle_obj.flags[wpscene::Particle::FlagEnum::spritenoframeblending]) {
        (void)shaderInfo.combos.insert("SPRITESHEETBLEND"_Str, "1"_Str);
    }

    const bool use_geometry_stage = ParticleShaderUsesGeometryStage(
        vfs, particle_obj.material.shader.as_str(), services.geometry_shader_supported);
    bool mat_ok = false;
    try {
        auto material_result =
            BuildMaterial(vfs,
                          *services.shader_cache,
                          services.shader_environment,
                          particle_obj.material,
                          *services.scene,
                          rstd::move(shaderInfo),
                          use_geometry_stage ? GeometryStageRequirement::Required
                                             : GeometryStageRequirement::Disabled,
                          services.construction_context.load_bench);
        if (material_result.is_ok()) {
            auto material_build = rstd::move(material_result).unwrap_unchecked();
            material            = rstd::move(material_build.material);
            shaderInfo          = rstd::move(material_build.shader_info);
            mat_ok              = true;
        }
    } catch (const std::exception& e) {
        rstd_error("load particleobj '{}' material exception: {}", wppartobj.name, e.what());
    }
    if (! mat_ok) {
        rstd_error("load particleobj '{}' material faild", wppartobj.name);
        return;
    }
    LoadConstvalue(services.construction_context, material, particle_obj.material, shaderInfo);
    auto  spMesh             = Arc<SceneMesh>::make(true);
    auto& mesh               = *spMesh;
    auto  sequencemultiplier = particle_obj.sequencemultiplier;
    bool  hasSprite          = material.hasSprite;
    (void)hasSprite;

    bool           thick_format =
        ParticleRendererThickFormat(wppartRenderer.name.as_str(), material.hasSprite);
    rstd::uint32_t trail_length = 0;
    if (render_rope_trail) {
        rstd::int32_t segments = wppartRenderer.segments.to_primitive();
        segments               = rstd::cmp::min(32, rstd::cmp::max(1, segments)); // as Wallpaper Engine
        trail_length           = static_cast<rstd::uint32_t>(segments);
    }
    ParticleFollowAnchor follow_anchor;
    if (hastrail && ! render_rope_trail) {
        follow_anchor.trail_renderer = true;
        follow_anchor.length         = wppartRenderer.length;
        follow_anchor.max_length     = wppartRenderer.maxlength;
        follow_anchor.texture_ratio  = ParticleTextureRatio(material);
    }

    auto spawn_type = ParseSpawnType(child_data.type);
    if (is_child && spawn_type == ParticleSubSystem::SpawnType::STATIC &&
        child_data.controlpointstartindex.is_some()) {
        spawn_type = ParticleSubSystem::SpawnType::STATIC_CONTROLPOINT;
    }
    auto max_instance_count = u32(static_cast<rstd::uint32_t>(
        rstd::cmp::max(rstd::int32_t(0), child_data.maxcount.to_primitive())));
    auto particleSub        = Box<ParticleSubSystem>::make(
        *services.scene,
        spMesh.clone(),
        maxcount,
        f64(modifiers.Rate()),
        max_instance_count,
        f64(child_data.probability),
        spawn_type,
        ParticleAnimationSpec {
            .mode                = animationmode,
            .sequence_multiplier = sequencemultiplier,
        },
        follow_anchor,
        u32(trail_length),
        f64(render_rope_trail ? static_cast<double>(wppartRenderer.length) : 0.0),
        f64(static_cast<double>(particle_obj.starttime)),
        particle_obj.flags[wpscene::Particle::FlagEnum::wordspace],
        trail_uniform_state.is_some() ? Some((*trail_uniform_state).clone()) : None());

    {
        auto mesh_capacity = particleSub->MaxParticleCapacity();
        if (mesh_capacity.is_none()) {
            rstd_error("particle mesh capacity overflow for '{}'", spNode->Name());
            return;
        }
        auto mesh_maxcount = *mesh_capacity;
        if (rope_shader) {
            if (render_rope_trail) {
                auto capacity = mesh_capacity->checked_mul(u32(trail_length));
                if (capacity.is_none()) {
                    rstd_error("particle rope capacity overflow for '{}'", spNode->Name());
                    return;
                }
                mesh_maxcount = *capacity;
            }
            SetRopeParticleMesh(mesh,
                                particle_obj,
                                mesh_maxcount,
                                thick_format,
                                render_rope_trail,
                                use_geometry_stage);
        } else {
            SetParticleMesh(mesh, mesh_maxcount, thick_format, use_geometry_stage);
        }
    }

    particleSub->SetOwnerNode(spNode.as_ptr());
    particleSub->SetPlaybackState(playback_state.clone());
    if (child_data.controlpointstartindex.is_some())
        particleSub->SetParentControlpointStartIndex(*child_data.controlpointstartindex);
    Option<Arc<LayerImageSource>> layer_image;
    // the parser's context knows the scene's layers; a layer a script creates has none to emit from
    if (! is_child && wppartobj.emitterimage_layer.is_some() &&
        ! services.construction_context.runtime_created)
        layer_image =
            BuildLayerImageSource(static_cast<SceneParseContext&>(services.construction_context),
                                  *wppartobj.emitterimage_layer);
    if (! is_child && wppartobj.path_layer.is_some() && ! services.construction_context.runtime_created)
        particleSub->SetPathSource(
            BuildPathSource(static_cast<SceneParseContext&>(services.construction_context),
                            *wppartobj.path_layer));
    LoadEmitter(*particleSub, particle_obj, modifiers, layer_image);
    LoadInitializer(*particleSub, particle_obj, modifiers.Clone());
    LoadOperator(*particleSub, particle_obj, modifiers.Clone());
    LoadControlPoint(services.construction_context, *particleSub, particle_obj, modifiers.Clone());
    {
        auto span = SceneLoadSpan(services.construction_context.load_bench,
                                  &SceneLoadProbeIds::particle_finalize);
        particleSub->Finalize();
    }

    // Register every {user:"<key>", value:...} binding on instanceoverride
    // so RenderSetUserProperty can mutate the shared state at runtime.
    if (! is_child) {
        override.bindings.iter().for_each([&](auto entry) {
            auto [field, key] = entry;
            services.scene->RegisterParticleOverrideBinding(
                key->clone(),
                Arc<dyn<SceneParticleOverrideControl>>::make(ParticleOverrideControl {
                    .state = override_state.clone(),
                    .field = field->clone(),
                }),
                node_owner);
        });
    }

    mesh.AddMaterial(rstd::move(material));
    RegisterMaterialBindings(*services.scene,
                             mesh.MaterialSlots().first_mut().unwrap().get_mut(),
                             particle_obj.material,
                             shaderInfo,
                             None(),
                             node_owner);
    if (services.wire_scripts) {
        WireMaterialShaderValueScripts(services.construction_context,
                                       spNode,
                                       mesh.MaterialSlots().last_mut().unwrap().get_mut(),
                                       particle_obj.material,
                                       shaderInfo);
    } else {
        mesh.MaterialSlots().last_mut().unwrap().get_mut()->RegisterAnimations(*spNode);
    }
    if (particle_obj.drawn) spNode->AddMesh(spMesh.clone());
    SetParticleUniformConfig(output, spNode, rstd::move(svData));
    if (trail_uniform_state.is_some()) {
        output.trail_uniform_configs.push(ParticleTrailUniformConfigDraft {
            .node          = spNode.clone(),
            .uniform_state = rstd::move(*trail_uniform_state),
        });
    }

    for (auto& child : particle_obj.children) {
        BuildParticleObjectNode(services,
                                output,
                                wppartobj,
                                {
                                    .child             = &child,
                                    .node_parent       = spNode.as_ptr(),
                                    .particle_parent   = particleSub.get(),
                                    .playback          = Some(playback_state.clone()),
                                    .instance_override = Some(override_state.clone()),
                                    .world_scale       = node_world_scale,
                                });
    }

    if (is_child)
        child_ptr.particle_parent->AddChild(rstd::move(particleSub));
    else
        services.particle_runtime->Add(rstd::move(particleSub));

    if (! is_child) {
        spNode->SetParticleControl(Arc<dyn<SceneParticleControl>>::make(ParticleNodeControl {
            .state    = override_state.clone(),
            .playback = playback_state.clone(),
        }));
        AssignNodeFieldAnimations(
            services.construction_context, *spNode.as_ptr(), wppartobj.field_bindings);
    }
    if (services.wire_scripts)
        WireFieldScripts(services.construction_context, spNode, wppartobj.field_bindings);
    if (is_child)
        child_ptr.node_parent->AppendChild(spNode.clone());
    else
        output.root = Some(spNode.clone());
}

auto BuildParticleObjectImpl(ParticleObjectParseServices& services,
                             wpscene::ParticleObject&     particle) -> ParticleObjectParseOutput {
    ParticleObjectParseOutput output;
    BuildParticleObjectNode(services, output, particle);
    return output;
}

void ParseParticleObjImpl(SceneParseContext& context, wpscene::ParticleObject& particle) {
    if (context.layer_resources->particle_runtime.is_none()) return;
    if (! particle.particle.is_empty() &&
        ! context.dynamic_particle_prototypes.contains_key(particle.particle.as_str())) {
        (void)context.dynamic_particle_prototypes.insert(particle.particle.clone(),
                                                         particle.Clone());
    }

    ParticleObjectParseServices services {
        .scene                     = context.scene,
        .vfs                       = context.vfs,
        .shader_cache              = context.layer_resources->shader_cache.clone(),
        .shader_environment        = context.layer_resources->shader_environment,
        .geometry_shader_limits    = context.layer_resources->geometry_shader_limits,
        .geometry_shader_supported = context.layer_resources->geometry_shader_supported,
        .global_base_uniforms      = context.layer_resources->global_base_uniforms.clone(),
        .particle_runtime          = (*context.layer_resources->particle_runtime).clone(),
        .ortho_w                   = context.layer_resources->ortho_w,
        .ortho_h                   = context.layer_resources->ortho_h,
        .construction_context      = context,
    };
    auto output = BuildParticleObject(services, particle);
    if (output.root.is_none()) return;
    for (auto& draft : output.uniform_configs)
        context.layer_build.uniform_configs.push(rstd::move(draft));
    for (auto& draft : output.trail_uniform_configs)
        context.layer_build.particle_trail_uniform_configs.push(rstd::move(draft));
    RegisterNodeRef(context,
                    particle.id,
                    SceneLayerNodeDraft {
                        particle.parent,
                        Some(rstd::move(*output.root)),
                        None(),
                        particle.attachment.clone(),
                    });
}

void ParseParticleObj(SceneParseContext& context, wpscene::ParticleObject& particle) {
    PrepareAnimationBindings(context, particle);
    ParseParticleObjImpl(context, particle);
}

auto BuildParticleObject(ParticleObjectParseServices& services, wpscene::ParticleObject& particle)
    -> ParticleObjectParseOutput {
    return BuildParticleObjectImpl(services, particle);
}

} // namespace owe
