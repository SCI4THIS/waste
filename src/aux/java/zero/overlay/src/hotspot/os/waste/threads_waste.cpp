/* Licensed under GPL version 2, as provided in the pinned OpenJDK LICENSE. */
#include "precompiled.hpp"
#include "memory/allocation.inline.hpp"
#include "os_posix.hpp"
#include "runtime/javaThread.hpp"
#include "runtime/mutexLocker.hpp"
#include "runtime/os.hpp"
#include "runtime/osThread.hpp"
#include "runtime/thread.inline.hpp"
#include "signals_waste.hpp"
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <pthread.h>
#include <unistd.h>
#include <waste/thread.h>

struct waste_stack_sample {
  uint64_t tid;
  uintptr_t low;
  uintptr_t high;
  uintptr_t lowest_pointer;
};

static waste_stack_sample stack_samples[WASTE_THREAD_MAX];
static volatile int stack_metrics_state;

static void report_stack_samples() {
  for (unsigned i = 0; i < WASTE_THREAD_MAX; i++) {
    waste_stack_sample* sample = &stack_samples[i];
    uint64_t tid = __atomic_load_n(&sample->tid, __ATOMIC_ACQUIRE);
    uintptr_t pointer = __atomic_load_n(&sample->lowest_pointer, __ATOMIC_ACQUIRE);
    if (!tid || !pointer) continue;
    uintptr_t low = __atomic_load_n(&sample->low, __ATOMIC_RELAXED);
    uintptr_t high = __atomic_load_n(&sample->high, __ATOMIC_RELAXED);
    if (pointer < low || pointer > high) continue;
    fprintf(stderr, "WASTE_JAVA_STACK tid=%llu span=%lu observed=%lu low=%08lx high=%08lx pointer=%08lx\n",
            static_cast<unsigned long long>(tid),
            static_cast<unsigned long>(high - low),
            static_cast<unsigned long>(high - pointer),
            static_cast<unsigned long>(low), static_cast<unsigned long>(high),
            static_cast<unsigned long>(pointer));
  }
}

static bool stack_metrics_enabled() {
  int state = __atomic_load_n(&stack_metrics_state, __ATOMIC_ACQUIRE);
  if (state == 2) return true;
  if (state == 3) return false;
  int expected = 0;
  if (__atomic_compare_exchange_n(&stack_metrics_state, &expected, 1, false,
                                  __ATOMIC_ACQ_REL, __ATOMIC_ACQUIRE)) {
    const char* value = getenv("WASTE_STACK_METRICS");
    bool enabled = value && value[0] == '1' && value[1] == '\0';
    if (enabled && atexit(report_stack_samples) != 0) enabled = false;
    __atomic_store_n(&stack_metrics_state, enabled ? 2 : 3, __ATOMIC_RELEASE);
    return enabled;
  }
  while ((state = __atomic_load_n(&stack_metrics_state, __ATOMIC_ACQUIRE)) == 1) {}
  return state == 2;
}

static void observe_stack(const waste_thread_info* info) {
  if (!stack_metrics_enabled()) return;
  uint64_t tid = info->tid;
  uintptr_t low = (uintptr_t)info->stack_low;
  uintptr_t high = (uintptr_t)info->stack_high;
  uintptr_t pointer = (uintptr_t)info->stack_pointer;
  if (!tid || pointer < low || pointer > high) return;
  waste_stack_sample* sample = nullptr;
  for (unsigned i = 0; i < WASTE_THREAD_MAX; i++) {
    uint64_t owner = __atomic_load_n(&stack_samples[i].tid, __ATOMIC_ACQUIRE);
    if (owner == tid) { sample = &stack_samples[i]; break; }
    if (!owner) {
      uint64_t empty = 0;
      if (__atomic_compare_exchange_n(&stack_samples[i].tid, &empty, tid, false,
                                      __ATOMIC_ACQ_REL, __ATOMIC_ACQUIRE)) {
        sample = &stack_samples[i];
        __atomic_store_n(&sample->low, low, __ATOMIC_RELAXED);
        __atomic_store_n(&sample->high, high, __ATOMIC_RELAXED);
        __atomic_store_n(&sample->lowest_pointer, pointer, __ATOMIC_RELEASE);
        break;
      }
    }
  }
  if (!sample) return;
  uintptr_t previous = __atomic_load_n(&sample->lowest_pointer, __ATOMIC_RELAXED);
  while (pointer < previous &&
         !__atomic_compare_exchange_n(&sample->lowest_pointer, &previous, pointer, false,
                                     __ATOMIC_RELEASE, __ATOMIC_RELAXED)) {}
}

static bool current_stack(waste_thread_info* info) {
  int saved = errno;
  int status = waste_get_thread_info(0, info);
  if (!status) observe_stack(info);
  errno = saved;
  return !status;
}

address os::current_stack_base() {
  waste_thread_info info;
  return current_stack(&info) ? (address)info.stack_high : nullptr;
}

size_t os::current_stack_size() {
  waste_thread_info info;
  return current_stack(&info) ? (uintptr_t)info.stack_high - (uintptr_t)info.stack_low : 0;
}

