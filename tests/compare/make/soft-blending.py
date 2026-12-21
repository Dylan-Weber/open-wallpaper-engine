# soft-blending: Wallpaper Engine 2.9's SOFTBLENDING combo fades a particle (genericparticle) or a translucent model
# (generic4) by how far the scene behind it is: where it meets a wall it fades out instead of cutting a hard line.
# A 3D scene, a slab through each column of objects; the left column is soft blended (soft blend distance 1.5), the
# right column is the same objects without it. Top: a big sprite particle; bottom: a translucent cube.
w = Scene3D('soft-blending', 'soft blended particles and models meeting a wall, left soft, right hard',
            ambient='1 1 1', clear='0 0 0')
halo = {"passes": [{"shader": "genericparticle", "depthtest": "enabled", "depthwrite": "disabled",
                    "blending": "additive", "cullmode": "nocull", "textures": ["particle/halo"]}]}
soft_halo = json.loads(json.dumps(halo))
soft_halo["passes"][0]["combos"] = {"SOFTBLENDING": 1}
soft_halo["passes"][0]["constantshadervalues"] = {"ui_editor_properties_soft_blend_distance": 1.5}
w.files['materials/halo-hard.json'] = halo
w.files['materials/halo-soft.json'] = soft_halo
for kind in ('hard', 'soft'):
    p = particle_system([], 1, size=7, color='255 160 40', alpha=1.0)
    p['material'] = 'materials/halo-%s.json' % kind
    w.files['particles/%s.json' % kind] = p

wall = w.material('wall', '0.2 0.5 1')
for kind, x in (('soft', -3.2), ('hard', 3.2)):
    # a slab seen at an angle: half of the particle's quad is in front of it, half behind
    w.cube('slab-' + kind, wall, x, -0.5, 0, (0, 40, 0), '1.2 8 0.15')
    w.add({"name": 'particle-' + kind, "particle": "particles/%s.json" % kind, "origin": vec(x, 1.5, 0),
           "scale": "1 1 1", "angles": "0 0 0", "visible": True})
    glass_combos = {"LIGHTING": 0, "REFLECTION": 0, "RIMLIGHTING": 0, "SHADINGGRADIENT": 0}
    if kind == 'soft':
        glass_combos["SOFTBLENDING"] = 1
    glass = w.material('glass-' + kind, '1 0.6 0.2', blending='translucent', alpha=0.9, combos=glass_combos)
    path = 'materials/glass-%s.json' % kind
    w.files[path]['passes'][0]['depthwrite'] = 'disabled'
    if kind == 'soft':
        w.files[path]['passes'][0]['constantshadervalues']['ui_editor_properties_soft_blend_distance'] = 1.5
    w.cube('glass-' + kind, glass, x, -3.2, 0, (0, 0, 0), '1.8 0.9 1.6')
w.save()
clock_probe.stamp(os.path.join(HERE, w.name))
