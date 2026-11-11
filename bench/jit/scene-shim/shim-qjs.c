// Throwaway QuickJS-ng host for a real scene script: shim-qjs DIR [frames]. DIR from gen.py. Mirrors Script.cpp's model:
// layers are native objects whose origin/angles/scale accessors build Vec3 through the JS constructor; the module runs
// as an ES module; init() once, update() every frame with engine.frametime fixed at 1/60. Prints per-frame stats.
#include <quickjs.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>
static double nowMs(void) { struct timespec t; clock_gettime(CLOCK_MONOTONIC, &t); return t.tv_sec * 1e3 + t.tv_nsec / 1e6; }
static double rssMB(const char* k) { FILE* f = fopen("/proc/self/status", "r"); char l[256]; double r = 0; while (fgets(l, 256, f)) if (!strncmp(l, k, strlen(k))) r = atof(l + strlen(k)) / 1024; fclose(f); return r; }
static char* slurp(const char* dir, const char* name, size_t* n) { char p[512]; snprintf(p, sizeof p, "%s/%s", dir, name); FILE* f = fopen(p, "rb"); if (!f) { perror(p); exit(2); } fseek(f, 0, SEEK_END); *n = ftell(f); rewind(f); char* b = malloc(*n + 1); fread(b, 1, *n, f); b[*n] = 0; fclose(f); return b; }

typedef struct { int parent; char name[96]; double o[3], a[3], s[3]; int dead; } Layer;
static Layer layers[2048]; static int nlayers;
static JSValue wrappers[2048];
static JSClassID layer_id; static JSClassDef layer_def = {"Layer"};
static double g_frametime = 1.0 / 60, g_runtime = 0;

