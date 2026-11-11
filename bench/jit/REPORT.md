# JIT JavaScript runtime: engine selection report

2026-11-11. Branch `perf-jit-select` (local, no PR), based on the `bench` commit of `perf-bench` (`ba6799c4`; it holds `cannon-bench.py`). Scripts: `bench/jit/cannon-bench.py`, `bench/jit/harness/`. Raw data: `bench/results/jit-engines-raw.json`. Nothing in `src/` was touched; `Script.cpp` was not ported.

**Measured** means I ran it on this machine. **Assumed** means it comes from reading headers, source or docs.

## Summary

- Every JIT is 10-22x faster than QuickJS-ng on the cannon-es tower. SpiderMonkey is 17x, V8 22x, JavaScriptCore 11x (all measured). Interpreter tuning gives 1.1x at best (PGO+LTO, measured).
- **Recommendation: SpiderMonkey, with V8 as the fallback. Confidence: medium.** Reasons are in the comparison section. Short version: V8 is 1.3x faster on the physics tower, but SpiderMonkey is 2.8x faster on the many-small-update scene shape, 3x faster per host call, uses half the memory, is half the library size and has no ICU dependency. Both are full modern engines with modules, promises and top-level await.
- The port is the real cost whichever engine is chosen: about 460 `JSValue` sites and 153 native callbacks in `Script.cpp` move from QuickJS's refcounting to a GC-rooting (SpiderMonkey) or handle-scope (V8) model.
- Not done: quickjs-jit was not built or run (the build was declined in this session, see below), and the SpiderMonkey/V8 numbers use the distro's engines (SpiderMonkey 140, V8 12.4 from node 22), not a build we control.

## Step A: shell benchmark (measured)

Workload: More Physics' inlined cannon-es, 449 bodies (14 x 32 box tower + floor), the wallpaper's world settings, 300 steps of `world.step(1/60)`. Median of 3 runs per engine, run under the `perf-bench` lock. The machine was not fully idle (load average 4-6 from other work), so absolute numbers are noisy; QuickJS measured 61 ms/step here against 51.7 in the baseline. Ratios were stable between runs (QuickJS -O3 61.65 and 61.31 on two runs). Engines were driven by `cannon-bench.py`; JSC and SpiderMonkey run through minimal embedder shells (`harness/jsc-run.c`, `harness/sm-run.cpp`) because no `jsc` or `js` shell binary is installed and I did not run downloaded shells.

| Engine | Tower ms/step | first 30 | last 30 | vs QuickJS -O3 | Micro ms/frame | vs QuickJS | Peak RSS MB | Startup ms | Tower end state (mean y / max y / contacts) |
|---|---|---|---|---|---|---|---|---|---|
| node (V8 JIT) | 2.7 | 15 | 1 | 22.4x | 0.150 | 2.0x | 124 | 52 | 6.581 / 20.42 / 68 |
| node --jitless | 34.1 | 184 | 13 | 1.8x | 0.275 | 1.1x | 133 | 52 | 6.581 / 20.42 / 68 |
| quickjs-ng -O3 | 61.3 | 341 | 24 | 1.0x | 0.293 | 1.0x | 41 | 2 | 6.744 / 21.846 / 46 |
| quickjs-ng PGO+LTO | 53.7 | 287 | 22 | 1.1x | 0.260 | 1.1x | 41 | 2 | 6.744 / 21.846 / 46 |
| jsc (JIT) | 5.7 | 17 | 4 | 10.7x | 0.022 | 13.3x | 120 | 7 | 6.744 / 21.846 / 46 |
| jsc (JSC_useJIT=0) | 33.9 | 177 | 15 | 1.8x | 0.355 | 0.8x | 52 | 7 | 6.744 / 21.846 / 46 |
| spidermonkey (default) | 3.6 | 20 | 1 | 17.1x | 0.105 | 2.8x | 56 | 11 | 6.581 / 20.42 / 68 |
| spidermonkey (no ion/baseline) | 120.0 | 640 | 47 | 0.5x | 0.635 | 0.5x | 44 | 9 | 6.581 / 20.42 / 68 || quickjs-jit | not run | | | | | | | | |

