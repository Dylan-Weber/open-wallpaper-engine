# anim-root-motion: strips skinned to two bones whose root bone (bone 0) moves 200 to the right in the first second of
# an animation that plays once (Wallpaper Engine 2.9 root motion), the picture at frame 150 of 30 fps (5 s). Rows:
#   root motion   the animation flags x as root motion: the pose keeps the root bone still and the model moves by what
#                 the root bone did, so the strip ends 200 right of where it starts
#   in the pose   the same animation without the flags: the root bone moves the strip itself, 200 right
#   still         no animation: where the strip starts
# The first two rows end in the same place.
import math
w = Wallpaper('anim-root-motion', 'strips moved by root motion', clear='0 0 0')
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

frames = 31  # one second at 30 fps
walk = [[((200.0 * min(frame, 30) / 30, 0, 0), (0, 0, 0), (1, 1, 1)) for frame in range(frames)],
        [((0, 0, 0), (0, 0, 0), (1, 1, 1))] * frames]
bones = [('', None, (0, 0, 0)), ('', 0, (0, 0, 0))]
animations = [('walk', 30.0, walk, 0x800, 0, 'single'), ('slide', 30.0, walk, 0, None, 'single')]
graph = animation_graph()
write_binary('anim-root-motion/models/strip_puppet.mdl', puppet_mdl('materials/strip.json', vertices, indices,
             bones, animations, graph=graph))
write_binary('anim-root-motion/models/still_puppet.mdl', puppet_mdl('materials/still.json', vertices, indices, bones))
model = w.texture_model('strip', 'gradient/gradient_rainbow', model_extra={"puppet": "models/strip_puppet.mdl"})
still = w.texture_model('still', 'gradient/gradient_rainbow', model_extra={"puppet": "models/still_puppet.mdl"})

def layer(animation):
    return [{"animation": animation, "blend": 1.0, "rate": 1.0, "visible": True, "id": 1, "name": "walk"}]

w.image('root-motion', model, 760, 800, 600, 100, animationlayers=layer(1))
w.image('in-the-pose', model, 760, 500, 600, 100, animationlayers=layer(2))
w.image('still', still, 760, 200, 600, 100)
w.save()
