module;
#include <rstd/macro.hpp>
#include <set>
module wescene.vulkan_render;
import wescene.spec_names;
import wescene.core;
import rstd.log;
import eigen;
import wescene.vulkan;
import wescene.scene;
using namespace owe;
using namespace rstd::literals;
using namespace rstd::prelude;
using rstd::collections::BTreeSet;
using rstd::collections::HashMap;
using rstd::collections::HashSet;
using rstd::sync::Arc;
using rstd::hash::DefaultHasher;
using rstd::hash::hash_into;
namespace fg = vrento::fg;
using vrento::pass::ContentRef;
namespace
{
auto NextSceneRenderScope() -> rstd::uint64_t {
    static rstd::sync::atomic::Atomic<u64> next { u64(1) };
    return next.fetch_add(u64(1), rstd::sync::atomic::Ordering::Relaxed).to_primitive();
}
struct ExtraInfo {
    fg::FrameGraphBuilder              graph;
    vulkan::SceneRenderTextures        textures;
    Vec<vulkan::SceneRenderDrawSource> draws;
    Vec<vrento::vulkan::PassInput>     descriptions;

    HashMap<String, ContentRef> selected;
    Option<fg::Error>           error;
    fg::Serial                  next_pass { 1 };
    rstd::uint64_t              last_copy_gate {};
    Arc<SceneImageSource>       image_source;
    Scene*                      scene;
    const RenderSceneSnapshot*  render_scene;
    HashSet<String>             depth_initialized_outputs;
    HashSet<String>             transient_texture_families;
    Option<ContentRef>          mip_framebuffer_history;
    usize                       masked_candidates {};
    struct DepthDraw {
        SceneNode* node;
        bool       writes_depth;
    };
    Vec<DepthDraw> pending_depth_draws;
    ExtraInfo(Scene& value, const RenderSceneSnapshot& snapshot)
        : graph(NextSceneRenderScope()),
          textures(u64(graph.data().scope)),
          image_source(value.CaptureImageSource()),
          scene(&value),
          render_scene(&snapshot) {}
};
template<typename T>
auto Remember(ExtraInfo& extra, Result<T, fg::Error> result) -> T {
    if (result.is_err()) {
        if (! extra.error) extra.error = Some(result.unwrap_err());
        return T {};
    }
    return rstd::move(result).unwrap();
}
auto SelectTexture(ExtraInfo& extra, const vulkan::SceneRenderTextureSpec& spec) -> ContentRef {
    if (auto selected = extra.selected.get(spec.key.as_str()); selected) return **selected;
    auto key      = spec.key.clone();
    auto declared = spec.clone();
    if (declared.imported && declared.definition.valid()) {
        vulkan::SnapshotImportedTextureProvider provider(*extra.render_scene,
                                                         extra.image_source.clone());
        auto metadata = provider.Declare(declared.source_request());
        if (metadata.is_err()) {
            rstd_error("declare texture failed: {}", metadata.unwrap_err().message);
            extra.error = Some(fg::Error { fg::ErrorKind::MissingResource });
            return {};
        }
        declared.metadata = Some(metadata.unwrap());
    }
    auto version = Remember(extra, extra.textures.initial(extra.graph, rstd::move(declared)));
    if (version.valid()) (void)extra.selected.insert(rstd::move(key), version.clone());
    return version;
}
void PublishTexture(ExtraInfo& extra, ContentRef version) {
    auto texture = extra.textures.find(version);
    if (texture) (void)extra.selected.insert(texture->spec.key.clone(), version.clone());
}
auto Use(ExtraInfo& extra, ContentRef version) -> resource::TextureUseHandle {
    return Remember(extra, extra.textures.handle(version));
}
void ImportHistory(ExtraInfo& extra, ContentRef version) {
    Remember(extra, extra.textures.import_history(extra.graph, version));
}
template<typename Callback>
void EmitDraw(ExtraInfo& extra, ref<str> name, Callback&& callback) {
    auto id = Remember(extra, extra.graph.add_pass({ extra.next_pass++ }, {}, String::make(name)));
    vulkan::SceneDraw::Input input {};
    callback(id, input);
    if (extra.error) return;
    auto draw = Box<vulkan::SceneDraw>::make(rstd::move(input));
    (void)draw->finalizeResourceRequests(*extra.scene);
    extra.draws.push({ id, rstd::move(draw) });
}
auto AddTextureCopy(ExtraInfo& extra, ContentRef source, ContentRef target) -> ContentRef {
    if (extra.error) return {};
    auto id     = Remember(extra, extra.graph.add_pass({ extra.next_pass++ }, { 1 }, "copy"_Str));
    auto output = Remember(extra, extra.textures.output(extra.graph, id, target));
    if (extra.error) return {};
    fg::ResourceRange range { .aspect = extra.textures.shape(extra.graph, source)->aspects };
    // the gate lets the draw that samples the copy skip it (or shrink it) in frames it is not wanted whole
    // a snapshot with mips is generated whole from level 0 afterwards: it is always copied whole
    extra.last_copy_gate = extra.textures.shape(extra.graph, output)->mip_levels > 1
                               ? rstd::uint64_t()
                               : vrento::vulkan::copy_gate_allocate();
    auto declared        = vrento::vulkan::declare_texture_copy_output(
        extra.graph, id, source, output, range, range, 1, extra.last_copy_gate);
    if (declared.is_err()) {
        extra.error = Some(declared.unwrap_err());
        return {};
    }
    (void)Use(extra, source);
    (void)Use(extra, output);
    extra.descriptions.push(declared.unwrap());
    auto shape = extra.textures.shape(extra.graph, output);
    if (shape->mip_levels > 1) {
        auto mip = vrento::vulkan::declare_texture_mips(
            extra.graph, { extra.next_pass++ }, output, shape->mip_levels, shape->layers);
        if (mip.is_err()) {
            extra.error = Some(mip.unwrap_err());
            return {};
        }
        output = mip->output;
        (void)Use(extra, output);
        extra.descriptions.push(rstd::move(mip->description));
    }
    PublishTexture(extra, output);
    return output;
}
// Copies the part of `source` that the gate's rectangle selects over the same pixels of `target`, whose other pixels are
// kept (the output is a version of the same storage that inherits the contents).
auto AddTextureRegionCopy(ExtraInfo& extra, ContentRef source, ContentRef target,
                          rstd::uint64_t gate) -> ContentRef {
    if (extra.error) return {};
    auto id = Remember(extra, extra.graph.add_pass({ extra.next_pass++ }, { 1 }, "copy"_Str));
    auto output = Remember(extra, extra.textures.output(extra.graph, id, target, true, true));
    if (extra.error) return {};
    fg::ResourceRange range { .aspect = extra.textures.shape(extra.graph, source)->aspects };
    auto declared = vrento::vulkan::declare_texture_copy_output(
        extra.graph, id, source, output, range, range, 1, gate);
    if (declared.is_err()) {
        extra.error = Some(declared.unwrap_err());
        return {};
    }
    (void)Use(extra, source);
    (void)Use(extra, output);
    extra.descriptions.push(declared.unwrap());
    return output;
}
} // namespace
namespace
{
static vulkan::SceneRenderTextureSpec MakeTextureDesc(ExtraInfo& extra, ref<str> key) {
    if (auto existing = extra.textures.find(key)) return existing->spec.clone();
    vulkan::SceneRenderTextureSpec desc { .key = String::make(key), .imported = ! IsSpecTex(key) };
    if (desc.imported) {
        if (auto id = extra.render_scene->textureDescId(key)) {
            if (auto record = extra.render_scene->textureDesc(*id)) {
                desc.definition = record->desc.resource.clone();
                desc.source     = Some(resource::TextureDefinitionId { id->index, id->generation });
            }
        }
    } else if (auto id = extra.render_scene->renderTargetDescId(key)) {
        if (auto record = extra.render_scene->renderTargetDesc(*id))
            desc.definition = record->desc.resource.clone();
    } else if (auto definition = extra.scene->TargetResource(key)) {
        desc.definition = definition.unwrap();
    }
    if (extra.transient_texture_families.contains(key))
        desc.allocation_family = Some(String::make(key));
    // Scene-owned color history starts transparent; ordinary undefined reads remain invalid.
    desc.initialize_history_transparent = ! desc.imported && desc.definition.valid();
    return desc;
}

static ref<str> ResolveEffectTarget(const SceneNodeLayer& layer, const SceneEffectTarget& target) {
    if (target.kind == SceneEffectTargetKind::Named && ! target.key.is_empty())
        return target.key.as_str();
    return layer.CompositeTarget();
}

static bool LoadsPreviousAttachment(BlendMode mode) {
    return mode == BlendMode::Translucent || mode == BlendMode::Additive ||
           mode == BlendMode::AlphaToCoverage;
}

static void AddTextureCopy(ExtraInfo& extra, vulkan::SceneRenderTextureSpec in,
                           vulkan::SceneRenderTextureSpec out) {
    auto source = SelectTexture(extra, in);
    auto target = SelectTexture(extra, out);
    (void)AddTextureCopy(extra, source, target);
}

static ContentRef AddTextureCopy(ExtraInfo& extra, ContentRef in,
                                 Option<vulkan::SceneRenderTextureSpec> out_desc = None()) {
    auto source = extra.textures.find(in);
    if (! source) {
        extra.error = Some(fg::Error { fg::ErrorKind::MissingResource, {} });
        return {};
    }
    auto target = out_desc ? out_desc->clone() : source->spec.clone();
    if (! out_desc)
        target.key.push_str(rstd::format("_{}_{}_copy",
                                         in.output() ? in.output()->producer.value : 0,
                                         in.output() ? in.output()->index : 0)
                                .as_str());
    if (! out_desc) {
        auto request      = target.request().clone();
        request.name      = target.key.clone();
        request.source    = None();
        target.definition = resource::TextureResourceRef(rstd::move(request));
        target.source     = None();
    }
    auto initial = SelectTexture(extra, target);
    return AddTextureCopy(extra, in, initial);
}

static ContentRef AddMipFramebufferHistory(ExtraInfo& extra) {
    if (extra.mip_framebuffer_history.is_some()) {
        return *extra.mip_framebuffer_history;
    }

    auto history_desc     = MakeTextureDesc(extra, WE_MIP_MAPPED_FRAME_BUFFER);
    history_desc.imported = false;
    auto history          = SelectTexture(extra, history_desc);
    ImportHistory(extra, history);
    extra.mip_framebuffer_history = Some(history.clone());
    return history;
}

static void StoreMipFramebufferHistory(ExtraInfo& extra, const Option<ContentRef>& final_frame) {
    if (extra.mip_framebuffer_history.is_none()) return;

    auto history_desc     = MakeTextureDesc(extra, WE_MIP_MAPPED_FRAME_BUFFER);
    history_desc.imported = false;
    if (final_frame) {
        auto target = SelectTexture(extra, history_desc);
        (void)AddTextureCopy(extra, final_frame->clone(), target);
        return;
    }
    AddTextureCopy(extra, MakeTextureDesc(extra, SpecTex_Default), rstd::move(history_desc));
}

// A pass that draws only `rect` of its layer's composite, in place: the pixels outside keep what the composite held, and
// the pass reads the composite from `source`, a scratch copy that holds it where the pass reads.
struct MaskedPass {
    ContentRef     source;
    MaskedRect     rect;
    rstd::uint64_t copy_gate {}; // of the copy of what the pass reads into `source` (0 when it was valid already)
    rstd::uint64_t back_gate {}; // of the copy of `rect` back into `source` after the pass, for the next one (0: none)
};

static void AddMaterialTextureReads(SceneMaterial& material, ref<str> pass_output, ExtraInfo& extra,
                                    fg::PassId pass, vulkan::SceneDraw::Desc& pdesc,
                                    bool reuses_previous_output,
                                    const ContentRef* region_source = nullptr) {
    auto snapshots = HashMap<String, ContentRef>::make();
    for (rstd::size_t index = 0; index < material.textures.len().to_primitive(); ++index) {
        if (index >= material.texture_sources.len().to_primitive()) {
            extra.error = Some(fg::Error { fg::ErrorKind::MissingResource, pass });
            return;
        }
        const auto& source  = material.texture_sources[usize(index)];
        const bool  sampled = material.customShader.shader &&
                              ! (**material.customShader.shader).SamplerMember(index).is_empty();
        Option<ContentRef> input;
        ref<str>           binding_key = ""_str;
        if (source.kind == SceneMaterialTextureSourceKind::Empty) {
            pdesc.texture_bindings.push(vulkan::TextureBindingRequest {});
            continue;
        }
        if (source.kind == SceneMaterialTextureSourceKind::UnsupportedSpecial) {
            rstd_error("material '{}' references unsupported scene texture '{}'",
                       material.name,
                       source.key);
            pdesc.texture_bindings.push(vulkan::TextureBindingRequest {});
            continue;
        }
        if (source.kind == SceneMaterialTextureSourceKind::LayerOutput) {
            auto* link = extra.render_scene != nullptr && source.wallpaper_layer >= i32()
                             ? extra.render_scene->linkSource(WallpaperLayerId {
                                   .value = source.wallpaper_layer,
                               })
                             : nullptr;
            if (link == nullptr || source.layer.is_none() || link->scene_node != *source.layer ||
                extra.render_scene->renderTargetDesc(link->render_target) == nullptr) {
                rstd_error("material '{}' has unresolved linked layer {}",
                           material.name,
                           source.wallpaper_layer);
                pdesc.texture_bindings.push(vulkan::TextureBindingRequest {});
                continue;
            }
            binding_key = link->render_target_key.as_str();
        } else {
            binding_key = source.key.as_str();
        }
        if (! sampled) {
            auto metadata = MakeTextureDesc(extra, binding_key);
            pdesc.texture_bindings.push(vulkan::TextureBindingRequest {
                .name    = String::make(binding_key),
                .request = metadata.definition.valid() ? Some(metadata.request().clone())
                                                       : None<vulkan::TextureRequest>(),
            });
            continue;
        }
        if (source.kind == SceneMaterialTextureSourceKind::LayerOutput) {
            input = Some(SelectTexture(extra, MakeTextureDesc(extra, binding_key)));
            // Forward links sample the previous frame; rebinding to the final producer
            // would cycle when that producer also samples the consumer's framebuffer.
            ImportHistory(extra, *input);
        } else {
            auto name = binding_key;
            if (source.kind == SceneMaterialTextureSourceKind::MipMappedFramebuffer) {
                input = Some(AddMipFramebufferHistory(extra));
            } else {
                input = Some(SelectTexture(extra, MakeTextureDesc(extra, binding_key)));
            }
            if (IsSpecTex(name) && ! name.starts_with(WE_MIP_MAPPED_FRAME_BUFFER)) {
                ImportHistory(extra, *input);
            }
        }

        if (binding_key == pass_output && region_source != nullptr) {
            // the copy of the composite the run keeps up to date, read where the pass would read the previous version
            input = Some(region_source->clone());
        } else if (binding_key == pass_output && reuses_previous_output) {
            auto key      = binding_key;
            auto snapshot = snapshots.get(key);
            if (snapshot.is_some()) {
                input = Some<ContentRef>(ContentRef(**snapshot));
            } else {
                ImportHistory(extra, *input);
                input = Some(AddTextureCopy(extra, *input));
                if (extra.last_copy_gate) pdesc.snapshot_copy_gates.push(rstd::uint64_t(extra.last_copy_gate));
                (void)snapshots.insert(String::make(key), input->clone());
            }
        }

        auto sampled_state = extra.textures.find(*input);
        if (! sampled_state) {
            extra.error = Some(fg::Error { fg::ErrorKind::MissingResource, pass });
            return;
        }
        auto sampled_key = sampled_state->spec.key.as_str();
        pdesc.texture_bindings.push(vulkan::TextureBindingRequest {
            .name    = String::make(sampled_key),
            .use     = Some(Use(extra, *input)),
            .request = sampled_state->spec.definition.valid()
                           ? Some(sampled_state->spec.request().clone())
                           : None<vulkan::TextureRequest>(),
        });
    }
}

// A run of objects of one mesh drawn as one instanced draw: the first leads, and the material variant reads
// the objects' matrices from arrays that `source` writes (OWE_SCENE_BATCH).
struct SceneBatchRun {
    Vec<SceneNode*>                    nodes;
    Arc<SceneMaterial>                 variant;
    Option<vrento::UniformSourceOwner> source;
};
static SceneNodeLayer* ToGraphPass(SceneNode* node, ref<str> output, ExtraInfo& extra,
                                   bool                defer_effect = false,
                                   SceneRenderViewKind render_view  = SceneRenderViewKind::Primary,
                                   const SceneBatchRun* batch       = nullptr,
                                   const MaskedPass*    region      = nullptr);

// Masked passes that draw only their mask's region (MaskedRegion.cppm). Each reads the composite from a scratch copy
// that holds just what it reads: its region widened by the shader's read reach. OWE_MASKED_REGIONS=0 draws every pass
// whole. OWE_MASKED_REGIONS_STATS=1 logs each pass's region once and a summary of every graph. A pass whose copy is over
// OWE_MASKED_REGIONS_MAX_PERCENT of the composite (80) is drawn whole. To find where a difference comes from:
// OWE_MASKED_REGIONS_FULL=1 makes every region the whole composite (the frames must then match the whole path bit for
// bit), OWE_MASKED_REGIONS_KINDS=opacity|flow keeps only the passes of that kind of mask, and OWE_MASKED_REGIONS_ONLY=<n>
// only the n-th pass of a graph; OWE_MASKED_REGIONS_MAX_SHIFT is explained at the field.
struct MaskedConfig {
    bool   enabled { true };
    bool   stats { false };
    double max_fraction { 0.8 };
    // OWE_MASKED_REGIONS_MAX_SHIFT=<n>: the shift of a pass's neutral flow (in 1 / 10000 texel) that still lets it be
    // drawn by region
    float shift_limit { kNegligibleShiftTexels };
    // a check of the plumbing alone: every region is the whole composite (and never too big), so the frames must match
    // the whole-image path bit for bit
    bool full { false };
    // OWE_MASKED_REGIONS_KINDS=opacity or flow: only the passes of masks of that kind (to tell which kind a difference
    // comes from)
    Option<MaskKind> only_kind;
    // OWE_MASKED_REGIONS_ONLY=<n>: only the n-th (from 0) pass that could draw its region in a graph
    Option<usize> only_index;
};

static const MaskedConfig& MaskedRegionConfig() {
    static const MaskedConfig config = [] {
        MaskedConfig result;
        if (const char* value = std::getenv("OWE_MASKED_REGIONS"); value != nullptr)
            result.enabled = value[0] != '0';
        if (const char* value = std::getenv("OWE_MASKED_REGIONS_STATS"); value != nullptr)
            result.stats = value[0] != '0';
        if (const char* value = std::getenv("OWE_MASKED_REGIONS_MAX_SHIFT"); value != nullptr && value[0] != '\0')
            result.shift_limit = static_cast<float>(std::atoi(value)) / 10000.0f;
        if (const char* value = std::getenv("OWE_MASKED_REGIONS_FULL"); value != nullptr)
            result.full = value[0] != '0';
        if (const char* value = std::getenv("OWE_MASKED_REGIONS_KINDS"); value != nullptr) {
            if (value[0] == 'o') result.only_kind = Some(MaskKind::Opacity);
            if (value[0] == 'f') result.only_kind = Some(MaskKind::Flow);
        }
        if (const char* value = std::getenv("OWE_MASKED_REGIONS_ONLY"); value != nullptr && value[0] != '\0')
            result.only_index = Some(usize(static_cast<rstd::size_t>(std::atoi(value))));
        if (const char* value = std::getenv("OWE_MASKED_REGIONS_MAX_PERCENT"); value != nullptr) {
            const int percent = std::atoi(value);
            if (percent > 0) result.max_fraction = static_cast<double>(percent) / 100.0;
        }
        return result;
    }();
    return config;
}

// The part of the layer composite (`width` x `height`) a masked pass changes, read from the decoded texels of its
// masks once and kept on the pass. Not usable when a mask is anything but a plain still image.
static const MaskedRegionState& MaskedRegionOf(ExtraInfo& extra, SceneImageEffectNode& pass,
                                               const MaskedPassPlan& plan, rstd::int32_t width,
                                               rstd::int32_t height) {
    auto& state = pass.masked_region;
    if (state.computed && state.width == width && state.height == height) return state;
    const bool reported = state.reported;
    state               = MaskedRegionState {};
    state.reported      = reported;
    state.computed = true;
    state.width    = width;
    state.height   = height;
    auto* mesh     = pass.sceneNode->Mesh();
    auto* material = mesh != nullptr ? mesh->Material() : nullptr;
    if (material == nullptr) return state;
    extra.scene->ResolveMaterialTextureSources(*material);

    auto rect_of = [&](const MaskedInput& input, float reach) -> Option<MaskedRect> {
        const usize slot { static_cast<rstd::size_t>(input.slot) };
        if (slot >= material->textures.len() || slot >= material->texture_sources.len() ||
            slot >= material->texture_metadata.len())
            return None();
        const auto& name     = material->textures[slot];
        const auto& source   = material->texture_sources[slot];
        const auto& metadata = material->texture_metadata[slot];
        if (name.is_empty() || IsSpecTex(name.as_str()) ||
            source.kind != SceneMaterialTextureSourceKind::Imported || ! metadata.has_extent)
            return None();
        auto parsed = extra.image_source->Parse(name.as_str());
        if (parsed.is_err()) return None();
        auto image = rstd::move(parsed).unwrap();
        if (image->header.type == ImageType::VIDEO || image->header.isSprite) return None();
        rstd::int32_t channels {};
        switch (image->header.format) {
        case TextureFormat::R8: channels = 1; break;
        case TextureFormat::RG8: channels = 2; break;
        case TextureFormat::RGBA8: channels = 4; break;
        default: return None();
        }
        if (image->content->slots.is_empty()) return None();
        const auto& level0 = image->content->slots[usize()];
        if (level0.mipmaps.is_empty()) return None();
        const auto& texels = level0.mipmaps[usize()];
        if (! texels.data || texels.width <= 0 || texels.height <= 0) return None();
        const rstd::int32_t w = texels.width, h = texels.height;
        // all the bytes must be there: a short level is not scanned
        const auto bytes = static_cast<long long>(texels.size.to_primitive());
        if (bytes > 0 && bytes < static_cast<long long>(w) * h * channels) return None();
        const auto active = ScanMask({ texels.data.get(), w, h, channels }, input.kind, input.tolerance);
        MaskMapping map;
        map.data_w   = w;
        map.data_h   = h;
        map.tex_w    = metadata.source_extent[usize(0)];
        map.tex_h    = metadata.source_extent[usize(1)];
        map.image_w  = metadata.sample_extent[usize(0)];
        map.image_h  = metadata.sample_extent[usize(1)];
        map.repeat_x = image->header.sample.wrapS != TextureWrap::CLAMP_TO_EDGE;
        map.repeat_y = image->header.sample.wrapT != TextureWrap::CLAMP_TO_EDGE;
        return Some(MaskToComposite(active, map, width, height, reach));
    };
    auto first = rect_of(plan.first, 0.0f);
    if (first.is_none()) return state;
    MaskedRect rect = *first;
    if (plan.second.is_some()) {
        auto second = rect_of(*plan.second, plan.reach);
        if (second.is_none()) return state;
        rect = IntersectRects(rect, *second);
    }
    state.usable = true;
    state.rect   = rect;
    return state;
}

static ref<str> MaskedEffectName(MaskedEffect effect) {
    switch (effect) {
    case MaskedEffect::WaterWaves: return "waterwaves"_str;
    case MaskedEffect::WaterFlow: return "waterflow"_str;
    case MaskedEffect::Shake: return "shake"_str;
    case MaskedEffect::Iris: return "iris"_str;
    case MaskedEffect::Pulse: return "pulse"_str;
    case MaskedEffect::Nitro: return "nitro"_str;
    case MaskedEffect::Fire: return "fire"_str;
    }
    return ""_str;
}

static String PercentText(double fraction) {
    const long long basis = static_cast<long long>(fraction * 10000.0 + 0.5);
    return rstd::format("{}.{}{}%", basis / 100, (basis % 100) / 10, basis % 10);
}

// What happens to each pass of a layer's chain, by its position in the resolved effects.
struct MaskedChain {
    Vec<bool>       candidate; // could be drawn by region
    Vec<bool>       region;    // drawn by region
    Vec<bool>       skip;   // changes nothing
    Vec<MaskedRect> rects;  // the pixels it draws
    Vec<MaskedRect> reads;  // the pixels it reads: the scratch copy has to hold them
    Vec<bool>       follow; // a region pass comes after it before anything else writes the composite
    rstd::int32_t   width {}, height {};
    usize           region_passes {}, skipped_passes {};
    double          draw_fraction {}, copy_fraction {};
    bool            empty() const { return region.is_empty(); }
};

static MaskedChain PlanMaskedChain(SceneNodeLayer* effs, ExtraInfo& extra) {
    MaskedChain chain;
    const auto& config = MaskedRegionConfig();
    if (! config.enabled) return chain;
    bool any {};
    for (auto* eff : effs->ResolvedEffects())
        if (eff != nullptr)
            for (auto& n : eff->Nodes()) any |= n->masked.is_some();
    if (! any) return chain;

    // the composite is an ordinary layer target: drawn into whole each pass, at its authored size, one sample
    const auto composite = effs->CompositeTarget();
    auto       composite_target = extra.scene->RenderTarget(composite);
    const SceneRenderTarget* target = composite_target.is_some() ? &**composite_target : nullptr;
    const rstd::int32_t width  = target != nullptr ? target->width.to_primitive() : 0;
    const rstd::int32_t height = target != nullptr ? target->height.to_primitive() : 0;
    const bool          plain_target =
        target != nullptr && width > 0 && height > 0 && target->force_clear &&
        ! target->preserve_on_write && ! target->bind.enable && ! target->withDepth &&
        target->sample_count == 1u && target->kind == SceneRenderTargetKind::Color &&
        (target->physical_width == i32() || target->physical_width == target->width) &&
        (target->physical_height == i32() || target->physical_height == target->height);
    if (! plain_target) return chain;
    chain.width  = width;
    chain.height = height;
    const double area = static_cast<double>(width) * height;

    // the source draw (or an earlier pass) has written the composite: a masked pass is never its first writer
    bool written {};
    if (auto selected = extra.selected.get(composite); selected.is_some())
        written = ! (**selected).initial();

    Vec<bool> writes_composite; // the pass writes the composite (and is not skipped)
    for (auto* eff : effs->ResolvedEffects()) {
        if (eff == nullptr) continue;
        // an effect of one pass without copy commands
        const bool single = eff->Nodes().len() == usize(1) && eff->commands.is_empty();
        for (auto& n : eff->Nodes()) {
            chain.candidate.push(false);
            chain.region.push(false);
            chain.skip.push(false);
            chain.rects.push(MaskedRect {});
            chain.reads.push(MaskedRect {});
            chain.follow.push(false);
            writes_composite.push(false);
            const usize position = chain.region.len() - usize(1);
            auto       resolved = effs->ResolvedTarget(*n);
            const auto output   = ResolveEffectTarget(*effs, resolved);
            SceneNode* node     = n->sceneNode.as_ptr();
            auto*      mesh     = node->Mesh();
            auto*      material = mesh != nullptr ? mesh->Material() : nullptr;
            const bool shift_negligible =
                n->masked.is_none() ||
                MaskedShiftNegligible(n->masked->neutral_shift, width, height, config.shift_limit);
            if (single && written && n->masked.is_some() && ! shift_negligible &&
                config.stats && ! n->masked_region.reported) {
                n->masked_region.reported = true;
                rstd_error("masked region: {} '{}' on {} {}x{}: a neutral flow shifts by {} / 10000 texel: whole",
                           MaskedEffectName(n->masked->effect),
                           eff->name,
                           composite,
                           width,
                           height,
                           static_cast<long long>(n->masked->neutral_shift *
                                                  static_cast<float>(width > height ? width : height) *
                                                  10000.0f));
            }
            if (single && written && n->masked.is_some() && output == composite &&
                (config.only_kind.is_none() || n->masked->first.kind == *config.only_kind) &&
                shift_negligible && material != nullptr && mesh->Submeshes().len() == usize(1) &&
                mesh->MaterialSlots().len() == usize(1) && ! material->textures.is_empty() &&
                material->textures[usize()].as_str() == composite &&
                material->Pipeline().blend_mode == BlendMode::Normal &&
                ! (material->Pipeline().alpha_write.is_some() &&
                   ! *material->Pipeline().alpha_write) &&
                ! node->Camera().is_empty() && ! node->Camera().starts_with("global"_str)) {
                MaskedRegionState state = MaskedRegionOf(extra, *n, *n->masked, width, height);
                if (state.usable && config.full) state.rect = { 0, 0, width, height };
                if (state.usable) {
                    const auto   read     = ReadRect(state.rect, n->masked->read_reach, width, height);
                    const double drawn    = static_cast<double>(state.rect.area()) / area;
                    const double copied   = static_cast<double>(read.area()) / area;
                    if (config.stats && ! n->masked_region.reported) {
                        n->masked_region.reported = true;
                        rstd_error("masked region: {} '{}' on {} {}x{} rect ({},{})-({},{}) = {} of the composite, copy {}",
                                   MaskedEffectName(n->masked->effect),
                                   eff->name,
                                   composite,
                                   width,
                                   height,
                                   state.rect.x0,
                                   state.rect.y0,
                                   state.rect.x1,
                                   state.rect.y1,
                                   PercentText(drawn),
                                   PercentText(copied));
                    }
                    chain.rects[position] = state.rect;
                    chain.reads[position] = read;
                    if (state.rect.empty()) {
                        chain.skip[position] = true;
                        ++chain.skipped_passes;
                    } else {
                        chain.candidate[position] = true;
                    }
                } else if (config.stats && ! n->masked_region.reported) {
                    n->masked_region.reported = true;
                    rstd_error("masked region: {} '{}' on {} has masks that cannot be read: whole",
                               MaskedEffectName(n->masked->effect),
                               eff->name,
                               composite);
                }
            }
            if (output == composite) {
                written = true;
                writes_composite[position] = ! chain.skip[position];
            }
        }
    }
    // The candidates in a row (a pass that cannot be drawn by region and writes the composite ends the row) share the
    // scratch copy: one that reads what an earlier one copied costs no copy. A row is drawn by region when its copies
    // average at most the limit; otherwise each candidate on its own when its copy is.
    auto copy_share = [&](const MaskedRect& read) { return static_cast<double>(read.area()) / area; };
    usize start {};
    while (start < chain.candidate.len()) {
        if (! chain.candidate[start]) {
            ++start;
            continue;
        }
        usize end = start;
        Vec<usize> row;
        for (usize j = start; j < chain.candidate.len(); ++j) {
            if (chain.skip[j]) continue;
            if (! chain.candidate[j]) {
                if (writes_composite[j]) break;
                continue;
            }
            row.push(usize(j));
            end = j;
        }
        MaskedScratch scratch;
        double        copies {};
        for (usize k {}; k < row.len(); ++k)
            if (scratch.NeedsCopy(chain.reads[row[k]])) copies += copy_share(chain.reads[row[k]]);
        const bool shared =
            config.full || copies / static_cast<double>(row.len().to_primitive()) <= config.max_fraction;
        for (usize k {}; k < row.len(); ++k) {
            const usize j = row[k];
            if (shared || copy_share(chain.reads[j]) <= config.max_fraction) {
                if (config.only_index.is_none() || extra.masked_candidates++ == *config.only_index) {
                    chain.region[j] = true;
                    ++chain.region_passes;
                    chain.draw_fraction += copy_share(chain.rects[j]);
                    chain.copy_fraction += copy_share(chain.reads[j]);
                }
            }
        }
        start = end + usize(1);
    }
    Vec<bool> writes;
    for (usize i {}; i < writes_composite.len(); ++i)
        writes.push(writes_composite[i] && ! chain.region[i]);
    // does a region pass follow, with nothing else writing the composite in between: then the scratch copy is kept up
    // to date with what the pass writes
    for (usize i {}; i < chain.region.len(); ++i) {
        for (usize j = i + usize(1); j < chain.region.len(); ++j) {
            if (chain.skip[j]) continue;
            if (chain.region[j]) chain.follow[i] = true;
            if (chain.region[j] || writes[j]) break;
        }
    }
    return chain;
}

static void LoadGraphEffects(SceneNodeLayer* effs, ExtraInfo& extra) {
    auto chain = PlanMaskedChain(effs, extra);
    // the scratch copy of the composite the region passes read, and where it equals the composite
    Option<ContentRef> scratch;
    MaskedScratch      valid;
    usize              position {};
    for (auto* eff : effs->ResolvedEffects()) {
        if (eff == nullptr) continue;
        usize command_index {};
        int   nodePos = 0;
        for (auto& n : eff->Nodes()) {
            if (command_index < eff->commands.len() &&
                nodePos == eff->commands[command_index].afterpos.to_primitive()) {
                const auto& command = eff->commands[command_index];
                auto        source  = ResolveEffectTarget(*effs, command.src);
                auto        target  = ResolveEffectTarget(*effs, command.dst);
                AddTextureCopy(
                    extra, MakeTextureDesc(extra, source), MakeTextureDesc(extra, target));
                if (target == effs->CompositeTarget()) valid.Invalidate();
                ++command_index;
            }
            auto target = effs->ResolvedTarget(*n);
            if (! chain.empty() && chain.skip[position]) {
                // its mask is neutral everywhere: it would write its input unchanged
            } else if (! chain.empty() && chain.region[position]) {
                const auto composite = effs->CompositeTarget();
                const auto w         = static_cast<float>(chain.width);
                const auto h         = static_cast<float>(chain.height);
                auto       rect_gate = [&](const MaskedRect& rect) {
                    const auto gate = vrento::vulkan::copy_gate_allocate();
                    vrento::vulkan::copy_gate_rect(gate,
                                                   static_cast<float>(rect.x0) / w,
                                                   static_cast<float>(rect.y0) / h,
                                                   static_cast<float>(rect.x1) / w,
                                                   static_cast<float>(rect.y1) / h);
                    return gate;
                };
                MaskedPass pass { ContentRef {}, chain.rects[position], 0, 0 };
                // only what the pass reads is copied (and only when the scratch copy does not hold it yet)
                if (valid.NeedsCopy(chain.reads[position])) {
                    auto latest = SelectTexture(extra, MakeTextureDesc(extra, composite));
                    if (scratch.is_none()) {
                        scratch        = Some(AddTextureCopy(extra, rstd::move(latest)));
                        pass.copy_gate = extra.last_copy_gate;
                        vrento::vulkan::copy_gate_rect(
                            pass.copy_gate,
                            static_cast<float>(chain.reads[position].x0) / w,
                            static_cast<float>(chain.reads[position].y0) / h,
                            static_cast<float>(chain.reads[position].x1) / w,
                            static_cast<float>(chain.reads[position].y1) / h);
                    } else {
                        pass.copy_gate = rect_gate(chain.reads[position]);
                        scratch        = Some(AddTextureRegionCopy(
                            extra, rstd::move(latest), scratch->clone(), pass.copy_gate));
                    }
                }
                pass.source = scratch->clone();
                // what the pass writes is copied back for the region pass that follows
                if (chain.follow[position]) pass.back_gate = rect_gate(chain.rects[position]);
                ToGraphPass(n->sceneNode.as_ptr(),
                            composite,
                            extra,
                            false,
                            SceneRenderViewKind::Primary,
                            nullptr,
                            &pass);
                if (pass.back_gate)
                    scratch = Some(AddTextureRegionCopy(
                        extra,
                        SelectTexture(extra, MakeTextureDesc(extra, composite)),
                        scratch->clone(),
                        pass.back_gate));
            } else {
                // a whole pass over the composite: the scratch copy is stale
                if (ResolveEffectTarget(*effs, target) == effs->CompositeTarget()) valid.Invalidate();
                ToGraphPass(n->sceneNode.as_ptr(), ResolveEffectTarget(*effs, target), extra);
            }
            nodePos++;
            position++;
        }
    }
    if (! chain.empty() && MaskedRegionConfig().stats)
        rstd_error("masked regions: {} passes drawn by region ({} drawn and {} copied of the composite each on average), {} skipped",
                   chain.region_passes,
                   PercentText(chain.region_passes > usize()
                                   ? chain.draw_fraction /
                                         static_cast<double>(chain.region_passes.to_primitive())
                                   : 0.0),
                   PercentText(chain.region_passes > usize()
                                   ? chain.copy_fraction /
                                         static_cast<double>(chain.region_passes.to_primitive())
                                   : 0.0),
                   chain.skipped_passes);
}

static SceneNodeLayer* ToGraphPass(SceneNode* node, ref<str> output, ExtraInfo& extra,
                                   bool defer_effect, SceneRenderViewKind render_view,
                                   const SceneBatchRun* batch, const MaskedPass* region) {
    auto& scene = *extra.scene;

    if (node->Mesh() == nullptr) return nullptr;
    auto* mesh = node->Mesh();
    if (mesh->Submeshes().is_empty()) return nullptr;
    const auto& slots = mesh->MaterialSlots();

    SceneNodeLayer* imgeff = nullptr;
    if (node->HasLayer()) {
        auto*      effect       = node->Layer().as_ptr().as_raw_ptr();
        const bool intermediate = effect->RequiresIntermediateTarget();
        effect->ConfigureSourceDraw(intermediate);
        if (intermediate) {
            imgeff = effect;
            imgeff->ResolveEffect(*scene.DefaultEffectMesh(), "effect"_str);
            output = imgeff->CompositeTarget();
            (void)extra.transient_texture_families.insert(String::make(output));
        }
    }
    if (imgeff != nullptr) {
        for (auto& prefill : imgeff->PrefillNodes()) {
            auto prefill_output = ResolveEffectTarget(*imgeff, prefill.output);
            ToGraphPass(prefill.sceneNode.as_ptr(), prefill_output, extra);
        }
    }

    const bool draw_source = imgeff == nullptr || imgeff->RequiresSourceDraw();
    for (rstd::size_t smi = 0; draw_source && smi < mesh->Submeshes().len().to_primitive(); smi++) {
        const auto& submesh       = mesh->Submeshes()[usize(smi)];
        const auto  material_slot = submesh.material_slot.to_primitive();
        if (material_slot >= slots.len().to_primitive() || ! slots[usize(material_slot)]) continue;
        SceneMaterial* material = slots[usize(material_slot)].as_ptr().as_raw_ptr();
        scene.ResolveMaterialTextureSources(*material);
        Option<Arc<SceneMaterial>> material_override;
        if (imgeff != nullptr && submesh.output_override.is_empty() && ! submesh.preserve_output) {
            auto source_blend = imgeff->IntermediateSourceBlend();
            if (source_blend.is_some()) {
                material_override = Some(Arc<SceneMaterial>::make(*material));
                (*material_override)->SetBlendMode(*source_blend);
            }
        }
        if (batch != nullptr) material_override = Some(batch->variant.clone());
        auto pass_name = material->name.as_str();
        // Per-submesh output override (clipping-mask submeshes write into a
        // shared RT that the main puppet pass samples via g_Texture8).
        ref<str> pass_output =
            submesh.output_override.is_empty() ? output : submesh.output_override.as_str();

        EmitDraw(
            extra,
            pass_name,
            [material,
             node,
             smi,
             pass_output,
             material_override = material_override.clone(),
             // a masked pass keeps what the composite held outside its rectangle
             preserve_output = submesh.preserve_output || region != nullptr,
             render_view,
             batch,
             region,
             &scene,
             &extra](fg::PassId pass, vulkan::SceneDraw::Input& input) {
                auto& pdesc                     = input.description;
                input.updates.node              = Some(mut_ref<SceneNode>::from_raw_parts(node));
                if (batch != nullptr) {
                    input.updates.batch_nodes  = batch->nodes.clone();
                    input.updates.batch_source = batch->source.clone();
                    pdesc.instance_count       = u32(batch->nodes.len().to_primitive());
                }
                pdesc.submesh_index             = u32(static_cast<rstd::uint32_t>(smi));
                pdesc.graph_pass_index          = usize(pass.value);
                pdesc.render_view               = render_view;
                input.updates.material_override = material_override.clone();
                if (auto node_id = scene.ResourceIndex().nodeId(*node)) {
                    if (auto draw_item = scene.ResourceIndex().drawItemFor(
                            *node_id, u32(static_cast<rstd::uint32_t>(smi)))) {
                        pdesc.draw_item = *draw_item;
                        if (extra.render_scene != nullptr) {
                            if (auto render_item = extra.render_scene->renderItemFor(*draw_item)) {
                                pdesc.render_item = *render_item;
                            }
                        }
                    }
                }
                auto pass_output_s = pass_output;
                auto output_rt     = scene.RenderTarget(pass_output_s);
                if (! output_rt) {
                    extra.error = Some(fg::Error { fg::ErrorKind::MissingResource, pass });
                    return;
                }
                const auto& output_target = **output_rt;
                const auto* pass_material =
                    material_override ? material_override->as_ptr().as_raw_ptr() : material;
                const bool reuses_previous_output =
                    ! (output_target.force_clear && ! preserve_output) &&
                    (output_target.preserve_on_write || preserve_output ||
                     LoadsPreviousAttachment(pass_material->Pipeline().blend_mode));

                pdesc.output = rstd::into(pass_output_s);
                AddMaterialTextureReads(*material,
                                        pass_output,
                                        extra,
                                        pass,
                                        pdesc,
                                        reuses_previous_output,
                                        region != nullptr ? &region->source : nullptr);
                if (region != nullptr) {
                    pdesc.scissors.push(VkRect2D {
                        .offset = { region->rect.x0, region->rect.y0 },
                        .extent = { static_cast<rstd::uint32_t>(region->rect.x1 - region->rect.x0),
                                    static_cast<rstd::uint32_t>(region->rect.y1 - region->rect.y0) },
                    });
                    // the copy of the rectangle back has nothing to copy when the pass draws nothing
                    if (region->copy_gate) pdesc.snapshot_copy_gates.push(rstd::uint64_t(region->copy_gate));
                    if (region->back_gate) pdesc.snapshot_copy_gates.push(rstd::uint64_t(region->back_gate));
                }
                // the node computes which part of the screen its snapshot is read at (a particle's footprint)
                node->SnapshotGates().clear();
                if (pass_output == SpecTex_Default)
                    for (auto gate : pdesc.snapshot_copy_gates) node->SnapshotGates().push(rstd::uint64_t(gate));

                auto output_node =
                    Remember(extra,
                             extra.textures.output(
                                 extra.graph,
                                 pass,
                                 SelectTexture(extra, MakeTextureDesc(extra, pass_output_s))));
                auto output_state = extra.textures.find(output_node);
                if (! output_state) {
                    extra.error = Some(fg::Error { fg::ErrorKind::MissingResource, pass });
                    return;
                }
                const bool first_output_write = output_node.first_output();
                if (! first_output_write && reuses_previous_output) {
                    Remember(extra, extra.textures.reuse_storage(extra.graph, output_node));
                }
                pdesc.output_use     = Some(Use(extra, output_node));
                pdesc.output_request = output_state->spec.definition.valid()
                                           ? Some(output_state->spec.request().clone())
                                           : None<vulkan::TextureRequest>();
                pdesc.samples        = vulkan::TextureSampleCount(output_target.sample_count);
                if (pdesc.samples != VK_SAMPLE_COUNT_1_BIT) {
                    auto twin_name = vulkan::MsaaTwinName(pdesc.output.as_str(), pdesc.samples);
                    pdesc.output_msaa_request = Some(vulkan::MakeMsaaTextureRequest(
                        twin_name.as_str(), output_target, pdesc.samples));
                    auto msaa_node            = Remember(
                        extra,
                        extra.textures.output(
                            extra.graph,
                            pass,
                            SelectTexture(
                                extra,
                                vulkan::SceneRenderTextureSpec {
                                    .key      = twin_name.clone(),
                                    .imported = false,
                                    .definition =
                                        extra.scene
                                            ->TargetResource(
                                                pdesc.output.as_str(),
                                                resource::TextureRequestKind::RenderTargetMsaa,
                                                u32(static_cast<unsigned>(pdesc.samples)))
                                            .unwrap(),
                                })));
                    auto msaa_state = extra.textures.find(msaa_node);
                    if (msaa_state) pdesc.output_msaa_use = Some(Use(extra, msaa_node));
                    PublishTexture(extra, msaa_node);
                }
                pdesc.transparent_clear = first_output_write && output_target.clear_on_first_write;
                pdesc.clear_output =
                    ! preserve_output &&
                    ((first_output_write && output_target.bind.screen) || pdesc.transparent_clear);
                pdesc.preserve_output      = ! output_node.first_output() &&
                                             (output_target.preserve_on_write || preserve_output);
                const bool uses_depth      = output_target.withDepth &&
                                             vulkan::UsesDepthAttachment(pass_material->Pipeline());
                pdesc.has_depth_attachment = uses_depth;
                if (uses_depth) {
                    auto depth_name = rstd::format("{}::depth", pass_output_s);
                    pdesc.depth_request =
                        Some(vulkan::MakeDepthTextureRequest(depth_name.as_str(), output_target));
                    auto depth_node = Remember(
                        extra,
                        extra.textures.output(
                            extra.graph,
                            pass,
                            SelectTexture(
                                extra,
                                vulkan::SceneRenderTextureSpec {
                                    .key      = depth_name.clone(),
                                    .imported = false,
                                    .definition =
                                        extra.scene
                                            ->TargetResource(
                                                pass_output_s,
                                                resource::TextureRequestKind::DepthAttachment,
                                                u32(output_target.sample_count))
                                            .unwrap(),
                                })));
                    auto depth_state = extra.textures.find(depth_node);
                    if (depth_state) pdesc.depth_use = Some(Use(extra, depth_node));
                    PublishTexture(extra, depth_node);
                }
                pdesc.clear_depth =
                    uses_depth && (pdesc.clear_output || output_target.force_clear ||
                                   ! extra.depth_initialized_outputs.contains(pass_output_s));
                if (uses_depth) {
                    (void)extra.depth_initialized_outputs.insert(String::make(pass_output_s));
                } else if (pdesc.clear_output || output_target.force_clear) {
                    (void)extra.depth_initialized_outputs.remove(pass_output_s);
                }
                PublishTexture(extra, output_node);
            });
    }

    if (! defer_effect && imgeff != nullptr && imgeff->HasRenderEffects())
        LoadGraphEffects(imgeff, extra);
    return imgeff;
}

// Bottom-up collect: identify SceneNode subtrees whose every node can be
// elided without losing a link source. Visibility-hidden ancestors also hide
// anonymous/generated descendants such as particle children, so the skip set
// is keyed by node pointer instead of WE layer id.
static bool CollectEmitSkipSubtrees(SceneNode* node, Scene& scene, const BTreeSet<i32>& linked_ids,
                                    HashSet<const SceneNode*>& out_skip,
                                    bool                       visibility_hidden_ancestor = false) {
    const auto wallpaper   = node->WallpaperIdentity();
    const auto link_source = scene.ResolveLayerLinkSource(*node);
    const i32 layer_id = link_source.is_some() ? link_source->value
                                               : (wallpaper.is_some() ? wallpaper->value : i32(-1));
    const bool linked  = link_source.is_some() && linked_ids.contains(link_source->value);
    const bool visibility_hidden_self =
        (! node->Visible() || (layer_id >= i32() && scene.IsLayerVisibilityElidable(
                                                        WallpaperLayerId { .value = layer_id }))) &&
        ! linked;
    const bool visibility_hidden =
        linked ? false : visibility_hidden_ancestor || visibility_hidden_self;

    bool all_children_skippable = true;
    for (auto& c : node->GetChildren()) {
        if (! CollectEmitSkipSubtrees(c.as_ptr(), scene, linked_ids, out_skip, visibility_hidden))
            all_children_skippable = false;
    }
    const bool self_skippable =
        ! linked &&
        (visibility_hidden ||
         (layer_id >= i32() && scene.IsLayerElidable(WallpaperLayerId { .value = layer_id })));
    if (self_skippable && all_children_skippable) {
        (void)out_skip.insert(node);
        return true;
    }
    return false;
}

static bool ShouldSkipNoRuntimeEffect(SceneNode* node, Scene& scene) {
    (void)scene;
    if (node == nullptr || ! node->HasLayer()) return false;
    const auto& effect_layer = node->Layer();
    return effect_layer && effect_layer->SkipWhenNoRuntimeEffect() &&
           ! effect_layer->PublishesOutput() && effect_layer->EffectCount() > usize() &&
           ! effect_layer->HasRuntimeVisibleEffect();
}

static bool HasExternalRenderTargetRead(const SceneMaterial& material, ref<str> local_target) {
    for (const auto& texture : material.textures) {
        auto name = texture.as_str();
        if (! IsLocalSceneMaterialTextureDependency(ClassifySceneMaterialTexture(name)) &&
            name != local_target)
            return true;
    }
    return false;
}

static Option<bool> DepthDrawKind(SceneNode& node, Scene& scene) {
    auto* mesh = node.Mesh();
    if (mesh == nullptr || mesh->Submeshes().is_empty()) return None();
    if (! node.HasLayer() && ! node.Camera().is_empty()) return None();
    if (node.Perspective()) {
        auto active = scene.ActiveCamera();
        auto global = scene.Camera("global_perspective"_str);
        if (active.is_none() || global.is_none() ||
            (*active).as_raw_ptr() != (*global).as_raw_ptr())
            return None();
    }
    Option<bool> writes_depth;
    for (const auto& submesh : mesh->Submeshes()) {
        if (! submesh.output_override.is_empty() || submesh.preserve_output) return None();
        auto slot = rstd::as_cast<usize>(submesh.material_slot);
        if (slot >= mesh->MaterialSlots().len() || ! mesh->MaterialSlots()[slot]) return None();
        const auto& material = *mesh->MaterialSlots()[slot];
        if (! material.Pipeline().depth_test || HasExternalRenderTargetRead(material, ""_str))
            return None();
        const bool writes = material.Pipeline().depth_write;
        const auto blend  = material.Pipeline().blend_mode;
        if ((writes && (blend == BlendMode::Translucent || blend == BlendMode::Additive)) ||
            (! writes && ! LoadsPreviousAttachment(blend)))
            return None();
        if (writes_depth.is_some() && *writes_depth != writes) return None();
        writes_depth = Some<bool>(writes);
    }
    if (node.HasLayer()) {
        auto& layer = *node.Layer();
        if (layer.PublishesOutput() || ! layer.PrefillNodes().is_empty() ||
            ! layer.FinalCamera().is_empty() || layer.FinalTarget() != SpecTex_Default ||
            ! layer.FinalDepthTest() || layer.FinalDepthWrite() != *writes_depth ||
            (layer.FinalDepthWrite() && (layer.FinalBlend() == BlendMode::Translucent ||
                                         layer.FinalBlend() == BlendMode::Additive)) ||
            (! layer.FinalDepthWrite() && ! LoadsPreviousAttachment(layer.FinalBlend())))
            return None();
        layer.ResolveEffect(*scene.DefaultEffectMesh(), "effect"_str);
        for (auto* effect : layer.ResolvedEffects()) {
            if (effect == nullptr || ! effect->commands.is_empty()) return None();
            for (const auto& entry : effect->Nodes()) {
                auto target = layer.ResolvedTarget(*entry);
                auto output = ResolveEffectTarget(layer, target);
                if (output != layer.CompositeTarget() && output != SpecTex_Default) return None();
                auto* effect_mesh = entry->sceneNode->Mesh();
                if (effect_mesh == nullptr) return None();
                for (const auto& material : effect_mesh->MaterialSlots()) {
                    if (material && HasExternalRenderTargetRead(*material, layer.CompositeTarget()))
                        return None();
                }
            }
        }
    }
    return writes_depth;
}

// What decides whether two shadow casters can share a draw: the geometry the draw reads (so the
// first one's buffers serve the others), and the shader it runs. Both are cloned for every object a
// script creates, so they are told apart by content, not by identity.
u64 ShadowGeometryKey(const SceneMesh& mesh, u32 submesh_index) {
    DefaultHasher seed;
    const auto&   submeshes = mesh.Submeshes();
    if (submesh_index.to_primitive() >= submeshes.len().to_primitive()) return u64();
    const auto& submesh = submeshes[usize(submesh_index.to_primitive())];
    hash_into(mesh.Primitive() == MeshPrimitive::TRIANGLE, seed);
    hash_into(submesh.vertex_arrays.len().to_primitive(), seed);
    for (const auto& array : submesh.vertex_arrays) {
        hash_into(array.DataSize().to_primitive(), seed);
        hash_into(array.OneSize().to_primitive(), seed);
        for (usize i {}; i < array.DataSize(); ++i) {
            rstd::uint32_t bits;
            __builtin_memcpy(&bits, array.Data() + i.to_primitive(), sizeof(bits));
            hash_into(bits, seed);
        }
        for (const auto& attribute : array.Attributes()) {
            hash_into(attribute.name.as_str(), seed);
            hash_into(rstd::as_cast<u32>(attribute.type).to_primitive(), seed);
        }
    }
    hash_into(submesh.index_arrays.len().to_primitive(), seed);
    for (const auto& array : submesh.index_arrays) {
        hash_into(array.DataCount().to_primitive(), seed);
        for (usize i {}; i < array.DataCount(); ++i) hash_into(array.Data()[i.to_primitive()], seed);
    }
    hash_into(submesh.draw_ranges.len().to_primitive(), seed);
    for (const auto& range : submesh.draw_ranges) {
        hash_into(range.index_count.to_primitive(), seed);
        hash_into(range.first_index.to_primitive(), seed);
    }
    hash_into(submesh.draw_range_order.is_some(), seed);
    return u64(seed.finish());
}

u64 ShadowShaderKey(const SceneMaterial& material) {
    DefaultHasher seed;
    if (! material.customShader.shader) return u64();
    const auto& shader = **material.customShader.shader;
    hash_into(shader.name.as_str(), seed);
    for (const auto& code : shader.codes) hash_into(SceneShaderStageCodeHash(code), seed);
    return u64(seed.finish());
}

// What decides whether two scene objects can share an instanced draw: one submesh, a material with an
// object batch variant, the same geometry and shader content, textures, pipeline state and constants, no
// animated values, and the same camera.
// 0 when two objects can share an instanced draw, else why not (for OWE_SCENE_BATCH_STATS)
static int SceneBatchMismatch(SceneNode& a, SceneNode& b) {
    auto* ma = a.Mesh();
    auto* mb = b.Mesh();
    if (ma == nullptr || mb == nullptr || ma->Submeshes().len() != usize(1) ||
        mb->Submeshes().len() != usize(1) || a.HasLayer() || b.HasLayer())
        return 1;
    auto slot = [](SceneMesh& mesh) -> SceneMaterial* {
        const auto s = rstd::as_cast<usize>(mesh.Submeshes()[usize()].material_slot);
        if (s >= mesh.MaterialSlots().len() || ! mesh.MaterialSlots()[s]) return nullptr;
        return mesh.MaterialSlots()[s].as_ptr().as_raw_ptr();
    };
    auto* xa = slot(*ma);
    auto* xb = slot(*mb);
    if (xa == nullptr || xb == nullptr || ! xa->object_batch_variant || ! xb->object_batch_variant)
        return 2;
    if (a.Camera() != b.Camera() || a.Perspective() != b.Perspective()) return 3;
    if (! (xa->Pipeline() == xb->Pipeline())) return 4;
    if (! xa->customShader.valueAnimations.is_empty() ||
        ! xb->customShader.valueAnimations.is_empty())
        return 5;
    if (xa->textures.len() != xb->textures.len()) return 6;
    for (usize i {}; i < xa->textures.len(); ++i)
        if (xa->textures[i] != xb->textures[i]) return 6;
    const auto& ca = xa->customShader.constValues;
    const auto& cb = xb->customShader.constValues;
    if (ca.len() != cb.len()) return 7;
    for (const auto& [name, value_a] : ca.iter()) {
        auto other = cb.get(name->as_str());
        if (other.is_none()) return 7;
        const auto& value_b = **other;
        if (value_a->size() != value_b.size()) return 7;
        for (usize i {}; i < value_a->size(); ++i)
            if (value_a->data()[i.to_primitive()] != value_b.data()[i.to_primitive()]) return 7;
    }
    if (ShadowGeometryKey(*ma, u32(0)) != ShadowGeometryKey(*mb, u32(0))) return 8;
    if (ShadowShaderKey(**xa->object_batch_variant) != ShadowShaderKey(**xb->object_batch_variant))
        return 9;
    return 0;
}

// Whether the order its draw comes in among other such draws changes nothing: depth tested and written,
// and either not blended or blended only by alpha to coverage (per sample, as an opaque draw is).
static bool SceneBatchEquivalent(SceneNode& a, SceneNode& b) { return SceneBatchMismatch(a, b) == 0; }

static bool SceneDrawOrderFree(SceneNode& node) {
    auto* mesh = node.Mesh();
    if (mesh == nullptr || mesh->Submeshes().len() != usize(1) || node.HasLayer()) return false;
    const auto s = rstd::as_cast<usize>(mesh->Submeshes()[usize()].material_slot);
    if (s >= mesh->MaterialSlots().len() || ! mesh->MaterialSlots()[s]) return false;
    const auto& pipeline = mesh->MaterialSlots()[s]->Pipeline();
    const auto  blend    = pipeline.blend_mode;
    return pipeline.depth_test && pipeline.depth_write &&
           (blend == BlendMode::Disable || blend == BlendMode::Normal ||
            blend == BlendMode::AlphaToCoverage);
}

static bool SceneHasObjectBatchVariant(SceneNode& node) {
    auto* mesh = node.Mesh();
    if (mesh == nullptr || mesh->Submeshes().len() != usize(1)) return false;
    const auto s = rstd::as_cast<usize>(mesh->Submeshes()[usize()].material_slot);
    return s < mesh->MaterialSlots().len() && mesh->MaterialSlots()[s] &&
           mesh->MaterialSlots()[s]->object_batch_variant.is_some();
}

static void FlushDepthDraws(ExtraInfo& extra) {
    // in the scene's order: Wallpaper Engine draws a translucent model before an opaque one that
    // comes after it, so the opaque one covers it (model-translucent-order, model-depth).
    // OWE_SCENE_BATCH=0 draws every object alone; otherwise the objects of one mesh and material
    // are one instanced draw (up to kShadowBatchObjects), among draws whose order changes nothing
    // (a window of consecutive depth-written, unblended ones): the batch is drawn where its first object is.
    static const bool batch_objects = [] {
        const char* value = std::getenv("OWE_SCENE_BATCH");
        return value == nullptr || value[0] != '0';
    }();
    const auto& pending = extra.pending_depth_draws;
    const usize count   = pending.len();
    Vec<bool>   done;
    done.resize(count, false);
    for (usize i {}; i < count; ++i) {
        if (done[i]) continue;
        done[i] = true;
        Vec<usize> members;
        members.push(usize(i));
        if (batch_objects && SceneDrawOrderFree(*pending[i].node)) {
            // the window of draws in whose order nothing depends
            for (usize j = i + usize(1); j < count && members.len() < usize(kShadowBatchObjects); ++j) {
                if (! SceneDrawOrderFree(*pending[j].node)) break;
                if (! done[j] && SceneBatchEquivalent(*pending[i].node, *pending[j].node)) {
                    members.push(usize(j));
                    done[j] = true;
                }
            }
        }
        if (members.len() >= usize(2)) {
            Vec<SceneNode*> nodes;
            for (usize k {}; k < members.len(); ++k) {
                SceneNode* member = pending[members[k]].node;
                nodes.push(rstd::move(member));
            }
            auto* leader_mesh = pending[i].node->Mesh();
            auto* material =
                leader_mesh->MaterialSlots()[rstd::as_cast<usize>(
                                                 leader_mesh->Submeshes()[usize()].material_slot)]
                    .as_ptr()
                    .as_raw_ptr();
            auto source = extra.scene->MakeObjectBatchSource(nodes.clone());
            if (source) {
                SceneBatchRun batch { rstd::move(nodes),
                                      (*material->object_batch_variant).clone(),
                                      Some(vrento::UniformSourceOwner::make(rstd::move(*source))) };
                ToGraphPass(pending[i].node, SpecTex_Default, extra, false,
                            SceneRenderViewKind::Primary, &batch);
                continue;
            }
            // no source: every member alone, in order
            for (usize k = usize(1); k < members.len(); ++k) done[members[k]] = false;
        }
        ToGraphPass(pending[i].node, SpecTex_Default, extra);
    }
    if (std::getenv("OWE_SCENE_BATCH_STATS") != nullptr && count > usize(0)) {
        // why the first object of the pending list cannot share with the others
        unsigned reasons[10] {}, free_count {};
        for (usize j = usize(1); j < count; ++j) ++reasons[SceneBatchMismatch(*pending[usize()].node, *pending[j].node)];
        for (usize j {}; j < count; ++j) free_count += SceneDrawOrderFree(*pending[j].node) ? 1u : 0u;
        rstd_error("scene batch: {} pending, {} order free; against the first: same {} | layer/submesh {} | no variant {} | camera {} | pipeline {} | animated {} | textures {} | constants {} | geometry {} | shader {}",
                   unsigned(count.to_primitive()), free_count, reasons[0], reasons[1], reasons[2], reasons[3], reasons[4], reasons[5], reasons[6], reasons[7], reasons[8], reasons[9]);
    }
    extra.pending_depth_draws.clear();
}

static void ConfigureNestedOutput(SceneNode* node, ref<str> output, ref<str> inherited_camera) {
    if (! inherited_camera.is_empty() && node->Camera().is_empty()) {
        node->SetCamera(inherited_camera);
    }
    if (! node->HasLayer()) return;
    auto& effect_layer = node->Layer();
    if (! effect_layer) return;
    auto output_text = output;
    if (output_text != SpecTex_Default && effect_layer->FinalTarget() == SpecTex_Default) {
        effect_layer->SetFinalTarget(output);
    }
    if (effect_layer->FinalTarget() == output) {
        effect_layer->SetFinalCamera(inherited_camera);
    }
}

static bool DrawsBlended(const SceneNode& node) {
    const auto* mesh = node.Mesh();
    if (mesh == nullptr) return false;
    for (const auto& material : mesh->MaterialSlots()) {
        if (! material) continue;
        const auto blend = material->Pipeline().blend_mode;
        if (blend == BlendMode::Translucent || blend == BlendMode::Additive) return true;
    }
    return false;
}

// The order a node's children draw in. With the scene's transparent sorting, each run of model
// layers (sorting stops at any other layer) draws its opaque models in scene order, then its
// translucent ones from the farthest to the nearest.
static auto DrawOrder(const Scene& scene, SceneNode& node) -> Vec<SceneNode*> {
    Vec<SceneNode*> order;
    for (auto& child : node.GetChildren()) {
        SceneNode* pointer = child.as_ptr();
        order.push(rstd::move(pointer));
    }
    auto camera = scene.ActiveCamera();
    if (! scene.TransparentSorting() || camera.is_none()) return order;

    const Eigen::Vector3d eye      = (**camera).GetPosition();
    auto                  distance = [&](const SceneNode* model) {
        return (model->ModelTrans().block<3, 1>(0, 3) - eye).norm();
    };
    for (usize start {}; start < order.len();) {
        if (! order[start]->DrawsAsModel()) {
            ++start;
            continue;
        }
        usize end = start;
        while (end < order.len() && order[end]->DrawsAsModel()) ++end;
        Vec<SceneNode*> opaque;
        Vec<SceneNode*> blended;
        for (usize index = start; index < end; ++index) {
            SceneNode* model = order[index];
            (DrawsBlended(*model) ? blended : opaque).push(rstd::move(model));
        }
        rstd::slice_::sort_unstable_by(blended.as_mut_slice().as_mut_ref(),
                                       [&](SceneNode* a, SceneNode* b) {
                                           return distance(a) > distance(b);
                                       });
        usize index = start;
        for (auto* model : opaque) order[index++] = model;
        for (auto* model : blended) order[index++] = model;
        start = end;
    }
    return order;
}

// A node below a hidden one (`hidden_ancestor`) is hidden too: CollectEmitSkipSubtrees skips a
// hidden subtree only when nothing in it is linked, so a linked layer anywhere below (a puppet's
// eyes) keeps the subtree, and its other nodes must still not be drawn.
static void EmitSceneNode(SceneNode* node, ref<str> inherited_output, ref<str> inherited_camera,
                          ExtraInfo& extra, const HashSet<const SceneNode*>& emit_skip_subtrees,
                          const BTreeSet<i32>& linked_ids, bool hidden_ancestor = false) {
    if (node == nullptr || emit_skip_subtrees.contains(node)) return;

    auto&      scene       = *extra.scene;
    const auto wallpaper   = node->WallpaperIdentity();
    const auto link_source = scene.ResolveLayerLinkSource(*node);
    const i32 layer_id = link_source.is_some() ? link_source->value
                                               : (wallpaper.is_some() ? wallpaper->value : i32(-1));
    const bool elidable = scene.IsLayerElidable(WallpaperLayerId { .value = layer_id });
    const bool linked   = link_source.is_some() && linked_ids.contains(link_source->value);
    // a layer the parser hid for good (visibility elidable) hides its subtree like an invisible one
    const bool self_hidden =
        ! node->Visible() || (layer_id >= i32() && scene.IsLayerVisibilityElidable(
                                                       WallpaperLayerId { .value = layer_id }));
    const bool hidden       = hidden_ancestor || (self_hidden && ! linked);
    const bool child_hidden = linked ? false : hidden;
    bool       emit         = ! hidden || linked;

    ref<str> node_output = inherited_output;

    if (! linked && ShouldSkipNoRuntimeEffect(node, scene)) emit = false;
    // a hidden linked layer draws only its link target, for the layers that read it
    if (elidable || hidden) {
        if (! linked) {
            emit = false;
        } else {
            auto* source_record = extra.render_scene->linkSource(*link_source);
            if (source_record == nullptr) {
                rstd_error("link render target for layer {} not found in snapshot", layer_id);
                emit = false;
            } else {
                node_output = source_record->render_target_key.as_str();
                if (node->HasLayer() && ! node->Layer()->PublishesOutput()) {
                    node->Layer()->SetFinalTarget(node_output);
                    node->Layer()->SetFinalLocal(true);
                }
            }
        }
    }

    auto group_camera =
        wallpaper.is_some() ? scene.RenderGroupCamera(*wallpaper) : None<ref<str>>();
    if (emit && group_camera) {
        FlushDepthDraws(extra);
        ConfigureNestedOutput(node, node_output, inherited_camera);
        auto* effect_layer = ToGraphPass(node, node_output, extra, true);
        if (effect_layer == nullptr) {
            rstd_error("render group layer {} has no effect target", wallpaper->value);
        }
        const ref<str> child_output =
            effect_layer == nullptr ? node_output : effect_layer->CompositeTarget();
        for (auto* child : DrawOrder(scene, *node)) {
            EmitSceneNode(child,
                          child_output,
                          *group_camera,
                          extra,
                          emit_skip_subtrees,
                          linked_ids,
                          child_hidden);
        }
        if (effect_layer != nullptr && effect_layer->HasRenderEffects()) {
            FlushDepthDraws(extra);
            LoadGraphEffects(effect_layer, extra);
        }
        return;
    }

    if (emit) {
        ConfigureNestedOutput(node, node_output, inherited_camera);
        if (node->Mesh() != nullptr) {
            auto camera = scene.ActiveCamera();
            auto kind = ! linked && node_output == SpecTex_Default && inherited_camera.is_empty() &&
                                camera.is_some() && (*camera)->IsPerspective()
                            ? DepthDrawKind(*node, scene)
                            : None<bool>();
            // an object that can be drawn with others of its mesh waits for the next flush too
            // (OWE_SCENE_BATCH): drawn then, in the scene's order, as one instanced draw with them
            static const bool batch_objects = [] {
                const char* value = std::getenv("OWE_SCENE_BATCH");
                return value == nullptr || value[0] != '0';
            }();
            const bool batchable_object =
                kind.is_none() && batch_objects && ! linked && node_output == SpecTex_Default &&
                inherited_camera.is_empty() && SceneDrawOrderFree(*node) &&
                SceneHasObjectBatchVariant(*node);
            if (kind.is_some()) {
                extra.pending_depth_draws.push({ node, *kind });
            } else if (batchable_object) {
                extra.pending_depth_draws.push({ node, false });
            } else {
                FlushDepthDraws(extra);
                ToGraphPass(node, node_output, extra);
            }
        }
    }
    for (auto* child : DrawOrder(scene, *node)) {
        EmitSceneNode(child,
                      linked && elidable && emit ? node_output : inherited_output,
                      inherited_camera,
                      extra,
                      emit_skip_subtrees,
                      linked_ids,
                      child_hidden);
    }
}

static bool SamplesPlanarReflection(SceneNode& node) {
    auto* mesh = node.Mesh();
    if (mesh == nullptr) return false;
    for (const auto& material : mesh->MaterialSlots()) {
        if (! material) continue;
        for (const auto& texture : material->textures) {
            if (texture.as_str().starts_with(WE_REFLECTION_PREFIX)) return true;
        }
    }
    return false;
}

// Clears the reflection target to the scene's clear color, as the first reflected draw would: a
// scene can sample the reflection without reflecting anything, and it must still be written.
static auto ClearPlanarReflection(ExtraInfo& extra, const Scene& scene)
    -> Result<empty, fg::Error> {
    auto target = SelectTexture(extra, MakeTextureDesc(extra, WE_REFLECTION_PREFIX));
    if (extra.error) return Err(*extra.error);
    auto color   = scene.ClearColor();
    auto cleared = vrento::vulkan::declare_graphics_clear(
        extra.graph,
        fg::PassId { extra.next_pass++ },
        target,
        { color[usize()], color[usize(1)], color[usize(2)], 1.0f },
        1,
        "frame/clear-reflection"_Str);
    if (cleared.is_err()) return Err(cleared.unwrap_err());
    auto output = cleared->output.clone();
    PublishTexture(extra, output);
    (void)Use(extra, output);
    extra.descriptions.push(rstd::move(cleared->description));
    return Ok(empty {});
}

static void EmitPlanarReflectionNode(SceneNode* node, ExtraInfo& extra,
                                     const HashSet<const SceneNode*>& emit_skip_subtrees) {
    if (node == nullptr || emit_skip_subtrees.contains(node)) return;
    if (node->Reflected() && ! SamplesPlanarReflection(*node)) {
        ToGraphPass(node, WE_REFLECTION_PREFIX, extra, true, SceneRenderViewKind::Reflection);
    }
    for (auto& child : node->GetChildren()) {
        EmitPlanarReflectionNode(child.as_ptr(), extra, emit_skip_subtrees);
    }
}


static void EmitShadowPasses(ExtraInfo& extra) {
    if (extra.render_scene == nullptr) return;
    auto definitions = extra.render_scene->ShadowDefinitions();
    if (definitions.is_empty()) return;
    // the first draw clears the whole atlas; every light's casters draw into its own squares
    bool first = true;

    // Casters of one mesh and shadow material that cast into the same views are drawn together, one
    // instance for each object and view (OWE_SHADOW_BATCH=0 draws them one by one): a group is the
    // casters that can share a draw, in the order of the first of each.
    static const bool batch_casters = [] {
        const char* value = std::getenv("OWE_SHADOW_BATCH");
        return value == nullptr || value[0] != '0';
    }();
    const auto casters = extra.render_scene->ShadowCasters();
    struct CasterGroup {
        u64         mesh {};
        u64         shader {};
        usize       definition {}, count {};
        u32         instances {};
        Vec<usize>  members;
    };
    Vec<CasterGroup> groups;
    Vec<usize>       group_of;
    group_of.resize(casters.len(), usize(~rstd::size_t(0)));
    for (usize index {}; index < casters.len(); ++index) {
        const auto& caster = casters[index];
        if (! batch_casters || ! caster.batch_material || caster.silent) continue;
        const auto* item = extra.render_scene->renderItem(caster.render_item);
        if (item == nullptr || caster.definition >= definitions.len()) continue;
        auto draw = extra.scene->ResourceIndex().resolve(item->scene_draw_item);
        if (draw.is_none() || draw->node == nullptr || draw->mesh == nullptr) continue;
        CasterGroup key { .mesh       = ShadowGeometryKey(*draw->mesh, item->submesh_index),
                          .shader     = ShadowShaderKey(**caster.batch_material),
                          .definition = caster.definition,
                          .count      = caster.definition_count,
                          .instances  = caster.instance_count };
        usize found = groups.len();
        for (usize g = groups.len(); g > usize() && found == groups.len(); g = g - usize(1)) {
            const auto& candidate = groups[g - usize(1)];
            if (candidate.mesh == key.mesh && candidate.shader == key.shader && candidate.definition == key.definition &&
                candidate.count == key.count && candidate.instances == key.instances)
                found = g - usize(1);
        }
        if (found == groups.len()) groups.push(rstd::move(key));
        groups[found].members.push(usize(index));
        group_of[index] = found;
    }
    // the members of a group go in runs of at most kShadowBatchObjects; a run's first is its leader
    Vec<Vec<usize>> run_members;  // by leader's position in `casters`, empty for the others
    run_members.resize(casters.len(), Vec<usize> {});
    Vec<bool> batched;
    batched.resize(casters.len(), false);
    for (const auto& group : groups)
        for (usize start {}; start < group.members.len(); start = start + usize(kShadowBatchObjects)) {
            const auto stop = rstd::cmp::min(start + usize(kShadowBatchObjects), group.members.len());
            if (stop - start < usize(2)) continue;
            auto& run = run_members[group.members[start]];
            for (usize k = start; k < stop; ++k) {
                run.push(usize(group.members[k]));
                batched[group.members[k]] = true;
            }
        }
    if (const char* stats = std::getenv("OWE_SHADOW_BATCH_STATS"); stats != nullptr) {
        usize runs {}, in_runs {};
        for (usize index {}; index < casters.len(); ++index)
            if (! run_members[index].is_empty()) {
                ++runs;
                in_runs += run_members[index].len();
            }
        {
            // why casters do not share a draw: how many differ in each part of the key
            std::set<const void*> meshes, shaders;
            usize                 with_batch {}, silent {};
            for (const auto& caster : casters) {
                with_batch += caster.batch_material ? usize(1) : usize();
                silent += caster.silent ? usize(1) : usize();
                const auto* item = extra.render_scene->renderItem(caster.render_item);
                if (item == nullptr) continue;
                auto draw = extra.scene->ResourceIndex().resolve(item->scene_draw_item);
                if (draw.is_some() && draw->mesh != nullptr) meshes.insert(static_cast<const void*>(draw->mesh));
                if (caster.batch_material && (*caster.batch_material)->customShader.shader.is_some())
                    shaders.insert(static_cast<const void*>(
                        (*caster.batch_material)->customShader.shader->as_ptr().as_raw_ptr()));
            }
            rstd_error("shadow casters: {} with a batch material, {} silent, {} meshes, {} shaders",
                       with_batch, silent, meshes.size(), shaders.size());
        }
        rstd_error("shadow casters: {} in {} batched draws, {} drawn alone, {} groups",
                   casters.len(),
                   runs,
                   casters.len() - in_runs,
                   groups.len());
    }

    for (usize caster_index {}; caster_index < casters.len(); ++caster_index) {
        const auto& caster = casters[caster_index];
        // the other members of a batch are drawn with its leader
        if (batched[caster_index] && run_members[caster_index].is_empty()) continue;
        const auto* item = extra.render_scene->renderItem(caster.render_item);
        if (item == nullptr || ! caster.material || caster.definition >= definitions.len())
            continue;
        const auto& definition = definitions[caster.definition];
        const auto  covered    = caster.definition_count;
        const auto  target     = definition.target.as_str();
        auto        draw       = extra.scene->ResourceIndex().resolve(item->scene_draw_item);
        if (draw.is_none() || draw->node == nullptr || draw->mesh == nullptr) continue;
        extra.scene->ResolveMaterialTextureSources(*caster.material);

        // a batch: its objects, their model-matrix source, and the material that reads them
        Arc<SceneMaterial>                 draw_material   = caster.material.clone();
        u32                                draw_instances  = caster.instance_count;
        Vec<SceneNode*>                    batch_nodes;
        Option<vrento::UniformSourceOwner> batch_source;
        if (! run_members[caster_index].is_empty()) {
            for (const auto& member_index : run_members[caster_index]) {
                const auto member = member_index;
                const auto* member_item =
                    extra.render_scene->renderItem(casters[member].render_item);
                auto member_draw =
                    extra.scene->ResourceIndex().resolve(member_item->scene_draw_item);
                SceneNode* member_node = member_draw->node;
                batch_nodes.push(rstd::move(member_node));
            }
            auto source = extra.scene->MakeShadowBatchSource(batch_nodes.clone(), caster.instance_count);
            if (source) {
                batch_source   = Some(vrento::UniformSourceOwner::make(rstd::move(*source)));
                draw_material  = (*caster.batch_material).clone();
                draw_instances = caster.instance_count * u32(batch_nodes.len().to_primitive());
                extra.scene->ResolveMaterialTextureSources(*draw_material);
            } else
                batch_nodes.clear();
        }

        EmitDraw(
            extra,
            caster.material->name.is_empty() ? "shadow"_str : caster.material->name.as_str(),
            [&,
             item,
             draw,
             material       = draw_material.clone(),
             instance_count = draw_instances,
             batch_nodes    = batch_nodes.clone(),
             batch_source   = batch_source.clone(),
             silent         = caster.silent,
             clear_depth    = first,
             covered,
             definitions,
             first_definition = caster.definition,
             target](fg::PassId pass, vulkan::SceneDraw::Input& input) {
                auto& pdesc            = input.description;
                input.updates.node     = Some(mut_ref<SceneNode>::from_raw_parts(draw->node));
                input.updates.batch_nodes  = batch_nodes.clone();
                input.updates.batch_source = batch_source.clone();
                pdesc.draw_item        = item->scene_draw_item;
                pdesc.render_item      = item->id;
                pdesc.submesh_index    = item->submesh_index;
                pdesc.graph_pass_index = usize(pass.value);
                input.updates.material_override = Some(material.clone());
                pdesc.depth_only                = true;
                pdesc.instance_count            = instance_count;
                pdesc.output                    = rstd::into(target);
                pdesc.clear_depth               = clear_depth;

                // the views of every definition this draw covers, in the scene's order: instance i
                // draws view i
                for (usize covered_index {}; covered_index < covered; ++covered_index)
                    for (const auto& viewport : definitions[first_definition + covered_index].viewports) {
                        pdesc.viewports.push(VkViewport {
                            .x        = viewport.x.to_primitive(),
                            .y        = viewport.y.to_primitive(),
                            .width    = viewport.width.to_primitive(),
                            .height   = viewport.height.to_primitive(),
                            .minDepth = 0.0f,
                            .maxDepth = 1.0f,
                        });
                        pdesc.scissors.push(VkRect2D {
                            .offset = { viewport.scissor_x.to_primitive(),
                                        viewport.scissor_y.to_primitive() },
                            .extent = { silent ? 0u : viewport.scissor_width.to_primitive(),
                                        silent ? 0u : viewport.scissor_height.to_primitive() },
                        });
                    }

                AddMaterialTextureReads(*material, target, extra, pass, pdesc, true);
                auto atlas = Remember(
                    extra,
                    extra.textures.output(
                        extra.graph, pass, SelectTexture(extra, MakeTextureDesc(extra, target))));
                auto state = extra.textures.find(atlas);
                if (state == nullptr) return;
                pdesc.depth_use     = Some(Use(extra, atlas));
                pdesc.depth_request = state->spec.definition.valid()
                                          ? Some(state->spec.request().clone())
                                          : None<vulkan::TextureRequest>();
                PublishTexture(extra, atlas);
            });
        first = false;
    }
}

} // namespace

