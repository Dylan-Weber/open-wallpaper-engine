#!/usr/bin/env python3
"""iGPU profiling: one wallpaper measured on the Intel iGPU and on the 4070, interleaved, plus i915 counters.

    bench/igpu.py NAME [--gpu intel nvidia] [--rounds 1] [--size 5120x1440] [--stages] [--out FILE.jsonl]
                  [--list bench/wallpapers-igpu.json] [--viewer PATH] [--warmup]

Each (round, gpu) runs the wallpaper to a short and a long frame as run.py does (ms_per_frame = the difference). On the
Intel GPU it also samples, while the viewer runs:

  gpu_ms_per_frame  the viewer's own render-engine time (i915 fdinfo `drm-engine-render`, long minus short run, per
                    frame): true GPU work per frame, without the frame-depth-1 timestamps of OWE_GPU_TIMING
  gt_busy_pct       1 - RC6 residency over the steady half of the long run (the whole GT, every client)
  freq_mhz          mean actual GT frequency over the same samples (RP0 is the maximum), and throttle reasons seen

--stages adds one long run with OWE_PERF_LOG and OWE_GPU_TIMING (per-stage CPU times and per-pass GPU times; these
force frames in flight to 1) and writes its JSON next to --out. Run it through ~/.cache/wpe-locks/bench-queue.sh env
BENCH_QUEUED=1, one wallpaper per ticket.
"""
import argparse
import glob
import json
import os
import sys
import threading
import time

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import run  # noqa: E402

GT = '/sys/class/drm/card1/gt/gt0'
for _gt in glob.glob('/sys/class/drm/card*/gt/gt0'):
    if os.path.realpath(os.path.join(_gt, '../../device/driver')).endswith('i915'):
        GT = _gt


def read_int(path):
    try:
        with open(path) as f:
            return int(f.read().split()[0])
    except (OSError, ValueError, IndexError):
        return None


def render_ns(pid):
    """Sum of drm-engine-render over the process's i915 file descriptors (one per DRM client), or None."""
    total, seen = 0, set()
    for f in glob.glob('/proc/%d/fdinfo/*' % pid):
        try:
            with open(f) as fh:
                text = fh.read()
        except OSError:
            continue
        if 'drm-driver:\ti915' not in text:
            continue
        cid = ns = None
        for line in text.splitlines():
            if line.startswith('drm-client-id:'):
                cid = line.split()[1]
            elif line.startswith('drm-engine-render:'):
                ns = int(line.split()[1])
        if cid is not None and cid not in seen and ns is not None:
            seen.add(cid)
            total += ns
    return total if seen else None


class Sampler(run.Sampler):
    """run.Sampler plus i915 samples: (time, rc6 ms, act freq, render ns of the viewer, throttle status)."""

    def __init__(self, pid):
        super().__init__(pid)
        self.intel = []

    def run(self):
        t = threading.Thread(target=self._intel, daemon=True)
        t.start()
        super().run()
        t.join()

    def _intel(self):
        while not self.stop.is_set():
            self.intel.append((time.monotonic(), read_int(GT + '/rc6_residency_ms'), read_int(GT + '/rps_act_freq_mhz'),
                               render_ns(self.pid), read_int(GT + '/throttle_reason_status')))
            self.stop.wait(0.05)


run.Sampler = Sampler
_last = {}
_orig_sampler_init = Sampler.__init__


def _track(self, pid):
    _orig_sampler_init(self, pid)
    _last['sampler'] = self


Sampler.__init__ = _track


