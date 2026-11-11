/* Minimal "shell" over the JavaScriptCore GLib API: jsc-run script.js. console.log prints, JSC_* env vars apply. */
#include <jsc/jsc.h>
#include <stdio.h>
#include <string.h>

static void console_log(GPtrArray* args, gpointer ud) {
    for (guint i = 0; i < args->len; i++) {
        char* s = jsc_value_to_string(g_ptr_array_index(args, i));
        printf(i ? " %s" : "%s", s);
        g_free(s);
    }
    printf("\n");
}

int main(int argc, char** argv) {
    gchar* src = NULL; gsize len = 0; GError* err = NULL;
    if (argc < 2 || !g_file_get_contents(argv[argc - 1], &src, &len, &err)) { fprintf(stderr, "usage: jsc-run file.js\n"); return 2; }
    JSCContext* ctx = jsc_context_new();
    JSCValue* console = jsc_value_new_object(ctx, NULL, NULL);
    JSCValue* log = jsc_value_new_function_variadic(ctx, "log", G_CALLBACK(console_log), NULL, NULL, G_TYPE_NONE);
    jsc_value_object_set_property(console, "log", log);
    jsc_context_set_value(ctx, "console", console);
    JSCValue* r = jsc_context_evaluate_with_source_uri(ctx, src, len, argv[argc - 1], 1);
    JSCException* ex = jsc_context_get_exception(ctx);
    if (ex) { fprintf(stderr, "%s\n", jsc_exception_report(ex)); return 1; }
    (void)r;
    return 0;
}
