#include "wasteMemory.hpp"
#include <errno.h>
#include <fcntl.h>
#include <stdint.h>
#include <stdio.h>
#include <signal.h>
#include <sys/mman.h>
#include <sys/wait.h>
#include <unistd.h>

static uint32_t rows[256];
static unsigned used;
static void record(int64_t value) { rows[used++] = uint32_t(value); }
static bool file_bus(volatile uint8_t* address, bool writing) {
  pid_t child = fork();
  if (!child) {
    if (writing) *address = 99;
    else { volatile uint8_t value = *address; (void)value; }
    _exit(0);
  }
  int status = -1;
  return child > 0 && waitpid(child, &status, 0) == child &&
      WIFSIGNALED(status) && WTERMSIG(status) == SIGBUS;
}
static int file_eof_observations() {
  size_t page = getpagesize();
  int fd = open("/tmp/zero-memory-eof", O_CREAT | O_RDWR | O_TRUNC, 0600);
  record(fd >= 0); if (fd < 0) return 105;
  record(ftruncate(fd, page + 8) == 0);
  uint8_t byte = 71;
  record(pwrite(fd, &byte, 1, 0) == 1 && pwrite(fd, &byte, 1, page) == 1);
  auto shared = static_cast<volatile uint8_t*>(mmap(nullptr, 3 * page,
      PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0));
  record(shared != MAP_FAILED); if (shared == MAP_FAILED) return 106;
  auto private_copy = static_cast<volatile uint8_t*>(mmap(nullptr, 3 * page,
      PROT_READ | PROT_WRITE, MAP_PRIVATE, fd, 0));
  record(private_copy != MAP_FAILED); if (private_copy == MAP_FAILED) return 107;
  auto offset_alias = static_cast<volatile uint8_t*>(mmap(nullptr, 2 * page,
      PROT_READ | PROT_WRITE, MAP_SHARED, fd, page));
  record(offset_alias != MAP_FAILED); if (offset_alias == MAP_FAILED) return 108;
  record(shared[0] == 71 && shared[page] == 71 && shared[page + 8] == 0 &&
      shared[2 * page - 1] == 0 && private_copy[page] == 71 && private_copy[page + 8] == 0);
  record(offset_alias[0] == 71 && offset_alias[8] == 0 && offset_alias[page - 1] == 0);
  record(file_bus(shared + 2 * page, false));
  record(file_bus(private_copy + 2 * page, false));
  record(file_bus(offset_alias + page, true));
  shared[page + 8] = 88;
  record(msync(const_cast<uint8_t*>(shared) + page, 1, MS_SYNC) == 0 &&
      lseek(fd, 0, SEEK_END) == off_t(page + 8));
  record(ftruncate(fd, 2) == 0 && shared[0] == 71 && shared[1] == 0 && shared[2] == 0);
  record(file_bus(shared + page, false));
  record(file_bus(private_copy + page, true));
  record(file_bus(offset_alias, false));
  shared[500] = 89;
  record(msync(const_cast<uint8_t*>(shared), 3 * page, MS_SYNC) == 0 && lseek(fd, 0, SEEK_END) == 2);
  record(ftruncate(fd, 2 * page + 8) == 0 && shared[500] == 0 && shared[page] == 0 &&
      shared[2 * page] == 0 && offset_alias[page] == 0);
  byte = 72;
  record(pwrite(fd, &byte, 1, 2 * page) == 1 && shared[2 * page] == 72 && offset_alias[page] == 72);
  record(ftruncate(fd, 0) == 0 && msync(const_cast<uint8_t*>(shared), 3 * page, MS_SYNC) == 0 &&
      lseek(fd, 0, SEEK_END) == 0);
  record(file_bus(shared, false));
  record(file_bus(private_copy, false));
  record(munmap(const_cast<uint8_t*>(offset_alias), 2 * page) == 0 &&
      munmap(const_cast<uint8_t*>(private_copy), 3 * page) == 0 &&
      munmap(const_cast<uint8_t*>(shared), 3 * page) == 0);
  auto empty_shared = static_cast<volatile uint8_t*>(mmap(nullptr, page,
      PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0));
  record(empty_shared != MAP_FAILED); if (empty_shared == MAP_FAILED) return 109;
  auto empty_private = static_cast<volatile uint8_t*>(mmap(nullptr, page,
      PROT_READ | PROT_WRITE, MAP_PRIVATE, fd, 0));
  record(empty_private != MAP_FAILED); if (empty_private == MAP_FAILED) return 110;
  record(file_bus(empty_shared, false) && file_bus(empty_private, true));
  record(ftruncate(fd, 4) == 0 && empty_shared[0] == 0 && empty_private[0] == 0);
  byte = 73;
  record(pwrite(fd, &byte, 1, 0) == 1 && empty_shared[0] == 73);
  record(munmap(const_cast<uint8_t*>(empty_shared), page) == 0 &&
      munmap(const_cast<uint8_t*>(empty_private), page) == 0 && close(fd) == 0 &&
      unlink("/tmp/zero-memory-eof") == 0);
  return 0;
}
static int file_cache_observations() {
  size_t page = getpagesize();
  int fd = open("/tmp/zero-memory-cache", O_CREAT | O_RDWR | O_TRUNC, 0600);
  record(fd >= 0); if (fd < 0) return 111;
  uint8_t byte = 81;
  record(ftruncate(fd, 17) == 0 && pwrite(fd, &byte, 1, 0) == 1);
  auto first = static_cast<volatile uint8_t*>(mmap(nullptr, 1,
      PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0));
  record(first != MAP_FAILED); if (first == MAP_FAILED) return 112;
  first[17] = 99;
  errno = 77;
  record(mmap(const_cast<uint8_t*>(first), 1, PROT_READ,
      MAP_SHARED | MAP_FIXED_NOREPLACE, fd, 0) == MAP_FAILED && errno == EEXIST && first[17] == 99);
  auto private_copy = static_cast<volatile uint8_t*>(mmap(nullptr, 1,
      PROT_READ | PROT_WRITE, MAP_PRIVATE, fd, 0));
  if (private_copy == MAP_FAILED) return 113;
  record(private_copy[17] == 0 && first[17] == 99);
  auto alias = static_cast<volatile uint8_t*>(mmap(nullptr, 1, PROT_READ, MAP_SHARED, fd, 0));
  if (alias == MAP_FAILED) return 114;
  record(alias[17] == 0 && first[17] == 0 && alias[0] == 81 && first[0] == 81);
  first[17] = 98; errno = 77;
  record(mmap(nullptr, 1, PROT_READ, MAP_SHARED, -1, 0) == MAP_FAILED && errno == EBADF && first[17] == 98);
  record(close(fd) == 0 && unlink("/tmp/zero-memory-cache") == 0 &&
      msync(const_cast<uint8_t*>(first), 1, MS_SYNC) == 0 && alias[0] == 81);
  record(munmap(const_cast<uint8_t*>(first), page) == 0 &&
      munmap(const_cast<uint8_t*>(alias), page) == 0 &&
      munmap(const_cast<uint8_t*>(private_copy), page) == 0);
  return 0;
}
static int file_hook_observations() {
  size_t page = getpagesize();
  int fd = open("/tmp/zero-memory-hook", O_CREAT | O_RDWR | O_TRUNC, 0600);
  record(fd >= 0); if (fd < 0) return 124;
  uint32_t first = 601, second = 602;
  record(ftruncate(fd, 2 * page) == 0 && pwrite(fd, &first, 4, 0) == 4 &&
      pwrite(fd, &second, 4, page) == 4);
  int readonly = open("/tmp/zero-memory-hook", O_RDONLY, 0);
  record(readonly >= 0); if (readonly < 0) return 125;
  void* base = waste_vm_reserve(2 * page, 2 * page, nullptr);
  record(base && uintptr_t(base) % (2 * page) == 0); if (!base) return 126;
  auto words = static_cast<volatile uint32_t*>(base);
  int committed = waste_vm_commit(base, 2 * page, 0);
  record(committed); if (!committed) return 127;
  words[0] = 700; words[page / 4] = 701;
  errno = 77;
  record(!waste_vm_map_file_at(base, 2 * page, readonly) && errno == EACCES &&
      words[0] == 700 && words[page / 4] == 701);
  errno = 77;
  record(!waste_vm_map_file_at(base, 2 * page, -1) && errno == EBADF && words[0] == 700);
  errno = 77;
  record(!waste_vm_map_file_at(static_cast<char*>(base) + 1, page, fd) &&
      errno == EINVAL && words[0] == 700);
  errno = 77;
  record(!waste_vm_map_file_at(base, page + 1, fd) && errno == EINVAL && words[0] == 700);
  errno = 77;
  void* mapped = waste_vm_map_file_at(base, 2 * page, fd);
  record(mapped == base && errno == 77 && words[0] == 601 && words[page / 4] == 602);
  if (mapped != base) return 128;
  words[0] = 800; first = 0; second = 801;
  record(pread(fd, &first, 4, 0) == 4 && first == 800 &&
      pwrite(fd, &second, 4, page) == 4 && words[page / 4] == 801);
  record(close(readonly) == 0 && close(fd) == 0 && unlink("/tmp/zero-memory-hook") == 0 &&
      words[0] == 800 && words[page / 4] == 801);
  record(waste_vm_release(base, 2 * page));
  void* reused = waste_vm_reserve(2 * page, page, base);
  record(reused == base && waste_vm_commit(reused, 2 * page, 0) &&
      words[0] == 0 && words[page / 4] == 0 && waste_vm_release(reused, 2 * page));
  return 0;
}
static int file_fixed_observations() {
  size_t page = getpagesize();
  int fd = open("/tmp/zero-memory-fixed", O_CREAT | O_RDWR | O_TRUNC, 0600);
  record(fd >= 0); if (fd < 0) return 115;
  uint32_t a = 101, b = 202, c = 303;
  record(ftruncate(fd, 3 * page) == 0 && pwrite(fd, &a, 4, 0) == 4 &&
      pwrite(fd, &b, 4, page) == 4 && pwrite(fd, &c, 4, 2 * page) == 4);
  void* base = reinterpret_cast<void*>(uintptr_t(0x90000000u));
  auto words = static_cast<volatile uint32_t*>(mmap(base, 3 * page,
      PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS | MAP_FIXED_NOREPLACE, -1, 0));
  record(words == base); if (words == MAP_FAILED) return 116;
  void* middle = const_cast<uint32_t*>(words + page / 4);
  words[0] = 11; words[page / 4] = 22; words[page / 2] = 33;
  void* replaced = mmap(middle, page, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_FIXED, fd, page);
  record(replaced == middle); if (replaced == MAP_FAILED) return 117;
  record(words[0] == 11 && words[page / 4] == 202 && words[page / 2] == 33);
  words[page / 4] = 220; b = 0;
  record(pread(fd, &b, 4, page) == 4 && b == 202);
  int gates[2]; record(pipe(gates) == 0);
  pid_t child = fork();
  if (!child) {
    close(gates[1]); char token = 0;
    bool ok = read(gates[0], &token, 1) == 1 && words[0] == 11 &&
        words[page / 4] == 220 && words[page / 2] == 33;
    _exit(ok ? 0 : 1);
  }
  record(child > 0); if (child < 0) return 118;
  close(gates[0]);
  replaced = mmap(base, 3 * page, PROT_READ | PROT_WRITE, MAP_SHARED | MAP_FIXED, fd, 0);
  record(replaced == base);
  record(write(gates[1], "q", 1) == 1 && close(gates[1]) == 0);
  int status = -1;
  record(waitpid(child, &status, 0) == child && status == 0);
  if (replaced == MAP_FAILED) return 119;
  record(words[0] == 101 && words[page / 4] == 202 && words[page / 2] == 303);
  auto alias = static_cast<volatile uint32_t*>(mmap(nullptr, page, PROT_READ | PROT_WRITE, MAP_SHARED, fd, page));
  record(alias != MAP_FAILED); if (alias == MAP_FAILED) return 120;
  words[page / 4] = 222; b = 0;
  record(alias[0] == 222 && pread(fd, &b, 4, page) == 4 && b == 222);
  a = 111;
  record(pwrite(fd, &a, 4, 0) == 4 && words[0] == 111);
  int readonly = open("/tmp/zero-memory-fixed", O_RDONLY, 0);
  record(readonly >= 0); if (readonly < 0) return 121;
  record(mmap(middle, page, PROT_READ, MAP_SHARED | MAP_FIXED, readonly, page) == middle &&
      words[page / 4] == 222);
  errno = 77;
  record(mprotect(middle, page, PROT_READ | PROT_WRITE) == -1 && errno == EACCES && words[page / 4] == 222);
  errno = 77;
  record(mmap(middle, page, PROT_READ | PROT_WRITE, MAP_SHARED | MAP_FIXED, readonly, page) == MAP_FAILED &&
      errno == EACCES && words[page / 4] == 222);
  record(mmap(middle, page, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_FIXED, readonly, page) == middle);
  words[page / 4] = 223; b = 0;
  record(pread(fd, &b, 4, page) == 4 && b == 222 && alias[0] == 222);
  record(mmap(base, page, PROT_NONE, MAP_PRIVATE | MAP_FIXED, fd, 0) == base);
  int protected_result = mprotect(base, page, PROT_READ);
  record(protected_result == 0 && words[0] == 111); if (protected_result) return 122;
  replaced = mmap(middle, 2 * page, PROT_READ | PROT_WRITE, MAP_SHARED | MAP_ANONYMOUS | MAP_FIXED, -1, 0);
  record(replaced == middle); if (replaced == MAP_FAILED) return 123;
  record(words[page / 4] == 0);
  child = fork();
  if (!child) { words[page / 2] = 449; _exit(0); }
  status = -1;
  record(child > 0 && waitpid(child, &status, 0) == child && status == 0 &&
      words[page / 4] == 0 && words[page / 2] == 449 && words[0] == 111);
  volatile uint32_t canary = 1234;
  void* stack_page = reinterpret_cast<void*>(uintptr_t(&canary) & ~(uintptr_t(page) - 1));
  errno = 77;
  record(mmap(stack_page, page, PROT_READ, MAP_PRIVATE | MAP_FIXED, fd, 0) == MAP_FAILED &&
      errno == EINVAL && canary == 1234);
  record(munmap(const_cast<uint32_t*>(alias), page) == 0 && ftruncate(fd, 17) == 0);
  record(mmap(base, page, PROT_READ | PROT_WRITE, MAP_SHARED | MAP_FIXED, fd, 0) == base && words[0] == 111);
  auto bytes = static_cast<volatile uint8_t*>(base); bytes[17] = 88;
  record(mmap(base, 1, PROT_READ | PROT_WRITE, MAP_SHARED | MAP_FIXED, fd, 0) == base &&
      words[0] == 111 && bytes[17] == 0);
  record(close(readonly) == 0 && close(fd) == 0 && unlink("/tmp/zero-memory-fixed") == 0 && words[0] == 111);
  record(msync(base, 1, MS_SYNC) == 0 && munmap(base, 3 * page) == 0);
  return 0;
}
int main(int, char**) {
  size_t page = getpagesize();
  size_t linear = __builtin_wasm_memory_size(0);
  record(page); record(MAP_NORESERVE); record(MAP_FIXED);
  errno = 77;
  auto base = static_cast<volatile uint32_t*>(waste_vm_reserve(3 * page, 2 * page,
      reinterpret_cast<void*>(uintptr_t(0x90000000u))));
  record(base != nullptr); if (!base) return 90;
  void* address = const_cast<uint32_t*>(base);
  void* middle = const_cast<uint32_t*>(base + page / 4);
  record(uintptr_t(base) == 0x90000000u); record(errno);
  record(__builtin_wasm_memory_size(0) == linear);
  record(posix_madvise(address, 3 * page, POSIX_MADV_NORMAL));
  record(waste_vm_commit(address, 3 * page, 0)); record(base[0]);
  base[0] = 11; base[page / 4] = 42; base[page / 2] = 33;
  record(waste_vm_reserve(page, page, middle) == nullptr); record(errno); record(base[page / 4]);
  int fds[2]; record(pipe(fds));
  pid_t child = fork();
  if (!child) {
    close(fds[1]); char token = 0;
    int failed = read(fds[0], &token, 1) != 1 || base[page / 4] != 42 || base[0] != 11 || base[page / 2] != 33;
    _exit(failed);
  }
  record(child > 0); if (child < 0) return 91;
  record(close(fds[0])); record(waste_vm_uncommit(middle, page));
  record(base[0]); record(base[page / 2]); record(waste_vm_commit(middle, page, 0));
  record(base[page / 4]); base[page / 4] = 88;
  record(write(fds[1], "x", 1)); record(close(fds[1]));
  int status = -1;
  record(waitpid(child, &status, 0) == child); record(status); record(base[page / 4]);
  record(waste_vm_protect(middle, page, PROT_READ)); record(base[page / 4]);
  record(waste_vm_protect(middle, page, PROT_READ | PROT_WRITE));
  record(waste_vm_uncommit(address, 3 * page)); record(waste_vm_commit(address, 3 * page, 0));
  record(base[0] == 0 && base[page / 4] == 0 && base[page / 2] == 0);
  record(waste_vm_release(middle, page)); record(waste_vm_reserve(page, page, middle) == middle);
  record(waste_vm_commit(middle, page, 1)); record(base[page / 4]);
  record(waste_vm_release(address, 3 * page));
  void* aligned = waste_vm_reserve(2 * page, 4 * page, nullptr);
  record(aligned != nullptr); if (!aligned) return 92;
  record(uintptr_t(aligned) % (4 * page) == 0); record(__builtin_wasm_memory_size(0) == linear);
  record(waste_vm_commit(aligned, 2 * page, 0)); record(*static_cast<uint32_t*>(aligned));
  record(waste_vm_release(aligned, 2 * page));
  record(waste_vm_reserve(0, page, nullptr) == nullptr); record(errno);
  record(waste_vm_reserve(page, 3 * page, nullptr) == nullptr); record(errno);
  record(waste_vm_commit(reinterpret_cast<void*>(uintptr_t(0xffff0000u)), 2 * page, 0)); record(errno);
  record(waste_vm_reserve(page, page, reinterpret_cast<void*>(uintptr_t(0x90000001u))) == nullptr); record(errno);
  size_t large = size_t(0xa0000000u);
  void* large_base = mmap(reinterpret_cast<void*>(uintptr_t(0x10000000u)), large, PROT_NONE,
      MAP_PRIVATE | MAP_ANONYMOUS | MAP_FIXED_NOREPLACE | MAP_NORESERVE, -1, 0);
  record(large_base == reinterpret_cast<void*>(uintptr_t(0x10000000u)));
  record(__builtin_wasm_memory_size(0) == linear); record(munmap(large_base, large));
  errno = 77;
  void* fixed = mmap(reinterpret_cast<void*>(uintptr_t(0x90000000u)), page, PROT_READ | PROT_WRITE,
      MAP_PRIVATE | MAP_ANONYMOUS | MAP_FIXED | MAP_NORESERVE, -1, 0);
  record(fixed == reinterpret_cast<void*>(uintptr_t(0x90000000u))); record(errno);
  if (fixed == MAP_FAILED) return 93;
  *static_cast<uint32_t*>(fixed) = 55;
  record(mmap(fixed, page, 0x100, MAP_PRIVATE | MAP_ANONYMOUS | MAP_FIXED, -1, 0) == MAP_FAILED); record(errno);
  record(*static_cast<uint32_t*>(fixed));
  record(mmap(fixed, page, PROT_NONE, MAP_SHARED | MAP_FIXED, -1, 0) == MAP_FAILED); record(errno);
  record(*static_cast<uint32_t*>(fixed));
  record(mmap(fixed, page, PROT_NONE, MAP_PRIVATE | MAP_ANONYMOUS | MAP_FIXED | MAP_FIXED_NOREPLACE, -1, 0) == MAP_FAILED);
  record(errno); record(*static_cast<uint32_t*>(fixed));
  volatile uint32_t canary = 1234;
  void* stack_page = reinterpret_cast<void*>(uintptr_t(&canary) & ~(uintptr_t(page) - 1));
  record(mmap(stack_page, page, PROT_NONE, MAP_PRIVATE | MAP_ANONYMOUS | MAP_FIXED, -1, 0) == MAP_FAILED);
  record(errno); record(canary);
  record(mprotect(fixed, 0, PROT_READ)); record(errno);
  record(mprotect(fixed, page, 0x100)); record(errno); record(*static_cast<uint32_t*>(fixed));
  record(munmap(fixed, 0)); record(errno); record(*static_cast<uint32_t*>(fixed));
  record(mmap(reinterpret_cast<void*>(uintptr_t(0xffff0000u)), 2 * page, PROT_NONE,
      MAP_PRIVATE | MAP_ANONYMOUS | MAP_FIXED | MAP_NORESERVE, -1, 0) == MAP_FAILED); record(errno);
  record(munmap(fixed, page));
  int fd = open("/tmp/zero-memory-file", O_CREAT | O_RDWR | O_TRUNC, 0600);
  record(fd >= 0); if (fd < 0) return 94;
  record(ftruncate(fd, 3 * page)); uint32_t word = 99;
  record(pwrite(fd, &word, sizeof(word), page));
  void* file = mmap(nullptr, 3 * page, PROT_READ | PROT_WRITE, MAP_PRIVATE, fd, 0);
  record(file != MAP_FAILED); if (file == MAP_FAILED) return 95;
  auto file_words = static_cast<uint32_t*>(file);
  record(file_words[page / 4]);
  void* file_middle = file_words + page / 4;
  record(mmap(file_middle, page, PROT_NONE, MAP_PRIVATE | MAP_ANONYMOUS | MAP_FIXED | MAP_NORESERVE, -1, 0) == file_middle);
  record(waste_vm_commit(file_middle, page, 0)); record(file_words[page / 4]); file_words[page / 4] = 17;
  word = 0; record(pread(fd, &word, sizeof(word), page)); record(word);
  record(close(fd)); record(unlink("/tmp/zero-memory-file")); record(waste_vm_release(file, 3 * page));
  fd = open("/tmp/zero-memory-shared", O_CREAT | O_RDWR | O_TRUNC, 0600);
  record(fd >= 0); if (fd < 0) return 97;
  record(ftruncate(fd, page)); word = 42; record(pwrite(fd, &word, sizeof(word), 0));
  auto requested = reinterpret_cast<void*>(uintptr_t(0x90000000u));
  void* existing = mmap(requested, page, PROT_READ | PROT_WRITE,
      MAP_PRIVATE | MAP_ANONYMOUS | MAP_FIXED_NOREPLACE, -1, 0);
  record(existing == requested); if (existing == MAP_FAILED) return 98;
  auto existing_word = static_cast<volatile uint32_t*>(existing); *existing_word = 55;
  errno = 77; record(waste_vm_map_file_at(requested, page, fd) == requested); record(errno); record(*existing_word);
  record(munmap(existing, page));
  word = 0; record(pread(fd, &word, sizeof(word), 0)); record(word);
  record(close(fd)); record(unlink("/tmp/zero-memory-shared"));
  errno = 77; record(waste_vm_map_file_at(requested, page, -1) == nullptr); record(errno);
  // Ordinary shared mappings must be coherent before explicit writeback.
  fd = open("/tmp/zero-memory-coherence", O_CREAT | O_RDWR | O_TRUNC, 0600);
  record(fd >= 0); if (fd < 0) return 99;
  record(ftruncate(fd, page) == 0);
  auto shared = static_cast<volatile uint32_t*>(mmap(nullptr, page,
      PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0));
  record(shared != MAP_FAILED); if (shared == MAP_FAILED) return 100;
  auto alias = static_cast<volatile uint32_t*>(mmap(nullptr, page,
      PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0));
  record(alias != MAP_FAILED); if (alias == MAP_FAILED) return 101;
  int readonly_fd = open("/tmp/zero-memory-coherence", O_RDONLY, 0);
  if (readonly_fd < 0) return 103;
  auto readonly_alias = static_cast<volatile uint32_t*>(mmap(nullptr, page,
      PROT_READ, MAP_SHARED, readonly_fd, 0));
  if (readonly_alias == MAP_FAILED) return 104;
  bool readonly_closed = close(readonly_fd) == 0;
  shared[0] = 101; word = 0; uint32_t read_word = 0;
  record(pread(fd, &word, sizeof(word), 0) == sizeof(word) && word == 101 &&
      read(fd, &read_word, sizeof(read_word)) == sizeof(read_word) &&
      read_word == 101 && alias[0] == 101);
  shared[1] = 102; word = 103;
  record(pwrite(fd, &word, sizeof(word), 0) == sizeof(word) && shared[0] == 103 &&
      alias[0] == 103 && shared[1] == 102 && alias[1] == 102);
  word = 104;
  record(lseek(fd, 8, SEEK_SET) == 8 && write(fd, &word, sizeof(word)) == sizeof(word) &&
      shared[2] == 104 && alias[2] == 104);
  auto private_copy = static_cast<volatile uint32_t*>(mmap(nullptr, page,
      PROT_READ | PROT_WRITE, MAP_PRIVATE, fd, 0));
  if (private_copy == MAP_FAILED) return 102;
  bool copied = private_copy[0] == 103 && private_copy[1] == 102;
  private_copy[0] = 199; word = 0;
  record(copied && pread(fd, &word, sizeof(word), 0) == sizeof(word) && word == 103);
  child = fork();
  if (!child) { shared[0] = 105; _exit(0); }
  status = -1; word = 0;
  record(child > 0 && waitpid(child, &status, 0) == child && status == 0 &&
      shared[0] == 105 && alias[0] == 105 && private_copy[0] == 199 &&
      pread(fd, &word, sizeof(word), 0) == sizeof(word) && word == 105);
  shared[page / 4 - 1] = 108;
  record(ftruncate(fd, 4) == 0 && ftruncate(fd, page) == 0 &&
      shared[0] == 105 && shared[1] == 0 && alias[page / 4 - 1] == 0);
  int trunc_fd = open("/tmp/zero-memory-coherence", O_RDWR | O_TRUNC, 0);
  record(trunc_fd >= 0 && close(trunc_fd) == 0 && ftruncate(fd, page) == 0 &&
      shared[0] == 0 && alias[0] == 0 && private_copy[0] == 199);
  shared[0] = 109;
  record(unlink("/tmp/zero-memory-coherence") == 0 && close(fd) == 0 && alias[0] == 109);
  errno = 77;
  bool readonly_protected = mprotect(const_cast<uint32_t*>(readonly_alias), page,
      PROT_READ | PROT_WRITE) == -1 && errno == EACCES && readonly_alias[0] == 109;
  bool readonly_sync = msync(const_cast<uint32_t*>(readonly_alias), page, MS_SYNC) == 0;
  shared[0] = 110;
  bool readonly_unmap = munmap(const_cast<uint32_t*>(readonly_alias), page) == 0;
  record(msync(const_cast<uint32_t*>(shared), page, MS_SYNC) == 0);
  record(munmap(const_cast<uint32_t*>(shared), page) == 0);
  record(munmap(const_cast<uint32_t*>(alias), page) == 0);
  record(munmap(const_cast<uint32_t*>(private_copy), page) == 0);
  record(readonly_closed && readonly_protected && readonly_sync);
  record(readonly_unmap);
  int eof_status = file_eof_observations();
  if (eof_status) return eof_status;
  int cache_status = file_cache_observations();
  if (cache_status) return cache_status;
  int fixed_status = file_fixed_observations();
  if (fixed_status) return fixed_status;
  int hook_status = file_hook_observations();
  if (hook_status) return hook_status;
  size_t bytes = used * sizeof(rows[0]);
  return write(1, rows, bytes) == ssize_t(bytes) ? 0 : 96;
}
