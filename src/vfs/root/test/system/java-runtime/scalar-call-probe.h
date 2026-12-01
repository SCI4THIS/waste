#ifndef JAVA_SCALAR_PROBE_H
#define JAVA_SCALAR_PROBE_H
#include <stdint.h>
#include <pthread.h>
#include <waste/scalar-call.h>
#include <waste/wait.h>
#include <unistd.h>
typedef struct {
    uint32_t words[4], values[2];
    waste_scalar_argument arguments[2];
    waste_scalar_request request;
    uint32_t target, result;
    int status, use_ffi;
} scalar_probe;
static inline void scalar_ready(uint32_t *word) {
    __atomic_store_n(word,1,__ATOMIC_RELEASE);waste_wake_word(word,1);
}
static inline void scalar_wait(uint32_t *word) {
    while(!__atomic_load_n(word,__ATOMIC_ACQUIRE))waste_wait_word(word,0,WASTE_WAIT_CLOCK_NONE,0);
}
#endif
