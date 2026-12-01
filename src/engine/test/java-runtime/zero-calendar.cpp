/* Observations over the public guest calendar ABI; expectations are WAST. */
#include "runtime/atomic.hpp"
#include <errno.h>
#include <limits.h>
#include <pthread.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include <sys/times.h>
#include <time.h>
#include <unistd.h>
#include <wchar.h>

static uint32_t rows[160];
static size_t used;
static void record(int64_t value) { rows[used++] = uint32_t(value); }
static void record_bytes(const void* data, size_t size) {
  const unsigned char* bytes = static_cast<const unsigned char*>(data);
  for (size_t i = 0; i < size; i += 4) {
    uint32_t word = 0;
    for (size_t j = 0; j < 4 && i + j < size; j++) word |= uint32_t(bytes[i + j]) << (j * 8);
    record(word);
  }
}
static bool unchanged(const void* data, size_t size) {
  const unsigned char* bytes = static_cast<const unsigned char*>(data);
  for (size_t i = 0; i < size; i++) if (bytes[i] != 0x5a) return false;
  return true;
}
static struct Worker {
  time_t epoch;
  char* pointer;
  unsigned char text[28];
  int reentrant;
} workers[2];
static volatile int ready, release_workers;
static void* calendar_worker(void* argument) {
  Worker* worker = static_cast<Worker*>(argument);
  worker->pointer = ctime(&worker->epoch);
  char separate[26];
  time_t other = 946684800;
  worker->reentrant = ctime_r(&other, separate) == separate;
  Atomic::inc(&ready);
  while (!Atomic::load_acquire(&release_workers)) usleep(100);
  if (worker->pointer) memcpy(worker->text, worker->pointer, 26);
  return nullptr;
}

