# quickeffects: Wallpaper Engine 2.9's "Quick Effects" as its editor saves them into a wallpaper (assets/quickeffects
# lists what each one adds). One wallpaper per effect, each a picture of WE's own assets (editor/effectpreview) with the
# effect's layers, effects (constants bound to user properties), particles and scripts copied from assets/quickeffects;
# the textures the editor makes with machine learning (depth map, water mask, sky mask and texture, fog relief) are
# simple ones of ours (gradients, rectangles). There is no reference.png: they are for finding what owe cannot do yet.
#   qfx-heathaze, qfx-waterripple, qfx-cloudmotion, qfx-reactivefog, qfx-rain, qfx-snow (default: image collisions on,
#   with the weather controller of quickeffects.js), qfx-rain-nocollide, qfx-snow-nocollide (falling particles only)
# (our pictures are not the size of the canvas, so the models do not autosize as the editor's do)
import copy as _copy

CATALOG = quickeffects_catalog() or {"effects": []}
QFX = {e['id']: e for e in CATALOG['effects']}
W, H = 1920, 1080
BACKGROUND = 'editor/effectpreview'


def gradient(width, height, fn):
    return bytes(max(0, min(255, int(fn(x / (width - 1), y / (height - 1)) * 255 + 0.5)))
                 for y in range(height) for x in range(width))


def smooth(a, b, x):
    t = max(0.0, min(1.0, (x - a) / (b - a)))
    return t * t * (3 - 2 * t)


def define_properties(w, qid):
    for p in QFX[qid].get('properties', []):
        w.properties[p['key']] = dict(p['definition'])
    return {p['key']: p['definition']['value'] for p in QFX[qid].get('properties', [])}


def user(key, value):
    return {"user": key, "value": value}


def scene_settings(name):
    """The qfx template scene's general settings and camera (assets/scenes/qfx), with a perspective camera for the
    weather's particles and meshes."""
    path = os.path.join(HERE, name, 'scene.json')
    scene = json.load(open(path))
    scene['camera'] = {"center": "0 0 -1", "eye": "0 0 0", "up": "0 1 0"}
    scene['general'].update({"camerafade": True, "cameraparallaxamount": 0.5, "cameraparallaxdelay": 0.1,
                             "cameraparallaxmouseinfluence": 0.5, "farz": 10000.0, "nearz": 0.01, "fov": 50.0,
                             "perspectiveoverridefov": 90.0, "clearcolor": "0.7 0.7 0.7",
                             "gravitydirection": "0 -1 0", "gravitystrength": 1.0})
    scene['version'] = 5
    json.dump(scene, open(path, 'w'), indent=2)
    with open(os.path.join(HERE, name, 'compare.json'), 'w') as f:
        json.dump({"fps": 30}, f)


def start(name, title):
    w = Wallpaper(name, title, clear='0.7 0.7 0.7')
    w.files['models/quickeffects/background.json'] = {"material": "materials/quickeffects/background.json"}
    w.files['materials/quickeffects/background.json'] = {"passes": [{
        "blending": "translucent", "combos": {}, "cullmode": "nocull", "depthtest": "disabled", "depthwrite": "disabled",
        "shader": "genericimage4", "textures": [BACKGROUND]}]}
    return w


def background(w, effects=(), color='1 1 1', **extra):
    return w.add({"name": "Background", "image": "models/quickeffects/background.json", "origin": vec(W / 2, H / 2, 0),
                  "size": vec(W, H), "scale": "1 1 1", "angles": "0 0 0", "alignment": "center", "color": color,
                  "alpha": 1, "parallaxDepth": "0 0", "effects": list(effects), **extra})


def effect_instance(w, file, passes, id=None):
    id = id or w.next_id + 100
    return {"file": file, "id": id, "name": "", "visible": True,
            "passes": [dict(p, id=id + 1 + n) for n, p in enumerate(passes)]}


# ---- heathaze: the background gets the effect, its depth map in the second texture
w = start('qfx-heathaze', 'quick effect heat haze')
values = define_properties(w, 'heathaze')
tex_file(w, 'quickeffects/background_depth', 480, 270, gradient(480, 270, lambda x, y: y), format=binary.R8)
background(w, [effect_instance(w, 'effects/quickeffects/heathaze/effect.json', [{
    "constantshadervalues": {"depthstart": user('heathazedepthstart', 0.7), "depthend": user('heathazedepthend', 1),
                             "ripplestrength": user('heathazeripplestrength', 0.07),
                             "scale": user('heathazeripplescale', 0.2),
                             "speedmultiplier": user('heathazeanimationspeed', 1)},
    "textures": [None, 'quickeffects/background_depth']}])])
