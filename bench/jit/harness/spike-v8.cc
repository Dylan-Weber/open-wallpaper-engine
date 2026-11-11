// V8 embedding spike: one isolate/context, an ES module (TLA), a native class with accessors + aligned-pointer opaque
// data, 10k host calls per frame paced at 60 fps, microtask pump, uncaught-exception report, deep recursion.
#include <libplatform/libplatform.h>
#include <v8.h>
#include <algorithm>
#include <chrono>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <memory>
#include <sstream>
#include <thread>
#include <vector>

using Clock = std::chrono::steady_clock;
static double nowMs() { return std::chrono::duration<double, std::milli>(Clock::now().time_since_epoch()).count(); }
static double rssMB() { std::ifstream f("/proc/self/status"); std::string l; while (std::getline(f, l)) if (!l.compare(0, 6, "VmRSS:")) return atof(l.c_str() + 6) / 1024; return 0; }

struct Layer { double x = 0, y = 0; long gets = 0, sets = 0; };

static void GetX(const v8::FunctionCallbackInfo<v8::Value>& a) {
    auto* l = static_cast<Layer*>(a.This()->GetAlignedPointerFromInternalField(0)); l->gets++; a.GetReturnValue().Set(l->x);
}
static void SetX(const v8::FunctionCallbackInfo<v8::Value>& a) {
    auto* l = static_cast<Layer*>(a.This()->GetAlignedPointerFromInternalField(0)); l->sets++;
    l->x = a[0]->NumberValue(a.GetIsolate()->GetCurrentContext()).FromMaybe(0);
}
static void Log(const v8::FunctionCallbackInfo<v8::Value>& a) {
    for (int i = 0; i < a.Length(); i++) { v8::String::Utf8Value s(a.GetIsolate(), a[i]); printf(i ? " %s" : "%s", *s); }
    printf("\n");
}

static v8::Local<v8::Context> MakeContext(v8::Isolate* iso) {
    auto global = v8::ObjectTemplate::New(iso);
    auto console = v8::ObjectTemplate::New(iso);
    console->Set(iso, "log", v8::FunctionTemplate::New(iso, Log));
    global->Set(iso, "console", console);
    auto layerT = v8::FunctionTemplate::New(iso);
    layerT->SetClassName(v8::String::NewFromUtf8Literal(iso, "Layer"));
    layerT->InstanceTemplate()->SetInternalFieldCount(1);
    layerT->InstanceTemplate()->SetAccessorProperty(v8::String::NewFromUtf8Literal(iso, "x"),
        v8::FunctionTemplate::New(iso, GetX), v8::FunctionTemplate::New(iso, SetX));
    global->Set(iso, "Layer", layerT);
    return v8::Context::New(iso, nullptr, global);
}

static std::string slurp(const char* p) { std::ifstream f(p); std::stringstream s; s << f.rdbuf(); return s.str(); }

static void Report(v8::Isolate* iso, v8::TryCatch& tc, const char* what) {
    auto ctx = iso->GetCurrentContext();
    v8::String::Utf8Value e(iso, tc.Exception());
    auto m = tc.Message();
    printf("%s: uncaught: %s", what, *e);
    if (!m.IsEmpty()) printf(" (line %d)", m->GetLineNumber(ctx).FromMaybe(-1));
    v8::Local<v8::Value> st;
    if (tc.StackTrace(ctx).ToLocal(&st)) { v8::String::Utf8Value s(iso, st); printf("\n  stack: %.120s", *s); }
    printf("\n");
}

