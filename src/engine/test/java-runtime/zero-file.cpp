/* Public large-file observations; canonical WAST owns expected values. */
#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <pthread.h>
#include <sched.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

extern "C" long zero_narrow_seek(int, long, int);
static uint32_t rows[128];
static unsigned char large_input[8192], large_output[12288];
static void pair(unsigned index, int64_t value) {
  rows[index] = uint32_t(value); rows[index + 1] = uint32_t(uint64_t(value) >> 32);
}
static uint32_t word(const unsigned char* bytes, unsigned count) {
  uint32_t value = 0;
  for (unsigned i = 0; i < count; i++) value |= uint32_t(bytes[i]) << (8 * i);
  return value;
}
static int threaded_fd;
static struct Observer { unsigned index, calls, bad; } observers[2];
static void* exchange(void* data) {
  Observer* observer = static_cast<Observer*>(data);
  errno = 61 + observer->index;
  for (unsigned i = 0; i < 32; i++) {
    uint32_t sent = observer->index * 1000 + i, received = 0;
    if (pwrite(threaded_fd, &sent, sizeof(sent), observer->index * 64) != sizeof(sent)) observer->bad++;
    if (sched_yield()) observer->bad++;
    if (pread(threaded_fd, &received, sizeof(received), observer->index * 64) != sizeof(received) ||
        received != sent || errno != int(61 + observer->index)) observer->bad++;
    observer->calls++;
  }
  return nullptr;
}
static off64_t formatted(FILE* file, const char* format, ...) {
  va_list args; va_start(args, format);
  off64_t count = vfzprintf(file, format, args);
  va_end(args); return count;
}
int main(int, char**) {
  const off_t big = INT64_C(0x100000003);
  rows[0] = sizeof(off_t); rows[1] = sizeof(off64_t); rows[2] = sizeof(struct flock);
  rows[3] = offsetof(struct flock, l_start); rows[4] = offsetof(struct flock, l_len);
  rows[5] = offsetof(struct flock, l_pid); rows[6] = sizeof(struct stat); rows[7] = sizeof(long);
  int fd = open("/tmp/java-zero-file-data", O_RDWR | O_CREAT | O_TRUNC, 0600);
  rows[8] = fd >= 0; if (fd < 0) return 90;
  rows[9] = write(fd, "abcdef", 6); rows[10] = lseek(fd, 2, SEEK_SET);
  errno = 77;
  rows[11] = pwrite(fd, "XY", 2, 0); rows[12] = lseek(fd, 0, SEEK_CUR);
  unsigned char bytes[16] = {};
  rows[13] = pread(fd, bytes, 8, 0); rows[14] = word(bytes, 4); rows[15] = word(bytes + 4, 2); rows[16] = errno;
  pair(17, lseek(fd, big, SEEK_SET));
  rows[19] = read(fd, bytes, 1); rows[20] = pread(fd, bytes, 1, big); rows[21] = errno;
  rows[22] = zero_narrow_seek(fd, 0, SEEK_CUR); rows[23] = errno;
  pair(24, lseek(fd, 0, SEEK_CUR)); rows[26] = lseek(fd, INT64_MAX, SEEK_CUR); rows[27] = errno;
  pair(28, lseek(fd, 0, SEEK_CUR));
  rows[30] = pwrite(fd, "!", 1, INT64_MAX); rows[31] = errno;
  rows[32] = pwrite(fd, "!", 1, -1); rows[33] = errno;
  rows[34] = pwrite(fd, nullptr, 0, big);
  rows[35] = pread(fd, reinterpret_cast<void*>(UINTPTR_MAX), 1, 0); rows[36] = errno;
  rows[37] = pread(fd, bytes, 6, 0); rows[38] = word(bytes, 4);
  rows[39] = pwrite(fd, reinterpret_cast<const void*>(UINTPTR_MAX), 2, 0); rows[40] = errno;
  rows[41] = pread(fd, bytes, 6, 0); rows[42] = word(bytes, 4);
  rows[43] = fcntl(fd, F_SETFL, O_APPEND); rows[44] = pwrite(fd, "Q", 1, 1);
  struct stat metadata;
  rows[45] = fstat(fd, &metadata); rows[46] = metadata.st_size;
  rows[47] = pread(fd, bytes, 2, 0); rows[48] = word(bytes, 2);
  FILE* file = fdopen(fd, "r+"); rows[49] = file != nullptr; if (!file) return 91;
  rows[50] = fseeko(file, big, SEEK_SET); pair(51, ftello(file));
  rows[53] = ftell(file); rows[54] = errno;
  rows[55] = fseeko(file, INT64_MIN, SEEK_CUR); rows[56] = errno;
  rows[57] = fseeko(file, 0, SEEK_SET); rows[58] = fgetc(file); rows[59] = ftello(file);
  rows[60] = fseeko(file, 1, SEEK_CUR); rows[61] = ftello(file); rows[62] = fgetc(file);
  rows[63] = ftruncate(fd, 4); rows[64] = fstat(fd, &metadata); rows[65] = metadata.st_size;
  errno = 77;
  rows[66] = posix_fallocate(fd, 8, 4); rows[67] = errno;
  rows[68] = fstat(fd, &metadata); rows[69] = metadata.st_size;
  rows[70] = pread(fd, bytes, 8, 4); rows[71] = word(bytes, 4); rows[72] = word(bytes + 4, 4);
  rows[73] = posix_fallocate(fd, INT64_MAX, 1); rows[74] = errno;
  rows[75] = posix_fadvise(fd, big, 7, POSIX_FADV_NORMAL);
  rows[76] = posix_fadvise(-1, 0, 0, POSIX_FADV_NORMAL);
  rows[77] = posix_fadvise(fd, -1, 0, POSIX_FADV_NORMAL); rows[78] = errno;
  rows[79] = posix_fallocate(fd, 0, 0); rows[80] = errno;
  rows[100] = ftruncate(fd, big); rows[101] = errno;
  rows[102] = fstat(fd, &metadata); rows[103] = metadata.st_size;
  rows[104] = pwrite(fd, "!", 1, big); rows[105] = errno;
  rows[106] = posix_fallocate(fd, big, 1); rows[107] = errno;
  rows[108] = pread(fd, bytes, SIZE_MAX, 0); rows[109] = errno;
  rows[110] = pread(fd, nullptr, 0, big); rows[111] = pread(fd, bytes, 1, -1); rows[112] = errno;
  rows[113] = pwrite(-1, nullptr, 0, 0); rows[114] = errno;
  rows[115] = pread(fd, bytes, 4, 0); rows[116] = fstat(fd, &metadata); rows[117] = metadata.st_size;
  struct flock lock = {}; lock.l_type = F_WRLCK; lock.l_whence = SEEK_SET; lock.l_start = big; lock.l_len = 7;
  rows[81] = fcntl(fd, F_SETLK, &lock); rows[82] = fcntl(fd, F_GETLK, &lock); rows[83] = lock.l_type;
  lock.l_type = F_UNLCK; rows[84] = fcntl(fd, F_SETLK, &lock); rows[85] = fclose(file);
  threaded_fd = open("/tmp/java-zero-file-threads", O_RDWR | O_CREAT | O_TRUNC, 0600);
  if (threaded_fd < 0 || lseek(threaded_fd, big, SEEK_SET) != big) return 92;
  pthread_t threads[2]; observers[0].index = 0; observers[1].index = 1;
  for (unsigned i = 0; i < 2; i++) {
    rows[86 + i] = pthread_create(&threads[i], nullptr, exchange, &observers[i]);
    if (rows[86 + i]) return 93;
  }
  rows[88] = pthread_join(threads[0], nullptr); rows[89] = pthread_join(threads[1], nullptr);
  rows[90] = observers[0].bad; rows[91] = observers[1].bad; pair(92, lseek(threaded_fd, 0, SEEK_CUR));
  rows[94] = observers[0].calls; rows[95] = observers[1].calls;
  FILE* printed = fopen("/tmp/java-zero-file-printed", "w+"); if (!printed) return 94;
  pair(96, formatted(printed, "%s", "hello")); rows[98] = fclose(printed);
  memset(large_input, 'a', sizeof(large_input)); memset(large_output, 0x5a, sizeof(large_output)); errno = 77;
  rows[118] = pwrite(threaded_fd, large_input, sizeof(large_input), 0); rows[119] = errno;
  rows[120] = fstat(threaded_fd, &metadata); rows[121] = metadata.st_size;
  rows[122] = pread(threaded_fd, large_output, sizeof(large_input), 0);
  rows[123] = word(large_output + sizeof(large_input), 4); rows[124] = word(large_output, 4);
  rows[125] = pwrite(threaded_fd, nullptr, 0, INT64_MAX); rows[126] = pread(threaded_fd, nullptr, 0, INT64_MAX);
  rows[127] = errno; rows[99] = close(threaded_fd);
  return write(1, rows, sizeof(rows)) == sizeof(rows) ? 0 : 95;
}
