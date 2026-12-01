/* unistd.c — POSIX unistd stubs for the WASTE guest libc. */

#include "include/helper.h"
#include "include/cancellation.h"
#include <waste/abi/fcntl.h>
static i32 env_result(i32 result);
#ifdef WASTE_SHARED_MEMORY_V1
extern long waste_env_read(i32, void *, u32)
  __attribute__((import_module("env"), import_name("read")));
extern long waste_env_write(i32, const void *, u32)
  __attribute__((import_module("env"), import_name("write")));
long read(i32 descriptor, void *buffer, u32 count) {
  WASTE_CANCEL_POINT_BEGIN();
  long result = env_result((i32)waste_env_read(descriptor, buffer, count));
  if (result > 0) {
    /* READ_COMMITTED_BOUNDARY: descriptor bytes were consumed. */
    WASTE_CANCEL_POINT_COMMIT();
    return result;
  }
  WASTE_CANCEL_POINT_END();
  return result;
}
long write(i32 descriptor, const void *buffer, u32 count) {
  WASTE_CANCEL_POINT_BEGIN();
  long result = env_result((i32)waste_env_write(descriptor, buffer, count));
  if (result > 0) {
    /* WRITE_COMMITTED_BOUNDARY: bytes were written to the descriptor. */
    WASTE_CANCEL_POINT_COMMIT();
    return result;
  }
  WASTE_CANCEL_POINT_END();
  return result;
}
#endif

struct timespec { i64 tv_sec; long tv_nsec; };

__attribute__((import_module("waste_kernel"), import_name("startup_v1")))
extern i32 waste_kernel_startup_v1(void);

extern i32 waste_kernel_executable_path_v1(char *, u32)
  __attribute__((import_module("waste_kernel"), import_name("executable_path_v1")));

extern i32 waste_kernel_open_v1(const char *path, i32 flags, i32 mode)
  __attribute__((import_module("waste_kernel"), import_name("open_v1")));
extern i32 waste_env_close(i32 descriptor)
  __attribute__((import_module("env"), import_name("close")));
extern i32 waste_kernel_chdir(const char *path) __attribute__((import_module("waste_kernel"), import_name("chdir")));
extern i32 waste_kernel_getcwd(char *buffer, i32 capacity) __attribute__((import_module("waste_kernel"), import_name("getcwd")));
extern i32 waste_kernel_fcntl_v1(i32 fd, i32 cmd, i32 arg) __attribute__((import_module("waste_kernel"), import_name("fcntl_v1")));
extern i32 waste_kernel_pipe_v1(i32 pipefd[2]) __attribute__((import_module("waste_kernel"), import_name("pipe_v1")));
extern i64 waste_kernel_seek_v1(i32, i64, i32, i64)
  __attribute__((import_module("waste_kernel"), import_name("seek_v1")));
extern i32 waste_kernel_pread_v1(i32, void *, u32, i64)
  __attribute__((import_module("waste_kernel"), import_name("pread_v1")));
extern i32 waste_kernel_pwrite_v1(i32, const void *, u32, i64)
  __attribute__((import_module("waste_kernel"), import_name("pwrite_v1")));
static i32 env_result(i32 result) {
  if (result < -1) { *__errno_location() = -result; return -1; }
  return result;
}
long waste_get_executable_path(char *buffer, u32 capacity) {
  i32 result = waste_kernel_executable_path_v1(buffer, capacity);
  if (result < 0) { *__errno_location() = -result; return -1; }
  return result;
}
i32 open(const char *path, i32 flags, ...) {
  i32 mode = 0;
  if (flags & 0100) {
    __builtin_va_list ap;
    __builtin_va_start(ap, flags);
    mode = __builtin_va_arg(ap, i32);
    __builtin_va_end(ap);
  }
  WASTE_CANCEL_POINT_BEGIN();
  i32 result = env_result(waste_kernel_open_v1(path, flags, mode));
  if (result >= 0) {
    /* OPEN_COMMITTED_BOUNDARY: return the allocated descriptor before a
     * later request can prevent the caller from recording ownership. */
    WASTE_CANCEL_POINT_COMMIT();
    return result;
  }
  WASTE_CANCEL_POINT_END();
  return result;
}
i32 creat(const char *path, unsigned int mode) {
  /* Keep these wasm32 POSIX open flags private: including fcntl.h here would
     change the large-file declarations in this legacy libc translation unit. */
  return open(path, 1 | 0100 | 01000, (i32)mode);
}
extern i32 waste_kernel_openat_v1(i32 directory, const char *path,
                                   u32 length, i32 flags, i32 mode)
  __attribute__((import_module("waste_kernel"), import_name("openat_v1")));
