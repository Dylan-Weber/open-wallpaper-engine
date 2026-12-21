# script-camera-api: Wallpaper Engine 2.9's SceneScript camera API (ICamera, ICameraPath, cameraEvent). A camera layer
# with four paths (A, B, C and a hidden one) is steered by a script on its angles, and every camera event it gets lights
# a marker: row 1 the paths that started (slot k = the k-th start, coloured A red, B green, C blue), row 2 the paths that
# completed, row 3 the allpathscompleted events; the three squares at the top say what the script read at the end.
#   0 s    the sequence plays A, B, C once (repeatsequence is off; path C runs at rate 2): S A, C A, S B, C B, S C, C C, all
#   5 s    restartSequence(): S A, then at 5.6 s skipPath(): S B (A does not complete), C B, S C, C C, all
#   9 s    playPath('A') and queuePath('C') (a finished sequence starts again): S A, C A, S C, C C, all
# So at frame 350 (11.7 s): 8 starts (A B C A B C A C), 7 completions (A B C B C A C), 3 alls, the camera holds C's end.
# The checks (top squares, green when true): getPathCount() counts the hidden path; getCurrentPath() is C; the sequence
# is finished.
SLOTS = 8
w = Scene3D('script-camera-api', 'camera paths steered and observed by a script, events lit as markers',
            eye='0 0 12')
colors = {'A': '1 0.25 0.25', 'B': '0.25 1 0.25', 'C': '0.3 0.4 1', 'X': '1 1 1'}
materials = {name: w.material('marker_' + name, color) for name, color in colors.items()}
red = w.material('check_no', '1 0.2 0.2')
green = w.material('check_yes', '0.2 1 0.2')
grey = w.material('slot', '0.18 0.18 0.2')


# (a marker that is not lit is drawn at a tiny size: a layer that starts hidden is not built, a script could not show it)
def marker(layer_name, material, x, y, size=0.55):
    return w.cube(layer_name, material, x, y, 0, scale='%g %g %g' % ((0.0001,) * 3))


for row, prefix, y in (('starts', 's', -2.2), ('completions', 'c', -3.6)):
    for slot in range(SLOTS):
        x = (slot - (SLOTS - 1) / 2) * 1.5
        w.cube('%s slot %d' % (row, slot), grey, x, y, -0.3, scale='0.7 0.7 0.1')
        for name in 'ABC':
            marker('%s%d%s' % (prefix, slot, name), materials[name], x, y)
for slot in range(3):
    x = (slot - 1) * 1.5
    w.cube('all slot %d' % slot, grey, x, -5.0, -0.3, scale='0.7 0.7 0.1')
    marker('a%dX' % slot, materials['X'], x, -5.0)
for index, check in enumerate(('count', 'current', 'finished')):
    x = (index - 1) * 1.5
    w.cube('%s no' % check, red, x, 3.5, 0, scale='0.6 0.6 0.6')
    marker('check %s yes' % check, green, x, 3.5)


def key(x):
    return animation([[(0, x[0]), (30, x[1])], [(0, 0), (30, 0)], [(0, 12), (30, 12)]], length=30)


def center(x):
    return animation([[(0, x[0]), (30, x[1])], [(0, 0), (30, 0)], [(0, 0), (30, 0)]], length=30)


options = {"fps": 30, "length": 30, "mode": "single", "wraploop": None}
paths = []
for index, (name, xs, visible) in enumerate((('A', (-1, 0), True), ('B', (0, 1), True), ('C', (1, 0), True),
                                              ('hidden', (4, 4), False))):
    paths.append({"id": 10 + index, "name": name, "visible": visible, "options": options,
                  "eye": key(xs), "center": center(xs)})
w.files['paths/cam.json'] = {"paths": paths}

script = """'use strict';
let started = 0, completed = 0, all = 0, step = 0;
function show(name, size = 0.55) {
	const layer = thisScene.getLayer(name);
	if (layer) layer.scale = new Vec3(size, size, size);
}
export function init() {
	const camera = thisLayer;
	camera.repeatsequence = false;
	camera.getPath('C').rate = 2;
}
export function cameraEvent(event, value) {
	if (event.type === CameraEvent.TYPE_PATH_STARTED) show('s' + (started++) + event.path.name);
	else if (event.type === CameraEvent.TYPE_PATH_COMPLETED) show('c' + (completed++) + event.path.name);
	else if (event.type === CameraEvent.TYPE_ALL_PATHS_COMPLETED) show('a' + (all++) + 'X');
	return value;
}
export function update(value) {
	const camera = thisLayer;
	const t = engine.runtime;
	if (step === 0 && t > 5) { step = 1; camera.restartSequence(); }
	if (step === 1 && t > 5.6) { step = 2; camera.skipPath(); }
	if (step === 2 && t > 9) { step = 3; camera.playPath('A'); camera.queuePath('C'); }
	const current = camera.getCurrentPath();
	const checks = [camera.getPathCount() === 4, current !== null && current.name === 'C', camera.isSequenceFinished()];
	const names = ['count', 'current', 'finished'];
	for (let i = 0; i < 3; ++i) {
		const yes = thisScene.getLayer('check ' + names[i] + ' yes');
		const no = thisScene.getLayer(names[i] + ' no');
		const ok = checks[i] && step === 3 && t > 11;
		if (yes) yes.scale = new Vec3(ok ? 0.6 : 0.0001, ok ? 0.6 : 0.0001, ok ? 0.6 : 0.0001);
		if (no) no.scale = new Vec3(ok ? 0.0001 : 0.6, ok ? 0.0001 : 0.6, ok ? 0.0001 : 0.6);
	}
	return value;
}
"""
w.add({"name": "cam", "camera": "default", "path": "paths/cam.json", "queuemode": "sequential",
       "origin": "0 0 12", "angles": {"value": "0 0 0", "script": script, "scriptproperties": {}},
       "fov": 50, "zoom": 1, "visible": True})
w.save()
with open(os.path.join(HERE, 'script-camera-api', 'compare.json'), 'w') as f:
    json.dump({"fps": 30}, f)
