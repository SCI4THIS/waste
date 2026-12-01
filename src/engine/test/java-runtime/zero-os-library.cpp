#include "runtime/os.hpp"
#include <dlfcn.h>
#include <stdint.h>
#include <string.h>
#include <unistd.h>

int main() {
  uint32_t rows[17] = {};
  char error[64]; memset(error, 'X', sizeof(error));
  rows[0] = os::dll_load("/tmp/java-no-such-library.so.wasm", error, sizeof(error)) == nullptr;
  rows[1] = strcmp(error, "dynamic loading failed") == 0;
  rows[2] = dlerror() == nullptr;
  char short_error[5] = {};
  rows[3] = os::dll_load("/tmp/java-no-such-library.so.wasm", short_error, sizeof(short_error)) == nullptr;
  rows[4] = strcmp(short_error, "dyna") == 0;
  char untouched = 'Q';
  rows[5] = os::dll_load("/tmp/java-no-such-library.so.wasm", &untouched, 0) == nullptr;
  rows[6] = untouched == 'Q';
  memset(error, 'X', sizeof(error));
  void* library = os::dll_load("/tmp/java-zero-lookup.so.wasm", error, sizeof(error));
  rows[7] = library != nullptr; rows[8] = error[0] == 'X';
  if (!library) return 90;
  auto function = reinterpret_cast<int(*)(int)>(dlsym(library, "lookup_add"));
  rows[9] = function != nullptr; if (!function) return 91;
  rows[10] = function(5);
  char name[8] = "XXXXXXX"; int offset = 42;
  rows[11] = os::dll_address_to_function_name((address)(uintptr_t)function, name, sizeof(name), &offset, false);
  rows[12] = name[0] == 0; rows[13] = offset;
  memset(name, 'X', sizeof(name)); offset = 42;
  rows[14] = os::dll_address_to_library_name((address)(uintptr_t)function, name, sizeof(name), &offset);
  rows[15] = name[0] == 0 && offset == -1;
  rows[16] = dlclose(library);
  return write(1, rows, sizeof(rows)) == sizeof(rows) ? 0 : 92;
}