i32 openat(i32 directory, const char *path, i32 flags, ...) {
  WASTE_CANCEL_POINT_BEGIN();
  if (!path) {
    *__errno_location() = 14;
    WASTE_CANCEL_POINT_END();
    return -1;
  }
  i32 mode = 0;
  if (flags & 0100) {
    __builtin_va_list ap;
    __builtin_va_start(ap, flags);
    mode = __builtin_va_arg(ap, i32);
    __builtin_va_end(ap);
  }
  i32 result = env_result(waste_kernel_openat_v1(
      directory, path, c_length(path), flags, mode));
  if (result >= 0) {
    /* OPENAT_COMMITTED_BOUNDARY: the caller now owns this descriptor. */
    WASTE_CANCEL_POINT_COMMIT();
    return result;
  }
  WASTE_CANCEL_POINT_END();
  return result;
}
i32 close(i32 descriptor) {
  WASTE_CANCEL_POINT_BEGIN();
  i32 result = env_result(waste_env_close(descriptor));
  WASTE_CANCEL_POINT_END();
  return result;
}
extern i32 unlink(const char *path);
extern i32 rmdir(const char *path);
i32 remove(const char *path) {
  i32 result = unlink(path);
  if (result < 0 && *__errno_location() == 21) return rmdir(path);
  return result;
}
extern i32 waste_kernel_fsync_v1(i32 descriptor)
  __attribute__((import_module("waste_kernel"), import_name("fsync_v1")));
extern i32 waste_kernel_ftruncate_v1(i32 descriptor, i64 length)
  __attribute__((import_module("waste_kernel"), import_name("ftruncate_v1")));
