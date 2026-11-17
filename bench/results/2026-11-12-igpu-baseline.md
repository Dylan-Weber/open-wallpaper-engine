# iGPU baseline: where the frame time goes on an Intel UHD 770

Brief: perf-logs/igpu-brief.md (started 2026-11-12; measured 2026-11-17 on a clean iGPU). Build: local lab-all
f4221c66 (#238 included), release profile (QuickJS). Machine: i9-12900K, Intel UHD 770 (ADL-S GT1, 32 EUs, 300-1550 MHz,
shared DDR5), Mesa 26.0.8 (anv), kernel 7.0.0-43; reference RTX 4070 (NVIDIA 595.99.02).

## Headline

- On the iGPU every wallpaper is **GPU-bound** (own GPU time = wall time), except the text scene (CPU ~ GPU) and
  More Physics (QuickJS, 180 ms on both GPUs). The CPU side is not what an iGPU device waits for.
- The heavy effects wallpapers are 13-16x slower than on the 4070: **bleach 62.3 ms, night-city 56.4, reze 46.6** per
  frame at 1080p (16-21 fps). Their time is long stacks of full-layer effect passes run over layer composites at the
  layer's authored size (bleach 5500x4000 = 22 Mpix, reze 3165x4395, night-city 3840x2160) for a 1920x1080 output, and
  most of those passes are masked effects whose masks cover a few percent of the layer.
- 3D scenes (LittleBigPlanet 11.7 ms, Ocarina 12.1 ms GPU) spend ~8 ms in the main lit pass (generic4), ~6 ms of it
  proportional to pixels, and 1.8 ms (LittleBigPlanet) in **~440 per-draw buffer uploads, each recorded with two
  pipeline barriers** that drain the Intel pipeline.
- Trivial scenes cost 0.5-1.2 ms at 1080p, 2-4 ms at 5120x1440; ~0.25 ms (1080p) of that is the copy of the frame
  into the output surface.
- The earlier "15-78 ms on the iGPU" numbers were mostly waiting: GNOME composited the 5120x1440@144 desktop on the
  iGPU (gnome-shell 63-73 % of its render engine). With the 4070 as Mutter's primary GPU (udev rule,
  perf-logs/mutter-primary/) the iGPU is idle and e.g. water-effect-13 went 7.1 -> 1.2 ms, noita 2.1 -> 0.54 ms.

## Method

- `bench/igpu.py` (new): each wallpaper to a short and a long frame offscreen (`--capture`), ms/frame = difference; on
  the iGPU also the viewer's own render-engine time from i915 fdinfo (`drm-engine-render`, long minus short), which
  counts only this process's GPU work. Intel (`VK_DRIVER_FILES` + `OWE_VK_DEVICE=integrated`) and 4070 runs in the
  same bench-queue ticket, 3 rounds per wallpaper spread over time, medians (rounds agree within ~2 %). Round 0 warms
  the shader cache (dropped). Lists: bench/wallpapers-igpu.json. Raw rows: igpu-2026-11-17-lab-f4221c66-*.jsonl.
