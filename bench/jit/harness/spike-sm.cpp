// SpiderMonkey embedding spike (libmozjs-140): one context/global, an ES module (TLA), a native class with accessors +
// private pointer, 10k host calls per frame paced at 60 fps, job pump, uncaught-exception report, deep recursion.
#include <jsapi.h>
#include <js/CompilationAndEvaluation.h>
#include <js/CompileOptions.h>
#include <js/Conversions.h>
#include <js/Exception.h>
#include <js/Initialization.h>
#include <js/Modules.h>
#include <js/Promise.h>
#include <js/Object.h>
#include <jsfriendapi.h>
#include <js/PropertyAndElement.h>
#include <js/SourceText.h>
#include <js/Stack.h>
#include <js/Warnings.h>
#include <js/GlobalObject.h>
#include <js/Realm.h>
#include <js/RealmOptions.h>
#include <js/ValueArray.h>
#include <js/experimental/JitInfo.h>
#include <algorithm>
#include <chrono>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <sstream>
#include <thread>
#include <vector>

using Clock = std::chrono::steady_clock;
static double nowMs() { return std::chrono::duration<double, std::milli>(Clock::now().time_since_epoch()).count(); }
static double rssMB() { std::ifstream f("/proc/self/status"); std::string l; while (std::getline(f, l)) if (!l.compare(0, 6, "VmRSS:")) return atof(l.c_str() + 6) / 1024; return 0; }

struct Layer { double x = 0, y = 0; long gets = 0, sets = 0; };
static void LayerFinalize(JS::GCContext*, JSObject*) {}
static const JSClassOps layerOps = {nullptr, nullptr, nullptr, nullptr, nullptr, nullptr, LayerFinalize};
static const JSClass layerClass = {"Layer", JSCLASS_HAS_RESERVED_SLOTS(1) | JSCLASS_BACKGROUND_FINALIZE, &layerOps};

static Layer* thisLayer(JS::CallArgs& a) {
    JSObject* o = a.thisv().isObject() ? &a.thisv().toObject() : nullptr;
    if (!o || JS::GetClass(o) != &layerClass) return nullptr;
    return static_cast<Layer*>(JS::GetReservedSlot(o, 0).toPrivate());
}
static bool GetX(JSContext* cx, unsigned argc, JS::Value* vp) {
    JS::CallArgs a = JS::CallArgsFromVp(argc, vp); Layer* l = thisLayer(a);
    if (!l) { JS_ReportErrorASCII(cx, "not a Layer"); return false; }
    l->gets++; a.rval().setDouble(l->x); return true;
}
static bool SetX(JSContext* cx, unsigned argc, JS::Value* vp) {
    JS::CallArgs a = JS::CallArgsFromVp(argc, vp); Layer* l = thisLayer(a);
    if (!l) { JS_ReportErrorASCII(cx, "not a Layer"); return false; }
    l->sets++; double d; if (!JS::ToNumber(cx, a.get(0), &d)) return false; l->x = d; a.rval().setUndefined(); return true;
}
static bool Log(JSContext* cx, unsigned argc, JS::Value* vp) {
    JS::CallArgs a = JS::CallArgsFromVp(argc, vp);
    for (unsigned i = 0; i < a.length(); i++) { JS::RootedString s(cx, JS::ToString(cx, a[i])); if (!s) return false; JS::UniqueChars c = JS_EncodeStringToUTF8(cx, s); printf(i ? " %s" : "%s", c.get()); }
    printf("\n"); a.rval().setUndefined(); return true;
}
static const JSPropertySpec layerProps[] = {JS_PSGS("x", GetX, SetX, JSPROP_ENUMERATE), JS_PS_END};

static const JSClassOps globalOps = {nullptr, nullptr, nullptr, nullptr, nullptr, nullptr, nullptr, nullptr, nullptr, JS_GlobalObjectTraceHook};
static const JSClass globalClass = {"global", JSCLASS_GLOBAL_FLAGS, &globalOps};

