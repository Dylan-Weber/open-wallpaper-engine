# particles-path-emitter: Wallpaper Engine 2.9's layerpath emitter, which births particles along a path object. The
# particles are born together, sit still, and live for good, in sequential places (no randomness), so the picture
# is the path itself as a row of dots: an S through all four handle modes (auto, mirror, independent, corner), a
# closed loop of auto handles, and a turned and stretched zigzag, whose dots go from 0.1 to 0.9 of the way.
def emitter(count, **extra):
    return {"id": 1, "name": "layerpath", "rate": 0, "instantaneous": count, "sequential": True,
            "sequencecount": count, "speedmin": 0, "speedmax": 0, **extra}


def dots(count, color, size, **extra):
    system = particle_system([], count, size=size, color=color)
    system['emitter'] = [emitter(count, **extra)]
    return system


w = Wallpaper('particles-path-emitter', 'particles born along path objects', clear='0 0 0')
w.files['particles/s.json'] = dots(90, '255 160 0', 40)
w.files['particles/loop.json'] = dots(40, '0 200 255', 56)
w.files['particles/zigzag.json'] = dots(30, '120 255 100', 56, start=0.1, end=0.9)

# an S: a mirrored start, an auto middle, an independent point that turns sharply, a corner end
s_path = path_object(w, 'S path', 480, 540, [
    path_point(-330, -300, 1, outgoing=(260, 0)),
    path_point(0, 0, 0),
    path_point(130, 200, 2, incoming=(-120, 0), outgoing=(0, 160)),
    path_point(330, 300, 3),
])
loop_path = path_object(w, 'loop path', 1300, 560, [
    path_point(-220, -180), path_point(220, -180), path_point(220, 180), path_point(-220, 180)], closed=True)
zigzag_path = path_object(w, 'zigzag path', 1650, 260, [
    path_point(-100, 100, 3), path_point(100, 40, 3), path_point(-100, -40, 3), path_point(100, -100, 3)],
    angle=20, scale='1.2 1.2 1')
# the particles' objects are put away from their paths, so the path is carried across the scene
path_particle(w, 'S dots', 300, 100, 'particles/s.json', s_path)
path_particle(w, 'loop dots', 900, 300, 'particles/loop.json', loop_path)
path_particle(w, 'zigzag dots', 20, 20, 'particles/zigzag.json', zigzag_path)
w.save()
