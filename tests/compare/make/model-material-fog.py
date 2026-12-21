# 22h. model-material-fog: generic4's MATERIALFOG combo (Wallpaper Engine 2.9) mixes a colour into the lit colour by the
# distance from the eye: materialfogcolor (rgb, a: strength) and materialfogparams (x/y: the fog at the near/far
# distance, z/w: the near/far distance). White cubes at 30, 34, 38 and 42 units from the camera, left to right:
# MATERIALFOG 0, then MATERIALFOG 1 with a red fog that goes from 0 at distance 30 to 1 at 46.
w = Scene3D('model-material-fog', 'generic4 MATERIALFOG', ambient='1 1 1', eye='0 0 30')
fog = {"materialfogcolor": "1 0 0 1", "materialfogparams": "0 1 30 46"}
for col, z in enumerate((0, -4, -8, -12)):
    model = textured_material(w, 'plain-%d' % col, [None], {"LIGHTING": 0, "MATERIALFOG": 1 if col else 0, "FOG": 0}, fog)
    w.cube('cube %d' % col, model, -7.5 + col * 5, 1.8, z, angles=(0.4, 0.5, 0), scale='2 2 2')
# a row of fogged cubes at the same depths on the lower half, with fog colour blue, strength 0.5, constant (x == y)
for col, z in enumerate((0, -4, -8, -12)):
    model = textured_material(w, 'blue-%d' % col, [None], {"LIGHTING": 0, "MATERIALFOG": 1, "FOG": 0},
                              {"materialfogcolor": "0 0 1 0.5", "materialfogparams": "0.5 0.5 0 1"})
    w.cube('blue %d' % col, model, -7.5 + col * 5, -2.8, z, angles=(0.4, 0.5, 0), scale='2 2 2')
w.save()
