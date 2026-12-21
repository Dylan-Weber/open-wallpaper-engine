# 22k. sprites-3d: Wallpaper Engine 2.9's sprite layers in a 3D scene ("sprite": the path of a billboard4 material with
# the SPRITE combo). A 16x8 picture (red, green on top; blue, yellow below; so its aspect is 1:2 and its turning
# shows) drawn as sprites of size 3: top row, left to right, screen aligned, screen aligned and rotated 30 degrees,
# cylindrical (about the up axis), fixed (flat, facing up); bottom row: pivot 0 0 (a marker cube at its origin), oriented
# towards the screen centre (it sits right of the middle), camera relative (stays 12 in front of the camera), and
# tinted (colour and alpha). The camera looks from 0 3 12.
w = Scene3D('sprites-3d', 'sprite layers in a 3D scene', ambient='0.5 0.5 0.5', eye='0 3 12')
pixels = bytearray()
for y in range(8):
    for x in range(16):
        pixels += bytes([(255, 0, 0, 255), (0, 255, 0, 255), (0, 0, 255, 255), (255, 255, 0, 255)][(x // 8) + 2 * (y // 4)])
tex_file(w, 'quarters', 16, 8, bytes(pixels))
w.files['materials/sprite.json'] = {"passes": [{
    "shader": "billboard4", "blending": "translucent", "cullmode": "nocull", "depthtest": "enabled",
    "depthwrite": "disabled", "combos": {"SPRITE": 1, "LIGHTING": 0, "FOG": 0}, "textures": ["quarters"]}]}


def sprite(name, x, y, z=0, **extra):
    return w.add({"name": name, "sprite": "materials/sprite.json", "origin": vec(x, y, z), "scale": "1 1 1",
                  "angles": "0 0 0", "size": 3, **extra})


sprite('aligned', -6, 3)
sprite('rotated', -2, 3, rotation=30)
sprite('cylindrical', 2, 3, orientation=1, axis="0 1 0")
sprite('fixed', 6, -0.3, orientation=2, axis="0 1 0")
sprite('pivot', -6, -3, pivot="0 0")
w.cube('pivot marker', w.material('white', '1 1 1'), -6, -3, 0, scale='0.1 0.1 0.1')
sprite('to center', 5.5, -3.3, orienttowardsscreencenter=True)
sprite('camera relative', 0, -1, -12, camerarelative=True, size=2)
sprite('tinted', -2, -3, color="1 0.4 0.4", alpha=0.5)
w.save()