- Per-pass GPU time: OWE_GPU_TIMING (forces 1 frame in flight; light scenes then leave the GPU idle between frames and
  it clocks down, so their per-pass ms read high; ratios within a scene hold). A profiling build (local vrento patch,
  perf-logs/igpu/vrento-group-timing.patch, not for merge) also times render passes shared by several graph passes
  (the 3D scenes' main pass was untimed before) and prints each pass's render-area size: results/prof/.
- Per draw: Mesa's `INTEL_MEASURE=draw` (perf-logs/igpu/measure.sh) in place of RenderDoc (not packaged here).
- Mask coverage: perf-logs/igpu/texmask.py reads the masks out of scene.pkg.
- Not measured yet: DRAM bandwidth (needs `perf_event_paranoid` <= 0, reset to 4 by a reboot), the Waywallen
  export path on an iGPU-only setup.

## 1920x1080

| wallpaper | size | iGPU ms/frame | iGPU own GPU ms | iGPU CPU ms | 4070 ms/frame | 4070 CPU ms | iGPU/4070 | top passes on iGPU (ms/frame) | bound |
|---|---|---|---|---|---|---|---|---|---|
| noita | 1920x1080 | 0.54 | 0.56 | 0.23 | 0.13 | 0.11 | 4.1x | xray 1.4; (output copy) 1.0 (x2); genericimage4 0.1 | GPU |
| water-effect-13 | 1920x1080 | 1.20 | 1.21 | 0.41 | 0.13 | 0.11 | 9.2x | combine 0.7; (output copy) 0.7 (x2); downsample_quarter_bloom 0.4 | GPU |
| nebula | 1920x1080 | 2.23 | 2.26 | 0.47 | 0.19 | 0.11 | 11.6x | genericimage2 2.5; waterripple 1.0; (output copy) 0.5 (x2) | GPU |
| rain | 1920x1080 | 15.00 | 15.06 | 4.02 | 1.68 | 1.74 | 8.9x | copy 2.4 (x47); waterripple 2.0; blur_precise_gaussian 1.2 (x4) | GPU |
| winter | 1920x1080 | 7.64 | 7.64 | 2.70 | 1.18 | 1.27 | 6.5x | waterripple 3.1; genericimage2 1.5; (output copy) 0.3 (x2) | GPU |
| preset-thunderbolt | 1920x1080 | 1.35 | 1.35 | 0.57 | 0.22 | 0.24 | 6.1x | oweclock 2.6; passthrough 0.6; (output copy) 0.6 (x2) | GPU |
| preset-dripping-water | 1920x1080 | 2.26 | 2.25 | 0.85 | 0.23 | 0.26 | 9.7x | oweclock 1.8; copy 1.5 (x4); passthrough 0.4 | GPU |
| pixels-100-text | 1920x1080 | 3.25 | 2.35 | 3.37 | 2.69 | 2.86 | 1.2x | (output copy) 0.5 (x2); genericimage3 0.2 (x11); tint 0.2 (x8) | CPU |
| littlebigplanet | 1920x1080 | 10.84 | 11.65 | 8.54 | 6.50 | 7.00 | 1.7x | (output copy) 0.3 (x3); combine 0.3; copy 0.2 | GPU |
| ocarina-of-time | 1920x1080 | 11.25 | 12.12 | 9.86 | 7.91 | 8.19 | 1.4x | passthrough 0.6 (x2); blend 0.5 (x63); (output copy) 0.4 (x3) | GPU |
| reze | 1920x1080 | 46.62 | 46.26 | 6.42 | 3.52 | 2.52 | 13.2x | waterwaves 17.1 (x17); shake 6.5 (x3); genericimage4 5.4 (x19) | GPU |
| bleach | 1920x1080 | 62.33 | 62.45 | 4.84 | 4.28 | 1.28 | 14.6x | shake 9.2 (x2); waterflow 9.0 (x2); waterwaves 7.1 (x3) | GPU |
| night-city | 1920x1080 | 56.38 | 56.26 | 4.63 | 3.43 | 1.34 | 16.4x | waterflow 16.3 (x6); pulse 14.0 (x2); genericimage2 8.8 (x10) | GPU |
| more-physics | 1920x1080 | 180.06 | 16.88 | 187.22 | 177.84 | 187.48 | 1.0x | ws/3681571511/fxaa 0.9; ws/3347128360/gradient_gener 0.8 (x3); (output copy) 0.4 (x3) | CPU |

## 5120x1440

| wallpaper | size | iGPU ms/frame | iGPU own GPU ms | iGPU CPU ms | 4070 ms/frame | 4070 CPU ms | iGPU/4070 | top passes on iGPU (ms/frame) | bound |
|---|---|---|---|---|---|---|---|---|---|
| noita | 5120x1440 | 2.08 | 2.07 | 0.37 | 0.09 | 0.05 | 22.9x | xray 2.2; (output copy) 1.9 (x2); genericimage4 0.1 | GPU |
| water-effect-13 | 5120x1440 | 3.91 | 3.91 | 0.58 | 0.31 | 0.13 | 12.5x | combine 1.2; (output copy) 1.2 (x2); downsample_quarter_bloom 0.5 | GPU |
| nebula | 5120x1440 | 3.80 | 3.79 | 0.57 | 0.16 | -0.08 | 23.6x | waterripple 1.4; genericimage2 1.4; (output copy) 1.1 (x2) | GPU |
| rain | 5120x1440 | 38.05 | 38.10 | 4.82 | 2.71 | 1.74 | 14.1x | copy 6.4 (x47); passthrough 4.5 (x4); motionblur_accumulation 2.7 (x2) | GPU |
| winter | 5120x1440 | 9.88 | 9.88 | 2.52 | 1.22 | 1.26 | 8.1x | waterripple 3.2; genericimage2 1.4; (output copy) 1.1 (x2) | GPU |
| preset-thunderbolt | 5120x1440 | 4.89 | 4.89 | 0.79 | 0.25 | 0.23 | 19.4x | oweclock 4.0; (output copy) 1.2 (x2); passthrough 0.9 | GPU |
| preset-dripping-water | 5120x1440 | 7.88 | 7.90 | 1.06 | 0.43 | 0.29 | 18.2x | oweclock 3.1; copy 2.8 (x4); (output copy) 1.1 (x2) | GPU |
| pixels-100-text | 5120x1440 | 3.84 | 3.46 | 3.54 | 2.87 | 2.99 | 1.3x | (output copy) 1.8 (x2); tint 0.2 (x8); genericimage3 0.1 (x11) | CPU |
| littlebigplanet | 5120x1440 | 29.64 | 30.02 | 9.61 | 5.52 | 5.77 | 5.4x | (output copy) 1.5 (x3); combine 1.1; copy 1.1 | GPU |
| ocarina-of-time | 5120x1440 | 44.23 | 44.86 | 11.07 | 7.09 | 7.40 | 6.2x | passthrough 2.3 (x2); (output copy) 1.6 (x3); blend 1.4 (x63) | GPU |
| reze | 5120x1440 | 53.86 | 53.56 | 6.15 | 3.68 | 2.18 | 14.6x | waterwaves 17.2 (x17); shake 6.5 (x3); genericimage4 5.6 (x19) | GPU |
| bleach | 5120x1440 | 75.32 | 75.29 | 4.35 | 4.97 | 0.89 | 15.1x | shake 9.3 (x2); waterflow 9.0 (x2); genericimage2 8.6 (x6) | GPU |
| night-city | 5120x1440 | 74.21 | 74.10 | 4.43 | 3.96 | 0.81 | 18.8x | waterflow 16.6 (x6); pulse 15.2 (x2); genericimage2 9.8 (x10) | GPU |
| more-physics | 5120x1440 | 178.66 | 44.52 | 184.04 | 181.37 | 186.94 | 1.0x | ws/3681571511/fxaa 3.4; ws/3347128360/gradient_gener 2.9 (x3); (output copy) 1.5 (x3) | CPU |

Top passes are grouped by pass name; "(output copy)" is the copy of the finished frame into the output surface.

## Bottleneck classes (verified)

| class | wallpapers | evidence |
|---|---|---|
| Full-layer effect passes at authored layer size, mostly masked | reze, bleach, night-city (and every 4K-authored scene with layer effects) | prof passes: 13-30 passes per frame at 3165x4395 / 5500x4000 / 3840x2160, 1.4-7 ms each; masks cover 0-10 % of the layer for most of them (texmask.py: night-city's waterflow/pulse/shake/waterwaves 0.0-7 %, reze's waterwaves 0.1-10 %, iris 0.3 %, bleach's iris/nitro/waterwaves/pulse 0-3 %; some are large: bleach waterflow 60 %, fire 66 %, one reze shake 60 %) |
| 3D lit main pass, fragment-bound | littlebigplanet, ocarina | main pass 8.0 / 7.9 ms at 1080p, 3.4 / 3.1 ms at 960x540 (~6 ms pixel-proportional, ~1.5-2 ms fixed); shadow quality low/high moves 0.7 ms; INTEL_MEASURE: one 6-index quad 1.86 ms, a few 2-3k-index meshes 0.4-0.9 ms each |
| Per-upload barriers | every scene with many draws (LBP 439 uploads, 1.84 ms/frame) | INTEL_MEASURE: 439 `copy` events/frame; vrento BufferManager::TryRecordUploads records barrier + vkCmdCopyBuffer + barrier per upload |
| Snapshot copies of the frame | rain (47 copies, 2.4 ms), bleach (0.8 ms), night-city (0.3 ms) | `copy [_rt_default, _rt_default_N_0_copy]` passes; winter's 46 are gated to footprints (0.006 ms each), rain's are not |
| Output copy | all | 0.24-0.5 ms per frame at 1080p (graph `declare_surface_output`) |
| CPU | pixels-100-text (3.4 ms CPU vs 2.4 GPU), more-physics (QuickJS) | igpu.py cpu_ms_per_frame; frame-graph and script work, owned by other threads |

Checked and not a bottleneck: render-target formats (RGBA8 by default, no RGBA16F targets seen), MSAA (off), texture
tiling (optimal), shadow quality (0.7 ms between low and high on LBP), frames in flight (GPU-bound: depth does not
matter), CPU-GPU contention (CPU well under GPU for every GPU-bound scene).

## Ranked improvements

| # | change | wallpapers | evidence / root cause | estimated gain (iGPU, 1080p) | confidence | effort | status |
|---|---|---|---|---|---|---|---|
| 1 | Masked effect passes draw only their mask's region (copy the composite once to a scratch, draw each masked pass in place with a scissor, copy the region back) | reze, night-city, bleach; any wallpaper with painted-mask effects (very common) | verified: costs above; outside its mask each allowlisted stock effect writes its input (shader-by-shader check, perf-logs/igpu/masked-region-design.md) | night-city ~56 -> ~24 ms, reze ~47 -> ~30, bleach ~62 -> ~45 (masked pass times x (1 - box area), plus ~1.5 ms per full scratch copy) | high (exact output by construction) | large | implementing (owe-masked) |
| 2 | Upload batching: one barrier before and one after a batch of buffer uploads, copies between the same buffers in one vkCmdCopyBuffer | all scenes with many draws; LBP, Ocarina, text, particles | verified: 439 copies + 878 barriers per LBP frame = 1.84 ms | ~1.5 ms on LBP, smaller elsewhere; also less CPU recording | high | small | done in vrento (perf-upload-barriers, tests pass), measuring |
| 3 | Layer composites and effect targets at the size they are shown (capped at the authored size) instead of always the authored size | every 4K-authored scene shown below 4K: reze, bleach, night-city, nebula, winter (and 5500x4000 bleach even at 4K) | verified cost: pass time scales with pixels (3D test above; effect passes ~0.45 ns/pixel); layer sizes 2-10x the output's pixels | 2-4x on the effects scenes at 1080p, on top of #1 | hypothesis for parity: effects that work in texel units (blurs, edge detect, pixelate) change look at a lower resolution; needs Wallpaper Engine's own rule first (Ghidra: how WE sizes a layer FBO; or a VM probe of a texel-unit blur at two output sizes) | large | to investigate |
| 4 | Snapshot copies limited to the region read (as winter's already are) | rain (2.4 ms), bleach (0.8), night-city (0.3) | verified cost; root cause hypothesis: rain's readers (refraction/opacity layers) have no footprint gate | ~2 ms on rain | medium | medium | to investigate |
| 5 | Draw the last pass straight into the output surface (no final copy) | all | verified cost 0.25-0.5 ms at 1080p, ~1 ms at 5120x1440 | 0.25-1 ms everywhere; 20-40 % of trivial scenes | medium (surface usage/tiling, mip history, MSAA) | medium (vrento) | to investigate |
| 6 | 3D main pass: opaque draws front to back / depth prepass to cut overdraw in generic4 | LBP, Ocarina | hypothesis: ~6 ms pixel-proportional; overdraw factor unknown (needs fragment invocation counts) | up to a few ms if overdraw is high | low until measured | medium | to measure (pipeline statistics query) |
| 7 | The 1.86 ms single quad in LBP (fs 0xc65d7447): find the object (OWE_DEBUG_SKIP_OBJECTS) and why its shader is so heavy | LBP | verified cost | up to ~1.8 ms | low | small to find | to investigate |

Not pursued: RGBA16F->RGBA8 (none found), mip/anisotropy fixes (no evidence of minification cost yet; nebula's 4K
image is drawn 1:1 into a 4K target, which #3 addresses), frames-in-flight changes (GPU-bound).

## Files

- bench/igpu.py, bench/wallpapers-igpu.json; results/igpu-2026-11-17-*.jsonl, results/stages-*-lab*.json,
  results/prof/; contended (pre-udev) data in results/contended-2026-11-12/ (wall times invalid).
- perf-logs/igpu/: build.sh, sweep.sh, prof-stages.sh, exp3d.sh, measure.sh (INTEL_MEASURE), texmask.py, table.py,
  masked-region-design.md, vrento-group-timing.patch.