def intel_stats(samples):
    """GPU-side numbers of one run from its samples (the steady second half for busy and frequency)."""
    render = [s[3] for s in samples if s[3] is not None]
    out = {'render_ns': max(render) if render else None}
    half = samples[len(samples) // 2:]
    if len(half) >= 2 and half[0][1] is not None and half[-1][1] is not None:
        dt = (half[-1][0] - half[0][0]) * 1000
        out['gt_busy_pct'] = round(100 * (1 - (half[-1][1] - half[0][1]) / dt), 1) if dt > 0 else None
        freqs = [s[2] for s in half if s[2] is not None]
        out['freq_mhz'] = round(sum(freqs) / len(freqs)) if freqs else None
        out['throttled'] = any(s[4] for s in half if s[4])
        r = [s for s in half if s[3] is not None]
        if len(r) >= 2 and r[-1][0] > r[0][0]:
            out['own_busy_pct'] = round(100 * (r[-1][3] - r[0][3]) / ((r[-1][0] - r[0][0]) * 1e9), 1)
    return out


def bench(viewer, entry, gpu, warmup):
    run.GPU_ENV.clear()
    run.GPU_ENV['VK_DRIVER_FILES'] = run.ICDS[gpu]
    run.GPU_ENV['OWE_VK_DEVICE'] = 'integrated' if gpu == 'intel' else 'discrete'
    short, long = entry.get('frames_short', 100), entry.get('frames_long', 1100)
    if warmup:
        run.run_once(viewer, entry, short, [])
    a = run.run_once(viewer, entry, short, [])
    sa = intel_stats(_last['sampler'].intel)
    b = run.run_once(viewer, entry, long, [])
    sb = intel_stats(_last['sampler'].intel)
    r = {'name': entry['name'], 'gpu': gpu, 'size': entry.get('size', '1920x1080')}
    if not (a['ok'] and b['ok']):
        r['error'] = 'viewer failed (short ok=%s, long ok=%s)' % (a['ok'], b['ok'])
        return r
    frames = long - short
    ms = (b['wall'] - a['wall']) * 1000 / frames
    r.update(ms_per_frame=round(ms, 3), fps_max=round(1000 / ms, 1) if ms > 0 else None,
             cpu_ms_per_frame=round((b['cpu'] - a['cpu']) * 1000 / frames, 3), rss_mb=b['rss_mb'],
             load_s=round(a['wall'] - short * ms / 1000, 2))
    if gpu == 'intel':
        if sa.get('render_ns') is not None and sb.get('render_ns') is not None:
            r['gpu_ms_per_frame'] = round((sb['render_ns'] - sa['render_ns']) / 1e6 / frames, 3)
        for k in ('gt_busy_pct', 'own_busy_pct', 'freq_mhz', 'throttled'):
            r[k] = sb.get(k)
    elif b['gpu_util']:
        util = sorted(b['gpu_util'])[len(b['gpu_util']) // 2:]
        r['gpu_util_pct'] = round(sum(util) / len(util))
    return r


def stages(viewer, entry, gpu, path):
    run.GPU_ENV.clear()
    run.GPU_ENV['VK_DRIVER_FILES'] = run.ICDS[gpu]
    log = '/tmp/owe-igpu-stages-%d.json' % os.getpid()
    os.environ['OWE_PERF_LOG'] = log
    os.environ['OWE_GPU_TIMING'] = '1'
    try:
        r = run.run_once(viewer, entry, entry.get('frames_long', 1100), [])
    finally:
        os.environ.pop('OWE_PERF_LOG', None)
        os.environ.pop('OWE_GPU_TIMING', None)
    if not r['ok'] or not os.path.exists(log):
        return None
    with open(log) as f:
        data = json.load(f)
    os.remove(log)
    data.update(name=entry['name'], gpu=gpu, size=entry.get('size', '1920x1080'), wall=r['wall'], cpu=r['cpu'])
    with open(path, 'w') as f:
        json.dump(data, f)
    return data


def main():
    run.hold_locks()
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument('name')
    ap.add_argument('--gpu', nargs='*', default=['intel', 'nvidia'], choices=['intel', 'nvidia'])
    ap.add_argument('--rounds', type=int, default=1)
    ap.add_argument('--size')
    ap.add_argument('--stages', action='store_true')
    ap.add_argument('--warmup', action='store_true')
    ap.add_argument('--no-bench', action='store_true', help='only the --stages runs')
    ap.add_argument('--viewer', default=run.DEFAULT_VIEWER)
    ap.add_argument('--list', default=os.path.join(run.HERE, 'wallpapers-igpu.json'))
    ap.add_argument('--out', default=os.path.join(run.HERE, 'results', 'igpu.jsonl'))
    ap.add_argument('--label', default='')
    args = ap.parse_args()
    with open(args.list) as f:
        entries = {e['name']: e for e in json.load(f)['wallpapers']}
    entry = dict(entries.get(args.name) or {'name': args.name, 'id': args.name})
    if args.size:
        entry['size'] = args.size
    for i in range(0 if args.no_bench else args.rounds):
        for gpu in args.gpu:
            r = bench(args.viewer, entry, gpu, args.warmup and i == 0)
            r.update(round=i, label=args.label, time=time.strftime('%Y-%m-%dT%H:%M:%S'))
            print(json.dumps(r), flush=True)
            with open(args.out, 'a') as f:
                f.write(json.dumps(r) + '\n')
    if args.stages:
        for gpu in args.gpu:
            path = os.path.join(os.path.dirname(args.out), 'stages-%s-%s-%s%s.json' % (
                gpu, args.name, entry.get('size', '1920x1080'), '-' + args.label if args.label else ''))
            d = stages(args.viewer, entry, gpu, path)
            print('stages %s %s: %s' % (gpu, args.name, path if d else 'FAILED'), flush=True)


if __name__ == '__main__':
    main()
