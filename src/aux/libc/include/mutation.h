#ifndef WASTE_LIBC_MUTATION_H
#define WASTE_LIBC_MUTATION_H

/* Private shared-libc scheduler ABI. Never suppress host pump or cancellation
 * checks: the engine defers only peers in this process and caught handlers.
 * No blocking, process mutation or nonlocal exit is allowed until leave. */
#ifdef WASTE_SHARED_MEMORY_V1
extern int waste_kernel_mutation_enter_v1(void)
    __attribute__((import_module("waste_kernel"), import_name("mutation_enter_v1")));
extern int waste_kernel_mutation_leave_v1(void)
    __attribute__((import_module("waste_kernel"), import_name("mutation_leave_v1")));
#endif

#endif
