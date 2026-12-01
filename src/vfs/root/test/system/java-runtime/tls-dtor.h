#ifndef JAVA_TLS_DTOR_PROBE_H
#define JAVA_TLS_DTOR_PROBE_H
#include <pthread.h>
#include <stdint.h>
#include <unistd.h>
#include <waste/wait.h>
typedef struct {
    unsigned sequence, calls, errno_ok, tls_ok, self_ok, key_calls, child_ok;
} tls_stats;
typedef struct {
    tls_stats *stats;
    pthread_key_t *key;
    uint32_t *ready, *go;
    unsigned mode, marker, child;
    int report, read_report;
    pthread_t tid;
} tls_payload;
static inline void tls_await(uint32_t *word) {
    while (!__atomic_load_n(word, __ATOMIC_ACQUIRE)) waste_wait_word(word, 0, WASTE_WAIT_CLOCK_NONE, 0);
}
static inline void tls_notify(uint32_t *word) {
    __atomic_store_n(word, 1, __ATOMIC_RELEASE);
    waste_wake_word(word, 1);
}
#endif
