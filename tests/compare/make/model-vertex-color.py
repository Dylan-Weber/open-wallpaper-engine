# 22j. model-vertex-color: generic4's VERTEXCOLOR combo (Wallpaper Engine 2.9) reads the model's a_Color4u (vertex flag
# 0x8000000: four bytes after the texture coordinates): ambient = vertex colour * albedo (the scene's ambient light
# is left out), the albedo's alpha is multiplied by the vertex alpha. Cubes with a colour on each face's four corners
# (red, green, blue, yellow; alpha 255, 200, 100, 0 on the top row), left to right: VERTEXCOLOR 0 (white: the colours
# are ignored), VERTEXCOLOR 1 unlit, VERTEXCOLOR 1 lit by a light in front, and VERTEXCOLOR 1 translucent
w = Scene3D('model-vertex-color', 'generic4 VERTEXCOLOR', ambient='0.4 0.4 0.4')
corner_colors = ((255, 0, 0), (0, 255, 0), (0, 0, 255), (255, 255, 0))
alpha_colors = (255, 200, 100, 0)


def opaque(face, corner):
    return (*corner_colors[corner], 255)


def fading(face, corner):
    return (*corner_colors[corner], alpha_colors[corner])


for col, (label, combos, colors, blending) in enumerate((
        ('ignored', {"LIGHTING": 0}, opaque, 'normal'),
        ('unlit', {"LIGHTING": 0, "VERTEXCOLOR": 1}, opaque, 'normal'),
        ('lit', {"LIGHTING": 1, "VERTEXCOLOR": 1}, opaque, 'normal'),
        ('translucent', {"LIGHTING": 0, "VERTEXCOLOR": 1}, fading, 'translucent'))):
    model = textured_material(w, 'cube-%d' % col, [None], combos, {}, colors=colors, blending=blending)
    w.cube(label, model, -4.5 + col * 3, 0, 0, angles=(0.4, 0.5, 0))
w.light('light', 'lpoint', 0, 2, 6, intensity=2, radius=40)
w.save()
