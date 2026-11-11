// Throwaway V8 host for a real scene script: shim-v8 DIR [frames [timesfile]]. Same model as shim-qjs.c.
#include <libplatform/libplatform.h>
#include <v8.h>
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
static v8::Global<v8::Function> g_vec3; static v8::Global<v8::Array> g_wrappers; static v8::Global<v8::FunctionTemplate> g_layerT;

static Layer* L(const v8::FunctionCallbackInfo<v8::Value>& a) { auto t = a.This(); return t->InternalFieldCount() ? static_cast<Layer*>(t->GetAlignedPointerFromInternalField(0)) : nullptr; }
static v8::Local<v8::Value> vec3(v8::Isolate* iso, const double* v) {
    auto ctx = iso->GetCurrentContext(); v8::Local<v8::Value> args[3] = {v8::Number::New(iso, v[0]), v8::Number::New(iso, v[1]), v8::Number::New(iso, v[2])};
    return g_vec3.Get(iso)->NewInstance(ctx, 3, args).ToLocalChecked();
}
static void readVec3(v8::Isolate* iso, v8::Local<v8::Value> v, double* out) {
    if (!v->IsObject()) return; auto ctx = iso->GetCurrentContext(); auto o = v.As<v8::Object>(); static const char* k[3] = {"x", "y", "z"};
    for (int i = 0; i < 3; i++) out[i] = o->Get(ctx, v8::String::NewFromUtf8(iso, k[i]).ToLocalChecked()).ToLocalChecked()->NumberValue(ctx).FromMaybe(0);
}
#define GET(NAME, F) static void NAME(const v8::FunctionCallbackInfo<v8::Value>& a) { Layer* l = L(a); if (l) a.GetReturnValue().Set(vec3(a.GetIsolate(), l->F)); }
#define SET(NAME, F) static void NAME(const v8::FunctionCallbackInfo<v8::Value>& a) { Layer* l = L(a); if (l && a.Length()) readVec3(a.GetIsolate(), a[0], l->F); }
GET(getO, o) GET(getA, a) GET(getS, s) SET(setO, o) SET(setA, a) SET(setS, s)
static void getName(const v8::FunctionCallbackInfo<v8::Value>& a) { Layer* l = L(a); a.GetReturnValue().Set(v8::String::NewFromUtf8(a.GetIsolate(), (!l || !strcmp(l->name, "-")) ? "" : l->name).ToLocalChecked()); }
static void setNone(const v8::FunctionCallbackInfo<v8::Value>&) {}
static void getChildren(const v8::FunctionCallbackInfo<v8::Value>& a) {
    auto iso = a.GetIsolate(); auto ctx = iso->GetCurrentContext(); Layer* l = L(a); auto arr = v8::Array::New(iso); uint32_t n = 0; auto w = g_wrappers.Get(iso);
    for (int i = 0; l && i < nlayers; i++) if (&layers[i] == l) for (int j = 0; j < nlayers; j++) if (layers[j].parent == i && !layers[j].dead) arr->Set(ctx, n++, w->Get(ctx, j).ToLocalChecked()).Check();
    a.GetReturnValue().Set(arr);
}
static void enumLayers(const v8::FunctionCallbackInfo<v8::Value>& a) {
    auto iso = a.GetIsolate(); auto ctx = iso->GetCurrentContext(); auto arr = v8::Array::New(iso, 0); auto w = g_wrappers.Get(iso); uint32_t n = 0;
    for (int i = 0; i < nlayers; i++) if (!layers[i].dead) arr->Set(ctx, n++, w->Get(ctx, i).ToLocalChecked()).Check();
    a.GetReturnValue().Set(arr);
}
static void createLayer(const v8::FunctionCallbackInfo<v8::Value>& a) {
    auto iso = a.GetIsolate(); auto ctx = iso->GetCurrentContext(); Layer* l = &layers[nlayers]; memset(l, 0, sizeof *l); l->parent = -1;
    v8::String::Utf8Value nm(iso, a[0]); snprintf(l->name, sizeof l->name, "%s", *nm);
    for (int i = 0; i < 3; i++) { double v = 1; if (a.Length() > 1 + i) v = a[1 + i]->NumberValue(ctx).FromMaybe(1); l->s[i] = v; }
    auto o = g_layerT.Get(iso)->InstanceTemplate()->NewInstance(ctx).ToLocalChecked(); o->SetAlignedPointerInInternalField(0, l);
    g_wrappers.Get(iso)->Set(ctx, nlayers++, o).Check(); a.GetReturnValue().Set(o);
}
static void destroyLayer(const v8::FunctionCallbackInfo<v8::Value>& a) {
    if (a.Length() && a[0]->IsObject() && a[0].As<v8::Object>()->InternalFieldCount()) static_cast<Layer*>(a[0].As<v8::Object>()->GetAlignedPointerFromInternalField(0))->dead = 1;
}
static void getParent(const v8::FunctionCallbackInfo<v8::Value>& a) {
    Layer* l = L(a); if (l && l->parent >= 0) { auto iso = a.GetIsolate(); a.GetReturnValue().Set(g_wrappers.Get(iso)->Get(iso->GetCurrentContext(), l->parent).ToLocalChecked()); }
}
static void getFrametime(const v8::FunctionCallbackInfo<v8::Value>& a) { a.GetReturnValue().Set(g_frametime); }
static void getRuntime(const v8::FunctionCallbackInfo<v8::Value>& a) { a.GetReturnValue().Set(g_runtime); }

