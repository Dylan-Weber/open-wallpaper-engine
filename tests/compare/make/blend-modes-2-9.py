# blend-modes-2-9: the blending modes Wallpaper Engine 2.9 added (subtractive, modulate 2x, negative tint, inverse
# multiply, modulated additive) next to the older ones, each a rainbow layer at alpha 0.6 over a dark and a light band
MODES = ['translucent', 'additive', 'subtractive', 'modulate2x', 'negativetint', 'inversemultiply',
         'modulatedadditive', 'normal']
w = Wallpaper('blend-modes-2-9', 'the blending modes of Wallpaper Engine 2.9', clear='0.5 0.5 0.5')
for i, blending in enumerate(MODES):
    x = 140 + i * 235
    w.solid('dark %s' % blending, x, 700, 200, 300, '0.15 0.3 0.6')
    w.solid('light %s' % blending, x, 380, 200, 300, '0.9 0.8 0.5')
    model = w.texture_model('rainbow_%s' % blending, 'gradient/gradient_rainbow', blending=blending)
    w.image('layer %s' % blending, model, x, 540, 64, 2, scale='3 280 1', alpha=0.6)
w.save()
clock_probe.stamp(os.path.join(HERE, 'blend-modes-2-9'))
