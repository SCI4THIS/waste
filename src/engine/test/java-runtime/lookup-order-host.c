/* Native ELF reference for ordering only; each invocation has a fresh namespace.
 * RTLD_DEFAULT lookup may retain providers in the host loader. Guest retirement
 * and fork-isolation assertions therefore stay in the canonical guest WAST. */
#include <dlfcn.h>
#include <stdio.h>
#include <string.h>

static void *open_role(const char *directory, const char *role, int flags) {
    char path[4096];
    int count = snprintf(path, sizeof(path), "%s/lookup-scope-%s.so.wasm", directory, role);
    if (count < 0 || (size_t)count >= sizeof(path)) return NULL;
    return dlopen(path, RTLD_NOW | flags);
}

static int call(void *handle, const char *name, int *value) {
    int (*function)(void) = (int (*)(void))dlsym(handle, name);
    if (!function) return 0;
    *value = function(); return 1;
}

int main(int argc, char **argv) {
    if (argc != 3) return 2;
    void *prior = NULL, *top = NULL;
    if (!strcmp(argv[2], "promotion")) prior = open_role(argv[1], "top", RTLD_LOCAL);
    else if (!strcmp(argv[2], "earlier-left")) prior = open_role(argv[1], "left", RTLD_GLOBAL);
    else if (!strcmp(argv[2], "earlier-right-local")) prior = open_role(argv[1], "right", RTLD_LOCAL);
    else if (!strcmp(argv[2], "earlier-unrelated")) prior = open_role(argv[1], "unrelated", RTLD_GLOBAL);
    else if (strcmp(argv[2], "fresh")) return 2;
    if (strcmp(argv[2], "fresh") && !prior) goto failure;
    top = open_role(argv[1], "top", RTLD_GLOBAL);
    if (!top) goto failure;
    void *main_handle = dlopen(NULL, RTLD_NOW);
    int values[6];
    if (!main_handle || !call(RTLD_DEFAULT, "scope_root_priority", &values[0]) ||
        !call(RTLD_DEFAULT, "scope_breadth", &values[1]) ||
        !call(RTLD_DEFAULT, "scope_tie", &values[2]) ||
        !call(main_handle, "scope_root_priority", &values[3]) ||
        !call(main_handle, "scope_breadth", &values[4])) goto failure;
    int *data = (int *)dlsym(main_handle, "scope_data");
    if (!data) goto failure;
    values[5] = *data;
    printf("[%d,%d,%d,%d,%d,%d]\n", values[0], values[1], values[2], values[3], values[4], values[5]);
    return 0;
failure:
    fprintf(stderr, "native lookup reference failed: %s\n", dlerror());
    return 3;
}
