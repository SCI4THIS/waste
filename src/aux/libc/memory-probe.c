#include <waste/memory.h>
#include <errno.h>

extern int waste_kernel_probe_read32_v1(const void *, uint32_t *)
    __attribute__((import_module("waste_kernel"), import_name("probe_read32_v1")));
extern int waste_kernel_memory_budget_v1(void *, uint32_t)
    __attribute__((import_module("waste_kernel"), import_name("memory_budget_v1")));

_Static_assert(sizeof(struct waste_memory_budget) == WASTE_MEMORY_BUDGET_BYTES, "memory budget ABI");

int waste_probe_read32(const void *source, uint32_t *output) {
    int status = waste_kernel_probe_read32_v1(source, output);
    if (status < 0) { errno = -status; return -1; }
    return 0;
}

int waste_get_memory_budget(struct waste_memory_budget *output) {
    int status = waste_kernel_memory_budget_v1(output, sizeof(*output));
    if (status < 0) { errno = -status; return -1; }
    return 0;
}
