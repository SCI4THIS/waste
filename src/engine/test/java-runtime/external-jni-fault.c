/* Faulting external JNI DSO used to verify command-level trap containment. */
#define _FILE_OFFSET_BITS 64
#include <sys/mman.h>
#include <fcntl.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#define LIBC(name) __attribute__((import_module("libc"), import_name(name)))
extern void *mmap(void *, size_t, int, int, int, int64_t)
  __attribute__((import_module("env"), import_name("mmap")));
extern int munmap(void *, size_t)
  __attribute__((import_module("env"), import_name("munmap")));
extern int getpagesize(void) LIBC("getpagesize");
extern int open(const char *, int, ...) LIBC("open");
extern int ftruncate64(int, off64_t) LIBC("ftruncate64");
extern void abort(void) LIBC("abort");
extern void *memset(void *, int, size_t) LIBC("memset");
__attribute__((import_module("waste_kernel"), import_name("thread_info_v1")))
extern int fault_thread_info(uint64_t, void *, uint32_t);

__attribute__((visibility("default"), noreturn))
void Java_JavaExternalJniFaultProbe_crash(void *environment, void *klass) {
  (void)environment;
  (void)klass;
  __builtin_trap();
}

static volatile int zero_divisor;

__attribute__((noinline)) static int exhaust_stack(size_t bytes) {
  volatile unsigned char buffer[bytes];
  /* A non-builtin callee makes Clang publish the adjusted stack pointer. */
  memset((void *)buffer, 73, bytes);
  return buffer[0];
}

__attribute__((visibility("default")))
int Java_JavaExternalJniFaultProbe_fault(void *environment, void *klass, int mode) {
  (void)klass;
  size_t page = (size_t)getpagesize();
  if (mode == 0) __builtin_trap();
  if (mode >= 1 && mode <= 3) {
    void *mapping = mmap(NULL, page, mode == 1 ? PROT_NONE : PROT_READ,
        MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
    if (mapping == MAP_FAILED) return -1;
    if (mode == 3 && munmap(mapping, page)) return -2;
    volatile unsigned char *address = mapping;
    if (mode == 2) *address = 42;
    return *address;
  }
  if (mode == 4) {
    int fd = open("/tmp/java-fault-backing", O_CREAT | O_RDWR | O_TRUNC, 0600);
    if (fd < 0 || ftruncate64(fd, (off64_t)page)) return -3;
    volatile unsigned char *mapping = mmap(NULL, page, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
    if ((const void *)mapping == MAP_FAILED || ftruncate64(fd, 0)) return -4;
    return *mapping;
  }
  if (mode == 5 || mode == 6) {
    uint32_t info[10] = {0};
    if (fault_thread_info(0, info, sizeof(info)) || info[0] != 1) return -5;
    if (mode == 5) {
      if (!info[7]) return -6;
      return *(volatile unsigned char *)(uintptr_t)info[6];
    }
    if (info[5] <= info[4]) return -7;
    return exhaust_stack((size_t)(info[5] - info[4]) + page);
  }
  if (mode == 7) return 123 / zero_divisor;
  if (mode == 8) {
    int (*volatile invalid)(void) = (int (*)(void))(uintptr_t)UINT32_MAX;
    return invalid();
  }
  if (mode == 9) abort();
  if (mode == 10) {
    /* FatalError is slot 18 of the pinned JNINativeInterface_. */
    void **functions = *(void ***)environment;
    void (*fatal)(void *, const char *) = (void (*)(void *, const char *))functions[18];
    fatal(environment, "WASTE injected JNI FatalError");
  }
  return -8;
}
