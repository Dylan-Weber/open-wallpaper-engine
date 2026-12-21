# particles-path-movement: Wallpaper Engine 2.9's movementpath operator ("Move along path"), on single particles that
# end up at rest, so the picture is exact (the path is drawn by faint dots of a layerpath emitter, and each
# particle is a large dot where it stops). All ride the same S, each stopping at the end of its range:
#   white   distance speed (300 units a second), the whole path: it stops at the end
#   red     a range 0.25..0.6: it begins at the start of it and stops at 0.6
#   green   a range from 0.9 back to 0.1 (start after end): born at 0.9, it runs backwards and stops at 0.1
#   blue    a progress speed (200 % a second), the range 0.3..0.8: it stops at 0.8
#   yellow  born 60 above the path near its start (a box emitter): exact snaps onto the path and rides to the end
#   cyan    the same, additive: it keeps its 60 above the path
def trail(count, color, size):
    system = particle_system([], count, size=size, color=color, alpha=0.35)
    system['emitter'] = [{"id": 1, "name": "layerpath", "rate": 0, "instantaneous": count, "sequential": True,
                          "sequencecount": count, "speedmin": 0, "speedmax": 0}]
    return system


def rider(color, operator, start=0.0, end=0.0, box=None):
    """One particle: born at `start`..`end` of the path (or by a box emitter at `box`), moved by the operator."""
    system = particle_system([], 1, size=70, color=color, extra_operators=[dict(operator, id=5)])
    if box:
        system['emitter'][0].update({"origin": box})
    else:
        system['emitter'] = [{"id": 1, "name": "layerpath", "rate": 0, "instantaneous": 1, "start": start, "end": end,
                              "speedmin": 0, "speedmax": 0}]
    return system


w = Wallpaper('particles-path-movement', 'particles moving along a path object', clear='0 0 0')
w.files['particles/trail.json'] = trail(80, '255 255 255', 16)
w.files['particles/white.json'] = rider('255 255 255', {"name": "movementpath", "travelmode": 0, "speedmin": 300,
                                                         "speedmax": 300, "endbehavior": 1})
w.files['particles/red.json'] = rider('255 60 60', {"name": "movementpath", "travelmode": 0, "speedmin": 300,
                                                     "speedmax": 300, "start": 0.25, "end": 0.6, "endbehavior": 1},
                                      start=0.25, end=0.25)
w.files['particles/green.json'] = rider('60 255 60', {"name": "movementpath", "travelmode": 0, "speedmin": 300,
                                                       "speedmax": 300, "start": 0.9, "end": 0.1, "endbehavior": 1},
                                        start=0.9, end=0.9)
w.files['particles/blue.json'] = rider('80 120 255', {"name": "movementpath", "travelmode": 1, "speedmin": 200,
                                                       "speedmax": 200, "start": 0.3, "end": 0.8, "endbehavior": 1},
                                        start=0.3, end=0.3)
# a box emitter puts its particle relative to the particle object, which is at the path's own place
w.files['particles/yellow.json'] = rider('255 230 40', {"name": "movementpath", "travelmode": 0, "speedmin": 300,
                                                         "speedmax": 300, "endbehavior": 1}, box='-300 -240 0')
w.files['particles/cyan.json'] = rider('40 230 255', {"name": "movementpath", "mode": 1, "travelmode": 0,
                                                       "speedmin": 300, "speedmax": 300, "endbehavior": 1},
                                       box='-300 -240 0')

points = [path_point(-330, -300, 1, outgoing=(260, 0)), path_point(0, 0, 0),
          path_point(130, 200, 2, incoming=(-120, 0), outgoing=(0, 160)), path_point(330, 300, 3)]
# the S three times: the first for the first four riders, then the box ones in two more places
for n, (x, y, names) in enumerate(((480, 540, ('white', 'red', 'green', 'blue')),
                                   (1250, 330, ('yellow',)), (1250, 640, ('cyan',)))):
    copy = [dict(p) for p in points]
    pid = path_object(w, 'S path %d' % n, x, y, copy)
    path_particle(w, 'trail %d' % n, x, y, 'particles/trail.json', pid)
    for name in names:
        path_particle(w, name, x, y, 'particles/%s.json' % name, pid)
w.save()
