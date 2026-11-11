module;
#include <rstd/macro.hpp>
#include "vvk/macros.hpp"
#include <cstdlib>

export module wescene.vulkan_render:scene_render_state;
import wescene.core;
import wescene.types;
import rstd;
import rstd.cppstd;
import eigen;
import rstd.log;
import wescene.load_bench;
import wescene.resource_registry;
import wescene.vulkan;
import wescene.scene;
import wescene.spec_names;
import :scene_render_state_input;
import :scene_render_resources;
import :resource;
import :pipeline_layout;
import :shader_reflection_cache;
import :uniform_buffer;

using namespace rstd::prelude;
using namespace rstd::literals;
using rstd::cppstd::as_str;

export namespace owe::vulkan
{
class DeclaredShaderArtifactProvider {
public:
    explicit DeclaredShaderArtifactProvider(const ResourceDeclarationContext& declarations)
        : m_declarations(
              ref<ResourceDeclarationContext>::from_raw_parts(rstd::addressof(declarations))) {}

    auto LoadShader(const resource::ShaderRequest& request)
        -> Result<resource::ShaderArtifact, resource::ResourceError> {
        auto artifact = m_declarations->ShaderArtifact(request);
        if (artifact.is_none()) {
            return Err(resource::ResourceError {
                .kind    = resource::ResourceErrorKind::MissingContent,
                .message = rstd::format("shader artifact {} unavailable", request.name),
            });
        }
        return Ok((**artifact).clone());
    }

private:
    ref<ResourceDeclarationContext> m_declarations;
};

inline bool SameSceneRenderItemId(owe::RenderItemId lhs, owe::RenderItemId rhs) {
    return lhs.index == rhs.index && lhs.generation == rhs.generation;
}

struct PreparedPassDiagnostic {
    Option<fg::PassId>                pass_id;
    fg::Serial                        scope {}, revision {};
    String                            pass_name;
    Option<fg::Serial>                pass_kind;
    Option<RenderItemId>              render_item;
    PassInvalidationFlags             invalidation_flags { PassInvalidationNone };
    Option<PipelineCacheKey>          pipeline_cache_key;
    bool                              pipeline_cache_hit { false };
    u64                               pipeline_cache_observed_count { 0 };
    Option<RenderPassCacheKey>        render_pass_cache_key;
    bool                              render_pass_cache_hit { false };
    u64                               render_pass_cache_observed_count { 0 };
    Option<FramebufferCacheKey>       framebuffer_cache_key;
    bool                              framebuffer_cache_hit { false };
    u64                               framebuffer_cache_observed_count { 0 };
    Vec<String>                       release_textures;
    Vec<PassTextureRequestDiagnostic> texture_requests;
    bool                              prepared { false };
};

inline void FinalizeRenderTargetSizes(owe::Scene& scene, VkExtent2D extent,
                                      VkExtent2D            max_framebuffer_extent,
                                      VkSampleCountFlagBits msaa_samples) {
    auto names = scene.RenderTargetNames();
    for (usize index {}; index < names.len(); ++index) {
        auto target = scene.RenderTargetMut(names[index].as_str());
        if (target.is_none()) continue;
        auto& rt = **target;
        if (rt.bind.enable && rt.bind.screen) {
            rt.width  = rstd::as_cast<i32>(rt.bind.scale * rstd::as_cast<double>(extent.width));
            rt.height = rstd::as_cast<i32>(rt.bind.scale * rstd::as_cast<double>(extent.height));
        }
    }
    for (usize index {}; index < names.len(); ++index) {
        auto target = scene.RenderTargetMut(names[index].as_str());
        if (target.is_none()) continue;
        auto& rt = **target;
        if (rt.bind.screen || ! rt.bind.enable) continue;
        auto bind_rt = scene.RenderTarget(rt.bind.name.as_str());
        if (rt.bind.name.is_empty() || bind_rt.is_none()) {
            rstd_error("unknonw render target bind: {}", rt.bind.name);
            continue;
        }
        rt.width  = rstd::as_cast<i32>(rt.bind.scale * rstd::as_cast<double>((**bind_rt).width));
        rt.height = rstd::as_cast<i32>(rt.bind.scale * rstd::as_cast<double>((**bind_rt).height));
    }
    for (usize index {}; index < names.len(); ++index) {
        auto target = scene.RenderTargetMut(names[index].as_str());
        if (target.is_none()) continue;
        auto& rt = **target;
        if (! names[index].is_empty() && (rt.width <= i32() || rt.height <= i32())) {
            rstd_error("wrong size for render target: {}", names[index].as_str());
        }

        const auto physical_width = rstd::cmp::min(
            rstd::cmp::max(rt.width, i32(1)), rstd::as_cast<i32>(max_framebuffer_extent.width));
        const auto physical_height = rstd::cmp::min(
            rstd::cmp::max(rt.height, i32(1)), rstd::as_cast<i32>(max_framebuffer_extent.height));
        const bool physical_size_changed =
            rt.physical_width != physical_width || rt.physical_height != physical_height;
        rt.physical_width  = physical_width;
        rt.physical_height = physical_height;
        if (physical_size_changed &&
            (rt.physical_width != rt.width || rt.physical_height != rt.height)) {
            rstd_warn("clamp render target {} from {}x{} to {}x{}",
                      names[index].as_str(),
                      rt.width,
                      rt.height,
                      rt.physical_width,
                      rt.physical_height);
        }

        if (rt.has_mipmap) {
            auto min_extent = rstd::cmp::min(rt.physical_width, rt.physical_height);
            auto level      = rstd::as_cast<u32>(rstd::as_cast<f64>(min_extent).log2().floor());
            rt.mipmap_level = (rstd::cmp::max(u32(3), level) - u32(2)).to_primitive();
        }
    }
    if (msaa_samples != VK_SAMPLE_COUNT_1_BIT) {
        auto target = scene.RenderTargetMut(owe::SpecTex_Default);
        if (target.is_some()) {
            (**target).sample_count = static_cast<unsigned>(msaa_samples);
        }
    }
}

struct SceneRenderUpdateProgress {
    usize uniforms {}, draws {};
};

class SceneRenderState {
    resource::ResourcePlan             resource_plan;
    Option<vrento::vulkan::GraphInput> input_;
    Option<SceneRenderTextures>        textures;
    Vec<SceneRenderDrawSource>         draws;
    fg::ResourceVersion                surface;
    fg::PassId                         output_pass, release_pass;
    Option<resource::TextureUseHandle> result_use;
    ResourceDeclarationData            resource_data;
    Option<Arc<SceneImageSource>>      image_source;
    Vec<Box<dyn<UniformBufferUpdate>>> uniform_update_owners;
    // Diagnostics (OWE_GRAPH_DUMP): the draw each uniform binding belongs to, and per class of draw
    // how often its uniform block changed or equalled the last upload.
    struct DrawClassCount {
        String key;
        u64    draws {}, changed {}, identical {};
    };
    Vec<usize>          uniform_draw;
    Vec<DrawClassCount> class_counts;
    u64                 class_frames {};

public:
    void clear() {
        uniform_update_owners.clear();
        uniform_draw.clear();
        draws.clear();
        input_        = None();
        textures      = None();
        resource_plan = {};
        resource_data = {};
        image_source  = None();
        result_use    = None();
        surface       = {};
        output_pass = release_pass = {};
    }
    auto installed() const -> bool { return input_.is_some(); }
    auto valid() const -> bool {
        if (! input_) return false;
        for (const auto& entry : draws)
            if ((entry.invalidation & ~ToPassInvalidationFlags(PassInvalidation::Content)) !=
                PassInvalidationNone)
                return false;
        return true;
    }
    auto inputGraph() const -> const fg::FrameGraph& { return input_->graph(); }
    auto inputDescriptions() const -> slice<vrento::vulkan::PassInput> {
        return input_->descriptions();
    }
    auto renderInput() const -> const vrento::vulkan::GraphInput& { return *input_; }
    auto resourcePlan() const -> const resource::ResourcePlan& { return resource_plan; }
    auto textureResource(ref<str> name) const -> Option<resource::TextureResourceRef> {
        if (! textures) return None();
        for (const auto& texture : textures->textures())
            if (texture.spec.key == name) return Some(texture.spec.definition.clone());
        return None();
    }
    auto imageSource(Scene& scene) const -> Arc<SceneImageSource> {
        return image_source ? image_source->clone() : scene.CaptureImageSource();
    }
    auto declarations(ShaderReflectionCache& cache) -> ResourceDeclarationContext {
        return ResourceDeclarationContext(resource_plan, cache, rstd::move(resource_data));
    }
    void retainDeclarations(ResourceDeclarationData data) { resource_data = rstd::move(data); }
    auto createOutput(VkFormat format, ShaderReflectionCache& cache)
        -> vrento::vulkan::TextureOutput {
        vrento::vulkan::TextureOutput output;
        output.configure(result_use, format);
        if (output.graphics()) {
            auto context = declarations(cache);
            output.graphics_resources(context.ReservePipeline(), context.ReserveRenderPass());
            retainDeclarations(context.takeData());
        }
        return output;
    }
    auto isOutputPass(fg::PassId id) const -> bool {
        return id == output_pass || id == release_pass;
    }
    auto install(SceneRenderStateInput input) -> Result<empty, fg::Error> {
        if (input.resource_plan.generation != input.textures.generation()) {
            auto plan = input.textures.resourcePlan(input.graph);
            if (plan.is_err()) return Err(plan.unwrap_err());
            input.resource_plan = plan.unwrap();
        } else {
            auto valid = input.textures.validate(input.graph);
            if (valid.is_err()) return Err(valid.unwrap_err());
        }
        auto mapping = input.textures.bindings(input.graph, input.resource_plan);
        if (mapping.is_err()) return Err(mapping.unwrap_err());
        auto published = vrento::vulkan::GraphInput::create(
            rstd::move(input.graph), rstd::move(input.descriptions), mapping.unwrap());
        if (published.is_err()) return Err(published.unwrap_err());
        clear();
        input_        = Some(published.unwrap());
        resource_plan = rstd::move(input.resource_plan);
        resource_data = rstd::move(input.resource_data);
        image_source  = rstd::move(input.image_source);
        textures      = Some(rstd::move(input.textures));
        draws         = rstd::move(input.draws);
        output_pass   = input.output_pass;
        release_pass  = input.release_pass;
        surface       = input.surface;
        result_use    = input.result_use;
        return Ok(empty {});
    }
    auto draw(fg::Serial scope, fg::PassId id) const -> Option<ref<SceneDraw>> {
        if (! input_ || input_->graph().scope() != scope) return None();
        for (const auto& entry : draws)
            if (entry.id == id) return Some(entry.source.as_ref());
        return None();
    }
    auto containsRenderItem(RenderItemId item) const -> bool {
        for (const auto& entry : draws)
            if (auto id = entry.source->renderItemId())
                if (SameSceneRenderItemId(item, *id)) return true;
        return false;
    }
    void invalidateRenderItems(slice<owe::RenderItemId> items, PassInvalidationFlags flags) {
        for (auto& entry : draws) {
            auto id = entry.source->renderItemId();
            if (! id) continue;
            for (auto item : items)
                if (SameSceneRenderItemId(item, *id)) entry.invalidation |= flags;
        }
    }
    auto sharedBuffers(const resource_registry::PreparedResourceTable& prepared) const
        -> Result<Vec<vrento::vulkan::SharedDescriptorBufferUse>, resource::ResourceError> {
        Vec<vrento::vulkan::SharedDescriptorBufferUse> result;
        for (const auto& entry : draws) {
            const auto&                  uses = entry.source->resourceUses();
            PreparedPassResources resources(prepared, uses);
            auto                  collected = entry.source->globalDescriptorBufferUses(resources);
            if (collected.is_err()) return Err(collected.unwrap_err());
            for (const auto& use : *collected)
                result.push({ use.binding, use.identity, use.buffer });
        }
        return Ok(rstd::move(result));
    }
    void clearBindings() {
        uniform_update_owners.clear();
        uniform_draw.clear();
        for (auto& entry : draws) entry.source->clearResources();
    }
    auto bindResources(Scene& scene, RenderingResources& rr,
                       const vrento::vulkan::PreparedGraphicsResources& prepared)
        -> Result<empty, RenderPrepareError> {
        auto graphics = dyn<resource_registry::GraphicsResourcePreparer>::from_ref(rr.resources);
        DrawResourceContext context {
            .shader_backend = (*rr.shader_reflection_cache)->Backend(),
            .resources      = ref<resource_registry::PreparedResourceTable>::from_raw_parts(
                &rr.resources.Prepared()),
            .graphics         = graphics.as_mut_ref(),
            .pipeline_layouts = ref<PipelineLayoutAssignments>::from_raw_parts(&prepared.layouts())
        };
        for (auto& entry : draws) {
            const auto& uses = entry.source->resourceUses();
            for (auto descriptor : uses.descriptors)
                rr.resources.RemovePreparedDescriptor(descriptor);
            entry.source->clearResources();
            auto resolved = entry.source->resolveResources(
                rr.resources.TextureContext().session().device(), context);
            if (resolved.is_err())
                return Err(RenderPrepareError::Draw(entry.id,
                                                    entry.source->parameters().render_item,
                                                    rstd::move(resolved).unwrap_err()));
        }
        uniform_update_owners.clear();
        uniform_draw.clear();
        SceneUniformBindingPrepareContext uniform_prepare_impl(scene);
        auto uniform_prepare = dyn<UniformBindingPrepareContext>::from_ref(uniform_prepare_impl);
        Vec<resource::BufferUseHandle> prepared_uniform_buffers;
        usize                          draw_index {};
        for (auto& entry : draws) {
            struct Advance {
                usize& value;
                ~Advance() { ++value; }
            } advance { draw_index };
            const auto&                  uses = entry.source->resourceUses();
            PreparedPassResources resources(rr.resources.Prepared(), uses);
            auto                  created =
                entry.source->createUniformBufferUpdates(uniform_prepare.as_ref(), resources);
            if (created.is_err()) {
                auto error = rstd::move(created).unwrap_err_unchecked();
                return Err(RenderPrepareError::Draw(entry.id,
                                                    entry.source->parameters().render_item,
                                                    DrawPrepareError::Uniform(rstd::move(error))));
            }
            auto bindings = rstd::move(created).unwrap_unchecked();
            for (auto& binding : bindings) {
                bool exists = false;
                for (const auto& prepared : prepared_uniform_buffers) {
                    if (prepared == binding->Buffer()) {
                        exists = true;
                        break;
                    }
                }
                if (exists) continue;
                prepared_uniform_buffers.push(binding->Buffer());
                uniform_update_owners.push(rstd::move(binding));
                uniform_draw.push(usize(draw_index));
            }
        }
        for (auto& entry : draws) entry.invalidation = PassInvalidationNone;
        return Ok(empty {});
    }
    bool acceptsTextureContent(Scene& scene, const RenderSceneSnapshot& snapshot,
                               Arc<SceneImageSource> source) {
        if (! textures) return false;
        SnapshotImportedTextureProvider provider(snapshot, source.clone());
        for (const auto& texture : textures->textures()) {
            const auto& spec = texture.spec;
            if (! spec.definition.valid()) return false;
            if (spec.request().kind == TextureRequestKind::Imported) {
                auto request = spec.request().clone();
                auto id      = snapshot.textureDescId(spec.request().name.as_str());
                if (! id) return false;
                auto record = snapshot.textureDesc(*id);
                if (! record || record->desc.resource.id() != spec.definition.id() ||
                    record->desc.resource.revision() != spec.definition.revision())
                    return false;
                request.source = Some(resource::TextureDefinitionId { id->index, id->generation });
                auto shape     = provider.Declare(request);
                if (shape.is_err() || ! spec.metadata || *shape != *spec.metadata) return false;
            } else if (spec.request().kind == TextureRequestKind::RenderTarget) {
                if (auto target = scene.RenderTarget(spec.request().name.as_str()))
                    if (! SameTextureRequest(
                            spec.request(),
                            MakeRenderTargetTextureRequest(spec.request().name.as_str(), **target)))
                        return false;
            }
        }
        for (auto& draw : draws)
            if (draw.source->finalizeResourceRequests(scene) != PassInvalidationNone) return false;
        for (auto& entry : resource_plan.textures) {
            if (entry.request().kind != TextureRequestKind::Imported) continue;
            auto id = snapshot.textureDescId(entry.request().name.as_str());
            if (! id) return false;
            auto record = snapshot.textureDesc(*id);
            if (! record || record->desc.resource.id() != entry.definition.id() ||
                record->desc.resource.revision() != entry.definition.revision())
                return false;
            entry.source = Some(resource::TextureDefinitionId { id->index, id->generation });
        }
        image_source = Some(rstd::move(source));
        return true;
    }

