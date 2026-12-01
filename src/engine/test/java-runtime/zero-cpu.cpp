#include <errno.h>
#include <pthread.h>
#include <stdint.h>
#include <sys/wait.h>
#include <unistd.h>

// HotSpot supplies this flag in its full VM; the isolated probe owns it.
int ActiveProcessorCount = -1;
extern "C" int hotspot_active_processors() __asm__("_ZN2os22active_processor_countEv");
static void* worker(void*) {
  return reinterpret_cast<void*>(uintptr_t(sysconf(_SC_NPROCESSORS_ONLN)));
}
int main() {
  uint32_t r[14] = {};
  errno = 71;
  r[0] = sysconf(_SC_NPROCESSORS_CONF); r[1] = errno;
  r[2] = sysconf(_SC_NPROCESSORS_ONLN); r[3] = errno;
  r[4] = hotspot_active_processors();
  ActiveProcessorCount = 0; r[5] = hotspot_active_processors();
  ActiveProcessorCount = 7; r[6] = hotspot_active_processors();
  ActiveProcessorCount = -2; r[7] = hotspot_active_processors();
  pthread_t thread; void* value = nullptr;
  r[8] = pthread_create(&thread, nullptr, worker, nullptr);
  r[9] = pthread_join(thread, &value); r[10] = uintptr_t(value);
  pid_t child = fork();
  if (!child) _exit(hotspot_active_processors() == 1 && sysconf(_SC_NPROCESSORS_ONLN) == 1 ? 0 : 1);
  int status = -1; r[11] = child > 0 && waitpid(child, &status, 0) == child;
  r[12] = status; r[13] = hotspot_active_processors();
  return write(1, r, sizeof(r)) == sizeof(r) ? 0 : 1;
}