int main(int argc, char** argv) {
    bool jitless = false; const char* path = "spike.mjs";
    for (int i = 1; i < argc; i++) { if (!strcmp(argv[i], "--jitless")) jitless = true; else if (!strncmp(argv[i], "--stack-size", 12)) v8::V8::SetFlagsFromString(argv[i]); else path = argv[i]; }
    if (jitless) v8::V8::SetFlagsFromString("--jitless");
    double t0 = nowMs(), rss0 = rssMB();
    auto platform = v8::platform::NewDefaultPlatform();
    v8::V8::InitializePlatform(platform.get());
    v8::V8::Initialize();
    v8::Isolate::CreateParams cp;
    cp.array_buffer_allocator = v8::ArrayBuffer::Allocator::NewDefaultAllocator();
    v8::Isolate* iso = v8::Isolate::New(cp);
    { v8::Isolate::Scope is(iso); v8::HandleScope hs(iso);
      auto ctx = MakeContext(iso); v8::Context::Scope cs(ctx);
      double tinit = nowMs() - t0;
      // module
      std::string src = slurp(path);
      v8::ScriptOrigin origin(v8::String::NewFromUtf8Literal(iso, "spike.mjs"), 0, 0, false, -1, v8::Local<v8::Value>(), false, false, true);
      v8::ScriptCompiler::Source source(v8::String::NewFromUtf8(iso, src.c_str()).ToLocalChecked(), origin);
      v8::TryCatch tc(iso);
      v8::Local<v8::Module> mod;
      if (!v8::ScriptCompiler::CompileModule(iso, &source).ToLocal(&mod)) { Report(iso, tc, "compile"); return 1; }
      if (!mod->InstantiateModule(ctx, [](v8::Local<v8::Context>, v8::Local<v8::String>, v8::Local<v8::FixedArray>, v8::Local<v8::Module>) { return v8::MaybeLocal<v8::Module>(); }).FromMaybe(false)) { Report(iso, tc, "instantiate"); return 1; }
      v8::Local<v8::Value> ev;
      if (!mod->Evaluate(ctx).ToLocal(&ev)) { Report(iso, tc, "evaluate"); return 1; }
      auto prom = ev.As<v8::Promise>();
      printf("module evaluate: promise state before pump = %d (0 pending,1 fulfilled)\n", (int)prom->State());
      iso->PerformMicrotaskCheckpoint();
      printf("after microtask pump: state=%d pumped=%s\n", (int)prom->State(),
             [&] { v8::String::Utf8Value s(iso, ctx->Global()->Get(ctx, v8::String::NewFromUtf8Literal(iso, "pumped")).ToLocalChecked()); return std::string(*s); }().c_str());
      printf("init %.1f ms, rss before %.1f MB after %.1f MB\n", tinit, rss0, rssMB());
      // native object
      Layer layer;
      auto layerCtor = ctx->Global()->Get(ctx, v8::String::NewFromUtf8Literal(iso, "Layer")).ToLocalChecked().As<v8::Function>();
      auto obj = layerCtor->NewInstance(ctx).ToLocalChecked();
      obj->SetAlignedPointerInInternalField(0, &layer);
      auto frame = ctx->Global()->Get(ctx, v8::String::NewFromUtf8Literal(iso, "frame")).ToLocalChecked().As<v8::Function>();
      v8::Local<v8::Value> args[2] = {obj, v8::Number::New(iso, 10000)};
      // 300 frames paced at 60 fps (the first 5 s), then 600 unpaced
      std::vector<double> paced, fast; double next = nowMs();
      for (int f = 0; f < 300; f++) {
          next += 1000.0 / 60; double a = nowMs();
          frame->Call(ctx, ctx->Global(), 2, args).ToLocalChecked();
          paced.push_back(nowMs() - a);
          double w = next - nowMs(); if (w > 0) std::this_thread::sleep_for(std::chrono::microseconds((long)(w * 1000)));
      }
      for (int f = 0; f < 600; f++) { double a = nowMs(); frame->Call(ctx, ctx->Global(), 2, args).ToLocalChecked(); fast.push_back(nowMs() - a); }
      auto mean = [](std::vector<double> v, size_t b, size_t e) { double s = 0; for (size_t i = b; i < e; i++) s += v[i]; return s / (e - b); };
      printf("paced frames: first10 %.3f ms, 10-60 %.3f, last100 %.3f, max %.3f ms, frames >4 ms: %ld\n", mean(paced, 0, 10), mean(paced, 10, 60), mean(paced, 200, 300),
             *std::max_element(paced.begin(), paced.end()), (long)std::count_if(paced.begin(), paced.end(), [](double d) { return d > 4; }));
      printf("unpaced steady: %.3f ms per 10k host calls (%.1f ns/call); gets=%ld sets=%ld x=%.1f\n", mean(fast, 0, 600), mean(fast, 0, 600) * 1e6 / 10000, layer.gets, layer.sets, layer.x);
      // exceptions
      { v8::TryCatch t(iso); v8::Local<v8::Script> s; auto code = v8::String::NewFromUtf8Literal(iso, "function boom(){ throw new Error('boom'); }\nboom();");
        if (v8::Script::Compile(ctx, code).ToLocal(&s)) s->Run(ctx); if (t.HasCaught()) Report(iso, t, "script"); }
      // recursion
      auto rec = ctx->Global()->Get(ctx, v8::String::NewFromUtf8Literal(iso, "rec")).ToLocalChecked().As<v8::Function>();
      for (int depth : {1000, 5000, 10000, 100000}) { v8::TryCatch t(iso); v8::Local<v8::Value> a[1] = {v8::Number::New(iso, depth)};
          v8::Local<v8::Value> r; if (rec->Call(ctx, ctx->Global(), 1, a).ToLocal(&r)) printf("recursion %d: ok\n", depth); else { v8::String::Utf8Value e(iso, t.Exception()); printf("recursion %d: %s\n", depth, *e); } }
      { v8::TryCatch t(iso); auto inf = ctx->Global()->Get(ctx, v8::String::NewFromUtf8Literal(iso, "inf")).ToLocalChecked().As<v8::Function>();
        if (inf->Call(ctx, ctx->Global(), 0, nullptr).IsEmpty()) { v8::String::Utf8Value e(iso, t.Exception()); printf("infinite recursion: caught %s\n", *e); } }
      // memory per context
      double r1 = rssMB(); const int N = 20;
      for (int i = 0; i < N; i++) { auto c = MakeContext(iso); v8::Context::Scope c2(c);
          v8::Local<v8::Script> s; v8::Script::Compile(c, v8::String::NewFromUtf8Literal(iso, "var a=[];for(let i=0;i<10;i++)a.push({i});")).ToLocalChecked()->Run(c); (void)s; }
      printf("memory: %.2f MB per extra context (N=%d, no GC), peak rss %.1f MB\n", (rssMB() - r1) / N, N, rssMB());
    }
    iso->Dispose(); v8::V8::Dispose(); v8::V8::DisposePlatform();
    return 0;
}
