# light-volumetrics: Wallpaper Engine 2.9's directional light volumetrics (its "volumetrics" setting, medium by
# default): a sun that casts a shadow map and volumetrics shines from the camera's side through the gap between two
# cubes standing in a row; the air between them and the wall behind is lit where the light passes (a shaft through
# the gap) and dark in the cubes' shadows. The light's volumetricsexponent is saved as Wallpaper Engine 2.9 does.
# Reference taken with "volumetrics": "high"; render with --volumetrics high.
w = Scene3D('light-volumetrics', 'directional light volumetrics through a gap', ambient='0.03 0.03 0.03')
lit = w.material('lit', '1 1 1', lighting=True)
grey = w.material('grey', '0.35 0.4 0.5', lighting=True)
w.cube('wall', lit, 0, 0, -4, (0, 0, 0), '8 4.5 0.1')
w.cube('left cube', grey, -2.2, 0, -1, (0, 0, 0), '1.5 3 0.5')
w.cube('right cube', grey, 2.2, 0, -1, (0, 0, 0), '1.5 3 0.5')
w.light('sun', 'ldirectional', 0, 0, 8, '1 0.9 0.7', 2, 30, (0.0, 1.5708 + 0.6, 0.0),
        castshadow=True, castvolumetrics=True, density=2.0, volumetricsscattering=0.35, volumetricsexponent=1.0,
        distance=100.0, cascadedistance0=3, cascadedistance1=10, cascadedistance2=100, lightsourcesize=0,
        penumbra=1.0)
w.light_config = lambda: {"point": 0, "spot": 0, "tube": 0, "directional": 1, "directionalshadow": 1}
w.save()
with open(os.path.join(HERE, w.name, 'compare.json'), 'w') as f:
    json.dump({"volumetrics": "high"}, f, indent=2)
    f.write('\n')