static void report(v8::Isolate* iso, v8::TryCatch& tc, const char* what) {
    auto ctx = iso->GetCurrentContext(); v8::String::Utf8Value e(iso, tc.Exception()); fprintf(stderr, "%s: %s", what, *e);
    auto m = tc.Message(); if (!m.IsEmpty()) fprintf(stderr, " (line %d)", m->GetLineNumber(ctx).FromMaybe(-1));
    v8::Local<v8::Value> st; if (tc.StackTrace(ctx).ToLocal(&st)) { v8::String::Utf8Value s(iso, st); fprintf(stderr, "\n%.500s", *s); } fprintf(stderr, "\n");
}
static bool evalScript(v8::Isolate* iso, const std::string& src, const char* name) {
    auto ctx = iso->GetCurrentContext(); v8::TryCatch tc(iso); v8::ScriptOrigin origin(v8::String::NewFromUtf8(iso, name).ToLocalChecked());
    v8::Local<v8::Script> s; if (!v8::Script::Compile(ctx, v8::String::NewFromUtf8(iso, src.c_str(), v8::NewStringType::kNormal, src.size()).ToLocalChecked(), &origin).ToLocal(&s) || s->Run(ctx).IsEmpty()) { report(iso, tc, name); return false; }
    return true;
}
static v8::Local<v8::FunctionTemplate> fn(v8::Isolate* iso, v8::FunctionCallback cb) { return v8::FunctionTemplate::New(iso, cb); }