i32 fsync(i32 descriptor) {
  WASTE_CANCEL_POINT_BEGIN();
  i32 result = waste_kernel_fsync_v1(descriptor);
  WASTE_CANCEL_POINT_END();
  return result;
}
i32 fdatasync(i32 descriptor) { return fsync(descriptor); }
i32 ftruncate64(i32 descriptor, i64 length) {
  if (length < 0) { *__errno_location() = 22; return -1; }
  i32 result = waste_kernel_ftruncate_v1(descriptor, length);
  if (result < -1) *__errno_location() = -result;
  return result < 0 ? -1 : 0;
}
i32 ftruncate(i32 descriptor, long length) { return ftruncate64(descriptor, length); }
i32 chdir(const char *path) { return env_result(waste_kernel_chdir(path)); }
char *getcwd(char *buffer, u32 capacity) {
  /* Keep the allocation in the calling image.  The host import only knows
   * how to fill a guest buffer; asking it to allocate would either require a
   * cross-image pointer or a re-entrant malloc call while an import is active. */
  if (!buffer) {
    capacity = 4096;
    buffer = malloc(capacity);
    if (!buffer) { *__errno_location() = 12; return 0; }
  }
  i32 result = waste_kernel_getcwd(buffer, (i32)capacity);
  if (result < 0) { *__errno_location() = -result; return 0; }
  return buffer;
}
i32 fcntl(i32 fd, i32 cmd, ...) {
  /* Keep record pointers distinct from integer flags and argument-free calls. */
  i32 arg = 0;
  __builtin_va_list ap;
  __builtin_va_start(ap, cmd);
  if (cmd == WASTE_F_GETLK || cmd == WASTE_F_SETLK || cmd == WASTE_F_SETLKW)
    arg = (i32)(u32)__builtin_va_arg(ap, void *);
  else if (cmd == WASTE_F_DUPFD || cmd == WASTE_F_DUPFD_CLOEXEC ||
           cmd == WASTE_F_SETFD || cmd == WASTE_F_SETFL)
    arg = __builtin_va_arg(ap, i32);
  __builtin_va_end(ap);
  if (cmd == WASTE_F_SETLKW) WASTE_CANCEL_POINT_BEGIN();
  i32 result = waste_kernel_fcntl_v1(fd, cmd, arg);
  if (cmd == WASTE_F_SETLKW) {
    if (result >= 0) {
      /* FCNTL_LOCK_COMMITTED_BOUNDARY: record lock ownership committed. */
      WASTE_CANCEL_POINT_COMMIT();
    } else {
      WASTE_CANCEL_POINT_END();
    }
  }
  return env_result(result);
}
struct waste_lockf_record {
  short type;
  short whence;
  i64 start;
  i64 length;
  i32 pid;
};
i32 fcntl64(i32 fd, i32 cmd, ...);
static i32 lockf64_impl(i32 fd, i32 function, i64 length) {
  enum { F_ULOCK_VALUE = 0, F_LOCK_VALUE = 1, F_TLOCK_VALUE = 2, F_TEST_VALUE = 3 };
  enum { F_GETLK_VALUE = 5, F_SETLK_VALUE = 6, F_SETLKW_VALUE = 7 };
  enum { F_RDLCK_VALUE = 0, F_WRLCK_VALUE = 1, F_UNLCK_VALUE = 2 };
  if (function < F_ULOCK_VALUE || function > F_TEST_VALUE) {
    *__errno_location() = 22;
    return -1;
  }
  struct waste_lockf_record lock = {
      .type = function == F_ULOCK_VALUE ? F_UNLCK_VALUE : F_WRLCK_VALUE,
      .whence = 1, /* SEEK_CUR */
      .start = 0,
      .length = length,
      .pid = 0,
  };
  if (function == F_TEST_VALUE) {
    i32 result = fcntl64(fd, F_GETLK_VALUE, &lock);
    if (result < 0) return result;
    if (lock.type != F_UNLCK_VALUE) {
      *__errno_location() = 13;
      return -1;
    }
    return 0;
  }
  i32 command = function == F_LOCK_VALUE ? F_SETLKW_VALUE : F_SETLK_VALUE;
  return fcntl64(fd, command, &lock);
}
i32 lockf64(i32 fd, i32 function, i64 length) {
  return lockf64_impl(fd, function, length);
}
i32 lockf(i32 fd, i32 function, long length) {
  return lockf64_impl(fd, function, (i64)length);
}
extern i32 waste_kernel_fcntl64_v1(i32, i32, i32)
  __attribute__((import_module("waste_kernel"), import_name("fcntl64_v1")));
i32 fcntl64(i32 fd, i32 cmd, ...) {
  /* Keep record pointers distinct from integer flags and argument-free calls. */
  i32 arg = 0;
  __builtin_va_list ap;
  __builtin_va_start(ap, cmd);
  if (cmd == WASTE_F_GETLK || cmd == WASTE_F_SETLK || cmd == WASTE_F_SETLKW)
    arg = (i32)(u32)__builtin_va_arg(ap, void *);
  else if (cmd == WASTE_F_DUPFD || cmd == WASTE_F_DUPFD_CLOEXEC ||
           cmd == WASTE_F_SETFD || cmd == WASTE_F_SETFL)
    arg = __builtin_va_arg(ap, i32);
  __builtin_va_end(ap);
  if (cmd == WASTE_F_SETLKW) WASTE_CANCEL_POINT_BEGIN();
  i32 result = waste_kernel_fcntl64_v1(fd, cmd, arg);
  if (cmd == WASTE_F_SETLKW) {
    if (result >= 0) {
      /* FCNTL64_LOCK_COMMITTED_BOUNDARY: record lock ownership committed. */
      WASTE_CANCEL_POINT_COMMIT();
    } else {
      WASTE_CANCEL_POINT_END();
    }
  }
  return env_result(result);
}

/* Decode the engine-owned startup block for the guest libc entry shim.  The
 * returned pointers remain in this image's linear memory for its lifetime. */
i32 __waste_startup_view(i32 *argc, char ***argv, i32 *envc, char ***envp) {
  i32 block = waste_kernel_startup_v1();
  if (block < 0 || !argc || !argv || !envc || !envp) return -1;
  *argc = *(i32 *)(unsigned long)(u32)block;
  *argv = (char **)(unsigned long)*(u32 *)(unsigned long)((u32)block + 4);
  *envc = *(i32 *)(unsigned long)((u32)block + 8);
  *envp = (char **)(unsigned long)*(u32 *)(unsigned long)((u32)block + 12);
  return 0;
}

