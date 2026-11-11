// Throwaway SpiderMonkey host for a real scene script: shim-sm DIR [frames [timesfile]]. Same model as shim-qjs.c.
#include <jsapi.h>
#include <jsfriendapi.h>
#include <js/CompilationAndEvaluation.h>
#include <js/CompileOptions.h>
#include <js/Conversions.h>
#include <js/Exception.h>
#include <js/GlobalObject.h>
#include <js/Initialization.h>
#include <js/Modules.h>
#include <js/Object.h>
#include <js/Promise.h>
#include <js/PropertyAndElement.h>
#include <js/Realm.h>
#include <js/RealmOptions.h>
#include <js/SourceText.h>
#include <js/Warnings.h>
#include <js/Array.h>
#include <js/ValueArray.h>
#include <js/Value.h>
#include <js/GCAPI.h>
#include <algorithm>
#include <chrono>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <sstream>
#include <string>
#include <vector>

static double nowMs() { return std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now().time_since_epoch()).count(); }
static double rssMB(const char* k) { std::ifstream f("/proc/self/status"); std::string l; while (std::getline(f, l)) if (!l.compare(0, strlen(k), k)) return atof(l.c_str() + strlen(k)) / 1024; return 0; }
static std::string slurp(const std::string& dir, const char* name) { std::ifstream f(dir + "/" + name, std::ios::binary); if (!f) { perror(name); exit(2); } std::stringstream s; s << f.rdbuf(); return s.str(); }

struct Layer { int parent; char name[96]; double o[3], a[3], s[3]; int dead; };
static Layer layers[2048]; static int nlayers;
static double g_frametime = 1.0 / 60, g_runtime = 0;
static JS::PersistentRootedValue* vec3Ctor; static JS::PersistentRootedObject* wrapperArr;