int main(int argc, char** argv) {
    std::string dir = argv[1]; int frames = argc > 2 ? atoi(argv[2]) : 600;
    { std::istringstream in(slurp(dir, "layers.txt")); std::string line;
      while (std::getline(in, line) && nlayers < 2048) { Layer* l = &layers[nlayers++]; sscanf(line.c_str(), "%d\t%95[^\t]\t%lf %lf %lf\t%lf %lf %lf\t%lf %lf %lf", &l->parent, l->name, &l->o[0], &l->o[1], &l->o[2], &l->a[0], &l->a[1], &l->a[2], &l->s[0], &l->s[1], &l->s[2]); } }
    auto platform = v8::platform::NewDefaultPlatform(); v8::V8::InitializePlatform(platform.get()); v8::V8::Initialize();
    v8::Isolate::CreateParams cp; cp.array_buffer_allocator = v8::ArrayBuffer::Allocator::NewDefaultAllocator(); v8::Isolate* iso = v8::Isolate::New(cp);
    int rc = 0;
    { v8::Isolate::Scope is(iso); v8::HandleScope hs(iso);
      auto global = v8::ObjectTemplate::New(iso);
      auto engT = v8::ObjectTemplate::New(iso);
      engT->SetAccessorProperty(v8::String::NewFromUtf8Literal(iso, "frametime"), fn(iso, getFrametime), v8::Local<v8::FunctionTemplate>());
      engT->SetAccessorProperty(v8::String::NewFromUtf8Literal(iso, "runtime"), fn(iso, getRuntime), v8::Local<v8::FunctionTemplate>());
      global->Set(iso, "engine", engT); global->Set(iso, "__enumLayers", fn(iso, enumLayers)); global->Set(iso, "__createLayer", fn(iso, createLayer)); global->Set(iso, "__destroyLayer", fn(iso, destroyLayer));
      auto layerT = v8::FunctionTemplate::New(iso); layerT->InstanceTemplate()->SetInternalFieldCount(1);
      auto it = layerT->InstanceTemplate();
      it->SetAccessorProperty(v8::String::NewFromUtf8Literal(iso, "origin"), fn(iso, getO), fn(iso, setO));
      it->SetAccessorProperty(v8::String::NewFromUtf8Literal(iso, "angles"), fn(iso, getA), fn(iso, setA));
      it->SetAccessorProperty(v8::String::NewFromUtf8Literal(iso, "scale"), fn(iso, getS), fn(iso, setS));
      it->SetAccessorProperty(v8::String::NewFromUtf8Literal(iso, "name"), fn(iso, getName), fn(iso, setNone));
      it->Set(iso, "getChildren", fn(iso, getChildren)); it->Set(iso, "getParent", fn(iso, getParent)); g_layerT.Reset(iso, layerT);
      auto ctx = v8::Context::New(iso, nullptr, global); v8::Context::Scope cs(ctx);
      auto arr = v8::Array::New(iso, nlayers);
      for (int i = 0; i < nlayers; i++) { auto o = layerT->InstanceTemplate()->NewInstance(ctx).ToLocalChecked(); o->SetAlignedPointerInInternalField(0, &layers[i]); arr->Set(ctx, i, o).Check(); }
      g_wrappers.Reset(iso, arr);
      if (!evalScript(iso, slurp(dir, "bootstrap.js"), "bootstrap.js") || !evalScript(iso, slurp(dir, "shim.js"), "shim.js")) return 1;
      g_vec3.Reset(iso, ctx->Global()->Get(ctx, v8::String::NewFromUtf8Literal(iso, "Vec3")).ToLocalChecked().As<v8::Function>());
      double tm = nowMs(); v8::TryCatch tc(iso);
      for (int mi = 0; ; mi++) {
          char mn[32]; snprintf(mn, sizeof mn, "module%d.mjs", mi); if (!std::ifstream(dir + "/" + mn)) break;
          std::string msrc = slurp(dir, mn);
          v8::ScriptOrigin origin(v8::String::NewFromUtf8(iso, mn).ToLocalChecked(), 0, 0, false, -1, v8::Local<v8::Value>(), false, false, true);
          v8::ScriptCompiler::Source source(v8::String::NewFromUtf8(iso, msrc.c_str(), v8::NewStringType::kNormal, msrc.size()).ToLocalChecked(), origin);
          v8::Local<v8::Module> mod; if (!v8::ScriptCompiler::CompileModule(iso, &source).ToLocal(&mod)) { report(iso, tc, "compile"); return 1; }
          if (!mod->InstantiateModule(ctx, [](v8::Local<v8::Context>, v8::Local<v8::String>, v8::Local<v8::FixedArray>, v8::Local<v8::Module>) { return v8::MaybeLocal<v8::Module>(); }).FromMaybe(false)) { report(iso, tc, "instantiate"); return 1; }
          v8::Local<v8::Value> ev; if (!mod->Evaluate(ctx).ToLocal(&ev)) { report(iso, tc, "evaluate"); return 1; }
          iso->PerformMicrotaskCheckpoint(); if (ev->IsPromise() && ev.As<v8::Promise>()->State() == v8::Promise::kRejected) { v8::String::Utf8Value e(iso, ev.As<v8::Promise>()->Result()); fprintf(stderr, "module rejected: %s\n", *e); return 1; }
      }
      double load_ms = nowMs() - tm;
      auto get = [&](const char* n) { return ctx->Global()->Get(ctx, v8::String::NewFromUtf8(iso, n).ToLocalChecked()).ToLocalChecked().As<v8::Function>(); };
      auto init = get("__initAll"), update = get("__updateAll"), summ = get("__summary");
      double ti = nowMs(); if (init->Call(ctx, ctx->Global(), 0, nullptr).IsEmpty()) { report(iso, tc, "init"); return 1; } double init_ms = nowMs() - ti;
      std::vector<double> ft(frames);
      for (int f = 0; f < frames; f++) {
          g_runtime += g_frametime; double a0 = nowMs();
          if (update->Call(ctx, ctx->Global(), 0, nullptr).IsEmpty()) { report(iso, tc, "update"); return 1; }
          iso->PerformMicrotaskCheckpoint(); ft[f] = nowMs() - a0;
      }
      auto seg = [&](int b, int e) { e = std::min(e, frames); double q = 0; for (int i = b; i < e; i++) q += ft[i]; return q / (e - b); };
      double s = 0, mx = 0; for (double v : ft) { s += v; mx = std::max(mx, v); } std::vector<double> srt = ft; std::sort(srt.begin(), srt.end());
      v8::String::Utf8Value sc(iso, summ->Call(ctx, ctx->Global(), 0, nullptr).ToLocalChecked());
      printf("engine v8 frames %d load %.1f init %.1f | update ms: mean %.3f median %.3f first10 %.3f f10-60 %.3f f60-300 %.3f last100 %.3f max %.3f | rss %.1f peak %.1f MB | %s\n",
             frames, load_ms, init_ms, s / frames, srt[frames / 2], seg(0, 10), seg(10, 60), seg(60, 300), seg(frames - 100, frames), mx, rssMB("VmRSS:"), rssMB("VmHWM:"), *sc);
      if (argc > 3) { FILE* f = fopen(argv[3], "w"); for (double v : ft) fprintf(f, "%.4f\n", v); fclose(f); }
      g_vec3.Reset(); g_wrappers.Reset(); g_layerT.Reset();
    }
    iso->Dispose(); v8::V8::Dispose(); v8::V8::DisposePlatform(); return rc;
}
