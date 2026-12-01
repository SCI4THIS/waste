/* Compiled public scheduling observations; canonical WAST owns expectations. */
#include "runtime/atomic.hpp"
#include <errno.h>
#include <pthread.h>
#include <sched.h>
#include <setjmp.h>
#include <signal.h>
#include <stdint.h>
#include <string.h>
#include <unistd.h>

static volatile unsigned turn;
static unsigned payload;
static int (*volatile indirect_yield)() = sched_yield;
static struct Participant { unsigned index, rounds, bad, yields; } participants[3];
static void participate(Participant* participant) {
  errno = 50 + participant->index;
  for (unsigned i = 0; i < 32; i++) {
    while (Atomic::load_acquire(&turn) != participant->index) {
      if (sched_yield() || errno != int(50 + participant->index)) participant->bad++;
      participant->yields++;
    }
    unsigned previous = 6 * i + participant->index * (participant->index + 1) / 2;
    if (payload != previous) participant->bad++;
    payload += participant->index + 1;
    participant->rounds++;
    Atomic::release_store(&turn, (participant->index + 1) % 3);
    int status = i & 1 ? indirect_yield() : sched_yield();
    if (status || errno != int(50 + participant->index)) participant->bad++;
    participant->yields++;
  }
}
static void* worker(void* data) { participate(static_cast<Participant*>(data)); return nullptr; }
static volatile sig_atomic_t caught, handler_status, handler_errno;
static volatile sig_atomic_t jumping;
static sigjmp_buf jump_environment;
static volatile unsigned jump_ready;
static pthread_t jump_target, sender;
static int kill_status;
static uint32_t rows[36];
static void handler(int) {
  int saved = errno;
  handler_status = sched_yield(); handler_errno = errno; caught++;
  errno = saved;
  if (jumping) { jumping = 0; siglongjmp(jump_environment, 23); }
}
static void* send_signal(void*) {
  while (!Atomic::load_acquire(&jump_ready)) if (sched_yield()) return reinterpret_cast<void*>(1);
  kill_status = pthread_kill(jump_target, SIGUSR1);
  return nullptr;
}

int main(int argc, char** argv) {
  if (argc == 2 && !strcmp(argv[1], "park")) {
    if (write(1, "YILD", 4) != 4) return 90;
    for (;;) if (sched_yield()) return 91;
  }
  errno = 77; rows[0] = sched_yield(); rows[1] = errno;
  pthread_t threads[2];
  for (unsigned i = 0; i < 3; i++) participants[i].index = i;
  for (unsigned i = 0; i < 2; i++) {
    rows[2 + i] = pthread_create(&threads[i], nullptr, worker, &participants[i + 1]);
    if (rows[2 + i]) return 92;
  }
  participate(&participants[0]);
  for (unsigned i = 0; i < 2; i++) rows[4 + i] = pthread_join(threads[i], nullptr);
  rows[6] = payload; rows[7] = Atomic::load(&turn);
  for (unsigned i = 0; i < 3; i++) {
    rows[8 + i] = participants[i].rounds;
    rows[11 + i] = participants[i].bad;
    rows[14 + i] = participants[i].yields >= 32;
  }
  rows[17] = signal(SIGUSR1, handler) == SIG_ERR;
  errno = 77;
  rows[18] = raise(SIGUSR1); rows[19] = caught;
  rows[20] = handler_status; rows[21] = handler_errno; rows[22] = errno;
  rows[23] = sched_yield(); rows[24] = errno;
  rows[25] = sizeof(pthread_t);
  rows[26] = participants[0].rounds + participants[1].rounds + participants[2].rounds;
  jump_target = pthread_self();
  rows[27] = pthread_create(&sender, nullptr, send_signal, nullptr);
  if (rows[27]) return 94;
  errno = 77;
  int recovered = sigsetjmp(jump_environment, 1);
  if (!recovered) {
    jumping = 1;
    Atomic::release_store(&jump_ready, 1u);
    for (;;) if (sched_yield()) return 95;
  }
  rows[28] = recovered;
  rows[29] = pthread_join(sender, nullptr);
  rows[30] = kill_status;
  rows[31] = caught;
  rows[32] = sched_yield(); rows[33] = errno;
  rows[34] = handler_status; rows[35] = handler_errno;
  return write(1, rows, sizeof(rows)) == sizeof(rows) ? 0 : 93;
}
