#ifndef JAVA_CALLBACK_PIN_PROBE_H
#define JAVA_CALLBACK_PIN_PROBE_H
#include <stdint.h>
#include <pthread.h>
#include <waste/wait.h>
#include <unistd.h>
#include <errno.h>
/* Private versioned kernel ABI under test; no public pthread key API is
 * enabled merely by retaining the callback's module lifetime. */
#ifdef __cplusplus
extern "C" {
#endif
int callback_retain(uint32_t) __attribute__((import_module("waste_kernel"),import_name("callback_retain_v1")));
int callback_release(uint32_t) __attribute__((import_module("waste_kernel"),import_name("callback_release_v1")));
int callback_scope_enter(void) __attribute__((import_module("waste_kernel"),import_name("mutation_enter_v1")));
int callback_scope_leave(void) __attribute__((import_module("waste_kernel"),import_name("mutation_leave_v1")));
#ifdef __cplusplus
}
#endif
static void callback_await(uint32_t *word){
    while(!__atomic_load_n(word,__ATOMIC_ACQUIRE))waste_wait_word(word,0,WASTE_WAIT_CLOCK_NONE,0);
}
static void callback_wake(uint32_t *word){__atomic_store_n(word,1,__ATOMIC_RELEASE);waste_wake_word(word,1);}
#endif
