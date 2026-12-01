#ifndef WASTE_LOOKUP_SCOPE_FIXTURE_H
#define WASTE_LOOKUP_SCOPE_FIXTURE_H

/* Public observations shared by the actual Zero C++ and legacy C callers.
 * Expected values belong entirely to their canonical WAST files. */
#include <dlfcn.h>
#include <errno.h>
#include <stdint.h>
#include <string.h>
#include <sys/wait.h>
#include <unistd.h>

enum { LOOKUP_SCOPE_WORDS = 72, LOOKUP_PROMOTION_WORDS = 80, LOOKUP_ORDER_WORDS = 64 };
#ifdef WASTE_SHARED_MEMORY_V1
#define SCOPE_LIBDIR "/usr/lib/waste/shared-v1/"
#define SCOPE_TMPPREFIX "/tmp/lookup-scope-"
#else
#define SCOPE_LIBDIR "/usr/lib/"
#define SCOPE_TMPPREFIX "/tmp/legacy-lookup-scope-"
#endif
typedef int (*scope_function)(void);
static int scope_call(void *handle, const char *name) {
    scope_function function = (scope_function)dlsym(handle, name);
    return function ? function() : 0;
}
static int scope_read_exact(int fd, void *buffer, size_t length) {
    unsigned char *to = (unsigned char *)buffer;
    while (length) {
        ssize_t count = read(fd, to, length);
        if (count < 0 && errno == EINTR) continue;
        if (count <= 0 || (size_t)count > length) return -1;
        to += count; length -= (size_t)count;
    }
    return 0;
}
static void scope_emit(uint32_t *rows, unsigned *used, uint32_t value, unsigned capacity) {
    if (*used == capacity) _exit(101);
    rows[(*used)++] = value;
}
static void lookup_scope_order(uint32_t *rows) {
    unsigned used = 0;
    uint32_t fork_rows[16] = {0};
#define ORDER(value) scope_emit(rows, &used, (uint32_t)(value), LOOKUP_ORDER_WORDS)
    void *top = dlopen(SCOPE_TMPPREFIX "top.so.wasm", RTLD_NOW | RTLD_GLOBAL);
    ORDER(top != 0);
    if (!top) return;
    ORDER(scope_call(RTLD_DEFAULT, "scope_root_priority"));
    ORDER(scope_call(RTLD_DEFAULT, "scope_breadth"));
    ORDER(scope_call(RTLD_DEFAULT, "scope_tie"));
    ORDER(dlclose(top)); ORDER(dlsym(RTLD_DEFAULT, "scope_root_priority") == 0);

    top = dlopen(SCOPE_TMPPREFIX "top.so.wasm", RTLD_NOW | RTLD_LOCAL);
    ORDER(top != 0); ORDER(dlsym(RTLD_DEFAULT, "scope_root_priority") == 0);
    void *global = dlopen(SCOPE_TMPPREFIX "top.so.wasm", RTLD_NOW | RTLD_GLOBAL);
    ORDER(global == top);
    ORDER(scope_call(RTLD_DEFAULT, "scope_root_priority"));
    ORDER(scope_call(RTLD_DEFAULT, "scope_breadth"));
    ORDER(scope_call(RTLD_DEFAULT, "scope_tie"));
    void *main_handle = dlopen(0, RTLD_NOW);
    ORDER(main_handle != 0);
    ORDER(scope_call(main_handle, "scope_root_priority"));
    ORDER(scope_call(main_handle, "scope_breadth"));
    ORDER(dlclose(main_handle)); ORDER(dlclose(global)); ORDER(dlclose(top));

    void *left = dlopen(SCOPE_LIBDIR "lookup-scope-left.so.wasm", RTLD_NOW | RTLD_GLOBAL);
    top = dlopen(SCOPE_TMPPREFIX "top.so.wasm", RTLD_NOW | RTLD_GLOBAL);
    ORDER(left != 0); ORDER(top != 0);
    if (!left || !top) return;
    ORDER(scope_call(RTLD_DEFAULT, "scope_root_priority"));
    ORDER(scope_call(RTLD_DEFAULT, "scope_breadth"));
    ORDER(scope_call(RTLD_DEFAULT, "scope_tie"));
    int fd[2];
    fork_rows[0] = (uint32_t)pipe(fd);
    if (fork_rows[0]) return;
    pid_t pid = fork();
    if (pid < 0) _exit(102);
    if (!pid) {
        close(fd[0]);
        uint32_t child[12];
        child[0] = (uint32_t)scope_call(RTLD_DEFAULT, "scope_root_priority");
        child[1] = (uint32_t)scope_call(RTLD_DEFAULT, "scope_breadth");
        child[2] = (uint32_t)dlclose(left);
        child[3] = (uint32_t)scope_call(RTLD_DEFAULT, "scope_root_priority");
        child[4] = (uint32_t)dlclose(top);
        child[5] = dlsym(RTLD_DEFAULT, "scope_root_priority") == 0;
        top = dlopen(SCOPE_TMPPREFIX "top.so.wasm", RTLD_NOW | RTLD_GLOBAL);
        child[6] = top != 0;
        child[7] = (uint32_t)scope_call(RTLD_DEFAULT, "scope_root_priority");
        child[8] = (uint32_t)scope_call(RTLD_DEFAULT, "scope_breadth");
        child[9] = (uint32_t)scope_call(RTLD_DEFAULT, "scope_tie");
        child[10] = (uint32_t)dlclose(top);
        child[11] = dlsym(RTLD_DEFAULT, "scope_root_priority") == 0;
        if (write(fd[1], child, sizeof(child)) != (ssize_t)sizeof(child)) _exit(103);
        close(fd[1]); _exit(0);
    }
    close(fd[1]);
    fork_rows[1] = (uint32_t)scope_read_exact(fd[0], fork_rows + 4, 12 * sizeof(*fork_rows));
    close(fd[0]);
    int status = -1;
    fork_rows[2] = waitpid(pid, &status, 0) == pid; fork_rows[3] = (uint32_t)status;
    ORDER(dlclose(top)); ORDER(scope_call(RTLD_DEFAULT, "scope_root_priority"));
    ORDER(dlclose(left));

    void *right = dlopen(SCOPE_LIBDIR "lookup-scope-right.so.wasm", RTLD_NOW | RTLD_LOCAL);
    top = dlopen(SCOPE_TMPPREFIX "top.so.wasm", RTLD_NOW | RTLD_GLOBAL);
    ORDER(right != 0); ORDER(top != 0);
    ORDER(scope_call(RTLD_DEFAULT, "scope_root_priority"));
    ORDER(scope_call(RTLD_DEFAULT, "scope_breadth"));
    ORDER(scope_call(RTLD_DEFAULT, "scope_tie"));
    ORDER(dlclose(top)); ORDER(scope_call(RTLD_DEFAULT, "scope_breadth"));
    ORDER(dlclose(right)); ORDER(dlsym(RTLD_DEFAULT, "scope_leaf_only") == 0);

    void *unrelated = dlopen(SCOPE_TMPPREFIX "unrelated.so.wasm", RTLD_NOW | RTLD_GLOBAL);
    top = dlopen(SCOPE_TMPPREFIX "top.so.wasm", RTLD_NOW | RTLD_GLOBAL);
    ORDER(unrelated != 0); ORDER(top != 0);
    ORDER(scope_call(RTLD_DEFAULT, "scope_tie"));
    int *data = (int *)dlsym(RTLD_DEFAULT, "scope_data"); ORDER(data ? *data : 0);
    ORDER(scope_call(RTLD_DEFAULT, "scope_root_priority"));
    ORDER(scope_call(RTLD_DEFAULT, "scope_breadth"));
    ORDER(dlclose(top)); ORDER(scope_call(RTLD_DEFAULT, "scope_tie")); ORDER(dlclose(unrelated));
    ORDER(dlsym(RTLD_DEFAULT, "scope_root_priority") == 0);
    top = dlopen(SCOPE_TMPPREFIX "top.so.wasm", RTLD_NOW | RTLD_LOCAL);
    ORDER(top != 0); ORDER(dlsym(RTLD_DEFAULT, "scope_root_priority") == 0); ORDER(dlclose(top));
    for (unsigned i = 0; i < 16; i++) ORDER(fork_rows[i]);
    if (used != LOOKUP_ORDER_WORDS) _exit(104);
#undef ORDER
}
static void lookup_scope_observe(uint32_t *rows) {
    unsigned used = 0;
#define SCOPE_EMIT(value) scope_emit(rows, &used, (uint32_t)(value), LOOKUP_SCOPE_WORDS)
    (void)dlerror();
    void *unrelated = dlopen(SCOPE_TMPPREFIX "unrelated.so.wasm", RTLD_NOW | RTLD_GLOBAL);
    void *top = dlopen(SCOPE_TMPPREFIX "top.so.wasm", RTLD_NOW | RTLD_LOCAL);
    SCOPE_EMIT(unrelated != 0); SCOPE_EMIT(top != 0);
    if (!unrelated || !top) return;
    SCOPE_EMIT(scope_call(top, "scope_root_priority"));
    SCOPE_EMIT(scope_call(top, "scope_top_anchor"));
    SCOPE_EMIT(scope_call(top, "scope_tie"));
    SCOPE_EMIT(scope_call(top, "scope_breadth"));
    SCOPE_EMIT(scope_call(top, "scope_transitive"));
    SCOPE_EMIT(scope_call(top, "scope_leaf_only"));
    SCOPE_EMIT(scope_call(RTLD_DEFAULT, "scope_tie"));
    SCOPE_EMIT(dlsym(top, "scope_unrelated") == 0);
    SCOPE_EMIT(dlerror() != 0); SCOPE_EMIT(dlerror() == 0);
    SCOPE_EMIT(dlsym(top, "scope_absent") == 0); SCOPE_EMIT(dlerror() != 0);
    int *data = (int *)dlsym(top, "scope_data");
    int *deep_data = (int *)dlsym(top, "scope_deep_data");
    SCOPE_EMIT(data != 0); SCOPE_EMIT(data ? *data : 0);
    int *unrelated_data = (int *)dlsym(unrelated, "scope_data");
    SCOPE_EMIT(unrelated_data ? *unrelated_data : 0);
    SCOPE_EMIT(deep_data ? *deep_data : 0);
    void *right = dlopen(SCOPE_LIBDIR "lookup-scope-right.so.wasm", RTLD_NOW | RTLD_LOCAL);
    void *deep = dlopen(SCOPE_LIBDIR "lookup-scope-deep.so.wasm", RTLD_NOW | RTLD_LOCAL);
    SCOPE_EMIT(right != 0); SCOPE_EMIT(deep != 0);
    SCOPE_EMIT(dlsym(top, "scope_breadth") == dlsym(right, "scope_breadth"));
    SCOPE_EMIT(dlsym(top, "scope_transitive") == dlsym(deep, "scope_transitive"));
    SCOPE_EMIT(dlsym(top, "scope_leaf_only") == dlsym(deep, "scope_leaf_only"));
    SCOPE_EMIT(dlsym(top, "scope_data") == dlsym(right, "scope_data"));
    SCOPE_EMIT(dlsym(RTLD_DEFAULT, "scope_leaf_only") == 0); SCOPE_EMIT(dlerror() != 0);
    if (!data || !deep_data || !right || !deep) return;
    *data = 221; *deep_data = 331;
    SCOPE_EMIT(*data); SCOPE_EMIT(*deep_data);
    int fd[2];
    int pipe_result = pipe(fd);
    SCOPE_EMIT(pipe_result);
    if (pipe_result) return;
    pid_t pid = fork();
    if (pid < 0) _exit(102);
    if (!pid) {
        close(fd[0]);
        uint32_t child[12];
        child[0] = dlsym(top, "scope_breadth") == dlsym(right, "scope_breadth");
        child[1] = (uint32_t)scope_call(top, "scope_breadth");
        child[2] = (uint32_t)*data; child[3] = (uint32_t)*deep_data;
        *data = 777; *deep_data = 888;
        child[4] = (uint32_t)dlclose(top);
        child[5] = (uint32_t)scope_call(deep, "scope_leaf_only");
        child[6] = (uint32_t)dlclose(right); child[7] = (uint32_t)dlclose(deep);
        child[8] = dlsym(top, "scope_breadth") == 0; child[9] = dlerror() != 0;
        child[10] = dlsym(RTLD_DEFAULT, "scope_leaf_only") == 0; child[11] = dlerror() != 0;
        if (write(fd[1], child, sizeof(child)) != (ssize_t)sizeof(child)) _exit(103);
        close(fd[1]); _exit(0);
    }
    close(fd[1]);
    uint32_t child[12] = {0};
    SCOPE_EMIT(scope_read_exact(fd[0], child, sizeof(child))); close(fd[0]);
    int status = -1;
    SCOPE_EMIT(waitpid(pid, &status, 0) == pid); SCOPE_EMIT(status);
    SCOPE_EMIT(*data); SCOPE_EMIT(*deep_data);
    for (unsigned i = 0; i < 12; i++) SCOPE_EMIT(child[i]);
    SCOPE_EMIT(dlclose(top));
    SCOPE_EMIT(dlsym(top, "scope_breadth") == 0); SCOPE_EMIT(dlerror() != 0);
    SCOPE_EMIT(scope_call(right, "scope_breadth"));
    SCOPE_EMIT(scope_call(deep, "scope_transitive"));
    SCOPE_EMIT(scope_call(right, "scope_leaf_only"));
    SCOPE_EMIT(dlclose(right));
    SCOPE_EMIT(scope_call(deep, "scope_leaf_only"));
    SCOPE_EMIT(dlclose(deep));
    SCOPE_EMIT(dlsym(deep, "scope_transitive") == 0); SCOPE_EMIT(dlerror() != 0);
    SCOPE_EMIT(scope_call(RTLD_DEFAULT, "scope_tie"));
    SCOPE_EMIT(dlclose(unrelated));
    SCOPE_EMIT(dlsym(RTLD_DEFAULT, "scope_tie") == 0); SCOPE_EMIT(dlerror() != 0);
    top = dlopen(SCOPE_TMPPREFIX "top.so.wasm", RTLD_NOW | RTLD_LOCAL);
    SCOPE_EMIT(top != 0);
    if (!top) return;
    SCOPE_EMIT(scope_call(top, "scope_root_priority"));
    SCOPE_EMIT(scope_call(top, "scope_breadth"));
    SCOPE_EMIT(scope_call(top, "scope_transitive"));
    data = (int *)dlsym(top, "scope_data"); deep_data = (int *)dlsym(top, "scope_deep_data");
    SCOPE_EMIT(data ? *data : 0); SCOPE_EMIT(deep_data ? *deep_data : 0);
    SCOPE_EMIT(scope_call(top, "scope_leaf_only"));
    SCOPE_EMIT(dlclose(top));
    SCOPE_EMIT(dlsym(RTLD_DEFAULT, "scope_leaf_only") == 0); SCOPE_EMIT(dlerror() != 0);
    errno = 73; (void)dlsym(RTLD_DEFAULT, "atoi"); SCOPE_EMIT(errno);
#undef SCOPE_EMIT
}

