/* Opaque guest streams. Shared-v1 owns recursive per-stream locks; only pure
 * state publication uses mutation scopes. Blocking I/O retains the stream
 * lock while the engine schedules peers and handles host interruption. */
#include "include/helper.h"
#include "include/mutation.h"
#include "include/cancellation.h"
#include "include/callback-admission.h"
#include <stdio.h>
#include <errno.h>
#include <limits.h>
#include <waste/abi/io.h>
#ifdef WASTE_POSIX_IO
#include <fcntl.h>
#include <unistd.h>
/* The kernel's open/close primitives complete synchronously. Stream resource
 * publication uses these directly, with cancellation at the public FILE
 * boundary, so no cancellation can strand provisional descriptors/storage. */
extern int stdio_kernel_open(const char *, int, int)
  __attribute__((import_module("waste_kernel"), import_name("open_v1")));
extern int stdio_kernel_close(int)
  __attribute__((import_module("env"), import_name("close")));
extern int stdio_kernel_io_result(u32, int, void *, u32, i64, int, void *)
  __attribute__((import_module("waste_kernel"), import_name("io_result_v1")));
#endif
#ifdef WASTE_SHARED_MEMORY_V1
#include <pthread.h>
#include <waste/wait.h>
#endif

enum { FILE_MAGIC = 0x5746494c, FILE_READ = 1, FILE_WRITE = 2,
       FILE_APPEND = 4, FILE_OWN_BUFFER = 8, FILE_CLOSED = 16 };
typedef struct { i64 result; u32 completed, reserved; } file_io_receipt;
_Static_assert(sizeof(file_io_receipt) == WASTE_IO_RESULT_BYTES, "I/O receipt ABI");

struct WasteFile {
  u32 magic;
  i32 descriptor;
  u32 flags;
  u32 access; /* Immutable after publication; registry scans need no FILE lock. */
  i32 error, end_of_file;
  unsigned char *data;
  u32 capacity, length, position;
  i32 pushback, buffer_mode;
  FILE *next;
  u32 references;
  file_io_receipt io;
  u32 io_operation;
#ifdef WASTE_SHARED_MEMORY_V1
  pthread_t io_owner;
  pthread_mutex_t lock;
#endif
};

#ifdef WASTE_SHARED_LIBC
FILE *stdin, *stdout, *stderr;
#define standard_input stdin
#define standard_output stdout
#define standard_error stderr
#else
static FILE *standard_input, *standard_output, *standard_error;
#endif
static FILE *files;
static u32 file_count;
typedef struct flush_snapshot {
  struct flush_snapshot *next;
  u32 count, at;
#ifdef WASTE_SHARED_MEMORY_V1
  pthread_t owner;
#endif
  FILE *entries[];
} flush_snapshot;
static flush_snapshot *flush_snapshots;
static void file_destroy(FILE *file);
static void file_io_recover(FILE *file, int abandon);
#ifdef WASTE_SHARED_MEMORY_V1
static int stdio_initialized;
static pthread_mutex_t registry_mutex = PTHREAD_MUTEX_INITIALIZER;
void __waste_mutex_after_fork(pthread_mutex_t *, pthread_t)
    __attribute__((visibility("hidden")));
static void file_io_after_fork(FILE *file, pthread_t survivor) {
  if (file->io_operation && file->io_owner != survivor) file_io_recover(file, 1);
}
void __waste_stdio_after_fork(pthread_t survivor) {
  __waste_mutex_after_fork(&registry_mutex, survivor);
  for (FILE *file = files; file; file = file->next) {
    file_io_after_fork(file, survivor);
    __waste_mutex_after_fork(&file->lock, survivor);
  }
  /* The fork wrapper holds admission across snapshot and repair. Retain the
   * surviving continuation's vector; discard every vanished peer's borrows,
   * including closed streams no longer reachable from the live registry. */
  flush_snapshot **link = &flush_snapshots;
  while (*link) {
    flush_snapshot *snapshot = *link;
    for (u32 i = snapshot->at; i < snapshot->count; i++)
      __waste_mutex_after_fork(&snapshot->entries[i]->lock, survivor);
    if (snapshot->owner == survivor) { link = &snapshot->next; continue; }
    *link = snapshot->next;
    for (u32 i = snapshot->at; i < snapshot->count; i++)
      if (!--snapshot->entries[i]->references) file_destroy(snapshot->entries[i]);
    free(snapshot);
  }
}
#endif

static int stdio_admission_enter(void) {
#ifdef WASTE_SHARED_MEMORY_V1
  return __waste_callback_admission_enter();
#else
  return 0;
#endif
}
static void stdio_admission_leave(int token) {
#ifdef WASTE_SHARED_MEMORY_V1
  __waste_callback_admission_leave(token);
#else
  (void)token;
#endif
}

