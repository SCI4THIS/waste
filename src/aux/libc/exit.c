/* Process-image-owned exit registrations, shared by C and compiler C++ ABI calls.
 * The normal evaluator owns callback calls and their yielded continuations. */
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <stdint.h>
#include "include/mutation.h"
#include "include/callback-admission.h"
#ifdef WASTE_SHARED_MEMORY_V1
#include <pthread.h>
#include <waste/wait.h>
extern void __waste_tls_dtors_run(void);
extern int __waste_thread_bind_finalizer(void);
static pthread_mutex_t registrations_mutex = PTHREAD_MUTEX_INITIALIZER;
/* Unlike the registry lock, dispatch ownership spans resumable callbacks.
 * Recursion belongs to the same finalizer; competing drains wait outside
 * mutation scopes so they cannot reverse callback invocation order. */
static pthread_mutex_t finalizations_mutex = {._type = PTHREAD_MUTEX_RECURSIVE};
void __waste_mutex_after_fork(pthread_mutex_t *, pthread_t)
    __attribute__((visibility("hidden")));
extern int exit_retain_callback(uint32_t, uint32_t, uint32_t)
    __attribute__((import_module("waste_kernel"), import_name("callback_retain_exit_v1")));
extern int exit_publish_callback(uint32_t)
    __attribute__((import_module("waste_kernel"), import_name("callback_publish_exit_v1")));
extern int exit_claim_callback(uint32_t)
    __attribute__((import_module("waste_kernel"), import_name("callback_claim_exit_v1")));
extern int exit_release_callback(uint32_t)
    __attribute__((import_module("waste_kernel"), import_name("callback_release_v1")));
#endif

typedef struct exit_registration {
  struct exit_registration *next;
  void (*destructor)(void *);
  void (*callback)(void);
  void *argument;
  void *dso;
#ifdef WASTE_SHARED_MEMORY_V1
  uint32_t pin;
  pthread_t owner;
#endif
} exit_registration;

static exit_registration *registrations;
static int registrations_closed;
#ifdef WASTE_SHARED_MEMORY_V1
/* Claimed callbacks retain their nodes/leases until invocation returns. The
 * child can discard a vanished peer's interest without following its stack. */
static exit_registration *running;
#endif

static int admissions_enter(void) {
#ifdef WASTE_SHARED_MEMORY_V1
  return __waste_callback_admission_enter();
#else
  return 0;
#endif
}
static void admissions_leave(int token) {
#ifdef WASTE_SHARED_MEMORY_V1
  __waste_callback_admission_leave(token);
#else
  (void)token;
#endif
}

/* Only list publication/claiming belongs inside this scope. Allocation,
 * deallocation and foreign callbacks must remain outside the registry lock. */
static void registrations_enter(void) {
#ifdef WASTE_SHARED_MEMORY_V1
  for (;;) {
    if (waste_kernel_mutation_enter_v1()) __builtin_trap();
    int status = pthread_mutex_trylock(&registrations_mutex);
    if (!status) return;
    if (waste_kernel_mutation_leave_v1()) __builtin_trap();
    if (status != EBUSY) __builtin_trap();
    status = waste_wait_word(&registrations_mutex._state, 1, WASTE_WAIT_CLOCK_NONE, 0);
    if (status && status != -EAGAIN && status != -EINTR) __builtin_trap();
  }
#endif
}
static void registrations_leave(void) {
#ifdef WASTE_SHARED_MEMORY_V1
  if (pthread_mutex_unlock(&registrations_mutex) || waste_kernel_mutation_leave_v1()) __builtin_trap();
#endif
}

#ifdef WASTE_SHARED_MEMORY_V1
static void release_callback(exit_registration *entry) {
  if (entry->pin && exit_release_callback(entry->pin)) __builtin_trap();
  entry->pin = 0;
}

void __waste_exit_after_fork(pthread_t survivor) {
  __waste_mutex_after_fork(&registrations_mutex, survivor);
  __waste_mutex_after_fork(&finalizations_mutex, survivor);
  exit_registration *discarded = NULL;
  registrations_enter();
  exit_registration **link = &running;
  while (*link) {
    exit_registration *entry = *link;
    if (entry->owner == survivor) { link = &entry->next; continue; }
    *link = entry->next;
    release_callback(entry);
    entry->next = discarded;
    discarded = entry;
  }
  registrations_leave();
  while (discarded) {
    exit_registration *next = discarded->next;
    free(discarded);
    discarded = next;
  }
}
#endif

