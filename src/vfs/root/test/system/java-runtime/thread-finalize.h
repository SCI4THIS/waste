#ifndef JAVA_THREAD_FINALIZE_PROBE_H
#define JAVA_THREAD_FINALIZE_PROBE_H
#include <stdint.h>
#include <pthread.h>
#include <unistd.h>
#include <errno.h>
#ifdef __cplusplus
extern "C" {
#endif
/* Private process dispatcher ABI, preceding public pthread key support. */
int thread_set_finalizer(uint32_t) __attribute__((import_module("waste_kernel"),import_name("thread_set_finalizer_v1")));
int finalize_scope_enter(void) __attribute__((import_module("waste_kernel"),import_name("mutation_enter_v1")));
int finalize_scope_leave(void) __attribute__((import_module("waste_kernel"),import_name("mutation_leave_v1")));
#ifdef __cplusplus
}
#endif
#endif