static void stdio_cancel_point(void) {
#ifdef WASTE_SHARED_MEMORY_V1
  pthread_testcancel();
#endif
}

static void state_enter(void) {
#ifdef WASTE_SHARED_MEMORY_V1
  if (waste_kernel_mutation_enter_v1()) __builtin_trap();
#endif
}
static void state_leave(void) {
#ifdef WASTE_SHARED_MEMORY_V1
  if (waste_kernel_mutation_leave_v1()) __builtin_trap();
#endif
}

/* The FILE lock owns this journal. Descriptor effects and io.completed are
 * published by one host call; mutation scopes own the guest metadata commit.
 * An unfinished peer request has no completed descriptor effect to recover. */
static void file_io_recover(FILE *file, int abandon) {
  u32 operation = file->io_operation;
  if (!operation) return;
  if (!file->io.completed) {
    if (!abandon) __builtin_trap();
  } else {
    if (file->io.completed != 1 || file->io.reserved) __builtin_trap();
    i64 result = file->io.result;
    if (operation == WASTE_IO_READ) {
      if (result < 0) file->error = 1;
      else {
        if ((u64)result > file->capacity) __builtin_trap();
        file->position = 0; file->length = (u32)result;
        if (!result) file->end_of_file = 1;
      }
    } else if (operation == WASTE_IO_WRITE) {
      if (result <= 0) file->error = 1;
    } else if (operation == WASTE_IO_SEEK) {
      if (result >= 0) {
        file->position = file->length = 0;
        file->end_of_file = 0; file->pushback = EOF;
      }
    } else __builtin_trap();
  }
  file->io_operation = 0;
#ifdef WASTE_SHARED_MEMORY_V1
  file->io_owner = 0;
#endif
}
static void file_io_start(FILE *file, u32 operation) {
  if (file->io_operation) __builtin_trap();
  file->io = (file_io_receipt){0};
#ifdef WASTE_SHARED_MEMORY_V1
  file->io_owner = pthread_self();
#endif
  file->io_operation = operation;
}
static i64 file_io_finish(FILE *file, int status) {
  if (status) {
    if (status > 0 || file->io.completed) __builtin_trap();
    file->io.result = status; file->io.completed = 1;
  }
  i64 result = file->io.result;
  file_io_recover(file, 0);
  if (result < 0) errno = (int)-result;
  return result;
}

#ifdef WASTE_SHARED_MEMORY_V1
static int lock_acquire(pthread_mutex_t *lock, int try_only, int retain_scope) {
  for (;;) {
    int status = waste_kernel_mutation_enter_v1();
    if (status) return -status;
    status = pthread_mutex_trylock(lock);
    if (!status) {
      if (!retain_scope) state_leave();
      return 0;
    }
    state_leave();
    if (status != EBUSY || try_only) return status;
    status = waste_wait_word(&lock->_state, 1, WASTE_WAIT_CLOCK_NONE, 0);
    if (status && status != -EAGAIN && status != -EINTR) return -status;
  }
}
#endif

static void registry_enter(void) {
#ifdef WASTE_SHARED_MEMORY_V1
  if (lock_acquire(&registry_mutex, 0, 1)) __builtin_trap();
#endif
}
static void registry_leave(void) {
#ifdef WASTE_SHARED_MEMORY_V1
  if (pthread_mutex_unlock(&registry_mutex)) __builtin_trap();
  state_leave();
#endif
}
static int file_lock_raw(FILE *file) {
  if (!file || file->magic != FILE_MAGIC) return EBADF;
#ifdef WASTE_SHARED_MEMORY_V1
  return lock_acquire(&file->lock, 0, 0);
#else
  return 0;
#endif
}
__attribute__((visibility("hidden")))
void __waste_file_leave(FILE *file) {
#ifdef WASTE_SHARED_MEMORY_V1
  state_enter();
  if (pthread_mutex_unlock(&file->lock)) __builtin_trap();
  state_leave();
#else
  (void)file;
#endif
}
#ifdef WASTE_SHARED_MEMORY_V1
static void file_cancel_unlock(void *argument) {
  FILE *file = argument;
  state_enter(); file_io_recover(file, 1); state_leave();
  __waste_file_leave(file);
}
#endif
__attribute__((visibility("hidden")))
int __waste_file_enter(FILE *file) {
  int status = file_lock_raw(file);
  if (status) { errno = status; return 0; }
  if (file->flags & FILE_CLOSED) {
    __waste_file_leave(file); errno = EBADF; return 0;
  }
  return 1;
}
#ifdef WASTE_SHARED_MEMORY_V1
void flockfile(FILE *file) { (void)__waste_file_enter(file); }
int ftrylockfile(FILE *file) {
  if (!file || file->magic != FILE_MAGIC) return EBADF;
  int status = lock_acquire(&file->lock, 1, 0);
  if (!status && (file->flags & FILE_CLOSED)) {
    __waste_file_leave(file); return EBADF;
  }
  return status;
}
void funlockfile(FILE *file) { if (file) __waste_file_leave(file); }
#endif

