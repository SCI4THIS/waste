/* Licensed under GPL version 2, as provided in the pinned OpenJDK LICENSE. */
#include <new>
#include <stdlib.h>

// The selected target links without a platform C++ runtime. These definitions
// supply the standard nothrow tag and terminal virtual-call failure entrypoints;
// local-static initialization guards remain a separate threaded ABI requirement.
namespace std {
const nothrow_t nothrow = nothrow_t();
}

extern "C" [[noreturn]] void __cxa_pure_virtual() { abort(); }
extern "C" [[noreturn]] void __cxa_deleted_virtual() { abort(); }
