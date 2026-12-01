/*
 * WASTE signal dispatch over the guest pthread/semaphore ABI.
 * Licensed under GPL version 2, as provided in the pinned OpenJDK LICENSE.
 */
#include "wasteSignalQueue.hpp"
#include <errno.h>
#include <pthread.h>
#include <semaphore.h>
#include <stdlib.h>

static pthread_once_t queue_once = PTHREAD_ONCE_INIT;
static sem_t queue_wakeup;
static volatile int queue_ready, queue_error, queue_consumer, handlers_enabled;
static volatile uint32_t queue_pending[WasteSignalQueue::exit_signal + 1];

static void initialize_queue() {
  if (sem_init(&queue_wakeup, 0, 0)) {
    Atomic::store(&queue_error, errno);
    return;
  }
  Atomic::release_store(&queue_ready, 1);
}

int WasteSignalQueue::initialize() {
  int status = pthread_once(&queue_once, initialize_queue);
  if (status) return -status;
  status = Atomic::load_acquire(&queue_error);
  return status ? -status : 0;
}

static int post_wakeup() {
  int saved = errno;
  int status = sem_post(&queue_wakeup) ? -errno : 0;
  errno = saved;
  if (status) Atomic::store(&queue_error, -status);
  return status;
}

int WasteSignalQueue::notify(int signal) {
  if (signal < 1 || signal > exit_signal) return -EINVAL;
  if (!Atomic::load_acquire(&queue_ready)) return -EINVAL;
  uint32_t value;
  do {
    value = Atomic::load(&queue_pending[signal]);
    if (value == UINT32_MAX) {
      Atomic::store(&queue_error, EOVERFLOW);
      (void)post_wakeup();
      return -EOVERFLOW;
    }
  } while (Atomic::cmpxchg(&queue_pending[signal], value, value + 1) != value);
  return post_wakeup();
}

static int take_notification() {
  int status;
  do { status = sem_wait(&queue_wakeup); } while (status && errno == EINTR);
  if (status) return -errno;
  for (;;) {
    int error = Atomic::load(&queue_error);
    if (error) return -error;
    for (int signal = 1; signal <= WasteSignalQueue::exit_signal; signal++) {
      uint32_t count = Atomic::load(&queue_pending[signal]);
      if (count && Atomic::cmpxchg(&queue_pending[signal], count, count - 1) == count)
        return signal;
    }
    // The token guarantees a pending occurrence. A concurrent producer may
    // change a count during CAS; rescan without consuming a second token.
  }
}

int WasteSignalQueue::take() {
  if (!Atomic::load_acquire(&queue_ready)) return -EINVAL;
  if (Atomic::cmpxchg(&queue_consumer, 0, 1) != 0) return -EBUSY;
  int saved = errno;
  int result = take_notification();
  errno = saved;
  Atomic::store(&queue_consumer, 0);
  return result;
}

static void user_signal_handler(int signal) {
  int saved = errno;
  if (Atomic::load_acquire(&handlers_enabled) && WasteSignalQueue::notify(signal))
    abort();
  errno = saved;
}

void* WasteSignalQueue::user_handler() {
  return CAST_FROM_FN_PTR(void*, user_signal_handler);
}

void* WasteSignalQueue::install_handler(int signal, void* handler) {
  struct sigaction action = {}, previous;
  sigfillset(&action.sa_mask);
  action.sa_flags = SA_RESTART;
  action.sa_handler = CAST_TO_FN_PTR(sighandler_t, handler);
  if (sigaction(signal, &action, &previous)) return (void*)-1;
  return CAST_FROM_FN_PTR(void*, previous.sa_handler);
}

int WasteSignalQueue::ignored(int signal) {
  struct sigaction action;
  if (sigaction(signal, nullptr, &action)) return -errno;
  return action.sa_handler == SIG_IGN;
}

int WasteSignalQueue::configure(bool reduced) {
  if (reduced) {
    Atomic::release_store(&handlers_enabled, 0);
    return 0;
  }
  struct sigaction old_pipe, old_break;
  if (sigaction(SIGPIPE, nullptr, &old_pipe) || sigaction(SIGQUIT, nullptr, &old_break))
    return -errno;
  int status = initialize();
  if (status) return status;
  Atomic::release_store(&handlers_enabled, 1);
  bool changed_pipe = old_pipe.sa_handler == SIG_DFL;
  if ((changed_pipe && install_handler(SIGPIPE, CAST_FROM_FN_PTR(void*, SIG_IGN)) == (void*)-1) ||
      install_handler(SIGQUIT, user_handler()) == (void*)-1) {
    int error = errno;
    if (changed_pipe) (void)sigaction(SIGPIPE, &old_pipe, nullptr);
    (void)sigaction(SIGQUIT, &old_break, nullptr);
    Atomic::release_store(&handlers_enabled, 0);
    return -error;
  }
  return 0;
}

int WasteSignalQueue::set_mask(bool vm_thread, bool reduced, sigset_t* saved) {
  sigset_t previous, desired;
  int status = pthread_sigmask(SIG_SETMASK, nullptr, &previous);
  if (status) return -status;
  desired = previous;
  if (!reduced) {
    const int shutdown[] = { SIGHUP, SIGINT, SIGTERM };
    for (unsigned i = 0; i < sizeof(shutdown) / sizeof(shutdown[0]); i++) {
      int ignored_signal = ignored(shutdown[i]);
      if (ignored_signal < 0) return ignored_signal;
      if (!ignored_signal) sigdelset(&desired, shutdown[i]);
    }
    if (vm_thread) sigdelset(&desired, SIGQUIT);
    else sigaddset(&desired, SIGQUIT);
    status = pthread_sigmask(SIG_SETMASK, &desired, nullptr);
    if (status) return -status;
  }
  if (saved) *saved = previous;
  return 0;
}
