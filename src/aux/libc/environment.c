/* Process environment. API readers and writers share a short mutation lock;
 * copied values are interned until image replacement, so returned getenv
 * pointers do not become dangling when another API writer replaces a value.
 * Direct environ assignment/traversal and edits to borrowed strings still
 * require application synchronization. These APIs are not signal-safe. */
#include "include/helper.h"
#include "include/environment.h"
#include "include/mutation.h"
#include "include/fork-admission.h"
#include <errno.h>
#ifdef WASTE_SHARED_MEMORY_V1
#include <pthread.h>
#include <waste/wait.h>
static pthread_mutex_t environment_mutex = PTHREAD_MUTEX_INITIALIZER;
void __waste_mutex_after_fork(pthread_mutex_t *, pthread_t)
    __attribute__((visibility("hidden")));
void __waste_environment_after_fork(pthread_t survivor) {
  __waste_mutex_after_fork(&environment_mutex, survivor);
}
#endif

char **environ;
/* Shared-v1 code can reach the provider's process-local data through a
 * function import even when its module cannot relocate imported data. */
char ***waste_environ_location(void) { return &environ; }
static char **owned_environment;
typedef struct environment_string {
  struct environment_string *next;
  char text[];
} environment_string;
static environment_string *strings;

static void environment_enter(void) {
#ifdef WASTE_SHARED_MEMORY_V1
  for (;;) {
    if (waste_kernel_mutation_enter_v1()) __builtin_trap();
    int status = pthread_mutex_trylock(&environment_mutex);
    if (!status) return;
    if (waste_kernel_mutation_leave_v1()) __builtin_trap();
    if (status != EBUSY) __builtin_trap();
    status = waste_wait_word(&environment_mutex._state, 1, WASTE_WAIT_CLOCK_NONE, 0);
    if (status && status != -EAGAIN && status != -EINTR) __builtin_trap();
  }
#endif
}
static void environment_leave(void) {
#ifdef WASTE_SHARED_MEMORY_V1
  if (pthread_mutex_unlock(&environment_mutex) || waste_kernel_mutation_leave_v1()) __builtin_trap();
#endif
}

void waste_environment_reset(void) {
  environ = NULL;
  owned_environment = NULL;
  strings = NULL;
}
void waste_environ_set(char **environment) { environ = environment; }

static size_t name_length(const char *name) {
  if (!name || !*name) return 0;
  size_t length = 0;
  while (name[length]) {
    if (name[length] == '=') return 0;
    length++;
  }
  return length;
}
static int matches(const char *entry, const char *name, size_t length) {
  size_t at = 0;
  while (at < length && entry[at] == name[at]) at++;
  return at == length && entry[at] == '=';
}
static char *find_value(const char *name, size_t length) {
  if (environ) for (size_t at = 0; environ[at]; at++)
    if (matches(environ[at], name, length)) return environ[at] + length + 1;
  return NULL;
}
static size_t environment_count(void) {
  size_t count = 0;
  if (environ) while (environ[count]) count++;
  return count;
}

char *getenv(const char *name) {
  size_t length = name_length(name);
  if (!length) return NULL;
  environment_enter();
  char *value = find_value(name, length);
  environment_leave();
  return value;
}
char *secure_getenv(const char *name) { return getenv(name); }

static int setenv_impl(const char *name, const char *value, int overwrite) {
  size_t length = name_length(name);
  if (!length || !value) { errno = EINVAL; return -1; }
  environment_enter();
  char *existing = find_value(name, length);
  int unchanged = existing && (!overwrite || !c_compare(existing, value));
  environment_leave();
  if (unchanged) return 0;

  u64 bytes = (u64)length + c_length(value) + 2 + sizeof(environment_string);
  if (bytes > (size_t)-1) { errno = ENOMEM; return -1; }
  environment_string *candidate = malloc((size_t)bytes);
  if (!candidate) { errno = ENOMEM; return -1; }
  bytes_copy(candidate->text, name, length);
  candidate->text[length] = '=';
  bytes_copy(candidate->text + length + 1, value, c_length(value) + 1);
  char **vector = NULL;
  size_t capacity = 0;
  for (;;) {
    environment_enter();
    existing = find_value(name, length);
    if (existing && (!overwrite || !c_compare(existing, candidate->text + length + 1))) {
      environment_leave();
      free(candidate);
      free(vector);
      return 0;
    }
    size_t count = environment_count();
    if (count > (size_t)-1 / sizeof(char *) - 2) {
      environment_leave(); free(candidate); free(vector); errno = ENOMEM; return -1;
    }
    if (capacity < count + 2) {
      environment_leave();
      free(vector);
      capacity = count + 2;
      vector = malloc(capacity * sizeof(char *));
      if (!vector) { free(candidate); errno = ENOMEM; return -1; }
      continue; /* Count and lookup may have changed during allocation. */
    }
    environment_string *interned = strings;
    while (interned && c_compare(interned->text, candidate->text)) interned = interned->next;
    if (!interned) {
      candidate->next = strings;
      strings = interned = candidate;
      candidate = NULL;
    }
    size_t out = 0;
    int inserted = 0;
    for (size_t at = 0; at < count; at++) {
      char *entry = environ[at];
      if (!matches(entry, name, length)) vector[out++] = entry;
      else if (!inserted) { vector[out++] = interned->text; inserted = 1; }
    }
    if (!inserted) vector[out++] = interned->text;
    vector[out] = NULL;
    char **retired = owned_environment;
    owned_environment = environ = vector;
    environment_leave();
    free(retired);
    free(candidate);
    return 0;
  }
}

