#include <waste/wait.h>

extern int waste_kernel_wait_word_v1(volatile uint32_t *, uint32_t, int, uint64_t)
  __attribute__((import_module("waste_kernel"), import_name("wait_word_v1")));
extern int waste_kernel_wake_word_v1(volatile uint32_t *, uint32_t)
  __attribute__((import_module("waste_kernel"), import_name("wake_word_v1")));

int waste_wait_word(volatile uint32_t *word, uint32_t expected,
                    int clock, uint64_t deadline) {
    return waste_kernel_wait_word_v1(word, expected, clock, deadline);
}

int waste_wake_word(volatile uint32_t *word, uint32_t count) {
    return waste_kernel_wake_word_v1(word, count);
}
