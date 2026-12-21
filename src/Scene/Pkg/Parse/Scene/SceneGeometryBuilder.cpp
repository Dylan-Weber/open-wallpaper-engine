module;

#include <cmath>

module wescene.pkg.parse;
import :scene_context;
import eigen;
import wescene.pkg.spec_names;
import rstd;
import wescene.scene;
import wescene.path;

using namespace rstd::prelude;
using namespace owe;
using namespace Eigen;

namespace owe
{

using DirectDrawQuad = array<array<float, 2>, 4>;

void GenCardMesh(SceneMesh& mesh, const array<float, 2> size, const array<float, 2> mapRate,
                 const Vector3f& position_offset, const array<float, 2> texcoord_inset) {
    float left   = -(size[usize()] / 2.0f) + position_offset.x();
    float right  = size[usize()] / 2.0f + position_offset.x();
    float bottom = -(size[usize(1)] / 2.0f) + position_offset.y();
    float top    = size[usize(1)] / 2.0f + position_offset.y();
    float z      = 0.0f;

    float tw = mapRate[usize()], th = mapRate[usize(1)];
    float u0 = texcoord_inset[usize()], v0 = texcoord_inset[usize(1)];
    tw -= u0;
    th -= v0;

    // clang-format off
	const rstd::array<float, 12> pos = {
		left,  top, z,
		left, bottom, z,
		right,  top, z,
		right, bottom, z,
	};
	const rstd::array<float, 8> texCoord = {
		u0, v0,
		u0, th,
		tw, v0,
		tw, th,
	};
    // clang-format on

    SceneVertexArray vertex(MakeAttrSet({ VAttr::Position, VAttr::TexCoord }), usize(4));
    vertex.SetVertex(WE_IN_POSITION, pos.as_slice());
    vertex.SetVertex(WE_IN_TEXCOORD, texCoord.as_slice());
    mesh.AddVertexArray(rstd::move(vertex));
}

void GenPathDeformMesh(SceneMesh& mesh, const path::PathDeformStrip& strip,
                       const Matrix4f& to_layer) {
    // Wallpaper Engine's vertex (0x38 bytes): position, normal, tangent4, texcoord, texcoord C1,
    // packed tight
    auto tight = [](VertexAttrSpec spec) {
        spec.padding = false;
        return spec;
    };
    SceneVertexArray vertex(MakeAttrSet({ tight(VAttr::Position),
                                          tight(VAttr::Normal),
                                          tight(VAttr::Tangent4),
                                          tight(VAttr::TexCoord),
                                          tight(VAttr::TexCoordC1) }),
                            strip.vertices.len());
    const Matrix3f linear = to_layer.topLeftCorner<3, 3>();
    // a normal turns by the inverse transpose; a singular layer matrix leaves them be
    const Matrix3f normal_matrix =
        std::abs(linear.determinant()) > 1e-12f ? Matrix3f(linear.inverse().transpose()) : linear;
    for (usize index {}; index < strip.vertices.len(); ++index) {
        const auto&    source   = strip.vertices[index];
        const Vector3f position = (to_layer * source.position.homogeneous()).head<3>();
        const Vector3f normal   = (normal_matrix * source.normal).normalized();
        const Vector3f tangent  = (linear * source.tangent.head<3>()).normalized();
        const array<float, 14> data { position.x(),     position.y(),     position.z(),
                                      normal.x(),       normal.y(),       normal.z(),
                                      tangent.x(),      tangent.y(),      tangent.z(),
                                      source.tangent.w(), source.uv.x(),  source.uv.y(),
                                      source.distance.x(), source.distance.y() };
        vertex.SetVertexs(index, data.as_slice());
    }
    mesh.AddVertexArray(rstd::move(vertex));
    mesh.AddIndexArray(SceneIndexArray(strip.indices.as_slice()));
}

void ReplacePathDeformMesh(SceneMesh& mesh, const path::PathDeformStrip& strip,
                           const Matrix4f& to_layer) {
    if (mesh.Submeshes().is_empty()) {
        GenPathDeformMesh(mesh, strip, to_layer);
        mesh.SetLayoutDirty();
        return;
    }
    SceneMesh fresh;
    GenPathDeformMesh(fresh, strip, to_layer);
    auto& target = mesh.Submeshes()[usize()];
    auto& source = fresh.Submeshes()[usize()];
    // the same number of vertices and indices: the buffers keep their layout and take the new data
    if (target.vertex_arrays.len() == usize(1) && target.index_arrays.len() == usize(1) &&
        target.vertex_arrays[usize()].VertexCount() == source.vertex_arrays[usize()].VertexCount() &&
        target.index_arrays[usize()].DataCount() == source.index_arrays[usize()].DataCount()) {
        auto& vertex = source.vertex_arrays[usize()];
        auto& index  = source.index_arrays[usize()];
        target.vertex_arrays[usize()].SetVertexs(
            usize(), slice<float>::from_raw_parts(vertex.Data(), vertex.DataSize()));
        target.index_arrays[usize()].Assign(
            usize(), slice<rstd::uint32_t>::from_raw_parts(index.Data(), index.DataCount()));
        mesh.SetDirty();
        return;
    }
    target.vertex_arrays = rstd::move(source.vertex_arrays);
    target.index_arrays  = rstd::move(source.index_arrays);
    mesh.SetLayoutDirty();
}

auto ReadDirectDrawQuad(const wpscene::Material& material) -> Option<DirectDrawQuad> {
    constexpr array<ref<str>, 4> names { "point0"_str, "point1"_str, "point2"_str, "point3"_str };
    DirectDrawQuad               points {};
    for (usize index {}; index < points.len(); ++index) {
        auto value = material.constantshadervalues.get(names[index]);
        if (value.is_none() || (*value)->len() != usize(2) ||
            ! f32((**value)[usize()]).is_finite() || ! f32((**value)[usize(1)]).is_finite()) {
            return None();
        }
        points[index] = { (**value)[usize()], (**value)[usize(1)] };
    }
    return Some(points);
}

void GenDirectDrawQuadMesh(SceneMesh& mesh, float edge, const DirectDrawQuad& points) {
    const auto position = [&](usize index) {
        return array<float, 3> { (points[index][usize()] - 0.5f) * edge,
                                 (0.5f - points[index][usize(1)]) * edge,
                                 0.0f };
    };
    const auto             p0 = position(usize());
    const auto             p1 = position(usize(1));
    const auto             p2 = position(usize(2));
    const auto             p3 = position(usize(3));
    const array<float, 12> positions {
        p0[usize()], p0[usize(1)], p0[usize(2)], p1[usize()], p1[usize(1)], p1[usize(2)],
        p2[usize()], p2[usize(1)], p2[usize(2)], p3[usize()], p3[usize(1)], p3[usize(2)],
    };
    const array<float, 8> tex_coords {
        points[usize()][usize()],   points[usize()][usize(1)],  points[usize(1)][usize()],
        points[usize(1)][usize(1)], points[usize(2)][usize()],  points[usize(2)][usize(1)],
        points[usize(3)][usize()],  points[usize(3)][usize(1)],
    };
    const array<rstd::uint32_t, 6> indices { 0u, 2u, 1u, 0u, 3u, 2u };

    SceneVertexArray vertex(MakeAttrSet({ VAttr::Position, VAttr::TexCoord }), usize(4));
    vertex.SetVertex(WE_IN_POSITION, positions.as_slice());
    vertex.SetVertex(WE_IN_TEXCOORD, tex_coords.as_slice());
    mesh.AddVertexArray(rstd::move(vertex));
    mesh.AddIndexArray(SceneIndexArray(indices.as_slice()));
}

void SetParticleMesh(SceneMesh& mesh, u32 count, bool thick_format,
                     bool geometry_shader_supported) {
    if (geometry_shader_supported) {
        auto specs =
            thick_format
                ? MakeAttrSet(
                      { VAttr::Position, VAttr::TexCoordVec4, VAttr::Color, VAttr::TexCoordVec4C1 })
                : MakeAttrSet({ VAttr::Position, VAttr::TexCoordVec4, VAttr::Color });
        mesh.SetPrimitive(MeshPrimitive::POINT);
        mesh.AddVertexArray(SceneVertexArray(rstd::move(specs), rstd::as_cast<usize>(count)));
        mesh.GetVertexArray(usize(0)).SetOption(WE_CB_THICK_FORMAT, thick_format);
        mesh.GetVertexArray(usize(0)).SetOption(WE_CB_GS_ENABLED, true);
        return;
    }
    // Geometry-less path (WE's native GS_ENABLED=0 shader variant): the CPU
    // expands each particle into a 4-vertex quad (per-corner TexCoordVec4 +
    // a_TexCoordC2), 6 indices per particle — the macOS replacement for the
    // geometry-shader billboard expansion (no Metal driver supports it).
    auto specs =
        thick_format
            ? MakeAttrSet({ VAttr::Position,
                            VAttr::TexCoordVec4,
                            VAttr::TexCoordC2,
                            VAttr::Color,
                            VAttr::TexCoordVec4C1 })
            : MakeAttrSet(
                  { VAttr::Position, VAttr::TexCoordVec4, VAttr::TexCoordC2, VAttr::Color });
    mesh.SetPrimitive(MeshPrimitive::TRIANGLE);
    mesh.AddVertexArray(
        SceneVertexArray(rstd::move(specs), rstd::as_cast<usize>(count) * usize(4)));
    auto& vertices = mesh.GetVertexArray(usize(0));
    vertices.SetOption(WE_CB_THICK_FORMAT, thick_format);
    vertices.SetOption(WE_CB_GS_ENABLED, false);
    const auto particle_count = rstd::as_cast<usize>(count);
    auto       indices        = Vec<rstd::uint32_t>::with_capacity(particle_count * usize(6));
    for (usize particle {}; particle < particle_count; ++particle) {
        const auto base = rstd::as_cast<u32>(particle * usize(4)).to_primitive();
        // 0 1 3 / 1 2 3 — matches the old port's quad triangulation.
        const array<rstd::uint32_t, 6> quad { base,      base + 1u, base + 3u,
                                              base + 1u, base + 2u, base + 3u };
        indices.extend_from_slice(quad.as_slice());
    }
    mesh.AddIndexArray(SceneIndexArray(indices.as_slice()));
}

void SetRopeParticleMesh(SceneMesh& mesh, const wpscene::Particle& particle, u32 count,
                         bool thick_format, bool trail_renderer, bool geometry_shader_supported) {
    (void)particle;
    if (geometry_shader_supported) {
        auto specs = thick_format ? MakeAttrSet({ VAttr::PositionVec4,
                                                  VAttr::TexCoordVec4,
                                                  VAttr::TexCoordVec4C1,
                                                  VAttr::TexCoordVec4C2,
                                                  VAttr::TexCoordVec4C3,
                                                  VAttr::Color })
                                  : MakeAttrSet({ VAttr::PositionVec4,
                                                  VAttr::TexCoordVec4,
                                                  VAttr::TexCoordVec4C1,
                                                  VAttr::TexCoordVec3C2,
                                                  VAttr::Color });
        mesh.SetPrimitive(MeshPrimitive::POINT);
        mesh.AddVertexArray(SceneVertexArray(rstd::move(specs), rstd::as_cast<usize>(count)));
        mesh.GetVertexArray(usize(0)).SetOption(
            trail_renderer ? WE_PRENDER_ROPE_TRAIL : WE_PRENDER_ROPE, true);
        mesh.GetVertexArray(usize(0)).SetOption(WE_CB_THICK_FORMAT, thick_format);
        mesh.GetVertexArray(usize(0)).SetOption(WE_CB_GS_ENABLED, true);
        return;
    }
    // Geometry-less rope: 4 vertices per trail point (per-corner UVs in
    // a_TexCoordC3/C4), 6 indices per segment quad — old-port CPU expansion.
    auto specs = thick_format ? MakeAttrSet({ VAttr::PositionVec4,
                                              VAttr::TexCoordVec4,
                                              VAttr::TexCoordVec4C1,
                                              VAttr::TexCoordVec4C2,
                                              VAttr::TexCoordVec4C3,
                                              VAttr::TexCoordC4,
                                              VAttr::Color })
                              : MakeAttrSet({ VAttr::PositionVec4,
                                              VAttr::TexCoordVec4,
                                              VAttr::TexCoordVec4C1,
                                              VAttr::TexCoordVec3C2,
                                              VAttr::TexCoordC3,
                                              VAttr::Color });
    mesh.SetPrimitive(MeshPrimitive::TRIANGLE);
    mesh.AddVertexArray(
        SceneVertexArray(rstd::move(specs), rstd::as_cast<usize>(count) * usize(4)));
    auto& vertices = mesh.GetVertexArray(usize(0));
    vertices.SetOption(trail_renderer ? WE_PRENDER_ROPE_TRAIL : WE_PRENDER_ROPE, true);
    vertices.SetOption(WE_CB_THICK_FORMAT, thick_format);
    vertices.SetOption(WE_CB_GS_ENABLED, false);
    const auto point_count = rstd::as_cast<usize>(count);
    auto       indices     = Vec<rstd::uint32_t>::with_capacity(point_count * usize(6));
    for (usize point {}; point < point_count; ++point) {
        const auto                     base = rstd::as_cast<u32>(point * usize(4)).to_primitive();
        const array<rstd::uint32_t, 6> quad { base,      base + 1u, base + 3u,
                                              base + 1u, base + 2u, base + 3u };
        indices.extend_from_slice(quad.as_slice());
    }
    mesh.AddIndexArray(SceneIndexArray(indices.as_slice()));
}

} // namespace owe