static FILE *file_create(unsigned char *buffer, u32 capacity, u32 length,
                         u32 flags, i32 descriptor) {
  FILE *file = malloc(sizeof(*file));
  if (!file) return NULL;
  *file = (FILE){.magic = FILE_MAGIC, .descriptor = descriptor, .flags = flags,
    .access = flags & (FILE_READ | FILE_WRITE),
    .data = buffer, .capacity = capacity, .length = length <= capacity ? length : capacity,
    .position = flags & FILE_APPEND ? (length <= capacity ? length : capacity) : 0,
    .pushback = EOF, .buffer_mode = _IOFBF, .references = 1};
#ifdef WASTE_SHARED_MEMORY_V1
  pthread_mutexattr_t attr;
  if (pthread_mutexattr_init(&attr) || pthread_mutexattr_settype(&attr, PTHREAD_MUTEX_RECURSIVE) ||
      pthread_mutex_init(&file->lock, &attr)) { free(file); return NULL; }
  (void)pthread_mutexattr_destroy(&attr);
#endif
  return file;
}
static void file_destroy(FILE *file) {
  if (file->flags & FILE_OWN_BUFFER) free(file->data);
  file->magic = 0;
  free(file);
}
static void file_publish(FILE *file) {
  registry_enter();
  file->next = files; files = file; file_count++;
  registry_leave();
}
static void file_unpin(FILE *file) {
  int admission = stdio_admission_enter();
  registry_enter();
  int destroy = !--file->references;
  registry_leave();
  if (destroy) file_destroy(file);
  stdio_admission_leave(admission);
}

/* Legacy private allocator reset discards its old heap wholesale. Do not walk
 * or free registrations whose storage now belongs to the replacement heap. */
void waste_stdio_reset(void) {
#ifdef WASTE_SHARED_MEMORY_V1
  if (stdio_initialized) __builtin_trap();
#endif
  files = NULL; file_count = 0; flush_snapshots = NULL;
  standard_input = standard_output = standard_error = NULL;
}

