/* Legacy declarations and explicit wide calls use the actual legacy provider. */
#include <errno.h>
#include <fcntl.h>
#include <stdint.h>
#include <stdio.h>
#include <unistd.h>
static uint32_t rows[24];
static void pair(unsigned at, int64_t value) { rows[at] = value; rows[at + 1] = (uint64_t)value >> 32; }
int main(int argc, char** argv) {
  (void)argc; (void)argv;
  rows[0] = sizeof(off_t); rows[1] = sizeof(off64_t); rows[2] = sizeof(struct flock); rows[3] = sizeof(struct flock64);
  int fd = open("/tmp/java-file-legacy", O_CREAT | O_TRUNC | O_RDWR, 0600);
  rows[4] = fd >= 0; if (fd < 0) return 90;
  rows[5] = write(fd, "abcdef", 6); rows[6] = lseek(fd, 2, SEEK_SET);
  char bytes[8]; rows[7] = pread64(fd, bytes, sizeof(bytes), 2); rows[8] = lseek(fd, 0, SEEK_CUR);
  rows[9] = pwrite64(fd, "!", 1, 0); rows[10] = lseek(fd, 0, SEEK_CUR);
  pair(11, lseek64(fd, INT64_C(0x100000003), SEEK_SET));
  rows[13] = lseek(fd, 0, SEEK_CUR); rows[14] = errno; pair(15, lseek64(fd, 0, SEEK_CUR));
  FILE* file = fdopen(fd, "r+"); rows[17] = file != 0; if (!file) return 91;
  rows[18] = fseeko64(file, INT64_C(0x100000003), SEEK_SET); pair(19, ftello64(file));
  rows[21] = ftell(file); rows[22] = errno; rows[23] = fclose(file);
  return write(1, rows, sizeof(rows)) == sizeof(rows) ? 0 : 92;
}
