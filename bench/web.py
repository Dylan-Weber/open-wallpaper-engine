#!/usr/bin/env python3
"""Cost of the web wallpapers in the CEF WebViewer (window, compositor, CEF's renderer/GPU/utility processes).

    bench/headless-shell.sh 1920x1080@60 bench/web.py [--viewer PATH] [--only ID...] [--seconds 15] [--size 1920x1080]

Run it inside bench/headless-shell.sh (a headless GNOME Shell with a virtual monitor of a chosen refresh rate) so no window
appears on the real screen. Per web wallpaper, after a warm-up: CPU use of the whole process tree (the cgroup of the systemd
scope the viewer runs in), peak memory of the tree, page frame rate (requestAnimationFrame callbacks per second, read
through the DevTools protocol), the busy share of the Intel render engine (i915 fdinfo of the tree's processes: shows
which GPU CEF's GPU process uses), and the 4070's utilisation and memory (nvidia-smi, system-wide).
"""
import argparse
import json
import os
import subprocess
import sys
import tempfile
import time

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import run  # noqa: E402

RAF = r'''
const port = process.argv[2];
const t = await (await fetch(`http://127.0.0.1:${port}/json`)).json();
const page = t.find(x => x.type === 'page') || t[0];
const ws = new WebSocket(page.webSocketDebuggerUrl);
await new Promise(r => ws.onopen = r);
ws.send(JSON.stringify({ id: 1, method: 'Runtime.evaluate', params: { awaitPromise: true, returnByValue: true, expression:
  `new Promise(r => { let n = 0, t0 = performance.now(); (function f() { n++; const dt = performance.now() - t0;
     if (dt > 3000) r(n * 1000 / dt); else requestAnimationFrame(f); })(); })` } }));
ws.onmessage = e => { const m = JSON.parse(e.data); if (m.id === 1) { console.log(m.result.result.value); process.exit(0); } };
setTimeout(() => { console.log('nan'); process.exit(0); }, 15000);
'''


def cgroup_dir(pid):
    with open('/proc/%d/cgroup' % pid) as f:
        path = f.read().strip().split('::')[-1]
    return '/sys/fs/cgroup' + path


def cpu_usec(cg):
    with open(os.path.join(cg, 'cpu.stat')) as f:
        for line in f:
            if line.startswith('usage_usec'):
                return int(line.split()[1])


def procs(cg):
    try:
        with open(os.path.join(cg, 'cgroup.procs')) as f:
            return [int(x) for x in f.read().split()]
    except OSError:
        return []


def i915_ns(cg):
    seen, total = set(), 0
    for pid in procs(cg):
        fddir = '/proc/%d/fdinfo' % pid
        try:
            for fd in os.listdir(fddir):
                with open(os.path.join(fddir, fd)) as f:
                    text = f.read()
                if 'drm-driver:\ti915' not in text:
                    continue
                client = next((l.split()[1] for l in text.splitlines() if l.startswith('drm-client-id')), None)
                if client in seen:
                    continue
                seen.add(client)
                for l in text.splitlines():
                    if l.startswith('drm-engine-render:'):
                        total += int(l.split()[1])
        except OSError:
            pass
    return total


def peak_mb(cg):
    try:
        with open(os.path.join(cg, 'memory.peak')) as f:
            return int(f.read()) >> 20
    except OSError:
        return None


def measure(viewer, folder, seconds, size, port, envx):
    w, h = size.split('x')
    cmd = ['systemd-run', '--user', '--scope', '-q', '-p', 'MemoryMax=6G', '-p', 'MemorySwapMax=0', viewer, '--width', w,
           '--height', h, '--remote-debugging-port', str(port), folder]
    env = dict(os.environ, **envx)
    proc = subprocess.Popen(cmd, env=env, cwd=os.path.dirname(viewer), stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)  # CEF finds its ICU data and locales next to the binary
    try:
        time.sleep(8)  # load and warm up
        cg = cgroup_dir(proc.pid)
        n_procs = len(procs(cg))
        t0, c0, g0 = time.monotonic(), cpu_usec(cg), i915_ns(cg)
        samples = []
        while time.monotonic() - t0 < seconds:
            s = run.gpu_sample()
            if s:
                samples.append(s)
            time.sleep(0.5)
        t1, c1, g1 = time.monotonic(), cpu_usec(cg), i915_ns(cg)
        with tempfile.NamedTemporaryFile('w', suffix='.mjs', delete=False) as f:
            f.write(RAF)
        raf = subprocess.run(['node', f.name, str(port)], capture_output=True, text=True, timeout=30).stdout.strip()
        os.remove(f.name)
        mem = peak_mb(cg)
        util = sorted(s[1] for s in samples)
        return dict(cpu_pct=round(100 * (c1 - c0) / 1e6 / (t1 - t0), 1), processes=n_procs, peak_mb=mem,
                    raf_fps=round(float(raf), 1) if raf not in ('', 'nan') else None,
                    intel_render_pct=round(100 * (g1 - g0) / 1e9 / (t1 - t0), 1),
                    nvidia_util_median=util[len(util) // 2] if util else None,
                    nvidia_mem_mb=max((s[0] for s in samples), default=None))
    finally:
        proc.terminate()
        try:
            proc.wait(10)
        except subprocess.TimeoutExpired:
            proc.kill()


def main():
    run.hold_locks()
    ap = argparse.ArgumentParser()
    ap.add_argument('--viewer', default=os.path.expanduser('~/code/wallpaper-engine/owe-av/build/release/bin/owe-webviewer/WebViewer'))
    ap.add_argument('--only', nargs='*')
    ap.add_argument('--seconds', type=int, default=15)
    ap.add_argument('--size', default='1920x1080')
    ap.add_argument('--nvidia', action='store_true', help='also pin CEF to the 4070 (PRIME offload variables)')
    ap.add_argument('--out')
    args = ap.parse_args()
    rows = []
    port = 19222
    for id in sorted(os.listdir(run.WORKSHOP)):
        if args.only and id not in args.only:
            continue
        folder = os.path.join(run.WORKSHOP, id)
        try:
            project = json.load(open(os.path.join(folder, 'project.json')))
        except Exception:
            continue
        if project.get('type', '').lower() != 'web':
            continue
        variants = [('default', {})]
        if args.nvidia:
            variants.append(('nvidia', {'__NV_PRIME_RENDER_OFFLOAD': '1', '__GLX_VENDOR_LIBRARY_NAME': 'nvidia',
                                        '__EGL_VENDOR_LIBRARY_FILENAMES': '/usr/share/glvnd/egl_vendor.d/10_nvidia.json',
                                        'VK_DRIVER_FILES': run.ICDS['nvidia']}))
        for name, envx in variants:
            port += 1
            r = dict(id=id, title=project.get('title', '')[:34], variant=name, **measure(args.viewer, folder, args.seconds,
                                                                                    args.size, port, envx))
            rows.append(r)
            print(json.dumps(r), flush=True)
    out = args.out or os.path.join(run.HERE, 'results', 'web-%s.json' % time.strftime('%Y%m%d-%H%M'))
    with open(out, 'w') as f:
        json.dump(rows, f, indent=1)


if __name__ == '__main__':
    main()
