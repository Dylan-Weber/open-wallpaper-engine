# text-path-deform: Wallpaper Engine 2.9's "Deform along path" on text layers. One arch of a path in each quarter of the
# picture and one line of text on each: fixed length (the text's picture bent along the arch, at half way), reveal
# (the whole arch, uncovered to 0.6 with a feather), characters (each letter put on the arch and turned with it) and
# words (each word). The text is white on the dark clear colour, with no background box, so the picture shows the
# letters' own turn and spacing.
w = Wallpaper('text-path-deform', 'text layers deformed along paths: fixed length, reveal, characters, words',
              clear='0.08 0.08 0.1')


def arch(name, x, y):
    return path_object(w, name, x, y, [path_point(-330, 0, 2, outgoing=(0, 300)),
                                       path_point(330, 0, 2, incoming=(0, 300))])


def line(name, x, y, mode, **keys):
    source = arch('arch ' + name, x, y - 120)
    return text_layer(w, name, x, y, 'Text along a path', 'center', 'center', size="520 60", padding=0,
                      pointsize=14, opaquebackground=False, pathdeform=True, pathdeformsource=source,
                      pathdeformmode=mode, **keys)


line('fixed length', 480, 810, 0, pathdeformprogress=0.5, pathdeformlength=520, pathdeformwidth=70)
line('reveal', 1440, 810, 2, pathdeformprogress=0.6, pathdeformfeather=90, pathdeformlength=700,
     pathdeformwidth=70)
line('characters', 480, 270, 3, pathdeformprogress=0.5)
line('words', 1440, 270, 4, pathdeformprogress=0.5)
w.save()