Notes:
- "first 30" is the first 30 steps, "last 30" the last 30. The first steps are heavier because the tower collapses, so they mix warm-up with real work: they are not a pure tier-up measure. Tier-up is covered in Step B.
- Micro workload: 448 layers, each `update()` does accessor get/set through getters/setters that call built-in natives, 600 frames. Its timer is `Date.now()` (1 ms resolution), so use the means, not the per-30 columns. It measures JS-side call and accessor overhead; true host-callback cost is in Step B.
- Startup is wall time of an empty script including process spawn (node 52 ms is mostly node's own bootstrap). RSS is the cannon run's peak.
- PGO+LTO (gcc, trained on the cannon and micro scripts) gives 12-13% over -O3 (53.7 vs 61.3). A first attempt showed no gain because the profile was not picked up (object paths differed); the numbers above are from the corrected build. That is the ceiling for "no new engine".
- Interpreter-only modes are slower than QuickJS (V8 `--jitless` 1.8x faster, JSC without JIT 1.8x faster, SpiderMonkey with Baseline and Ion off 0.5x), so the JIT tiers, not engine design, carry the speedup.

### Parity (macroscopic, as agreed: exact float equality is not required)

The engines split into two groups: V8 and SpiderMonkey agree with each other exactly, and QuickJS and JavaScriptCore agree with each other exactly (consistent with different `Math.sin/cos` implementations in setup). Between the groups:

| | step 30 (mean y / max y / contacts) | step 100 | step 300 |
|---|---|---|---|
| V8, SpiderMonkey | 35.557 / 69.410 / 295 | 30.655 / 67.746 / 20 | 6.581 / 20.42 / 68 |
| QuickJS, JSC | 35.619 / 69.450 / 291 | 31.064 / 68.458 / 14 | 6.744 / 21.846 / 46 |

The tower collapses the same way: mean height differs by 0.2% at step 30, 1.3% at step 100 and 2.5% at step 300, bodies asleep are identical (1), and horizontal spread matches to 0.3%. Contact counts at the end (46 vs 68) differ because the pile is chaotic; this is expected float noise and not a behavioural difference. Not yet checked (needs the integrated engine): script test suites and side-by-side comparer runs.

## Step B: embedding spike (measured on system libraries)

Harnesses (`harness/spike-v8.cc`, `spike-sm.cpp`, `spike-qjs.c`, one shared `spike.mjs`): one runtime/context, an ES module with top-level await, a native class with getter/setter and an opaque pointer, 10k host calls per frame (5000 get+set), a promise/job pump, uncaught-exception report, recursion tests, 20 extra contexts. 300 frames paced at 60 fps (the first 5 s), then 600 unpaced.

| | QuickJS-ng (ref) | SpiderMonkey 140 | V8 12.4 | JavaScriptCore 2.52 |
|---|---|---|---|---|
| ms per 10k host calls, steady | 0.284 (28 ns/call) | 0.031 (3.1 ns) | 0.085 (8.5 ns) | not spiked |
| first 10 frames / max frame in first 5 s | 0.33 / 0.48 ms | 0.06 / 0.20 ms | 0.16 / 0.47 ms | |
| frames over 4 ms in first 5 s | 0 | 0 | 0 | |
| module with TLA + promise pump | works | works (pending until pump) | works (already resolved before pump) | **no public module API** |
| uncaught exception report | message + stack | file:line:col + message | message + line + stack | |
| deep recursion (10k / 100k frames) | RangeError with a 7 MB stack setting | fine with 8 MB quota | RangeError at ~10k by default; fine with `--stack-size=7000` | |
| runaway recursion | RangeError | **InternalError** "too much recursion" | RangeError | |
| memory per extra context | 0.05 MB | 0.40 MB (per global) | 0.15 MB | |
| process RSS at init / peak | 3.5 / 11.6 MB | 17.9 / 35.7 MB | 36.9 / 49.8 MB | |
| library size (shared) | 1.5 MB static | 35 MB | 67 MB + ICU (libicudata etc.) | 31 MB (+ GLib/GObject) |
| harness build | seconds | seconds | seconds | seconds |

Findings from the spike:
- **No frame hitch from tier-up** in the first 5 s for any engine on this load. The load is light (one tiny function), so a real scene's tier-up cost is only indirectly covered by the tower's first-30 numbers, which are fine for all JITs. A real-scene check is still needed.
- **Stack depth**: `Script.cpp` sets `JS_SetMaxStackSize(rt, 0)` (unlimited). With a real unlimited stack, runaway recursion killed the process (out of memory) when I tried it, so today a recursing script is fatal. V8 and SpiderMonkey have bounded stacks by default, but the limits differ (V8's default allows ~5-10k frames, so deep recursive scripts need `--stack-size` and a big enough thread stack).
- **Error type on runaway recursion differs on SpiderMonkey** (`InternalError`, not `RangeError`). A script that catches `RangeError` would behave differently there.
- **JavaScriptCore**: the distro ships only the GLib API (`jsc/*.h`). It has no ES module evaluation (the only mention of "module" is a syntax-check mode), so module loading would need private C++ APIs (`JSC::loadAndEvaluateModule` is exported but unheaded and unstable), or turning all script modules into classic scripts. Its C API (`JSEvaluateScript`) is also script-only. That keeps it out of the spike despite the best micro number.
- V8's headers and `libv8.so` came from the distro (libnode-dev); V8 is not a supported embedding configuration there. The rusty_v8 prebuilts are built against Chromium's libc++ and need clang (not installed), so they do not link into a libstdc++ build as-is. A V8 built from source (gn, 30+ min) was not tried (assumed to be the only supported route).

## Comparison

| | QuickJS-ng | SpiderMonkey | V8 | JavaScriptCore | quickjs-jit |
|---|---|---|---|---|---|
| Speed on tower (measured) | 1x | 17x | 22x | 11x | not run |
| Scene-shaped micro (measured) | 1x | 2.8x | 2.0x | 13x | not run |
| Licence | MIT | MPL-2.0 (file-level) | BSD-3 | LGPL-2 / BSD | MIT (assumed from repo) |
| Size | 1.5 MB | 35 MB | 67 MB + ICU | 31 MB | Rust JIT, 55k lines on top of QuickJS-ng (assumed) |
| Modules / promises / TLA | yes | yes | yes | not in public API | yes (QuickJS underneath) |
| API style | refcounted C | C++, GC rooting (`JS::Rooted`) | C++, `Handle`/`Isolate` scopes | C (`JSValueRef`), thin | QuickJS C API underneath, JIT attached from Rust (`Jit::attach`) |
| Maintenance (assumed) | small project | Mozilla; API changes each ESR (Debian ships 128 and 140) | Google; frequent API breaks, no stable embedding release | WebKit; GLib API stable, rest private | one repo, "experimental", ABI tied to QuickJS internals |
| Build in lito (assumed) | already | system/pkg-config lib, or build from source (heavy) | same; prebuilts need clang/libc++ | pkg-config, needs GLib | needs a Rust toolchain step; not usable from plain CMake |

### quickjs-jit (not run)

Reading the source (`longbridge/rquickjs`, `jit/`): the JIT is a Rust crate (Cranelift, ~55k lines, `Jit::attach(&runtime, JitConfig)`) layered on a patched QuickJS-ng (~20 patches under `sys/patches`), not a C tree. There is no C entry point, so it could only be used from C++ through a Rust static library plus a shim, and `Script.cpp` would have to keep the patched QuickJS headers in sync. The platform check covers Linux, macOS and Windows on x86_64 and aarch64, wider than the brief's "x86_64 Linux only". I tried to build a small Rust runner for it (`cargo build` of the external crates, with their build scripts) and the sandbox declined that command; I did not retry. If you want the number, run the build yourself or allow it; the runner would be about 25 lines (`Jit::attach` + `eval` + `console.log`). Until then this row is unmeasured, and the repo's own notes (assumed, from your brief) say collections and JSON are slower than stock QuickJS.

## Porting effort (counted from `Script*.cpp`)

| Category | Count |
|---|---|
| Files / lines | `Script.cpp` 5053, `ScriptConversion.cpp` 396, `ScriptPrograms.cpp` 90 |
| `JSValue` / `JSValueConst` mentions | 458 / 362 |
| `JS_FreeValue` + `JS_DupValue` + `JS_FreeCString` | 261 |
| Native callbacks (`JSValue f(JSContext*, JSValueConst ...)`) | 153 |
| `JS_CFUNC_DEF` / `JS_CGETSET_DEF` table entries | 123 |
| Classes (`JS_NewClass`) with opaque data | 8 (about 43 class/opaque calls) |
| `JS_GetContextOpaque` | 77 |
| `JS_GetPropertyStr` / `JS_DefinePropertyValueStr` / `JS_SetPropertyStr` | 74 / 48 / 16 |
| Module / eval / job pump (`JS_Eval*`, `JS_ExecutePendingJob`, module loader) | 9, concentrated at `Script.cpp` 3979-4807 |
| Exceptions (`JS_Throw*`, `JS_GetException`, `JS_IsException`) | 54 |

Runtime and context are created in one place (`Script.cpp:3979`), classes in eight (`3023`-`3848`), so the module/runtime layer is small. The bulk is the 153 callbacks and 123 table entries. Estimates (assumed, not measured): about 1-2 weeks for a port behind a thin wrapper layer (value/rooting helpers, property-table macro, class registration) and several more for test-suite and comparer fixes. SpiderMonkey's rooting rules need care for `JSValue` temporaries; V8's handle scopes are simpler but class setup (FunctionTemplate) is more verbose. QuickJS's current manual freeing is the largest source of risk to carry over.

## Recommendation

1. **SpiderMonkey** as the primary candidate. It wins the scene-shaped workloads (micro 2.8x, host calls 3 ns), is competitive on cannon (17x vs V8's 22x), uses about half V8's memory and library size, has no ICU dependency, and has the full module/promise API. Risks: MPL-2.0 (acceptable for dynamic linking, needs a licence check for static), API churn per ESR, `InternalError` instead of `RangeError` on runaway recursion, and the system library version at the user's machine.
2. **V8** as the fallback if SpiderMonkey's embedding proves painful or its numbers on real scenes disappoint: fastest on the tower, best-known engine, but 67 MB + ICU, no supported embedding on distros, and a clang/libc++ constraint for prebuilt static libs.
3. **JavaScriptCore** is only viable if script modules can be turned into classic scripts; its micro number (13x) is the best, but the missing public module API is a blocker today.
4. **quickjs-jit** stays unmeasured and is the cheapest to integrate in theory, but it is Rust-only, experimental and tied to QuickJS internals.

Confidence: medium. The speedups are measured and large; the choice between SpiderMonkey and V8 rests on a tiny micro workload and shell numbers, not real scenes.

## Before committing to a port (suggested next step)

- Run the real More Physics scene and one or two script-heavy scenes on a throwaway SpiderMonkey and V8 embed, with the engine's own per-frame timers (`OWE_PERF_LOG`).
- Allow the quickjs-jit build, or run it yourself, to fill the missing row.
- Decide how the engine is shipped (distro lib vs bundled build); that decides the licence and size trade-offs.
- Check that a JIT works under the sandboxes the project runs in (executable memory); not checked here.


---

# Addendum: real-scene validation (More Physics), 2026-11-11

Question: does the JIT gain measured on the synthetic cannon-es tower hold on the real wallpapers, and does it justify the port? Nothing in `src/` was changed; the engines run a throwaway host shim, not `Script.cpp`.

## Profile first: which scenes spend time in scripts (measured, from `stages-5120x1440/*.json`)

| wallpaper | scripts stage, ms per frame | frame p50 ms |
|---|---|---|
| **more-physics** | **175.5** | 230.8 |
| ocarina-of-time | 0.53 | 41.3 |
| littlebigplanet | 0.27 | 13.6 |
| reze | 0.25 | 7.4 |
| lonely-cat | 0.24 | 3.5 |
| arknights | 0.20 | 5.6 |
| pixels-100-text | 0.15 | 4.0 |
| the other 33 | under 0.11 | |

Only More Physics spends meaningful time in scripts. The next scene is 330 times smaller; even a 20x faster engine saves at most 0.5 ms a frame there (Ocarina: 41 ms), which is below measurement noise (5-15%). So there is no second "script-heavy scene" in the suite to validate on: More Physics is the only one, and the others cannot benefit measurably.

## Method

`bench/jit/scene-shim/`: `gen.py` extracts the wallpaper's three real scripts from `scene.pkg` (the tower generator on `STACKED_BOXES_TEST`, the 456 KB cannon-es physics script, and the `C_INPUT` cursor script), the scene's `scriptproperties` overrides (split solver, debug stats, cursor drag, vehicle settings), and the 54 scene objects. Each host (`shim-qjs.c`, `shim-sm.cpp`, `shim-v8.cc`) runs the engine's own `bootstrap.js`, then `shim.js`, then the three scripts as ES modules, then `init()` once and `update()` for 600 frames at `engine.frametime = 1/60`. The host model follows `Script.cpp`: layers are native objects with `origin`/`angles`/`scale` accessors that build a `Vec3` through the JS constructor (a host-to-JS call on every read), `name`/`getChildren`/`getParent`, `thisScene.enumerateLayers/getLayer/createLayer/destroyLayer`, `engine.frametime/runtime` native getters, and `createLayer` backed by a native layer pool (503 layers by the end, 705 physics bodies). Not modelled: the other small property scripts (sun angle, audio-driven origins), mesh upload cost (`applyData` is a counter), rendering.

Fidelity check (measured): the QuickJS host takes 179 ms per frame over 600 frames against 175.5-177 ms for the real engine's scripts stage. The first synthetic attempt (physics script only, no tower generator) gave 72 ms; the tower script that creates 448 layers is what the real scene needs. 3 runs per engine, median, `perf-bench` lock held, 600 frames (10 s of simulation).

## Results (measured; update() ms per frame, 600 frames, median of 3 runs)

| engine | mean | vs QuickJS -O3 | p50 | p99 | max | last 100 frames | frames > 16.6 ms in first 300 | frames > 8 ms in first 300 | peak RSS MB |
|---|---|---|---|---|---|---|---|---|---|
| quickjs-ng -O3 | 179.3 | 1.0x | 199.1 | 244.6 | 265.7 | 111.1 | 300 | 300 | 31 |
| quickjs-ng PGO+LTO | 154.7 | 1.2x | 169.2 | 208.9 | 221.5 | 96.5 | 300 | 300 | 31 |
| spidermonkey 140 | 11.1 | 16.1x | 12.1 | 15.8 | 29.2 | 6.5 | 3 | 300 | 109 |
| v8 12.4 | 7.4 | 24.1x | 7.5 | 23.3 | 59.9 | 4.4 | 7 | 276 | 128 |

All four engines end in the same macroscopic state (705 bodies, mean height 1.704, max height 20.0, 5 asleep, 715 contacts at 120 frames). The QuickJS numbers include the whole scene's settling: the first 100 frames cost more than the last 100 (bodies fall asleep), and the engine baseline averages frames 100-1100.

PGO+LTO on the real scene is 1.16x (154.7 vs 179.3 ms), matching the 1.1x seen on the synthetic tower.

### Tier-up hitching and memory (measured)

- **SpiderMonkey**: frame 0 takes 27 ms and frame 1 17 ms; after that one frame (index 241) at 17.8 ms. Steady about 14 ms for frames 60-300, 8 ms afterwards. 3 frames over 16.6 ms in the first 5 s.
- **V8**: faster on average, but hitchier: frames 0-1 take 58 and 33 ms, then 25 and 17.5 ms at frames 11-12, 21 ms at 42, and three consecutive frames of 25, 45 and 47 ms at frames 236-240 (about 4 s in, a garbage collection or optimizing-tier handover). 7 frames over 16.6 ms in the first 5 s, max 60 ms. Not a blocker (the engine runs this scene at 4.7 fps today), but visible at 60 fps.
- **Memory** for this scene: QuickJS 31 MB peak, SpiderMonkey 109 MB, V8 128 MB. About +80-100 MB for a JIT, which matters little against the 465 MB median RSS but is not free.

## Behavioural differences found in the real scene (measured)

1. **`bootstrap.js` does not run unmodified on SpiderMonkey.** It polyfills `RegExp.$1`-`$9` and the other legacy statics with `Object.defineProperty`; SpiderMonkey already has them as non-configurable properties, so the very first statement throws (`can't redefine non-configurable property "$1"`). V8 allows the redefinition. The spike made the polyfill's failure silent. A real port must skip the polyfill when the statics exist, and then check that scripts see the same `RegExp.$1` values (SpiderMonkey's own implementation differs in detail from the polyfill's `exec`/`test` wrappers).
2. **Recursion error type**: runaway recursion throws `InternalError: too much recursion` in SpiderMonkey, `RangeError: Maximum call stack size exceeded` in V8 and QuickJS (from the earlier spike). A script catching `RangeError` behaves differently on SpiderMonkey; it needs a catch-and-convert at the call boundary or a patch of the thrown type.
3. **Module evaluation timing**: V8 settles an async-free module's evaluation promise immediately, SpiderMonkey leaves it pending until the job pump runs (earlier spike). The three scripts here do not depend on it, but `AwaitModuleEvaluation` must pump jobs on both.
4. **Stack limit**: `Script.cpp` uses `JS_SetMaxStackSize(rt, 0)`, unlimited. Neither JIT engine can run unlimited; a real limit must be chosen (V8 `--stack-size` plus a big enough thread stack; SpiderMonkey `JS_SetNativeStackQuota`). The physics script does not recurse deeply.
5. No ordering, float or missing-feature differences were seen in these three scripts: the end state matched across all four engines to the printed precision, which is stronger than needed.

## Does the gain justify the full port?

**For More Physics: yes, the gain is real. For the rest of the suite: no.**

- Script time on the real scene falls from about 179 ms to 11 ms (SpiderMonkey) or 7 ms (V8) per frame. Applied to the engine's measured stage times (scripts 175.5 of 230.8 ms), the frame goes from 231 ms to roughly 66 ms with SpiderMonkey or 63 ms with V8: **about 15-16 fps, up from 4.3**. The remaining 55 ms is rendering (draw 53 ms p50, frame-graph and snapshot-copy items 1, 3 and 4 in the baseline); the JIT alone does not get this scene to 60 fps.
- Every other scene in the 40-wallpaper suite loses at most 0.5 ms a frame to scripts, so the port changes nothing measurable for them. Whether other (user-installed) wallpapers are physics- or script-heavy like More Physics is not known from this data; the suite contains exactly one.
- The port is the largest item in the plan (about 460 `JSValue` sites, 153 native callbacks) and carries the behavioural items above, a +80-100 MB memory cost, and a dependency on a 35-67 MB engine library that is not in the repo's toolchain today.

### Refined effort estimate

- The shim itself, a slice of the API (engine getters, a layer class with six accessors and three methods, scene functions, module loop), took about 200 lines per engine in C/C++ and one working session for three engines, including debugging. `Script.cpp` has 153 native callbacks, 123 table entries and 8 classes, so the full port is roughly 15-20 times that slice: **2-3 weeks of focused work for one engine** (SpiderMonkey), most of it mechanical (rooting, handle lifetimes, property tables), plus about a week for the script test suites and side-by-side comparer fixes.
- **Keeping QuickJS buildable behind a flag roughly doubles the binding code** unless the 153 callbacks are rewritten against a small engine-neutral wrapper (value, object, class, function-table types). That wrapper is where most of the design effort goes; I would budget it as 3-4 weeks in total rather than 2-3.
- Risk items: SpiderMonkey API churn per ESR (Debian ships both 128 and 140), a clear shipping story for the engine library, the `RegExp` statics and `InternalError` fixes, and the first-frame stalls (27-58 ms) when a scene loads.

## Recommendation

1. Stop here and decide. The spike confirms the script-side gain on the one scene that needs it (16x SpiderMonkey, 24x V8, on the real scripts), and it also shows that the JIT alone gets More Physics to about 16 fps, not 60, and does nothing measurable for the other 39 wallpapers.
2. If More Physics (and scenes like it) matter, port **SpiderMonkey** first: smoother first 5 s (3 vs 7 frames over budget, 29 vs 60 ms worst), 15 MB less memory, no ICU. V8 is 1.5x faster on the average frame but hitchier and heavier; use it as the fallback.
3. Do the rendering items (frame-graph rebuild, snapshot copies, CPU/GPU overlap) first or in parallel; they decide whether More Physics reaches 60 fps, and they help every other wallpaper too.
4. The interpreter-only route is capped: PGO+LTO gives 1.16x on the real scene, taking the scripts stage from 179 to 155 ms. That is free (a build-flag change, one training run) but does not change the picture.

Files: `bench/jit/scene-shim/{gen.py,shim.js,shim-qjs.c,shim-sm.cpp,shim-v8.cc,run-real.py}`, raw data `bench/results/jit-real-more-physics.json`.


---

# Addendum 2: the SpiderMonkey port, measured in the real engine (2026-11-11)

Branch `spidermonkey-js-engine` of the fork (workspace `owe-sm`, based on `lab-all@origin` `59a3b26d`); draft PR into `lab-all`. This replaces the shim estimates above with the real viewer.

## What was built

- `src/Scene/Script/JsSpiderMonkey.cpp`: the part of the QuickJS C API (`quickjs.h`) that `Script*.cpp` uses, about 90 functions, implemented on SpiderMonkey 140. `Script.cpp` is unchanged apart from running its public entry points whole on the engine thread. `lito build --profile release-sm` selects it; `--profile release` stays on QuickJS-ng.
- **Thread affinity (the finding that shaped the design).** A SpiderMonkey context belongs to the thread that created it; using it from another thread crashes at once. The engine's script runtime is created on one thread, ticked on a second and destroyed on a third (measured: three thread ids on one context). Each runtime therefore owns a thread, every facade call from elsewhere is forwarded to it, and the public `JsRuntime` entry points run whole there (`OnEngine`), so the many small calls inside a frame are direct. The hand-off spins briefly before sleeping on a futex. Without these two steps the other 39 wallpapers got 2-6 ms a frame slower.
- Requested items: the `RegExp.$1..$9` polyfill in `bootstrap.js` is skipped when the engine has them; `InternalError` is made a `RangeError` (prototype and `name`); the SpiderMonkey backend has a real stack limit (12 MiB on its own 16 MiB thread; QuickJS keeps its unlimited setting, because a 4 MiB limit made QuickJS fail across threads: 243 "Maximum call stack size exceeded" in Ocarina); the heap limit is lifted (the 32 MB default is an uncatchable out-of-memory); POSIX `TZ` offsets are mapped to `Etc/GMT` zones so Date matches QuickJS.
- Warm-up (More Physics, 600 frames, median of 3 runs of the throwaway shim): compiling baseline code at the first call helps slightly (first 60 frames 14.4 to 13.8 ms); changing the other thresholds does nothing useful (Ion warm-up 200 is worse, 37 frames over 16.6 ms); turning off-thread Ion compilation off costs 45 %. The first frame still takes about 28 ms (cold compile). Knobs: `OWE_SM_*` environment variables.

## Tests (measured)

- `tests/engine-boundary/run.sh`: one conformance test (about 65 checks: values, properties, classes and opaque data, accessors, exotic set, modules, top-level await, promises, JSON, typed arrays, exceptions, recursion, cross-thread use, several runtimes) built against QuickJS-ng and against the facade; the outputs are identical.
- `script-runtime-tests`: 161 of 161 pass on QuickJS, 162 of 162 on SpiderMonkey (the runaway-recursion test only runs on SpiderMonkey). Six engine-behaviour tests were added.
- `owe_compare.py` against Wallpaper Engine's references on 13 script and layer scenes (script-clock, script-layers, script-lookup, script-set-parent, script-value-copy, layer-transform, layer-alpha-color, camera-layer-fov, puppet-layer-this, texture-animation, user-properties, text-layout, hierarchy): identical scores for both engines (12 ok; `script-set-parent` differs by the same amount on both), after the timezone fix.
- Six script scenes rendered at frame 150 with both viewers: More Physics is pixel-identical; for the others the differences between engines equal the differences between two runs of the same viewer (timing).

## Performance (measured; `bench/run.py`, 1920x1080, 4070, perf-bench and GPU locks, runs interleaved QuickJS/SpiderMonkey, median of 3)

| wallpaper | QuickJS ms/frame | SpiderMonkey ms/frame | speed-up | CPU ms QuickJS | CPU ms SM | RSS MB QuickJS / SM |
|---|---|---|---|---|---|---|
| more-physics | 224.6 | 44.6 | 5.04x | 224.7 | 47.0 | 510 / 568 |
| ocarina-of-time | 41.7 | 41.7 | 1.00x | 35.7 | 36.6 | 517 / 536 |
| littlebigplanet | 18.8 | 19.2 | 0.98x | 16.2 | 16.5 | 490 / 510 |
| arknights | 8.0 | 7.5 | 1.06x | 6.2 | 6.3 | 490 / 504 |
| reze | 7.8 | 7.7 | 1.00x | 5.0 | 5.4 | 475 / 487 |
| lonely-cat | 4.2 | 3.9 | 1.08x | 3.3 | 3.3 | 534 / 550 |
| pixels-100-text | 5.6 | 5.5 | 1.02x | 5.4 | 5.5 | 415 / 433 |
| outer-wilds-solar | 1.9 | 1.9 | 0.98x | 1.4 | 1.7 | 496 / 511 |

- More Physics goes from 224.6 to 44.6 ms a frame (4.4 to 22 fps, 5.0x). Scripts were 175.5 of 231 ms of that frame; they now take about 11 ms, the rest (about 33 ms) is rendering. The JIT alone does not reach 60 fps on this scene: the frame-graph and copy work of the other perf threads is what is left.
- Every other script scene is within 8 % of QuickJS in either direction (noise on this shared machine); none is slower once the two threading fixes are in.
- Full 40-wallpaper suite, one run per engine, `--baseline` with the QuickJS run: no wallpaper changed beyond noise. The check flagged hollow-knight (2.95 to 3.43 ms), forgotten-lands (429 to 480 MB), night-city (1117 to 1580 MB) and More Physics (+56 MB); the first three do not reproduce (two interleaved reruns give the same times and exactly the same RSS for both engines: night-city 1589 MB, forgotten-lands 301 MB, hollow-knight 379 MB), More Physics' 56 MB is the engine (a JIT's code and heap).
- Memory: SpiderMonkey adds 15 to 20 MB to a typical scripted scene and 56 MB to More Physics.
- A caution on the numbers: other perf work shares this machine's CPU and GPU, and two earlier QuickJS runs of the same scene differed by 30 %; only interleaved A/B runs are comparable.

## Verdict

The port is worth merging as an opt-in profile: it removes the biggest CPU cost of the worst wallpaper (5x) at no measurable cost to the others, with parity on the reference scenes and the full script test suite. It is not the default yet: it needs `libmozjs-140-dev`, adds about 35 MB of shared library, SpiderMonkey's API changes per release, and the first script frame of a heavy scene takes about 28 ms. Flip `release-sm` to the default after a release cycle without script regressions.

Remaining effort: keep QuickJS buildable until then; the `OnEngine` wrappers cover the public `JsRuntime` methods that touch JavaScript (listed in the diff); any new public method that calls the engine must be wrapped too, or it costs a thread hop per call.


---

# Addendum 3: follow-up optimisations on PR #213 (2026-11-11)

Commit `a91cafcc` on `spidermonkey-js-engine` (fast-forward of #213). Profiled first, then changed what the profile showed.

## Profile of More Physics on the SpiderMonkey build (perf, 500 frames, cpu-clock)

By thread: render thread 70 % of samples, engine thread 26 %. Engine thread: 22.9 % is JIT-compiled script code, 1.9 % SpiderMonkey's C++ (mostly `memchr`), 0.9 % the facade and host callbacks. So the remaining script time (about 11 ms of a 44 ms frame) is the physics code itself, and neither the handle bookkeeping nor the host calls are worth tuning on this scene. The render thread (about 31 ms) is the frame-graph rebuild and snapshot copies that other perf threads own.

## Cold first frame (about 28 ms): no lever found

On the throwaway shim, all five delazification strategies (`OnDemandOnly` ... `ParseEverythingEagerly`) give the same first-10-frame mean (14.2 to 14.5 ms) and the same worst frame (25.8 to 29.4 ms); baseline, blinterp and Ion warm-up thresholds change it by under 3 %. The cost is cold execution (shapes, inline caches), not compilation. The only thing that would move it into scene loading is running `update()` once during load, which changes script behaviour; not done.

## Ion inlining limit

`JSJITCOMPILER_INLINING_BYTECODE_MAX_LENGTH` 130 (default) to 300: mean frame 11.5 to 10.0 ms on the shim (200: 10.2, 500: 10.0, 2000: 11.9, 3 runs each; the shim is noisy on this shared machine, the direction is stable). Now the default; `OWE_SM_INLINE` overrides it.

## Per-call engine overhead: `OnEngine` was not taking effect

A trace of the host code addresses that make cross-thread calls (`OWE_JS_DEBUG=2`, resolved with addr2line) found that `OnEngine` was a no-op in the SpiderMonkey build: `Script.cpp` never saw `OWE_JS_SPIDERMONKEY` (lito's `public-definitions` reach dependents, not the package itself; `Script.cpp.o` had no reference to `owe_js_run_on_engine`). Fixed with `private-definitions`. With it active, the remaining per-frame calls came from `JsRuntime::SetFrameInputs` (about 90 a frame: input and audio buffers) and from the constructor; both now run whole on the engine thread. Cross-thread calls over 300 frames of LittleBigPlanet: 27,187 to 1,129.

## Results (bench/run.py, 1920x1080, locks held in the required order, medians of 3 interleaved runs; ms/frame)

| wallpaper | QuickJS | PR #213 build | this commit |
|---|---|---|---|
| more-physics | 223.0 | 43.4 | **40.1** |
| ocarina-of-time | 41.4 | 35.8 | 41.0 |
| littlebigplanet | 18.3 | 17.3 | 17.9 |
| arknights | 8.1 | 7.7 | 7.2 |
| lonely-cat | 4.2 | 4.1 | 3.8 |
| outer-wilds-solar | 2.0 | 2.0 | 2.0 |

More Physics: 5.6x over QuickJS (was 5.1x), CPU 45.3 to 42.2 ms a frame. The other scenes are within noise of QuickJS in both directions (Ocarina's 35.8 for the PR build is an outlier of the shared machine: its CPU time is the same as the others').

## Tests

`script-runtime-tests` 162/162 on SpiderMonkey; the engine-boundary conformance test identical on both engines; `owe_compare.py` on the 13 script and layer scenes unchanged (12 ok, `script-set-parent` the same difference as QuickJS).

## What is left

The More Physics frame is now about 40 ms: roughly 10 ms of script (JIT-compiled cannon-es, V8 would be about 7) and 30 ms of rendering. The next gain is on the render side, not in the engine.


---

# Addendum 4: SpiderMonkey as the default, and overlapping scripts with rendering (2026-11-11)

## Parity across every scripted wallpaper on the machine (measured)

`tests/engine-boundary/parity-sweep.py` (on PR #213): each of the 27 scripted Workshop scene wallpapers is rendered to frame 200 with the QuickJS viewer twice and the SpiderMonkey viewer once, under the bench locks.

- **Crashes**: none. All 27 exit 0 on both engines.
- **Script errors**: 25 wallpapers raise none on either engine. Arknights logs one non-script message (a parallax array size) on both. Ocarina of Time logs 6 lines on QuickJS and 4 on SpiderMonkey, from the same 3 scripts (`getAnimation()` returns undefined, a gap in the engine's script API that both share; only the wording of the exception text differs).
- **Pictures**: SpiderMonkey against QuickJS differs by no more than QuickJS against a second QuickJS run (mean largest-channel difference, e.g. Winter 4.37 vs 3.88, Pokedex 12.3 vs 16.0, LittleBigPlanet 2.03 vs 1.62, Outer Wilds 3.66 vs 3.67); More Physics, Starscape, Puppet Simulation, Forgotten Lands and the first wallpaper are pixel-identical. The differences are timing, not the engine.
- Also: `script-runtime-tests` 162/162, the conformance test identical, `owe_compare.py` on the 13 script and layer reference scenes identical to QuickJS.
(The sweep's first run also captured no script errors because `systemd-run --scope` swallowed the viewer's log and the filter had a typo; fixed, and the errors were re-collected without it.)

## Packaging: why SpiderMonkey cannot be the default yet

The parity holds, so the blocker is distribution, not behaviour:

- The release bundle is built by `scripts/build_waywallen_plugin.sh` in a conda environment (clang 22, sysroot 2.28) so that it runs on old distributions. conda-forge has `spidermonkey` 91.13 only; this port needs 140 (the engine API changed across ESRs). Nothing in the release pipeline can provide `libmozjs-140`.
- Distribution packages: Ubuntu 26.04 has `libmozjs-140-0`; Debian and Ubuntu LTS ship older ESRs (115, 128). A binary linked to one `libmozjs` soname does not start where another is installed.
- There is no in-binary fallback: the facade defines the QuickJS symbol names and links `libmozjs` directly, so a missing library is a start-up failure, not a fallback. A runtime switch would need both engines in one binary (renamed symbols) or two binaries chosen by a launcher; neither exists.

Recommendation: keep QuickJS as the default and the release bundle's engine; make the SpiderMonkey viewer an opt-in build for distribution packagers and for users who run More Physics-like wallpapers (`--profile release-sm`), or ship it as a second renderer binary that the plugin picks when `libmozjs-140` is present. Not done here (it touches the release pipeline).

## Overlapping scripts with rendering

Profile first: with scripts on the engine thread (PR #213) the More Physics frame is about 40 ms, about 10 ms of it scripts on the engine thread (the render thread waits for them).

Oracle (unsafe: the scripts of the next frame start asynchronously and run concurrently with the whole rest of the frame, no synchronisation, results one frame late): 40.5 to 43.0 ms to 28.9 to 29.9 ms (medians of 3 after a discarded warm-up), CPU unchanged. So the most overlapping can save is about 11 ms (28 %), and it all comes from running scripts during prepare and record on the render thread, where they would write the same scene nodes the render thread reads.

Safe variant tried (branch `spidermonkey-script-overlap-experiment`, local): the next frame's node field animations and scripts start on the engine thread right after a frame is submitted and acknowledged, with the same inputs, order and state as the sequential run (nothing changes the scene between a frame's submission and the next prepare), and `prepare()` collects them where the scripts ran. Results (same binary, `OWE_SCRIPT_OVERLAP` off/on, 3 interleaved runs after a warm-up): More Physics 39.0 to 41.3 ms off, 38.8 to 39.8 ms on, about 1.5 ms; Ocarina, LittleBigPlanet, Lonely Cat and Arknights unchanged. The window after submission is too short to hide the scripts in: the render thread has little to wait for there.

Why not more: to overlap with record and prepare, scripts must stop writing live scene state (origin, angles, materials, layer creation) while the render thread reads it. That needs script writes buffered as a per-frame list (with read-your-writes for the script's own reads) and applied at the start of the next prepare, a change across the 150 native callbacks, plus care about lazily-updated transform caches that reads mutate. Not attempted; it would also collide with the frame-graph work in flight on `SceneWallpaper.cpp` and `SceneRenderPipeline.cpp`. The 11 ms is the ceiling for that work.

## Remaining engine-thread time (shim, perf, GC counters)

- GC: 35 minor collections over 600 frames, 9.9 ms in total (0.02 ms a frame), no major slices: not a lever.
- Spectre mitigations off (index, object, string, value, C++ calls): 9.3 to 8.9 ms mean (about 5 %, inside the noise of the shim); object mitigations alone 8.7. Write-protection off crashes. Not worth the security trade.
- Inlining limit 300 is already adopted (-12 %).
- The rest is JIT-compiled physics (V8 runs the same script in about 7 ms against SpiderMonkey's 10).

## Cold-cache caveat for bench/run.py

`run.py` times the difference of a short and a long run, so a freshly built viewer's first run (cold shader cache) reads too fast. Confirmed here: first More Physics run of a fresh binary 25.9 ms against 40.9 and 41.8 for the next two; first LittleBigPlanet and Ocarina runs 14.5 and 31.8 against 19 and 41. Numbers in this report after Addendum 3 drop or discard each binary's first run; the Addendum 2 and 3 medians of 3 are consistent across runs (e.g. 43.4 / 43.2 / 43.8) and were taken after earlier runs had warmed the caches.

## Addendum 5: scripts overlapped with rendering behind a scene gate (PR #223)

Scripts of frame N+1 run on the engine thread while frame N is recorded; the results are collected where scripts used to run (prepare of N+1). A scene gate (mutex held by the render thread whenever it touches the scene during an async tick, taken by the engine for every native callback) plus a transform gate (layer origin/angles/scale, released by the render thread only while recording) keep every scene access in the sequential order. `OWE_SCRIPT_OVERLAP=0` turns it off; SpiderMonkey builds only.

More Physics, bench/run.py, same binary, warm-up discarded, off then on interleaved: 39.7 / 39.9 / 40.4 ms off, 28.2 / 29.0 / 29.0 ms on. The unsafe oracle (no synchronisation) measured 29 ms, so nothing is lost to the gates. A single gate held over all of recording gave 0 ms (the physics step reads every layer's transform first); a post-submit window gave 1.5 ms. Ocarina, LittleBigPlanet, Arknights and lonely-cat unchanged within noise.

Safety evidence: More Physics frame 200 pixel-identical on and off; owe_compare on 13 script/layer scenes unchanged; 162/162 script tests; 2500-frame runs of More Physics, Ocarina, LittleBigPlanet exit 0; errors-only sweep of 27 scripted wallpapers all exit 0. Ocarina's script error count varies run to run with the overlap both off (5, 4, 5) and on (4, 5, 4), so the QuickJS/SpiderMonkey difference in the sweep is run variation, not the overlap.

Not covered by a test: cursor-in-window path and user-property messages arriving mid-tick (a property change can land one frame later than sequentially).