static int register_entry(exit_registration *entry) {
  registrations_enter();
  if (registrations_closed) { registrations_leave(); return -1; }
  entry->next = registrations;
  registrations = entry;
#ifdef WASTE_SHARED_MEMORY_V1
  /* Publication and the engine's ready bit commit under the same short scope.
   * The provisional lease already keeps code/data alive during allocation. */
  if (entry->pin && exit_publish_callback(entry->pin)) __builtin_trap();
#endif
  registrations_leave();
  return 0;
}

static int retain_entry(exit_registration *entry, uintptr_t callback) {
#ifdef WASTE_SHARED_MEMORY_V1
  int finalizing = __atomic_load_n(&finalizations_mutex._state, __ATOMIC_ACQUIRE) == 1 &&
      __atomic_load_n(&finalizations_mutex._owner, __ATOMIC_RELAXED) == pthread_self();
  int pin = exit_retain_callback((uint32_t)callback, (uint32_t)(uintptr_t)entry->dso, finalizing);
  if (pin < 0) { errno = pin == -ENOSPC ? ENOMEM : -pin; return -1; }
  entry->pin = (uint32_t)pin;
#else
  (void)entry; (void)callback;
#endif
  return 0;
}

static void finalizations_enter(void) {
#ifdef WASTE_SHARED_MEMORY_V1
  for (;;) {
    if (waste_kernel_mutation_enter_v1()) __builtin_trap();
    int status = pthread_mutex_trylock(&finalizations_mutex);
    if (waste_kernel_mutation_leave_v1()) __builtin_trap();
    if (!status) return;
    if (status != EBUSY) __builtin_trap();
    status = waste_wait_word(&finalizations_mutex._state, 1, WASTE_WAIT_CLOCK_NONE, 0);
    if (status && status != -EAGAIN && status != -EINTR) __builtin_trap();
  }
#endif
}
static void finalizations_leave(void) {
#ifdef WASTE_SHARED_MEMORY_V1
  if (waste_kernel_mutation_enter_v1() || pthread_mutex_unlock(&finalizations_mutex) ||
      waste_kernel_mutation_leave_v1()) __builtin_trap();
#endif
}

#ifdef WASTE_SHARED_MEMORY_V1
/* The driver has discarded the exited routine's evaluators before entering
 * this hook. Retire its claimed callbacks without invoking them again and
 * release every recursive dispatch interest before user cleanup can wait. */
__attribute__((visibility("hidden")))
void __waste_exit_thread_finalize(void) {
  pthread_t self = pthread_self();
  if (__atomic_load_n(&finalizations_mutex._state, __ATOMIC_ACQUIRE) != 1 ||
      __atomic_load_n(&finalizations_mutex._owner, __ATOMIC_RELAXED) != self) return;
  int admission = admissions_enter();
  exit_registration *discarded = NULL;
  registrations_enter();
  exit_registration **link = &running;
  while (*link) {
    exit_registration *entry = *link;
    if (entry->owner != self) { link = &entry->next; continue; }
    *link = entry->next;
    release_callback(entry);
    entry->next = discarded;
    discarded = entry;
  }
  registrations_leave();
  while (discarded) {
    exit_registration *next = discarded->next;
    free(discarded);
    discarded = next;
  }
  if (waste_kernel_mutation_enter_v1()) __builtin_trap();
  do {
    if (pthread_mutex_unlock(&finalizations_mutex)) __builtin_trap();
  } while (__atomic_load_n(&finalizations_mutex._state, __ATOMIC_RELAXED) == 1 &&
           __atomic_load_n(&finalizations_mutex._owner, __ATOMIC_RELAXED) == self);
  if (waste_kernel_mutation_leave_v1()) __builtin_trap();
  admissions_leave(admission);
}
#endif

/* The engine initializes a new image's heap only after exec commits. Nodes
   from the discarded heap must neither be freed nor invoked in that image.
   This hook is bootstrap-only; shared allocator initialization rejects reset
   of a live heap. No thread/callback can be running at this boundary. */
