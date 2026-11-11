# bench: performance benchmarks for open-wallpaper-engine

Goal: every wallpaper at 60 fps on the 4070 (1080p and the 5120x1440 desktop) with minimal CPU, GPU and memory use;
then up to 120 fps. These tools find where the time goes and catch regressions. Profile first, change second, then
profile again.

    run.py        the benchmark: steady-state ms/frame, CPU ms/frame, RSS, VRAM, GPU use, per wallpaper; --baseline
                  FILE fails on a regression
    stages.py     one wallpaper's per-stage CPU breakdown (and per-pass GPU breakdown) from the viewer's perf log
    wallpapers.json   the wallpapers measured, by category (simple, particles, puppet, 3d-shadow, effects, text, scripts,
                  audio, physics)
    ab.py         A/B: several builds measured in interleaved rounds, medians (per-wallpaper bench locks); ab_table.py makes the
                  markdown table of its result
    same_output.py  do two builds draw byte-identical pictures (frame N, fixed seed)? identical.py: the same across
                  OWE_FRAMES_IN_FLIGHT depths
    windowed.py + headless-shell.sh   the presented path (swapchain, FIFO, compositor) in a headless GNOME Shell with a
                  virtual monitor of a chosen refresh rate (60 or 120 Hz)
    video.py      decode cost of the video wallpapers per video second: software vs NVDEC vs Vulkan video (ffmpeg)
    web.py        CEF WebViewer process tree (cgroup CPU/memory, rAF rate, which GPU); needs a WebViewer that starts
    results/      JSON of each run; 2026-11-11-baseline.md (round 1) and 2026-11-11-round2.md (round 2) are the analyses

## Rules for numbers

- One viewer at a time, nothing else heavy running (a build, the Windows VM, a browser with video) and the machine out of
  swap: `free -g`, `cat /proc/loadavg`.
- The viewer takes the first Vulkan device the loader lists, which on this machine is the Intel iGPU. `run.py` pins
  the 4070 through `VK_DRIVER_FILES` (`--gpu nvidia`, the default); a number taken on the iGPU is 10-30x slower.
- Offscreen capture (`--capture`, no window, no frame pacing) draws as fast as it can: `fps max` is the capacity
  of the render loop, not what a desktop shows. `--paced N` adds N seconds at the real frame rate with realtime
  pacing, giving the CPU and GPU use of a running wallpaper (without a window or present, so it omits the compositor
  and presentation cost). `CaptureSurface::read` (a `vkQueueWaitIdle` and readback) runs once, at the captured frame:
  it shows up in a profile that ends with the run, not in steady state.
- Timing is the difference of a short and a long run, so loading, shader compilation and the final readback cancel.
  A run is noisy at the 5 % level; repeat before believing a smaller change.
- Builds: `PATH=/usr/lib/llvm-22/bin:$PATH lito build -p owe-sceneviewer --profile release -j 4` under
  `systemd-run --user --scope -p MemoryMax=10G -p MemorySwapMax=0` and a `heavy-N` lock in `~/.cache/wpe-locks`.

## Commands

    bench/run.py --label baseline                      # all of wallpapers.json at 1920x1080
    bench/run.py --size 5120x1440 --label desktop      # the desktop resolution
    bench/run.py --paced 5 --only rain winter          # CPU and GPU use at the frame rate
    bench/run.py --baseline bench/results/baseline-1080p.json   # exit 1 if a wallpaper got slower or bigger

    # the stage timers (OWE_PERF_LOG) and the per-pass GPU timestamps (OWE_GPU_TIMING=1):
    bench/stages.py ocarina-of-time --frames 300
    OWE_GPU_TIMING=1 bench/stages.py night-city --size 5120x1440

## Profiling recipes

    # CPU, steady state only (skip loading with -D, ms), flat:
    perf record -e cpu-clock -F 999 -D 6500 -o x.data VIEWER ... --capture-frame 230 ...
    perf report -i x.data --stdio --no-children --sort sym -g none | head -40
    # CPU call stacks: a build with frame pointers (the dwarf unwinder fails through the modules):
    CXXFLAGS=-fno-omit-frame-pointer CFLAGS=-fno-omit-frame-pointer lito build -p owe-sceneviewer --profile release \
        --use-env-flags --build-dir build/prof
    perf record -e cpu-clock -F 999 -D 6500 -g ...; perf report --children --sort sym -g none --percent-limit 3
    # JavaScript: results/ has the cannon-es node vs QuickJS comparison method (baseline-*.md).

`perf` needs `kernel.perf_event_paranoid=1` (`sudo sysctl kernel.perf_event_paranoid=1`, until reboot).

## GPU timestamps need a vrento patch

`OWE_GPU_TIMING` uses `bench/vrento-pass-timing.patch` (timestamps around each recorded pass in `graph.cppm`, read back
by `pass_timing_take`). `lito.toml` here points at a local checkout, `vrento = { path = "../vrento-perf" }`: make it with
`git worktree add --detach ../vrento-perf 01ab903 && git -C ../vrento-perf apply ../owe-perf/bench/vrento-pass-timing.patch`
(rev 01ab903 is vrento's pinned revision). To upstream it, the patch goes to vrento and `lito.toml` back to a git rev.

## Sharing the machine

Several sessions measure on the same GPU. Long jobs take the three locks in `~/.cache/wpe-locks` (`bench.lock`,
`bench-gpu.lock`, `perf-bench.lock`) always in that order; `ab.py` takes them per wallpaper (blocking, canonical order, a
3 s gap after each) so jobs interleave instead of one starving behind another's whole sweep. Compare builds only inside one
interleaved table: the same build's numbers move by 20-30 % between sessions on a shared GPU.
