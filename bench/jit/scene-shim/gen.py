#!/usr/bin/env python3
"""Extract a wallpaper's physics script and layer table for the throwaway engine shims.

    gen.py OUTDIR [WORKSHOP_ID]     (default 3734636606, More Physics)

Writes OUTDIR/module.mjs (the script with hooks to call init/update from the host), OUTDIR/layers.txt (one scene object per
line: parent index, name, origin, angles in degrees, scale), and copies bootstrap.js and shim.js next to them.
"""
import importlib.util, json, math, os, shutil, sys
here = os.path.dirname(os.path.abspath(__file__))
spec = importlib.util.spec_from_file_location('cb', os.path.join(here, '..', 'cannon-bench.py'))
cb = importlib.util.module_from_spec(spec); spec.loader.exec_module(cb)
out = sys.argv[1]; wid = sys.argv[2] if len(sys.argv) > 2 else '3734636606'
os.makedirs(out, exist_ok=True)
scene = json.loads(cb.read_pkg('%s/%s/scene.pkg' % (cb.W, wid))['scene.json'])
objs = scene['objects']
wemath = open(os.path.join(here, '../../../src/Scene/Script/programs/WEMath.js')).read().replace('export ', '')
WEMATH = 'const WEMath = (function () {\n' + wemath + '\nreturn { mix, lerp, clamp, saturate, smoothstep, smoothStep, step, sign, fract, deg2rad, rad2deg };\n})();\n'
holders = [(i, o['visible']) for i, o in enumerate(objs) if isinstance(o.get('visible'), dict) and 'script' in o['visible'] and len(o['visible']['script']) > 1000]
n = 0
for idx, holder in holders:
    script = holder['script'].replace("import * as WEMath from 'WEMath';", WEMATH)
    hook = ('\nObject.assign(scriptProperties.__hostValues, ' + json.dumps(holder.get('scriptproperties', {})) + ');\n' +
            'globalThis.__scripts.push({ init() { __wwBindLayer(__enumLayers()[%d]); return init(); }, update() { __wwBindLayer(__enumLayers()[%d]); return update(); } });\n' % (idx, idx))
    open(out + '/module%d.mjs' % n, 'w').write(script + hook)
    n += 1
print(n, 'scripts')
byid = {o['id']: i for i, o in enumerate(objs)}
def vec(v, default, deg=False):
    if not isinstance(v, str): return default
    p = [float(x) for x in v.split()]
    return [math.degrees(x) for x in p] if deg else p
with open(out + '/layers.txt', 'w') as f:
    for i, o in enumerate(objs):
        name = (o.get('name') or '').replace('\t', ' ')
        f.write('%d\t%s\t%s\t%s\t%s\n' % (byid.get(o.get('parent'), -1), name or '-',
            ' '.join('%.9g' % x for x in vec(o.get('origin'), [0, 0, 0])),
            ' '.join('%.9g' % x for x in vec(o.get('angles'), [0, 0, 0], True)),
            ' '.join('%.9g' % x for x in vec(o.get('scale'), [1, 1, 1]))))
src = os.path.join(here, '../../../src/Scene/Script/programs')
shutil.copy(src + '/bootstrap.js', out)
shutil.copy(here + '/shim.js', out)
print('%d layers' % len(objs))
