/* Actual legacy libc scheduling ABI, including the synchronous-handler bound. */
#include <errno.h>
#include <sched.h>
#include <signal.h>
#include <stdint.h>
#include <unistd.h>

static volatile sig_atomic_t handler_status, handler_errno;
static void handler(int signal) {
  (void)signal;
  int saved = errno;
  handler_status = sched_yield(); handler_errno = errno;
  errno = saved;
}
int main(int argc, char** argv) {
  (void)argc; (void)argv;
  uint32_t rows[9] = {0};
  errno = 77; rows[0] = sched_yield(); rows[1] = errno;
  for (unsigned i = 0; i < 32; i++) {
    if (sched_yield() || errno != 77) rows[2]++;
    rows[3]++;
  }
  rows[4] = sizeof(pthread_t);
  rows[5] = signal(SIGUSR1, handler) == SIG_ERR;
  if (raise(SIGUSR1)) return 90;
  rows[6] = handler_status; rows[7] = handler_errno; rows[8] = errno;
  return write(1, rows, sizeof(rows)) == sizeof(rows) ? 0 : 91;
}