static void lookup_scope_promotion(uint32_t *rows) {
    unsigned used = 0;
#define PROMO(value) scope_emit(rows, &used, (uint32_t)(value), LOOKUP_PROMOTION_WORDS)
    void *top = dlopen(SCOPE_TMPPREFIX "top.so.wasm", RTLD_NOW | RTLD_LOCAL);
    PROMO(top != 0);
    if (!top) return;
    PROMO(scope_call(top, "scope_transitive"));
    PROMO(dlsym(RTLD_DEFAULT, "scope_leaf_only") == 0); PROMO(dlerror() != 0);
    int fd[2]; int pipe_result = pipe(fd); PROMO(pipe_result);
    if (pipe_result) return;
    pid_t pid = fork();
    if (pid < 0) _exit(104);
    if (!pid) {
        close(fd[0]);
        uint32_t child[14];
        void *global = dlopen(SCOPE_TMPPREFIX "top.so.wasm", RTLD_NOW | RTLD_GLOBAL);
        child[0] = global != 0 && global == top;
        child[1] = (uint32_t)scope_call(RTLD_DEFAULT, "scope_leaf_only");
        child[2] = (uint32_t)scope_call(RTLD_DEFAULT, "scope_transitive");
        child[3] = (uint32_t)dlclose(global);
        child[4] = (uint32_t)scope_call(RTLD_DEFAULT, "scope_leaf_only");
        void *local = dlopen(SCOPE_TMPPREFIX "top.so.wasm", RTLD_NOW | RTLD_LOCAL);
        child[5] = local == top; child[6] = (uint32_t)dlclose(local);
        child[7] = (uint32_t)dlclose(top);
        child[8] = dlsym(RTLD_DEFAULT, "scope_leaf_only") == 0; child[9] = dlerror() != 0;
        local = dlopen(SCOPE_TMPPREFIX "top.so.wasm", RTLD_NOW | RTLD_LOCAL);
        child[10] = local != 0;
        child[11] = dlsym(RTLD_DEFAULT, "scope_leaf_only") == 0;
        (void)dlerror(); child[12] = (uint32_t)dlclose(local); child[13] = dlerror() == 0;
        if (write(fd[1], child, sizeof(child)) != (ssize_t)sizeof(child)) _exit(105);
        close(fd[1]); _exit(0);
    }
    close(fd[1]); uint32_t child[14] = {0};
    PROMO(scope_read_exact(fd[0], child, sizeof(child))); close(fd[0]);
    int status = -1; PROMO(waitpid(pid, &status, 0) == pid); PROMO(status);
    PROMO(dlsym(RTLD_DEFAULT, "scope_leaf_only") == 0); PROMO(dlerror() != 0);
    for (unsigned i = 0; i < 14; i++) PROMO(child[i]);
    void *global = dlopen(SCOPE_TMPPREFIX "top.so.wasm", RTLD_NOW | RTLD_GLOBAL);
    PROMO(global != 0 && global == top);
    PROMO(dlsym(top, "scope_leaf_only") == dlsym(RTLD_DEFAULT, "scope_leaf_only"));
    PROMO(scope_call(RTLD_DEFAULT, "scope_leaf_only"));
    PROMO(scope_call(RTLD_DEFAULT, "scope_transitive"));
    int *data = (int *)dlsym(RTLD_DEFAULT, "scope_deep_data"); PROMO(data ? *data : 0);
    PROMO(dlclose(global)); PROMO(scope_call(RTLD_DEFAULT, "scope_leaf_only"));
    void *local = dlopen(SCOPE_TMPPREFIX "top.so.wasm", RTLD_NOW | RTLD_LOCAL);
    PROMO(local == top); PROMO(dlclose(local)); PROMO(scope_call(RTLD_DEFAULT, "scope_leaf_only"));
    void *deep = dlopen(SCOPE_LIBDIR "lookup-scope-deep.so.wasm", RTLD_NOW | RTLD_LOCAL);
    PROMO(deep != 0); PROMO(dlclose(top));
    PROMO(scope_call(RTLD_DEFAULT, "scope_transitive")); PROMO(scope_call(RTLD_DEFAULT, "scope_leaf_only"));
    PROMO(dlclose(deep));
    PROMO(dlsym(RTLD_DEFAULT, "scope_leaf_only") == 0); PROMO(dlerror() != 0);
    PROMO(dlsym(RTLD_DEFAULT, "scope_transitive") == 0); PROMO(dlerror() != 0);

    top = dlopen(SCOPE_TMPPREFIX "reentrant.so.wasm", RTLD_NOW | RTLD_LOCAL);
    PROMO(top != 0);
    int *constructor = top ? (int *)dlsym(top, "scope_constructor") : 0;
    for (unsigned i = 0; i < 4; i++) PROMO(constructor ? constructor[i] : 0);
    (void)dlerror();
    PROMO(scope_call(RTLD_DEFAULT, "scope_leaf_only")); PROMO(scope_call(RTLD_DEFAULT, "scope_transitive"));
    PROMO(dlclose(top));
    PROMO(dlsym(RTLD_DEFAULT, "scope_leaf_only") == 0); PROMO(dlerror() != 0);

    void *left = dlopen(SCOPE_LIBDIR "lookup-scope-left.so.wasm", RTLD_NOW | RTLD_LOCAL);
    PROMO(left != 0); PROMO(scope_call(left, "scope_left_anchor"));
    PROMO(dlsym(RTLD_DEFAULT, "scope_left_anchor") == 0); PROMO(dlerror() != 0);
    void *bad = dlopen(SCOPE_TMPPREFIX "failure.so.wasm", RTLD_NOW | RTLD_GLOBAL);
    PROMO(bad == 0); PROMO(dlerror() != 0);
    PROMO(dlsym(RTLD_DEFAULT, "scope_left_anchor") == 0); PROMO(dlerror() != 0);
    PROMO(dlsym(RTLD_DEFAULT, "scope_leaf_only") == 0); PROMO(dlerror() != 0);
    PROMO(scope_call(left, "scope_left_anchor")); PROMO(dlclose(left));
    PROMO(dlsym(RTLD_DEFAULT, "scope_leaf_only") == 0); PROMO(dlerror() != 0);

    left = dlopen(SCOPE_LIBDIR "lookup-scope-left.so.wasm", RTLD_NOW | RTLD_LOCAL);
    PROMO(left != 0);
    top = dlopen(SCOPE_TMPPREFIX "top.so.wasm", RTLD_NOW | RTLD_GLOBAL);
    PROMO(top != 0); PROMO(scope_call(RTLD_DEFAULT, "scope_left_anchor"));
    PROMO(scope_call(RTLD_DEFAULT, "scope_transitive")); PROMO(scope_call(RTLD_DEFAULT, "scope_leaf_only"));
    PROMO(dlclose(top)); PROMO(scope_call(RTLD_DEFAULT, "scope_left_anchor"));
    PROMO(scope_call(RTLD_DEFAULT, "scope_leaf_only")); PROMO(dlclose(left));
    PROMO(dlsym(RTLD_DEFAULT, "scope_leaf_only") == 0); PROMO(dlerror() != 0);
    PROMO(dlsym(RTLD_DEFAULT, "scope_left_anchor") == 0); PROMO(dlerror() != 0);
#undef PROMO
}
#undef SCOPE_LIBDIR
#undef SCOPE_TMPPREFIX
#endif