static JSValue make_vec3(JSContext* c, const double* v) {
    JSValue g = JS_GetGlobalObject(c); JSValue ctor = JS_GetPropertyStr(c, g, "Vec3");
    JSValue a[3] = {JS_NewFloat64(c, v[0]), JS_NewFloat64(c, v[1]), JS_NewFloat64(c, v[2])};
    JSValue r = JS_CallConstructor(c, ctor, 3, a);
    for (int i = 0; i < 3; i++) JS_FreeValue(c, a[i]);
    JS_FreeValue(c, ctor); JS_FreeValue(c, g); return r;
}
static int read_vec3(JSContext* c, JSValueConst v, double* out) {
    static const char* k[3] = {"x", "y", "z"};
    for (int i = 0; i < 3; i++) { JSValue p = JS_GetPropertyStr(c, v, k[i]); int r = JS_ToFloat64(c, &out[i], p); JS_FreeValue(c, p); if (r) return -1; }
    return 0;
}
static Layer* L(JSValueConst t) { return JS_GetOpaque(t, layer_id); }
static JSValue get_origin(JSContext* c, JSValueConst t) { Layer* l = L(t); return l ? make_vec3(c, l->o) : JS_UNDEFINED; }
static JSValue get_angles(JSContext* c, JSValueConst t) { Layer* l = L(t); return l ? make_vec3(c, l->a) : JS_UNDEFINED; }
static JSValue get_scale(JSContext* c, JSValueConst t) { Layer* l = L(t); return l ? make_vec3(c, l->s) : JS_UNDEFINED; }
static JSValue set_origin(JSContext* c, JSValueConst t, JSValueConst v) { Layer* l = L(t); if (l && read_vec3(c, v, l->o)) return JS_EXCEPTION; return JS_UNDEFINED; }
static JSValue set_angles(JSContext* c, JSValueConst t, JSValueConst v) { Layer* l = L(t); if (l && read_vec3(c, v, l->a)) return JS_EXCEPTION; return JS_UNDEFINED; }
static JSValue set_scale(JSContext* c, JSValueConst t, JSValueConst v) { Layer* l = L(t); if (l && read_vec3(c, v, l->s)) return JS_EXCEPTION; return JS_UNDEFINED; }
static JSValue get_name(JSContext* c, JSValueConst t) { Layer* l = L(t); return JS_NewString(c, !l || !strcmp(l->name, "-") ? "" : l->name); }
static JSValue ignore(JSContext* c, JSValueConst t, JSValueConst v) { return JS_UNDEFINED; }
static JSValue get_children(JSContext* c, JSValueConst t, int argc, JSValueConst* argv) {
    Layer* l = L(t); JSValue arr = JS_NewArray(c); uint32_t n = 0;
    for (int i = 0; i < nlayers; i++) if (&layers[i] == l) for (int j = 0; j < nlayers; j++) if (layers[j].parent == i && !layers[j].dead) JS_DefinePropertyValueUint32(c, arr, n++, JS_DupValue(c, wrappers[j]), JS_PROP_C_W_E);
    return arr;
}
static JSValue enum_layers(JSContext* c, JSValueConst t, int argc, JSValueConst* argv) {
    JSValue arr = JS_NewArray(c); uint32_t n = 0;
    for (int i = 0; i < nlayers; i++) if (!layers[i].dead) JS_DefinePropertyValueUint32(c, arr, n++, JS_DupValue(c, wrappers[i]), JS_PROP_C_W_E);
    return arr;
}
static JSValue create_layer(JSContext* c, JSValueConst t, int argc, JSValueConst* argv) {
    Layer* l = &layers[nlayers]; memset(l, 0, sizeof *l); l->parent = -1; const char* nm = JS_ToCString(c, argv[0]); snprintf(l->name, sizeof l->name, "%s", nm); JS_FreeCString(c, nm);
    for (int i = 0; i < 3; i++) { double v = 1; if (argc > 1 + i) JS_ToFloat64(c, &v, argv[1 + i]); l->s[i] = v; }
    wrappers[nlayers] = JS_NewObjectClass(c, layer_id); JS_SetOpaque(wrappers[nlayers], l); return JS_DupValue(c, wrappers[nlayers++]);
}
static JSValue destroy_layer(JSContext* c, JSValueConst t, int argc, JSValueConst* argv) { Layer* l = argc ? L(argv[0]) : NULL; if (l) l->dead = 1; return JS_UNDEFINED; }
static JSValue get_parent(JSContext* c, JSValueConst t, int argc, JSValueConst* argv) { Layer* l = L(t); return l && l->parent >= 0 ? JS_DupValue(c, wrappers[l->parent]) : JS_UNDEFINED; }
static JSValue get_frametime(JSContext* c, JSValueConst t, int argc, JSValueConst* argv) { return JS_NewFloat64(c, g_frametime); }
static JSValue get_runtime(JSContext* c, JSValueConst t, int argc, JSValueConst* argv) { return JS_NewFloat64(c, g_runtime); }
static const JSCFunctionListEntry layer_funcs[] = {
    JS_CGETSET_DEF("origin", get_origin, set_origin), JS_CGETSET_DEF("angles", get_angles, set_angles),
    JS_CGETSET_DEF("scale", get_scale, set_scale), JS_CGETSET_DEF("name", get_name, ignore),
    JS_CFUNC_DEF("getChildren", 0, get_children), JS_CFUNC_DEF("getParent", 0, get_parent),
};
static void report(JSContext* c, const char* what) {
    JSValue e = JS_GetException(c); const char* s = JS_ToCString(c, e); fprintf(stderr, "%s: %s\n", what, s); JS_FreeCString(c, s);
    JSValue st = JS_GetPropertyStr(c, e, "stack"); if (!JS_IsUndefined(st)) { s = JS_ToCString(c, st); fprintf(stderr, "%.600s\n", s); JS_FreeCString(c, s); }
    JS_FreeValue(c, st); JS_FreeValue(c, e);
}
static int cmp(const void* a, const void* b) { double x = *(double*)a, y = *(double*)b; return (x > y) - (x < y); }