auto owe::BuildSceneRenderState(Scene& scene, const RenderSceneSnapshot& render_scene,
                                fg::AnalysisStatistics* statistics)
    -> Result<vulkan::SceneRenderStateInput, fg::Error> {
    ExtraInfo extra(scene, render_scene);
    auto      clear_id = fg::PassId { extra.next_pass++ };
    auto      result   = SelectTexture(extra, MakeTextureDesc(extra, SpecTex_Default));
    if (extra.error) return Err(*extra.error);
    auto color   = scene.ClearColor();
    auto cleared = vrento::vulkan::declare_graphics_clear(
        extra.graph,
        clear_id,
        result,
        { color[usize()], color[usize(1)], color[usize(2)], 1.0f },
        1,
        "frame/clear"_Str);
    if (cleared.is_err()) return Err(cleared.unwrap_err());
    result = cleared->output.clone();
    PublishTexture(extra, result);
    (void)Use(extra, result);
    extra.descriptions.push(rstd::move(cleared->description));

    if (auto target = scene.RenderTarget(SpecTex_Default)) {
        auto samples = vulkan::TextureSampleCount((**target).sample_count);
        if (samples != VK_SAMPLE_COUNT_1_BIT) {
            auto name    = vulkan::MsaaTwinName(SpecTex_Default, samples);
            auto initial = SelectTexture(
                extra,
                { .key        = name.clone(),
                  .definition = scene
                                    .TargetResource(SpecTex_Default,
                                                    resource::TextureRequestKind::RenderTargetMsaa,
                                                    u32(static_cast<unsigned>(samples)))
                                    .unwrap() });
            auto clear = vrento::vulkan::declare_graphics_clear(
                extra.graph,
                fg::PassId { extra.next_pass++ },
                initial,
                { color[usize()], color[usize(1)], color[usize(2)], 1.0f },
                1,
                "frame/clear-msaa"_Str);
            if (clear.is_err()) return Err(clear.unwrap_err());
            initial = clear->output.clone();
            PublishTexture(extra, initial);
            (void)Use(extra, initial);
            extra.descriptions.push(rstd::move(clear->description));
        }
    }

    // The snapshot owns link-consumer discovery; graph build only consumes the
    // resulting source ids.
    const auto& linked_ids = render_scene.LinkedLayerIds();

    // Skip subtrees the parser tagged as elidable (user-hidden, or no-effect
    // identity passthrough layers) when nothing in the subtree links anything.
    // Most corpora have ~25x more elidable layers than link-referenced ones;
    // the skip set lets the emit walk short-circuit without mutating the tree.
    HashSet<const SceneNode*> emit_skip_subtrees;
    CollectEmitSkipSubtrees(scene.RootMut().as_raw_ptr(), scene, linked_ids, emit_skip_subtrees);

    EmitShadowPasses(extra);

    if (scene.PlanarReflectionEnabled()) {
        auto cleared = ClearPlanarReflection(extra, scene);
        if (cleared.is_err()) return Err(cleared.unwrap_err());
        EmitPlanarReflectionNode(scene.RootMut().as_raw_ptr(), extra, emit_skip_subtrees);
    }

    EmitSceneNode(
        scene.RootMut().as_raw_ptr(), SpecTex_Default, {}, extra, emit_skip_subtrees, linked_ids);
    FlushDepthDraws(extra);

    // Emit global post-process draws and copies after the scene traversal.
    auto post_processes = scene.PostProcesses();
    // The last step of the last post-process may only move its result into the frame (bloom: the combine pass cannot
    // write the frame it reads): then the frame is that result, and nothing is copied.
    Option<ContentRef> final_frame;
    for (usize index {}; index < post_processes.len(); ++index) {
        const auto& pp = post_processes[index];
        for (usize step_index {}; step_index < pp->steps.len(); ++step_index) {
            auto& step = pp->steps[step_index];
            if (step.is_Pass()) {
                auto&    sp     = step.as_Pass().value;
                ref<str> target = sp.output.is_empty() ? SpecTex_Default : sp.output.as_str();
                ToGraphPass(sp.node.as_ptr(), target, extra);
            } else {
                auto&      cp = step.as_Copy().value;
                const bool last =
                    index + usize(1) == post_processes.len() && step_index + usize(1) == pp->steps.len();
                if (last && cp.dst.as_str() == SpecTex_Default && IsSpecTex(cp.src.as_str())) {
                    final_frame = Some(SelectTexture(extra, MakeTextureDesc(extra, cp.src.as_str())));
                    continue;
                }
                AddTextureCopy(extra,
                               MakeTextureDesc(extra, cp.src.as_str()),
                               MakeTextureDesc(extra, cp.dst.as_str()));
            }
        }
    }

    StoreMipFramebufferHistory(extra, final_frame);

    auto           final_result = final_frame
                                      ? final_frame->clone()
                                      : SelectTexture(extra, MakeTextureDesc(extra, SpecTex_Default));
    auto           final_use    = Use(extra, final_result);
    fg::ResourceId surface_id { extra.textures.textures().len().to_primitive() + 1,
                                extra.graph.data().scope };
    auto           surface = Remember(extra,
                                      extra.graph.import_resource({ .id      = surface_id,
                                                                    .spec    = surface_id.value,
                                                                    .storage = surface_id.value,
                                                                    .name = "frame/surface"_Str }));
    auto           output_id  = fg::PassId { extra.next_pass++ },
                   release_id = fg::PassId { extra.next_pass++ };
    auto           output     = vrento::vulkan::declare_surface_output(
        extra.graph,
        output_id,
        release_id,
        final_result,
        Remember(extra, ContentRef::bind(extra.graph, surface)));
    if (output.is_err()) return Err(output.unwrap_err());
    extra.descriptions.push(rstd::move(output->transfer));
    extra.descriptions.push(rstd::move(output->release));
    scene.RebuildResourceIndex();
    if (extra.error) return Err(*extra.error);
    resource::ResourcePlan             resource_plan { .generation = extra.textures.generation() };
    auto                               shader_backend = vulkan::MakeShaderBackend();
    vulkan::ShaderReflectionCache      shader_cache(shader_backend.as_ref());
    vulkan::ResourceDeclarationContext declarations(resource_plan, shader_cache);
    struct DrawInput {
        fg::PassId                       id;
        vrento::vulkan::GraphicsDrawDesc description;
    };
    Vec<DrawInput> recipes;
    for (auto& draw : extra.draws) {
        auto recipe = draw.source->declareResources(declarations);
        if (! recipe || ! draw.source->parameters().shader_use ||
            ! draw.source->parameters().shader_use->Valid())
            return Err(fg::Error { fg::ErrorKind::Conflict, draw.id });
        recipes.push({ draw.id, rstd::move(*recipe) });
    }
    auto buffers = extra.textures.declare_buffers(extra.graph, resource_plan.buffers.as_slice());
    if (buffers.is_err()) return Err(buffers.unwrap_err());
    for (const auto& draw : extra.draws) {
        const auto& uses  = draw.source->resourceUses();
        auto reads = vrento::vulkan::graphics_buffer_reads(
            extra.graph, extra.textures, resource_plan, uses.buffers.as_slice());
        if (reads.is_err()) return Err(reads.unwrap_err());
        auto graphics = draw.source->describePass(extra.graph, extra.textures, draw.id);
        if (graphics.is_err()) return Err(graphics.unwrap_err());
        graphics->buffers = reads.unwrap();
        auto declared =
            vrento::vulkan::resolve_graphics_inputs(extra.graph, draw.id, graphics.unwrap());
        if (declared.is_err()) return Err(declared.unwrap_err());
        for (auto& recipe : recipes)
            if (recipe.id == draw.id) {
                recipe.description.resources = declared.unwrap();
                auto input                   = vrento::vulkan::declare_input(
                    extra.graph, draw.id, rstd::move(recipe.description));
                if (input.is_err()) return Err(input.unwrap_err());
                extra.descriptions.push(input.unwrap());
                break;
            }
    }
    auto graph = rstd::move(extra.graph).finish({}, statistics);
    if (graph.is_err()) return Err(graph.unwrap_err());
    auto plan = extra.textures.resourcePlan(*graph);
    if (plan.is_err()) return Err(plan.unwrap_err());
    resource_plan.textures = rstd::move(plan->textures);
    for (const auto& texture : extra.textures.textures()) {
        const auto& definition = texture.spec.definition;
        rstd_debug("scene texture: scope={} name={} logical={}:{} revision={}",
                   graph->scope(),
                   texture.spec.key,
                   definition.id().index,
                   definition.id().generation,
                   definition.revision());
    }
    vulkan::SceneRenderStateInput input { graph.unwrap(),
                                          rstd::move(extra.textures),
                                          rstd::move(extra.draws),
                                          rstd::move(extra.descriptions),
                                          output_id,
                                          release_id,
                                          output->output,
                                          Some(final_use) };
    input.image_source  = Some(extra.image_source.clone());
    input.resource_data = declarations.takeData();
    input.resource_plan = rstd::move(resource_plan);
    return Ok(rstd::move(input));
}

auto owe::BuildSceneRenderState(Scene& scene) -> Result<vulkan::SceneRenderStateInput, fg::Error> {
    auto render_scene = ExtractRenderSceneSnapshot(scene);
    return BuildSceneRenderState(scene, render_scene);
}