    Vec<PreparedPassDiagnostic>
    diagnostics(bool prepared, const vrento::vulkan::PreparedGraphicsResources* graphics,
                slice<vrento::vulkan::PassInput> compiled = {}) const {
        Vec<PreparedPassDiagnostic> result;
        if (! input_) return result;
        if (! compiled.is_empty() && compiled[usize()].scope() != input_->graph().scope())
            compiled = {};
        if (compiled.is_empty()) compiled = input_->descriptions();
        for (auto index : input_->graph().inspect().order) {
            const auto& node = input_->graph().passes()[usize(index)];
            Vec<String> releases;
            for (const auto& life : input_->graph().inspect().lifetimes)
                if (life.first != fg::invalid_index &&
                    input_->graph()
                            .passes()[usize(input_->graph().inspect().order[usize(life.last)])]
                            .id == node.id)
                    if (auto texture = textures->find(life.version.resource))
                        releases.push(texture->spec.key.clone());
            PassInvalidationFlags invalidation = PassInvalidationNone;
            for (const auto& entry : draws)
                if (entry.id == node.id) invalidation = entry.invalidation;
            PreparedPassDiagnostic value { .pass_id            = Some(fg::PassId(node.id)),
                                           .pass_name          = node.name.clone(),
                                           .invalidation_flags = invalidation,
                                           .release_textures   = rstd::move(releases) };
            for (const auto& desc : compiled)
                if (desc.execution().id == node.id) {
                    value.scope     = desc.scope();
                    value.revision  = desc.revision();
                    value.pass_kind = Some(fg::Serial(desc.execution().kind));
                    break;
                }
            if (auto source = draw(input_->graph().scope(), node.id)) {
                value.render_item      = (*source)->renderItemId();
                value.texture_requests = (*source)->textureRequestDiagnostics();
                value.prepared         = prepared;
                if (graphics && (*source)->parameters().pipeline_use) {
                    auto prepared = graphics->pipeline(*(*source)->parameters().pipeline_use);
                    if (prepared) {
                        const auto& pipeline                = **prepared;
                        value.pipeline_cache_key            = Some(pipeline.cache_key.clone());
                        value.pipeline_cache_hit            = pipeline.cache_hit;
                        value.pipeline_cache_observed_count = pipeline.cache_observed_count;
                        value.render_pass_cache_key = Some(pipeline.render_pass_key.clone());
                        value.render_pass_cache_hit = pipeline.render_pass_cache_hit;
                        value.render_pass_cache_observed_count =
                            pipeline.render_pass_cache_observed_count;
                    }
                }
            } else {
                if (textures) value.texture_requests = textures->textureRequestDiagnostics(node);
                value.prepared = prepared;
            }
            result.push(rstd::move(value));
        }
        return result;
    }

