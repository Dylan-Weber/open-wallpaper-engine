# path-progress-animated: the progress along a path animated by a timeline: a layer's pathprogress (Follow path) and
# pathdeformprogress (Deform along path) are numbers an animation drives like alpha. Every animation has a key at frame
# 350 (the capture frame at 30 fps) so the picture shows a known value: arrows follow an arch at 0.5 (aligned and not),
# a stretch ribbon reaches 0.6 and a fixed length ribbon sits at 0.5 of its S. After frame 350 the animations run on
# to 1 (frame 700). The paths are drawn as rows of grey dots.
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
TW, TH = 128, 32
pixels = bytearray()
for y in range(TH):
    for x in range(TW):
        if x < 8:
            colour = (255, 220, 0)
        elif y < 6:
            colour = (255, 255, 255)
        elif x % 16 == 0:
            colour = (20, 20, 20)
        else:
            colour = (int(255 * (1 - x / TW)), 60 + 3 * y, int(255 * x / TW))
        pixels += bytes(colour + (255,))
w = Wallpaper('path-progress-animated', 'path progress driven by timeline animations', clear='0.08 0.08 0.1')
model = w.texture_model('arrow', tex_file(w, 'arrow', 64, 64, bytes(arrow)))
texture = tex_file(w, 'strip', TW, TH, bytes(pixels))
w.files['models/strip.json'] = {"material": "materials/strip.json"}
w.files['materials/strip.json'] = {"passes": [{
    "blending": "translucent", "cullmode": "nocull", "depthtest": "disabled", "depthwrite": "disabled",
    "shader": "genericimage4", "combos": {"version": 2}, "textures": [texture]}]}


def dots(count):
    system = particle_system([], count, size=7, color='120 120 120')
    system['emitter'] = [{"id": 1, "name": "layerpath", "rate": 0, "instantaneous": count, "sequential": True,
                          "sequencecount": count, "speedmin": 0, "speedmax": 0}]
    return system


w.files['particles/arch.json'] = dots(70)


def progress(value):
    """0 at frame 0, `value` at frame 350, 1 at frame 700"""
    return {"value": 0, "animation": animation([[(0, 0), (350, value), (700, 1)]], length=700)}


def arch(name, y):
    return path_object(w, name, 960, y, [
        path_point(-700, -120, 2, outgoing=(200, 380)),
        path_point(700, -120, 2, incoming=(-200, 380))])


top = arch('top arch', 780)
low = arch('low arch', 520)
path_particle(w, 'top dots', 0, 0, 'particles/arch.json', top)
path_particle(w, 'low dots', 0, 0, 'particles/arch.json', low)
w.image('unaligned', model, 20, 20, 64, 64, color='1 1 1', pathfollow=True, pathsource=top,
        pathprogress=progress(0.5), pathalign=False)
w.image('aligned', model, 20, 20, 64, 64, color='0.5 1 0.5', pathfollow=True, pathsource=low,
        pathprogress=progress(0.5), pathalign=True)


def ribbon(name, x, y, source, **keys):
    return w.add({"name": name, "image": "models/strip.json", "origin": vec(x, y, 0), "size": vec(TW, TH),
                  "color": "1 1 1", "alpha": 1, "angles": "0 0 0", "scale": "1 1 1", "alignment": "center",
                  "pathdeform": True, "pathdeformsource": source, "pathdeformwidth": 60, **keys})


def s_path(name, x):
    return path_object(w, name, x, 190, [path_point(-300, -120, 2, outgoing=(300, 0)),
                                         path_point(300, 120, 2, incoming=(-300, 0))])


stretch_path = s_path('S stretch', 420)
fixed_path = s_path('S fixed', 1250)
ribbon('stretch', 100, 100, stretch_path, pathdeformmode=1, pathdeformprogress=progress(0.6))
ribbon('fixed', 100, 100, fixed_path, pathdeformmode=0, pathdeformlength=250, pathdeformprogress=progress(0.5))
w.save()
