// QuickJS-ng reference for the same spike as spike-v8.cc / spike-sm.cpp.
#include <quickjs.h>
#include <stdio.h>
#include <string.h>
#include <stdlib.h>
#include <time.h>
#include <unistd.h>
static double nowMs(void) { struct timespec t; clock_gettime(CLOCK_MONOTONIC, &t); return t.tv_sec * 1e3 + t.tv_nsec / 1e6; }
static double rssMB(void) { FILE* f = fopen("/proc/self/status", "r"); char l[256]; double r = 0; while (fgets(l, 256, f)) if (!strncmp(l, "VmRSS:", 6)) r = atof(l + 6) / 1024; fclose(f); return r; }
typedef struct { double x, y; long gets, sets; } Layer;
static JSClassID layer_id;
static JSClassDef layer_def = {"Layer"};
static JSValue get_x(JSContext* c, JSValueConst t) { Layer* l = JS_GetOpaque(t, layer_id); l->gets++; return JS_NewFloat64(c, l->x); }
static JSValue set_x(JSContext* c, JSValueConst t, JSValueConst v) { Layer* l = JS_GetOpaque(t, layer_id); l->sets++; JS_ToFloat64(c, &l->x, v); return JS_UNDEFINED; }
static JSValue js_log(JSContext* c, JSValueConst t, int n, JSValueConst* v) { for (int i = 0; i < n; i++) { const char* s = JS_ToCString(c, v[i]); printf(i ? " %s" : "%s", s); JS_FreeCString(c, s); } printf("\n"); return JS_UNDEFINED; }
static const JSCFunctionListEntry layer_funcs[] = { JS_CGETSET_DEF("x", get_x, set_x) };
static void report(JSContext* c, const char* what) {
    JSValue e = JS_GetException(c); const char* s = JS_ToCString(c, e); printf("%s: uncaught: %s", what, s); JS_FreeCString(c, s);
    JSValue st = JS_GetPropertyStr(c, e, "stack"); if (!JS_IsUndefined(st)) { s = JS_ToCString(c, st); printf("\n  stack: %.120s", s); JS_FreeCString(c, s); }
    printf("\n"); JS_FreeValue(c, st); JS_FreeValue(c, e);
}
static JSContext* mk(JSRuntime* rt) { JSContext* c = JS_NewContext(rt); JSValue g = JS_GetGlobalObject(c); JSValue con = JS_NewObject(c);
    JS_SetPropertyStr(c, con, "log", JS_NewCFunction(c, js_log, "log", 0)); JS_SetPropertyStr(c, g, "console", con); JS_FreeValue(c, g); return c; }
int main(int argc, char** argv) {
    double t0 = nowMs(), rss0 = rssMB();
    JSRuntime* rt = JS_NewRuntime(); JS_SetMaxStackSize(rt, 7u * 1024 * 1024); /* Script.cpp passes 0 (unlimited): runaway recursion then overflows the C stack */
    JS_NewClassID(rt, &layer_id); JS_NewClass(rt, layer_id, &layer_def);
    JSContext* c = mk(rt);
    JSValue proto = JS_NewObject(c); JS_SetPropertyFunctionList(c, proto, layer_funcs, 1); JS_SetClassProto(c, layer_id, proto);
    double tinit = nowMs() - t0;
    FILE* f = fopen(argc > 1 ? argv[1] : "spike.mjs", "rb"); static char src[1 << 16]; size_t n = fread(src, 1, sizeof src - 1, f); src[n] = 0; fclose(f);
    JSValue m = JS_Eval(c, src, n, "spike.mjs", JS_EVAL_TYPE_MODULE | JS_EVAL_FLAG_COMPILE_ONLY);
    if (JS_IsException(m)) { report(c, "compile"); return 1; }
    JSValue pr = JS_EvalFunction(c, m);
    if (JS_IsException(pr)) { report(c, "evaluate"); return 1; }
    printf("module evaluate: promise state before pump = %d (0 pending,1 fulfilled)\n", JS_PromiseState(c, pr));
    JSContext* jc; while (JS_ExecutePendingJob(rt, &jc) > 0) {}
    JSValue g = JS_GetGlobalObject(c); JSValue pv = JS_GetPropertyStr(c, g, "pumped"); int pumped = -1; JS_ToInt32(c, &pumped, pv);
    printf("after job pump: state=%d pumped=%d\n", JS_PromiseState(c, pr), pumped);
    printf("init %.1f ms, rss before %.1f MB after %.1f MB\n", tinit, rss0, rssMB());
    Layer layer = {0}; JSValue o = JS_NewObjectClass(c, layer_id); JS_SetOpaque(o, &layer);
    JSValue fr = JS_GetPropertyStr(c, g, "frame"); JSValue args[2] = {o, JS_NewInt32(c, 10000)};
    double paced[300], fast[600], next = nowMs();
    for (int i = 0; i < 300; i++) { next += 1000.0 / 60; double a = nowMs(); JS_FreeValue(c, JS_Call(c, fr, g, 2, args)); paced[i] = nowMs() - a; double w = next - nowMs(); if (w > 0) usleep((useconds_t)(w * 1000)); }
    for (int i = 0; i < 600; i++) { double a = nowMs(); JS_FreeValue(c, JS_Call(c, fr, g, 2, args)); fast[i] = nowMs() - a; }
    #define MEAN(v, b, e) ({ double s = 0; for (int i = (b); i < (e); i++) s += v[i]; s / ((e) - (b)); })
    double mx = 0; int over = 0; for (int i = 0; i < 300; i++) { if (paced[i] > mx) mx = paced[i]; if (paced[i] > 4) over++; }
    printf("paced frames: first10 %.3f ms, 10-60 %.3f, last100 %.3f, max %.3f ms, frames >4 ms: %d\n", MEAN(paced, 0, 10), MEAN(paced, 10, 60), MEAN(paced, 200, 300), mx, over);
    printf("unpaced steady: %.3f ms per 10k host calls (%.1f ns/call); gets=%ld sets=%ld x=%.1f\n", MEAN(fast, 0, 600), MEAN(fast, 0, 600) * 1e6 / 10000, layer.gets, layer.sets, layer.x);
    { const char* code = "function boom(){ throw new Error('boom'); }\nboom();"; JSValue r = JS_Eval(c, code, strlen(code), "boom.js", JS_EVAL_TYPE_GLOBAL); if (JS_IsException(r)) report(c, "script"); JS_FreeValue(c, r); }
    JSValue rec = JS_GetPropertyStr(c, g, "rec");
    int depths[] = {1000, 5000, 10000, 100000};
    for (int i = 0; i < 4; i++) { JSValue a = JS_NewInt32(c, depths[i]); JSValue r = JS_Call(c, rec, g, 1, &a); if (JS_IsException(r)) { printf("recursion %d: ", depths[i]); report(c, "error"); } else printf("recursion %d: ok\n", depths[i]); JS_FreeValue(c, r); }
    { JSValue inf = JS_GetPropertyStr(c, g, "inf"); JSValue r = JS_Call(c, inf, g, 0, NULL); if (JS_IsException(r)) { printf("infinite recursion: caught, "); report(c, "error"); } }
    double r1 = rssMB(); for (int i = 0; i < 20; i++) { JSContext* c2 = mk(rt); (void)c2; }
    printf("memory: %.2f MB per extra context (N=20, no GC), peak rss %.1f MB\n", (rssMB() - r1) / 20, rssMB());
    return 0;
}
