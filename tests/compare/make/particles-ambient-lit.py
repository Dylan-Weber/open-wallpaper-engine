# 14c. particles-ambient-lit: genericparticle's AMBIENTLIGHTING combo (Wallpaper Engine 2.9, needs LIGHTING): the
# lit particle's colour starts as g_LightAmbientColor * colour (with the combo off it starts black) and the scene's
# lights are added. Four big white particles on a dark blue-ish scene (ambient 0.2 0.5 0.9), left to right: LIGHTING 0
# (plain white), LIGHTING 1 with AMBIENTLIGHTING 1 (the ambient colour), LIGHTING 1 with AMBIENTLIGHTING 0 (black), and
# LIGHTING 1 with AMBIENTLIGHTING 1 and a point light in front (ambient plus light)
w = Scene3D('particles-ambient-lit', 'genericparticle AMBIENTLIGHTING', ambient='0.2 0.5 0.9', clear='0.3 0.3 0.3')
for col, (label, combos) in enumerate((('unlit', {"LIGHTING": 0}),
                                       ('ambient', {"LIGHTING": 1, "AMBIENTLIGHTING": 1}),
                                       ('no ambient', {"LIGHTING": 1, "AMBIENTLIGHTING": 0}),
                                       ('ambient and light', {"LIGHTING": 1, "AMBIENTLIGHTING": 1}))):
    w.files['materials/lit-particle-%d.json' % col] = {"passes": [{
        "shader": "genericparticle", "blending": "translucent", "cullmode": "nocull", "depthtest": "disabled",
        "depthwrite": "disabled", "combos": combos, "constantshadervalues": {}, "textures": ["particle/halo"]}]}
    system = particle_system([], 1, size=5, color='255 255 255', alpha=1.0)
    system["material"] = 'materials/lit-particle-%d.json' % col
    w.files['particles/lit-%d.json' % col] = system
    w.add({"name": label, "particle": "particles/lit-%d.json" % col, "origin": vec(-4.5 + col * 3, 0, 0),
           "scale": "1 1 1", "angles": "0 0 0", "visible": True})
w.light('light', 'lpoint', 4.5, 0, 3, intensity=2, radius=8)
w.save()
