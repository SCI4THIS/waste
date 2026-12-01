#include <spawn.h>
#include <errno.h>
#include <fcntl.h>
#include <stdint.h>
#include <string.h>
#include <sys/wait.h>
#include <unistd.h>
int main(int argc, char** argv) {
  int portable = argc > 1 && !strcmp(argv[1], "portable");
  uint32_t rows[24]; posix_spawnattr_t attr; short flags = 99;
  rows[0] = sizeof(attr); rows[1] = posix_spawnattr_init(&attr);
  rows[2] = posix_spawnattr_getflags(&attr, &flags); rows[3] = flags;
  rows[4] = posix_spawnattr_setflags(&attr, POSIX_SPAWN_USEVFORK);
  char* args[] = {"sh", "-c", "exit 5", 0}; char* env[] = {"PATH=/bin:/usr/bin", 0};
  pid_t pid = 999; errno = 77;
  rows[5] = posix_spawn(&pid, "/bin/sh", 0, &attr, args, env); rows[6] = pid > 0; rows[7] = errno;
  int status = -1; rows[8] = waitpid(pid, &status, 0) == pid; rows[9] = status;
  rows[10] = posix_spawnattr_destroy(&attr);
  posix_spawn_file_actions_t actions;
  rows[11] = posix_spawn_file_actions_init(&actions);
  rows[12] = posix_spawn_file_actions_addclose(&actions, -1);
  rows[13] = posix_spawn_file_actions_addopen(&actions, 1, "/dev/null", O_RDWR, 0);
  char* wast[] = {"wast", "/tmp/java-spawn-child.wast", 0}; pid = 999; errno = 77;
  rows[14] = posix_spawn(&pid, portable ? "/usr/bin/true" : "/bin/wast", &actions, 0, wast, env); rows[15] = pid > 0; rows[16] = errno;
  rows[17] = waitpid(pid, &status, 0) == pid; rows[18] = status;
  rows[19] = posix_spawn_file_actions_destroy(&actions); pid = 999; errno = 77;
  rows[20] = posix_spawn(&pid, "/missing/spawn", 0, 0, args, env);
  rows[21] = pid == 999; rows[22] = errno;
  rows[23] = posix_spawn(0, "/usr/bin/true", 0, 0, args, env);
  return write(1, rows, sizeof(rows)) == sizeof(rows) ? 0 : 90;
}
