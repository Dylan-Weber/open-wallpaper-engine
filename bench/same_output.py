#!/usr/bin/env python3
"""Do two viewer builds draw the same picture? Captures one frame of every wallpaper with each build and compares the
images byte for byte (fixed clock, fixed random seed). A wallpaper that already differs between two runs of the first
build (it reads the wall clock) is reported as nondeterministic, not as a difference.

    bench/same_output.py --a VIEWER --b VIEWER [--frame 120] [--only NAME...]

Exit status 1 when a deterministic wallpaper differs.
"""
import argparse
import hashlib
import json
import os
import subprocess
import sys

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import run  # noqa: E402


def capture(viewer, entry, frame, tag):
    out = '/tmp/owe-same-%d-%s.ppm' % (os.getpid(), tag)
    cache = os.path.expanduser('~/.cache/owe-bench-shaders-same-' + tag)
    os.makedirs(cache, exist_ok=True)
    cmd = ['systemd-run', '--user', '--scope', '-q', '-p', 'MemoryMax=' + run.MEMORY, '-p', 'MemorySwapMax=0',
           viewer, '-C', cache, '--resolution', entry.get('size', '1920x1080'), '--fps', str(entry.get('fps', 60)),
           '--capture', out, '--capture-frame', str(frame), '--random-seed', '1'] + entry.get('args', []) + \
          [run.ASSETS, run.package(entry)]
    env = {k: v for k, v in os.environ.items() if k not in ('WAYLAND_DISPLAY', 'DISPLAY')}
    env['VK_DRIVER_FILES'] = run.ICDS['nvidia']
    try:
        subprocess.run(cmd, env=env, stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL, timeout=600)
        with open(out, 'rb') as f:
            return hashlib.md5(f.read()).hexdigest()
    except Exception:
        return None
    finally:
        if os.path.exists(out):
            os.remove(out)


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument('--a', required=True)
    ap.add_argument('--b', required=True)
    ap.add_argument('--frame', type=int, default=120)
    ap.add_argument('--only', nargs='*')
    args = ap.parse_args()
    with open(os.path.join(run.HERE, 'wallpapers.json')) as f:
        entries = [e for e in json.load(f)['wallpapers'] if not args.only or e['name'] in args.only]
    bad = 0
    for e in entries:
        frame = 12 if e['name'] == 'more-physics' else args.frame
        a1, b1 = capture(args.a, e, frame, 'a'), capture(args.b, e, frame, 'b')
        if a1 is None or b1 is None:
            verdict = 'FAILED to render (a=%s b=%s)' % (a1 is not None, b1 is not None)
            bad += 1
        elif a1 == b1:
            verdict = 'same'
        else:
            a2 = capture(args.a, e, frame, 'a')
            if a1 != a2:
                verdict = 'nondeterministic (differs between two runs of a)'
            else:
                verdict = 'DIFFERENT'
                bad += 1
        print('%-22s %s' % (e['name'], verdict), flush=True)
    sys.exit(1 if bad else 0)


if __name__ == '__main__':
    main()
