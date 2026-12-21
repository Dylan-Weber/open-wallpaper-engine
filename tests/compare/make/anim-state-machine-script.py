# anim-state-machine-script: a model's visible script drives its state machine (Wallpaper Engine 2.9 SceneScript): at
# one second of engine time it calls IAnimationLayer.requestTarget / setBlendParameter on its animation layer, and the
# picture is the one at frame 150 of 30 fps (5 s). Each animation holds one pose (bone 1 bent 0, 40, 80 degrees).
# Rows, top to bottom:
#   requestTarget      the machine idles (0 degrees) until the request for "Walk", whose transition blends 0.25 s into
#                      the walk state (40 degrees)
#   not asked          the same machine and no script: still idle, straight
#   setBlendParameter  a state that plays a 1D blend animation of 0 / 40 / 80 degrees; the script sets Speed to 0.75: 60
#   force              requestTarget('Walk', {policy: IAnimationLayer.REQUEST_POLICY_FORCE}) on a machine with no
#                      transition from idle to walk: the force policy jumps there anyway: 40
import math
w = Wallpaper('anim-state-machine-script', 'strips bent by state machines a script drives', clear='0 0 0')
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

def animation(name, degrees):
    frames = [((0, 0, 0), (0, 0, math.radians(degrees)), (1, 1, 1))] * 31
    return (name, 30.0, [[((0, 0, 0), (0, 0, 0), (1, 1, 1))] * 31, frames])

bones = [('', None, (0, 0, 0)), ('', 0, (0, 0, 0))]
animations = [animation('a', 0), animation('b', 40), animation('c', 80)]

def state(ident, name, source, first=0, count=0, flags=0):
    return (ident, name, source, 1.0, 0, 0, flags, first, count, 0, 0, 0)

REQUEST = 1  # the trigger of a request for the target numbered 1 ("Walk")
machines = [
    # Locomotion: idle -> walk on a request for Walk, blending 0.25 s
    (30, 'Locomotion', 0, [(50, 'Idle', 0), (51, 'Walk', 1)],
     [state(60, 'idle', 0, 0, 1), state(61, 'walk', 1)],
     [(70, REQUEST, 1, 0.25, 1.0, 0, 0.0, 0.0, '')], []),
    # Gait: one state that plays the blend animation
    (31, 'Gait', 0, [(52, 'Go', 0)], [state(62, 'gait', 0, flags=2)], [], []),
    # Stuck: idle and walk, no transition between them
    (32, 'Stuck', 0, [(53, 'Idle', 0), (54, 'Walk', 1)], [state(63, 'idle', 0), state(64, 'walk', 1)], [], []),
]
graph = animation_graph(
    parameters=[(5, 'Speed', 0.0, 0.0, 1.0)],
    blends=[(20, 'Gait', 0, None, [(0, 0.0, 0.0), (1, 0.5, 0.0), (2, 1.0, 0.0)], [], [])],
    machines=machines)
write_binary('anim-state-machine-script/models/strip_puppet.mdl', puppet_mdl(
    'materials/strip.json', vertices, indices, bones, animations, graph=graph))
model = w.texture_model('strip', 'gradient/gradient_rainbow', model_extra={"puppet": "models/strip_puppet.mdl"})

def script(body):
    return ("'use strict';\nlet done = false;\nexport function update(value) {\n"
            "    if (!done && engine.runtime > 1) {\n        done = true;\n"
            "        const layer = thisLayer.getAnimationLayer('loco');\n%s\n    }\n    return value;\n}\n" % body)

rows = [
    ('requestTarget', 30, script("        layer.requestTarget('Walk');")),
    ('not asked', 30, None),
    ('setBlendParameter', 31, script("        layer.setBlendParameter('Speed', 0.75);")),
    ('force', 32, script("        layer.requestTarget('Walk', { policy: IAnimationLayer.REQUEST_POLICY_FORCE });")),
]
for number, (name, machine, source) in enumerate(rows):
    visible = {"value": True, "scriptproperties": {}, "script": source} if source else True
    w.add({"name": name, "image": model, "origin": "960 %d 0" % (900 - number * 180), "size": "600 100",
           "color": "1 1 1", "alpha": 1, "angles": "0 0 0", "scale": "1 1 1", "alignment": "center",
           "animationlayers": [{"statemachine": machine, "blend": 1.0, "rate": 1.0, "visible": True, "id": 1,
                                "name": "loco"}],
           "visible": visible})
w.save()