int waste_stdio_init(u32 capacity) {
#ifdef WASTE_SHARED_MEMORY_V1
  if (stdio_initialized) { errno = EINVAL; return 0; }
#endif
  if (capacity < 64) capacity = 64;
  FILE *streams[3] = {NULL, NULL, NULL};
  for (unsigned i = 0; i < 3; i++) {
    unsigned char *data = malloc(capacity);
    if (!data) goto failed;
    streams[i] = file_create(data, capacity, 0,
        (i ? FILE_WRITE | FILE_APPEND : FILE_READ) | FILE_OWN_BUFFER, (int)i);
    if (!streams[i]) { free(data); goto failed; }
  }
  registry_enter();
  for (unsigned i = 0; i < 3; i++) { streams[i]->next = files; files = streams[i]; file_count++; }
  standard_input = streams[0]; standard_output = streams[1]; standard_error = streams[2];
#ifdef WASTE_SHARED_MEMORY_V1
  stdio_initialized = 1;
#endif
  registry_leave();
  return 1;
failed:
  for (unsigned i = 0; i < 3; i++) if (streams[i]) file_destroy(streams[i]);
  return 0;
}
FILE *waste_stdin(void) { return standard_input; }
FILE *waste_stdout(void) { return standard_output; }
FILE *waste_stderr(void) { return standard_error; }
unsigned char *waste_file_data(FILE *file) {
  if (!__waste_file_enter(file)) return NULL;
  unsigned char *data = file->data;
  __waste_file_leave(file); return data;
}
u32 waste_file_length(FILE *file) {
  if (!__waste_file_enter(file)) return 0;
  u32 length = file->length;
  __waste_file_leave(file); return length;
}
FILE *waste_fmemopen(void *buffer, u32 capacity, u32 length, u32 flags) {
  if ((!buffer && capacity) || !(flags & (FILE_READ | FILE_WRITE)) ||
      flags & ~(FILE_READ | FILE_WRITE | FILE_APPEND)) { errno = EINVAL; return NULL; }
  int admission = stdio_admission_enter();
  FILE *file = file_create(buffer, capacity, length, flags, -1);
  if (file) file_publish(file);
  stdio_admission_leave(admission);
  return file;
}
static int mode_flags(const char *mode, u32 *flags) {
  if (!mode || (mode[0] != 'r' && mode[0] != 'w' && mode[0] != 'a')) return 0;
  *flags = mode[0] == 'r' ? FILE_READ : FILE_WRITE;
  if (mode[0] == 'a') *flags |= FILE_APPEND;
  unsigned plus = 0, binary = 0;
  for (unsigned i = 1; mode[i]; i++) {
    if (mode[i] == '+' && !plus++) *flags |= FILE_READ | FILE_WRITE;
    else if (mode[i] != 'b' || binary++) return 0;
  }
  return 1;
}
static FILE *fdopen_impl(int descriptor, const char *mode) {
  u32 flags;
  if (!mode_flags(mode, &flags)) { errno = EINVAL; return NULL; }
  if (descriptor < 0) { errno = EBADF; return NULL; }
#ifndef WASTE_SHARED_MEMORY_V1
  if (!descriptor && standard_input) return standard_input;
  if (descriptor == 1 && standard_output) return standard_output;
  if (descriptor == 2 && standard_error) return standard_error;
#endif
#ifdef WASTE_POSIX_IO
  int actual = fcntl(descriptor, F_GETFL);
  if (actual < 0) return NULL;
  if (((flags & FILE_READ) && (actual & O_ACCMODE) == O_WRONLY) ||
      ((flags & FILE_WRITE) && (actual & O_ACCMODE) == O_RDONLY)) {
    errno = EINVAL; return NULL;
  }
#endif
  unsigned char *buffer = malloc(BUFSIZ);
  if (!buffer) return NULL;
  FILE *file = file_create(buffer, BUFSIZ, 0, flags | FILE_OWN_BUFFER, descriptor);
  if (!file) { free(buffer); return NULL; }
#ifdef WASTE_POSIX_IO
  if ((flags & FILE_APPEND) && !(actual & O_APPEND) && fcntl(descriptor, F_SETFL, actual | O_APPEND) < 0) {
    int saved = errno; file_destroy(file); errno = saved; return NULL;
  }
#endif
  file_publish(file); return file;
}
FILE *fdopen(int descriptor, const char *mode) {
  int admission = stdio_admission_enter();
  FILE *file = fdopen_impl(descriptor, mode);
  stdio_admission_leave(admission);
  return file;
}
static FILE *fopen_impl(const char *path, const char *mode) {
  u32 flags;
  if (!mode_flags(mode, &flags)) { errno = EINVAL; return NULL; }
#ifdef WASTE_POSIX_IO
  int options = flags & FILE_WRITE ? (flags & FILE_READ ? O_RDWR : O_WRONLY) : O_RDONLY;
  if (mode[0] != 'r') options |= O_CREAT;
  if (mode[0] == 'w') options |= O_TRUNC;
  if (mode[0] == 'a') options |= O_APPEND;
  int descriptor = stdio_kernel_open(path, options, 0666);
  if (descriptor < 0) return NULL;
  FILE *file = fdopen_impl(descriptor, mode);
  if (!file) { int saved = errno; stdio_kernel_close(descriptor); errno = saved; }
  return file;
#else
  (void)path; errno = ENOSYS; return NULL;
#endif
}
#ifdef WASTE_SHARED_MEMORY_V1
static void file_cancel_close(void *argument) { (void)fclose((FILE *)argument); }
#endif
FILE *fopen(const char *path, const char *mode) {
  stdio_cancel_point();
  int admission = stdio_admission_enter();
  FILE *file = fopen_impl(path, mode);
  stdio_admission_leave(admission);
#ifdef WASTE_SHARED_MEMORY_V1
  if (file) {
    pthread_cleanup_push(file_cancel_close, file);
    pthread_testcancel();
    pthread_cleanup_pop(0);
  } else pthread_testcancel();
#endif
  return file;
}

