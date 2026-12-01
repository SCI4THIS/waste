/* A separately compiled legacy declaration coexists with the large-file ABI. */
#undef _FILE_OFFSET_BITS
#define _FILE_OFFSET_BITS 32
#include <unistd.h>
extern "C" long zero_narrow_seek(int fd, long offset, int whence) { return lseek(fd, offset, whence); }
