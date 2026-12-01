extern void cycle_note(unsigned member, int value);

#if defined(CYCLE_B)
extern int cycle_a_data;
extern int cycle_a_value(void);
int cycle_b_data = 7;
int cycle_b_value(void) { return cycle_a_value() + cycle_b_data; }
#else
int cycle_a_data = 17;
int cycle_a_value(void) { return cycle_a_data; }
#endif

#if defined(CYCLE_A) || defined(CYCLE_B)
static int constructed;

#ifdef CYCLE_A
extern int cycle_b_data;
extern int cycle_b_value(void);
int cycle_a_observe(void) { return cycle_b_value() + 1; }
int cycle_a_constructed(void) { return constructed; }
__attribute__((constructor)) static void initialize(void) {
    constructed = cycle_b_value() + cycle_b_data;
}
#else
int cycle_b_constructed(void) { return constructed; }
__attribute__((constructor)) static void initialize(void) {
    constructed = cycle_a_value() + cycle_a_data;
}
#endif

#ifdef __wasm__
void __wasm_call_dtors(void)
#else
__attribute__((destructor)) static void finish(void)
#endif
{
#ifdef CYCLE_A
    cycle_note(0, cycle_b_value());
#else
    cycle_note(1, cycle_a_value());
#endif
}
#endif
