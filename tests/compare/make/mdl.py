"""Test wallpapers' binary files: a cube in Wallpaper Engine's static mesh format (MDLV0017), and textures (TEXV0005).
"""
import math
import struct


def cube_mdl(material, size=1.0, lightmap=False):
    """A cube of edge 2*size centred on the origin, one quad per face. With
    lightmap, vertices carry a second texcoord (vertex flag 39)."""
    faces = [  # normal, tangent, and the 4 corners in counter-clockwise order
        ((0, 0, 1), (1, 0, 0), [(-1, -1, 1), (1, -1, 1), (1, 1, 1), (-1, 1, 1)]),
        ((0, 0, -1), (-1, 0, 0), [(1, -1, -1), (-1, -1, -1), (-1, 1, -1), (1, 1, -1)]),
        ((1, 0, 0), (0, 0, -1), [(1, -1, 1), (1, -1, -1), (1, 1, -1), (1, 1, 1)]),
        ((-1, 0, 0), (0, 0, 1), [(-1, -1, -1), (-1, -1, 1), (-1, 1, 1), (-1, 1, -1)]),
        ((0, 1, 0), (1, 0, 0), [(-1, 1, 1), (1, 1, 1), (1, 1, -1), (-1, 1, -1)]),
        ((0, -1, 0), (1, 0, 0), [(-1, -1, -1), (1, -1, -1), (1, -1, 1), (-1, -1, 1)]),
    ]
    uvs = [(0, 0), (1, 0), (1, 1), (0, 1)]
    vertices, indices = b'', b''
    for f, (normal, tangent, corners) in enumerate(faces):
        for corner, uv in zip(corners, uvs):
            position = [c * size for c in corner]
            vertices += struct.pack('<12f', *position, *normal, *tangent, 1.0, *uv)
            if lightmap:
                vertices += struct.pack('<2f', *uv)
        base = f * 4
        for i in (0, 1, 2, 0, 2, 3):
            indices += struct.pack('<H', base + i)

    flags = 39 if lightmap else 15
    data = b'MDLV0017\0' + struct.pack('<iiI', flags, 1, 1)
    data += material.encode() + b'\0' + struct.pack('<i', 0)
    data += struct.pack('<6f', -size, -size, -size, size, size, size) + struct.pack('<i', flags)
    data += struct.pack('<I', len(vertices)) + vertices
    data += struct.pack('<I', len(indices)) + indices
    return data


# texture formats, as Wallpaper Engine numbers them
RGBA8888 = 0
RG88 = 8
R8 = 9


def tex(width, height, pixels, format=RGBA8888):
    """A texture of one uncompressed image without mipmaps: `pixels` row by row, 4 bytes a pixel for RGBA8888, 2 for
    RG88, 1 for R8."""
    channels = {RGBA8888: 4, RG88: 2, R8: 1}[format]
    assert len(pixels) == width * height * channels
    data = b'TEXV0005\0TEXI0001\0' + struct.pack('<7I', format, 0, width, height, width, height, 0)
    # one image (FreeImage format -1: raw) with one mipmap, not compressed
    data += b'TEXB0003\0' + struct.pack('<Ii', 1, -1) + struct.pack('<I', 1)
    data += struct.pack('<IIII', width, height, 0, len(pixels)) + struct.pack('<I', len(pixels)) + bytes(pixels)
    return data



def tex_mips(levels):
    """An uncompressed RGBA8888 texture with mipmaps: `levels` are (width, height, pixels) from the largest down."""
    width, height = levels[0][0], levels[0][1]
    data = b'TEXV0005\0TEXI0001\0' + struct.pack('<7I', RGBA8888, 0, width, height, width, height, 0)
    data += b'TEXB0003\0' + struct.pack('<Ii', 1, -1) + struct.pack('<I', len(levels))
    for w, h, pixels in levels:
        assert len(pixels) == w * h * 4
        data += struct.pack('<IIII', w, h, 0, len(pixels)) + struct.pack('<I', len(pixels)) + bytes(pixels)
    return data

