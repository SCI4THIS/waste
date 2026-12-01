/* Licensed under GPL version 2, as provided in the pinned OpenJDK LICENSE. */
#include <errno.h>
#include <pthread.h>
#include <stdint.h>
#include <stdlib.h>
#include <unistd.h>
#include <waste/wait.h>

extern "C" int guard_mutation_enter()
    __attribute__((import_module("waste_kernel"), import_name("mutation_enter_v1")));
extern "C" int guard_mutation_leave()
    __attribute__((import_module("waste_kernel"), import_name("mutation_leave_v1")));
extern "C" int guard_once_begin()
    __attribute__((import_module("waste_kernel"), import_name("once_begin_v1")));
extern "C" int guard_once_end()
    __attribute__((import_module("waste_kernel"), import_name("once_end_v1")));
extern "C" int guard_once_wait()
    __attribute__((import_module("waste_kernel"), import_name("once_wait_v1")));

// Itanium's 64-bit guard has a completion byte at offset zero. The aligned
// first word remains zero in that byte while initialization is pending, so
// compiler-generated fast paths cannot confuse a claim with completion.
static constexpr uint32_t pending = 0x100;
struct GuardAttempt {
  __waste_cleanup_frame cleanup;
  volatile uint32_t* word;
  GuardAttempt* previous;
  bool claimed;
};
static __thread GuardAttempt* active_guards;
[[noreturn]] static void guard_failure(const char* message, size_t length) {
  (void)write(2, message, length);
  abort();
}
#define GUARD_FAILURE(message) guard_failure(message, sizeof(message) - 1)

static void release_claim(GuardAttempt* attempt, bool complete) {
  if (guard_mutation_enter()) __builtin_trap();
  __atomic_store_n(attempt->word, complete ? 1u : 0u, __ATOMIC_RELEASE);
  attempt->claimed = false;
  if (guard_once_end() || waste_wake_word(attempt->word, UINT32_MAX) < 0 || guard_mutation_leave())
    __builtin_trap();
}

static void abort_cleanup(void* value) {
  auto attempt = static_cast<GuardAttempt*>(value);
  int saved = errno;
  bool claimed = attempt->claimed;
  if (claimed) release_claim(attempt, false);
  if (active_guards == attempt) active_guards = attempt->previous;
  else if (claimed) __builtin_trap();
  free(attempt);
  errno = saved;
}

extern "C" int __cxa_guard_acquire(void* guard) {
  int saved = errno;
  if (!guard || (uintptr_t(guard) & 3)) GUARD_FAILURE("C++ guard alignment\n");
  auto word = reinterpret_cast<volatile uint32_t*>(guard);
  for (;;) {
    uint32_t state = __atomic_load_n(word, __ATOMIC_ACQUIRE);
    if (state == 1) { errno = saved; return 0; }
    if (state == pending) {
      for (GuardAttempt* p = active_guards; p; p = p->previous)
        if (p->word == word && p->claimed) GUARD_FAILURE("C++ guard recursive initialization\n");
      int status = waste_wait_word(word, pending, WASTE_WAIT_CLOCK_NONE, 0);
      if (status && status != -EAGAIN && status != -EINTR) GUARD_FAILURE("C++ guard wait failed\n");
      continue;
    }
    if (state != 0) GUARD_FAILURE("C++ guard invalid state\n");
    auto attempt = static_cast<GuardAttempt*>(malloc(sizeof(GuardAttempt)));
    if (!attempt) GUARD_FAILURE("C++ guard allocation failed\n");
    *attempt = {{0}, word, active_guards, false};
    __waste_cleanup_push(&attempt->cleanup, abort_cleanup, attempt);
    if (guard_mutation_enter()) __builtin_trap();
    state = __atomic_load_n(word, __ATOMIC_RELAXED);
    int status = state ? 0 : guard_once_begin();
    if (!state && !status) {
      active_guards = attempt;
      attempt->claimed = true;
      __atomic_store_n(word, pending, __ATOMIC_RELAXED);
      if (guard_mutation_leave()) __builtin_trap();
      errno = saved;
      return 1;
    }
    if (guard_mutation_leave()) __builtin_trap();
    __waste_cleanup_pop(&attempt->cleanup, 0);
    free(attempt);
    if (status == -EAGAIN) {
      if (guard_once_wait()) GUARD_FAILURE("C++ guard fork wait failed\n");
    } else if (status) GUARD_FAILURE("C++ guard admission failed\n");
  }
}

static void finish_guard(void* guard, bool complete) {
  int saved = errno;
  GuardAttempt* attempt = active_guards;
  if (!attempt || attempt->word != reinterpret_cast<volatile uint32_t*>(guard) || !attempt->claimed)
    GUARD_FAILURE("C++ guard release by nonowner\n");
  release_claim(attempt, complete);
  __waste_cleanup_pop(&attempt->cleanup, 0);
  active_guards = attempt->previous;
  free(attempt);
  errno = saved;
}

extern "C" void __cxa_guard_release(void* guard) { finish_guard(guard, true); }
extern "C" void __cxa_guard_abort(void* guard) { finish_guard(guard, false); }