address os::current_stack_pointer() {
  // A sample of the guest compiler stack global, including the query's own
  // call frame. Native host frames and registers have no guest representation.
  waste_thread_info info;
  return current_stack(&info) ? (address)info.stack_pointer : nullptr;
}

int os::current_process_id() { return getpid(); }
os_thread_id_t os::current_thread_id() { return pthread_self(); }

// Zero's 32-bit baseline, before shared set_minimum_stack_sizes() adds and
// aligns the VM guard/shadow zones. Guard/TLS arena pages are additional.
size_t os::_compiler_thread_min_stack_allowed = 64 * K;
size_t os::_java_thread_min_stack_allowed = 64 * K;
size_t os::_vm_internal_thread_min_stack_allowed = 64 * K;

size_t os::Posix::default_stack_size(os::ThreadType type) {
  return type == os::compiler_thread ? 2 * M : 512 * K;
}

void os::setup_fpu() {
  // Wasm floating-point semantics do not expose a native FPU control register.
}

static void* thread_native_entry(void* value) {
  Thread* thread = static_cast<Thread*>(value);
  thread->initialize_thread_current();
  OSThread* osthread = thread->osthread();
  Monitor* sync = osthread->startThread_lock();
  waste_thread_info info;
  bool initialized = current_stack(&info);
  if (initialized) {
    thread->record_stack_base_and_size();
    osthread->set_thread_id(info.tid);
    PosixSignals::hotspot_sigmask(thread);
  }
  {
    MutexLocker ml(sync, Mutex::_no_safepoint_check_flag);
    osthread->set_state(initialized ? INITIALIZED : ZOMBIE);
    sync->notify_all();
    if (initialized) {
      while (osthread->get_state() == INITIALIZED) sync->wait_without_safepoint_check();
    }
  }
  if (!initialized) {
    // The parent may free OSThread after it observes ZOMBIE under the monitor.
    // No further access to that object is permitted after releasing the lock.
    Thread::clear_thread_current();
    return nullptr;
  }
  thread->call_run();
  // call_run may delete both Thread and OSThread. Do not access either here.
  return nullptr;
}

bool os::create_thread(Thread* thread, ThreadType type, size_t requested) {
  assert(thread->osthread() == nullptr, "caller responsible");
  OSThread* osthread = new (std::nothrow) OSThread();
  if (osthread == nullptr) return false;
  osthread->set_thread_type(type);
  osthread->set_state(ALLOCATED);
  thread->set_osthread(osthread);
  pthread_attr_t attr;
  int status = pthread_attr_init(&attr);
  if (!status) {
    size_t stack_size = os::Posix::get_initial_stack_size(type, requested);
    status = pthread_attr_setdetachstate(&attr, PTHREAD_CREATE_DETACHED);
    if (!status) status = pthread_attr_setstacksize(&attr, stack_size);
    // WASTE allocates guard and TLS pages outside the requested C-stack span.
    if (!status) status = pthread_attr_setguardsize(&attr, os::vm_page_size());
    pthread_t tid = 0;
    if (!status) status = pthread_create(&tid, &attr, thread_native_entry, thread);
    int destroyed = pthread_attr_destroy(&attr);
    guarantee(destroyed == 0, "WASTE pthread attributes could not be released: %d", destroyed);
    if (!status) osthread->set_pthread_id(tid);
  }
  if (!status) {
    Monitor* sync = osthread->startThread_lock();
    MutexLocker ml(sync, Mutex::_no_safepoint_check_flag);
    while (osthread->get_state() == ALLOCATED) sync->wait_without_safepoint_check();
    if (osthread->get_state() == INITIALIZED) return true;
    assert(osthread->get_state() == ZOMBIE, "failed child initialization");
  }
  thread->set_osthread(nullptr);
  delete osthread;
  return false;
}

bool os::create_main_thread(JavaThread* thread) {
  // JNI_CreateJavaVM may be called by any tracked guest pthread.
  return create_attached_thread(thread);
}

bool os::create_attached_thread(JavaThread* thread) {
  DEBUG_ONLY(thread->verify_not_published();)
  waste_thread_info info;
  if (!current_stack(&info)) return false;
  OSThread* osthread = new (std::nothrow) OSThread();
  if (osthread == nullptr) return false;
  osthread->set_thread_id(info.tid);
  osthread->set_pthread_id(pthread_self());
  osthread->set_state(RUNNABLE);
  thread->set_osthread(osthread);
  PosixSignals::hotspot_sigmask(thread);
  return true;
}

void os::pd_start_thread(Thread* thread) {
  OSThread* osthread = thread->osthread();
  Monitor* sync = osthread->startThread_lock();
  MutexLocker ml(sync, Mutex::_no_safepoint_check_flag);
  assert(osthread->get_state() == RUNNABLE, "start follows the shared RUNNABLE transition");
  sync->notify_all();
}

void os::free_thread(OSThread* osthread) {
  assert(osthread != nullptr && Thread::current()->osthread() == osthread, "current thread only");
  sigset_t previous = osthread->caller_sigmask();
  int status = pthread_sigmask(SIG_SETMASK, &previous, nullptr);
  guarantee(status == 0, "WASTE caller signal mask could not be restored: %d", status);
  delete osthread;
}