int main(int, char**) {
  record(sizeof(struct tm)); record(sizeof(clock_t)); record(sizeof(struct tms)); record(MB_CUR_MAX);
  time_t epoch = 0, negative = -1;
  char guarded[28]; memset(guarded, 0x5a, sizeof(guarded));
  errno = 77;
  record(ctime_r(&negative, guarded + 1) == guarded + 1); record(errno);
  record_bytes(guarded, sizeof(guarded));
  char* held = ctime(&epoch); record(held != nullptr);
  struct tm value;
  if (!gmtime_r(&epoch, &value) || !held) return 90;
  record(asctime(&value) == held);
  char snapshot[26]; memcpy(snapshot, held, 26);
  record(ctime_r(&negative, guarded + 1) && !memcmp(snapshot, held, 26));
  time_t distant = INT64_MAX;
  memset(guarded, 0x5a, sizeof(guarded));
  record(ctime_r(&distant, guarded + 1) == nullptr); record(errno); record(unchanged(guarded, sizeof(guarded)));
  value.tm_wday = -1;
  record(asctime_r(&value, guarded + 1) == nullptr); record(errno); record(unchanged(guarded, sizeof(guarded)));
  value.tm_wday = 4; value.tm_year = INT_MAX;
  record(asctime_r(&value, guarded + 1) == nullptr); record(errno);
  value.tm_year = INT_MIN;
  record(asctime_r(&value, guarded + 1) == nullptr); record(errno);
  record(ctime_r(nullptr, guarded + 1) == nullptr); record(errno);
  record(asctime_r(&value, nullptr) == nullptr); record(errno);

  if (!gmtime_r(&negative, &value)) return 91;
  char narrow[12] = {};
  record(strftime(narrow, sizeof(narrow), "%Z %z", &value)); record_bytes(narrow, sizeof(narrow));
  wchar_t wide[64] = {};
  errno = 77;
  record(wcsftime(wide, 64, L"\u03bb %Y-%m-%d %H:%M:%S %Z %z", &value));
  char utf8[40] = {};
  record(wcstombs(utf8, wide, sizeof(utf8))); record_bytes(utf8, sizeof(utf8));
  record(wide[0]); record(errno);
  wchar_t boundary[34]; memset(boundary, 0x5a, sizeof(boundary));
  record(wcsftime(boundary + 1, 0, L"%Z", &value)); record(unchanged(boundary, sizeof(boundary)));
  record(wcsftime(boundary + 1, 32, L"\u03bb %Y-%m-%d %H:%M:%S %Z %z", &value));
  record(wcsftime(boundary + 1, 31, L"\u03bb %Y-%m-%d %H:%M:%S %Z %z", &value));
  record(boundary[0] == wchar_t(0x5a5a5a5a) && boundary[33] == wchar_t(0x5a5a5a5a));
  record(wcsftime(wide, 64, L"%", &value));
  record(strftime(narrow, sizeof(narrow), "%", &value));
  value.tm_mon = -1;
  record(strftime(narrow, sizeof(narrow), "%b", &value)); record(errno);
  value.tm_wday = -1;
  record(wcsftime(wide, 64, L"%a", &value)); record(errno);
  value.tm_year = INT_MAX;
  char year[16] = {};
  record(strftime(year, sizeof(year), "%Y", &value)); record_bytes(year, sizeof(year));

  const wchar_t runes[] = { L'A', 0x20ac, 0x1f600, 0 };
  errno = 77;
  record(wcstombs(nullptr, runes, 0)); record(errno);
  char encoded[12]; memset(encoded, 0x5a, sizeof(encoded));
  record(wcstombs(encoded + 1, runes, 8)); record_bytes(encoded, sizeof(encoded));
  memset(encoded, 0x5a, sizeof(encoded));
  record(wcstombs(encoded + 1, runes, 7)); record_bytes(encoded, sizeof(encoded));
  const wchar_t* cursor = reinterpret_cast<const wchar_t*>(uintptr_t(0xfffffffc));
  record(wcsrtombs(encoded, &cursor, 0, nullptr)); record(uintptr_t(cursor) == 0xfffffffc);
  cursor = runes;
  mbstate_t state = {};
  record(wcsrtombs(nullptr, &cursor, 0, &state)); record(cursor == runes);
  record(wcsrtombs(encoded, &cursor, 2, &state)); record(cursor == runes + 1);
  record(wcsrtombs(encoded, &cursor, 8, &state)); record(cursor == nullptr); record(errno);
  const wchar_t invalid[] = { L'A', 0xd800, 0 };
  memset(encoded, 0x5a, sizeof(encoded));
  record(wcstombs(encoded + 1, invalid, 8)); record(errno); record_bytes(encoded, sizeof(encoded));

  struct tms ticks; memset(&ticks, 0x5a, sizeof(ticks));
  record(times(&ticks)); record(errno); record(unchanged(&ticks, sizeof(ticks)));
  record(sysconf(_SC_CLK_TCK)); record(errno);
  pthread_t threads[2];
  workers[0].epoch = epoch; workers[1].epoch = negative;
  for (unsigned i = 0; i < 2; i++) {
    int status = pthread_create(&threads[i], nullptr, calendar_worker, &workers[i]);
    record(status); if (status) return 92;
  }
  while (Atomic::load_acquire(&ready) != 2) usleep(100);
  (void)ctime(&negative);
  Atomic::release_store(&release_workers, 1);
  for (unsigned i = 0; i < 2; i++) record(pthread_join(threads[i], nullptr));
  record(workers[0].pointer && workers[1].pointer && workers[0].pointer != workers[1].pointer &&
         workers[0].pointer != held && workers[1].pointer != held);
  for (unsigned i = 0; i < 2; i++) {
    record_bytes(workers[i].text, sizeof(workers[i].text)); record(workers[i].reentrant);
  }
  record(MB_LEN_MAX);
  size_t bytes = used * sizeof(rows[0]);
  return write(1, rows, bytes) == ssize_t(bytes) ? 0 : 93;
}
