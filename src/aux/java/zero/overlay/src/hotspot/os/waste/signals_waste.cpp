/* Licensed under GPL version 2, as provided in the pinned OpenJDK LICENSE. */
#include "precompiled.hpp"
#include "jvm.h"
#include "runtime/interfaceSupport.inline.hpp"
#include "runtime/javaThread.hpp"
#include "runtime/os.hpp"
#include "runtime/osThread.hpp"
#include "signals_waste.hpp"
#include "wasteSignalQueue.hpp"
#include "wasteErrorSignals.hpp"

#include <errno.h>

static struct sigaction expected_break;
static volatile int check_break_handler;

int PosixSignals::init() {
  int status = WasteSignalQueue::configure(ReduceSignalUsage);
  if (status) return JNI_ERR;
  if (!ReduceSignalUsage) {
    if (sigaction(SIGQUIT, nullptr, &expected_break)) return JNI_ERR;
    Atomic::store(&check_break_handler, 1);
  }
  return waste_initialize_error_signals() ? JNI_ERR : JNI_OK;
}

void os::signal_notify(int signal) {
  if (ReduceSignalUsage) return;
  int status = WasteSignalQueue::notify(signal);
  guarantee(status == 0, "WASTE signal notification failed: %d", status);
}

int os::signal_wait() {
  int signal;
  {
    JavaThread* thread = JavaThread::current();
    ThreadBlockInVM blocked(thread);
    OSThreadWaitState waiting(thread->osthread(), false);
    signal = WasteSignalQueue::take();
  }
  guarantee(signal > 0, "WASTE signal wait failed: %d", signal);
  return signal;
}

int os::sigexitnum_pd() { return WasteSignalQueue::exit_signal; }

bool PosixSignals::is_sig_ignored(int signal) {
  int result = WasteSignalQueue::ignored(signal);
  guarantee(result >= 0, "WASTE signal query failed: %d", result);
  return result != 0;
}

void* PosixSignals::user_handler() { return WasteSignalQueue::user_handler(); }

void* PosixSignals::install_generic_signal_handler(int signal, void* handler) {
  return WasteSignalQueue::install_handler(signal, handler);
}

void PosixSignals::hotspot_sigmask(Thread* thread) {
  sigset_t previous;
  int status = WasteSignalQueue::set_mask(thread->is_VM_thread(), ReduceSignalUsage, &previous);
  guarantee(status == 0, "WASTE thread signal mask failed: %d", status);
  thread->osthread()->set_caller_sigmask(previous);
}

void PosixSignals::unblock_error_signals() {
  int status = WasteErrorSignals::unblock();
  guarantee(status == 0, "WASTE error signal mask failed: %d", status);
}

bool os::signal_thread(Thread* thread, int signal, const char*) {
  return thread && thread->osthread() && !pthread_kill(thread->osthread()->pthread_id(), signal);
}

static const struct { int number; const char* name; } signal_names[] = {
  {SIGHUP, "SIGHUP"}, {SIGINT, "SIGINT"}, {SIGQUIT, "SIGQUIT"},
  {SIGILL, "SIGILL"}, {SIGTRAP, "SIGTRAP"}, {SIGABRT, "SIGABRT"},
  {SIGBUS, "SIGBUS"}, {SIGFPE, "SIGFPE"}, {SIGKILL, "SIGKILL"},
  {SIGUSR1, "SIGUSR1"}, {SIGSEGV, "SIGSEGV"}, {SIGUSR2, "SIGUSR2"},
  {SIGPIPE, "SIGPIPE"}, {SIGALRM, "SIGALRM"}, {SIGTERM, "SIGTERM"},
  {SIGCHLD, "SIGCHLD"}, {SIGCONT, "SIGCONT"}, {SIGSTOP, "SIGSTOP"},
  {SIGTSTP, "SIGTSTP"}, {SIGTTIN, "SIGTTIN"}, {SIGTTOU, "SIGTTOU"},
  {SIGWINCH, "SIGWINCH"}, {SIGINFO, "SIGINFO"}
};

const char* os::exception_name(int signal, char* buf, size_t size) {
  if (signal < 1 || signal > WasteSignalQueue::signal_count || !buf || !size) return nullptr;
  for (unsigned i = 0; i < ARRAY_SIZE(signal_names); i++) {
    if (signal_names[i].number == signal) {
      jio_snprintf(buf, size, "%s", signal_names[i].name);
      return buf;
    }
  }
  jio_snprintf(buf, size, "SIG%d", signal);
  return buf;
}

int os::get_signal_number(const char* name) {
  if (!name) return -1;
  bool prefix = strncmp(name, "SIG", 3) == 0;
  for (unsigned i = 0; i < ARRAY_SIZE(signal_names); i++) {
    if (!strcmp(name, signal_names[i].name + (prefix ? 0 : 3))) return signal_names[i].number;
  }
  return -1;
}

bool os::signal_sent_by_kill(const void*) { return false; }

void os::print_siginfo(outputStream* st, const void*) {
  st->print_cr("WASTE signal metadata/register context unavailable");
}

void PosixSignals::print_signal_handler(outputStream* st, int signal, char* buf, size_t size) {
  struct sigaction action;
  const char* name = os::exception_name(signal, buf, size);
  if (!name) return;
  if (sigaction(signal, nullptr, &action)) {
    st->print_cr("%s: signal query failed (errno=%d)", name, errno);
    return;
  }
  st->print_cr("%s: guest handler table=" PTR_FORMAT " flags=%#x", name,
              p2i(CAST_FROM_FN_PTR(address, action.sa_handler)), action.sa_flags);
}

void os::print_signal_handlers(outputStream* st, char* buf, size_t size) {
  for (unsigned i = 0; i < ARRAY_SIZE(signal_names); i++)
    PosixSignals::print_signal_handler(st, signal_names[i].number, buf, size);
}

void os::run_periodic_checks(outputStream* st) {
  if (!CheckJNICalls || AllowUserSignalHandlers || ReduceSignalUsage ||
      !Atomic::load(&check_break_handler)) return;
  struct sigaction current;
  if (!sigaction(SIGQUIT, nullptr, &current) &&
      (current.sa_handler != expected_break.sa_handler ||
       current.sa_flags != expected_break.sa_flags ||
       memcmp(&current.sa_mask, &expected_break.sa_mask, sizeof(sigset_t)))) {
    if (Atomic::cmpxchg(&check_break_handler, 1, 0) == 1)
      st->print_cr("Warning: WASTE SIGQUIT handler modified");
  }
}
