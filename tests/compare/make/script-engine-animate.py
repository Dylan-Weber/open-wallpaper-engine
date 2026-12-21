# script-engine-animate: engine.animate (Wallpaper Engine 2.9). A driver layer's script animates the layers of a grid,
# each one a different way to call it; every animation has finished (or been stopped) well before the captured frame, so
# the picture shows where each ended:
#   row 1: origin to a place (from the layer's place), origin with an explicit start, a delayed one in milliseconds
#   row 2: colour to green (Vec3), alpha to 0.4, scale to 2 (a getter and a setter) with ease-in-out
#   row 3: a stopped animation (stays where it was started), a replaced one (ends where the second one says),
#          an onComplete that turns the layer blue
w = Wallpaper('script-engine-animate', 'engine.animate moves layers to known places')
cols = (300, 700, 1100, 1500)
rows = (850, 540, 230)
names = ['a origin', 'b origin from', 'c delayed ms', 'd colour', 'e alpha', 'f scale getset', 'g stopped', 'h replaced',
         'i oncomplete']
for i, name in enumerate(names):
    w.solid(name, 160 + 480 * (i % 3), rows[i // 3], 100, 100, color='1 0.5 0.1')
script = """'use strict';

export function init() {
	const L = (n) => thisScene.getLayer(n);
	// a: from where it is (160, 850) to (640, 950)
	engine.animate(L('a origin'), 'origin', new Vec3(640, 950, 0), { seconds: 1 });
	// b: from an explicit start
	engine.animate(L('b origin from'), 'origin', new Vec3(100, 100, 0), new Vec3(1000, 700, 0), { seconds: 2 });
	// c: after a delay in milliseconds, in milliseconds
	engine.animate(L('c delayed ms'), 'origin', new Vec3(1700, 800, 0), { delaymilliseconds: 1500, milliseconds: 1500 });
	engine.animate(L('d colour'), 'color', new Vec3(0, 1, 0), { seconds: 2, easing: IEngineAnimationOptions.EASING_EASE_IN });
	engine.animate(L('e alpha'), 'alpha', 0.4, { seconds: 1, easing: IEngineAnimationOptions.EASING_EASE_OUT });
	const f = L('f scale getset');
	engine.animate(() => f.scale.x, (v) => { f.scale = new Vec3(v, v, 1); }, 2, { seconds: 2, easing: IEngineAnimationOptions.EASING_EASE_IN_OUT });
	// g: stopped at once, stays put
	const stop = engine.animate(L('g stopped'), 'origin', new Vec3(1700, 100, 0), { seconds: 2 });
	stop();
	// h: the second animation replaces the first
	engine.animate(L('h replaced'), 'origin', new Vec3(100, 500, 0), { seconds: 2 });
	engine.animate(L('h replaced'), 'origin', new Vec3(1300, 400, 0), { seconds: 1 });
	// i: onComplete
	engine.animate(L('i oncomplete'), 'alpha', 1, 1, { seconds: 1, onComplete: () => { L('i oncomplete').color = new Vec3(0, 0, 1); } });
}

export function update(value) {
	return value;
}
"""
w.add({"name": "driver", "image": "models/util/solidlayer.json", "size": "10 10", "color": "0 0 0", "alpha": 0,
       "origin": {"value": "10 10 0", "script": script, "scriptproperties": {}}, "angles": "0 0 0",
       "scale": "1 1 1", "alignment": "center"})
w.save()
