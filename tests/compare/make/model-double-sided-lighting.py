# 22i. model-double-sided-lighting: generic4's DOUBLESIDEDLIGHTING combo (Wallpaper Engine 2.9) lights a surface from
# both sides (|N.L|). A one-sided square facing away from a point light, left to right: LIGHTING 1 (dark: unlit side),
# LIGHTING 1 + DOUBLESIDEDLIGHTING 1 (lit), and the same two seen from the other side (nocull)
w = Scene3D('model-double-sided-lighting', 'generic4 DOUBLESIDEDLIGHTING', ambient='0.05 0.05 0.05')
for col, (label, combos) in enumerate((('one', {"LIGHTING": 1}),
                                       ('double', {"LIGHTING": 1, "DOUBLESIDEDLIGHTING": 1}))):
    path = 'materials/quad-%d.json' % col
    w.files[path] = {"passes": [{"shader": "generic4", "blending": "normal", "cullmode": "nocull", "depthtest": "enabled",
                                 "depthwrite": "enabled", "combos": combos, "constantshadervalues": {}, "textures": [None]}]}
    write_binary(os.path.join(w.name, 'models/quad-%d.mdl' % col), quad_mdl(path, 2.0, normal=(0, 0, -1)))
    w.add({"name": label, "model": 'models/quad-%d.mdl' % col, "origin": vec(-3 + col * 6, 0, 0),
           "angles": "0 0 0", "scale": "1 1 1"})
w.light('light', 'lpoint', 0, 0, 5, intensity=3, radius=40)
w.save()