w.save()
copy_quickeffects(w, ['heathaze'], shared=['background_depth.tex-json', 'waterripplenormal.png', 'waterripplenormal.tex-json'])
scene_settings(w.name)

# ---- waterripple: a water mask (the lower part of the picture, feathered at the top)
w = start('qfx-waterripple', 'quick effect water ripple')
define_properties(w, 'waterripple')
tex_file(w, 'quickeffects/water_mask', 480, 270, gradient(480, 270, lambda x, y: smooth(0.5, 0.6, y) * smooth(0.0, 0.05, x) * smooth(1.0, 0.95, x)), format=binary.R8)
background(w, [effect_instance(w, 'effects/quickeffects/waterripple/effect.json', [{
    "constantshadervalues": {"ripplestrength": user('waterripplestrength', 0.05),
                             "speedmultiplier": user('waterripplespeed', 1)},
    "textures": [None, 'quickeffects/water_mask']}])])
w.save()
copy_quickeffects(w, ['waterripple'], shared=['water_mask.tex-json', 'waterripplenormal.png', 'waterripplenormal.tex-json'])
scene_settings(w.name)

# ---- cloudmotion: the invisible "Sky" layer (scroll and water ripple on a sky texture) is blended into the background
# through the sky mask (the top of the picture), as the background's blend effect says
w = start('qfx-cloudmotion', 'quick effect cloud motion')
define_properties(w, 'cloudmotion')
SKY_W, SKY_H = 512, 256
sky = bytearray()
for y in range(SKY_H):
    for x in range(SKY_W):
        u, v = x / SKY_W, y / SKY_H
        c = (math.sin(u * 2 * math.pi * 3 + math.sin(v * 9) * 1.5) + math.sin(u * 2 * math.pi * 7 + v * 5)
             + math.sin(u * 2 * math.pi * 11 - v * 3) * 0.5) / 2.5
        t = smooth(0.0, 0.8, c * 0.5 + 0.5)
        sky += bytes((int(70 + 185 * t), int(120 + 135 * t), int(200 + 55 * t), 255))
tex_file(w, 'quickeffects/skytexture', SKY_W, SKY_H, bytes(sky))
tex_file(w, 'quickeffects/skymask', 480, 270, gradient(480, 270, lambda x, y: smooth(0.5, 0.35, y)), format=binary.R8)
w.files['models/quickeffects/skytexture.json'] = {"material": "materials/quickeffects/skytexture.json"}
w.files['materials/quickeffects/skytexture.json'] = {"passes": [{
    "blending": "normal", "cullmode": "nocull", "depthtest": "disabled", "depthwrite": "disabled",
    "shader": "genericimage4", "textures": ["quickeffects/skytexture"]}]}
sky_id = w.next_id + 1  # the background takes the next id, the sky layer the one after
sky_effects = [
    {"file": "effects/scroll/effect.json", "id": 201, "name": "", "visible": True,
     "passes": [{"id": 202, "constantshadervalues": {"speedx": user('cloudmotionspeed', 0.1), "speedy": 0}}]},
    {"file": "effects/waterripple/effect.json", "id": 203, "name": "", "visible": True,
     "passes": [{"id": 204, "constantshadervalues": {
         "animationspeed": 0.1, "ratio": 1.5, "scale": 0.6, "scrolldirection": -1.5645464, "scrollspeed": 0,
         "ripplestrength": user('cloudmotiondistortion', 0.1)}, "textures": [None, None, 'effects/waterripplenormal']}]}]
background(w, [effect_instance(w, 'effects/blend/effect.json', [{
    "combos": {"BLENDMODE": 0, "TRANSFORMUV": 1, "OPACITYMASK": 1},
    "constantshadervalues": {"blendoffset": "0 0"},
    "textures": [None, '_rt_imageLayerComposite_%d_a' % sky_id, None, None, None, None, None, 'quickeffects/skymask']}],
    id=301)])
