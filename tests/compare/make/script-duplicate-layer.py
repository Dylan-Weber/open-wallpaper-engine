# script-duplicate-layer: thisScene.createLayer(configuration, index) and thisScene.duplicateLayer(layer) (Wallpaper Engine
# 2.9) put a layer at a known place in the layer list, which the picture shows by what covers what.
#   top row, three pairs of overlapping squares (red below green), each with a big yellow layer made at index 0 (under
#   both), at the index of the green one (over red, under green) and 99 (past the end: on top of both)
#   right: the script's own layer (blue) and a white one above it; a yellow layer made with IScene.AFTER lies between
#   bottom row: red, green, blue squares in a row of overlaps; the red one is duplicated twice (the copies are moved
#   and coloured), each copy right after its original: over red, under green
w = Wallpaper('script-duplicate-layer', 'layers made at an index and duplicated')


def pair(name, x, y):
    w.solid(name + ' red', x - 60, y, 220, 220, color='1 0 0')
    w.solid(name + ' green', x + 60, y, 220, 220, color='0 1 0')


pair('p', 260, 800)
pair('q', 760, 800)
pair('r', 1260, 800)
w.solid('base red', 300, 280, 260, 260, color='1 0 0')
w.solid('base green', 560, 280, 260, 260, color='0 1 0')
w.solid('base blue', 820, 280, 260, 260, color='0.2 0.2 1')
script = """'use strict';

export function init() {
	const big = (x, y) => ({ color: new Vec3(1, 1, 0), size: new Vec3(320, 320, 0).toString(), origin: new Vec3(x, y, 0).toString() });
	thisScene.createLayer(big(260, 800), 0);
	thisScene.createLayer(big(760, 800), thisScene.getLayerIndex('q green'));
	thisScene.createLayer(big(1260, 800), 99);
	const own = thisScene.createLayer({ color: new Vec3(1, 1, 0), size: '120 120 0', origin: '1700 620 0' }, IScene.AFTER);
	const copy = thisScene.duplicateLayer('base red');
	copy.origin = new Vec3(440, 280, 0);
	copy.color = new Vec3(1, 1, 0);
	const again = thisScene.duplicateLayer(copy);
	again.origin = new Vec3(500, 360, 0);
	again.color = new Vec3(1, 0, 1);
}

export function update(value) {
	return value;
}
"""
w.add({"name": "own", "image": "models/util/solidlayer.json", "size": "200 200", "color": "0.2 0.2 1", "alpha": 1,
       "origin": {"value": "1700 600 0", "script": script, "scriptproperties": {}}, "angles": "0 0 0",
       "scale": "1 1 1", "alignment": "center"})
w.solid('white', 1780, 700, 200, 200, color='1 1 1')
w.save()