    // Diagnostics: the class a draw belongs to, for the OWE_GRAPH_DUMP breakdown.
    static auto classOf(const SceneDraw::Desc& desc) -> String {
        const auto output = desc.output.as_str();
        auto       has    = [&](ref<str> part) { return output.contains(part); };
        const char* view = desc.render_view == SceneRenderViewKind::Reflection ? "reflection" : "primary";
        if (desc.depth_only) {
            bool silent = ! desc.scissors.is_empty();
            for (const auto& rect : desc.scissors)
                if (rect.extent.width != 0 || rect.extent.height != 0) silent = false;
            return rstd::format("depth-only (shadow map) {} views={} instances={}",
                                silent ? "SILENT (empty scissor)" : "active",
                                desc.viewports.len(),
                                desc.instance_count);
        }
        if (output == "_rt_default"_str) return rstd::format("scene colour view={}", view);
        if (has("Composite"_str)) return rstd::format("layer composite view={}", view);
        if (has("copy"_str)) return rstd::format("snapshot copy view={}", view);
        return rstd::format("effect/intermediate pass view={}", view);
    }
    void countBlock(usize draw, bool identical) {
        if (draw >= draws.len()) return;
        auto key = classOf(draws[draw].source->parameters());
        for (auto& entry : class_counts)
            if (entry.key == key) {
                (identical ? entry.identical : entry.changed) += u64(1);
                return;
            }
        DrawClassCount entry { .key = rstd::move(key) };
        (identical ? entry.identical : entry.changed) += u64(1);
        class_counts.push(rstd::move(entry));
    }
    // Per class: draws per frame, and the blocks (per frame) that changed or equalled the last upload.
    void logDrawClasses(u64 frames) {
        Vec<DrawClassCount> draws_by_class;
        for (const auto& entry : draws) {
            auto key = classOf(entry.source->parameters());
            bool found {};
            for (auto& count : draws_by_class)
                if (count.key == key) {
                    count.draws += u64(1);
                    found = true;
                    break;
                }
            if (! found) draws_by_class.push(DrawClassCount { .key = rstd::move(key), .draws = u64(1) });
        }
        usize members {};
        for (const auto& entry : draws)
            if (entry.batch_member) ++members;
        rstd_error("draw classes: {} draws ({} recorded inside another draw's pass, {} passes), {} uniform blocks, over {} frames",
                   draws.len(), members, draws.len() - members, uniform_update_owners.len(), frames);
        for (const auto& count : draws_by_class) {
            u64 changed {}, identical {};
            for (const auto& block : class_counts)
                if (block.key == count.key) {
                    changed   = block.changed;
                    identical = block.identical;
                }
            rstd_error("  {} draws, blocks/frame changed {} identical {} : {}",
                       count.draws,
                       frames > u64(0) ? changed / frames : u64(),
                       frames > u64(0) ? identical / frames : u64(),
                       count.key);
        }
    }

