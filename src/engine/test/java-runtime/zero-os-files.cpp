#include "runtime/os.hpp"
#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <stdint.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

int main() {
  uint32_t rows[24] = {};
  const char* a = "/tmp/java-os-file-a", *b = "/tmp/java-os-file-b";
  int first = os::open(a, O_CREAT | O_TRUNC | O_RDWR, 0600);
  int second = os::open(b, O_CREAT | O_TRUNC | O_RDWR, 0600);
  rows[0] = first >= 0; rows[1] = second >= 0;
  if (first < 0 || second < 0) return 90;
  rows[2] = (fcntl(first, F_GETFD) & FD_CLOEXEC) != 0;
  rows[3] = write(first, "abc", 3);
  jlong big = INT64_C(0x100000003), offset = os::seek_to_file_offset(first, big);
  rows[4] = uint32_t(offset); rows[5] = uint32_t(uint64_t(offset) >> 32);
  rows[6] = read(first, rows + 23, 1); rows[7] = os::seek_to_file_offset(first, 1);
  char value = 0; rows[8] = read(first, &value, 1); rows[9] = value;
  errno = 77; rows[10] = os::seek_to_file_offset(first, -1); rows[11] = errno;
  struct stat first_info, second_info;
  rows[12] = fstat(first, &first_info); rows[13] = fstat(second, &second_info);
  int order = first_info.st_mtime != second_info.st_mtime ?
      (first_info.st_mtime < second_info.st_mtime ? -1 : 1) :
      (first_info.st_mtime_nsec == second_info.st_mtime_nsec ? 0 :
       first_info.st_mtime_nsec < second_info.st_mtime_nsec ? -1 : 1);
  rows[14] = os::compare_file_modified_times(a, b) == order;
  rows[15] = os::compare_file_modified_times(b, a) == -order;
  rows[16] = os::compare_file_modified_times(a, a);
  errno = 77; rows[17] = os::open("/tmp", O_RDONLY, 0); rows[18] = errno;
  char long_path[PATH_MAX + 1]; memset(long_path, 'x', PATH_MAX); long_path[PATH_MAX] = 0;
  errno = 77; rows[19] = os::open(long_path, O_RDONLY, 0); rows[20] = errno;
  errno = 77; rows[21] = os::open("/tmp/java-os-file-missing", O_RDONLY, 0); rows[22] = errno;
  close(first); close(second); unlink(a); unlink(b);
  return write(1, rows, 23 * sizeof(uint32_t)) == 23 * sizeof(uint32_t) ? 0 : 91;
}
