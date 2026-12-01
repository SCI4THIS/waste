#include <errno.h>
#include <stdint.h>
#include <string.h>
#include <sys/wait.h>
#include <unistd.h>

extern "C" void hotspot_jvm_path(char*, int) __asm__("_ZN2os8jvm_pathEPci");
static const char expected[] = "/tmp/java-jvm-path.wasm";
int main(int argc, char**) {
  char path[128];
  if (argc > 1) {
    hotspot_jvm_path(path, sizeof(path));
    return !strcmp(path, expected) ? 7 : 9;
  }
  uint32_t r[17] = {}; unsigned n = 0;
  memset(path, 0x5a, sizeof(path)); errno = 71;
  hotspot_jvm_path(path, sizeof(path));
  r[n++] = !strcmp(path, expected); r[n++] = errno;
  char small[4] = {'a', 'b', 'c', 'd'}; errno = 0;
  hotspot_jvm_path(small, sizeof(small));
  r[n++] = small[0]; r[n++] = small[1] == 'b' && small[2] == 'c' && small[3] == 'd';
  r[n++] = errno;
  small[0] = 'q'; hotspot_jvm_path(small, 0); r[n++] = small[0] == 'q';
  hotspot_jvm_path(small, -1); r[n++] = small[0] == 'q';
  hotspot_jvm_path(nullptr, 0); r[n++] = 1;
  r[n++] = chdir("/"); hotspot_jvm_path(path, sizeof(path)); r[n++] = !strcmp(path, expected);
  int fd[2]; r[n++] = pipe(fd);
  pid_t child = fork();
  if (!child) {
    close(fd[0]); hotspot_jvm_path(path, sizeof(path));
    char ok = !strcmp(path, expected); (void)write(fd[1], &ok, 1); close(fd[1]);
    char* args[] = {const_cast<char*>("unrelated-argv"), const_cast<char*>("exec"), nullptr};
    execv(expected, args); _exit(99);
  }
  close(fd[1]); char ok = 0; r[n++] = read(fd[0], &ok, 1); close(fd[0]); r[n++] = ok;
  int status = -1; r[n++] = child > 0 && waitpid(child, &status, 0) == child;
  r[n++] = status; hotspot_jvm_path(path, sizeof(path)); r[n++] = !strcmp(path, expected);
  r[n++] = sizeof(expected) - 1;
  return write(1, r, n * 4) == ssize_t(n * 4) ? 0 : 1;
}
