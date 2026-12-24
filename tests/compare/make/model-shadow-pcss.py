# model-shadow-pcss: Wallpaper Engine 2.9's soft shadows (its "pcss" setting, off by default, which works at high and
# ultra shadows): a cube in front of a lit wall, a spot light with a wide penumbra off to one side. The shadow's edge
# is hard at the cube's corners, where it touches the wall, and softens as the cube's edge gets farther from the wall
# (reference taken with "pcss": true and shadows ultra; render with --pcss --shadow-quality ultra)
w = Scene3D('model-shadow-pcss', 'soft shadows (pcss) of a spot light', ambient='0.05 0.05 0.05')
lit = w.material('lit', '1 1 1', lighting=True)
w.cube('wall', lit, 0, 0, -1, (0, 0, 0), '12 7 0.2')
# a cube standing off the wall, and a bar lying on it (the bar's shadow stays sharp, the cube's is soft)
w.cube('cube', lit, 1, 0.5, 2, (0.3, 0.5, 0), '1.2 1.2 1.2')
w.cube('bar', lit, -1.5, -1.5, -0.7, (0, 0, 0), '1.6 0.5 0.3')
w.light('spot', 'lspot', 8, 3, 6, '1 1 1', 3, 40, (0, 2.47, -0.3), innercone=30, outercone=50, castshadow=True,
        penumbra=4)
for o in w.objects:
    if 'model' in o:
        o['castshadow'] = True
w.light_config = lambda: {"point": 0, "spot": 1, "tube": 0, "directional": 0, "spotshadow": 1}
w.save()
with open(os.path.join(HERE, w.name, 'compare.json'), 'w') as f:
    json.dump({"shadow_quality": "ultra", "pcss": True}, f, indent=2)
    f.write('\n')
