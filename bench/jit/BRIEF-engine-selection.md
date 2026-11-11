# JIT JavaScript runtime: evidence-first engine selection (brief from coordinator, 2026-11-11)

Repo owe-perf, base fork lab-all, jj only, no pushes to main, no force-push. This step selects an engine and STOPS: write the report, wait for Dylan's go before any Script.cpp integration.

Why: baseline (bench/results/2026-11-11-baseline.md): More Physics scripts = 177 of 231 ms/frame, 66.6% in QuickJS-ng JS_CallInternal. cannon-es 449-body tower: node22 JIT 3.05 ms/step, node --jitless 35.4, QuickJS-ng -O3 51.7. Goal 60 fps everywhere, then 120. SceneScript behaviour must stay identical to WE.

Integration facts (verify): Script.cpp ~5053 lines, ~1338 JS_* refs; ScriptConversion.cpp 69; ScriptPrograms.cpp 6. One runtime/one context (~3979), JS_SetMaxStackSize(rt,0), ES modules via JS_EvalFunction+AwaitModuleEvaluation+JS_ExecutePendingJob. Bootstrap JS in src/Scene/Script/programs/. QuickJS pinned via lito.toml.
Parity risks: Math.sin/cos/pow/exp/atan2 last-ulp, Date/Math.random, number-to-string, sort stability, property order. cannon-es output must match QuickJS bit for bit.

Candidates: 1 QuickJS-ng -O3 and LTO+PGO; 2 V8 (rusty_v8 prebuilt or gn); 3 JavaScriptCore (libjavascriptcoregtk-6.0 / jsc); 4 SpiderMonkey; 5 longbridge quickjs-jit (check if buildable from C).

Step A: extend bench/jit/cannon-bench.py (keep node, node --jitless, qjs rows) with jsc (JIT / JSC_useJIT=0), SpiderMonkey (default, --no-ion --no-baseline), d8, quickjs-jit CLI, QuickJS PGO+LTO. Report ms/step for 300-step tower, first-30, last-30, peak RSS, startup. 3 runs, median, idle machine. Add micro-workload: many tiny update() calls/frame with host-callback round trips (448 layers x get/set via native fns). Compare final body positions + contact count across engines.
Step B: for top 1-2 only, scratch-branch C++ harness (not Script.cpp): runtime/context, ES module, native class with getter/setter+opaque, 10k host calls/frame, promise/job pump, uncaught exceptions, deep recursion. Measure link size, build time, lito feasibility, memory/context, tier-up latency first 5 s. Estimate porting effort by API call-site counts.
Deliverable: scripts in bench/jit/ on jj branch perf-jit-select (local, no PR); bench/jit/REPORT.md with table, spike results, licence/size/build/maintenance, parity risks, porting estimate, recommendation + confidence; mark measured vs assumed. Do not port Script.cpp.
Rules: profile first. Use ~/.cache/wpe-locks (heavy-N for builds, perf-bench lock for timing). No GPU VM/Ghidra. Never pkill -f. 30 GB RAM shared; /tmp is RAM.
