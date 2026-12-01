/* Compile the same PIC definitions for guest and native loader references. */
#if defined(RELOC_BREADTH)
extern int scope_top_anchor(void)
    __attribute__((import_module("lookup-scope-top"), import_name("scope_top_anchor")));
extern int scope_reloc_data, scope_breadth(void);
int reloc_dependency(void) { return scope_top_anchor(); }
int reloc_read(void) { return scope_reloc_data; }
int reloc_breadth_call(void) {
    int (*volatile function)(void) = scope_breadth;
    return function();
}
#elif defined(RELOC_PROVIDER) || defined(RELOC_ROGUE)
#ifdef RELOC_PROVIDER
#define RELOC_VALUE 20
#else
#define RELOC_VALUE 90
int reloc_rogue_only = 99;
int reloc_rogue_function(int n) { return 99 + n; }
#endif
int reloc_data = RELOC_VALUE;
int reloc_function(int n) { return RELOC_VALUE + n; }
int reloc_anchor(void) { return 1; }
#else
extern int reloc_anchor(void)
    __attribute__((import_module("reloc-provider"), import_name("reloc_anchor")));
int reloc_dependency(void) { return reloc_anchor(); }
#ifdef RELOC_BAD_DATA
extern int reloc_rogue_only;
int reloc_read(void) { return reloc_rogue_only; }
#elif defined(RELOC_BAD_FUNCTION)
extern int reloc_rogue_function(int);
int (*reloc_address(void))(int) { return reloc_rogue_function; }
#elif defined(RELOC_CONSUMER)
extern int reloc_data, reloc_root_data;
extern int reloc_function(int), reloc_root_function(int);
/* Wasm Clang defaults definitions to hidden visibility. Explicit default
 * visibility makes this a real interposable GOT reference in both targets. */
__attribute__((visibility("default"))) int reloc_self_data = 30;
int reloc_read(void) { return reloc_data; }
int *reloc_data_address(void) { return &reloc_data; }
int (*reloc_address(void))(int) { return reloc_function; }
#ifndef RELOC_MINIMAL
int reloc_root_read(void) { return reloc_root_data; }
int (*reloc_root_address(void))(int) { return reloc_root_function; }
int reloc_self_read(void) { return reloc_self_data; }
int *reloc_self_address(void) { return &reloc_self_data; }
#endif
#else
#error Select a relocation fixture role
#endif
#endif