static const JSClass layerClass = {"Layer", JSCLASS_HAS_RESERVED_SLOTS(1)};
static JS::PersistentRootedObject* layerProto;
static Layer* thisLayer(const JS::CallArgs& a) {
    if (!a.thisv().isObject()) return nullptr; JSObject* o = &a.thisv().toObject();
    return JS::GetClass(o) == &layerClass ? static_cast<Layer*>(JS::GetReservedSlot(o, 0).toPrivate()) : nullptr;
}
static bool makeVec3(JSContext* cx, const double* v, JS::MutableHandleValue out) {
    JS::RootedValueArray<3> args(cx); for (int i = 0; i < 3; i++) args[i].setDouble(v[i]);
    JS::RootedObject o(cx);
    if (!JS::Construct(cx, *vec3Ctor, args, &o)) return false;
    out.setObject(*o); return true;
}
static bool readVec3(JSContext* cx, JS::HandleValue v, double* out) {
    if (!v.isObject()) return true; JS::RootedObject o(cx, &v.toObject()); JS::RootedValue p(cx); static const char* k[3] = {"x", "y", "z"};
    for (int i = 0; i < 3; i++) { if (!JS_GetProperty(cx, o, k[i], &p) || !JS::ToNumber(cx, p, &out[i])) return false; }
    return true;
}
#define GETTER(NAME, FIELD) static bool NAME(JSContext* cx, unsigned argc, JS::Value* vp) { JS::CallArgs a = JS::CallArgsFromVp(argc, vp); Layer* l = thisLayer(a); if (!l) { a.rval().setUndefined(); return true; } return makeVec3(cx, l->FIELD, a.rval()); }
#define SETTER(NAME, FIELD) static bool NAME(JSContext* cx, unsigned argc, JS::Value* vp) { JS::CallArgs a = JS::CallArgsFromVp(argc, vp); Layer* l = thisLayer(a); a.rval().setUndefined(); return !l || readVec3(cx, a.get(0), l->FIELD); }
GETTER(getO, o) GETTER(getA, a) GETTER(getS, s) SETTER(setO, o) SETTER(setA, a) SETTER(setS, s)
static bool getName(JSContext* cx, unsigned argc, JS::Value* vp) {
    JS::CallArgs a = JS::CallArgsFromVp(argc, vp); Layer* l = thisLayer(a); const char* n = (!l || !strcmp(l->name, "-")) ? "" : l->name;
    JSString* s = JS_NewStringCopyZ(cx, n); if (!s) return false; a.rval().setString(s); return true;
}
static bool setNone(JSContext*, unsigned, JS::Value* vp) { JS::CallArgsFromVp(0, vp).rval().setUndefined(); return true; }
static bool wrapperAt(JSContext* cx, int i, JS::MutableHandleValue out) { JS::RootedObject arr(cx, *wrapperArr); return JS_GetElement(cx, arr, i, out); }
static bool getChildren(JSContext* cx, unsigned argc, JS::Value* vp) {
    JS::CallArgs a = JS::CallArgsFromVp(argc, vp); Layer* l = thisLayer(a); JS::RootedObject arr(cx, JS::NewArrayObject(cx, 0)); if (!arr) return false;
    uint32_t n = 0; JS::RootedValue w(cx);
    for (int i = 0; l && i < nlayers; i++) if (&layers[i] == l) for (int j = 0; j < nlayers; j++) if (layers[j].parent == i && !layers[j].dead) { if (!wrapperAt(cx, j, &w) || !JS_SetElement(cx, arr, n++, w)) return false; }
    a.rval().setObject(*arr); return true;
}
static bool enumLayers(JSContext* cx, unsigned argc, JS::Value* vp) {
    JS::CallArgs a = JS::CallArgsFromVp(argc, vp); JS::RootedObject arr(cx, JS::NewArrayObject(cx, 0)); JS::RootedValue w(cx); uint32_t n = 0;
    for (int i = 0; i < nlayers; i++) if (!layers[i].dead) { if (!wrapperAt(cx, i, &w) || !JS_SetElement(cx, arr, n++, w)) return false; }
    a.rval().setObject(*arr); return true;
}
static bool createLayer(JSContext* cx, unsigned argc, JS::Value* vp) {
    JS::CallArgs a = JS::CallArgsFromVp(argc, vp); Layer* l = &layers[nlayers]; memset(l, 0, sizeof *l); l->parent = -1;
    JS::RootedString nm(cx, JS::ToString(cx, a.get(0))); JS::UniqueChars nc = JS_EncodeStringToUTF8(cx, nm); snprintf(l->name, sizeof l->name, "%s", nc.get());
    for (int i = 0; i < 3; i++) { double v = 1; if (a.length() > 1u + i && !JS::ToNumber(cx, a.get(1 + i), &v)) return false; l->s[i] = v; }
    JS::RootedObject o(cx, JS_NewObjectWithGivenProto(cx, &layerClass, *layerProto)); if (!o) return false; JS_SetReservedSlot(o, 0, JS::PrivateValue(l));
    JS::RootedValue v(cx, JS::ObjectValue(*o)); JS::RootedObject arr(cx, *wrapperArr); if (!JS_SetElement(cx, arr, nlayers, v)) return false; nlayers++;
    a.rval().set(v); return true;
}
static bool destroyLayer(JSContext*, unsigned argc, JS::Value* vp) {
    JS::CallArgs a = JS::CallArgsFromVp(argc, vp); a.rval().setUndefined();
    if (a.length() && a[0].isObject() && JS::GetClass(&a[0].toObject()) == &layerClass) static_cast<Layer*>(JS::GetReservedSlot(&a[0].toObject(), 0).toPrivate())->dead = 1;
    return true;
}
static bool getParent(JSContext* cx, unsigned argc, JS::Value* vp) {
    JS::CallArgs a = JS::CallArgsFromVp(argc, vp); Layer* l = thisLayer(a); if (!l || l->parent < 0) { a.rval().setUndefined(); return true; } return wrapperAt(cx, l->parent, a.rval());
}
static bool getFrametime(JSContext*, unsigned argc, JS::Value* vp) { JS::CallArgsFromVp(argc, vp).rval().setDouble(g_frametime); return true; }
static bool getRuntime(JSContext*, unsigned argc, JS::Value* vp) { JS::CallArgsFromVp(argc, vp).rval().setDouble(g_runtime); return true; }
static const JSPropertySpec layerProps[] = {JS_PSGS("origin", getO, setO, JSPROP_ENUMERATE), JS_PSGS("angles", getA, setA, JSPROP_ENUMERATE),
    JS_PSGS("scale", getS, setS, JSPROP_ENUMERATE), JS_PSGS("name", getName, setNone, JSPROP_ENUMERATE), JS_PS_END};
