#include "javaHome_waste.hpp"
#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

static uint32_t rows[64]; static unsigned n;
static void put(int value) { rows[n++] = uint32_t(value); }
static bool directory(const char* path) { return !mkdir(path, 0755) || errno == EEXIST; }
static bool touch(const char* path) {
  int fd = open(path, O_CREAT | O_WRONLY, 0644);
  return fd >= 0 && !close(fd);
}
static void query(const char* request, const char* executable, const char* expected) {
  char output[PATH_MAX]; memset(output, 0x5a, sizeof(output)); errno = 71;
  int result = waste_java_home_resolve(request, executable, output, sizeof(output));
  put(result); put(errno); put(result ? output[0] == 0x5a : !strcmp(output, expected));
}
int main() {
  bool had_jvm_dir = !access("/usr/lib/jvm", F_OK);
  bool had_default = !access("/usr/lib/jvm/waste-openjdk-21", F_OK);
  bool had_default_lib = !access("/usr/lib/jvm/waste-openjdk-21/lib", F_OK);
  bool had_default_modules = !access("/usr/lib/jvm/waste-openjdk-21/lib/modules", F_OK);
  bool had_root_modules = !access("/lib/modules", F_OK);
  query("/tmp/waste-java-home-missing", "/tmp/jdkA/bin/java", nullptr);
  if (!directory("/tmp/jdkA") || !directory("/tmp/jdkA/bin") ||
      !directory("/tmp/jdkA/lib") || !touch("/tmp/jdkA/lib/modules") ||
      !directory("/tmp/jdkB") || !directory("/tmp/jdkB/modules") ||
      !directory("/tmp/jdkB/modules/java.base") || symlink("/tmp/jdkB", "/tmp/jdk-alias")) return 90;
  query(nullptr, "/tmp/jdkA/bin/java", "/tmp/jdkA");
  query("/tmp/jdk-alias/.", "/tmp/jdkA/bin/java", "/tmp/jdkB");
  query("relative", "/tmp/jdkA/bin/java", nullptr);
  query("", "/tmp/jdkA/bin/java", nullptr);
  query("/tmp/jdkA/lib/modules", nullptr, nullptr);
  if (!directory("/tmp/no-image")) return 91;
  query("/tmp/no-image", "/tmp/jdkA/bin/java", nullptr);
  char short_buffer[5] = {'x', 'x', 'x', 'x', 'x'}; errno = 0;
  put(waste_java_home_resolve("/tmp/jdkA", nullptr, short_buffer, sizeof(short_buffer)));
  put(errno); put(!memcmp(short_buffer, "xxxxx", 5));
  errno = 0; put(waste_java_home_resolve("/tmp/jdkA", nullptr, nullptr, 0)); put(errno);
  char long_path[PATH_MAX + 20]; memset(long_path, 'x', sizeof(long_path));
  long_path[0] = '/'; long_path[sizeof(long_path) - 1] = 0;
  query(long_path, nullptr, nullptr);
  if (!directory("/usr/lib/jvm") || !directory("/usr/lib/jvm/waste-openjdk-21") ||
      !directory("/usr/lib/jvm/waste-openjdk-21/lib") ||
      !touch("/usr/lib/jvm/waste-openjdk-21/lib/modules")) return 92;
  query(nullptr, "/usr/bin/java", "/usr/lib/jvm/waste-openjdk-21");
  query(nullptr, nullptr, "/usr/lib/jvm/waste-openjdk-21");
  put(chdir("/"));
  query(nullptr, "/tmp/jdkA/bin/java", "/tmp/jdkA");
  query("/tmp/jdkB", "/no/bin/java", "/tmp/jdkB");
  if (!touch("/lib/modules")) return 94;
  query("/", nullptr, "/");
  if (!had_root_modules) unlink("/lib/modules");
  if (!had_default_modules) unlink("/usr/lib/jvm/waste-openjdk-21/lib/modules");
  if (!had_default_lib) rmdir("/usr/lib/jvm/waste-openjdk-21/lib");
  if (!had_default) rmdir("/usr/lib/jvm/waste-openjdk-21");
  if (!had_jvm_dir) rmdir("/usr/lib/jvm");
  unlink("/tmp/jdk-alias");
  return write(1, rows, n * 4) == ssize_t(n * 4) ? 0 : 93;
}
