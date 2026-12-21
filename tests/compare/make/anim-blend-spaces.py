# anim-blend-spaces: strips skinned to two bones, the second bent by a blend animation (Wallpaper Engine 2.9) at fixed
# parameter values. The animations hold one pose each (bone 1 bent 0, 40, 80 degrees; and 0, 60, -60 degrees); a 1D
# blend animation over "Speed" mixes the first three, a 2D one over "Lean" and "Turn" the others. Rows, top to bottom:
#   Speed 0.25  -> halfway between 0 and 40 degrees: 20       the same strip bent 20 by a single animation
#   Speed 0.75  -> halfway between 40 and 80: 60
#   Lean 0.5, Turn 0   -> halfway between the 0 and 60 corners: 30
#   Lean 1, Turn 1     -> outside the triangle: the nearest point of its hypotenuse, halfway between 60 and -60: straight
import math
w = Wallpaper('anim-blend-spaces', 'strips bent by blend animations', clear='0 0 0')
width, height, columns = 600.0, 100.0, 9
vertices, indices = [], []
for row in range(2):
    for column in range(columns):
        x = -width / 2 + width * column / (columns - 1)
        blend = min(1.0, max(0.0, (x + width / 4) / (width / 2)))
        vertices.append((x, (row - 0.5) * height, 0, column / (columns - 1), row, [0, 1, 0, 0], [1 - blend, blend, 0, 0]))
for column in range(columns - 1):
    a, b, c, d = column, column + 1, columns + column, columns + column + 1
    indices += [(a, b, c), (b, d, c)]

def pose(degrees):
    return [((0, 0, 0), (0, 0, 0), (1, 1, 1))] * 2, [((0, 0, 0), (0, 0, math.radians(degrees)), (1, 1, 1))] * 2

def animation(name, degrees):
    return (name, 30.0, list(pose(degrees)))

bones = [('', None, (0, 0, 0)), ('', 0, (0, 0, 0))]
animations = [animation('a', 0), animation('b', 40), animation('c', 80), animation('d', 0), animation('e', 60),
              animation('f', -60), animation('g', 20)]
graph = animation_graph(
    parameters=[(5, 'Speed', 0.5, 0.0, 1.0), (6, 'Lean', 0.0, 0.0, 1.0), (7, 'Turn', 0.0, 0.0, 1.0)],
    blends=[(20, 'Gait', 0, None, [(0, 0.0, 0.0), (1, 0.5, 0.0), (2, 1.0, 0.0)], [], []),
            (21, 'Lean', 1, 2, [(3, 0.0, 0.0), (4, 1.0, 0.0), (5, 0.0, 1.0)], [(0, 1, 2)], [(0, 1), (1, 2), (2, 0)])])
write_binary('anim-blend-spaces/models/strip_puppet.mdl', puppet_mdl('materials/strip.json', vertices, indices,
             bones, animations, graph=graph))
model = w.texture_model('strip', 'gradient/gradient_rainbow', model_extra={"puppet": "models/strip_puppet.mdl"})

def layer(**keys):
    return [dict({"blend": 1.0, "rate": 1.0, "visible": True, "id": 1, "name": "layer"}, **keys)]

def parameters(**values):
    ids = {'Speed': 5, 'Lean': 6, 'Turn': 7}
    return [{"id": ids[name], "value": value} for name, value in values.items()]

rows = [
    ('speed-quarter', layer(blendanimation=20, parameters=parameters(Speed=0.25))),
    ('speed-three-quarters', layer(blendanimation=20, parameters=parameters(Speed=0.75))),
    ('single-twenty', layer(animation=7)),
    ('lean-half', layer(blendanimation=21, parameters=parameters(Lean=0.5, Turn=0.0))),
    ('lean-outside', layer(blendanimation=21, parameters=parameters(Lean=1.0, Turn=1.0))),
]
for number, (name, layers) in enumerate(rows):
    w.image(name, model, 960, 900 - number * 180, 600, 100, animationlayers=layers)
w.save()
