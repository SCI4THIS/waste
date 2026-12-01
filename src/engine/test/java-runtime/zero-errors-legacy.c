#include <waste/memory.h>
#include <errno.h>
#include <stdint.h>
#include <sys/mman.h>
#include <unistd.h>

int main(int argc, char** argv) {
  (void)argc; (void)argv;
  uint32_t rows[16], source = 42, out = 99;
  errno = 77;
  rows[0] = waste_probe_read32(&source, &out); rows[1] = out; rows[2] = errno;
  rows[3] = waste_probe_read32((void*)(uintptr_t)0xffffffffu, &out); rows[4] = errno; rows[5] = out;
  errno = 77;
  rows[6] = waste_probe_read32(&source, 0); rows[7] = errno;
  size_t page = getpagesize();
  void* memory = mmap(0, page, PROT_NONE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
  rows[8] = memory != MAP_FAILED; if (memory == MAP_FAILED) return 90;
  rows[9] = waste_probe_read32(memory, &out); rows[10] = errno; rows[11] = out;
  rows[12] = munmap(memory, page);
  rows[13] = waste_probe_read32(memory, &out); rows[14] = errno; rows[15] = out;
  return write(1, rows, sizeof(rows)) == sizeof(rows) ? 0 : 91;
}
