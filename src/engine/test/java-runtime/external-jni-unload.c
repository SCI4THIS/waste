/* Explicit JNI loader operations and a separate yielding teardown target. */
#ifdef __cplusplus
extern "C" {
#endif
__attribute__((import_module("libc"), import_name("open")))
extern int unload_open(const char *, int, unsigned);
__attribute__((import_module("libc"), import_name("write")))
extern int unload_write(int, const void *, unsigned);
__attribute__((import_module("libc"), import_name("close")))
extern int unload_close(int);

static int marker(const char *path, int append, char value) {
  int fd = unload_open(path, append ? 1025 : 1, 0);
  if (fd < 0) return -1;
  int status = unload_write(fd, &value, 1);
  int closed = unload_close(fd);
  return status == 1 && !closed ? 0 : -1;
}

#ifdef WASTE_JNI_UNLOAD_TARGET
#ifdef WASTE_JNI_UNLOAD_PROVIDER
#define UNLOAD_READY "/tmp/java-provider-unload.ready"
#define UNLOAD_RELEASE "/tmp/java-provider-unload.release"
#define UNLOAD_EVENTS "/tmp/java-provider-unload.events"
#define UNLOAD_PLAIN "/tmp/java-provider-unload.plain"
#else
#define UNLOAD_READY "/tmp/java-unload.ready"
#define UNLOAD_RELEASE "/tmp/java-unload.release"
#define UNLOAD_EVENTS "/tmp/java-unload.events"
#define UNLOAD_PLAIN "/tmp/java-unload.plain"
#endif
#ifdef WASTE_JNI_UNLOAD_DEPENDENCY
__attribute__((import_module("java-unload-provider"), import_name("loader_dependency_value")))
extern int loader_dependency_value(void);
#endif
__attribute__((import_module("libc"), import_name("read")))
extern int unload_read(int, void *, unsigned);
static volatile int constructor_runs;
__attribute__((import_module("libc"), import_name("atexit")))
extern int atexit(void (*)(void));
static void plain_callback(void) { (void)marker(UNLOAD_PLAIN, 1, 'A'); }
#ifndef __cplusplus
__attribute__((constructor))
#endif
static void target_constructor(void) {
  constructor_runs++;
  if (atexit(0) != -1 || atexit(plain_callback)) constructor_runs = -100;
}
__attribute__((visibility("default")))
int loader_unload_value(void) {
#ifdef WASTE_JNI_UNLOAD_DEPENDENCY
  if (loader_dependency_value() != 73) return -1;
#endif
  return constructor_runs * 73;
}
#ifdef WASTE_JNI_UNLOAD_PROVIDER
__attribute__((visibility("default")))
int loader_dependency_value(void) { return loader_unload_value(); }
#endif
__attribute__((visibility("default")))
int Java_JavaUnloadLibraryOwner_value(void *env, void *klass) {
  return env && klass ? loader_unload_value() : -1;
}
__attribute__((visibility("default")))
void JNI_OnUnload(void *vm, void *reserved) {
  (void)reserved;
  if (vm) (void)marker("/tmp/java-unload.onunload", 1, 'U');
}
#ifndef __cplusplus
__attribute__((destructor))
#endif
static void target_destructor(void) {
  if (marker(UNLOAD_READY, 0, 'R')) return;
  int word = 0;
  for (;;) {
    int fd = unload_open(UNLOAD_RELEASE, 0, 0);
    if (fd < 0) return;
    char value = 0;
    int count = unload_read(fd, &value, 1);
    (void)unload_close(fd);
    if (count == 1 && value == '1') break;
    if (count < 0) return;
    (void)__builtin_wasm_memory_atomic_wait32(&word, 0, 1000000LL);
  }
  (void)marker(UNLOAD_EVENTS, 1, loader_unload_value() == 73 ? 'D' : 'X');
}
#ifdef __cplusplus
struct unload_lifecycle {
  unload_lifecycle() { target_constructor(); }
  ~unload_lifecycle() { target_destructor(); }
};
static unload_lifecycle lifecycle;
#endif
#else
__attribute__((import_module("libc"), import_name("dlopen")))
extern void *unload_dlopen(const char *, int);
__attribute__((import_module("libc"), import_name("dlclose")))
extern int unload_dlclose(void *);
__attribute__((import_module("libc"), import_name("dlsym")))
extern void *unload_dlsym(void *, const char *);
__attribute__((visibility("default")))
int Java_JavaLoaderUnloadProbe_openTarget(void *env, void *klass) {
  if (!env || !klass) return 0;
  /* The attempt file is created only after the first target is loaded. */
  int fd = unload_open("/tmp/java-unload.attempt", 0, 0);
  if (fd >= 0) {
    (void)unload_close(fd);
    if (marker("/tmp/java-unload.attempt", 0, 'A')) return 0;
  }
  return (int)(unsigned long)unload_dlopen("/tmp/java-unload-target.so.wasm", 2);
}
__attribute__((visibility("default")))
int Java_JavaLoaderUnloadProbe_closeTarget(void *env, void *klass, int handle) {
  return env && klass ? unload_dlclose((void *)(unsigned long)(unsigned)handle) : -1;
}
__attribute__((visibility("default")))
int Java_JavaLoaderUnloadProbe_targetValue(void *env, void *klass, int handle) {
  if (!env || !klass || handle <= 0) return -1;
  int (*value)(void) = (int (*)(void))unload_dlsym(
    (void *)(unsigned long)(unsigned)handle, "loader_unload_value");
  return value ? value() : -1;
}
#endif
#ifdef __cplusplus
}
#endif