int setenv(const char *name, const char *value, int overwrite) {
  int admission = __waste_fork_admission_enter();
  int result = setenv_impl(name, value, overwrite);
  __waste_fork_admission_leave(admission);
  return result;
}

int unsetenv(const char *name) {
  size_t length = name_length(name);
  if (!length) { errno = EINVAL; return -1; }
  environment_enter();
  size_t out = 0;
  if (environ) {
    for (size_t at = 0; environ[at]; at++)
      if (!matches(environ[at], name, length)) environ[out++] = environ[at];
    environ[out] = NULL;
  }
  environment_leave();
  return 0;
}

static int putenv_impl(char *entry) {
  if (!entry || !*entry) { errno = EINVAL; return -1; }
  size_t length = 0;
  while (entry[length] && entry[length] != '=') length++;
  if (!length) { errno = EINVAL; return -1; }
  if (!entry[length]) {
    char *name = malloc(length + 1);
    if (!name) { errno = ENOMEM; return -1; }
    bytes_copy(name, entry, length);
    name[length] = 0;
    int result = unsetenv(name);
    free(name);
    return result;
  }
  char **vector = NULL;
  size_t capacity = 0;
  for (;;) {
    environment_enter();
    size_t count = environment_count();
    if (count > (size_t)-1 / sizeof(char *) - 2) {
      environment_leave(); free(vector); errno = ENOMEM; return -1;
    }
    if (capacity < count + 2) {
      environment_leave();
      free(vector);
      capacity = count + 2;
      vector = malloc(capacity * sizeof(char *));
      if (!vector) { errno = ENOMEM; return -1; }
      continue;
    }
    size_t out = 0;
    int inserted = 0;
    for (size_t at = 0; at < count; at++) {
      char *current = environ[at];
      if (!matches(current, entry, length)) vector[out++] = current;
      else if (!inserted) { vector[out++] = entry; inserted = 1; }
    }
    if (!inserted) vector[out++] = entry;
    vector[out] = NULL;
    char **retired = owned_environment;
    owned_environment = environ = vector;
    environment_leave();
    free(retired);
    return 0;
  }
}

int putenv(char *entry) {
  int admission = __waste_fork_admission_enter();
  int result = putenv_impl(entry);
  __waste_fork_admission_leave(admission);
  return result;
}

static char **environment_snapshot_impl(void) {
  char **vector = NULL;
  size_t capacity = 0;
  for (;;) {
    environment_enter();
    size_t count = environment_count();
    if (count > (size_t)-1 / sizeof(char *) - 1) {
      environment_leave(); free(vector); errno = ENOMEM; return NULL;
    }
    if (capacity < count + 1) {
      environment_leave();
      free(vector);
      capacity = count + 1;
      vector = malloc(capacity * sizeof(char *));
      if (!vector) { errno = ENOMEM; return NULL; }
      continue;
    }
    for (size_t at = 0; at < count; at++) vector[at] = environ[at];
    vector[count] = NULL;
    environment_leave();
    return vector;
  }
}

char **waste_environment_snapshot(void) {
  int admission = __waste_fork_admission_enter();
  char **result = environment_snapshot_impl();
  __waste_fork_admission_leave(admission);
  /* The returned vector is now caller-owned, like the exec argument vector. */
  return result;
}
