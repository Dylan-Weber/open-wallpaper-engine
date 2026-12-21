# light-clustered: Wallpaper Engine 2.9 lights a scene through one clustered light buffer, which holds every light
# of the scene (up to 256 on DirectX): the scene's light config no longer counts the point, spot and tube lights, and
# a scene with more lights than the older lighting had slots lights with all of them. Twelve point lights (more than
# the eight slots of owe's Lighting V1, and with the light config counting none) in a row, each its own color, light
# a white wall, each one a pool of its color; with only eight slots the last four pools are missing.
w = Scene3D('light-clustered', 'twelve point lights in a row', ambient='0.02 0.02 0.02')
lit = w.material('lit', '1 1 1', lighting=True)
w.cube('wall', lit, 0, 0, -1, (0, 0, 0), '8 2.5 0.1')
colors = ['1 0 0', '1 0.5 0', '1 1 0', '0.5 1 0', '0 1 0', '0 1 0.5', '0 1 1', '0 0.5 1', '0 0 1', '0.5 0 1', '1 0 1',
          '1 1 1']
for i, color in enumerate(colors):
    w.light('point %d' % i, 'lpoint', -6.6 + i * 1.2, 0, 1.5, color, 10, 3.5)
# 2.9 reads only the directional counts of the light config
w.light_config = lambda: {"point": 0, "spot": 0, "tube": 0, "directional": 0}
w.save()
