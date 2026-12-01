/* Minimal WASTE application CRT.  The engine owns startup memory and exit;
 * this object only translates that ABI into a normal C main call. */
typedef unsigned int u32;
typedef int i32;

/* Provide real definitions for stdin/stdout/stderr so wasm-ld places them
   at valid data-segment addresses instead of address 0.  _start() fills
   these with waste-libc's FILE pointers before constructors and main(). */
typedef struct WasteFile __waste_crt_FILE;
__waste_crt_FILE *stdin;
__waste_crt_FILE *stdout;
__waste_crt_FILE *stderr;

/* Shared libc accessors; the static fixture profile may resolve them at link time. */
#ifdef WASTE_SHARED_LIBC_IMPORTS
#define WASTE_CRT_LIBC_IMPORT __attribute__((import_module("libc")))
#else
#define WASTE_CRT_LIBC_IMPORT
#endif
extern __waste_crt_FILE *waste_stdin(void) WASTE_CRT_LIBC_IMPORT;
extern __waste_crt_FILE *waste_stdout(void) WASTE_CRT_LIBC_IMPORT;
extern __waste_crt_FILE *waste_stderr(void) WASTE_CRT_LIBC_IMPORT;
#ifdef WASTE_MAIN_TWO_ARGS
typedef i32 (*waste_main_entry)(i32, char **);
#else
typedef i32 (*waste_main_entry)(i32, char **, char **);
#endif

__attribute__((import_module("waste_kernel"), import_name("startup_v1")))
extern i32 waste_kernel_startup_v1(void);
/* Keep a distinct link symbol so clients with raw env declarations can be
   assigned to libc after linking without conflicting import attributes. */
extern _Noreturn void waste_crt_exit(i32 status)
    __attribute__((import_name("exit"))) WASTE_CRT_LIBC_IMPORT;
#undef WASTE_CRT_LIBC_IMPORT

#ifdef WASTE_NOTICE_PACKAGE
#include "../notices/options.h"
#endif

/* Linkers may provide this when constructors are present. */
extern void __wasm_call_ctors(void) __attribute__((weak));

#ifdef WASTE_SHARED_MEMORY_V1
/* A process entry for each secondary C thread. The ordinary typed indirect
 * call resolves routines in either the executable or a loaded guest DSO. */
__attribute__((export_name("__waste_thread_start_v1")))
void *__waste_thread_start_v1(void *(*routine)(void *), void *argument) {
  return routine(argument);
}
#endif

i32 __waste_startup_call(waste_main_entry entry) {
  i32 block;
  if (!entry) return 127;
  block = waste_kernel_startup_v1();
  if (block < 0) return 127;
#ifdef WASTE_NOTICE_PACKAGE
  {
    int status = waste_command_notice(*(i32 *)(u32)block,
                         (char **)(u32)*(u32 *)(u32)(block + 4));
    if (status >= 0) return status;
  }
#endif
#ifdef WASTE_MAIN_TWO_ARGS
  return entry(*(i32 *)(u32)block,
               (char **)(u32)*(u32 *)(u32)(block + 4));
#else
  return entry(*(i32 *)(u32)block,
               (char **)(u32)*(u32 *)(u32)(block + 4),
               (char **)(u32)*(u32 *)(u32)(block + 12));
#endif
}

#ifdef WASTE_MAIN_TWO_ARGS
extern i32 main(i32, char **);
#else
extern i32 main(i32, char **, char **);
#endif

__attribute__((export_name("_start")))
void _start(void) {
  i32 status;
  /* Bind CRT-defined stdin/stdout/stderr to waste-libc's FILE handles.
     This must happen after waste_stdio_init (called by the engine host)
     so the waste-libc handles are already allocated. */
  stdin = waste_stdin();
  stdout = waste_stdout();
  stderr = waste_stderr();
  if (__wasm_call_ctors) __wasm_call_ctors();
  status = __waste_startup_call(main);
  /* libc drains callbacks before flushing: a callback may release a stream
     owned by another thread. A preliminary flush can deadlock before it runs. */
  waste_crt_exit(status);
}
