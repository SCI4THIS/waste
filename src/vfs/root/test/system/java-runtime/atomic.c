/* Actual compiled atomic operations; expectations live in atomic-runtime.wast. */
#include <stdatomic.h>
#include <stdint.h>

_Atomic(uint32_t) java_probe_atomic;
uint32_t java_probe_exchange(uint32_t value) {
    return atomic_exchange_explicit(&java_probe_atomic, value, memory_order_seq_cst);
}
uint32_t java_probe_publish(uint32_t value) {
    atomic_store_explicit(&java_probe_atomic, value, memory_order_release);
    return atomic_load_explicit(&java_probe_atomic, memory_order_acquire);
}

static _Atomic(uint64_t) wide;
static _Atomic(unsigned char) packed;
static uint64_t observations[22];

__attribute__((import_module("env"), import_name("write")))
extern int probe_write(int, const void *, unsigned);

void _start(void) {
    observations[0] = java_probe_exchange(17);
    observations[1] = java_probe_publish(29);
    observations[2] = atomic_fetch_add_explicit(&java_probe_atomic, UINT32_MAX - 27, memory_order_seq_cst);
    observations[3] = atomic_load_explicit(&java_probe_atomic, memory_order_relaxed);
    uint32_t expected = 2;
    observations[4] = atomic_compare_exchange_strong_explicit(&java_probe_atomic,
        &expected, 99, memory_order_acq_rel, memory_order_acquire);
    observations[5] = expected;
    expected = 1;
    observations[6] = atomic_compare_exchange_strong_explicit(&java_probe_atomic,
        &expected, 99, memory_order_seq_cst, memory_order_seq_cst);
    observations[7] = atomic_load_explicit(&java_probe_atomic, memory_order_acquire);
    observations[8] = atomic_exchange_explicit(&wide, UINT64_C(0x123456789abcdef0), memory_order_seq_cst);
    observations[9] = atomic_fetch_xor_explicit(&wide, UINT64_C(0xffff0000ffff0000), memory_order_seq_cst);
    observations[10] = atomic_load_explicit(&wide, memory_order_acquire);
    uint64_t expected_wide = 0;
    observations[11] = atomic_compare_exchange_strong_explicit(&wide,
        &expected_wide, UINT64_MAX, memory_order_seq_cst, memory_order_seq_cst);
    observations[12] = expected_wide;
    observations[13] = atomic_compare_exchange_strong_explicit(&wide,
        &expected_wide, UINT64_MAX, memory_order_seq_cst, memory_order_seq_cst);
    observations[14] = atomic_fetch_add_explicit(&wide, 1, memory_order_relaxed);
    observations[15] = atomic_load_explicit(&wide, memory_order_relaxed);
    atomic_store_explicit(&packed, 255, memory_order_release);
    observations[16] = atomic_fetch_add_explicit(&packed, 3, memory_order_seq_cst);
    observations[17] = atomic_load_explicit(&packed, memory_order_acquire);
    atomic_thread_fence(memory_order_seq_cst);
    observations[18] = (unsigned)__builtin_wasm_memory_atomic_wait32((int *)&java_probe_atomic, 5, 0);
    observations[19] = (unsigned)__builtin_wasm_memory_atomic_wait32((int *)&java_probe_atomic, 99, 0);
    observations[20] = (unsigned)__builtin_wasm_memory_atomic_wait64((long long *)&wide, 0, 0);
    observations[21] = __builtin_wasm_memory_atomic_notify((int *)&java_probe_atomic, 7);
    (void)probe_write(1, observations, sizeof(observations));
}
