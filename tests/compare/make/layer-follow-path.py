# layer-follow-path: Wallpaper Engine 2.9's "Follow path": a layer's origin is a place along a path object
# (pathprogress, a fraction of its length), and with pathalign it turns to run along it. Arrows (pointing along
# +x) sit at 0, 0.3 and 0.7 of an arch, unaligned on the top one (they all point right) and aligned on the lower
# (they turn with the arch); a closed loop has aligned arrows at 0.125 and, wrapped, at 1.6 (the 0.6 of the lap).
# The paths are drawn as rows of grey dots (the particle emitter along a path).
arrow = bytearray()
for y in range(64):
    for x in range(64):
        # a stem (the left 40, 12 high) and a head (a triangle from x = 36 to the tip at 63)
        stem = x < 40 and abs(y - 31.5) <= 6
        head = 36 <= x and abs(y - 31.5) <= (63 - x) * 0.55 + 0.5
        tip = x > 52 and head
        if tip:
            arrow += bytes((255, 60, 40, 255))
        elif stem or head:
            arrow += bytes((255, 255, 255, 255))
        else:
            arrow += bytes((0, 0, 0, 0))
w = Wallpaper('layer-follow-path', 'layers that follow paths', clear='0.08 0.08 0.1')
model = w.texture_model('arrow', tex_file(w, 'arrow', 64, 64, bytes(arrow)))


def dots(count):
    system = particle_system([], count, size=7, color='120 120 120')
    system['emitter'] = [{"id": 1, "name": "layerpath", "rate": 0, "instantaneous": count, "sequential": True,
                          "sequencecount": count, "speedmin": 0, "speedmax": 0}]
    return system


w.files['particles/arch.json'] = dots(70)
w.files['particles/loop.json'] = dots(40)


def arch(name, y):
    return path_object(w, name, 960, y, [
        path_point(-700, -120, 2, outgoing=(200, 380)),
        path_point(700, -120, 2, incoming=(-200, 380))])


def follower(name, source, progress, color, align):
    return w.image(name, model, 20, 20, 64, 64, color=color, pathfollow=True, pathsource=source,
                   pathprogress=progress, pathalign=align)


top = arch('top arch', 760)
low = arch('low arch', 330)
loop = path_object(w, 'loop', 1700, 700, [path_point(-130, -130), path_point(130, -130), path_point(130, 130),
                                          path_point(-130, 130)], closed=True)
path_particle(w, 'top dots', 0, 0, 'particles/arch.json', top)
path_particle(w, 'low dots', 0, 0, 'particles/arch.json', low)
path_particle(w, 'loop dots', 0, 0, 'particles/loop.json', loop)
for progress in (0, 0.3, 0.7):
    follower('top %g' % progress, top, progress, '1 1 1', False)
    follower('low %g' % progress, low, progress, '0.5 1 0.5', True)
follower('loop 0.125', loop, 0.125, '0.5 0.8 1', True)
follower('loop 1.6', loop, 1.6, '1 0.8 0.4', True)
w.save()
