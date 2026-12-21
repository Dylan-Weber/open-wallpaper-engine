# anim-state-machine: strips skinned to two bones, the second bent by a state machine (Wallpaper Engine 2.9) that has
# been running for a known time (the picture at frame 150 of 30 fps, 5 s). Each animation holds one pose for one
# second. Rows, top to bottom:
#   completion   state A (0 degrees) hands over after its second to B (40 degrees) with a half second blend: 40
#   target       the layer's `target` starts the machine in state C (60 degrees), which has no transitions: 60
#   repetitions  state D (-30 degrees) plays twice more (3 s), then hands over to E (30 degrees): 30
#   blend source state F plays a 1D blend animation of 0 / 40 / 80 degrees at its parameter's default 0.25: 20
import math
w = Wallpaper('anim-state-machine', 'strips bent by state machines', clear='0 0 0')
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
    frames = [((0, 0, 0), (0, 0, math.radians(degrees)), (1, 1, 1))] * 31  # one second at 30 fps
    return (name, 30.0, [[((0, 0, 0), (0, 0, 0), (1, 1, 1))] * 31, frames])

bones = [('', None, (0, 0, 0)), ('', 0, (0, 0, 0))]
animations = [animation('a', 0), animation('b', 40), animation('c', 60), animation('d', -30), animation('e', 30),
              animation('f', 80)]
NONE = 0xFFFFFFFF
# (id, name, source, rate, reps min, reps max, flags, first transition, transition count, event start, enter, exit)
def state(ident, name, source, first=0, count=0, reps=0, flags=0):
    return (ident, name, source, 1.0, reps, reps, flags, first, count, 0, 0, 0)

machines = [
    (30, 'Completion', 0, [(50, 'Run', 0)],
     [state(60, 'A', 0, 0, 1), state(61, 'B', 1, 1, 0)],
     [(70, None, 1, 0.5, 1.0, 0, 0.0, 0.0, '')], []),
    (31, 'Target', 0, [(51, 'Idle', 0), (52, 'Hold', 1)],
     [state(62, 'idle', 0), state(63, 'C', 2)], [], []),
    (32, 'Repetitions', 0, [(53, 'Run', 0)],
     [state(64, 'D', 3, 0, 1, reps=2), state(65, 'E', 4)],
     [(71, None, 1, 0.0, 1.0, 0, 0.0, 0.0, '')], []),
    (33, 'Blend source', 0, [(54, 'Run', 0)],
     [state(66, 'F', 0, flags=2)], [], []),
]
graph = animation_graph(
    parameters=[(5, 'Speed', 0.25, 0.0, 1.0)],
    blends=[(20, 'Gait', 0, None, [(0, 0.0, 0.0), (1, 0.5, 0.0), (5, 1.0, 0.0)], [], [])],
    machines=machines)
write_binary('anim-state-machine/models/strip_puppet.mdl', puppet_mdl('materials/strip.json', vertices, indices,
             bones, animations, graph=graph))
model = w.texture_model('strip', 'gradient/gradient_rainbow', model_extra={"puppet": "models/strip_puppet.mdl"})

def layer(**keys):
    return [dict({"blend": 1.0, "rate": 1.0, "visible": True, "id": 1, "name": "layer"}, **keys)]

rows = [
    ('completion', layer(statemachine=30)),
    ('target', layer(statemachine=31, target=52)),
    ('repetitions', layer(statemachine=32)),
    ('blend-source', layer(statemachine=33)),
]
for number, (name, layers) in enumerate(rows):
    w.image(name, model, 960, 900 - number * 180, 600, 100, animationlayers=layers)
w.save()
