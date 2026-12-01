/* Licensed under GPL version 2, as provided in the pinned OpenJDK LICENSE. */
#include "javaHome_waste.hpp"
#include <errno.h>
#include <limits.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>

static const char installed_home[] = "/usr/lib/jvm/waste-openjdk-21";

// Accept the same modular and exploded layouts as HotSpot's set_boot_path.
static int inspect_home(const char* path, char* resolved) {
  if (!path || path[0] != '/') { errno = EINVAL; return -1; }
  if (!realpath(path, resolved)) return -1;
  struct stat info;
  if (stat(resolved, &info)) return -1;
  if (!S_ISDIR(info.st_mode)) { errno = ENOTDIR; return -1; }
  char marker[PATH_MAX];
  int length = snprintf(marker, sizeof(marker), "%s%s", resolved,
      !strcmp(resolved, "/") ? "lib/modules" : "/lib/modules");
  if (length < 0 || size_t(length) >= sizeof(marker)) { errno = ENAMETOOLONG; return -1; }
  if (!stat(marker, &info)) {
    if (S_ISREG(info.st_mode)) return 0;
  } else if (errno != ENOENT && errno != ENOTDIR) return -1;
  length = snprintf(marker, sizeof(marker), "%s%s", resolved,
      !strcmp(resolved, "/") ? "modules/java.base" : "/modules/java.base");
  if (length < 0 || size_t(length) >= sizeof(marker)) { errno = ENAMETOOLONG; return -1; }
  if (!stat(marker, &info)) {
    if (S_ISDIR(info.st_mode)) return 0;
  } else if (errno != ENOENT && errno != ENOTDIR) return -1;
  errno = ENOENT;
  return -1;
}

int waste_java_home_resolve(const char* requested, const char* executable,
                            char* output, size_t capacity) {
  int saved = errno;
  if (!output) { errno = EFAULT; return -1; }
  char resolved[PATH_MAX];
  if (requested) {
    if (inspect_home(requested, resolved)) return -1;
  } else {
    bool found = false;
    if (executable && executable[0] == '/') {
      const char* last = strrchr(executable, '/');
      if (last && last != executable && last[1]) {
        const char* bin = last;
        while (bin > executable && bin[-1] != '/') --bin;
        if (size_t(last - bin) == 3 && !memcmp(bin, "bin", 3)) {
          size_t length = size_t(bin - executable);
          if (length >= PATH_MAX) { errno = ENAMETOOLONG; return -1; }
          char candidate[PATH_MAX];
          if (length == 1) { candidate[0] = '/'; candidate[1] = '\0'; }
          else { memcpy(candidate, executable, length - 1); candidate[length - 1] = '\0'; }
          if (!inspect_home(candidate, resolved)) found = true;
          else if (errno != ENOENT && errno != ENOTDIR) return -1;
        }
      }
    }
    if (!found && inspect_home(installed_home, resolved)) return -1;
  }
  size_t length = strlen(resolved);
  if (capacity <= length) { errno = ERANGE; return -1; }
  memcpy(output, resolved, length + 1);
  errno = saved;
  return 0;
}
