/* Shared constructor handshake for direct and dependency JNI fixtures. */
#ifndef WASTE_EXTERNAL_JNI_LOADER_H
#define WASTE_EXTERNAL_JNI_LOADER_H
__attribute__((import_module("libc"), import_name("open")))
extern int loader_open(const char *, int, unsigned);
__attribute__((import_module("libc"), import_name("read")))
extern int loader_read(int, void *, unsigned);
__attribute__((import_module("libc"), import_name("write")))
extern int loader_write(int, const void *, unsigned);
__attribute__((import_module("libc"), import_name("close")))
extern int loader_close(int);
static int constructor_runs, constructor_completed;

__attribute__((constructor)) static void loader_constructor(void) {
  constructor_runs++;
  int enable = loader_open("/tmp/java-loader-yield.enable", 0, 0);
  if (enable < 0) { constructor_completed = 1; return; }
  (void)loader_close(enable);
  /* Java creates these files before starting the loader. No variadic mode
   * argument is needed by these fixed-signature open calls. */
  int ready = loader_open("/tmp/java-loader-yield.ready", 1, 0);
  if (ready < 0) return;
  int published = loader_write(ready, "R", 1);
  (void)loader_close(ready);
  if (published != 1) return;
  int wait_word = 0;
  for (;;) {
    int release = loader_open("/tmp/java-loader-yield.release", 0, 0);
    if (release < 0) return;
    char value = 0;
    int count = loader_read(release, &value, 1);
    (void)loader_close(release);
    if (count == 1 && value == '1') break;
    if (count < 0) return;
    (void)__builtin_wasm_memory_atomic_wait32(&wait_word, 0, 1000000LL);
  }
  constructor_completed = 1;
}

#endif
