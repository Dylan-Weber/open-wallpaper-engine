# particles-path-force: Wallpaper Engine 2.9's forcepath operator ("Force along path"): a row of particles (placed
# between two control points, so no randomness) above an S, pulled to its nearest points and damped until they rest,
# so the picture is exact (the S is drawn by faint dots of a layerpath emitter):
#   left    attraction only, the whole path: every particle comes to rest on the point of the S nearest it
#   middle  a radius of 250: the particles farther than that from the S never move; nearer ones are pulled less
#   right   the range 0.4..0.6: the particles come to rest on that stretch, the far ones at its ends
def trail(count, color, size):
    system = particle_system([], count, size=size, color=color, alpha=0.35)
    system['emitter'] = [{"id": 1, "name": "layerpath", "rate": 0, "instantaneous": count, "sequential": True,
                          "sequencecount": count, "speedmin": 0, "speedmax": 0}]
    return system


def row(color, force):
    """19 particles on a line 560 wide, 230 above the object's place, with a movement operator and the force."""
    system = particle_system(
        [{"name": "mapsequencebetweencontrolpoints", "controlpointstart": 0, "controlpointend": 1, "count": 19}],
        19, size=26, color=color,
        controlpoints=[{"id": 0, "flags": 0, "offset": "-280 230 0"}, {"id": 1, "flags": 0, "offset": "280 230 0"}],
        extra_operators=[{"id": 5, "name": "movement", "drag": 0, "gravity": "0 0 0"}, dict(force, id=6)])
    return system


w = Wallpaper('particles-path-force', 'particles pulled to a path object', clear='0 0 0')
w.files['particles/trail.json'] = trail(70, '255 255 255', 12)
pull = {"name": "forcepath", "strength": 0, "attraction": 12, "damping": 7}
w.files['particles/left.json'] = row('255 160 0', pull)
w.files['particles/middle.json'] = row('0 200 255', dict(pull, radius=250))
w.files['particles/right.json'] = row('120 255 100', dict(pull, start=0.4, end=0.6))

points = [path_point(-250, -60, 1, outgoing=(110, 0)), path_point(0, 40, 0), path_point(250, -60, 1, outgoing=(110, 0))]
for name, x, y in (('left', 320, 760), ('middle', 960, 760), ('right', 1600, 760)):
    copy = [dict(p) for p in points]
    pid = path_object(w, 'path ' + name, x, y, copy)
    path_particle(w, 'trail ' + name, x, y, 'particles/trail.json', pid)
    path_particle(w, name, x, y, 'particles/%s.json' % name, pid)
w.save()