static size_t file_write(const void *pointer, size_t size, size_t members, FILE *file) {
  if (!size || !members) return 0;
  u64 wanted64 = (u64)size * members;
  if (wanted64 > UINT32_MAX) { errno = EOVERFLOW; return 0; }
  u32 wanted = (u32)wanted64;
  if (!(file->flags & FILE_WRITE)) {
    state_enter(); file->error = 1; state_leave(); errno = EBADF; return 0;
  }
#ifdef WASTE_POSIX_IO
  if (file->descriptor >= 0) {
    u32 done = 0;
#ifdef WASTE_SHARED_MEMORY_V1
    pthread_cleanup_push(file_cancel_unlock, file);
#endif
    while (done < wanted) {
      state_enter(); file_io_start(file, WASTE_IO_WRITE); state_leave();
      if (!done) WASTE_CANCEL_POINT_BEGIN();
      int status = stdio_kernel_io_result(WASTE_IO_WRITE, file->descriptor,
          (unsigned char *)pointer + done, wanted - done, 0, 0, &file->io);
      if (!done) {
        if (!status && file->io.result > 0) WASTE_CANCEL_POINT_COMMIT();
        else WASTE_CANCEL_POINT_END();
      }
      state_enter();
      i64 written = file_io_finish(file, status);
      state_leave();
      if (written <= 0) {
        if (!written) errno = EIO;
        state_enter(); file->error = 1; state_leave(); break;
      }
      done += (u32)written;
    }
#ifdef WASTE_SHARED_MEMORY_V1
    pthread_cleanup_pop(0);
#endif
    return done / size;
  }
#endif
  state_enter();
  u32 position = file->flags & FILE_APPEND ? file->length : file->position;
  u32 available = position < file->capacity ? file->capacity - position : 0;
  u32 copied = wanted < available ? wanted : available;
  if (copied) bytes_copy(file->data + position, pointer, copied);
  file->position = position + copied;
  if (file->position > file->length) file->length = file->position;
  if (copied != wanted) file->error = 1;
  state_leave();
  return copied / size;
}
static size_t file_read(void *pointer, size_t size, size_t members, FILE *file) {
  if (!size || !members || !pointer) return 0;
  u64 wanted64 = (u64)size * members;
  if (wanted64 > UINT32_MAX) { errno = EOVERFLOW; return 0; }
  if (!(file->flags & FILE_READ)) { errno = EBADF; return 0; }
  if (file->end_of_file && file->pushback == EOF) return 0;
  u32 copied = 0, wanted = (u32)wanted64;
#ifdef WASTE_SHARED_MEMORY_V1
  pthread_cleanup_push(file_cancel_unlock, file);
  /* fread/fgetc are cancellation points even when this call is satisfied from
     the FILE buffer and never reaches the engine's descriptor-read import. */
  pthread_testcancel();
#endif
  state_enter();
  if (file->pushback != EOF) {
    ((unsigned char *)pointer)[copied++] = (unsigned char)file->pushback;
    file->pushback = EOF;
  }
  while (copied < wanted) {
    if (file->position < file->length) {
      u32 count = file->length - file->position;
      if (count > wanted - copied) count = wanted - copied;
      bytes_copy((unsigned char *)pointer + copied, file->data + file->position, count);
      file->position += count; copied += count;
      continue;
    }
#ifdef WASTE_POSIX_IO
    if (file->descriptor >= 0) {
      file_io_start(file, WASTE_IO_READ);
      state_leave();
      WASTE_CANCEL_POINT_BEGIN();
      int status = stdio_kernel_io_result(WASTE_IO_READ, file->descriptor, file->data,
          file->buffer_mode == _IONBF ? 1 : file->capacity, 0, 0, &file->io);
      WASTE_CANCEL_POINT_END();
      i64 received = file->io.result;
      state_enter();
      received = file_io_finish(file, status);
      if (received < 0) { file->error = 1; break; }
      if (received) continue;
    }
#endif
    file->end_of_file = 1; break;
  }
  state_leave();
#ifdef WASTE_SHARED_MEMORY_V1
  pthread_cleanup_pop(0);
#endif
  return copied / size;
}
size_t fwrite(const void *pointer, size_t size, size_t members, FILE *file) {
  stdio_cancel_point();
  if (!size || !members || !__waste_file_enter(file)) return 0;
  size_t result = file_write(pointer, size, members, file);
  __waste_file_leave(file); stdio_cancel_point(); return result;
}
size_t fread(void *pointer, size_t size, size_t members, FILE *file) {
  stdio_cancel_point();
  if (!size || !members || !__waste_file_enter(file)) return 0;
  size_t result = file_read(pointer, size, members, file);
  __waste_file_leave(file); stdio_cancel_point(); return result;
}
static int file_get(FILE *file) {
  unsigned char value;
  return file_read(&value, 1, 1, file) == 1 ? value : EOF;
}
int fgetc(FILE *file) {
  stdio_cancel_point();
  if (!__waste_file_enter(file)) return EOF;
  int result = file_get(file); __waste_file_leave(file); stdio_cancel_point(); return result;
}
int getc(FILE *file) { return fgetc(file); }
int ungetc(int character, FILE *file) {
  if (character == EOF || !__waste_file_enter(file)) return EOF;
  int result = EOF;
  state_enter();
  if ((file->flags & FILE_READ) && file->pushback == EOF) {
    result = file->pushback = (unsigned char)character; file->end_of_file = 0;
  }
  state_leave(); __waste_file_leave(file); return result;
}
ssize_t getdelim(char **line, size_t *capacity, int delimiter, FILE *file) {
  stdio_cancel_point();
  if (!line || !capacity) { errno = EINVAL; return -1; }
  if (!__waste_file_enter(file)) return -1;
  ssize_t result = -1;
  if (!*line || *capacity < 2) {
    size_t next = *capacity < 2 ? 128 : *capacity;
    char *replacement = realloc(*line, next);
    if (!replacement) goto done;
    *line = replacement; *capacity = next;
  }
  size_t length = 0;
  for (;;) {
    int value = file_get(file);
    if (value == EOF) { if (!length) goto done; break; }
    if (length >= INT_MAX - 1) { errno = EOVERFLOW; goto done; }
    if (length + 1 >= *capacity) {
      size_t next = *capacity > INT_MAX / 2 ? INT_MAX : *capacity * 2;
      char *replacement = realloc(*line, next);
      if (!replacement) goto done;
      *line = replacement; *capacity = next;
    }
    (*line)[length++] = (char)value;
    if (value == (unsigned char)delimiter) break;
  }
  (*line)[length] = 0; result = (ssize_t)length;
done:
  __waste_file_leave(file); stdio_cancel_point(); return result;
}
ssize_t getline(char **line, size_t *capacity, FILE *file) { return getdelim(line, capacity, '\n', file); }
int fputc(int character, FILE *file) {
  unsigned char byte = (unsigned char)character;
  return fwrite(&byte, 1, 1, file) == 1 ? byte : EOF;
}
int putc(int character, FILE *file) { return fputc(character, file); }
int putchar(int character) { return fputc(character, standard_output); }
int fputs(const char *text, FILE *file) {
  size_t length = c_length(text);
  return fwrite(text, 1, length, file) == length ? (int)length : EOF;
}
int puts(const char *text) {
  stdio_cancel_point();
  FILE *file = standard_output;
  if (!__waste_file_enter(file)) return EOF;
  size_t length = c_length(text);
  int result = EOF;
  if (file_write(text, 1, length, file) == length && file_write("\n", 1, 1, file) == 1) result = '\n';
  __waste_file_leave(file); stdio_cancel_point(); return result;
}

