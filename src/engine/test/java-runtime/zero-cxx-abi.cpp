#include <new>
#include <pthread.h>
#include <stdint.h>
#include <string.h>
#include <unistd.h>

extern "C" [[noreturn]] void __cxa_pure_virtual();
extern "C" [[noreturn]] void __cxa_deleted_virtual();
static const std::nothrow_t* seen;
static void* observe(void*) { seen = &std::nothrow; return nullptr; }

int main(int argc, char** argv) {
  if (argc > 1 && !strcmp(argv[1], "pure")) {
    write(1, "PURE", 4);
    __cxa_pure_virtual();
  }
  if (argc > 1 && !strcmp(argv[1], "deleted")) {
    write(1, "DELE", 4);
    __cxa_deleted_virtual();
  }
  uint32_t rows[4]; pthread_t thread;
  rows[0] = sizeof(std::nothrow) == 1;
  rows[1] = pthread_create(&thread, nullptr, observe, nullptr);
  rows[2] = pthread_join(thread, nullptr);
  rows[3] = seen == &std::nothrow;
  return write(1, rows, sizeof(rows)) == sizeof(rows) ? 0 : 90;
}
