/* Shared-object teardown ABI: drain compiler C/C++ registrations while the
 * engine still owns this DSO's code, table entries and dependency references.
 * Ordinary guest calls preserve this continuation when a destructor waits. */
extern char __dso_handle __attribute__((visibility("hidden")));
__attribute__((import_module("libc"), import_name("__cxa_finalize")))
extern void __waste_dso_finalize(void *);
__attribute__((import_module("libc"), import_name("__waste_dso_atexit")))
extern int __waste_dso_register(void (*)(void), void *);

/* LLVM identifies a DSO by its data base. Keep a data allocation even when
 * the user's object contains only functions, so zero is never a shared ID. */
static volatile unsigned char dso_identity;

/* Resolve ordinary atexit calls locally before shared-import rewriting. The
 * hidden binding cannot interpose on the process provider's atexit. */
__attribute__((visibility("hidden")))
int atexit(void (*callback)(void)) {
  return __waste_dso_register(callback, &__dso_handle);
}

__attribute__((visibility("default")))
void __wasm_call_dtors(void) {
  dso_identity = 0;
  __waste_dso_finalize(&__dso_handle);
}
