# 61. animation-time-of-day: timeline animations in Wallpaper Engine 2.9's "time of day" mode show the day: a clip of
# 24 frames (a time step of an hour) is at frame 6 at 06:00 and at frame 18 at 18:00, on the machine's clock. Stamped
# with the clock probe, which records the date and time zone for owe_compare to give the viewer.
w = Wallpaper('animation-time-of-day', 'timeline animations that follow the time of day', clear='0.1 0.1 0.1')


def day(channels, relative=False):
    data = animation(channels, length=24, mode='timeofday', relative=relative)
    data["options"]["wraploop"] = True
    return data


# a bar as long as the hour (frame f = f / 24 of the width), by the scale of the layer
w.add({"name": "hour", "image": "models/util/solidlayer.json", "size": "1600 100", "color": "1 0.4 0.3",
       "alpha": 1, "angles": "0 0 0", "alignment": "left", "visible": True, "origin": "160 800 0",
       "scale": {"value": "0 0 0", "animation": day([[(0, 0), (24, 1)], [(0, 1), (24, 1)], [(0, 1), (24, 1)]])}})
# a square that goes up at noon and is back down at night (keys every six hours)
w.add({"name": "sun", "image": "models/util/solidlayer.json", "size": "150 150", "color": "1 0.9 0.2",
       "alpha": 1, "angles": "0 0 0", "scale": "1 1 1", "alignment": "center", "visible": True,
       "origin": {"value": "300 300 0", "animation": day([[(0, 0), (6, 400), (12, 800), (18, 400), (24, 0)],
                                                         [(0, 0), (24, 0)], [(0, 0), (24, 0)]], relative=True)}})
# a layer that is dark at night and bright at noon
w.add({"name": "light", "image": "models/util/solidlayer.json", "size": "400 400", "color": "1 1 1",
       "angles": "0 0 0", "scale": "1 1 1", "alignment": "center", "visible": True, "origin": "1200 350 0",
       "alpha": {"value": 1.0, "animation": day([[(0, 0.1), (12, 1), (24, 0.1)]])}})
# a layer that is blue at night and turns red by day
w.add({"name": "colour", "image": "models/util/solidlayer.json", "size": "300 300", "color":
       {"value": "0 0 0", "animation": day([[(0, 0), (6, 0.2), (12, 1), (18, 0.6), (24, 0)],
                                            [(0, 0), (24, 0)], [(0, 0.8), (12, 0), (24, 0.8)]])},
       "alpha": 1, "angles": "0 0 0", "scale": "1 1 1", "alignment": "center", "visible": True, "origin": "1650 350 0"})
w.save()
clock_probe.stamp(os.path.join(HERE, 'animation-time-of-day'))