/* CRT bridge used by application-specific _start shims.  The callback is a
 * guest function pointer, so no engine or JavaScript function address crosses
 * the ABI boundary. */
typedef i32 (*waste_main_entry)(i32 argc, char **argv, char **envp);

i32 __waste_startup_call(waste_main_entry entry) {
  i32 argc, envc;
  char **argv, **envp;
  (void)envc;
  if (!entry || __waste_startup_view(&argc, &argv, &envc, &envp) != 0)
    return -1;
  return entry(argc, argv, envp);
}

__attribute__((import_module("waste_kernel"), import_name("isatty_v1")))
extern i32 waste_kernel_isatty_v1(i32 descriptor);

i32 isatty(i32 fd){return waste_kernel_isatty_v1(fd);}
__attribute__((import_module("env"), import_name("execve")))
extern i32 waste_env_execve(const char *path, char *const *argv,
                            char *const *envp);

extern char **environ;
extern char *getenv(const char *name);
i32 execvp(const char *file, char *const *argv) {
  if (!file || !*file) { *__errno_location() = 2; return -1; }
  for (const char *at = file; *at; at++)
    if (*at == '/') return env_result(waste_env_execve(file, argv, environ));
  const char *path = getenv("PATH");
  if (!path) path = "/usr/bin:/bin";
  u32 file_length = c_length(file);
  int denied = 0;
  do {
    const char *end = path;
    while (*end && *end != ':') end++;
    size_t prefix = (size_t)(end - path);
    if (prefix > (size_t)-1 - file_length - 2) {
      *__errno_location() = 36; return -1;
    }
    char *candidate = malloc(prefix + file_length + 2);
    if (!candidate) { *__errno_location() = 12; return -1; }
    bytes_copy(candidate, path, prefix);
    if (prefix) candidate[prefix++] = '/';
    bytes_copy(candidate + prefix, file, file_length + 1);
    env_result(waste_env_execve(candidate, argv, environ));
    int saved_error = *__errno_location();
    free(candidate);
    if (saved_error == 13) denied = 1;
    else if (saved_error != 2 && saved_error != 20) {
      *__errno_location() = saved_error; return -1;
    }
    path = *end ? end + 1 : 0;
  } while (path);
  *__errno_location() = denied ? 13 : 2;
  return -1;
}

static char tty_path[9]={'/','d','e','v','/','t','t','y',0};
char *ttyname(i32 descriptor){return descriptor>=0&&descriptor<=2?tty_path:0;}

const char *getprogname(void){return "waste";}
i32 getpagesize(void){return 65536;}
i32 isapipe(i32 fd) {
    if (fd < 0) { *__errno_location() = 9; return -1; }
    return 0;
}

i32 lseek(i32 fd, i32 offset, i32 whence) {
    i64 result = waste_kernel_seek_v1(fd, offset, whence, 0x7fffffffLL);
    if (result < 0) { *__errno_location() = (i32)-result; return -1; }
    return (i32)result;
}
i64 lseek64(i32 fd, i64 offset, i32 whence) {
    i64 result = waste_kernel_seek_v1(fd, offset, whence, 0x7fffffffffffffffLL);
    if (result < 0) { *__errno_location() = (i32)-result; return -1; }
    return result;
}
static i32 positional_result(i32 result) {
    if (result < 0) { *__errno_location() = -result; return -1; }
    return result;
}
i32 pread64(i32 fd, void *buffer, u32 count, i64 offset) {
    WASTE_CANCEL_POINT_BEGIN();
    i32 result = positional_result(waste_kernel_pread_v1(fd, buffer, count, offset));
    if (result > 0) {
        /* PREAD_COMMITTED_BOUNDARY: positional read completed. */
        WASTE_CANCEL_POINT_COMMIT();
        return result;
    }
    WASTE_CANCEL_POINT_END();
    return result;
}
i32 pwrite64(i32 fd, const void *buffer, u32 count, i64 offset) {
    WASTE_CANCEL_POINT_BEGIN();
    i32 result = positional_result(waste_kernel_pwrite_v1(fd, buffer, count, offset));
    if (result > 0) {
        /* PWRITE_COMMITTED_BOUNDARY: positional write committed. */
        WASTE_CANCEL_POINT_COMMIT();
        return result;
    }
    WASTE_CANCEL_POINT_END();
    return result;
}
long pread(i32 fd, void *buffer, u32 count, long offset) { return pread64(fd, buffer, count, offset); }
long pwrite(i32 fd, const void *buffer, u32 count, long offset) { return pwrite64(fd, buffer, count, offset); }

