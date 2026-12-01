#include <spawn.h>
#include <errno.h>
#include <fcntl.h>
#include <pthread.h>
#include <signal.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/resource.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <unistd.h>

static uint32_t rows[256];
static unsigned used;
static int fresh = 42;
static void record(int64_t value) { rows[used++] = uint32_t(value); }
static char* text(const char* value) { return const_cast<char*>(value); }
static char* child_env[] = {text("SPAWN_TAG=child"), text("PATH=/unused"), nullptr};
static void run(const char* path, const posix_spawn_file_actions_t* actions,
                const posix_spawnattr_t* attr, char* const argv[], bool search = false) {
  pid_t pid = 999; errno = 77;
  int result = search ? posix_spawnp(&pid, path, actions, attr, argv, child_env)
                      : posix_spawn(&pid, path, actions, attr, argv, child_env);
  record(result); record(result ? pid == 999 : pid > 0); record(errno);
  int status = -1;
  record(result ? 0 : waitpid(pid, &status, 0) == pid); record(result ? 0 : status);
}
static void handler(int) {}
struct Worker { unsigned index, calls, failures; int error; } workers[2];
static void* worker(void* value) {
  Worker* state = static_cast<Worker*>(value); errno = 60 + state->index;
  for (unsigned i = 0; i < 3; i++) {
    char code[12]; snprintf(code, sizeof(code), "%u", 20 + state->index);
    char* args[] = {text("worker"), text("exit"), code, nullptr};
    pid_t pid = 999;
    int result = posix_spawn(&pid, "/tmp/java-zero-spawn.wasm", nullptr, nullptr, args, child_env);
    state->calls++;
    int status = -1;
    if (result || pid <= 0 || waitpid(pid, &status, 0) != pid || status != int((20 + state->index) << 8))
      state->failures++;
  }
  state->error = errno;
  return nullptr;
}
int main(int argc, char** argv) {
  if (argc > 1 && !strcmp(argv[1], "exit")) return atoi(argv[2]);
  if (argc > 1 && !strcmp(argv[1], "fresh")) return fresh;
  if (argc > 1 && !strcmp(argv[1], "observe")) {
    uint32_t observed[16] = {0};
    observed[0] = argc; observed[1] = !strcmp(argv[2], "payload");
    observed[2] = !strcmp(argv[0], "external-argv");
    observed[3] = getenv("SPAWN_TAG") && !strcmp(getenv("SPAWN_TAG"), "child");
    observed[4] = getenv("PATH") && !strcmp(getenv("PATH"), "/unused");
    sigset_t mask; sigprocmask(SIG_BLOCK, nullptr, &mask);
    observed[5] = sigismember(&mask, SIGUSR1); observed[6] = sigismember(&mask, SIGTERM);
    struct sigaction action;
    sigaction(SIGUSR2, nullptr, &action); observed[7] = action.sa_handler == SIG_DFL;
    sigaction(SIGUSR1, nullptr, &action); observed[8] = action.sa_handler == SIG_DFL;
    observed[9] = getpgrp() == getpid(); observed[10] = getuid(); observed[11] = geteuid();
    char input[3] = {0}; observed[12] = read(3, input, 3) == 3 && !memcmp(input, "abc", 3);
    observed[13] = fcntl(atoi(argv[3]), F_GETFD);
    observed[14] = fcntl(atoi(argv[4]), F_GETFD); observed[15] = errno;
    return write(1, observed, sizeof(observed)) == sizeof(observed) ? 0 : 90;
  }
  /* The standalone binary profile has no WAST interpreter. Its separate
   * acceptance run keeps these file actions and executes the real true binary. */
  bool portable = argc > 1 && !strcmp(argv[1], "portable");
  record(sizeof(posix_spawnattr_t)); record(sizeof(posix_spawn_file_actions_t));
  posix_spawnattr_t attr;
  errno = 77; record(posix_spawnattr_init(&attr));
  short flags = 99; pid_t group = 99; sigset_t mask, copied;
  record(posix_spawnattr_getflags(&attr, &flags)); record(flags);
  record(posix_spawnattr_getpgroup(&attr, &group)); record(group);
  sigemptyset(&mask); sigaddset(&mask, SIGUSR1); sigaddset(&mask, SIGTERM);
  record(posix_spawnattr_setsigmask(&attr, &mask)); record(posix_spawnattr_getsigmask(&attr, &copied));
  record(sigismember(&copied, SIGUSR1)); record(sigismember(&copied, SIGTERM));
  sigemptyset(&copied); sigaddset(&copied, SIGUSR2);
  record(posix_spawnattr_setsigdefault(&attr, &copied)); record(posix_spawnattr_getsigdefault(&attr, &mask));
  record(sigismember(&mask, SIGUSR2)); record(posix_spawnattr_setpgroup(&attr, 0));
  record(posix_spawnattr_setflags(&attr, POSIX_SPAWN_SETPGROUP | POSIX_SPAWN_SETSIGDEF | POSIX_SPAWN_SETSIGMASK | POSIX_SPAWN_RESETIDS));
  record(posix_spawnattr_setflags(&attr, POSIX_SPAWN_SETSCHEDPARAM));
  record(posix_spawnattr_setflags(&attr, short(0x80))); record(posix_spawnattr_getflags(&attr, &flags)); record(flags);
  record(posix_spawnattr_setpgroup(&attr, -1)); record(posix_spawnattr_getpgroup(&attr, &group)); record(group); record(errno);
  char* shell[] = {text("sh"), text("-c"), text("exit 7"), nullptr};
  run("/bin/sh", nullptr, nullptr, shell);
  char* exit_args[] = {text("child"), text("exit"), text("13"), nullptr};
  run("/missing/spawn-program", nullptr, nullptr, exit_args);
  run("/tmp/java-spawn-denied", nullptr, nullptr, exit_args);
  run("/tmp/java-spawn-invalid", nullptr, nullptr, exit_args);
  run("/tmp/java-zero-spawn.wasm", nullptr, nullptr, nullptr);
  fresh = 99;
  char* fresh_args[] = {text("fresh-child"), text("fresh"), nullptr};
  run("/tmp/java-zero-spawn.wasm", nullptr, nullptr, fresh_args);
  /* Staging a regular file does not implicitly create guest directories. */
  if (mkdir("/tmp/java-spawn-path", 0755) && errno != EEXIST) return 92;
  setenv("PATH", "/missing:/tmp/java-spawn-path", 1);
  run("probe", nullptr, nullptr, exit_args, true);
  char* script[] = {text("script"), nullptr}; run("/tmp/java-spawn-script", nullptr, nullptr, script);
  pid_t untouched = 999; errno = 77;
  record(posix_spawn(nullptr, "/usr/bin/true", nullptr, nullptr, exit_args, child_env)); record(errno);
  record(posix_spawn(&untouched, nullptr, nullptr, nullptr, exit_args, child_env)); record(untouched); record(errno);
  record(posix_spawn(&untouched, "", nullptr, nullptr, exit_args, child_env)); record(untouched); record(errno);
  int fds[2]; record(pipe(fds));
  int keep = open("/dev/null", O_RDWR | O_CLOEXEC), drop = open("/dev/null", O_RDWR | O_CLOEXEC);
  record(keep >= 0 && drop >= 0);
  posix_spawn_file_actions_t actions;
  record(posix_spawn_file_actions_init(&actions));
  record(posix_spawn_file_actions_adddup2(&actions, fds[1], 1));
  record(posix_spawn_file_actions_addclose(&actions, fds[0])); record(posix_spawn_file_actions_addclose(&actions, fds[1]));
  char input_path[] = "/tmp/java-spawn-input";
  record(posix_spawn_file_actions_addopen(&actions, 3, input_path, O_RDONLY, 0)); input_path[5] = '!';
  record(posix_spawn_file_actions_adddup2(&actions, keep, keep));
  record(posix_spawn_file_actions_addclose(&actions, -1));
  record(posix_spawn_file_actions_adddup2(&actions, keep, 64));
  struct sigaction before1, before2, action = {};
  action.sa_handler = handler; sigemptyset(&action.sa_mask); sigaction(SIGUSR1, &action, &before1);
  action.sa_handler = SIG_IGN; sigaction(SIGUSR2, &action, &before2);
  sigset_t old_mask; sigemptyset(&mask); sigprocmask(SIG_SETMASK, &mask, &old_mask);
  char keep_text[12], drop_text[12]; snprintf(keep_text, sizeof(keep_text), "%d", keep); snprintf(drop_text, sizeof(drop_text), "%d", drop);
  char* observe_args[] = {text("external-argv"), text("observe"), text("payload"), keep_text, drop_text, nullptr};
  pid_t pid = 999; errno = 77;
  int spawned = posix_spawn(&pid, "/tmp/java-zero-spawn.wasm", &actions, &attr, observe_args, child_env);
  record(spawned); record(pid > 0); record(errno); record(close(fds[1]));
  uint32_t observed[16] = {0}; size_t received = 0;
  while (received < sizeof(observed)) {
    ssize_t n = read(fds[0], reinterpret_cast<char*>(observed) + received, sizeof(observed) - received);
    if (n <= 0) break; received += n;
  }
  record(received); for (unsigned i = 0; i < 16; i++) record(observed[i]);
  int status = -1; record(waitpid(pid, &status, 0) == pid); record(status);
  record(close(fds[0])); record(fcntl(keep, F_GETFD)); record(fcntl(drop, F_GETFD));
  sigaction(SIGUSR1, nullptr, &action); record(action.sa_handler == handler);
  sigaction(SIGUSR2, nullptr, &action); record(action.sa_handler == SIG_IGN);
  sigprocmask(SIG_BLOCK, nullptr, &mask); record(sigismember(&mask, SIGUSR1)); record(sigismember(&mask, SIGTERM));
  sigaction(SIGUSR1, &before1, nullptr); sigaction(SIGUSR2, &before2, nullptr); sigprocmask(SIG_SETMASK, &old_mask, nullptr);
  record(close(keep)); record(close(drop)); record(posix_spawn_file_actions_destroy(&actions));
  record(posix_spawn_file_actions_destroy(&actions)); record(posix_spawnattr_destroy(&attr));
  flags = 55; record(posix_spawnattr_getflags(&attr, &flags)); record(flags);
  record(posix_spawn_file_actions_init(&actions)); record(posix_spawn_file_actions_addclose(&actions, 31));
  run("/usr/bin/true", &actions, nullptr, exit_args); record(posix_spawn_file_actions_destroy(&actions));
  record(posix_spawn_file_actions_init(&actions));
  record(posix_spawn_file_actions_addopen(&actions, 1, "/missing/spawn-file", O_WRONLY, 0));
  run("/usr/bin/true", &actions, nullptr, exit_args); record(posix_spawn_file_actions_destroy(&actions));
  record(posix_spawn_file_actions_init(&actions));
  record(posix_spawn_file_actions_addopen(&actions, 1, "/dev/null", O_WRONLY, 0));
  char* wast[] = {text("wast"), text("/tmp/java-spawn-child.wast"), nullptr};
  run(portable ? "/usr/bin/true" : "/bin/wast", &actions, nullptr, wast);
  record(posix_spawn_file_actions_destroy(&actions));
  pthread_t threads[2];
  for (unsigned i = 0; i < 2; i++) { workers[i].index = i; record(pthread_create(&threads[i], nullptr, worker, &workers[i])); }
  record(pthread_join(threads[0], nullptr)); record(pthread_join(threads[1], nullptr));
  for (unsigned i = 0; i < 2; i++) { record(workers[i].calls); record(workers[i].failures); record(workers[i].error); }
  struct rlimit limit = {1, 4}; record(setrlimit(RLIMIT_NPROC, &limit)); record(setuid(1000));
  run("/usr/bin/true", nullptr, nullptr, exit_args);
  limit.rlim_cur = 2; record(setrlimit(RLIMIT_NPROC, &limit));
  run("/usr/bin/true", nullptr, nullptr, exit_args);
  size_t bytes = used * sizeof(rows[0]);
  return used <= 256 && write(1, rows, bytes) == ssize_t(bytes) ? 0 : 91;
}
