#ifndef WASTE_ABI_RESOURCE_H
#define WASTE_ABI_RESOURCE_H

/* Guest resource-usage selectors, independent of the host OS ABI. */
#define WASTE_RUSAGE_SELF 0
#define WASTE_RUSAGE_CHILDREN (-1)

/* Resource selectors and the pointer-free wire layout shared by both C
 * runtimes. getrlimit_v1/setrlimit_v1 take (selector, guest_address), return
 * zero or negative errno, and encode two unsigned LE64 values in 16 bytes.
 * NOFILE, NPROC, STACK, FSIZE, DATA, AS, RSS and CORE have process-owned
 * soft/hard limits (CORE is 0/0 as core dumps are disabled); CPU returns
 * ENOSYS, and unknown selectors return EINVAL. The private compatibility
 * setdtablesize_v1(i64)->i32 atomically updates only the NOFILE soft limit and
 * returns the new bound or negative errno. */
#define WASTE_RLIMIT_CPU 0
#define WASTE_RLIMIT_FSIZE 1
#define WASTE_RLIMIT_DATA 2
#define WASTE_RLIMIT_STACK 3
#define WASTE_RLIMIT_CORE 4
#define WASTE_RLIMIT_RSS 5
#define WASTE_RLIMIT_NPROC 6
#define WASTE_RLIMIT_NOFILE 7
#define WASTE_RLIMIT_AS 9
#define WASTE_RLIMIT_BYTES 16
#define WASTE_RLIMIT_CUR_OFFSET 0
#define WASTE_RLIMIT_MAX_OFFSET 8

#endif
