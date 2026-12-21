# particles-near-fade: particles drawn with Wallpaper Engine 2.9's particle shaders, whose geometry shader fades a
# particle by its clip position against g_ParticleNearFadePlane. In a 2D scene, a row of particles across the screen;
# in a 3D scene (camera fade on and off), particles from far away to just in front of the camera.
w = Wallpaper('particles-near-fade-2d', 'particles under the 2.9 near fade, 2D', clear='0 0 0')
w.files['particles/single.json'] = particle_system([], 1, size=120, color='50 255 50', alpha=1.0)
for k in range(6):
    w.add({"name": "p%d" % k, "particle": "particles/single.json", "origin": vec(260 + 280 * k, 300 + 100 * k, 0),
           "scale": "1 1 1", "angles": "0 0 0", "visible": True})
w.save()
clock_probe.stamp(os.path.join(HERE, w.name))

for fade in (False, True):
    name = 'particles-near-fade-3d-%s' % ('on' if fade else 'off')
    w = Scene3D(name, 'particles under the 2.9 near fade, 3D, camera fade %s' % ('on' if fade else 'off'),
                ambient='1 1 1', clear='0 0 0')
    w.general['camerafade'] = fade
    w.general['nearz'] = 0.01
    w.files['particles/single.json'] = particle_system([], 1, size=1, color='50 255 50', alpha=1.0)
    # distance from the eye (at z 12): 18, 12, 6, 3, 1.5, 0.8, 0.4; each scaled so it covers the same screen size
    for k, d in enumerate((18, 12, 6, 3, 1.5, 0.8, 0.4)):
        s = d / 12.0
        w.add({"name": "p%d" % k, "particle": "particles/single.json", "origin": vec((-6 + 2 * k) * s, 0, 12 - d),
               "scale": vec(s, s, s), "angles": "0 0 0", "visible": True})
    w.save()
    clock_probe.stamp(os.path.join(HERE, name))
