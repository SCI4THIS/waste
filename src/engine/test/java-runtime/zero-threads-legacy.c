#include <stdint.h>
#include <unistd.h>
extern int thread_info(uint64_t, void*, uint32_t)
  __attribute__((import_module("waste_kernel"), import_name("thread_info_v1")));
int main(void) {
  uint32_t output[10];
  for (unsigned i = 0; i < 10; i++) output[i] = 0x93939393;
  int status = thread_info(0, output, sizeof(output));
  uint32_t rows[2] = {(uint32_t)status, 1};
  for (unsigned i = 0; i < 10; i++) if (output[i] != 0x93939393) rows[1] = 0;
  return write(1, rows, sizeof(rows)) == sizeof(rows) ? 0 : 91;
}
