# model-ssao: Wallpaper Engine 2.9's ambient occlusion (its "ssao" setting, off by default, from medium up): lit boxes
# in the corner of a floor and a wall, under strong ambient light, darken where they meet (it darkens the ambient
# part of the lighting only). Reference taken with "ssao": "high"; render with --ssao high.
w = Scene3D('model-ssao', 'ambient occlusion (ssao) in a corner', ambient='0.6 0.6 0.6')
lit = w.material('lit', '1 1 1', lighting=True)
w.cube('floor', lit, 0, -2, 0, (0, 0, 0), '12 0.2 8')
w.cube('wall', lit, 0, 0, -3.9, (0, 0, 0), '12 5 0.2')
w.cube('big box', lit, -1.2, -1.2, -2.4, (0, 0.3, 0), '1.6 1.6 1.6')
w.cube('small box', lit, 0.6, -1.5, -2.8, (0, -0.2, 0), '0.9 0.9 0.9')
w.cube('stacked box', lit, 0.6, -0.55, -2.8, (0, 0.1, 0), '0.6 0.6 0.6')
w.light('sun', 'ldirectional', 0, 4, 4, '1 1 1', 0.8, 30, (0.6, 0.5, 0))
w.light_config = lambda: {"point": 0, "spot": 0, "tube": 0, "directional": 1}
w.save()
with open(os.path.join(HERE, w.name, 'compare.json'), 'w') as f:
    json.dump({"ssao": "high"}, f, indent=2)
    f.write('\n')
