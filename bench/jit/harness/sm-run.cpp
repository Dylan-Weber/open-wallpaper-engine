// Minimal SpiderMonkey "shell": sm-run [--no-ion] [--no-baseline] script.js. console.log prints.
#include <jsapi.h>
#include <js/CompilationAndEvaluation.h>
#include <js/Initialization.h>
#include <js/SourceText.h>
#include <js/Conversions.h>
#include <js/Exception.h>
#include <js/Warnings.h>
#include <js/CompileOptions.h>
#include <js/ContextOptions.h>
#include <js/RealmOptions.h>
#include <js/GlobalObject.h>
#include <js/PropertyAndElement.h>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <sstream>
#include <string>

static bool Log(JSContext* cx, unsigned argc, JS::Value* vp) {
    JS::CallArgs args = JS::CallArgsFromVp(argc, vp);
    for (unsigned i = 0; i < args.length(); i++) {
        JS::RootedString s(cx, JS::ToString(cx, args[i]));
        if (!s) return false;
        JS::UniqueChars c = JS_EncodeStringToUTF8(cx, s);
        if (!c) return false;
        printf(i ? " %s" : "%s", c.get());
    }
    printf("\n");
    args.rval().setUndefined();
    return true;
}

static const JSClassOps globalOps = {nullptr, nullptr, nullptr, nullptr, nullptr, nullptr, nullptr, nullptr, nullptr, JS_GlobalObjectTraceHook};
static const JSClass globalClass = {"global", JSCLASS_GLOBAL_FLAGS, &globalOps};

int main(int argc, char** argv) {
    bool ion = true, baseline = true;
    const char* path = nullptr;
    for (int i = 1; i < argc; i++) {
        if (!strcmp(argv[i], "--no-ion")) ion = false;
        else if (!strcmp(argv[i], "--no-baseline")) baseline = false;
        else path = argv[i];
    }
    if (!path) return 2;
    std::ifstream f(path); std::stringstream ss; ss << f.rdbuf(); std::string src = ss.str();
    if (!JS_Init()) return 3;
    JSContext* cx = JS_NewContext(JS::DefaultHeapMaxBytes);
    if (!cx || !JS::InitSelfHostedCode(cx)) return 3;
    JS_SetGlobalJitCompilerOption(cx, JSJITCOMPILER_ION_ENABLE, ion);
    JS_SetGlobalJitCompilerOption(cx, JSJITCOMPILER_BASELINE_ENABLE, baseline);
    JS_SetGlobalJitCompilerOption(cx, JSJITCOMPILER_BASELINE_INTERPRETER_ENABLE, baseline);
    int rc = 0;
    {
        JS::RealmOptions opts;
        JS::RootedObject global(cx, JS_NewGlobalObject(cx, &globalClass, nullptr, JS::FireOnNewGlobalHook, opts));
        JSAutoRealm ar(cx, global);
        if (!JS::InitRealmStandardClasses(cx)) return 5;
        JS::RootedObject console(cx, JS_NewPlainObject(cx));
        JS_DefineFunction(cx, console, "log", Log, 0, 0);
        JS::RootedValue cv(cx, JS::ObjectValue(*console));
        JS_SetProperty(cx, global, "console", cv);
        JS::CompileOptions co(cx);
        co.setFileAndLine(path, 1);
        JS::SourceText<mozilla::Utf8Unit> st;
        if (!st.init(cx, src.c_str(), src.size(), JS::SourceOwnership::Borrowed)) return 4;
        JS::RootedValue rv(cx);
        if (!JS::Evaluate(cx, co, st, &rv)) {
            JS::ExceptionStack es(cx);
            if (JS::StealPendingExceptionStack(cx, &es)) {
                JS::ErrorReportBuilder rep(cx);
                if (rep.init(cx, es, JS::ErrorReportBuilder::WithSideEffects)) JS::PrintError(stderr, rep, false);
            }
            rc = 1;
        }
    }
    JS_DestroyContext(cx);
    JS_ShutDown();
    return rc;
}
