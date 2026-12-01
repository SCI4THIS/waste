#include <errno.h>
#include <stdint.h>
#include <sys/mman.h>
#include <unistd.h>

int main(int argc, char** argv) {
  (void)argc; (void)argv;
  uint32_t rows[24]; size_t page = getpagesize(), linear = __builtin_wasm_memory_size(0);
  errno = 77;
  void* expected = (void*)(uintptr_t)0x90000000u;
  void* memory = mmap(expected, page, PROT_NONE,
      MAP_PRIVATE | MAP_ANONYMOUS | MAP_FIXED_NOREPLACE | MAP_NORESERVE, -1, 0);
  rows[0] = memory == expected; rows[1] = errno;
  if (memory == MAP_FAILED) return 90;
  rows[2] = __builtin_wasm_memory_size(0) == linear;
  rows[3] = mprotect(memory, page, PROT_READ | PROT_WRITE); rows[4] = *(uint32_t*)memory;
  *(uint32_t*)memory = 42;
  rows[5] = mmap(memory, page, PROT_NONE, MAP_PRIVATE | MAP_ANONYMOUS | MAP_FIXED_NOREPLACE, -1, 0) == MAP_FAILED;
  rows[6] = errno; rows[7] = *(uint32_t*)memory;
  rows[8] = mmap(memory, page, PROT_NONE, MAP_PRIVATE | MAP_ANONYMOUS | MAP_FIXED | MAP_NORESERVE, -1, 0) == memory;
  rows[9] = mprotect(memory, page, PROT_READ | PROT_WRITE); rows[10] = *(uint32_t*)memory;
  rows[11] = mprotect(memory, 0, PROT_READ); rows[12] = errno;
  rows[13] = munmap(memory, 0); rows[14] = errno; rows[15] = munmap(memory, page);
  size_t large = (size_t)0xa0000000u;
  memory = mmap((void*)(uintptr_t)0x10000000u, large, PROT_NONE,
      MAP_PRIVATE | MAP_ANONYMOUS | MAP_FIXED_NOREPLACE | MAP_NORESERVE, -1, 0);
  rows[16] = memory == (void*)(uintptr_t)0x10000000u;
  rows[17] = __builtin_wasm_memory_size(0) == linear; rows[18] = munmap(memory, large);
  rows[19] = mmap((void*)(uintptr_t)0xffff0000u, 2 * page, PROT_NONE,
      MAP_PRIVATE | MAP_ANONYMOUS | MAP_FIXED | MAP_NORESERVE, -1, 0) == MAP_FAILED;
  rows[20] = errno;
  rows[21] = mmap(0, page, 0x100, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0) == MAP_FAILED;
  rows[22] = errno; rows[23] = page;
  return write(1, rows, sizeof(rows)) == sizeof(rows) ? 0 : 91;
}