#define FILE_QUERY(name, type, fallback, expression) \
  type name(FILE *file) { \
    if (!__waste_file_enter(file)) return fallback; \
    type result = (expression); __waste_file_leave(file); return result; \
  }
FILE_QUERY(feof, int, 0, file->end_of_file)
FILE_QUERY(ferror, int, 1, file->error)
FILE_QUERY(fileno, int, -1, file->descriptor)
FILE_QUERY(__fpending, size_t, 0, 0)
FILE_QUERY(__freading, int, 0, !!(file->flags & FILE_READ))
FILE_QUERY(__fwriting, int, 0, !!(file->flags & FILE_WRITE))
FILE_QUERY(__freadahead, size_t, 0, file->flags & FILE_READ ?
    file->length - file->position + (file->pushback != EOF) : 0)
#undef FILE_QUERY
void clearerr(FILE *file) {
  if (!__waste_file_enter(file)) return;
  state_enter(); file->error = file->end_of_file = 0; state_leave(); __waste_file_leave(file);
}
void __fseterr(FILE *file) {
  if (!__waste_file_enter(file)) return;
  state_enter(); file->error = 1; state_leave(); __waste_file_leave(file);
}
int fpurge(FILE *file) {
  if (!__waste_file_enter(file)) return -1;
  state_enter(); file->length = file->position = 0; file->pushback = EOF; state_leave();
  __waste_file_leave(file); return 0;
}
void __fpurge(FILE *file) { (void)fpurge(file); }

