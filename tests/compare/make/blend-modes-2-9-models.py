# blend-modes-2-9-models: the blending modes Wallpaper Engine 2.9 added on the shaders that run PrepareNativeBlending
# (generic4 on flat quads, genericparticle on one soft particle each), in every mode, over a dark and a light band.
# Rows from the top: quads over dark, quads over light, particles over dark, particles over light.
MODES = ['normal', 'translucent', 'additive', 'screen', 'multiply', 'subtractive', 'exclusion', 'lighten', 'darken',
         'modulate2x', 'negativetint', 'inversemultiply', 'modulatedadditive']
BANDS = (('dark', '0.15 0.3 0.6', 4.2), ('light', '0.9 0.8 0.5', 1.4),
         ('dark', '0.15 0.3 0.6', -1.4), ('light', '0.9 0.8 0.5', -4.2))
w = Scene3D('blend-modes-2-9-models', 'the blending modes of Wallpaper Engine 2.9 on models and particles',
            ambient='1 1 1', clear='0.5 0.5 0.5')
for k, (tone, color, y) in enumerate(BANDS):
    w.cube('band %d %s' % (k, tone), w.material('band_%d' % k, color), 0, y, -1, (0, 0, 0), '10 1.3 0.05')
for i, blending in enumerate(MODES):
    x = (i - (len(MODES) - 1) / 2) * 1.5
    mdl = w.material('quad_%s' % blending, '0.9 0.45 0.2', blending=blending, alpha=0.6)
    w.files['materials/particle/%s.json' % blending] = {"passes": [{
        "shader": "genericparticle", "blending": blending, "cullmode": "nocull", "depthtest": "disabled",
        "depthwrite": "disabled", "textures": ["particle/halo"]}]}
    system = particle_system([], 1, size=1.3, color='230 115 50', alpha=0.6)
    system["material"] = 'materials/particle/%s.json' % blending
    w.files['particles/%s.json' % blending] = system
    for k, (tone, color, y) in enumerate(BANDS):
        if k < 2:
            w.cube('%s over %s' % (blending, tone), mdl, x, y, 0, (0, 0, 0), '0.6 0.6 0.025')
        else:
            w.add({"name": '%s particle over %s' % (blending, tone), "particle": "particles/%s.json" % blending,
                   "origin": vec(x, y, 0), "scale": "1 1 1", "angles": "0 0 0", "visible": True})
w.save()
clock_probe.stamp(os.path.join(HERE, 'blend-modes-2-9-models'))
