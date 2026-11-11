#!/usr/bin/env python3
"""JavaScript engine comparison on the physics More Physics (Workshop 3734636606) runs: its inlined cannon-es stepping a
tower of 14 x 32 boxes, with the wallpaper's own world settings (SAP broadphase, split solver, 8 iterations, sleeping),
plus a micro workload shaped like scene scripts (hundreds of tiny update() calls a frame through accessors).

    jit/cannon-bench.py [--engines engines.json] [--runs 3] [--only NAME,...] [--emit DIR]

Extracts the script from the wallpaper's scene.pkg, keeps the cannon-es part (up to "end cannon-es scope"), appends a
world and times world.step(1/60). Each engine is a command prefix that takes the script path last; engines.json maps
a label to {"cmd": [...], "env": {...}}. The default table is DEFAULT_ENGINES below; missing binaries are skipped.
Every engine runs RUNS times; the median per metric is reported, with peak RSS (GNU time) and the startup time of an
empty script. Parity is macroscopic (mean/max height, bodies asleep, contacts), not bit-exact: engines differ in the last float digits.
"""
import argparse
import json
import os
import re
import statistics
import struct
import subprocess
import sys
import tempfile
import time
W = os.path.expanduser('~/snap/steam/common/.local/share/Steam/steamapps/workshop/content/431960')
BENCH = r'''
function run(layers, perLayer, steps, label) {
    const world = new _ce.World({ gravity: new _ce.Vec3(0, -9.81, 0), broadphase: new _ce.SAPBroadphase(), allowSleep: true });
    const solver = new _ce.GSSolver(); solver.iterations = 8; world.solver = new _ce.SplitSolver(solver);
    const mat = new _ce.Material({ friction: 0.4, restitution: 0.1 });
    const floor = new _ce.Body({ mass: 0, material: mat }); floor.addShape(new _ce.Plane());
    floor.quaternion.setFromEuler(-Math.PI / 2, 0, 0); world.addBody(floor);
    const R = 20;
    for (let l = 0; l < layers; l++) for (let i = 0; i < perLayer; i++) {
        const b = new _ce.Body({ mass: 1, material: mat });
        b.addShape(new _ce.Box(new _ce.Vec3(2.5, 2.5, 2.5)));
        const a = (i + (l & 1) * 0.5) / perLayer * Math.PI * 2;
        b.position.set(Math.cos(a) * R, 2.5 + l * 5.01, Math.sin(a) * R);
        b.quaternion.setFromEuler(0, -a, 0);
        world.addBody(b);
    }
    const per = [];
    const snap = {};
    const stats = () => { let sy = 0, my = 0; for (const b of world.bodies) { sy += b.position.y; my = Math.max(my, b.position.y); }
        return (sy / world.bodies.length).toFixed(3) + '/' + my.toFixed(3) + '/' + world.contacts.length; };
    for (let s = 0; s < steps; s++) {
        const t = Date.now(); world.step(1 / 60); per.push(Date.now() - t);
        if (s === 29 || s === 99) snap[s + 1] = stats();
    }
    const mean = per.reduce((a, b) => a + b, 0) / steps;
    // macroscopic summary: engines may differ in the last float digits, but the tower must settle the same way
    let sy = 0, my = 0, asleep = 0, drift = 0;
    for (const b of world.bodies) {
        sy += b.position.y; my = Math.max(my, b.position.y); if (b.sleepState === 2) asleep++;
        drift += Math.hypot(b.position.x, b.position.z);
    }
    console.log(label, 'bodies', world.bodies.length, 'steps', steps, 'mean ms/step', mean.toFixed(2),
        'first30', (per.slice(0, 30).reduce((a, b) => a + b, 0) / 30).toFixed(2),
        'last30', (per.slice(-30).reduce((a, b) => a + b, 0) / 30).toFixed(2), 'contacts', world.contacts.length, 'meany', (sy / world.bodies.length).toFixed(3), 'maxy', my.toFixed(3), 'asleep', asleep, 'at30', snap[30], 'at100', snap[100], 'drift', (drift / world.bodies.length).toFixed(3));
}
run(2, 8, 300, 'small');
run(14, 32, 300, 'tower');
'''