w.add({"name": "Sky", "image": "models/quickeffects/skytexture.json", "origin": vec(W / 2, H / 2, 0), "size": vec(W, H),
       "scale": "1 1 1", "angles": "0 0 0", "alignment": "center", "color": "1 1 1", "alpha": 1, "clampuvs": False,
       "clampv": True, "visible": False, "effects": sky_effects})
w.save()
copy_shipped_effects(w, ['scroll', 'waterripple', 'blend'])
copy_quickeffects(w, ['cloudmotion'])
scene_settings(w.name)

# ---- the depth mesh data of the weather and the fog: a grid of vertices [u, v (of 65535), depth (of 255)], the ground
# in the lower half receding to the top
COLS, ROWS = 9, 6


def mesh_data():
    samples, edge = [], []
    for j in range(ROWS):
        for i in range(COLS):
            v = j / (ROWS - 1)
            samples += [round(i / (COLS - 1) * 65535), round(v * 65535), round((1 - v) * 90 + 10) if v > 0.4 else 0]
            edge.append(min(i, COLS - 1 - i, ROWS - 1 - j) * 30.0 + 30.0)
    triangles, ground = [], []
    for j in range(ROWS - 1):
        for i in range(COLS - 1):
            a, b, c, d = j * COLS + i, j * COLS + i + 1, (j + 1) * COLS + i, (j + 1) * COLS + i + 1
            triangles += [a, c, b, b, c, d]
            if j >= ROWS // 2:
                ground += [a, c, b, b, c, d]
    return samples, triangles, ground, edge


# ---- reactivefog: the fluid simulation layer (hidden), and the layer whose script builds the fog volume
w = start('qfx-reactivefog', 'quick effect reactive fog')
define_properties(w, 'reactivefog')
tex_file(w, 'quickeffects/background_depth', 480, 270, gradient(480, 270, lambda x, y: y), format=binary.R8)
fog = bytearray()
for _ in range(480 * 270):
    fog += bytes((128, 128))
tex_file(w, 'quickeffects/fog_relief', 480, 270, bytes(fog), format=binary.RG88)
background(w, color='0.25 0.3 0.4')
samples, triangles, ground, edge = mesh_data()
sim_id = w.next_id + 1
fog_script = """import { createFogController } from 'quickeffects';
const controller = createFogController({
	samples: %s, triangles: %s, sliverFaces: [], edgeDistances: %s,
	simulationLayerId: '%d', groundMaterial: engine.registerAsset('materials/quickeffects/reactivefogground.json') });
export const init = controller.init;
export const applyUserProperties = controller.applyUserProperties;
export const resizeScreen = controller.resizeScreen;
export const destroy = controller.destroy;
""" % (json.dumps(samples), json.dumps(ground), json.dumps(edge), sim_id)
w.add({"name": "Reactive fog", "origin": {"value": "0 0 0", "script": fog_script, "scriptproperties": {}},
       "parallaxDepth": "0 0", "angles": "0 0 0", "scale": "1 1 1"})
w.save()
copy_shipped_effects(w, ['fluidsimulation'])
copy_quickeffects(w, ['reactivefog'], shared=['background_depth.tex-json'])
simulation = json.load(open(os.path.join(wpe_assets(), 'quickeffects', 'reactivefog', 'simulation.json'))) \
    if os.path.exists(os.path.join(wpe_assets(), 'quickeffects', 'reactivefog', 'simulation.json')) else None
if simulation:
    scene_path = os.path.join(HERE, w.name, 'scene.json')
    scene = json.load(open(scene_path))
    layer = dict(simulation, id=sim_id, origin=vec(W / 2, H / 2, 0), size=vec(W, H), scale="1 1 1", angles="0 0 0",
                 alignment="center", alpha=1)
    # passes of the editor's effect carry ids
    for e in layer['effects']:
        e['id'] = 400
        for n, p in enumerate(e['passes']):
            p['id'] = 401 + n
    scene['objects'].append(layer)
    scene['objects'].sort(key=lambda o: o['id'])
    json.dump(scene, open(scene_path, 'w'), indent=2)
scene_settings(w.name)


