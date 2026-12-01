/* Native C interposition reference. Guest stale-handle and fork assertions
 * remain in WAST; they are not inferred from a host's opaque dlopen handles. */
#include <dlfcn.h>
#include <stdio.h>
#include <string.h>
#include "../../../vfs/root/test/system/java-runtime/relocation-root.h"
typedef int (*function_type)(int);
static void *load(const char *directory, const char *name, int flags) {
    char path[4096];
    int length = snprintf(path, sizeof(path), "%s/reloc-%s.so.wasm", directory, name);
    if (length < 0 || (size_t)length >= sizeof(path)) return NULL;
    return dlopen(path, RTLD_NOW | flags);
}
static int call(void *handle, const char *name) {
    int (*f)(void) = (int (*)(void))dlsym(handle, name);
    return f ? f() : 0;
}
static function_type pointer(void *handle, const char *name) {
    function_type (*f)(void) = (function_type (*)(void))dlsym(handle, name);
    return f ? f() : NULL;
}
static int invoke(function_type f) { return f ? f(3) : 0; }
static int *data(void *handle, const char *name) {
    int *(*f)(void) = (int *(*)(void))dlsym(handle, name);
    return f ? f() : NULL;
}
int main(int argc, char **argv) {
    if (argc != 3) return 2;
    int rows[32], count = 0;
#define ROW(value) (rows[count++] = (value))
    int global = !strcmp(argv[2], "global");
    void *rogue = load(argv[1], "rogue", global ? RTLD_GLOBAL : RTLD_LOCAL);
    ROW(rogue != NULL);
    if (!strcmp(argv[2], "breadth")) {
        void *consumer = load(argv[1], "breadth", RTLD_LOCAL); ROW(consumer != NULL);
        ROW(call(consumer, "reloc_read")); ROW(call(consumer, "reloc_breadth_call"));
        ROW(dlclose(consumer)); ROW(dlclose(rogue));
    } else if (!strcmp(argv[2], "minimal")) {
        void *consumer = load(argv[1], "minimal", RTLD_LOCAL); ROW(consumer != NULL);
        ROW(call(consumer, "reloc_read")); ROW(invoke(pointer(consumer, "reloc_address")));
        ROW(dlclose(consumer)); ROW(dlclose(rogue));
    } else if (!strcmp(argv[2], "missing")) {
        void *provider = load(argv[1], "provider", RTLD_LOCAL); ROW(provider != NULL);
        void *bad = load(argv[1], "bad-data", RTLD_LOCAL);
        ROW(bad == NULL); ROW(dlerror() != NULL);
        bad = load(argv[1], "bad-function", RTLD_LOCAL);
        ROW(bad == NULL); ROW(dlerror() != NULL);
    } else {
        void *consumer = load(argv[1], "consumer", RTLD_LOCAL); ROW(consumer != NULL);
        if (!consumer || !rogue) { fprintf(stderr, "native relocation load: %s\n", dlerror()); return 3; }
        if (!strcmp(argv[2], "local")) {
            void *provider = load(argv[1], "provider", RTLD_LOCAL); ROW(provider != NULL);
            ROW(call(consumer, "reloc_read")); ROW(invoke(pointer(consumer, "reloc_address")));
            ROW(call(consumer, "reloc_root_read")); ROW(invoke(pointer(consumer, "reloc_root_address")));
            ROW(call(consumer, "reloc_self_read"));
            ROW(data(consumer, "reloc_data_address") == dlsym(provider, "reloc_data"));
            ROW((void *)pointer(consumer, "reloc_address") == dlsym(provider, "reloc_function"));
            ROW(data(consumer, "reloc_self_address") == &reloc_self_data);
            ROW(call(consumer, "reloc_dependency"));
        } else if (global) {
            (void)dlerror();
            ROW(dlsym(consumer, "reloc_rogue_only") == NULL); ROW(dlerror() != NULL);
            ROW(dlsym(consumer, "reloc_rogue_function") == NULL); ROW(dlerror() != NULL);
            int *named = dlsym(consumer, "reloc_data"); ROW(named ? *named : 0);
            ROW(invoke((function_type)dlsym(consumer, "reloc_function")));
            ROW(call(consumer, "reloc_read")); ROW(invoke(pointer(consumer, "reloc_address")));
            ROW(data(consumer, "reloc_data_address") == dlsym(rogue, "reloc_data"));
            ROW((void *)pointer(consumer, "reloc_address") == dlsym(rogue, "reloc_function"));
            ROW(dlclose(rogue)); ROW(call(consumer, "reloc_read"));
            ROW(invoke(pointer(consumer, "reloc_address")));
            (void)dlerror();
            ROW(dlsym(consumer, "reloc_rogue_only") == NULL); ROW(dlerror() != NULL);
            ROW(dlsym(consumer, "reloc_rogue_function") == NULL); ROW(dlerror() != NULL);
        } else if (!strcmp(argv[2], "promotion")) {
            ROW(call(consumer, "reloc_read"));
            void *promoted = load(argv[1], "rogue", RTLD_GLOBAL); ROW(promoted == rogue);
            void *later = load(argv[1], "consumer-later", RTLD_LOCAL); ROW(later != NULL);
            ROW(call(consumer, "reloc_read")); ROW(call(later, "reloc_read"));
            ROW(invoke(pointer(consumer, "reloc_address"))); ROW(invoke(pointer(later, "reloc_address")));
        } else return 2;
    }
    putchar('[');
    for (int i = 0; i < count; i++) printf("%s%d", i ? "," : "", rows[i]);
    puts("]"); return 0;
}