int main(int argc, char** argv) {
    const char* dir = argv[1]; int frames = argc > 2 ? atoi(argv[2]) : 600; size_t n;
    char* lt = slurp(dir, "layers.txt", &n);
    for (char* line = strtok(lt, "\n"); line && nlayers < 2048; line = strtok(NULL, "\n")) {
        Layer* l = &layers[nlayers++];
        sscanf(line, "%d\t%95[^\t]\t%lf %lf %lf\t%lf %lf %lf\t%lf %lf %lf", &l->parent, l->name, &l->o[0], &l->o[1], &l->o[2], &l->a[0], &l->a[1], &l->a[2], &l->s[0], &l->s[1], &l->s[2]);
    }
    double t0 = nowMs();
    JSRuntime* rt = JS_NewRuntime(); JS_SetMaxStackSize(rt, 0);   // as Script.cpp
    JSContext* c = JS_NewContext(rt);
    JS_NewClassID(rt, &layer_id); JS_NewClass(rt, layer_id, &layer_def);
    JSValue proto = JS_NewObject(c); JS_SetPropertyFunctionList(c, proto, layer_funcs, sizeof layer_funcs / sizeof *layer_funcs); JS_SetClassProto(c, layer_id, proto);
    for (int i = 0; i < nlayers; i++) { wrappers[i] = JS_NewObjectClass(c, layer_id); JS_SetOpaque(wrappers[i], &layers[i]); }
    JSValue g = JS_GetGlobalObject(c);
    JSValue eng = JS_NewObject(c); JSAtom a;
    a = JS_NewAtom(c, "frametime"); JS_DefinePropertyGetSet(c, eng, a, JS_NewCFunction(c, get_frametime, "frametime", 0), JS_UNDEFINED, JS_PROP_ENUMERABLE); JS_FreeAtom(c, a);
    a = JS_NewAtom(c, "runtime"); JS_DefinePropertyGetSet(c, eng, a, JS_NewCFunction(c, get_runtime, "runtime", 0), JS_UNDEFINED, JS_PROP_ENUMERABLE); JS_FreeAtom(c, a);
    JS_SetPropertyStr(c, g, "engine", eng);
    JS_SetPropertyStr(c, g, "__createLayer", JS_NewCFunction(c, create_layer, "__createLayer", 4));
    JS_SetPropertyStr(c, g, "__destroyLayer", JS_NewCFunction(c, destroy_layer, "__destroyLayer", 1));
    JS_SetPropertyStr(c, g, "__enumLayers", JS_NewCFunction(c, enum_layers, "__enumLayers", 0));
    char* b = slurp(dir, "bootstrap.js", &n); JSValue r = JS_Eval(c, b, n, "bootstrap.js", JS_EVAL_TYPE_GLOBAL); if (JS_IsException(r)) { report(c, "bootstrap"); return 1; } JS_FreeValue(c, r);
    b = slurp(dir, "shim.js", &n); r = JS_Eval(c, b, n, "shim.js", JS_EVAL_TYPE_GLOBAL); if (JS_IsException(r)) { report(c, "shim"); return 1; } JS_FreeValue(c, r);
    double tm = nowMs();
    for (int mi = 0; ; mi++) {
        char mn[32]; snprintf(mn, sizeof mn, "module%d.mjs", mi); char mp[600]; snprintf(mp, sizeof mp, "%s/%s", dir, mn); if (access(mp, R_OK)) break;
        b = slurp(dir, mn, &n);
        JSValue m = JS_Eval(c, b, n, mn, JS_EVAL_TYPE_MODULE | JS_EVAL_FLAG_COMPILE_ONLY); if (JS_IsException(m)) { report(c, "compile"); return 1; }
        JSValue pr = JS_EvalFunction(c, m); JSContext* jc; while (JS_ExecutePendingJob(rt, &jc) > 0) {}
        if (JS_IsException(pr) || JS_PromiseState(c, pr) == JS_PROMISE_REJECTED) { report(c, "module"); return 1; }
    }
    JSContext* jc; double load_ms = nowMs() - tm;
    JSValue init = JS_GetPropertyStr(c, g, "__initAll"), update = JS_GetPropertyStr(c, g, "__updateAll"), summ = JS_GetPropertyStr(c, g, "__summary");
    double ti = nowMs(); r = JS_Call(c, init, JS_UNDEFINED, 0, NULL); if (JS_IsException(r)) { report(c, "init"); return 1; } JS_FreeValue(c, r);
    double init_ms = nowMs() - ti;
    double* ft = calloc(frames, sizeof(double));
    for (int f = 0; f < frames; f++) {
        g_runtime += g_frametime; double a0 = nowMs();
        r = JS_Call(c, update, JS_UNDEFINED, 0, NULL); if (JS_IsException(r)) { report(c, "update"); return 1; } JS_FreeValue(c, r);
        while (JS_ExecutePendingJob(rt, &jc) > 0) {}
        ft[f] = nowMs() - a0;
    }
    double s = 0, mx = 0; for (int i = 0; i < frames; i++) { s += ft[i]; if (ft[i] > mx) mx = ft[i]; }
    #define SEG(b, e) ({ double q = 0; for (int i = (b); i < (e) && i < frames; i++) q += ft[i]; q / (((e) < frames ? (e) : frames) - (b)); })
    double* srt = malloc(frames * sizeof(double)); memcpy(srt, ft, frames * sizeof(double)); qsort(srt, frames, sizeof(double), cmp);
    JSValue sv = JS_Call(c, summ, JS_UNDEFINED, 0, NULL); const char* ss = JS_ToCString(c, sv);
    printf("engine quickjs frames %d load %.1f init %.1f | update ms: mean %.3f median %.3f first10 %.3f f10-60 %.3f f60-300 %.3f last100 %.3f max %.3f | rss %.1f peak %.1f MB | %s\n",
           frames, load_ms, init_ms, s / frames, srt[frames / 2], SEG(0, 10), SEG(10, 60), SEG(60, 300), SEG(frames - 100, frames), mx, rssMB("VmRSS:"), rssMB("VmHWM:"), ss);
    if (argc > 3) { FILE* f = fopen(argv[3], "w"); for (int i = 0; i < frames; i++) fprintf(f, "%.4f\n", ft[i]); fclose(f); }
    return 0;
}
