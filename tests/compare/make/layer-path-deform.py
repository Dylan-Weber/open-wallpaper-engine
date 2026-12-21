# layer-path-deform: Wallpaper Engine 2.9's "Deform along path": an image layer drawn as a ribbon along a path
# object. The texture is a strip whose left end is a yellow block, whose top is a white band, and whose colour runs
# from red to blue along it with a dark tick every 16 pixels, so the picture shows which way the strip runs, which
# side is its top, and how far it is stretched. Five paths of one S shape (the last a closed loop), the layers put
# away from them: fixed length at half way (the strip's length 350 of about 700), fixed length entering from behind
# the start (not "start fully in view"), stretch from the start to 0.6, reveal at 0.5 with a feather, and a fixed
# length strip wrapping around the start of the closed loop.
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
w = Wallpaper('layer-path-deform', 'image layers deformed along paths', clear='0.08 0.08 0.1')
texture = tex_file(w, 'strip', TW, TH, bytes(pixels))
w.files['models/strip.json'] = {"material": "materials/strip.json"}
w.files['materials/strip.json'] = {"passes": [{
    "blending": "translucent", "cullmode": "nocull", "depthtest": "disabled", "depthwrite": "disabled",
    "shader": "genericimage4", "combos": {"version": 2}, "textures": [texture]}]}


def ribbon(name, x, y, source, **keys):
    return w.add({"name": name, "image": "models/strip.json", "origin": vec(x, y, 0), "size": vec(TW, TH),
                  "color": "1 1 1", "alpha": 1, "angles": "0 0 0", "scale": "1 1 1", "alignment": "center",
                  "pathdeform": True, "pathdeformsource": source, "pathdeformwidth": 90, **keys})


def s_path(name, x):
    return path_object(w, name, x, 540, [path_point(-120, -330, 2, outgoing=(0, 330)),
                                         path_point(120, 330, 2, incoming=(0, -330))])


columns = [200, 580, 960, 1340]
paths = [s_path('S %d' % n, x) for n, x in enumerate(columns)]
loop = path_object(w, 'loop', 1720, 540, [path_point(-130, -130), path_point(130, -130), path_point(130, 130),
                                          path_point(-130, 130)], closed=True)
ribbon('fixed half way', 100, 100, paths[0], pathdeformmode=0, pathdeformlength=350, pathdeformprogress=0.5)
ribbon('fixed entering', 100, 100, paths[1], pathdeformmode=0, pathdeformlength=350, pathdeformprogress=0.2,
       pathdeformalignstart=False)
ribbon('stretch', 100, 100, paths[2], pathdeformmode=1, pathdeformprogress=0.6)
ribbon('reveal', 100, 100, paths[3], pathdeformmode=2, pathdeformprogress=0.5, pathdeformfeather=80)
ribbon('closed wrap', 100, 100, loop, pathdeformmode=0, pathdeformlength=400, pathdeformprogress=0.9)
w.save()
