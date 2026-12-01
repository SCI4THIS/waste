/* Compiler input for the private evaluator/TLS ownership gate. */
#ifdef __cplusplus
#define LOCAL thread_local
#define ALIGN(n) alignas(n)
extern "C" {
#else
#define LOCAL _Thread_local
#define ALIGN(n) _Alignas(n)
#endif

__attribute__((import_module("lifecycle"), import_name("sleep")))
extern void pause_thread(unsigned long long);
ALIGN(64) static LOCAL volatile unsigned value = 17;
static LOCAL volatile unsigned zero;
static unsigned calls;

unsigned java_tls_work(unsigned seed) {
    volatile unsigned local[2] = {seed + 1, seed + 2};
    value += seed;
    zero = seed;
    pause_thread(1000);
    calls++;
    return value + zero + local[0] + local[1];
}

unsigned java_tls_calls(void) { return calls; }
#ifdef __cplusplus
}
#endif