    // Diagnostics (OWE_GRAPH_DUMP): for each point light, how many of its shadow casters are rigid
    // meshes (no skinning or morphing in their shadow material, so a bound from their vertex positions
    // holds) and how many of those lie wholly beyond the light's radius, where the light's falloff is
    // exactly zero and the caster cannot shadow anything it lights.
    void logShadowBounds(const Scene& scene) {
        struct Count {
            u64 draws {}, rigid {}, skinned {}, morphing {}, no_bound {}, beyond {};
        };
        auto definitions = scene.ShadowDefinitions();
        auto lights      = scene.Lights();
        Vec<Count> counts;
        for (usize d {}; d < definitions.len(); ++d) counts.push(Count {});
        for (const auto& entry : draws) {
            const auto& desc = entry.source->parameters();
            if (! desc.depth_only || desc.viewports.len() != usize(6)) continue;
            // which definition: the one whose first viewport is this draw's
            usize found = definitions.len();
            for (usize d {}; d < definitions.len(); ++d) {
                const auto& view = definitions[d].viewports[usize()];
                if (definitions[d].viewports.len() == usize(6) && view.x == f32(desc.viewports[usize()].x) &&
                    view.width == f32(desc.viewports[usize()].width) &&
                    view.y == f32(desc.viewports[usize()].y)) {
                    found = d;
                    break;
                }
            }
            if (found == definitions.len()) continue;
            auto& count = counts[found];
            ++count.draws;
            const auto* material = entry.source->sourceMaterial();
            auto*       node     = entry.source->sourceNode();
            if (material == nullptr || node == nullptr || node->Mesh() == nullptr) {
                ++count.no_bound;
                continue;
            }
            bool skinned {}, morphing {};
            if (material->customShader.variant.is_some()) {
                const auto& combos = material->customShader.variant->Description().resolved_combos;
                auto        on     = [&](ref<str> key) {
                    auto value = combos.get(key);
                    return value.is_some() && (**value).as_str() != "0"_str;
                };
                skinned  = on("SKINNING"_str);
                morphing = on("MORPHING"_str);
            }
            if (skinned) {
                ++count.skinned;
                continue;
            }
            if (morphing) {
                ++count.morphing;
                continue;
            }
            // a bound of the submesh's vertex positions
            const auto& submeshes = node->Mesh()->Submeshes();
            const auto  index     = usize(desc.submesh_index.to_primitive());
            if (index >= submeshes.len()) {
                ++count.no_bound;
                continue;
            }
            Eigen::Vector3d lo = Eigen::Vector3d::Constant(1e300), hi = Eigen::Vector3d::Constant(-1e300);
            bool            any {};
            for (const auto& vertices : submeshes[index].vertex_arrays) {
                auto offset = vertices.AttributeOffset("a_Position"_str);
                if (offset.is_none()) continue;
                const float* data   = vertices.Data();
                const usize  stride = vertices.OneSize();
                for (usize v {}; v < vertices.VertexCount(); ++v) {
                    const float* p = data + (v * stride + *offset).to_primitive();
                    for (int a = 0; a < 3; ++a) {
                        lo[a] = std::min<double>(lo[a], p[a]);
                        hi[a] = std::max<double>(hi[a], p[a]);
                    }
                    any = true;
                }
            }
            if (! any) {
                ++count.no_bound;
                continue;
            }
            ++count.rigid;
            const Eigen::Vector3d center_local = (lo + hi) * 0.5;
            const double          radius_local = ((hi - lo) * 0.5).norm();
            Eigen::Matrix4d       model        = node->ModelTrans() * node->GeometryTransform() * node->Mesh()->GeometryTransform();
            const Eigen::Vector3d center       = (model * center_local.homogeneous()).head<3>();
            const double          scale        = model.block<3, 3>(0, 0).norm(); // Frobenius: at least the largest stretch
            const double          radius       = radius_local * scale;
            // this definition's light
            const SceneLight* light {};
            for (const auto& candidate : lights)
                if (candidate->desc().shadow_view >= i32() &&
                    u32(rstd::as_cast<rstd::uint32_t>(candidate->desc().shadow_view)) == definitions[found].view_offset)
                    light = candidate.as_ptr().as_raw_ptr();
            if (light == nullptr || light->node() == nullptr) continue;
            const Eigen::Vector3d position = light->node()->ModelTrans().block<3, 1>(0, 3);
            if ((center - position).norm() - radius > static_cast<double>(light->radius()) * (1.0 + 1e-6) + 1e-9)
                ++count.beyond;
        }
        for (usize d {}; d < definitions.len(); ++d)
            if (counts[d].draws > u64(0))
                rstd_error("point light shadow definition {}: {} casters; rigid {} (of them wholly beyond the light's radius {}); skinned {}; morphing {}; no bound {}",
                           d, counts[d].draws, counts[d].rigid, counts[d].beyond, counts[d].skinned,
                           counts[d].morphing, counts[d].no_bound);
    }