static const JSFunctionSpec layerFuncs[] = {JS_FN("getChildren", getChildren, 0, 0), JS_FN("getParent", getParent, 0, 0), JS_FS_END};
static const JSPropertySpec engineProps[] = {JS_PSG("frametime", getFrametime, JSPROP_ENUMERATE), JS_PSG("runtime", getRuntime, JSPROP_ENUMERATE), JS_PS_END};
static const JSClassOps globalOps = {nullptr, nullptr, nullptr, nullptr, nullptr, nullptr, nullptr, nullptr, nullptr, JS_GlobalObjectTraceHook};
static const JSClass globalClass = {"global", JSCLASS_GLOBAL_FLAGS, &globalOps};

static void report(JSContext* cx, const char* what) {
    JS::ExceptionStack es(cx);
    if (JS::StealPendingExceptionStack(cx, &es)) { JS::ErrorReportBuilder rep(cx); if (rep.init(cx, es, JS::ErrorReportBuilder::WithSideEffects)) { fprintf(stderr, "%s: ", what); JS::PrintError(stderr, rep, false); return; } }
    fprintf(stderr, "%s: failed\n", what);
}
static bool evalScript(JSContext* cx, const std::string& src, const char* name) {
    JS::CompileOptions co(cx); co.setFileAndLine(name, 1); JS::SourceText<mozilla::Utf8Unit> st; if (!st.init(cx, src.c_str(), src.size(), JS::SourceOwnership::Borrowed)) return false;
    JS::RootedValue rv(cx); return JS::Evaluate(cx, co, st, &rv);
}

static double g_minorMs = 0, g_sliceMs = 0, g_t0;
static int g_minor = 0, g_slices = 0;
static void nurseryCb(JSContext*, JS::GCNurseryProgress p, JS::GCReason, void*) {
    if (p == JS::GCNurseryProgress::GC_NURSERY_COLLECTION_START) g_t0 = nowMs(); else { g_minorMs += nowMs() - g_t0; ++g_minor; }
}
static double g_st0;
static void sliceCb(JSContext*, JS::GCProgress p, const JS::GCDescription&) {
    if (p == JS::GC_SLICE_BEGIN) g_st0 = nowMs(); else if (p == JS::GC_SLICE_END) { g_sliceMs += nowMs() - g_st0; ++g_slices; }
}

