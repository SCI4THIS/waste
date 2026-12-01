/* Real PIC dependency graph: top -> left/right -> deep/leaf, with a diamond. */
#if defined(SCOPE_TOP) || defined(SCOPE_REENTRANT)
extern int scope_left_anchor(void)
    __attribute__((import_module("lookup-scope-left"), import_name("scope_left_anchor")));
extern int scope_right_anchor(void)
    __attribute__((import_module("lookup-scope-right"), import_name("scope_right_anchor")));
int scope_top_anchor(void) { return scope_left_anchor() + scope_right_anchor(); }
int scope_root_priority(void) { return 100; }
#ifdef SCOPE_REENTRANT
extern void *scope_open(const char *, int)
    __attribute__((import_module("libc"), import_name("dlopen")));
extern void *scope_symbol(void *, const char *)
    __attribute__((import_module("libc"), import_name("dlsym")));
extern int scope_close(void *)
    __attribute__((import_module("libc"), import_name("dlclose")));
int scope_constructor[4];
__attribute__((constructor)) static void promote_self(void) {
#ifdef WASTE_SHARED_MEMORY_V1
    const char *path = "/tmp/lookup-scope-reentrant.so.wasm";
#else
    const char *path = "/tmp/legacy-lookup-scope-reentrant.so.wasm";
#endif
    void *handle = scope_open(path, 258); /* RTLD_NOW | RTLD_GLOBAL */
    scope_constructor[0] = handle != 0;
    if (!handle) return;
    int (*leaf)(void) = (int (*)(void))scope_symbol(0, "scope_leaf_only");
    int *data = (int *)scope_symbol(0, "scope_deep_data");
    scope_constructor[1] = leaf ? leaf() : 0;
    scope_constructor[2] = data ? *data : 0;
    scope_constructor[3] = scope_close(handle);
}
#endif
#elif defined(SCOPE_FAILURE)
extern int scope_left_anchor(void)
    __attribute__((import_module("lookup-scope-left"), import_name("scope_left_anchor")));
extern int scope_missing_anchor(void)
    __attribute__((import_module("lookup-scope-missing"), import_name("scope_missing_anchor")));
int scope_failure(void) { return scope_left_anchor() + scope_missing_anchor(); }
#elif defined(SCOPE_LEFT)
extern int scope_deep_anchor(void)
    __attribute__((import_module("lookup-scope-deep"), import_name("scope_deep_anchor")));
int scope_left_anchor(void) { return scope_deep_anchor(); }
int scope_root_priority(void) { return 101; }
int scope_tie(void) { return 11; }
#elif defined(SCOPE_RIGHT)
extern int scope_leaf_anchor(void)
    __attribute__((import_module("lookup-scope-leaf"), import_name("scope_leaf_anchor")));
int scope_right_anchor(void) { return scope_leaf_anchor(); }
int scope_breadth(void) { return 22; }
int scope_tie(void) { return 22; }
int scope_data = 220;
int scope_reloc_data = 220;
#elif defined(SCOPE_DEEP)
extern int scope_leaf_anchor(void)
    __attribute__((import_module("lookup-scope-leaf"), import_name("scope_leaf_anchor")));
int scope_deep_anchor(void) { return scope_leaf_anchor(); }
int scope_breadth(void) { return 33; }
int scope_transitive(void) { return 33; }
int scope_deep_data = 330;
int scope_reloc_data = 330;
#elif defined(SCOPE_LEAF)
int scope_leaf_anchor(void) { return 44; }
int scope_leaf_only(void) { return 44; }
#elif defined(SCOPE_UNRELATED)
int scope_tie(void) { return 99; }
int scope_unrelated(void) { return 99; }
int scope_data = 990;
#else
#error Select one lookup scope role
#endif