    bool update(const SceneFrame& frame, VkExtent2D extent,
                ref<dyn<SceneTextureAnimationView>> textures, RenderingResources& rr,
                SceneRenderUpdateProgress& progress) {
        auto buffer_writer = dyn<resource::BufferContentWriter>::from_ref(rr.resources);
        SceneRenderUniformFrameContext frame_context(
            frame,
            { static_cast<float>(extent.width), static_cast<float>(extent.height) },
            textures);
        auto context = dyn<UniformBufferFrameContext>::from_ref(frame_context);
        static const bool diagnostics = std::getenv("OWE_GRAPH_DUMP") != nullptr;
        for (; progress.uniforms < uniform_update_owners.len(); ++progress.uniforms) {
            auto& binding = uniform_update_owners[progress.uniforms];
            const auto before = diagnostics ? vrento::uniform_update_stats() : vrento::UniformUpdateStats {};
            auto  result  = binding->Update(context.as_ref(), buffer_writer.as_mut_ref());
            if (diagnostics && result.is_ok() && progress.uniforms < uniform_draw.len()) {
                const auto after = vrento::uniform_update_stats();
                countBlock(uniform_draw[progress.uniforms],
                           after.identical > before.identical);
            }
            if (result.is_err()) {
                auto error = rstd::move(result).unwrap_err_unchecked();
                rstd_error("update uniform buffer failed: {}", error.message.as_str());
                return false;
            }
        }
        auto graphics = dyn<resource_registry::GraphicsResourcePreparer>::from_ref(rr.resources);
        for (; progress.draws < draws.len(); ++progress.draws) {
            auto&                 entry = draws[progress.draws];
            const auto&                  uses  = entry.source->resourceUses();
            PreparedPassResources resources(rr.resources.Prepared(), uses);
            DrawUpdateContext     update_context {
                .buffers   = buffer_writer.as_mut_ref(),
                .resources = ref<PreparedPassResources>::from_raw_parts(&resources),
                .graphics  = graphics.as_mut_ref(),
                .textures  = textures
            };
            if (! entry.source->update(update_context)) return false;
        }
        for (auto& entry : draws) {
            entry.source->acknowledgeGeometry();
            entry.invalidation &= ~ToPassInvalidationFlags(PassInvalidation::Content);
        }
        return true;
    }

    auto captureFrame(RenderingResources&, const vrento::vulkan::CompiledGraph&,
                      const vrento::vulkan::TextureOutput&, vrento::vulkan::SurfaceTarget,
                      Option<resource::DescriptorBindingHandle>)
        -> Result<vrento::vulkan::GraphFrameRequest, vrento::vulkan::GraphExecutionError>;
};
} // namespace owe::vulkan
