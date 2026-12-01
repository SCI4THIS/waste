#include <errno.h>
#include <stdint.h>
#include <sys/resource.h>
#include <sys/wait.h>
#include <unistd.h>

int main(int argc, char** argv) {
  (void)argc; (void)argv;
  uint32_t rows[24]; struct rlimit limit;
  rows[0] = getrlimit(RLIMIT_NPROC, &limit);
  rows[1] = limit.rlim_cur == RLIM_INFINITY; rows[2] = limit.rlim_max == RLIM_INFINITY;
  limit = (struct rlimit){0, 4}; rows[3] = setrlimit(RLIMIT_NPROC, &limit);
  pid_t child = fork(); if (!child) _exit(0);
  rows[4] = child > 0; int status = -1;
  rows[5] = waitpid(child, &status, 0) == child; rows[6] = status;
  limit = (struct rlimit){1, 4}; rows[7] = setrlimit(RLIMIT_NPROC, &limit);
  rows[8] = setuid(1000); errno = 77;
  rows[9] = getrlimit(RLIMIT_NPROC, &limit); rows[10] = errno;
  child = fork(); if (!child) _exit(90);
  rows[11] = child; rows[12] = errno;
  limit = (struct rlimit){2, 4}; rows[13] = setrlimit(RLIMIT_NPROC, &limit);
  child = fork();
  if (!child) {
    int failed = getrlimit(RLIMIT_NPROC, &limit) || limit.rlim_cur != 2 || limit.rlim_max != 4;
    limit = (struct rlimit){1, 2}; failed |= setrlimit(RLIMIT_NPROC, &limit) != 0;
    _exit(failed);
  }
  rows[14] = child > 0; rows[15] = waitpid(child, &status, 0) == child; rows[16] = status;
  rows[17] = getrlimit(RLIMIT_NPROC, &limit); rows[18] = limit.rlim_cur; rows[19] = limit.rlim_max;
  limit = (struct rlimit){2, 2}; rows[20] = setrlimit(RLIMIT_NPROC, &limit);
  limit = (struct rlimit){2, 4}; rows[21] = setrlimit(RLIMIT_NPROC, &limit); rows[22] = errno;
  rows[23] = !getrlimit(RLIMIT_NPROC, &limit) && limit.rlim_cur == 2 && limit.rlim_max == 2;
  return write(1, rows, sizeof(rows)) == sizeof(rows) ? 0 : 91;
}