int main(int argc, char** argv) {
    std::string dir = argv[1]; int frames = argc > 2 ? atoi(argv[2]) : 600;
    { std::istringstream in(slurp(dir, "layers.txt")); std::string line;
      while (std::getline(in, line) && nlayers < 2048) { Layer* l = &layers[nlayers++]; sscanf(line.c_str(), "%d\t%95[^\t]\t%lf %lf %lf\t%lf %lf %lf\t%lf %lf %lf", &l->parent, l->name, &l->o[0], &l->o[1], &l->o[2], &l->a[0], &l->a[1], &l->a[2], &l->s[0], &l->s[1], &l->s[2]); } }
    if (!JS_Init()) return 3;
    JSContext* cx = JS_NewContext(JS::DefaultHeapMaxBytes); if (!cx) return 3;
    js::UseInternalJobQueues(cx); if (!JS::InitSelfHostedCode(cx)) return 3;
    JS_SetNativeStackQuota(cx, 7 * 1024 * 1024);
    JS::AddGCNurseryCollectionCallback(cx, nurseryCb, nullptr);
    JS::SetGCSliceCallback(cx, sliceCb);
    auto envOpt = [&](const char* n, JSJitCompilerOption o) { if (const char* v = getenv(n)) JS_SetGlobalJitCompilerOption(cx, o, uint32_t(atol(v))); };
    envOpt("OWE_SM_BLINTERP_WARMUP", JSJITCOMPILER_BASELINE_INTERPRETER_WARMUP_TRIGGER);
    envOpt("OWE_SM_BASELINE_WARMUP", JSJITCOMPILER_BASELINE_WARMUP_TRIGGER);
    envOpt("OWE_SM_ION_WARMUP", JSJITCOMPILER_ION_NORMAL_WARMUP_TRIGGER);
    envOpt("OWE_SM_INLINE", JSJITCOMPILER_INLINING_BYTECODE_MAX_LENGTH);
    envOpt("OWE_SM_BAILOUT", JSJITCOMPILER_ION_FREQUENT_BAILOUT_THRESHOLD);
    envOpt("OWE_SM_SPECTRE_INDEX", JSJITCOMPILER_SPECTRE_INDEX_MASKING);
    envOpt("OWE_SM_SPECTRE_OBJECT", JSJITCOMPILER_SPECTRE_OBJECT_MITIGATIONS);
    envOpt("OWE_SM_SPECTRE_STRING", JSJITCOMPILER_SPECTRE_STRING_MITIGATIONS);
    envOpt("OWE_SM_SPECTRE_VALUE", JSJITCOMPILER_SPECTRE_VALUE_MASKING);
    envOpt("OWE_SM_SPECTRE_CXX", JSJITCOMPILER_SPECTRE_JIT_TO_CXX_CALLS);
    envOpt("OWE_SM_WRITE_PROTECT", JSJITCOMPILER_WRITE_PROTECT_CODE);
    envOpt("OWE_SM_GVN", JSJITCOMPILER_ION_GVN_ENABLE);
    envOpt("OWE_SM_OFFTHREAD", JSJITCOMPILER_OFFTHREAD_COMPILATION_ENABLE);
    if (const char* v = getenv("OWE_SM_NURSERY_KB")) JS_SetGCParameter(cx, JSGC_MAX_NURSERY_BYTES, uint32_t(atol(v)) * 1024);
    int rc = 0;
    {
        JS::RealmOptions opts; JS::RootedObject global(cx, JS_NewGlobalObject(cx, &globalClass, nullptr, JS::FireOnNewGlobalHook, opts)); JSAutoRealm ar(cx, global);
        JS::InitRealmStandardClasses(cx);
        JS::RootedObject proto(cx, JS_InitClass(cx, global, &layerClass, nullptr, "Layer", [](JSContext*, unsigned, JS::Value*) { return false; }, 0, layerProps, layerFuncs, nullptr, nullptr));
        layerProto = new JS::PersistentRootedObject(cx, proto);
        wrapperArr = new JS::PersistentRootedObject(cx, JS::NewArrayObject(cx, 0));
        for (int i = 0; i < nlayers; i++) { JS::RootedObject o(cx, JS_NewObjectWithGivenProto(cx, &layerClass, proto)); JS_SetReservedSlot(o, 0, JS::PrivateValue(&layers[i])); JS::RootedValue v(cx, JS::ObjectValue(*o)); JS::RootedObject arr(cx, *wrapperArr); JS_SetElement(cx, arr, i, v); }
        JS::RootedObject eng(cx, JS_NewPlainObject(cx)); JS_DefineProperties(cx, eng, engineProps);
        JS::RootedValue ev(cx, JS::ObjectValue(*eng)); JS_SetProperty(cx, global, "engine", ev);
        JS_DefineFunction(cx, global, "__enumLayers", enumLayers, 0, 0); JS_DefineFunction(cx, global, "__createLayer", createLayer, 4, 0); JS_DefineFunction(cx, global, "__destroyLayer", destroyLayer, 1, 0);
        // SpiderMonkey has native, non-configurable RegExp.$1..$9 (QuickJS has none, hence bootstrap.js polyfills them): let the
        // polyfill's defineProperty on RegExp fail quietly so the rest of the bootstrap can run.
        if (!evalScript(cx, "globalThis.__dp = Object.defineProperty; Object.defineProperty = function (o, k, d) { try { return __dp(o, k, d); } catch (e) { if (o === RegExp) return o; throw e; } };", "pre")) return 1;
        if (!evalScript(cx, slurp(dir, "bootstrap.js"), "bootstrap.js")) { report(cx, "bootstrap"); return 1; }
        evalScript(cx, "Object.defineProperty = __dp;", "post");
        if (!evalScript(cx, slurp(dir, "shim.js"), "shim.js")) { report(cx, "shim"); return 1; }
        vec3Ctor = new JS::PersistentRootedValue(cx); JS_GetProperty(cx, global, "Vec3", vec3Ctor);
        double tm = nowMs();
        for (int mi = 0; ; mi++) {
            char mn[32]; snprintf(mn, sizeof mn, "module%d.mjs", mi); if (!std::ifstream(dir + "/" + mn)) break;
            std::string msrc = slurp(dir, mn);
            JS::CompileOptions co(cx); co.setFileAndLine(mn, 1); if (const char* dz = getenv("OWE_SM_DELAZ")) co.setEagerDelazificationStrategy(JS::DelazificationOption(atoi(dz))); JS::SourceText<mozilla::Utf8Unit> st; st.init(cx, msrc.c_str(), msrc.size(), JS::SourceOwnership::Borrowed);
            JS::RootedObject mod(cx, JS::CompileModule(cx, co, st)); if (!mod) { report(cx, "compile"); return 1; }
            if (!JS::ModuleLink(cx, mod)) { report(cx, "link"); return 1; }
            JS::RootedValue rv(cx); if (!JS::ModuleEvaluate(cx, mod, &rv)) { report(cx, "evaluate"); return 1; }
            js::RunJobs(cx);
        }
        double load_ms = nowMs() - tm;
        JS::RootedValue initV(cx), updV(cx), sumV(cx), out(cx);
        JS_GetProperty(cx, global, "__initAll", &initV); JS_GetProperty(cx, global, "__updateAll", &updV); JS_GetProperty(cx, global, "__summary", &sumV);
        JS::RootedFunction init(cx, JS_ValueToFunction(cx, initV)), update(cx, JS_ValueToFunction(cx, updV)), summ(cx, JS_ValueToFunction(cx, sumV));
        double ti = nowMs(); if (!JS_CallFunction(cx, nullptr, init, JS::HandleValueArray::empty(), &out)) { report(cx, "init"); return 1; } double init_ms = nowMs() - ti;
        std::vector<double> ft(frames);
        for (int f = 0; f < frames; f++) {
            g_runtime += g_frametime; double a0 = nowMs();
            if (!JS_CallFunction(cx, nullptr, update, JS::HandleValueArray::empty(), &out)) { report(cx, "update"); return 1; }
            js::RunJobs(cx); ft[f] = nowMs() - a0;
        }
        auto seg = [&](int b, int e) { e = std::min(e, frames); double q = 0; for (int i = b; i < e; i++) q += ft[i]; return q / (e - b); };
        double s = 0, mx = 0; for (double v : ft) { s += v; mx = std::max(mx, v); } std::vector<double> srt = ft; std::sort(srt.begin(), srt.end());
        JS_CallFunction(cx, nullptr, summ, JS::HandleValueArray::empty(), &out); JS::RootedString str(cx, JS::ToString(cx, out)); JS::UniqueChars sc = JS_EncodeStringToUTF8(cx, str);
        printf("engine spidermonkey frames %d load %.1f init %.1f | update ms: mean %.3f median %.3f first10 %.3f f10-60 %.3f f60-300 %.3f last100 %.3f max %.3f | rss %.1f peak %.1f MB | %s\n",
               frames, load_ms, init_ms, s / frames, srt[frames / 2], seg(0, 10), seg(10, 60), seg(60, 300), seg(frames - 100, frames), mx, rssMB("VmRSS:"), rssMB("VmHWM:"), sc.get());
        printf("gc: %d minor collections %.1f ms total (%.2f ms/frame), %d major slices %.1f ms total (%.2f ms/frame), heap %.1f MB\n", g_minor, g_minorMs, g_minorMs / frames, g_slices, g_sliceMs, g_sliceMs / frames, JS_GetGCParameter(cx, JSGC_BYTES) / 1048576.0);
        if (argc > 3) { FILE* f = fopen(argv[3], "w"); for (double v : ft) fprintf(f, "%.4f\n", v); fclose(f); }
        delete vec3Ctor; delete wrapperArr; delete layerProto; vec3Ctor = nullptr; wrapperArr = nullptr;
    }
    JS_DestroyContext(cx); JS_ShutDown(); return rc;
}
