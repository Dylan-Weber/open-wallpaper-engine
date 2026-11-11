module;
#include <rstd/macro.hpp>
module wescene.vulkan_render;
import rstd.log;
using namespace rstd::prelude;
using namespace owe::vulkan;
namespace vk = vrento::vulkan;
namespace fg = vrento::fg;

auto SceneRenderState::captureFrame(
    RenderingResources& rr, const vk::CompiledGraph& compiled, const vk::TextureOutput& output,
    vk::SurfaceTarget target, Option<resource::DescriptorBindingHandle> global_descriptor_binding)
    -> Result<vk::GraphFrameRequest, vk::GraphExecutionError> {
    auto failure = [] {
        return Err(vk::GraphExecutionError { vk::GraphExecutionStage::Prepare });
    };
    if (! input_ || compiled.description().scope() != input_->graph().scope()) return failure();
    auto& resources = rr.resources;
    auto& prepared  = resources.Prepared();
    auto  session   = resources.TextureContext().session();
    auto  captured  = output.capture(compiled,
                                     surface.resource,
                                     output_pass,
                                     release_pass,
                                     rstd::move(target),
                                     rr.scopes.clone());
    if (captured.is_err()) return Err(captured.unwrap_err());
    auto                      request = captured.unwrap();
    auto&                     frames  = request.parameters;
    Vec<vk::TextureSelection> selections;
    // every draw's frame data first: the members of a batch join their leader's, which is the pass
    Vec<Arc<ShaderDrawInput>> snapshots;
    for (const auto& draw : draws) {
        const auto&           uses = draw.source->resourceUses();
        PreparedPassResources selected(prepared, uses);
        DrawBindingContext    context {
            .resources         = ref<PreparedPassResources>::from_raw_parts(&selected),
            .global_descriptor = global_descriptor_binding
                                     ? prepared.Resolve(*global_descriptor_binding)
                                     : None<ref<resource_registry::PreparedDescriptorBinding>>(),
            .session           = session
        };
        auto value = draw.source->frameData(context);
        if (! value) return failure();
        auto snapshot = value.unwrap();
        for (usize i {}; i < snapshot->texture_uses.len(); ++i)
            selections.push({ snapshot->texture_uses[i], snapshot->textures[i] });
        snapshots.push(rstd::move(snapshot));
    }
    for (usize index {}; index < draws.len(); ++index) {
        const auto& draw = draws[index];
        if (draw.batch_member) continue;
        auto desc = compiled.description(draw.id);
        if (! desc || ! (*desc)->get<vk::GraphicsDrawDesc>()) return failure();
        auto snapshot = rstd::move(snapshots[index]);
        for (usize member = index + usize(1); member < draws.len() && draws[member].batch_member;
             ++member) {
            vk::GraphicsSubDraw sub;
            auto&               source = *snapshots[member];
            sub.descriptors            = rstd::move(source.descriptors);
            sub.vertices               = rstd::move(source.vertices);
            sub.buffers                = rstd::move(source.buffers);
            sub.indices                = rstd::move(source.indices);
            sub.textures               = rstd::move(source.textures);
            sub.samplers               = rstd::move(source.samplers);
            sub.draws                  = rstd::move(source.draws);
            sub.instances              = source.instances;
            sub.visible                = source.visible;
            if (std::getenv("OWE_SHADOW_BATCH_DESC") != nullptr) {
                auto dump = [](const char* who, const auto& list) {
                    for (const auto& d : list)
                        rstd_error("  {} set_index {} backend {} set {} layout {} images {} buffers {}", who,
                                   d.set_index, static_cast<int>(d.backend),
                                   d.set.is_some() && d.set->valid() ? reinterpret_cast<unsigned long>(d.set->handle) : 0ul,
                                   d.layout.index, d.images.len().to_primitive(), d.buffers.len().to_primitive());
                };
                rstd_error("batch pass {}: leader descriptors {} member descriptors {} (vertices {}/{} buffers {}/{})", index.to_primitive(),
                           snapshot->descriptors.len().to_primitive(), sub.descriptors.len().to_primitive(),
                           snapshot->vertices.len().to_primitive(), sub.vertices.len().to_primitive(),
                           snapshot->buffers.len().to_primitive(), sub.buffers.len().to_primitive());
                dump("leader", snapshot->descriptors);
                dump("member", sub.descriptors);
            }
            snapshot->more.push(rstd::move(sub));
        }
        auto frame = compiled.frame<vk::GraphicsDrawPass>(
            draw.id,
            (*desc)->revision(),
            rstd::move(static_cast<vk::GraphicsFrameData&>(*snapshot)));
        if (frame.is_err()) return Err(frame.unwrap_err());
        frames.push(frame.unwrap());
    }
    auto bound = vk::capture_resources(
        compiled.input().resources(), prepared, selections.as_slice(), request);
    if (bound.is_err()) return Err(bound.unwrap_err());
    return Ok(rstd::move(request));
}