# ---- rain and snow: a group (the preset's parent) with the particle in it; a controller layer when image collisions
# are on (the properties' default), whose script gives the particles the depth mesh to hit
def falling(path, remove_children):
    """The editor's falling version of a colliding weather particle: no collision operator (and no impacts)."""
    source = os.path.join(wpe_assets(), 'quickeffects', path.split('/')[0], 'particles', 'quickeffects', path.split('/')[1])
    data = json.load(open(source))
    data['operator'] = [o for o in data['operator'] if o['name'] != 'collisionmodelstatic']
    if remove_children:
        data['children'] = None
    return data


def weather(name, title, qid, collide):
    w = start(name, title)
    define_properties(w, qid)
    if not collide:
        w.properties[qid + 'imagecollisions'] = dict(w.properties[qid + 'imagecollisions'], value=False)
    tex_file(w, 'quickeffects/background_depth', 480, 270, gradient(480, 270, lambda x, y: y), format=binary.R8)
    background(w, color='0.25 0.3 0.4')  # darker, so the additive particles show
    colliding = {'snow': 'snowperspective', 'rain': 'rainperspectiveimpacts'}[qid]
    falling_name = {'snow': 'snowperspectivefalling', 'rain': 'rainperspective'}[qid]
    entry = QFX[qid]
    scale = (1.029 * W / 1920) if qid == 'snow' else (1.0 * W / 2560)
    controller_id = w.next_id
    group_id = w.next_id + (1 if collide else 0)
    if collide:
        samples, triangles, ground, edge = mesh_data()
        script = """import { createWeatherController } from 'quickeffects';
const controller = createWeatherController({
	samples: %s, triangles: %s, meshId: %d, firstDepthSample: 0,
	weatherParticles: {
		snow: { falling: 'particles/quickeffects/snowperspectivefalling.json', colliding: 'particles/quickeffects/snowperspective.json' },
		rain: { falling: 'particles/quickeffects/rainperspective.json', colliding: 'particles/quickeffects/rainperspectiveimpacts.json' } },
	depthMaterial: engine.registerAsset('materials/quickeffects/weatherdepth.json') });
export const init = controller.init;
export const applyUserProperties = controller.applyUserProperties;
export const resizeScreen = controller.resizeScreen;
export const destroy = controller.destroy;
""" % (json.dumps(samples), json.dumps(triangles), 9000 + controller_id)
        w.add({"name": "Weather depth", "origin": {"value": "0 0 0", "script": script, "scriptproperties": {}},
               "angles": "0 0 0", "scale": "1 1 1"})
    group = {"name": qid.capitalize(), "origin": "0 0 0", "angles": {"value": "0 0 0"}, "scale": vec(scale, scale, 1),
             "parallaxDepth": "0.15 0.15", "qfxparent": qid}
    if qid == 'rain':
        group['angles'] = {"script": "export { applyRainAngle as applyUserProperties } from 'quickeffects';\n", "value": "0 0 0"}
    w.add(group)
    override = {"count": user(qid + 'amount', 1), "size": user(qid + 'size', 1),
                "colorn": user(qid + 'color', '1 1 1')}
    if qid == 'rain':
        override["controlpointangle0"] = {
            "script": "export { applyRainDepth as applyUserProperties } from 'quickeffects';\n", "value": "0 0 0"}
    particle = {"name": qid.capitalize() + " perspective", "particle": "particles/quickeffects/%s.json" % falling_name,
                "origin": "0 0 0", "angles": "0 0 0", "scale": "1 1 1", "parent": group_id, "solid": True,
                "instanceoverride": override, "qfx": qid, "qfxcollisionindex": 0}
    w.add(particle)
    w.save()
    copy_quickeffects(w, [qid], shared=[])
    copy_quickeffects(w, [], shared=['weatherdepth.json'])
    for fname, remove in ((falling_name, qid == 'rain'),):
        write('%s/particles/quickeffects/%s.json' % (w.name, fname), falling(qid + '/' + colliding + '.json', remove))
    add_gitignore(w.name, ['particles/quickeffects/%s.json' % falling_name])
    if qid == 'rain':
        # the falling rain's own material name
        pass
    scene_settings(w.name)


weather('qfx-snow', 'quick effect snow', 'snow', True)
weather('qfx-snow-nocollide', 'quick effect snow, image collisions off', 'snow', False)
weather('qfx-rain', 'quick effect rain', 'rain', True)
weather('qfx-rain-nocollide', 'quick effect rain, image collisions off', 'rain', False)