def puppet_mdl(material, vertices, indices, bones, animations=(), shading=False, sim_type=0, graph=None):
    """A skinned mesh with its skeleton (MDLV0013, MDLS0001) and animations (MDLA0001).

    vertices: (x, y, z, u, v, [4 bone numbers], [4 weights]) each; indices: triangles' vertex numbers;
    bones: (name, parent bone number or None, (x, y, z[, angle about z in radians]) the bone's place in its parent[, the bone's physics as
    Wallpaper Engine writes it, a JSON string]) each;
    animations: (name, fps, [per bone: [per frame: (position, angle in radians, scale)]]) each, every bone with the
    same number of frames;
    graph: the bytes of Wallpaper Engine 2.9's animation graph (animation_graph()): the animations are then saved as
    MDLA0007 and the graph ends the block."""
    flags = 0x1 | 0x8 | 0x800000 | 0x1000000  # positions, texture coordinates, bone numbers and weights
    if shading:
        flags |= 0x2 | 0x4  # and a normal and a tangent
    data = b'MDLV0013\0' + struct.pack('<iII', flags, 1, 1)
    data += material.encode() + b'\0' + struct.pack('<I', 0)
    body = b''
    for x, y, z, u, v, blend, weight in vertices:
        body += struct.pack('<3f', x, y, z)
        if shading:
            body += struct.pack('<3f', 0, 0, 1) + struct.pack('<4f', 1, 0, 0, 1)
        body += struct.pack('<4I', *blend) + struct.pack('<4f', *weight)
        body += struct.pack('<2f', u, v)
    data += struct.pack('<I', len(body)) + body
    data += struct.pack('<I', len(indices) * 6)
    for triangle in indices:
        data += struct.pack('<3H', *triangle)

    skeleton = b''
    for name, parent, place, *simulation in bones:
        x, y, z = place[:3]
        c, s = (math.cos(place[3]), math.sin(place[3])) if len(place) > 3 else (1, 0)  # the bone's own angle, if given
        matrix = (c, s, 0, 0, -s, c, 0, 0, 0, 0, 1, 0, x, y, z, 1)  # columns, the translation last
    for name, parent, (x, y, z), *simulation in bones:
        matrix = (1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, x, y, z, 1)  # columns, the translation last
        # a bone with physics has simulation type 1 (as in Wallpaper Engine's own files)
        kind = 1 if simulation and simulation[0] else sim_type
        skeleton += name.encode() + b'\0' + struct.pack('<iII', kind, 0xFFFFFFFF if parent is None else parent, 64)
        skeleton += struct.pack('<16f', *matrix) + (simulation[0] if simulation else '').encode() + b'\0'
    head = b'MDLS0001\0'
    data += head + struct.pack('<IHH', len(data) + len(head) + 8 + len(skeleton), len(bones), 0) + skeleton

    if animations:
        track = b''
        for number, (name, fps, bone_frames, *extra) in enumerate(animations):
            frames = len(bone_frames[0])
            flags = extra[0] if extra else 0  # an MDLA0007 animation's flags: root motion is 0x800 (x), 0x1000 (y), 0x2000 (z), 0x8000 (yaw)
            root_bone = extra[1] if len(extra) > 1 else None  # the root bone of its source clip, which root motion needs
            mode = extra[2] if len(extra) > 2 else 'loop'  # 'loop', 'mirror' or 'single'
            if root_bone is not None:
                flags |= 1
            track += struct.pack('<iI', 1 + number, 0)
            track += name.encode() + b'\0' + mode.encode() + b'\0' + struct.pack('<fiII', fps, frames - 1, flags, len(bones))
            for frames_of_bone in bone_frames:
                values = b''.join(struct.pack('<9f', *position, *angle, *scale)
                                  for position, angle, scale in frames_of_bone)
                track += struct.pack('<iI', 0, len(values)) + values
            if graph is not None:
                # MDLA0007: no texture channels, no curves, no morph events, the bounding box, no scalar
                # curves; then the source clip, the events and the record's padding
                track += struct.pack('<I', 0) + b'\0' + b'\0' + struct.pack('<6f', 0, 0, 0, 0, 0, 0) + b'\0'
                if root_bone is not None:
                    track += struct.pack('<HIIIi', 0, 0, frames - 1, 0, root_bone)
            track += struct.pack('<I', 0)  # no events
            if graph is not None:
                track += struct.pack('<I', 0)
        head = b'MDLA0007\0' if graph is not None else b'MDLA0001\0'
        if graph is not None:
            track += graph
        data += head + struct.pack('<II', len(data) + len(head) + 8 + len(track), len(animations)) + track
    return data