i32 pipe(i32 pipefd[2]) {
    return env_result(waste_kernel_pipe_v1(pipefd));
}

i32 pipe2(i32 pipefd[2], i32 flags) {
    (void)pipefd;
    (void)flags;
    *__errno_location() = 38;
    return -1;
}

i32 copy_file_range(i32 input_fd, i64 *input_offset,
                    i32 output_fd, i64 *output_offset,
                    u32 length, u32 flags) {
    (void)input_fd;
    (void)input_offset;
    (void)output_fd;
    (void)output_offset;
    (void)length;
    (void)flags;
    *__errno_location() = 38;
    return -1;
}

i32 splice(i32 input_fd, i64 *input_offset,
           i32 output_fd, i64 *output_offset,
           u32 length, u32 flags) {
    (void)input_fd;
    (void)input_offset;
    (void)output_fd;
    (void)output_offset;
    (void)length;
    (void)flags;
    *__errno_location() = 38;
    return -1;
}
i32 copy_file_range64(i32 input, i64 *in_offset, i32 output, i64 *out_offset, u32 length, u32 flags) {
  return copy_file_range(input, in_offset, output, out_offset, length, flags);
}
i32 splice64(i32 input, i64 *in_offset, i32 output, i64 *out_offset, u32 length, u32 flags) {
  return splice(input, in_offset, output, out_offset, length, flags);
}
i32 pathconf(const char*path,i32 name){(void)path;(void)name;return 255;}
u32 confstr(i32 name,char*buffer,u32 capacity){(void)name;const char*value="/bin:/usr/bin";u32 needed=c_length(value)+1;if(buffer&&capacity){u32 n=needed<capacity?needed:capacity;bytes_copy(buffer,value,n);buffer[n-1]=0;}return needed;}

i32 execve(const char*p,char*const*a,char*const*e){return env_result(waste_env_execve(p,a,e));}
i32 chown(const char*p,u32 u,u32 g){(void)p;(void)u;(void)g;return unsupported();}
i32 lchmod(const char*p,u32 mode){(void)p;(void)mode;return unsupported();}
i32 mkfifo(const char*p,u32 mode){(void)p;(void)mode;return unsupported();}
i32 mkfifoat(i32 directory,const char*p,u32 mode){(void)directory;(void)p;(void)mode;return unsupported();}
i32 mknod(const char*p,u32 mode,unsigned long device){(void)p;(void)mode;(void)device;return unsupported();}
i32 mknodat(i32 directory,const char*p,u32 mode,unsigned long device){(void)directory;(void)p;(void)mode;(void)device;return unsupported();}
extern i32 waste_kernel_linkat_v1(i32 old_directory, const char *old_path,
                                   i32 new_directory, const char *new_path, i32 flags)
  __attribute__((import_module("waste_kernel"), import_name("linkat_v1")));
i32 linkat(i32 old_directory, const char *old_path,
            i32 new_directory, const char *new_path, i32 flags) {
  i32 result = waste_kernel_linkat_v1(
      old_directory, old_path, new_directory, new_path, flags);
  if (result < 0) { *__errno_location() = -result; return -1; }
  return result;
}
i32 link(const char *old_path, const char *new_path) {
  return linkat(-100, old_path, -100, new_path, 0);
}
i32 lchown(const char*p,u32 u,u32 g){return chown(p,u,g);}
i32 fchown(i32 fd,u32 u,u32 g){(void)fd;(void)u;(void)g;return unsupported();}
extern i32 waste_kernel_fchdir_v1(i32 fd) __attribute__((import_module("waste_kernel"), import_name("fchdir_v1")));
i32 fchdir(i32 fd){return env_result(waste_kernel_fchdir_v1(fd));}
extern i32 waste_kernel_fchmodat_v1(i32 directory, const char *path,
                                    u32 length, u32 mode, i32 flags)
  __attribute__((import_module("waste_kernel"), import_name("fchmodat_v1")));
