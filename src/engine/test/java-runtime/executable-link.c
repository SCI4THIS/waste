#include <stdint.h>
#include <unistd.h>

extern int forward_fn(int value);
typedef int (*forward_call)(int);

static forward_call volatile saved_function = forward_fn;

#ifdef FORWARD_STARTUP
extern int forward_observe(void);
extern int forward_constructed(void);
extern forward_call forward_address(void);
int forward_data = 82;
#else
extern int executable_data;
#endif

static int observe(void) {
    uint32_t observations[] = {
#ifdef FORWARD_STARTUP
        (uint32_t)forward_observe(),
        (uint32_t)forward_constructed(),
        forward_address() == saved_function,
#else
        (uint32_t)executable_data,
#endif
        (uint32_t)forward_fn(3),
        (uint32_t)saved_function(3),
        saved_function == forward_fn
    };
    return write(STDOUT_FILENO, observations, sizeof(observations)) != sizeof(observations);
}

#ifdef __wasm__
void _start(void) {
    if (observe()) __builtin_trap();
}
#else
int main(void) {
    return observe();
}
#endif
