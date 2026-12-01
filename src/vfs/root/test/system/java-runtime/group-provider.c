/* Real linker-emitted NEEDED records and constructor source replacement. */
#include <fcntl.h>
#include <stdio.h>
#include <unistd.h>
#include "group-paths.h"
static void group_event(char value) {
    char path[256];
    if (!group_test_path(path, sizeof(path), "group-events", 0)) _exit(106);
    int fd = open(path, O_WRONLY | O_CREAT | O_APPEND, 0600);
    if (fd < 0 || write(fd, &value, 1) != 1 || close(fd)) _exit(107);
}
#if defined(GROUP_ALPHA)
int group_alpha_data = 11;
int group_alpha(int n) { return 11 + n; }
int group_alpha_anchor(void) { return 1; }
__attribute__((constructor)) static void initialize(void) {
    char marker[256], replacement[256], target[256];
    if (!group_test_path(marker, sizeof(marker), "group-replace", 0) ||
        !group_test_path(replacement, sizeof(replacement), "group-replacement.so.wasm", 0) ||
        !group_test_path(target, sizeof(target), "group-beta.so.wasm", 1)) _exit(106);
    int fd = open(marker, O_RDONLY);
    if (fd >= 0) {
        close(fd);
        if (rename(replacement, target)) group_event('!');
    }
    group_event('A');
}
#elif defined(GROUP_BETA) || defined(GROUP_REPLACEMENT)
#ifdef GROUP_BETA
#define GROUP_VALUE 22
#define GROUP_EVENT 'B'
#else
#define GROUP_VALUE 77
#define GROUP_EVENT 'b'
#endif
int group_beta_data = GROUP_VALUE;
int group_beta(int n) { return GROUP_VALUE + n; }
int group_beta_anchor(void) { return 1; }
__attribute__((constructor)) static void initialize(void) { group_event(GROUP_EVENT); }
#else
extern int group_alpha_anchor(void)
    __attribute__((import_module("group-alpha"), import_name("group_alpha_anchor")));
#ifdef GROUP_FAILURE
extern int group_missing_anchor(void)
    __attribute__((import_module("group-missing"), import_name("group_missing_anchor")));
int group_value(void) { return group_alpha_anchor() + group_missing_anchor(); }
#else
extern int group_alpha_data, group_beta_data, group_alpha(int), group_beta(int);
int group_value(void) { return group_alpha_data + group_beta_data; }
int (*group_alpha_address(void))(int) { return group_alpha; }
int (*group_beta_address(void))(int) { return group_beta; }
#ifdef GROUP_DECLARED
int group_direct(int n) { return group_alpha(n) + group_beta(n); }
#endif
#ifdef GROUP_EXPLICIT
extern int group_beta_anchor(void)
    __attribute__((import_module("group-beta"), import_name("group_beta_anchor")));
int group_anchors(void) { return group_alpha_anchor() + group_beta_anchor(); }
#endif
#endif
__attribute__((constructor)) static void initialize(void) { group_event('C'); }
#endif