static JSObject* MakeGlobal(JSContext* cx) {
    JS::RealmOptions opts;
    JS::RootedObject g(cx, JS_NewGlobalObject(cx, &globalClass, nullptr, JS::FireOnNewGlobalHook, opts));
    if (!g) return nullptr;
    JSAutoRealm ar(cx, g);
    JS::InitRealmStandardClasses(cx);
    JS::RootedObject console(cx, JS_NewPlainObject(cx));
    JS_DefineFunction(cx, console, "log", Log, 0, 0);
    JS::RootedValue cv(cx, JS::ObjectValue(*console));
    JS_SetProperty(cx, g, "console", cv);
    return g;
}

static void Report(JSContext* cx, const char* what) {
    JS::ExceptionStack es(cx);
    if (JS::StealPendingExceptionStack(cx, &es)) {
        JS::ErrorReportBuilder rep(cx);
        if (rep.init(cx, es, JS::ErrorReportBuilder::WithSideEffects)) { printf("%s: uncaught: ", what); fflush(stdout); JS::PrintError(stdout, rep, false); return; }
    }
    printf("%s: uncaught exception (no report)\n", what);
}
static std::string slurp(const char* p) { std::ifstream f(p); std::stringstream s; s << f.rdbuf(); return s.str(); }

int main(int argc, char** argv) {
    bool jitoff = false; const char* path = "spike.mjs";
    for (int i = 1; i < argc; i++) { if (!strcmp(argv[i], "--no-jit")) jitoff = true; else path = argv[i]; }
    double t0 = nowMs(), rss0 = rssMB();
    if (!JS_Init()) return 3;
    JSContext* cx = JS_NewContext(JS::DefaultHeapMaxBytes);
    if (!cx) return 3;
    js::UseInternalJobQueues(cx);
    if (!JS::InitSelfHostedCode(cx)) return 3;
    if (jitoff) { JS_SetGlobalJitCompilerOption(cx, JSJITCOMPILER_ION_ENABLE, 0); JS_SetGlobalJitCompilerOption(cx, JSJITCOMPILER_BASELINE_ENABLE, 0); }
    JS_SetNativeStackQuota(cx, 8 * 1024 * 1024 - 256 * 1024); // main-thread stack is 8 MB; the default quota is far smaller
    {
        JS::RootedObject global(cx, MakeGlobal(cx));
        JSAutoRealm ar(cx, global);
        double tinit = nowMs() - t0;
        JS::RootedObject proto(cx, JS_InitClass(cx, global, &layerClass, nullptr, "Layer", [](JSContext* cx, unsigned argc, JS::Value* vp) { JS::CallArgs a = JS::CallArgsFromVp(argc, vp); JS::RootedObject o(cx, JS_NewObjectForConstructor(cx, &layerClass, a)); a.rval().setObject(*o); return true; }, 0, layerProps, nullptr, nullptr, nullptr));
        // module
        std::string src = slurp(path);
        JS::CompileOptions co(cx); co.setFileAndLine("spike.mjs", 1);
        JS::SourceText<mozilla::Utf8Unit> st; st.init(cx, src.c_str(), src.size(), JS::SourceOwnership::Borrowed);
        JS::RootedObject mod(cx, JS::CompileModule(cx, co, st));
        if (!mod) { Report(cx, "compile"); return 1; }
        if (!JS::ModuleLink(cx, mod)) { Report(cx, "link"); return 1; }
        JS::RootedValue rv(cx);
        if (!JS::ModuleEvaluate(cx, mod, &rv)) { Report(cx, "evaluate"); return 1; }
        JS::RootedObject prom(cx, &rv.toObject());
        printf("module evaluate: promise state before pump = %d (0 pending,1 fulfilled)\n", (int)JS::GetPromiseState(prom));
        js::RunJobs(cx);
        JS::RootedValue pumped(cx); JS_GetProperty(cx, global, "pumped", &pumped);
        printf("after job pump: state=%d pumped=%s\n", (int)JS::GetPromiseState(prom), pumped.isNumber() ? std::to_string((int)pumped.toNumber()).c_str() : "undefined");
        printf("init %.1f ms, rss before %.1f MB after %.1f MB\n", tinit, rss0, rssMB());
        Layer layer;
        JS::RootedObject obj(cx, JS_NewObjectWithGivenProto(cx, &layerClass, proto));
        JS_SetReservedSlot(obj, 0, JS::PrivateValue(&layer));
        JS::RootedValue frameV(cx); JS_GetProperty(cx, global, "frame", &frameV);
        JS::RootedFunction frame(cx, JS_ValueToFunction(cx, frameV));
        JS::RootedValueArray<2> args(cx); args[0].setObject(*obj); args[1].setInt32(10000);
        std::vector<double> paced, fast; double next = nowMs(); JS::RootedValue out(cx);
        for (int f = 0; f < 300; f++) {
            next += 1000.0 / 60; double a = nowMs();
            if (!JS_CallFunction(cx, global, frame, args, &out)) { Report(cx, "frame"); return 1; }
            paced.push_back(nowMs() - a);
            double w = next - nowMs(); if (w > 0) std::this_thread::sleep_for(std::chrono::microseconds((long)(w * 1000)));
        }
        for (int f = 0; f < 600; f++) { double a = nowMs(); JS_CallFunction(cx, global, frame, args, &out); fast.push_back(nowMs() - a); }
        auto mean = [](std::vector<double>& v, size_t b, size_t e) { double s = 0; for (size_t i = b; i < e; i++) s += v[i]; return s / (e - b); };
        printf("paced frames: first10 %.3f ms, 10-60 %.3f, last100 %.3f, max %.3f ms, frames >4 ms: %ld\n", mean(paced, 0, 10), mean(paced, 10, 60), mean(paced, 200, 300),
               *std::max_element(paced.begin(), paced.end()), (long)std::count_if(paced.begin(), paced.end(), [](double d) { return d > 4; }));
        printf("unpaced steady: %.3f ms per 10k host calls (%.1f ns/call); gets=%ld sets=%ld x=%.1f\n", mean(fast, 0, 600), mean(fast, 0, 600) * 1e6 / 10000, layer.gets, layer.sets, layer.x);
        // exceptions
        { const char* code = "function boom(){ throw new Error('boom'); }\nboom();"; JS::CompileOptions o2(cx); o2.setFileAndLine("boom.js", 1);
          JS::SourceText<mozilla::Utf8Unit> s2; s2.init(cx, code, strlen(code), JS::SourceOwnership::Borrowed);
          JS::RootedValue r2(cx); if (!JS::Evaluate(cx, o2, s2, &r2)) Report(cx, "script"); }
        // recursion
        JS::RootedValue recV(cx); JS_GetProperty(cx, global, "rec", &recV); JS::RootedFunction rec(cx, JS_ValueToFunction(cx, recV));
        for (int depth : {1000, 5000, 10000, 100000}) { JS::RootedValueArray<1> a(cx); a[0].setInt32(depth);
            if (JS_CallFunction(cx, global, rec, a, &out)) printf("recursion %d: ok\n", depth); else { printf("recursion %d: ", depth); Report(cx, "error"); } }
        { JS::RootedValue infV(cx); JS_GetProperty(cx, global, "inf", &infV); JS::RootedFunction inf(cx, JS_ValueToFunction(cx, infV));
          if (!JS_CallFunction(cx, global, inf, JS::HandleValueArray::empty(), &out)) { printf("infinite recursion: caught, "); Report(cx, "error"); } }
        // memory per context (one global/realm each, same context)
        double r1 = rssMB(); const int N = 20;
        for (int i = 0; i < N; i++) { JSObject* g = MakeGlobal(cx); (void)g; }
        printf("memory: %.2f MB per extra global (N=%d, no GC), peak rss %.1f MB\n", (rssMB() - r1) / N, N, rssMB());
    }
    JS_DestroyContext(cx); JS_ShutDown();
    return 0;
}
