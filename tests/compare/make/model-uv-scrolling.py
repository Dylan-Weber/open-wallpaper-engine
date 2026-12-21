# 22g. model-uv-scrolling: generic4's UVSCROLLING combo (Wallpaper Engine 2.9) adds g_Time * uvscrollspeed to the
# texture coordinates in the vertex shader. A texture of four colours (red and green on top, blue and yellow below)
# on four cubes, left to right: no scrolling; UVSCROLLING 1 with speed 0 0 (still the texture); 0.05 0 (a quarter of
# the texture sideways after 5 s); 0 0.1 (half of it upwards after 5 s, wraps)
w = Scene3D('model-uv-scrolling', 'generic4 UVSCROLLING', ambient='1 1 1')
pixels = bytearray()
for y in range(8):
    for x in range(8):
        pixels += bytes([(255, 0, 0, 255), (0, 255, 0, 255), (0, 0, 255, 255), (255, 255, 0, 255)][(x // 4) + 2 * (y // 4)])
tex_file(w, 'quarters', 8, 8, bytes(pixels))
for col, (label, combos, speed) in enumerate((
        ('plain', {"LIGHTING": 0}, None),
        ('still', {"LIGHTING": 0, "UVSCROLLING": 1}, '0 0'),
        ('sideways', {"LIGHTING": 0, "UVSCROLLING": 1}, '0.05 0'),
        ('upwards', {"LIGHTING": 0, "UVSCROLLING": 1}, '0 0.1'))):
    model = textured_material(w, 'cube-%d' % col, ['quarters'], combos,
                              {"uvscrollspeed": speed} if speed else {})
    w.cube(label, model, -4.5 + col * 3, 0, 0, angles=(0.4, 0.5, 0))
w.save()
