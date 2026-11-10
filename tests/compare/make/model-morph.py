# model-morph: a skinned strip as a 3D model object (generic4) whose blend shapes move its vertices. Wallpaper Engine
# morphs a model's positions by scale x weight x offset and its normals by normalize(n + 3.465 x sum(normal offset x
# weight)); nothing morphs the tangents or the alpha. The strips: a shape at weight 1 and 0.5 (the last column is not
# morphed); two shapes that add up; offsets without the alpha flag (0x1000, which an image puppet needs to fill its
# morph texture: whether a model needs it too is part of what this probe measures); and two lit strips, one whose
# shape turns the normals (0x400) and one that keeps them, under a directional light.
w = Scene3D('model-morph', "a 3D model's blend shapes", ambient='0.15 0.15 0.15', clear='0 0 0')
columns = 9
width, height = 6.0, 1.0
vertices, indices = strip_mesh(width=width, height=height, columns=columns)
# the shapes move every vertex but the last column's two
index = [0 if number % columns == columns - 1 else 1 + (number // columns) * (columns - 1) + number % columns
         for number in range(len(vertices))]
count = max(index)
still = [((0, 0, 0), (0, 0, 0), (1, 1, 1))] * 4
bones = [('root', None, (0, 0, 0)), ('end', 0, (width / 2, 0, 0))]
tilt = (0.9 / 3.465, 0, -0.6 / 3.465)  # normal offset (the shader adds 3.465 times it): towards +x
ramp = [(entry % (columns - 1)) / (columns - 1) for entry in range(count)]  # 0 .. 0.875 along the strip

def shape(up=0.0, normals=None, along=0.0):
    return {"offsets": [(along * ramp[entry], up, 0) for entry in range(count)], "alpha": [1.0] * count,
            "normals": normals or [(0, 0, 0)] * count}

def weights(*values):
    return [[value] * 4 for value in values]

cells = [
    ('control: no blend shapes', None, None, None, False),
    ('one shape at weight 0', 0x1000, [shape(up=1.2)], weights(0.0), False),
    ('one shape, weight 1', 0x1000, [shape(up=1.2)], weights(1.0), False),
    ('one shape, weight 0.5', 0x1000, [shape(up=1.2)], weights(0.5), False),
    ('two shapes added', 0x1000, [shape(up=0.8), shape(up=0.6, along=0.8)], weights(1.0, 1.0), False),
    ('offsets without the alpha flag', 0x0, [shape(up=1.2)], weights(1.0), False),
    ('lit, normals turned', 0x1400, [shape(normals=[tilt] * count)], weights(1.0), True),
    ('lit, normals kept', 0x1000, [shape()], weights(1.0), True),
]
for i, (title, flags, shapes, curves, lit) in enumerate(cells):
    morph = {"index": index, "scale": 3.0, "flags": flags, "shapes": shapes} if shapes else None
    if curves is None:
        curves = []
    write_binary('model-morph/models/cell%d.mdl' % i, puppet_mdl(
        'materials/cell%d.json' % i, vertices, indices, bones, [('shapes', 30.0, [still, still], *([curves] if curves else []))],
        shading=True, morph=morph))
    w.files['materials/cell%d.json' % i] = {"passes": [{
        "shader": "generic4", "blending": "normal", "cullmode": "nocull", "depthtest": "enabled",
        "depthwrite": "enabled",
        "combos": {"LIGHTING": 1 if lit else 0, "REFLECTION": 0, "RIMLIGHTING": 0, "SHADINGGRADIENT": 0},
        "constantshadervalues": {"color": "0.9 0.9 0.9", "alpha": 1.0}, "textures": [None]}]}
    x, y = (-5.5, 5.5)[i % 2], 4.2 - 2.8 * (i // 2)
    w.add({"name": "strip %d: %s" % (i, title), "model": 'models/cell%d.mdl' % i, "origin": vec(x, y, 0),
           "angles": "0 0 0", "scale": "1 1 1",
           "animationlayers": [{"animation": 1, "additive": False, "blend": 1.0, "blendin": False,
                                "blendout": False, "blendtime": 0.5, "rate": 1.0, "visible": True, "id": 100,
                                "name": "shapes"}]})
w.light('directional', 'ldirectional', 0, 0, 5, '1 1 1', 3, 30, (0, 1.5708, 0))
w.save()
with open(os.path.join(HERE, 'model-morph', 'compare.json'), 'w') as f:
    json.dump({"probe": True, "fps": 30}, f)
clock_probe.stamp(os.path.join(HERE, 'model-morph'))
