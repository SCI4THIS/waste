/* Licensed under GPL version 2, as provided in the pinned OpenJDK LICENSE. */
#include "wasteErrorSignals.hpp"
#include <errno.h>

static const int error_signals[] = {SIGSEGV, SIGBUS, SIGILL, SIGFPE, SIGTRAP};
static volatile pthread_t reporting_thread;

static void error_set(sigset_t* set) {
  sigemptyset(set);
  for (unsigned i = 0; i < ARRAY_SIZE(error_signals); i++) sigaddset(set, error_signals[i]);
}

int WasteErrorSignals::install(sighandler_t handler) {
  if (!handler || handler == SIG_IGN || handler == SIG_ERR) return -EINVAL;
  int saved = errno;
  sigset_t blocked, previous_mask;
  error_set(&blocked);
  int status = pthread_sigmask(SIG_BLOCK, &blocked, &previous_mask);
  if (status) { errno = saved; return -status; }
  struct sigaction previous[ARRAY_SIZE(error_signals)], action = {};
  action.sa_handler = handler;
  sigfillset(&action.sa_mask);
  action.sa_flags = SA_RESTART;
  unsigned installed = 0;
  for (; installed < ARRAY_SIZE(error_signals); installed++) {
    if (sigaction(error_signals[installed], &action, &previous[installed])) {
      status = errno;
      break;
    }
  }
  if (status)
    while (installed) {
      installed--;
      (void)sigaction(error_signals[installed], &previous[installed], nullptr);
    }
  int restored = pthread_sigmask(SIG_SETMASK, &previous_mask, nullptr);
  errno = saved;
  return status ? -status : -restored;
}

int WasteErrorSignals::unblock() {
  sigset_t errors;
  error_set(&errors);
  return -pthread_sigmask(SIG_UNBLOCK, &errors, nullptr);
}

void WasteErrorSignals::reporting_started() {
  Atomic::release_store(&reporting_thread, pthread_self());
}

int WasteErrorSignals::interrupt_reporter() {
  pthread_t target = Atomic::load_acquire(&reporting_thread);
  return target ? -pthread_kill(target, SIGILL) : -ESRCH;
}
