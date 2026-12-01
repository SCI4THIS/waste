#ifndef JAVA_PTHREAD_CLEANUP_PROBE_H
#define JAVA_PTHREAD_CLEANUP_PROBE_H
#include <pthread.h>
#include <stdint.h>
#include <unistd.h>
#include <waste/wait.h>
typedef struct {
    unsigned sequence, calls, stack_ok, errno_ok, tls_ok;
    unsigned tls_dtors, key_calls, key_cleared, transition_ok, evaluations;
} cleanup_stats;
typedef struct {
    cleanup_stats *stats;
    pthread_key_t *key;
    uint32_t ready, go, done, finish;
    unsigned mode, child;
    int write_fd, read_fd;
} cleanup_payload;
typedef struct {
    unsigned tag;
    cleanup_payload *data;
    volatile uint32_t canary[256];
} cleanup_argument;
static inline void cleanup_await(uint32_t *word) {
    while (!__atomic_load_n(word,__ATOMIC_ACQUIRE)) waste_wait_word(word,0,WASTE_WAIT_CLOCK_NONE,0);
}
static inline void cleanup_notify(uint32_t *word) {
    __atomic_store_n(word,1,__ATOMIC_RELEASE);
    waste_wake_word(word,1);
}
static inline void cleanup_argument_init(cleanup_argument *argument, unsigned tag, cleanup_payload *data) {
    argument->tag=tag; argument->data=data;
    for (unsigned i=0;i<256;i++) argument->canary[i]=0x12340000u+tag*1024u+i;
}
static inline unsigned cleanup_argument_valid(cleanup_argument *argument) {
    unsigned valid=1;
    for (unsigned i=0;i<256;i++) valid &= argument->canary[i]==0x12340000u+argument->tag*1024u+i;
    return valid;
}
#endif