E = os.path.expanduser('~/jit-engines')
DEFAULT_ENGINES = {
    'node (V8 JIT)': {'cmd': ['node']},
    'node --jitless': {'cmd': ['node', '--jitless']},
    'quickjs-ng -O3': {'cmd': [E + '/build-qjs-o3/qjs']},
    'quickjs-ng PGO+LTO': {'cmd': [E + '/build-qjs-pgo/qjs']},
    'jsc (JIT)': {'cmd': [E + '/harness/jsc-run']},
    'jsc (JSC_useJIT=0)': {'cmd': [E + '/harness/jsc-run'], 'env': {'JSC_useJIT': '0'}},
    'spidermonkey (default)': {'cmd': [E + '/harness/sm-run']},
    'spidermonkey (no ion/baseline)': {'cmd': [E + '/harness/sm-run', '--no-ion', '--no-baseline']},
    'quickjs-jit': {'cmd': [E + '/harness/qjsjit-run']},
}
MICRO = r'''
// 448 "layers", each with an update() that reads and writes its origin and scale through accessors whose bodies call
// built-in natives, the way a scene script goes through host getters/setters.
const N = 448, FRAMES = 600;
function makeLayer(i) {
    const st = { x: i, y: i * 2, z: 0, s: 1 };
    const layer = {};
    for (const k of ['x', 'y', 'z', 's'])
        Object.defineProperty(layer, k, { get() { return Math.fround(st[k]); }, set(v) { st[k] = Math.fround(v); } });
    return layer;
}
const layers = [], updates = [];
for (let i = 0; i < N; i++) {
    const l = makeLayer(i);
    layers.push(l);
    let t = 0;
    updates.push(function update(dt) {
        t += dt;
        l.x = l.x + Math.sin(t + i) * 0.5;
        l.y = Math.max(l.y - 0.01, Math.abs(l.x) * 0.25);
        l.s = 1 + 0.1 * Math.cos(t * 2 + l.y);
        return l.s;
    });
}
const per = [];
let sum = 0;
for (let f = 0; f < FRAMES; f++) {
    const t0 = Date.now();
    for (let i = 0; i < N; i++) sum += updates[i](1 / 60);
    per.push(Date.now() - t0);
}
const avg = a => a.reduce((x, y) => x + y, 0) / a.length;
console.log('micro frames', FRAMES, 'mean ms/frame', avg(per).toFixed(3), 'first30', avg(per.slice(0, 30)).toFixed(3),
    'last30', avg(per.slice(-30)).toFixed(3), 'sum', sum.toFixed(6));
'''


def run_one(spec, js, tmp):
    env = dict(os.environ, **spec.get('env', {}))
    timef = os.path.join(tmp, 'time')
    t0 = time.perf_counter()
    r = subprocess.run(['/usr/bin/time', '-f', '%M %e', '-o', timef] + spec['cmd'] + [js], capture_output=True, text=True,
                       env=env)
    wall = time.perf_counter() - t0
    rss = open(timef).read().split()[-2]
    return r.stdout.strip(), int(rss) / 1024, wall, r.stderr.strip()[-300:]


def num(line, key):
    m = re.search(r'\b' + re.escape(key) + r' (-?[0-9.]+)', line)
    return float(m.group(1)) if m else None


def read_pkg(path):
    d = open(path, 'rb').read()
    n = struct.unpack_from('<I', d, 0)[0]
    o = 4 + n
    cnt = struct.unpack_from('<I', d, o)[0]
    o += 4
    ents = []
    for _ in range(cnt):
        ln = struct.unpack_from('<I', d, o)[0]
        o += 4
        name = d[o:o + ln].decode()
        o += ln
        off, size = struct.unpack_from('<II', d, o)
        o += 8
        ents.append((name, off, size))
    return {n: d[o + off:o + off + s] for n, off, s in ents}



