#include <dlfcn.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>

int main(int argc, char **argv) {
    if (argc != 3 || setenv("WASTE_GROUP_TEST_DIR", argv[1], 1)) return 2;
    char path[4096];
    if (!strcmp(argv[2], "replacement")) {
        if (snprintf(path, sizeof(path), "%s/group-replace", argv[1]) >= (int)sizeof(path)) return 2;
        FILE *marker = fopen(path, "w");
        if (!marker || fclose(marker)) return 3;
    }
    if (snprintf(path, sizeof(path), "%s/group-declared.so.wasm", argv[1]) >= (int)sizeof(path)) return 2;
    void *group = dlopen(path, RTLD_NOW | RTLD_LOCAL);
    if (!group) { fprintf(stderr, "%s\n", dlerror()); return 4; }
    int (*value)(void) = dlsym(group, "group_value");
    int (*direct)(int) = dlsym(group, "group_direct");
    int (*(*address)(void))(int) = dlsym(group, "group_alpha_address");
    int (*alpha)(int) = dlsym(group, "group_alpha");
    if (!value || !direct || !address || !alpha) return 5;
    int initial = value(), called = direct(3), identical = address() == alpha;
    if (snprintf(path, sizeof(path), "%s/group-events", argv[1]) >= (int)sizeof(path)) return 2;
    struct stat events;
    if (stat(path, &events)) return 6;
    long count = (long)events.st_size;
    if (dlclose(group)) return 7;
    if (snprintf(path, sizeof(path), "%s/group-beta.so.wasm", argv[1]) >= (int)sizeof(path)) return 2;
    void *beta = dlopen(path, RTLD_NOW | RTLD_LOCAL);
    if (!beta) return 8;
    int *datum = dlsym(beta, "group_beta_data");
    if (!datum) return 9;
    printf("[%d,%d,%d,%ld,%d]\n", initial, called, identical, count, *datum);
    return dlclose(beta) ? 10 : 0;
}
