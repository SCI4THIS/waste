#ifndef WASTE_SYS_TYPES_H
#define WASTE_SYS_TYPES_H

#include <stddef.h>
#include <stdint.h>

/* Fixed-width Wasm32 application ABI types.  These declarations are kept
   independent of the host kernel's ABI and match the structures in helper.h. */
typedef signed long ssize_t;
#ifndef SSIZE_MAX
#define SSIZE_MAX 0x7fffffffL
#endif
typedef int64_t off64_t;
#if defined(_FILE_OFFSET_BITS) && _FILE_OFFSET_BITS == 64
typedef off64_t off_t;
#elif !defined(_FILE_OFFSET_BITS) || _FILE_OFFSET_BITS == 32
typedef signed long off_t;
#else
#error "WASTE supports _FILE_OFFSET_BITS values 32 and 64"
#endif
typedef signed long blksize_t;
typedef signed long blkcnt_t;
typedef unsigned long ino_t;
typedef unsigned long dev_t;
typedef char *caddr_t;
typedef unsigned char u_char;
typedef unsigned long nlink_t;
#ifndef mode_t
typedef unsigned int mode_t;
#endif
#ifndef uid_t
typedef unsigned int uid_t;
#endif
#ifndef gid_t
typedef unsigned int gid_t;
#endif
#ifndef pid_t
typedef int pid_t;
#endif
typedef int id_t;
typedef int key_t;
typedef int idtype_t;
/* Use the public Wasm32 timestamp ABI and remain valid beyond 2038. */
typedef long long time_t;
typedef unsigned int useconds_t;
#ifdef WASTE_SHARED_MEMORY_V1
typedef uint64_t pthread_t;
typedef struct { uint32_t _words[8]; } pthread_attr_t;
#else
typedef unsigned long pthread_t;
typedef int pthread_attr_t;
#endif
#ifndef socklen_t
typedef unsigned int socklen_t;
#endif

#endif
