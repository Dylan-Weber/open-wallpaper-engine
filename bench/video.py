#!/usr/bin/env python3
"""Cost of decoding the video wallpapers, per second of video: ffmpeg's decoder on the CPU and, for comparison, on the
GPU (NVDEC through CUDA, Vulkan video).

    bench/video.py [--only ID...] [--seconds 20] [--hwaccels none cuda vulkan] [--out FILE]

Waywallen's video renderer decodes with libavcodec like this (it tries Vulkan video, then VAAPI, then software: see
`waywallen-video-renderer --selftest FILE`, which prints which it got). This measures the first --seconds of each video
decoded as fast as possible to a null sink and reports CPU seconds spent per second of video (user + system, all threads)
and the decode speed relative to real time. CPU seconds per video second x 100 is the CPU share of one core needed to play
the video at its frame rate, before upload, scaling and presentation.
"""
import argparse
import json
import os
import re
import subprocess
import sys
import time

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import run  # noqa: E402


def probe(path):
    out = subprocess.run(['ffprobe', '-v', 'error', '-select_streams', 'v:0', '-show_entries',
                          'stream=codec_name,width,height,avg_frame_rate,pix_fmt,bit_rate:format=duration,size',
                          '-of', 'json', path], capture_output=True, text=True).stdout
    d = json.loads(out)
    s = d['streams'][0]
    num, den = (s['avg_frame_rate'].split('/') + ['1'])[:2]
    return dict(codec=s['codec_name'], size='%sx%s' % (s['width'], s['height']), fps=round(float(num) / float(den), 2),
                pix_fmt=s['pix_fmt'], duration=float(d['format']['duration']), mb=int(d['format']['size']) >> 20)


def decode(path, seconds, hw):
    cmd = ['systemd-run', '--user', '--scope', '-q', '-p', 'MemoryMax=4G', '-p', 'MemorySwapMax=0', 'ffmpeg', '-hide_banner',
           '-nostdin', '-benchmark', '-t', str(seconds)]
    if hw != 'none':
        cmd += ['-hwaccel', hw] + (['-hwaccel_output_format', 'cuda'] if hw == 'cuda' else [])
    cmd += ['-i', path, '-an', '-f', 'null', '-']
    env = dict(os.environ, VK_DRIVER_FILES=run.ICDS['nvidia'])
    r = subprocess.run(cmd, capture_output=True, text=True, env=env)
    text = r.stderr
    m = re.search(r'bench: utime=([\d.]+)s stime=([\d.]+)s rtime=([\d.]+)s', text)
    frames = re.findall(r'frame=\s*(\d+)', text)
    if r.returncode != 0 or not m:
        return dict(error=(text.strip().splitlines() or ['failed'])[-1][:120])
    cpu = float(m.group(1)) + float(m.group(2))
    return dict(cpu_s=round(cpu, 2), wall_s=float(m.group(3)), frames=int(frames[-1]) if frames else None)


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument('--only', nargs='*')
    ap.add_argument('--seconds', type=int, default=20)
    ap.add_argument('--hwaccels', nargs='*', default=['none', 'cuda'])
    ap.add_argument('--out')
    args = ap.parse_args()
    run.hold_locks()
    rows = []
    for id in sorted(os.listdir(run.WORKSHOP)):
        if args.only and id not in args.only:
            continue
        try:
            project = json.load(open(os.path.join(run.WORKSHOP, id, 'project.json')))
        except Exception:
            continue
        if project.get('type', '').lower() != 'video':
            continue
        path = os.path.join(run.WORKSHOP, id, project['file'])
        row = dict(id=id, title=project.get('title', '')[:34], **probe(path))
        seconds = min(args.seconds, row['duration'])
        for hw in args.hwaccels:
            r = decode(path, seconds, hw)
            row[hw] = r
            if 'cpu_s' in r:
                r['cpu_per_video_s'] = round(r['cpu_s'] / seconds, 3)
                r['x_realtime'] = round(seconds / r['wall_s'], 1)
        rows.append(row)
        print(json.dumps(row), flush=True)
    out = args.out or os.path.join(run.HERE, 'results', 'video-%s.json' % time.strftime('%Y%m%d-%H%M'))
    with open(out, 'w') as f:
        json.dump(rows, f, indent=1)


if __name__ == '__main__':
    main()
