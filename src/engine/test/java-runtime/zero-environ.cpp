#include <errno.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include <sys/wait.h>
#include <unistd.h>
#include <waste/environment.h>

// Link the actual target os::get_environ function without pulling in VM startup.
extern "C" char** hotspot_get_environ() __asm__("_ZN2os11get_environEv");
static bool contains(char** entries, const char* expected) {
  for (; entries && *entries; ++entries) if (!strcmp(*entries, expected)) return true;
  return false;
}
int main() {
  uint32_t r[12] = {};
  char*** location = waste_environ_location();
  r[0] = location && hotspot_get_environ() == *location;
  r[1] = setenv("WASTE_LOCATION_PROBE", "parent", 1);
  r[2] = contains(hotspot_get_environ(), "WASTE_LOCATION_PROBE=parent");
  r[3] = location == waste_environ_location() && *location == hotspot_get_environ();
  char** saved = *location;
  char entry[] = "WASTE_BORROWED=yes"; char* borrowed[] = {entry, nullptr};
  *location = borrowed;
  r[4] = hotspot_get_environ() == borrowed;
  r[5] = getenv("WASTE_BORROWED") && !strcmp(getenv("WASTE_BORROWED"), "yes");
  *location = saved;
  r[6] = contains(hotspot_get_environ(), "WASTE_LOCATION_PROBE=parent");
  pid_t child = fork();
  if (!child) {
    if (setenv("WASTE_LOCATION_PROBE", "child", 1)) _exit(2);
    _exit(contains(hotspot_get_environ(), "WASTE_LOCATION_PROBE=child") ? 0 : 3);
  }
  int status = -1;
  r[7] = child > 0; r[8] = child > 0 && waitpid(child, &status, 0) == child;
  r[9] = status;
  r[10] = contains(hotspot_get_environ(), "WASTE_LOCATION_PROBE=parent");
  r[11] = !unsetenv("WASTE_LOCATION_PROBE");
  return write(1, r, sizeof(r)) == sizeof(r) ? 0 : 1;
}
