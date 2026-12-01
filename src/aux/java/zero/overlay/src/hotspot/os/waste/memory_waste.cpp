#include "precompiled.hpp"
#include "runtime/os.hpp"
#include "runtime/globals.hpp"
#include "runtime/globals_extension.hpp"
#include "utilities/debug.hpp"
#include "wasteMemory.hpp"
#include <errno.h>
#include <sys/mman.h>

char* os::pd_reserve_memory(size_t bytes, bool executable) {
  (void)executable;
  return static_cast<char*>(waste_vm_reserve(bytes, 0, nullptr));
}
char* os::pd_attempt_reserve_memory_at(char* address, size_t bytes, bool executable) {
  (void)executable;
  return static_cast<char*>(waste_vm_reserve(bytes, 0, address));
}
bool os::pd_commit_memory(char* address, size_t bytes, bool executable) {
  return waste_vm_commit(address, bytes, executable);
}
bool os::pd_commit_memory(char* address, size_t bytes, size_t alignment_hint, bool executable) {
  (void)alignment_hint; // No huge-page promotion or host alignment hint exists.
  return pd_commit_memory(address, bytes, executable);
}
void os::pd_commit_memory_or_exit(char* address, size_t bytes, bool executable, const char* message) {
  if (!pd_commit_memory(address, bytes, executable)) vm_exit_out_of_memory(bytes, OOM_MMAP_ERROR, "%s", message);
}
void os::pd_commit_memory_or_exit(char* address, size_t bytes, size_t alignment_hint,
                                bool executable, const char* message) {
  (void)alignment_hint;
  pd_commit_memory_or_exit(address, bytes, executable, message);
}
bool os::pd_uncommit_memory(char* address, size_t bytes, bool executable) {
  (void)executable;
  return waste_vm_uncommit(address, bytes);
}
bool os::pd_release_memory(char* address, size_t bytes) { return waste_vm_release(address, bytes); }
bool os::protect_memory(char* address, size_t bytes, ProtType protection, bool is_committed) {
  (void)is_committed;
  int flags;
  switch (protection) {
    case MEM_PROT_NONE: flags = PROT_NONE; break;
    case MEM_PROT_READ: flags = PROT_READ; break;
    case MEM_PROT_RW: flags = PROT_READ | PROT_WRITE; break;
    case MEM_PROT_RWX: flags = PROT_READ | PROT_WRITE | PROT_EXEC; break;
    default: return false;
  }
  return waste_vm_protect(address, bytes, flags);
}
bool os::guard_memory(char* address, size_t bytes) { return waste_vm_protect(address, bytes, PROT_NONE); }
bool os::unguard_memory(char* address, size_t bytes) {
  return waste_vm_protect(address, bytes, PROT_READ | PROT_WRITE);
}

char* os::pd_attempt_map_memory_to_file_at(char* address, size_t bytes, int fd) {
  return static_cast<char*>(waste_vm_map_file_at(address, bytes, fd));
}
bool os::pd_unmap_memory(char* address, size_t bytes) { return munmap(address, bytes) == 0; }

size_t os::pd_pretouch_memory(void*, void*, size_t page_size) {
  // The common HotSpot loop performs the actual atomic touch of each page.
  return page_size;
}
size_t os::large_page_size() { return 0; }
bool os::can_commit_large_page_memory() { return false; }
bool os::can_execute_large_page_memory() { return false; }
void os::large_page_init() {
  if (UseLargePages) {
    warning("WASTE does not support large pages; using ordinary guest pages");
    FLAG_SET_DEFAULT(UseLargePages, false);
  }
}
char* os::pd_reserve_memory_special(size_t, size_t, size_t, char*, bool) {
  errno = ENOTSUP;
  return nullptr;
}
bool os::pd_release_memory_special(char*, size_t) {
  errno = ENOTSUP;
  return false;
}
