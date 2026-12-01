/* The same public lookup and error boundary against the actual legacy libc. */
#include <dlfcn.h>
#include <errno.h>
#include <stdint.h>
#include <unistd.h>
#include "../../../vfs/root/test/system/java-runtime/lookup-scope.h"
#include "../../../vfs/root/test/system/java-runtime/lookup-relocation.h"
#include "../../../vfs/root/test/system/java-runtime/lookup-group.h"
static uint32_t rows[28 + LOOKUP_SCOPE_WORDS];
int main(int argc, char** argv) {
  if (argc > 1 && !strcmp(argv[1], "group")) {
    uint32_t group[LOOKUP_GROUP_WORDS] = {0};
    lookup_group_observe(group);
    return write(1, group, sizeof(group)) == sizeof(group) ? 0 : 97;
  }
  if (argc > 1 && !strcmp(argv[1], "relocation")) {
    uint32_t relocation[LOOKUP_RELOCATION_WORDS] = {0};
    lookup_relocation_observe(relocation);
    return write(1, relocation, sizeof(relocation)) == sizeof(relocation) ? 0 : 97;
  }
  if (argc > 1 && !strcmp(argv[1], "global-order")) {
    lookup_scope_order(rows);
    return write(1, rows, LOOKUP_ORDER_WORDS * sizeof(*rows)) == LOOKUP_ORDER_WORDS * sizeof(*rows) ? 0 : 97;
  }
  if (argc > 1 && !strcmp(argv[1], "promotion")) {
    lookup_scope_promotion(rows);
    return write(1, rows, LOOKUP_PROMOTION_WORDS * sizeof(*rows)) == LOOKUP_PROMOTION_WORDS * sizeof(*rows) ? 0 : 97;
  }
  rows[0] = dlerror() == 0; errno = 77;
  int (*parse)(const char*) = (int (*)(const char*))dlsym(RTLD_DEFAULT, "atoi");
  rows[1] = parse != 0; rows[2] = parse ? parse("42") == 42 : 0; rows[3] = errno;
  void* process = dlopen(0, RTLD_LAZY); rows[4] = process != 0;
  rows[5] = dlsym(process, "atoi") == (void*)parse; rows[6] = dlclose(process);
  rows[7] = dlsym(process, "atoi") == 0; rows[8] = dlerror() != 0; rows[9] = dlerror() == 0;
  void* library = dlopen("/tmp/java-zero-lookup-legacy.so.wasm", RTLD_NOW | RTLD_GLOBAL);
  rows[10] = library != 0; if (!library) return 90;
  int (*add)(int) = (int (*)(int))dlsym(library, "lookup_add");
  rows[11] = add != 0; rows[12] = add ? add(3) : 0;
  int* value = (int*)dlsym(library, "lookup_data"); rows[13] = value != 0;
  if (!value) return 91;
  rows[14] = *value; *value = 50; rows[15] = add(3);
  rows[16] = dlsym(RTLD_DEFAULT, "lookup_add") == (void*)add;
  rows[26] = dlsym(library, "lookup_hidden") == 0; rows[27] = dlerror() != 0;
  rows[17] = dlclose(library); rows[18] = dlsym(RTLD_DEFAULT, "lookup_add") == 0;
  rows[19] = dlerror() != 0; rows[20] = dlerror() == 0;
  rows[21] = dlsym(RTLD_DEFAULT, "atoi") == (void*)parse;
  rows[22] = dlerror() == 0; rows[23] = errno;
  rows[24] = dlsym(RTLD_DEFAULT, "") == 0; rows[25] = dlerror() != 0;
  lookup_scope_observe(rows + 28);
  return write(1, rows, sizeof(rows)) == sizeof(rows) ? 0 : 92;
}
