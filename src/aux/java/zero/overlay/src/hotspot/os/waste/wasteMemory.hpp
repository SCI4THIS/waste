#ifndef OS_WASTE_WASTEMEMORY_HPP
#define OS_WASTE_WASTEMEMORY_HPP

#include <stddef.h>

// Target-private POSIX memory backend, also linked into the compiled port probe.
extern "C" {
void* waste_vm_reserve(size_t bytes, size_t alignment, void* requested);
int waste_vm_commit(void* address, size_t bytes, int executable);
int waste_vm_uncommit(void* address, size_t bytes);
int waste_vm_release(void* address, size_t bytes);
int waste_vm_protect(void* address, size_t bytes, int protection);
void* waste_vm_map_file_at(void* address, size_t bytes, int fd);
}

#endif