def quad_mdl(material, size=1.0, normal=(0, 0, 1), tangent=(1, 0, 0)):
    """A single square of edge 2*size in the xy plane, facing `normal` (counter-clockwise from there): a one-sided
    surface, as a wall or a ceiling is in a game's level."""
    corners = [(-1, -1, 0), (1, -1, 0), (1, 1, 0), (-1, 1, 0)]
    uvs = [(0, 0), (1, 0), (1, 1), (0, 1)]
    vertices, indices = b'', b''
    for corner, uv in zip(corners, uvs):
        position = [c * size for c in corner]
        vertices += struct.pack('<12f', *position, *normal, *tangent, 1.0, *uv)
    for i in (0, 1, 2, 0, 2, 3):
        indices += struct.pack('<H', i)
    data = b'MDLV0017\0' + struct.pack('<iiI', 15, 1, 1)
    data += material.encode() + b'\0' + struct.pack('<I', 0)
    data += struct.pack('<6f', -size, -size, 0, size, size, 0)
    data += struct.pack('<I', 15) + struct.pack('<I', len(vertices)) + vertices
    data += struct.pack('<I', len(indices)) + indices
    return data


def quads_mdl(parts, normal=(0, 0, 1), tangent=(1, 0, 0)):
    """One model of several squares in the xy plane, each its own mesh with its own material: `parts` are
    (material, size, (x, y)) in mesh order, a square of edge 2*size centred at x, y (a game level's model is many
    meshes, one a material)."""
    corners = [(-1, -1), (1, -1), (1, 1), (-1, 1)]
    uvs = [(0, 0), (1, 0), (1, 1), (0, 1)]
    data = b'MDLV0017\0' + struct.pack('<iiI', 15, 1, len(parts))
    for material, size, (cx, cy) in parts:
        vertices, indices = b'', b''
        for (x, y), uv in zip(corners, uvs):
            vertices += struct.pack('<12f', cx + x * size, cy + y * size, 0, *normal, *tangent, 1.0, *uv)
        for i in (0, 1, 2, 0, 2, 3):
            indices += struct.pack('<H', i)
        data += material.encode() + b'\0' + struct.pack('<I', 0)
        data += struct.pack('<6f', cx - size, cy - size, 0, cx + size, cy + size, 0)
        data += struct.pack('<I', 15) + struct.pack('<I', len(vertices)) + vertices
        data += struct.pack('<I', len(indices)) + indices
    return data


def animation_graph(parameters=(), blends=(), machines=()):
    """The animation graph that ends a MDLA0007 block (wpe-parity-comparer/compare/ANIMATION_2_9.md).

    parameters: (id, name, default, min, max) each;
    blends: (id, name, parameter x, parameter y or None, [(animation, x, y)], [(a, b, c) triangles], [(a, b) edges]) each,
    two-dimensional when parameter y is given;
    machines: (id, name, default target, [(id, name, entry state)], [state], [transition], [event names]) each, a
    state being (id, name, source, rate, reps min, reps max, flags, first transition, transition count, event start,
    enter events, exit events) and a transition (id, trigger or None, destination, blend, weight, flags, a, b, name)."""
    data = struct.pack('<I', len(machines))
    for ident, name, default_target, targets, states, transitions, events in machines:
        data += struct.pack('<Q', ident) + name.encode() + b'\0'
        data += struct.pack('<IIIH', default_target, len(targets), len(states), len(transitions))
        for target_id, target_name, entry in targets:
            data += struct.pack('<Q', target_id) + target_name.encode() + b'\0' + struct.pack('<I', entry)
        for state_id, state_name, source, rate, reps_min, reps_max, flags, first, count, event_start, enter, leave in states:
            data += struct.pack('<Q', state_id) + state_name.encode() + b'\0'
            data += struct.pack('<IfIIIHHHBB', source, rate, reps_min, reps_max, flags, first, count, event_start, enter, leave)
        for tid, trigger, destination, blend, weight, flags, a, b, tname in transitions:
            data += struct.pack('<QIIffIff', tid, 0xFFFFFFFF if trigger is None else trigger, destination, blend, weight,
                                flags, a, b) + tname.encode() + b'\0'
        for event in events:
            data += event.encode() + b'\0'
    data += struct.pack('<I', len(parameters))
    for ident, name, default, low, high in parameters:
        data += struct.pack('<Q', ident) + name.encode() + b'\0' + struct.pack('<fff', default, low, high)
    data += struct.pack('<I', len(blends))
    for ident, name, x, y, samples, triangles, edges in blends:
        data += struct.pack('<Q', ident) + name.encode() + b'\0'
        data += struct.pack('<IIIIIII', 0 if y is None else 1, x, 0xFFFFFFFF if y is None else y, len(samples), 0,
                            len(triangles), len(edges))
        for animation, sx, sy in samples:
            data += struct.pack('<Iff', animation, sx, sy)
        for triangle in triangles:
            data += struct.pack('<3I', *triangle)
        for edge in edges:
            data += struct.pack('<2I', *edge)
    return data