static int file_seek(FILE *file, i64 offset, int whence) {
  if (whence != SEEK_SET && whence != SEEK_CUR && whence != SEEK_END) { errno = EINVAL; return -1; }
#ifdef WASTE_POSIX_IO
  if (file->descriptor >= 0) {
    i64 relative = offset;
    if (whence == SEEK_CUR && (file->flags & FILE_READ)) {
      i64 unread = (i64)(file->length - file->position) + (file->pushback != EOF);
      if (relative < INT64_MIN + unread) { errno = EOVERFLOW; return -1; }
      relative -= unread;
    }
    state_enter(); file_io_start(file, WASTE_IO_SEEK); state_leave();
    int status = stdio_kernel_io_result(WASTE_IO_SEEK, file->descriptor, NULL, 0,
                                       relative, whence, &file->io);
    state_enter();
    i64 result = file_io_finish(file, status);
    state_leave(); return result < 0 ? -1 : 0;
  }
#endif
  i64 base = whence == SEEK_CUR ? (i64)file->position - (file->pushback != EOF) :
             whence == SEEK_END ? file->length : 0;
  if ((offset > 0 && base > INT64_MAX - offset) ||
      (offset < 0 && base < INT64_MIN - offset)) { errno = EOVERFLOW; return -1; }
  i64 position = base + offset;
  if (position < 0 || (u64)position > file->length) { errno = EINVAL; return -1; }
  state_enter(); file->position = (u32)position; file->end_of_file = 0; file->pushback = EOF;
  state_leave(); return 0;
}
int fseek(FILE *file, long offset, int whence) {
  stdio_cancel_point();
  if (!__waste_file_enter(file)) { stdio_cancel_point(); return -1; }
  int result = file_seek(file, offset, whence);
  __waste_file_leave(file); stdio_cancel_point(); return result;
}
int fseeko(FILE *file, off_t offset, int whence) { return fseek(file, offset, whence); }
int fseeko64(FILE *file, off64_t offset, int whence) {
  stdio_cancel_point();
  if (!__waste_file_enter(file)) { stdio_cancel_point(); return -1; }
  int result = file_seek(file, offset, whence);
  __waste_file_leave(file); stdio_cancel_point(); return result;
}
off64_t ftello64(FILE *file) {
  stdio_cancel_point();
  if (!__waste_file_enter(file)) { stdio_cancel_point(); return -1; }
  i64 position = file->position;
#ifdef WASTE_POSIX_IO
  if (file->descriptor >= 0) {
    position = lseek64(file->descriptor, 0, SEEK_CUR);
    if (position < 0) {
      __waste_file_leave(file); stdio_cancel_point(); return -1;
    }
    if (file->flags & FILE_READ) position -= file->length - file->position;
  }
#endif
  if (file->pushback != EOF) position--;
  __waste_file_leave(file); stdio_cancel_point(); return position;
}
long ftell(FILE *file) {
  i64 position = ftello64(file);
  if (position > LONG_MAX) { errno = EOVERFLOW; return -1; }
  return (long)position;
}
off_t ftello(FILE *file) { return ftell(file); }
void rewind(FILE *file) {
  stdio_cancel_point();
  if (!__waste_file_enter(file)) { stdio_cancel_point(); return; }
  if (!file_seek(file, 0, SEEK_SET)) {
    state_enter(); file->error = file->end_of_file = 0; state_leave();
  }
  __waste_file_leave(file); stdio_cancel_point();
}
char *fgets(char *destination, int count, FILE *file) {
  stdio_cancel_point();
  if (!destination || count <= 0 || !__waste_file_enter(file)) return NULL;
  int written = 0;
  while (written + 1 < count) {
    int value = file_get(file);
    if (value == EOF) break;
    destination[written++] = (char)value;
    if (value == '\n') break;
  }
  char *result = written || count == 1 ? destination : NULL;
  if (result) destination[written] = 0;
  __waste_file_leave(file); stdio_cancel_point(); return result;
}
int setvbuf(FILE *file, char *buffer, int mode, size_t size) {
  if (mode != _IOFBF && mode != _IOLBF && mode != _IONBF) { errno = EINVAL; return -1; }
  if (!__waste_file_enter(file)) return -1;
  int admission = stdio_admission_enter();
  int result = -1;
  if (file->length != file->position || file->pushback != EOF) { errno = EBUSY; goto done; }
  if (mode == _IONBF && !buffer) {
    state_enter(); file->buffer_mode = mode; state_leave(); result = 0; goto done;
  }
  if (buffer && !size) {
    if (mode != _IONBF) { errno = EINVAL; goto done; }
    size = 1;
  }
  if (!size) size = BUFSIZ;
  int owned = buffer == NULL;
  unsigned char *data = buffer ? (unsigned char *)buffer : malloc(size);
  if (!data) goto done;
  unsigned char *old = file->flags & FILE_OWN_BUFFER ? file->data : NULL;
  state_enter(); file->data = data; file->capacity = size; file->length = file->position = 0;
  file->pushback = EOF; file->buffer_mode = mode;
  file->flags = (file->flags & ~FILE_OWN_BUFFER) | (owned ? FILE_OWN_BUFFER : 0);
  state_leave();
  if (old && old != data) free(old);
  result = 0;
done:
  stdio_admission_leave(admission);
  __waste_file_leave(file); return result;
}
void setbuf(FILE *file, char *buffer) { (void)setvbuf(file, buffer, buffer ? _IOFBF : _IONBF, BUFSIZ); }

