#ifndef WASTE_LOOKUP_GROUP_H
#define WASTE_LOOKUP_GROUP_H
#include "lookup-scope.h"
#include "group-paths.h"
#include <fcntl.h>
enum { LOOKUP_GROUP_WORDS = 50 };
typedef int (*group_function_type)(int);
static group_function_type group_pointer(void *handle, const char *name) {
    group_function_type (*get)(void) = (group_function_type (*)(void))dlsym(handle, name);
    return get ? get() : 0;
}
static int group_indirect(void *handle, const char *name) {
    group_function_type function = group_pointer(handle, name);
    return function ? function(3) : 0;
}
static int group_data(void *handle, const char *name) {
    int *value = (int *)dlsym(handle, name);
    return value ? *value : 0;
}
static int group_events(uint32_t *packed) {
    char path[256]; unsigned char bytes[4] = {0};
    *packed = 0;
    if (!group_test_path(path, sizeof(path), "group-events", 0)) _exit(106);
    int fd = open(path, O_RDONLY);
    if (fd < 0) return 0;
    ssize_t count = read(fd, bytes, sizeof(bytes)); close(fd);
    if (count > 0)
        for (unsigned i = 0; i < (unsigned)count; i++) *packed |= (uint32_t)bytes[i] << (8 * i);
    return (int)count;
}
static void *group_open(const char *name, int library) {
    char path[256];
    if (!group_test_path(path, sizeof(path), name, library)) _exit(106);
    return dlopen(path, RTLD_NOW | RTLD_LOCAL);
}
static int group_remove(const char *name) {
    char path[256];
    if (!group_test_path(path, sizeof(path), name, 0)) _exit(106);
    return unlink(path);
}
static void lookup_group_observe(uint32_t *rows) {
    unsigned used = 0; uint32_t packed = 0;
#define GROUP(value) scope_emit(rows, &used, (uint32_t)(value), LOOKUP_GROUP_WORDS)
    group_remove("group-events");
    void *handle = group_open("group-declared.so.wasm", 0);
    GROUP(handle != 0); GROUP(scope_call(handle, "group_value"));
    group_function_type direct = (group_function_type)dlsym(handle, "group_direct");
    GROUP(direct ? direct(3) : 0);
    group_function_type pointer = group_pointer(handle, "group_alpha_address");
    GROUP(pointer && (void *)pointer == dlsym(handle, "group_alpha"));
    GROUP(group_indirect(handle, "group_alpha_address"));
    GROUP(group_data(handle, "group_alpha_data")); GROUP(group_data(handle, "group_beta_data"));
    GROUP(group_events(&packed)); GROUP(packed);
    GROUP(dlsym(RTLD_DEFAULT, "group_alpha_data") == 0);
    void *alpha = group_open("group-alpha.so.wasm", 1);
    GROUP(alpha != 0); GROUP(dlclose(alpha)); GROUP(scope_call(handle, "group_value")); GROUP(dlclose(handle));
    GROUP(dlsym(alpha, "group_alpha_data") == 0);
    alpha = group_open("group-alpha.so.wasm", 1);
    GROUP(alpha != 0); GROUP(group_events(&packed)); GROUP(dlclose(alpha));

    group_remove("group-events"); (void)dlerror();
    handle = group_open("group-failure.so.wasm", 0);
    GROUP(handle == 0); GROUP(dlerror() != 0); if (handle) dlclose(handle);
    GROUP(group_events(&packed)); GROUP(packed);
    alpha = group_open("group-alpha.so.wasm", 1);
    GROUP(alpha != 0); GROUP(group_events(&packed)); GROUP(packed); GROUP(dlclose(alpha));
    for (unsigned i = 0; i < 2; i++) {
        group_remove("group-events"); (void)dlerror();
        handle = group_open(i ? "group-empty-needed.so.wasm" : "group-nul-needed.so.wasm", 0);
        GROUP(handle == 0); GROUP(dlerror() != 0); GROUP(group_events(&packed)); GROUP(packed);
        if (handle) dlclose(handle);
    }

    group_remove("group-events");
    char marker[256];
    if (!group_test_path(marker, sizeof(marker), "group-replace", 0)) _exit(106);
    int fd = open(marker, O_WRONLY | O_CREAT | O_TRUNC, 0600);
    GROUP(fd >= 0); if (fd >= 0) close(fd);
    handle = group_open("group-explicit.so.wasm", 0);
    GROUP(handle != 0); GROUP(scope_call(handle, "group_value"));
    GROUP(group_indirect(handle, "group_beta_address"));
    GROUP(group_events(&packed)); GROUP(packed); GROUP(dlclose(handle));
    GROUP(group_remove("group-replace"));
    void *beta = group_open("group-beta.so.wasm", 1);
    GROUP(beta != 0); GROUP(group_data(beta, "group_beta_data")); GROUP(scope_call(beta, "group_beta_anchor"));
    GROUP(group_events(&packed)); GROUP(packed); GROUP(dlclose(beta));
    GROUP(group_remove("group-events")); GROUP(dlsym(beta, "group_beta_data") == 0);
    if (used != LOOKUP_GROUP_WORDS) _exit(105);
#undef GROUP
}
#endif
