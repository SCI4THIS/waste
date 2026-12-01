#ifndef WASTE_LOOKUP_RELOCATION_H
#define WASTE_LOOKUP_RELOCATION_H
#include "lookup-scope.h"
#include "relocation-root.h"

enum { LOOKUP_RELOCATION_WORDS = 103 };
typedef int (*reloc_function_type)(int);
static reloc_function_type reloc_pointer(void *handle, const char *name) {
    reloc_function_type (*get)(void) = (reloc_function_type (*)(void))dlsym(handle, name);
    return get ? get() : 0;
}
static int *reloc_data_pointer(void *handle, const char *name) {
    int *(*get)(void) = (int *(*)(void))dlsym(handle, name);
    return get ? get() : 0;
}
static int reloc_invoke(reloc_function_type function) { return function ? function(3) : 0; }
static void lookup_relocation_observe(uint32_t *rows) {
    unsigned used = 0;
#define RELOC(value) scope_emit(rows, &used, (uint32_t)(value), LOOKUP_RELOCATION_WORDS)
#ifdef WASTE_SHARED_MEMORY_V1
#define RELOC_TMP "/tmp/reloc-"
#define RELOC_LIBDIR "/usr/lib/waste/shared-v1/"
#else
#define RELOC_TMP "/tmp/legacy-reloc-"
#define RELOC_LIBDIR "/usr/lib/"
#endif
    void *rogue = dlopen(RELOC_TMP "rogue.so.wasm", RTLD_NOW | RTLD_LOCAL);
    void *consumer = dlopen(RELOC_TMP "minimal.so.wasm", RTLD_NOW | RTLD_LOCAL);
    RELOC(rogue != 0); RELOC(consumer != 0);
    RELOC(scope_call(consumer, "reloc_read"));
    RELOC(reloc_invoke(reloc_pointer(consumer, "reloc_address")));
    RELOC(dlclose(consumer)); RELOC(dlclose(rogue));
    rogue = dlopen(RELOC_TMP "rogue.so.wasm", RTLD_NOW | RTLD_LOCAL);
    consumer = dlopen(RELOC_TMP "consumer.so.wasm", RTLD_NOW | RTLD_LOCAL);
    void *provider = dlopen(RELOC_LIBDIR "reloc-provider.so.wasm", RTLD_NOW | RTLD_LOCAL);
    RELOC(rogue != 0); RELOC(consumer != 0); RELOC(provider != 0);
    if (!rogue || !consumer || !provider) return;
    RELOC(scope_call(consumer, "reloc_read"));
    RELOC(reloc_invoke(reloc_pointer(consumer, "reloc_address")));
    RELOC(scope_call(consumer, "reloc_root_read"));
    RELOC(reloc_invoke(reloc_pointer(consumer, "reloc_root_address")));
    RELOC(scope_call(consumer, "reloc_self_read"));
    RELOC(reloc_data_pointer(consumer, "reloc_data_address") == (int *)dlsym(provider, "reloc_data"));
    RELOC((void *)reloc_pointer(consumer, "reloc_address") == dlsym(provider, "reloc_function"));
    RELOC(reloc_data_pointer(consumer, "reloc_self_address") == &reloc_self_data);
    RELOC(scope_call(consumer, "reloc_dependency"));

    int fd[2]; int pipe_status = pipe(fd); RELOC(pipe_status);
    if (pipe_status) return;
    pid_t pid = fork();
    if (pid < 0) _exit(102);
    if (!pid) {
        close(fd[0]); uint32_t child[8];
        int *data = (int *)dlsym(provider, "reloc_data");
        if (!data) _exit(104);
        *data = 77; reloc_root_data = 701;
        child[0] = (uint32_t)scope_call(consumer, "reloc_read");
        child[1] = (uint32_t)scope_call(consumer, "reloc_root_read");
        child[2] = (uint32_t)reloc_invoke(reloc_pointer(consumer, "reloc_address"));
        child[3] = (uint32_t)dlclose(provider);
        child[4] = (uint32_t)scope_call(consumer, "reloc_read");
        child[5] = (uint32_t)dlclose(consumer);
        child[6] = dlsym(provider, "reloc_data") == 0;
        child[7] = (uint32_t)dlclose(rogue);
        if (write(fd[1], child, sizeof(child)) != (ssize_t)sizeof(child)) _exit(103);
        close(fd[1]); _exit(0);
    }
    close(fd[1]); uint32_t child[8] = {0};
    RELOC(scope_read_exact(fd[0], child, sizeof(child))); close(fd[0]);
    int status = -1; RELOC(waitpid(pid, &status, 0) == pid); RELOC(status);
    for (unsigned i = 0; i < 8; i++) RELOC(child[i]);
    RELOC(scope_call(consumer, "reloc_read")); RELOC(reloc_root_data);
    RELOC(dlclose(provider));
    RELOC(scope_call(consumer, "reloc_read"));
    RELOC(dlclose(consumer)); RELOC(dlsym(provider, "reloc_data") == 0);
    RELOC(dlclose(rogue));

    rogue = dlopen(RELOC_TMP "rogue.so.wasm", RTLD_NOW | RTLD_GLOBAL);
    consumer = dlopen(RELOC_TMP "consumer.so.wasm", RTLD_NOW | RTLD_LOCAL);
    RELOC(rogue != 0); RELOC(consumer != 0);
    (void)dlerror();
    RELOC(dlsym(consumer, "reloc_rogue_only") == 0); RELOC(dlerror() != 0);
    RELOC(dlsym(consumer, "reloc_rogue_function") == 0); RELOC(dlerror() != 0);
    int *named_data = (int *)dlsym(consumer, "reloc_data");
    RELOC(named_data ? *named_data : 0);
    RELOC(reloc_invoke((reloc_function_type)dlsym(consumer, "reloc_function")));
    RELOC(scope_call(consumer, "reloc_read"));
    RELOC(reloc_invoke(reloc_pointer(consumer, "reloc_address")));
    RELOC(reloc_data_pointer(consumer, "reloc_data_address") == (int *)dlsym(rogue, "reloc_data"));
    RELOC((void *)reloc_pointer(consumer, "reloc_address") == dlsym(rogue, "reloc_function"));
    RELOC(dlclose(rogue)); RELOC(scope_call(consumer, "reloc_read"));
    RELOC(reloc_invoke(reloc_pointer(consumer, "reloc_address")));
    (void)dlerror();
    RELOC(dlsym(consumer, "reloc_rogue_only") == 0); RELOC(dlerror() != 0);
    RELOC(dlsym(consumer, "reloc_rogue_function") == 0); RELOC(dlerror() != 0);
    int lease_pipe = pipe(fd); RELOC(lease_pipe);
    if (lease_pipe) return;
    pid = fork();
    if (pid < 0) _exit(102);
    if (!pid) {
        close(fd[0]); uint32_t lease_child[8];
        (void)dlerror();
        lease_child[0] = dlsym(consumer, "reloc_rogue_only") == 0;
        lease_child[1] = dlerror() != 0;
        int *child_named = (int *)dlsym(consumer, "reloc_data");
        if (!child_named) _exit(104);
        *child_named = 77; lease_child[2] = (uint32_t)*child_named;
        lease_child[3] = (uint32_t)scope_call(consumer, "reloc_read");
        lease_child[4] = (uint32_t)reloc_invoke(reloc_pointer(consumer, "reloc_address"));
        lease_child[5] = (uint32_t)dlclose(consumer);
        lease_child[6] = dlsym(RTLD_DEFAULT, "reloc_data") == 0;
        lease_child[7] = dlsym(RTLD_DEFAULT, "reloc_rogue_only") == 0;
        if (write(fd[1], lease_child, sizeof(lease_child)) != (ssize_t)sizeof(lease_child)) _exit(103);
        close(fd[1]); _exit(0);
    }
    close(fd[1]); uint32_t lease_child[8] = {0};
    RELOC(scope_read_exact(fd[0], lease_child, sizeof(lease_child))); close(fd[0]);
    status = -1; RELOC(waitpid(pid, &status, 0) == pid); RELOC(status);
    for (unsigned i = 0; i < 8; i++) RELOC(lease_child[i]);
    RELOC(named_data ? *named_data : 0); RELOC(scope_call(consumer, "reloc_read"));
    RELOC(dlclose(consumer)); RELOC(dlsym(RTLD_DEFAULT, "reloc_data") == 0);

    rogue = dlopen(RELOC_TMP "rogue.so.wasm", RTLD_NOW | RTLD_LOCAL);
    provider = dlopen(RELOC_LIBDIR "reloc-provider.so.wasm", RTLD_NOW | RTLD_LOCAL);
    RELOC(rogue != 0); RELOC(provider != 0);
    void *bad = dlopen(RELOC_TMP "bad-data.so.wasm", RTLD_NOW | RTLD_LOCAL);
    RELOC(bad == 0); RELOC(dlerror() != 0); if (bad) dlclose(bad);
    bad = dlopen(RELOC_TMP "bad-function.so.wasm", RTLD_NOW | RTLD_LOCAL);
    RELOC(bad == 0); RELOC(dlerror() != 0); if (bad) dlclose(bad);
    RELOC(dlclose(provider)); RELOC(dlsym(provider, "reloc_data") == 0);
    RELOC(dlclose(rogue));

    rogue = dlopen(RELOC_TMP "rogue.so.wasm", RTLD_NOW | RTLD_LOCAL);
    consumer = dlopen(RELOC_TMP "consumer.so.wasm", RTLD_NOW | RTLD_LOCAL);
    RELOC(rogue != 0); RELOC(consumer != 0);
    RELOC(scope_call(consumer, "reloc_read"));
    void *promoted = dlopen(RELOC_TMP "rogue.so.wasm", RTLD_NOW | RTLD_GLOBAL);
    RELOC(promoted == rogue);
    void *later = dlopen(RELOC_TMP "consumer-later.so.wasm", RTLD_NOW | RTLD_LOCAL);
    RELOC(later != 0);
    RELOC(scope_call(consumer, "reloc_read")); RELOC(scope_call(later, "reloc_read"));
    RELOC(reloc_invoke(reloc_pointer(consumer, "reloc_address")));
    RELOC(reloc_invoke(reloc_pointer(later, "reloc_address")));
    RELOC(dlclose(promoted)); RELOC(dlclose(rogue));
    RELOC(scope_call(later, "reloc_read")); RELOC(dlclose(later));
    RELOC(scope_call(consumer, "reloc_read")); RELOC(dlclose(consumer));
    RELOC(dlsym(RTLD_DEFAULT, "reloc_data") == 0);
    rogue = dlopen(RELOC_TMP "rogue.so.wasm", RTLD_NOW | RTLD_LOCAL);
    consumer = dlopen(RELOC_TMP "breadth.so.wasm", RTLD_NOW | RTLD_LOCAL);
    RELOC(rogue != 0); RELOC(consumer != 0);
    RELOC(scope_call(consumer, "reloc_read")); RELOC(scope_call(consumer, "reloc_breadth_call"));
    RELOC(dlclose(consumer)); RELOC(dlclose(rogue));
    if (used != LOOKUP_RELOCATION_WORDS) _exit(105);
#undef RELOC_TMP
#undef RELOC_LIBDIR
#undef RELOC
}
#endif
