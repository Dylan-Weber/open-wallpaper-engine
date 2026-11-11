#!/usr/bin/env python3
"""Markdown table of an ab.py result: per wallpaper the median ms/frame of each configuration, the change of the last
configuration against the first, CPU ms/frame, RSS, and the verdicts at 60 and 120 fps.

    bench/ab_table.py RESULT.json [--noise 0.3]
"""
import argparse
import json
import statistics


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument('file')
    ap.add_argument('--noise', type=float, default=0.3, help='ms below which a difference is not reported as a percentage')
    args = ap.parse_args()
    d = json.load(open(args.file))
    a, b = d['configs'][0], d['configs'][-1]
    print('| wallpaper | %s ms | %s ms | change | %s CPU ms | %s CPU ms | RSS MB %s -> %s | fps %s |' % (a, b, a, b, a, b, b))
    print('|---|---|---|---|---|---|---|---|')
    rows = [r for r in d['results'] if 'error' not in r[a] and 'error' not in r[b]]
    for r in sorted(rows, key=lambda r: -r[b]['ms_per_frame']):
        x, y = r[a], r[b]
        if abs(x['ms_per_frame']) < args.noise and y['ms_per_frame'] < args.noise:
            change = 'below %.1f ms noise' % args.noise
        else:
            change = '%+.0f %%' % ((y['ms_per_frame'] / x['ms_per_frame'] - 1) * 100)
        fps = 1000 / y['ms_per_frame'] if y['ms_per_frame'] > 0.05 else float('inf')
        print('| %s | %.2f | %.2f | %s | %.2f | %.2f | %d -> %d | %s |' % (
            r['name'], x['ms_per_frame'], y['ms_per_frame'], change, x['cpu_ms_per_frame'], y['cpu_ms_per_frame'],
            x['rss_mb'], y['rss_mb'], '>%d' % 1000 if fps == float('inf') else '%.0f' % fps))
    big = [r for r in rows if r[a]['ms_per_frame'] >= 1.0]
    print('\nmedian change over the %d wallpapers that took >= 1 ms in %s: %+.0f %%; %d of %d under 8.33 ms (120 fps), '
          '%d under 16.67 ms (60 fps).' % (
              len(big), a, statistics.median((r[b]['ms_per_frame'] / r[a]['ms_per_frame'] - 1) * 100 for r in big),
              sum(1 for r in rows if r[b]['ms_per_frame'] < 8.33), len(rows),
              sum(1 for r in rows if r[b]['ms_per_frame'] < 16.67)))


if __name__ == '__main__':
    main()
