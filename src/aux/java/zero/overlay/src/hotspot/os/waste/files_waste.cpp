/* Licensed under GPL version 2, as provided in the pinned OpenJDK LICENSE. */
#include "precompiled.hpp"
#include "runtime/os.hpp"
#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

int os::open(const char* path, int flags, int mode) {
  if (!path) { errno = EFAULT; return -1; }
  if (strnlen(path, PATH_MAX) == PATH_MAX) { errno = ENAMETOOLONG; return -1; }
  int fd = ::open(path, flags | O_CLOEXEC, mode);
  if (fd < 0) return -1;
  struct stat info;
  if (::fstat(fd, &info) < 0) {
    int saved = errno;
    ::close(fd);
    errno = saved;
    return -1;
  }
  if (S_ISDIR(info.st_mode)) {
    ::close(fd);
    errno = EISDIR;
    return -1;
  }
  return fd;
}

jlong os::seek_to_file_offset(int fd, jlong offset) {
  static_assert(sizeof(off_t) == sizeof(jlong), "HotSpot uses the large-file profile");
  return (jlong)::lseek(fd, (off_t)offset, SEEK_SET);
}

int os::compare_file_modified_times(const char* first, const char* second) {
  struct stat a, b;
  if (::stat(first, &a) < 0 || ::stat(second, &b) < 0) return -1;
  if (a.st_mtime != b.st_mtime) return a.st_mtime < b.st_mtime ? -1 : 1;
  if (a.st_mtime_nsec != b.st_mtime_nsec) return a.st_mtime_nsec < b.st_mtime_nsec ? -1 : 1;
  return 0;
}
