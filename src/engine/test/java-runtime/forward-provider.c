#if defined(FORWARD_LEAF)
extern int forward_data;
extern int forward_fn(int);

typedef int (*forward_call)(int);
static int during_constructor;

forward_call forward_address(void) {
    return forward_fn;
}

int forward_observe(void) {
    forward_call volatile indirect = forward_address();
    int result = forward_data + forward_fn(3) + indirect(3);
#ifdef FORWARD_STARTUP
    extern int descendant_marker(void);
    result += descendant_marker();
#endif
    return result;
}

__attribute__((constructor)) static void observe_constructor(void) {
    during_constructor = forward_observe();
}

int forward_constructed(void) {
    return during_constructor;
}
#elif defined(FORWARD_SIBLING)
int executable_data = 82;
int forward_fn(int value) { return value + 10; }
#elif defined(FORWARD_DESCENDANT)
int forward_data = 92;
int forward_fn(int value) { return value + 50; }
int descendant_marker(void) { return 1; }
#elif defined(FORWARD_ROGUE)
int forward_fn(int value) { return value + 90; }
#elif defined(FORWARD_ROOT)
extern int forward_observe(void);
extern int forward_fn(int);
int forward_data = 82;
int forward_root(void) { return forward_observe() + forward_fn(0); }
#endif
