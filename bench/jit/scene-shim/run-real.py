#!/usr/bin/env python3
"""Run the throwaway engine shims on one extracted scene (gen.py output) and report per-frame script time.

    run-real.py DIR [--runs 3] [--frames 600] [--out results.json] [--engine label=path ...]

Each engine runs RUNS times; per run the update() time of every frame is recorded; the report takes the median across runs of
mean, p50, p99, max, frames over 16.6 ms in the first 300 frames (the first 5 s at 60 fps), and peak RSS.
"""
import argparse, json, os, re, statistics, subprocess, tempfile

DEFAULT = {'quickjs-ng -O3': 'shim-qjs', 'quickjs-ng PGO+LTO': 'shim-qjs-pgo', 'spidermonkey 140': 'shim-sm', 'v8 12.4': 'shim-v8'}

def main():
    ap = argparse.ArgumentParser(); ap.add_argument('dir'); ap.add_argument('--runs', type=int, default=3)
    ap.add_argument('--frames', type=int, default=600); ap.add_argument('--out'); ap.add_argument('--engine', action='append', default=[])
    args = ap.parse_args()
    engines = dict(e.split('=', 1) for e in args.engine) or {k: os.path.join(args.dir, v) for k, v in DEFAULT.items()}
    res = {}
    for label, exe in engines.items():
        runs = []
        for r in range(args.runs):
            with tempfile.NamedTemporaryFile('r') as tf:
                p = subprocess.run([exe, args.dir, str(args.frames), tf.name], capture_output=True, text=True, cwd=args.dir)
                if p.returncode: runs.append({'error': p.stderr[-300:]}); continue
                ft = [float(x) for x in open(tf.name).read().split()]
            peak = float(re.search(r'peak ([0-9.]+) MB', p.stdout).group(1))
            end = p.stdout.split('|')[-1].strip()
            s = sorted(ft)
            runs.append({'mean': statistics.mean(ft), 'p50': s[len(s) // 2], 'p99': s[int(len(s) * .99)], 'max': max(ft),
                         'over16_first300': sum(1 for x in ft[:300] if x > 16.6), 'over8_first300': sum(1 for x in ft[:300] if x > 8),
                         'first10': statistics.mean(ft[:10]), 'last100': statistics.mean(ft[-100:]), 'peak_mb': peak, 'end': end})
        ok = [r for r in runs if 'error' in r is False or 'mean' in r]
        if not ok: res[label] = {'error': runs}; print(label, runs); continue
        med = {k: statistics.median(r[k] for r in ok) for k in ok[0] if k != 'end'}
        med['end'] = ok[0]['end']; med['all_means'] = [round(r['mean'], 3) for r in ok]
        res[label] = med
        print('%-22s mean %7.3f p50 %7.3f p99 %7.3f max %7.3f first10 %7.3f last100 %7.3f >16.6ms(first300) %d  >8ms %d  peak %5.1f MB  runs %s' % (
            label, med['mean'], med['p50'], med['p99'], med['max'], med['first10'], med['last100'], med['over16_first300'], med['over8_first300'], med['peak_mb'], med['all_means']), flush=True)
    if args.out: json.dump(res, open(args.out, 'w'), indent=1)

main()
