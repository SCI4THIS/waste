/* Compile this source as C in the executable and C++ in its DSO. */
#include <stdint.h>
#include "tls-template.h"

#ifdef __cplusplus
#define LOCAL thread_local
#define ALIGN(n) alignas(n)
#else
#define LOCAL _Thread_local
#define ALIGN(n) _Alignas(n)
#endif

static LOCAL unsigned scalar = 17;
static LOCAL unsigned zero;
static LOCAL uint64_t wide = UINT64_C(0x0123456789abcdef);
ALIGN(64) static LOCAL unsigned aligned = 0x13579bdf;

void java_tls_observe(unsigned *out) {
    out[0] = scalar;
    out[1] = zero;
    out[2] = (unsigned)wide;
    out[3] = (unsigned)(wide >> 32);
    out[4] = aligned;
    out[5] = (unsigned)((uintptr_t)&aligned & 63);
    out[6] = (unsigned)(uintptr_t)&scalar;
    out[7] = (unsigned)(uintptr_t)&zero;
    out[8] = (unsigned)(uintptr_t)&wide;
    out[9] = (unsigned)(uintptr_t)&aligned;
}

void java_tls_seed(unsigned amount) {
    scalar += amount;
    zero = amount;
    wide += amount;
    aligned += amount;
}

unsigned java_tls_size(void) { return __builtin_wasm_tls_size(); }
unsigned java_tls_align(void) { return __builtin_wasm_tls_align(); }
void *java_tls_base(void) { return __builtin_wasm_tls_base(); }
