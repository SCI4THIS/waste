/* Licensed under GPL version 2, as provided in the pinned OpenJDK LICENSE. */
#include "precompiled.hpp"
#include "runtime/os.hpp"
#include <dlfcn.h>
#include <stdio.h>
#include <string.h>

static void copy_loader_error(char* buffer, int size) {
  const char* error = dlerror();
  if (!error) error = "dynamic loader did not provide an error";
  if (buffer && size > 0) snprintf(buffer, (size_t)size, "%s", error);
}

void* os::dll_load(const char* name, char* error, int error_size) {
  // WASTE embeds the Java base and headless desktop native libraries in the launcher. Return the
  // main-module handle so the existing symbol lookup and JNI registration
  // paths resolve those built-ins through the guest export table.
  const char* basename = name ? strrchr(name, '/') : nullptr;
  basename = basename ? basename + 1 : name;
  static const char* const builtins[] = {
    "libjava.so.wasm", "libjimage.so.wasm", "libzip.so.wasm",
    "libverify.so.wasm", "libnet.so.wasm", "libnio.so.wasm",
    "libsyslookup.so.wasm", "libjli.so.wasm", "libawt.so.wasm",
    "libawt_headless.so.wasm", "libfontmanager.so.wasm", "libfreetype.so.wasm",
    "libjavajpeg.so.wasm", "liblcms.so.wasm", "libmlib_image.so.wasm",
    // System.loadLibrary constructs the platform name before appending the
    // WASTE suffix. Recognize both forms so static JDK libraries resolve to
    // the launcher's exported symbols without looking for host shared files.
    "libjava.so", "libjimage.so", "libzip.so", "libverify.so",
    "libnet.so", "libnio.so", "libsyslookup.so", "libjli.so",
    "libawt.so", "libawt_headless.so", "libfontmanager.so", "libfreetype.so",
    "libjavajpeg.so", "liblcms.so", "libmlib_image.so",
    // NativeLibraries has already normalized these names for built-ins.
    "java", "jimage", "zip", "verify", "net", "nio", "syslookup", "jli",
    "awt", "awt_headless", "fontmanager", "freetype", "javajpeg", "lcms", "mlib_image"
  };
  if (basename) {
    for (size_t i = 0; i < sizeof(builtins) / sizeof(builtins[0]); i++) {
      if (strcmp(basename, builtins[i]) == 0) {
        void* handle = dlopen(nullptr, RTLD_LAZY);
        if (!handle) copy_loader_error(error, error_size);
        return handle;
      }
    }
  }
  (void)dlerror();
  void* handle = dlopen(name, RTLD_LAZY);
  if (!handle) copy_loader_error(error, error_size);
  return handle;
}

bool os::pd_dll_unload(void* handle, char* error, int error_size) {
  if (error && error_size > 0) error[0] = '\0';
  (void)dlerror();
  if (!dlclose(handle)) return true;
  copy_loader_error(error, error_size);
  return false;
}

void os::prepare_native_symbols() {
  // Guest function pointers are table slots, not native code addresses.
}

bool os::dll_address_to_function_name(address, char* buffer, int size,
    int* offset, bool) {
  if (buffer && size > 0) buffer[0] = '\0';
  if (offset) *offset = -1;
  return false;
}

bool os::dll_address_to_library_name(address, char* buffer, int size, int* offset) {
  if (buffer && size > 0) buffer[0] = '\0';
  if (offset) *offset = -1;
  return false;
}
