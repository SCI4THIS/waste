/* Public guest OS identity observations. Canonical WAST owns expectations. */
#include "runtime/atomic.hpp"
#include <errno.h>
#include <stddef.h>
#include <pthread.h>
#include <stdint.h>
#include <string.h>
#include <sys/utsname.h>
#include <unistd.h>

extern "C" void waste_identity_set(unsigned, unsigned, unsigned, unsigned, char*);
static uint32_t rows[96];
static size_t used;
static void record(int64_t value) { rows[used++] = uint32_t(value); }
static void record_bytes(const char* bytes, size_t size) {
  for (size_t i = 0; i < size; i += 4) {
    uint32_t word = 0;
    for (size_t j = 0; j < 4 && i + j < size; j++) word |= uint32_t((unsigned char)bytes[i + j]) << (8 * j);
    record(word);
  }
}
static bool filled(const void* data, size_t size, unsigned char value) {
  const unsigned char* bytes = static_cast<const unsigned char*>(data);
  for (size_t i = 0; i < size; i++) if (bytes[i] != value) return false;
  return true;
}
static bool zero_tails(const struct utsname& value) {
  const char* fields[] = {value.sysname, value.nodename, value.release, value.version, value.machine};
  for (unsigned i = 0; i < 5; i++) {
    size_t length = strnlen(fields[i], WASTE_UTSNAME_FIELD_BYTES);
    if (length == WASTE_UTSNAME_FIELD_BYTES ||
        !filled(fields[i] + length, WASTE_UTSNAME_FIELD_BYTES - length, 0)) return false;
  }
  return true;
}
static void set_name(char* name) { waste_identity_set(getuid(), geteuid(), getgid(), getegid(), name); }
static char name_a[] = "alpha-abcdefghijklmnopqrstuvwxyz";
static char name_b[] = "beta-0123456789-ABCDEFGHIJKLMNOPQRSTUVWXYZ";
static volatile int ready, go;
struct Observer { unsigned calls, invalid; } observers[3];
static unsigned writer_errors;
static void enter() {
  Atomic::inc(&ready);
  while (!Atomic::load_acquire(&go)) usleep(100);
}
static void observe(Observer* observer) {
  for (unsigned i = 0; i < 32; i++) {
    struct utsname value;
    int status = uname(&value);
    observer->calls++;
    if (status || !zero_tails(value) || (strcmp(value.nodename, name_a) && strcmp(value.nodename, name_b)))
      observer->invalid++;
    usleep(100);
  }
}
static void* reader(void* argument) { enter(); observe(static_cast<Observer*>(argument)); return nullptr; }
static void* writer(void*) {
  enter();
  for (unsigned i = 0; i < 64; i++) {
    errno = 0;
    set_name(i & 1 ? name_b : name_a);
    if (errno) writer_errors++;
    usleep(100);
  }
  return nullptr;
}

int main(int, char**) {
  record(sizeof(struct utsname)); record(WASTE_UTSNAME_FIELD_BYTES);
  record(offsetof(struct utsname, nodename)); record(offsetof(struct utsname, release));
  record(offsetof(struct utsname, version)); record(offsetof(struct utsname, machine));
  struct Guarded { uint32_t before; struct utsname value; uint32_t after; } guarded;
  memset(&guarded, 0x5a, sizeof(guarded));
  errno = 71;
  int status = uname(&guarded.value);
  record(status); record(errno); record(guarded.before); record(guarded.after);
  if (status) return 90;
  record(zero_tails(guarded.value));
  record_bytes(guarded.value.sysname, 8); record_bytes(guarded.value.nodename, 8);
  record_bytes(guarded.value.release, 12); record_bytes(guarded.value.version, 20);
  record_bytes(guarded.value.machine, 8);
  record(uname(nullptr)); record(errno);
  char copied[] = "copied-name";
  set_name(copied); copied[0] = '!';
  record(uname(&guarded.value)); record_bytes(guarded.value.nodename, 12);
  char boundary[WASTE_UTSNAME_FIELD_BYTES + 1];
  memset(boundary, 'x', sizeof(boundary)); boundary[WASTE_UTSNAME_FIELD_BYTES - 1] = 0;
  set_name(boundary);
  record(uname(&guarded.value)); record(strlen(guarded.value.nodename));
  record(guarded.value.nodename[WASTE_UTSNAME_FIELD_BYTES - 1]);
  record(!memcmp(guarded.value.nodename, boundary, WASTE_UTSNAME_FIELD_BYTES));
  boundary[WASTE_UTSNAME_FIELD_BYTES - 1] = 'x'; boundary[WASTE_UTSNAME_FIELD_BYTES] = 0;
  set_name(boundary); memset(&guarded, 0x5a, sizeof(guarded));
  record(uname(&guarded.value)); record(errno); record(filled(&guarded, sizeof(guarded), 0x5a));
  set_name(nullptr);
  record(uname(&guarded.value)); record(errno); record(filled(&guarded, sizeof(guarded), 0x5a));
  set_name(name_a);
  pthread_t threads[3];
  int created = pthread_create(&threads[0], nullptr, writer, nullptr);
  record(created); if (created) return 91;
  for (unsigned i = 1; i < 3; i++) {
    created = pthread_create(&threads[i], nullptr, reader, &observers[i]);
    record(created); if (created) return 92;
  }
  while (Atomic::load_acquire(&ready) != 3) usleep(100);
  Atomic::release_store(&go, 1);
  observe(&observers[0]); record(observers[0].calls); record(observers[0].invalid);
  record(pthread_join(threads[1], nullptr)); record(pthread_join(threads[2], nullptr));
  record(pthread_join(threads[0], nullptr));
  record(observers[1].calls + observers[2].calls); record(observers[1].invalid + observers[2].invalid);
  record(writer_errors); record(uname(&guarded.value)); record_bytes(guarded.value.nodename, 44);
  char original[] = "waste"; set_name(original); errno = 73;
  record(uname(&guarded.value)); record_bytes(guarded.value.nodename, 4); record(errno);
  size_t bytes = used * sizeof(rows[0]);
  return write(1, rows, bytes) == ssize_t(bytes) ? 0 : 93;
}
