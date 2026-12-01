#ifndef JAVA_PTHREAD_KEY_PROBE_H
#define JAVA_PTHREAD_KEY_PROBE_H
#include <pthread.h>
#include <stdint.h>
#include <unistd.h>
#include <waste/wait.h>
typedef struct { unsigned calls, cleared, sets, deleted, child_ok, tls_calls, error; } key_stats;
typedef struct {
    pthread_key_t *key;
    key_stats *stats;
    uint32_t *ready, *go;
    unsigned limit, mode;
    int report;
} key_payload;
static inline void key_await(uint32_t *word) {
    while (!__atomic_load_n(word, __ATOMIC_ACQUIRE)) waste_wait_word(word, 0, WASTE_WAIT_CLOCK_NONE, 0);
}
static inline void key_notify(uint32_t *word) {
    __atomic_store_n(word, 1, __ATOMIC_RELEASE);
    waste_wake_word(word, 1);
}
#endif