void waste_exit_reset(void) {
  registrations = NULL;
  registrations_closed = 0;
#ifdef WASTE_SHARED_MEMORY_V1
  running = NULL;
#endif
}

int __cxa_atexit(void (*destructor)(void *), void *argument, void *dso) {
  exit_registration *entry;
  if (!destructor) { errno = EINVAL; return -1; }
  int admission = admissions_enter();
  entry = malloc(sizeof(*entry));
  if (!entry) { admissions_leave(admission); errno = ENOMEM; return -1; }
  *entry = (exit_registration){.destructor = destructor, .argument = argument, .dso = dso};
  if (retain_entry(entry, (uintptr_t)destructor)) { free(entry); admissions_leave(admission); return -1; }
  if (register_entry(entry)) {
#ifdef WASTE_SHARED_MEMORY_V1
    release_callback(entry);
#endif
    free(entry); admissions_leave(admission); errno = ENOMEM; return -1;
  }
  admissions_leave(admission);
  return 0;
}

int __waste_dso_atexit(void (*callback)(void), void *dso) {
  exit_registration *entry;
  if (!callback) { errno = EINVAL; return -1; }
  int admission = admissions_enter();
  entry = malloc(sizeof(*entry));
  if (!entry) { admissions_leave(admission); errno = ENOMEM; return -1; }
  *entry = (exit_registration){.callback = callback, .dso = dso};
  if (retain_entry(entry, (uintptr_t)callback)) { free(entry); admissions_leave(admission); return -1; }
  if (register_entry(entry)) {
#ifdef WASTE_SHARED_MEMORY_V1
    release_callback(entry);
#endif
    free(entry); admissions_leave(admission); errno = ENOMEM; return -1;
  }
  admissions_leave(admission);
  return 0;
}

int atexit(void (*callback)(void)) { return __waste_dso_atexit(callback, NULL); }

void __cxa_finalize(void *dso) {
#ifdef WASTE_SHARED_MEMORY_V1
  int bound = 0;
#endif
  finalizations_enter();
  for (;;) {
    registrations_enter();
    exit_registration **link = &registrations;
    while (*link && dso && (*link)->dso != dso) link = &(*link)->next;
    if (!*link) { registrations_leave(); finalizations_leave(); return; }
#ifdef WASTE_SHARED_MEMORY_V1
    if (!bound) {
      /* Empty drains have no binding side effect. Bind outside mutation and
       * rescan so a concurrent registration retains normal LIFO ordering.
       * A caller's private custom dispatcher keeps its existing contract. */
      registrations_leave();
      int status = __waste_thread_bind_finalizer();
      if (status && status != -EBUSY) __builtin_trap();
      bound = 1;
      continue;
    }
#endif
    exit_registration entry = **link;
    exit_registration *removed = *link;
    *link = entry.next;
#ifdef WASTE_SHARED_MEMORY_V1
    if (removed->pin && exit_claim_callback(removed->pin)) __builtin_trap();
    removed->owner = pthread_self();
    removed->next = running;
    running = removed;
#endif
    registrations_leave();
#ifndef WASTE_SHARED_MEMORY_V1
    free(removed);
#endif
    /* Retire before calling: recursive finalization cannot repeat this entry.
       Start a fresh search afterwards, including registrations by callbacks. */
    if (entry.destructor) entry.destructor(entry.argument);
    else entry.callback();
#ifdef WASTE_SHARED_MEMORY_V1
    int admission = admissions_enter();
    registrations_enter();
    exit_registration **active = &running;
    while (*active && *active != removed) active = &(*active)->next;
    if (!*active) __builtin_trap();
    *active = removed->next;
    release_callback(removed);
    registrations_leave();
    free(removed);
    admissions_leave(admission);
#endif
  }
}

_Noreturn void exit(int status) {
#ifdef WASTE_SHARED_MEMORY_V1
  __waste_tls_dtors_run();
#endif
  finalizations_enter();
  for (;;) {
    __cxa_finalize(NULL);
    registrations_enter();
    /* Registration can race the finalizer's empty scan. Seal admission in
     * the same publication critical section, or drain its newly added work. */
    if (!registrations) {
      registrations_closed = 1;
      registrations_leave();
      break;
    }
    registrations_leave();
  }
  fflush(NULL);
  _Exit(status);
}