static int file_flush(FILE *file) {
  if (file->flags & FILE_CLOSED) return 0; /* Pinned global snapshot raced close. */
#ifdef WASTE_POSIX_IO
  if (file->descriptor >= 0 && (file->flags & FILE_READ) &&
      (file->position != file->length || file->pushback != EOF))
    return file_seek(file, 0, SEEK_CUR);
#endif
  return 0; /* Descriptor output and memory-stream writes are already committed. */
}
static int fflush_impl(FILE *file) {
  if (file) {
    if (!__waste_file_enter(file)) return EOF;
    int result = file_flush(file); __waste_file_leave(file); return result;
  }
  flush_snapshot *snapshot = NULL;
  u32 count = 0;
  /* Allocation through publication shares fork admission. No registry mutex
   * spans allocation, and no admission lock spans waiting for a stream or
   * blocking I/O. */
  int admission = stdio_admission_enter();
  for (;;) {
    registry_enter(); u32 capacity = file_count; registry_leave();
    if (!capacity) { stdio_admission_leave(admission); return 0; }
    if (capacity > (UINT32_MAX - sizeof(*snapshot)) / sizeof(FILE *)) {
      stdio_admission_leave(admission); errno = EOVERFLOW; return EOF;
    }
    snapshot = malloc(sizeof(*snapshot) + capacity * sizeof(FILE *));
    if (!snapshot) { stdio_admission_leave(admission); return EOF; }
    snapshot->at = snapshot->count = 0;
#ifdef WASTE_SHARED_MEMORY_V1
    snapshot->owner = pthread_self();
#endif
    registry_enter();
    if (file_count > capacity) { registry_leave(); free(snapshot); continue; }
    for (FILE *entry = files; entry; entry = entry->next) {
      if (!(entry->access & FILE_WRITE)) continue;
      if (entry->references == UINT_MAX) {
        while (count) snapshot->entries[--count]->references--;
        registry_leave(); free(snapshot); stdio_admission_leave(admission);
        errno = EOVERFLOW; return EOF;
      }
      entry->references++; snapshot->entries[count++] = entry;
    }
    snapshot->count = count;
    snapshot->next = flush_snapshots;
    flush_snapshots = snapshot;
    registry_leave(); break;
  }
  stdio_admission_leave(admission);
  int result = 0;
  for (u32 i = 0; i < count; i++) {
    FILE *entry = snapshot->entries[i];
    int status = file_lock_raw(entry);
    if (status) { errno = status; result = EOF; }
    else {
      if (file_flush(entry)) result = EOF;
      __waste_file_leave(entry);
    }
    admission = stdio_admission_enter();
    registry_enter();
    snapshot->at = i + 1;
    int destroy = !--entry->references;
    registry_leave();
    if (destroy) file_destroy(entry);
    stdio_admission_leave(admission);
  }
  admission = stdio_admission_enter();
  registry_enter();
  flush_snapshot **link = &flush_snapshots;
  while (*link && *link != snapshot) link = &(*link)->next;
  if (!*link) __builtin_trap();
  *link = snapshot->next;
  registry_leave();
  free(snapshot);
  stdio_admission_leave(admission);
  return result;
}
int fflush(FILE *file) {
  stdio_cancel_point();
  int result = fflush_impl(file);
  stdio_cancel_point();
  return result;
}
int fclose(FILE *file) {
  stdio_cancel_point();
  if (!__waste_file_enter(file)) return EOF;
#ifdef WASTE_SHARED_MEMORY_V1
  int old_cancel_state = PTHREAD_CANCEL_ENABLE;
  if (pthread_setcancelstate(PTHREAD_CANCEL_DISABLE, &old_cancel_state))
    __builtin_trap();
#endif
  int admission = stdio_admission_enter();
  int result = 0;
#ifdef WASTE_POSIX_IO
  if (file->descriptor >= 0
#ifndef WASTE_SHARED_MEMORY_V1
      && file->descriptor > 2
#endif
      ) {
#ifdef WASTE_SHARED_MEMORY_V1
    pthread_cleanup_push(file_cancel_unlock, file);
#endif
    if (stdio_kernel_close(file->descriptor) < 0) result = EOF;
#ifdef WASTE_SHARED_MEMORY_V1
    pthread_cleanup_pop(0);
#endif
  }
#endif
  registry_enter();
  file->flags |= FILE_CLOSED;
  FILE **link = &files;
  while (*link && *link != file) link = &(*link)->next;
  if (*link) { *link = file->next; file_count--; }
  if (standard_input == file) standard_input = NULL;
  if (standard_output == file) standard_output = NULL;
  if (standard_error == file) standard_error = NULL;
  registry_leave();
  __waste_file_leave(file);
  file_unpin(file); /* Keep the base reference until after releasing its lock. */
  stdio_admission_leave(admission);
#ifdef WASTE_SHARED_MEMORY_V1
  if (pthread_setcancelstate(old_cancel_state, NULL)) __builtin_trap();
  if (old_cancel_state == PTHREAD_CANCEL_ENABLE) pthread_testcancel();
#endif
  return result;
}
