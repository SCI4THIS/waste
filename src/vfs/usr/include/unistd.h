#ifndef WASTE_UNISTD_H
#define WASTE_UNISTD_H

#include <waste/abi/availability.h>

#include <sys/types.h>

#define STDIN_FILENO 0
#define STDOUT_FILENO 1
#define STDERR_FILENO 2
#define F_OK 0
#define X_OK 1
#define W_OK 2
#define R_OK 4
#define _POSIX_VERSION 200809L
#define _POSIX2_VERSION 200809L
/* Guest sysconf selectors; these values are part of the guest ABI. */
#define _SC_ARG_MAX 0
#define _SC_CLK_TCK 2
#define _SC_NGROUPS_MAX 3
#define _SC_OPEN_MAX 4
#define _SC_MQ_OPEN_MAX 27
#define _SC_MQ_PRIO_MAX 28
#define _SC_AIO_LISTIO_MAX 23
#define _SC_AIO_MAX 24
#define _SC_AIO_PRIO_DELTA_MAX 25
#define _SC_IOV_MAX 60
#define _SC_GETGR_R_SIZE_MAX 69
#define _POSIX_ARG_MAX 4096
#define _SC_PAGESIZE 30
#define _SC_PAGE_SIZE _SC_PAGESIZE
#define _SC_SEM_NSEMS_MAX 32
#define _SC_SEM_VALUE_MAX 33
#define _SC_GETPW_R_SIZE_MAX 70
#define _SC_THREAD_DESTRUCTOR_ITERATIONS 73
#define _SC_THREAD_KEYS_MAX 74
#define _SC_THREAD_STACK_MIN 75
#define _SC_THREAD_THREADS_MAX 76
#define _SC_NPROCESSORS_CONF 83
#define _SC_NPROCESSORS_ONLN 84
#define _SC_PHYS_PAGES 85
#define _SC_AVPHYS_PAGES 86
#define _PC_NAME_MAX 3

#ifdef __cplusplus
extern "C" {
#endif

extern char **environ;

int access(const char *, int);
long pathconf(const char *, int);
int eaccess(const char *, int);
int faccessat(int, const char *, int, int);
int getentropy(void *, size_t);
int close(int);
_Noreturn void _exit(int);
int dup(int);
int dup2(int, int);
int pipe(int [2]);
int pipe2(int [2], int);
ssize_t copy_file_range(int, off_t *, int, off_t *, size_t, unsigned int);
ssize_t splice(int, off_t *, int, off_t *, size_t, unsigned int);
ssize_t copy_file_range64(int, off64_t *, int, off64_t *, size_t, unsigned int);
ssize_t splice64(int, off64_t *, int, off64_t *, size_t, unsigned int);
int execve(const char *, char *const [], char *const []);
int execv(const char *, char *const []);
int execvp(const char *, char *const []);
int fsync(int);
int fdatasync(int);
int ftruncate64(int, off64_t);
#if defined(_FILE_OFFSET_BITS) && _FILE_OFFSET_BITS == 64
#define ftruncate ftruncate64
#define lseek lseek64
#define pread pread64
#define pwrite pwrite64
#define copy_file_range copy_file_range64
#define splice splice64
#endif
int ftruncate(int, off_t);
int isatty(int);
pid_t tcgetpgrp(int);
pid_t getsid(pid_t);
pid_t setsid(void);
pid_t getpgid(pid_t);
pid_t getpgrp(void);
int link(const char *, const char *);
int symlink(const char *, const char *);
int symlinkat(const char *, int, const char *);
int linkat(int, const char *, int, const char *, int);
off_t lseek(int, off_t, int);
off64_t lseek64(int, off64_t, int);
ssize_t pread(int, void *, size_t, off_t);
ssize_t pwrite(int, const void *, size_t, off_t);
ssize_t pread64(int, void *, size_t, off64_t);
ssize_t pwrite64(int, const void *, size_t, off64_t);
ssize_t read(int, void *, size_t);
ssize_t readlink(const char *, char *, size_t);
ssize_t readlinkat(int, const char *, char *, size_t) WASTE_UNAVAILABLE("No WASTE runtime provider; declaration only, not a supported guest capability");
ssize_t write(int, const void *, size_t);
int unlink(const char *);
int unlinkat(int, const char *, int) WASTE_UNAVAILABLE("No WASTE runtime provider; declaration only, not a supported guest capability");
int mkstemp(char *);
int mkostemp(char *, int);
int rmdir(const char *);
int rename(const char *, const char *);
int renameat(int, const char *, int, const char *) WASTE_UNAVAILABLE("No WASTE runtime provider; declaration only, not a supported guest capability");
int chdir(const char *);
int chown(const char *, unsigned int, unsigned int);
int lchown(const char *, unsigned int, unsigned int);
int fchown(int, unsigned int, unsigned int);
int fchdir(int);
int getgroups(int, gid_t *);
struct timespec;
int utimensat(int, const char *, const struct timespec *, int);
char *getcwd(char *, size_t);
unsigned int sleep(unsigned int);
unsigned int alarm(unsigned int);
int usleep(useconds_t);
#ifndef F_ULOCK
#define F_ULOCK 0
#define F_LOCK 1
#define F_TLOCK 2
#define F_TEST 3
#endif
int lockf(int, int, off_t);
int lockf64(int, int, off64_t);
#if defined(_FILE_OFFSET_BITS) && _FILE_OFFSET_BITS == 64
#define lockf lockf64
#endif
int pause(void);
int getpid(void);
int getppid(void);
uid_t getuid(void);
uid_t geteuid(void);
int setuid(uid_t);
gid_t getgid(void);
gid_t getegid(void);
int setgid(gid_t);
pid_t fork(void);
pid_t vfork(void) WASTE_UNAVAILABLE("No WASTE runtime provider; declaration only, not a supported guest capability");
int getdtablesize(void);
int getpagesize(void);
long sysconf(int);
const char *getprogname(void);
int gethostname(char *, size_t);

#ifdef __cplusplus
}
#endif

#endif
