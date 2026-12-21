# path-shape-animated: a path whose points are animated ("Animate path"): the end point of an S moves up and back
# (frame 0: 100, frame 350 (the capture frame at 30 fps): 300, frame 700: 100) and everything on the path follows its
# shape. Forty small dots each follow the path at their own progress (they draw the curve as it is), an aligned arrow
# follows it at 0.75, and a ribbon stretched along it (progress 1) is the whole path. The point's position is an
# animated property: {"value": "x y z", "animation": {...}}.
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
w = Wallpaper('path-shape-animated', 'paths whose points are animated', clear='0.08 0.08 0.1')
model = w.texture_model('arrow', tex_file(w, 'arrow', 64, 64, bytes(arrow)))
texture = tex_file(w, 'strip', TW, TH, bytes(pixels))
w.files['models/strip.json'] = {"material": "materials/strip.json"}
w.files['materials/strip.json'] = {"passes": [{
    "blending": "translucent", "cullmode": "nocull", "depthtest": "disabled", "depthwrite": "disabled",
    "shader": "genericimage4", "combos": {"version": 2}, "textures": [texture]}]}


def moving(point, x, y):
    """the point's position animated: (x, y) at frame 0 and 700, the y of `up` at frame 350 (a (frame, value) list)"""
    xs, ys = x, y
    point["position"] = {"value": vec(xs[0][1], ys[0][1], 0),
                         "animation": animation([xs, ys, [(0, 0), (700, 0)]], length=700)}
    return point


start = path_point(-300, -100, 2, outgoing=(250, 0))
end = moving(path_point(300, 100, 2, incoming=(-250, 0)), [(0, 300), (350, 300), (700, 300)],
             [(0, 100), (350, 300), (700, 100)])
road = path_object(w, 'road', 960, 450, [start, end])
for n in range(40):
    w.solid('dot %d' % n, 20, 20, 12, 12, '0.8 0.8 0.8', pathfollow=True, pathsource=road, pathprogress=n / 39)
w.image('arrow', model, 20, 20, 64, 64, color='1 0.8 0.4', pathfollow=True, pathsource=road, pathprogress=0.75,
        pathalign=True)
w.add({"name": "ribbon", "image": "models/strip.json", "origin": vec(100, 100, 0), "size": vec(TW, TH),
       "color": "1 1 1", "alpha": 0.5, "angles": "0 0 0", "scale": "1 1 1", "alignment": "center",
       "pathdeform": True, "pathdeformsource": road, "pathdeformwidth": 30, "pathdeformmode": 1,
       "pathdeformprogress": 1})
w.save()