def main():
    ap = argparse.ArgumentParser()
    ap.add_argument('--engines')
    ap.add_argument('--runs', type=int, default=3)
    ap.add_argument('--only')
    ap.add_argument('--emit', help='write the scripts here and exit')
    ap.add_argument('--out', help='write the raw results as JSON')
    args = ap.parse_args()
    engines = json.load(open(args.engines)) if args.engines else DEFAULT_ENGINES
    if args.only:
        engines = {k: v for k, v in engines.items() if k in args.only.split(',')}
    scene = json.loads(read_pkg(W + '/3734636606/scene.pkg')['scene.json'])
    script = scene['objects'][1]['visible']['script']
    lib = script.split('} // end cannon-es scope')[0] + '}\n'
    lib = lib.replace("'use strict';", '', 1)
    with tempfile.TemporaryDirectory() as tmp:
        scripts = {'cannon': lib + BENCH, 'micro': MICRO, 'empty': ''}
        paths = {}
        for k, v in scripts.items():
            paths[k] = os.path.join(args.emit or tmp, k + '.js')
            os.makedirs(os.path.dirname(paths[k]), exist_ok=True)
            open(paths[k], 'w').write(v)
        if args.emit:
            return
        results = {}
        for label, spec in engines.items():
            if not os.path.exists(spec['cmd'][0]) and not subprocess.run(['which', spec['cmd'][0]], capture_output=True).returncode == 0:
                print('== %s: not available, skipped' % label)
                continue
            print('== ' + label, flush=True)
            res = {'startup_ms': [], 'cannon': [], 'micro': [], 'rss': [], 'errors': []}
            for _ in range(args.runs):
                out, rss, wall, err = run_one(spec, paths['empty'], tmp)
                res['startup_ms'].append(wall * 1000)
                out, rss, wall, err = run_one(spec, paths['cannon'], tmp)
                tower = [l for l in out.splitlines() if l.startswith('tower')]
                res['cannon'].append(tower[0] if tower else out[-200:] + err)
                res['rss'].append(rss)
                out, rss2, wall, err = run_one(spec, paths['micro'], tmp)
                res['micro'].append(out.splitlines()[-1] if out else err)
            def med(rows, key):
                v = [num(r, key) for r in rows]
                v = [x for x in v if x is not None]
                return statistics.median(v) if v else None
            summary = {
                'startup_ms': statistics.median(res['startup_ms']), 'peak_rss_mb': statistics.median(res['rss']),
                'tower_mean': med(res['cannon'], 'ms/step'), 'tower_first30': med(res['cannon'], 'first30'),
                'tower_last30': med(res['cannon'], 'last30'), 'contacts': med(res['cannon'], 'contacts'),
                'meany': med(res['cannon'], 'meany'), 'maxy': med(res['cannon'], 'maxy'),
                'asleep': med(res['cannon'], 'asleep'), 'at30': re.search(r'at30 (\S+)', res['cannon'][0]).group(1) if 'at30' in res['cannon'][0] else None, 'at100': re.search(r'at100 (\S+)', res['cannon'][0]).group(1) if 'at100' in res['cannon'][0] else None, 'drift': med(res['cannon'], 'drift'),
                'micro_mean': med(res['micro'], 'ms/frame'), 'micro_first30': med(res['micro'], 'first30'),
                'micro_last30': med(res['micro'], 'last30'),
                'micro_sum': sorted({re.search(r'sum (\S+)', r).group(1) for r in res['micro'] if 'sum' in r}),
                'raw_cannon': res['cannon'][0], 'raw_micro': res['micro'][0],
            }
            results[label] = summary
            print(json.dumps(summary), flush=True)
        if args.out:
            json.dump(results, open(args.out, 'w'), indent=1)


if __name__ == '__main__':
    main()
