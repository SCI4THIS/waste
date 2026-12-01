/* Guest OS identity, with the configured image-local hostname. */
#include <errno.h>
#include <string.h>
#include <sys/utsname.h>
#include <unistd.h>

int uname(struct utsname *output) {
  if (!output) { errno = EFAULT; return -1; }
  struct utsname candidate = {0};
  /* There is no numbered WASTE OS release yet. Do not claim the native host
   * kernel's release, CPU or boot date. */
  memcpy(candidate.sysname, "WASTE", sizeof("WASTE"));
  memcpy(candidate.release, "development", sizeof("development"));
  memcpy(candidate.version, "WASTE guest runtime", sizeof("WASTE guest runtime"));
  memcpy(candidate.machine, "wasm32", sizeof("wasm32"));
  if (gethostname(candidate.nodename, sizeof(candidate.nodename))) return -1;
  memcpy(output, &candidate, sizeof(candidate));
  return 0;
}