i32 fchmodat(i32 directory, const char *path, u32 mode, i32 flags) {
  if (!path) { *__errno_location() = 14; return -1; }
  return env_result(waste_kernel_fchmodat_v1(
      directory, path, c_length(path), mode, flags));
}
i32 utimensat(i32 directory,const char*path,const struct timespec*times,i32 flags){(void)directory;(void)path;(void)times;(void)flags;return unsupported();}
i32 futimens(i32 fd,const struct timespec times[2]){(void)fd;(void)times;return unsupported();}
extern i32 waste_kernel_fadvise_v1(i32, i64, i64, i32)
  __attribute__((import_module("waste_kernel"), import_name("fadvise_v1")));
extern i32 waste_kernel_fallocate_v1(i32, i64, i64)
  __attribute__((import_module("waste_kernel"), import_name("fallocate_v1")));
i32 posix_fadvise64(i32 fd, i64 offset, i64 length, i32 advice) {
  return -waste_kernel_fadvise_v1(fd, offset, length, advice);
}
i32 posix_fadvise(i32 fd, i32 offset, i32 length, i32 advice) {
  return posix_fadvise64(fd, offset, length, advice);
}
i32 posix_fallocate64(i32 fd, i64 offset, i64 length) {
  return -waste_kernel_fallocate_v1(fd, offset, length);
}
i32 posix_fallocate(i32 fd, i32 offset, i32 length) {
  return posix_fallocate64(fd, offset, length);
}
extern i32 waste_kernel_readlink_v1(const char *path, char *buffer, u32 capacity)
  __attribute__((import_module("waste_kernel"), import_name("readlink_v1")));
i32 readlink(const char *path, char *buffer, u32 capacity) {
  return env_result(waste_kernel_readlink_v1(path, buffer, capacity));
}
extern i32 waste_kernel_symlinkat_v1(const char *target, i32 directory,
                                      const char *path)
  __attribute__((import_module("waste_kernel"), import_name("symlinkat_v1")));
i32 symlinkat(const char *target, i32 directory, const char *path) {
  i32 result = waste_kernel_symlinkat_v1(target, directory, path);
  if (result < 0) { *__errno_location() = -result; return -1; }
  return result;
}
i32 symlink(const char *target, const char *path) {
  return symlinkat(target, -100, path);
}

/* Path queries cross the versioned engine-owned kernel boundary. The kernel
 * receives a bounded span and compact metadata; these wrappers retain the
 * ordinary guest POSIX ABI and own guest errno translation. */
__attribute__((import_module("waste_kernel"), import_name("path_access_v1")))
extern i32 waste_kernel_path_access_v1(const char *path, u32 length,
                                        i32 mode, i32 flags);
static i32 path_result(i32 result) {
  if (result < 0) { *__errno_location() = -result; return -1; }
  return 0;
}

i32 access(const char *path, i32 mode) {
  if (!path) { *__errno_location() = 14; return -1; }
  return path_result(waste_kernel_path_access_v1(path, c_length(path), mode, 0));
}

i32 eaccess(const char *path, i32 mode) { return access(path, mode); }

i32 faccessat(i32 directory, const char *path, i32 mode, i32 flags) {
  if (directory != -100) { *__errno_location() = 9; return -1; }
  if (!path) { *__errno_location() = 14; return -1; }
  return path_result(waste_kernel_path_access_v1(
      path, c_length(path), mode, flags));
}

extern i32 waste_kernel_fstatat_v2(i32 directory, const char *path,
                                    u32 length, i32 flags, waste_stat *output)
  __attribute__((import_module("waste_kernel"), import_name("fstatat_v2")));
static i32 stat_query_at(i32 directory, const char *path,
                         waste_stat *output, i32 flags) {
  if (!path || !output) { *__errno_location() = 14; return -1; }
  return env_result(waste_kernel_fstatat_v2(
      directory, path, c_length(path), flags, output));
}

i32 stat(const char *path, waste_stat *output) { return stat_query_at(-100, path, output, 0); }
i32 lstat(const char *path, waste_stat *output) { return stat_query_at(-100, path, output, 0x100); }
i32 fstatat(i32 directory, const char *path, waste_stat *output, i32 flags) {
  return stat_query_at(directory, path, output, flags);
}
