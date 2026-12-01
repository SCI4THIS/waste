/* Actual Zero signal queue over guest signals/pthreads; expectations are WAST. */
#include "wasteSignalQueue.hpp"
#include <errno.h>
#include <pthread.h>
#include <semaphore.h>
#include <string.h>
#include <unistd.h>

static uint32_t rows[128];
static unsigned used;
static volatile int custom_seen, worker_error, release_sender;
static pthread_t waiting_thread;
static void record(int value) { rows[used++] = uint32_t(value); }
static void record_mask(const sigset_t& value) {
  for (unsigned i = 0; i < 4; i++) record(value.__bits[i]);
}
static void custom_handler(int signal) { Atomic::store(&custom_seen, signal); }
static int install(int signal, sighandler_t handler) {
  struct sigaction action = {};
  action.sa_handler = handler;
  sigemptyset(&action.sa_mask);
  return sigaction(signal, &action, nullptr);
}
static bool handler_is(int signal, sighandler_t handler) {
  struct sigaction action;
  return !sigaction(signal, nullptr, &action) && action.sa_handler == handler;
}
static const int producer_signals[] = { SIGUSR1, SIGUSR2, SIGALRM, SIGTERM };
static void* producer(void* argument) {
  unsigned index = uintptr_t(argument);
  for (unsigned i = 0; i < 32; i++) {
    int status = WasteSignalQueue::notify(producer_signals[index]);
    if (status) { Atomic::store(&worker_error, status); break; }
    if ((i & 3) == 0) usleep(100);
  }
  return nullptr;
}
static void* signal_sender(void*) {
  while (!Atomic::load_acquire(&release_sender)) usleep(100);
  int status = pthread_kill(waiting_thread, SIGALRM);
  if (status) Atomic::store(&worker_error, status);
  usleep(1000);
  status = pthread_kill(waiting_thread, SIGUSR2);
  if (status) Atomic::store(&worker_error, status);
  return nullptr;
}

int main(int argc, char** argv) {
  if (argc == 2 && !strcmp(argv[1], "park")) {
    if (WasteSignalQueue::initialize()) return 90;
    if (write(1, "ZSIG", 4) != 4) return 91;
    return WasteSignalQueue::take();
  }
  record(WasteSignalQueue::notify(SIGUSR1));
  record(WasteSignalQueue::take());
  record(install(SIGQUIT, custom_handler));
  record(install(SIGPIPE, custom_handler));
  record(WasteSignalQueue::configure(true));
  record(raise(SIGQUIT));
  record(Atomic::load(&custom_seen));
  record(raise(SIGPIPE));
  record(Atomic::load(&custom_seen));
  record(handler_is(SIGQUIT, custom_handler));
  int configured = WasteSignalQueue::configure(false);
  record(configured);
  if (configured) return 92;
  record(handler_is(SIGPIPE, custom_handler));
  record(raise(SIGQUIT));
  record(WasteSignalQueue::take());
  record(WasteSignalQueue::initialize());
  record(WasteSignalQueue::notify(SIGUSR1));
  record(WasteSignalQueue::notify(SIGUSR1));
  record(WasteSignalQueue::notify(SIGUSR2));
  record(WasteSignalQueue::configure(false));
  record(WasteSignalQueue::take());
  record(WasteSignalQueue::take());
  record(WasteSignalQueue::take());
  record(install(SIGPIPE, SIG_DFL));
  record(WasteSignalQueue::configure(false));
  record(WasteSignalQueue::ignored(SIGPIPE));
  record(raise(SIGPIPE));
  void* old = WasteSignalQueue::install_handler(SIGUSR1, WasteSignalQueue::user_handler());
  record(old == CAST_FROM_FN_PTR(void*, SIG_DFL));
  errno = 69;
  if (raise(SIGUSR1)) return 93;
  record(errno);
  record(WasteSignalQueue::take());
  record(errno);
  record(WasteSignalQueue::notify(0));
  record(WasteSignalQueue::notify(WasteSignalQueue::exit_signal + 1));
  record(WasteSignalQueue::install_handler(0, WasteSignalQueue::user_handler()) == (void*)-1);
  record(WasteSignalQueue::ignored(0));

  record(install(SIGHUP, SIG_IGN));
  sigset_t original = {{16903, 1, 1, 0x80000000UL}}, saved, current;
  record(pthread_sigmask(SIG_SETMASK, &original, nullptr));
  record(WasteSignalQueue::set_mask(false, false, &saved));
  record_mask(saved);
  record(pthread_sigmask(SIG_SETMASK, nullptr, &current));
  record_mask(current);
  record(WasteSignalQueue::set_mask(true, false, &saved));
  record_mask(saved);
  record(pthread_sigmask(SIG_SETMASK, nullptr, &current));
  record_mask(current);
  record(WasteSignalQueue::set_mask(false, true, &saved));
  record_mask(saved);
  record(pthread_sigmask(SIG_SETMASK, nullptr, &current));
  record_mask(current);
  sigemptyset(&current);
  record(pthread_sigmask(SIG_SETMASK, &current, nullptr));

  sigset_t blocked;
  sigemptyset(&blocked);
  sigaddset(&blocked, SIGUSR1);
  record(pthread_sigmask(SIG_BLOCK, &blocked, nullptr));
  record(raise(SIGUSR1));
  record(sigpending(&current));
  record(sigismember(&current, SIGUSR1));
  int accepted = 0;
  record(sigwait(&blocked, &accepted));
  record(accepted);
  record(pthread_sigmask(SIG_UNBLOCK, &blocked, nullptr));
  record(WasteSignalQueue::notify(SIGUSR2));
  record(WasteSignalQueue::take());

  pthread_t producers[4];
  for (unsigned i = 0; i < 4; i++) {
    int status = pthread_create(&producers[i], nullptr, producer, (void*)uintptr_t(i));
    record(status);
    if (status) return 94;
  }
  unsigned counts[4] = {}, unexpected = 0;
  for (unsigned i = 0; i < 128; i++) {
    int signal = WasteSignalQueue::take();
    unsigned n;
    for (n = 0; n < 4; n++) if (producer_signals[n] == signal) break;
    if (n < 4) counts[n]++; else unexpected++;
  }
  for (unsigned i = 0; i < 4; i++) record(pthread_join(producers[i], nullptr));
  for (unsigned i = 0; i < 4; i++) record(counts[i]);
  record(unexpected);
  record(Atomic::load(&worker_error));

  record(install(SIGALRM, custom_handler));
  record(WasteSignalQueue::install_handler(SIGUSR2, WasteSignalQueue::user_handler()) ==
         CAST_FROM_FN_PTR(void*, SIG_DFL));
  waiting_thread = pthread_self();
  pthread_t sender;
  int status = pthread_create(&sender, nullptr, signal_sender, nullptr);
  record(status);
  if (status) return 95;
  errno = 71;
  Atomic::release_store(&release_sender, 1);
  record(WasteSignalQueue::take());
  record(errno);
  record(pthread_join(sender, nullptr));
  record(Atomic::load(&custom_seen));
  record(Atomic::load(&worker_error));
  record(WasteSignalQueue::notify(WasteSignalQueue::exit_signal));
  record(WasteSignalQueue::take());
  size_t bytes = used * sizeof(rows[0]);
  return write(1, rows, bytes) == ssize_t(bytes) ? 0 : 96;
}
