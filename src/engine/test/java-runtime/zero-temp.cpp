#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

extern "C" const char* hotspot_temp() __asm__("_ZN2os18get_temp_directoryEv");
int main() {
  uint32_t r[8] = {};
  const char* dir = hotspot_temp();
  r[0] = dir && !strcmp(dir, "/tmp");
  char path[64];
  int length = snprintf(path, sizeof(path), "%s/java-probe-XXXXXX", dir);
  r[1] = length > 0 && length < int(sizeof(path));
  int fd = mkstemp(path);
  r[2] = fd >= 0;
  r[3] = fd >= 0 && write(fd, "ok", 2) == 2;
  r[4] = fd >= 0 && !close(fd);
  r[5] = !access(path, F_OK);
  r[6] = !unlink(path);
  r[7] = access(path, F_OK) == -1;
  return write(1, r, sizeof(r)) == sizeof(r) ? 0 : 1;
}
