#include "wasteMemory.hpp"
#include <errno.h>
#include <stdint.h>
#include <sys/mman.h>
#include <unistd.h>

static_assert(sizeof(uintptr_t) == 4, "WASTE Zero uses wasm32 addresses");

static size_t waste_page_size() {
  int page = getpagesize();
  return page > 0 ? size_t(page) : 0;
}
static bool waste_page_range(void* address, size_t bytes) {
  size_t page = waste_page_size();
  if (!page || !address || !bytes || uintptr_t(address) % page || bytes % page ||
      uint64_t(uintptr_t(address)) + bytes > uint64_t(UINTPTR_MAX) + 1) {
    errno = EINVAL;
    return false;
  }
  return true;
}
void* waste_vm_reserve(size_t bytes, size_t alignment, void* requested) {
  size_t page = waste_page_size();
  if (!alignment) alignment = page;
  if (!page || !bytes || bytes % page || alignment < page ||
      alignment % page || (alignment & (alignment - 1)) ||
      (requested && uintptr_t(requested) % alignment)) {
    errno = EINVAL;
    return nullptr;
  }
  int flags = MAP_PRIVATE | MAP_ANONYMOUS | MAP_NORESERVE;
  if (requested) {
    void* result = mmap(requested, bytes, PROT_NONE, flags | MAP_FIXED_NOREPLACE, -1, 0);
    return result == MAP_FAILED ? nullptr : result;
  }
  size_t slack = alignment - page;
  if (bytes > SIZE_MAX - slack) { errno = ENOMEM; return nullptr; }
  size_t total = bytes + slack;
  void* result = mmap(nullptr, total, PROT_NONE, flags, -1, 0);
  if (result == MAP_FAILED) return nullptr;
  uint64_t aligned = (uint64_t(uintptr_t(result)) + alignment - 1) & ~(uint64_t(alignment) - 1);
  size_t leading = size_t(aligned - uintptr_t(result));
  size_t trailing = total - leading - bytes;
  if (aligned > UINTPTR_MAX) {
    munmap(result, total); errno = ENOMEM; return nullptr;
  }
  if (leading && munmap(result, leading)) {
    int saved = errno;
    munmap(result, total);
    errno = saved;
    return nullptr;
  }
  if (trailing && munmap(reinterpret_cast<void*>(uintptr_t(aligned + bytes)), trailing)) {
    int saved = errno;
    // The prefix is already free and may have been reused by another thread.
    // Retire only the part of the reservation that this operation still owns.
    munmap(reinterpret_cast<void*>(uintptr_t(aligned)), bytes + trailing);
    errno = saved;
    return nullptr;
  }
  return reinterpret_cast<void*>(uintptr_t(aligned));
}
int waste_vm_commit(void* address, size_t bytes, int executable) {
  return waste_page_range(address, bytes) &&
      mprotect(address, bytes, PROT_READ | PROT_WRITE | (executable ? PROT_EXEC : 0)) == 0;
}
int waste_vm_uncommit(void* address, size_t bytes) {
  return waste_page_range(address, bytes) &&
      mmap(address, bytes, PROT_NONE, MAP_PRIVATE | MAP_ANONYMOUS | MAP_FIXED | MAP_NORESERVE,
           -1, 0) == address;
}
int waste_vm_release(void* address, size_t bytes) {
  return waste_page_range(address, bytes) && munmap(address, bytes) == 0;
}
int waste_vm_protect(void* address, size_t bytes, int protection) {
  return waste_page_range(address, bytes) && mprotect(address, bytes, protection) == 0;
}
void* waste_vm_map_file_at(void* address, size_t bytes, int fd) {
  if (!waste_page_range(address, bytes)) return nullptr;
  if (fd < 0) { errno = EBADF; return nullptr; }
  void* result = mmap(address, bytes, PROT_READ | PROT_WRITE,
                      MAP_SHARED | MAP_FIXED, fd, 0);
  return result == MAP_FAILED ? nullptr : result;
}
