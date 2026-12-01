#include <errno.h>
#include <stdint.h>
#include <unistd.h>
#include <waste/memory.h>

struct Observations {
  struct waste_memory_budget first, second;
  uint32_t first_status, preserved_errno, null_status, null_errno;
};
int main() {
  Observations out = {};
  errno = 71;
  out.first_status = waste_get_memory_budget(&out.first);
  out.preserved_errno = errno;
  out.null_status = waste_get_memory_budget(nullptr);
  out.null_errno = errno;
  if (waste_get_memory_budget(&out.second)) return 2;
  return write(1, &out, sizeof(out)) == sizeof(out) ? 0 : 1;
}
