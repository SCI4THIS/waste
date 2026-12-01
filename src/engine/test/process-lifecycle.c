#include "store.h"
#include "process_driver.h"
#include "wast/runner.h"
#include "../../vfs/usr/include/waste/abi/mman.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static int checks;
static int failures;
static int handler_context_destroyed;
#ifdef __wasm__
static char first_failure[256];
__attribute__((export_name("probe_checks")))
int process_lifecycle_checks(void) { return checks; }
__attribute__((export_name("probe_failures")))
int process_lifecycle_failures(void) { return failures; }
__attribute__((export_name("probe_error")))
const char *process_lifecycle_error(void) { return first_failure; }
#endif

static exec_status handler_step_probe(
        const uint8_t *source, size_t source_size, size_t offset,
        unsigned line, size_t *next_offset, unsigned *next_line,
        void *context) {
    int *steps = (int *)context;
    if (!source || source_size != 5 || offset > source_size || line == 0)
        return EXEC_ERROR_FORMAT;
    if ((*steps)++ == 0) {
        *next_offset = offset;
        *next_line = line;
        return EXEC_YIELD;
    }
    if (*steps == 3) {
        *next_offset = 1;
        *next_line = 1;
        return EXEC_OK;
    }
    *next_offset = 3;
    *next_line = 2;
    return EXEC_OK;
}

static exec_status handler_step_trap(
        const uint8_t *source, size_t source_size, size_t offset,
        unsigned line, size_t *next_offset, unsigned *next_line,
        void *context) {
    (void)source; (void)source_size; (void)offset; (void)line; (void)context;
    *next_offset = 0;
    *next_line = 1;
    return EXEC_ERROR_TRAP;
}

static exec_status handler_step_yield_advance(
        const uint8_t *source, size_t source_size, size_t offset,
        unsigned line, size_t *next_offset, unsigned *next_line,
        void *context) {
    (void)context;
    if (!source || source_size != 5 || offset != 0 || line != 1)
        return EXEC_ERROR_FORMAT;
    *next_offset = 2;
    *next_line = 2;
    return EXEC_YIELD;
}

static void destroy_handler_context(void *context) {
    handler_context_destroyed++;
    free(context);
}

static void check(int condition, const char *message) {
    checks++;
    if (!condition) {
        failures++;
#ifdef __wasm__
        if (!first_failure[0]) snprintf(first_failure, sizeof(first_failure), "%s", message);
#endif
        fprintf(stderr, "FAIL: %s\n", message);
    }
}

static uint64_t thread_clock(void *data) { return *(uint64_t *)data; }

/* Private context IDs and selected-context ownership are not guest syscalls.
 * These calls exercise the actual kernel rather than simulating guest threads. */
static void test_kernel_thread_contexts(void) {
    posix_kernel *kernel = posix_kernel_create(0);
    uint64_t second = 0, third = 0, replacement = 0;
    uint64_t now = 0, timeout = 0;
    posix_sigset blocked = {{0}}, empty = {{0}}, observed = {{0}};
    check(kernel && posix_kernel_thread(kernel)->tid == 1 && kernel->thread_count == 1,
          "kernel constructs an owned initial thread selection");
    if (!kernel) return;
    posix_kernel_set_clock(kernel, thread_clock, &now);
    blocked.words[0] = UINT32_C(1) << 9;
    posix_kernel_set_signal_mask(kernel, &blocked);
    check(posix_kernel_thread_create(kernel, &second) == 0 && second > 1,
          "new kernel thread receives a fresh opaque handle");
    posix_kernel_set_signal_mask(kernel, &empty);
    check(posix_kernel_thread_create(kernel, &third) == 0 && third > second &&
          posix_kernel_thread_select(kernel, second) == 0,
          "select a sibling without changing process resources");
    posix_kernel_get_signal_mask(kernel, &observed);
    check(observed.words[0] == blocked.words[0], "thread inherits its creator signal mask");
    check(posix_kernel_signal_raise(kernel, 10) == 0 &&
          posix_kernel_signal_interrupt(kernel) == 0 &&
          posix_kernel_signal_pending(kernel, 10),
          "masked selected thread leaves process-directed signal pending");
    check(posix_kernel_thread_select(kernel, third) == 0 &&
          posix_kernel_signal_interrupt(kernel) == -POSIX_EINTR &&
          posix_kernel_signal_last_delivered(kernel) == 10 &&
          !posix_kernel_signal_pending(kernel, 10),
          "eligible sibling consumes one process signal in its own delivery scope");
    check(posix_kernel_thread_select(kernel, second) == 0 &&
          posix_kernel_signal_last_delivered(kernel) == 0 &&
          posix_kernel_wait_until(kernel, 5000) == -POSIX_EAGAIN,
          "first sibling has an independent timer wait and delivery result");
    check(posix_kernel_thread_select(kernel, third) == 0 &&
          !posix_kernel_wait_active(kernel) &&
          posix_kernel_wait_until(kernel, 3000) == -POSIX_EAGAIN,
          "second sibling registers a different wait without replacing the first");
    native_store store;
    memset(&store, 0, sizeof(store));
    store.processes[0].used = 1;
    store.processes[0].kernel = kernel;
    check(posix_kernel_thread_select(kernel, 1) == 0 &&
          !posix_kernel_wait_active(kernel) &&
          native_process_driver_wait_timeout(&store, &timeout) == 1 && timeout == 3000 &&
          posix_kernel_thread(kernel)->tid == 1,
          "driver finds all thread deadlines without changing the active selection");
    now = 3000;
    check(posix_kernel_thread_select(kernel, second) == 0 &&
          posix_kernel_wait_poll(kernel) == POSIX_WAIT_BLOCKED &&
          posix_kernel_thread_select(kernel, third) == 0 &&
          posix_kernel_wait_poll(kernel) == POSIX_WAIT_TIMEOUT,
          "only the thread at its deadline becomes timer-ready");
    posix_kernel_cancel_wait(kernel);
    check(posix_kernel_thread_remove(kernel, third) == -POSIX_EBUSY &&
          posix_kernel_thread_select(kernel, 1) == 0 &&
          posix_kernel_thread_remove(kernel, third) == 0 &&
          posix_kernel_thread_create(kernel, &replacement) == 0 && replacement > third &&
          posix_kernel_thread_select(kernel, third) == -POSIX_ESRCH &&
          posix_kernel_thread(kernel)->tid == 1,
          "removal rejects active contexts and stale handles cannot select a replacement");
    int pipefds[2] = {-1, -1};
    unsigned char byte = 0;
    check(posix_kernel_pipe(kernel, pipefds) == 0 &&
          posix_kernel_thread_select(kernel, replacement) == 0 &&
          posix_kernel_wait_read(kernel, pipefds[0]) == -POSIX_EAGAIN &&
          posix_kernel_thread_select(kernel, 1) == 0 &&
          posix_kernel_write(kernel, pipefds[1], "T", 1) == 1 &&
          posix_kernel_thread_select(kernel, replacement) == 0 &&
          posix_kernel_wait_poll(kernel) == POSIX_WAIT_READY &&
          posix_kernel_read(kernel, pipefds[0], &byte, 1) == 1 && byte == 'T',
          "contexts share pipe descriptions while retaining their own readiness wait");
    check(posix_kernel_thread_select(kernel, second) == 0 &&
          posix_kernel_wait_active(kernel) &&
          posix_kernel_thread(kernel)->wait.deadline_ns == 5000,
          "sibling descriptor work preserves the other thread timer");

    int stale_pipe[2] = {-1, -1}, replacement_pipe[2] = {-1, -1};
    check(posix_kernel_thread_select(kernel, replacement) == 0 &&
          posix_kernel_pipe(kernel, stale_pipe) == 0 &&
          posix_kernel_wait_read(kernel, stale_pipe[0]) == -POSIX_EAGAIN &&
          posix_kernel_close(kernel, stale_pipe[0]) == 0 &&
          posix_kernel_pipe(kernel, replacement_pipe) == 0 &&
          replacement_pipe[0] == stale_pipe[0] &&
          posix_kernel_wait_poll(kernel) == POSIX_WAIT_READY &&
          posix_kernel_read(kernel, replacement_pipe[0], &byte, 1) == -POSIX_EBADF &&
          !posix_kernel_wait_active(kernel) &&
          posix_kernel_close(kernel, stale_pipe[1]) == 0 &&
          posix_kernel_write(kernel, replacement_pipe[1], "N", 1) == 1 &&
          posix_kernel_read(kernel, replacement_pipe[0], &byte, 1) == 1 && byte == 'N',
          "descriptor close and number reuse wake and reject an old wait by OFD identity");
    check(posix_kernel_close(kernel, replacement_pipe[0]) == 0 &&
          posix_kernel_close(kernel, replacement_pipe[1]) == 0,
          "replacement pipe descriptors close after stale-wait rejection");

    int select_old[2] = {-1, -1}, select_new[2] = {-1, -1};
    posix_fd_set selected;
    posix_fd_zero(&selected);
    check(posix_kernel_pipe(kernel, select_old) == 0,
          "create the original descriptor for a suspended select");
    posix_fd_set_bit(select_old[0], &selected);
    check(posix_kernel_select(kernel, select_old[0] + 1, &selected, NULL, NULL, NULL) ==
              -POSIX_EAGAIN && posix_kernel_close(kernel, select_old[0]) == 0 &&
          posix_kernel_pipe(kernel, select_new) == 0 && select_new[0] == select_old[0] &&
          posix_kernel_wait_poll(kernel) == POSIX_WAIT_READY &&
          posix_kernel_select(kernel, select_new[0] + 1, &selected, NULL, NULL, NULL) ==
              -POSIX_EBADF && !posix_kernel_wait_active(kernel) &&
          !posix_fd_isset(select_new[0], &selected) &&
          posix_kernel_close(kernel, select_old[1]) == 0 &&
          posix_kernel_close(kernel, select_new[0]) == 0 &&
          posix_kernel_close(kernel, select_new[1]) == 0,
          "select rejects fd reuse after waking the original OFD interest");

    static const uint8_t alias_path[] = "/tmp/java-wait-ofd-alias";
    int alias_fd = posix_kernel_open(kernel, alias_path, sizeof(alias_path) - 1,
                                     POSIX_O_CREAT | POSIX_O_TRUNC | POSIX_O_RDWR,
                                     0600);
    int alias_copy = alias_fd >= 0 ? posix_kernel_dup(kernel, alias_fd) : -1;
    unsigned char alias_bytes[4] = {0};
    int64_t alias_offset = -1;
    check(alias_fd >= 0 && alias_copy >= 0 &&
          posix_kernel_write(kernel, alias_fd, "ABCD", 4) == 4 &&
          posix_kernel_lseek(kernel, alias_fd, 0, 0, &alias_offset) == 0 &&
          alias_offset == 0 && posix_kernel_read(kernel, alias_fd, alias_bytes, 2) == 2 &&
          posix_kernel_read(kernel, alias_copy, alias_bytes + 2, 2) == 2 &&
          memcmp(alias_bytes, "ABCD", sizeof(alias_bytes)) == 0 &&
          posix_kernel_close(kernel, alias_fd) == 0 &&
          posix_kernel_lseek(kernel, alias_copy, 0, 1, &alias_offset) == 0 &&
          alias_offset == 4 && posix_kernel_close(kernel, alias_copy) == 0,
          "dup aliases share one file offset and remain valid after the original fd closes");
    check(posix_kernel_thread_select(kernel, second) == 0,
          "restore the timer-waiting sibling before fork-clone checks");

    posix_kernel *clone = posix_kernel_clone(kernel);
    uint64_t clone_thread = 0;
    check(clone && clone->thread_count == 1 && posix_kernel_thread(clone)->tid == second &&
          !posix_kernel_wait_active(clone) &&
          !posix_kernel_thread(clone)->wait.has_signal_mask &&
          posix_kernel_thread_select(clone, 1) == -POSIX_ESRCH &&
          posix_kernel_thread_create(clone, &clone_thread) == 0 && clone_thread > replacement,
          "fork clone retains only the caller and never recycles absent sibling handles");
    posix_kernel_destroy(clone);
    posix_kernel_get_signal_mask(kernel, &observed);
    check(observed.words[0] == blocked.words[0] && posix_kernel_wait_active(kernel),
          "clone destruction preserves the source thread mask and wait ownership");
    posix_kernel_close_all_fds(kernel);
    check(!posix_kernel_wait_active(kernel) &&
          posix_kernel_thread_select(kernel, replacement) == 0 &&
          !posix_kernel_wait_active(kernel) &&
          posix_kernel_read(kernel, pipefds[0], &byte, 1) == -POSIX_EBADF,
          "process close cancels every context and closes the shared descriptor table");
    check(posix_kernel_thread_select(kernel, 1) == 0, "restore initial thread after close");
    while (kernel->thread_count < POSIX_KERNEL_THREAD_MAX) {
        if (posix_kernel_thread_create(kernel, &replacement) != 0) break;
    }
    uint64_t untouched = UINT64_C(123456);
    check(kernel->thread_count == POSIX_KERNEL_THREAD_MAX &&
          posix_kernel_thread_create(kernel, &untouched) == -POSIX_EAGAIN && untouched == 123456,
          "thread admission limit leaves the caller result unchanged");
    posix_kernel_destroy(kernel);

    kernel = posix_kernel_create(0);
    if (!kernel) { check(0, "allocate handle exhaustion fixture"); return; }
    kernel->next_tid = UINT64_MAX;
    check(posix_kernel_thread_create(kernel, &second) == 0 && second == UINT64_MAX &&
          posix_kernel_thread_remove(kernel, second) == 0 &&
          posix_kernel_thread_create(kernel, &untouched) == -POSIX_EAGAIN &&
          posix_kernel_thread_select(kernel, second) == -POSIX_ESRCH,
          "exhausted handle generation cannot wrap and revive a stale context");
    posix_kernel_destroy(kernel);
}

static void test_thread_record_lock_waits(void) {
    posix_kernel *kernel = posix_kernel_create(0);
    if (!kernel) { check(0, "allocate thread lock fixture"); return; }
    const char *path = "/tmp/thread-lock";
    int fd = posix_kernel_open(kernel, (const uint8_t *)path, strlen(path),
                               POSIX_O_CREAT | POSIX_O_RDWR, 0600);
    posix_kernel *other = fd >= 0 ? posix_kernel_clone(kernel) : NULL;
    check(other && posix_kernel_set_lock_pid(other, 2) == 0,
          "record-lock peer has an independent process owner");
    if (!other) { posix_kernel_destroy(kernel); return; }
    posix_file_object *file = kernel->fds[fd].ofd->regular.file;
    posix_flock lock = {POSIX_F_WRLCK, 0, 0, 4, 0};
    uint64_t first = 0, second = 0;
    check(posix_kernel_record_lock(other, fd, POSIX_F_SETLK, &lock) == 0 &&
          posix_kernel_thread_create(kernel, &first) == 0 &&
          posix_kernel_thread_create(kernel, &second) == 0,
          "prepare two context-specific lock waits");
    uint32_t refs = file->refs;
    check(posix_kernel_thread_select(kernel, first) == 0 &&
          posix_kernel_record_lock(kernel, fd, POSIX_F_SETLKW, &lock) == -POSIX_EAGAIN &&
          posix_kernel_thread_select(kernel, second) == 0 &&
          posix_kernel_record_lock(kernel, fd, POSIX_F_SETLKW, &lock) == -POSIX_EAGAIN &&
          file->refs == refs + 2,
          "each blocked context retains exactly one inode wait reference");
    check(posix_kernel_thread_select(kernel, 1) == 0 &&
          posix_kernel_thread_remove(kernel, first) == 0 && file->refs == refs + 1,
          "removing an inactive waiter releases only its owned inode reference");
    lock.start = 8;
    check(posix_kernel_record_lock(kernel, fd, POSIX_F_SETLK, &lock) == 0 &&
          posix_kernel_record_lock(other, fd, POSIX_F_SETLKW, &lock) == -POSIX_EDEADLK,
          "deadlock graph includes the remaining nonselected thread wait");
    check(posix_kernel_thread_remove(kernel, second) == 0 &&
          posix_kernel_record_lock(other, fd, POSIX_F_SETLKW, &lock) == -POSIX_EAGAIN,
          "removing the final waiter removes its process dependency edge");
    posix_kernel_destroy(other);
    posix_kernel_destroy(kernel);
}

typedef struct {
    posix_kernel *kernel;
    waste_exec_engine *engine;
    exec_evaluator_state *inactive;
    unsigned rejected_live_switches;
} thread_evaluator_probe;

static exec_status thread_evaluator_pause(void *data, const wasm_value *args,
    int arg_count, wasm_value *results, int *result_count, exec_error *error,
    const waste_exec_engine *caller) {
    thread_evaluator_probe *probe = data;
    exec_error rejected = {0};
    if (arg_count != 1 || caller != probe->engine)
        return exec_fail(error, EXEC_ERROR_TRAP, "invalid thread probe call");
    if (exec_evaluator_state_exchange(probe->engine, probe->inactive, &rejected) != EXEC_OK)
        probe->rejected_live_switches++;
    int status = posix_kernel_wait_until(probe->kernel,
        posix_kernel_thread(probe->kernel)->tid == 1 ? 1000 : 2000);
    *result_count = 0;
    if (status == -POSIX_EAGAIN) {
        error->status = EXEC_YIELD;
        error->yield_reason = EXEC_YIELD_SELECT;
        return EXEC_YIELD;
    }
    if (status) return exec_fail(error, EXEC_ERROR_TRAP, "thread probe wait failed");
    results[0] = args[0];
    *result_count = 1;
    return EXEC_OK;
}

/* Private scheduling boundary: two evaluator states in one actual instance,
 * switched only after ordinary C returns. No process memory clone is involved. */
static void test_thread_evaluator_exchange(void) {
    static const char wat[] =
        "(module (import \"thread-probe\" \"pause\" (func $pause (param i32) (result i32)))"
        " (memory 1) (table 1 funcref) (global $shared (mut i32) (i32.const 0))"
        " (func $nested (param $seed i32) (result i32) (local $cookie i32)"
        "  local.get $seed i32.const 100 i32.add local.set $cookie"
        "  local.get $seed call $pause drop"
        "  global.get $shared local.get $seed i32.add global.set $shared"
        "  i32.const 64 global.get $shared i32.store local.get $cookie)"
        " (func (export \"run\") (param i32) (result i32) local.get 0 call $nested))";
    uint8_t *bytes = NULL;
    size_t length = 0;
    char message[256] = {0};
    uint64_t now = 0, second = 0;
    waste_exec_engine *engine = NULL;
    exec_evaluator_state *inactive = calloc(1, sizeof(*inactive));
    posix_kernel *kernel = posix_kernel_create(0);
    thread_evaluator_probe probe = {kernel, NULL, inactive, 0};
    exec_host_import pause = {"thread-probe", "pause", thread_evaluator_pause,
        &probe, NULL, 0, 0, EXEC_HOST_CONTROL_NONE, NULL};
    exec_imports imports = {.functions = &pause, .function_count = 1};
    exec_error error = {0};
    wasm_value arg = {.type = WASM_VALTYPE_I32}, result;
    uint32_t run = 0;
    int count = 0;
    check(kernel && inactive &&
          waste_wat_compile(wat, sizeof(wat) - 1, &bytes, &length,
                            message, sizeof(message)) == 0 &&
          exec_load_with_imports(bytes, length, &imports, &engine, &error) == EXEC_OK &&
          exec_find_export(engine, "run", &run, &error) == EXEC_OK,
          "load one real instance for two evaluator contexts");
    if (!kernel || !inactive || !engine) goto cleanup;
    probe.engine = engine;
    exec_memory *memory = engine->memory;
    exec_table *table = engine->tables[0];
    posix_kernel_set_clock(kernel, thread_clock, &now);
    check(posix_kernel_thread_create(kernel, &second) == 0,
          "allocate second kernel context for evaluator exchange");
    arg.i32 = 7;
    check(exec_invoke(engine, run, &arg, 1, &result, &count, &error) == EXEC_YIELD &&
          error.yield_reason == EXEC_YIELD_SELECT &&
          posix_kernel_wait_active(kernel),
          "first evaluator suspends in a nested guest call");
    wasm_value *first_locals = engine->evaluator.local_frames[0];
    check(exec_evaluator_state_exchange(engine, inactive, &error) == EXEC_OK &&
          inactive->local_frames[0] == first_locals &&
          engine->evaluator.local_frames[0] == NULL && engine->memory == memory &&
          engine->tables[0] == table && posix_kernel_thread_select(kernel, second) == 0,
          "exchange transfers frame ownership without cloning process objects");
    arg.i32 = 11;
    memset(&error, 0, sizeof(error));
    check(exec_invoke(engine, run, &arg, 1, &result, &count, &error) == EXEC_YIELD &&
          error.yield_reason == EXEC_YIELD_SELECT &&
          engine->evaluator.local_frames[0] != first_locals,
          "second evaluator retains an independent suspended local frame");
    now = 1000;
    check(exec_evaluator_state_exchange(engine, inactive, &error) == EXEC_OK &&
          engine->evaluator.local_frames[0] == first_locals &&
          posix_kernel_thread_select(kernel, 1) == 0,
          "restore the first evaluator together with its kernel wait context");
    arg.i32 = 7;
    memset(&error, 0, sizeof(error));
    check(exec_invoke(engine, run, &arg, 1, &result, &count, &error) == EXEC_OK &&
          count == 1 && result.i32 == 107,
          "first evaluator resumes its own nested locals after the sibling ran");
    now = 2000;
    check(exec_evaluator_state_exchange(engine, inactive, &error) == EXEC_OK &&
          posix_kernel_thread_select(kernel, second) == 0,
          "restore the second evaluator without replaying its caller");
    arg.i32 = 11;
    memset(&error, 0, sizeof(error));
    check(exec_invoke(engine, run, &arg, 1, &result, &count, &error) == EXEC_OK &&
          count == 1 && result.i32 == 111,
          "second evaluator resumes its own locals and arguments");
    uint8_t observed[4] = {0};
    check(exec_memory_read(memory, 64, observed, sizeof(observed), &error) == EXEC_OK &&
          observed[0] == 18 && observed[1] == 0 && observed[2] == 0 && observed[3] == 0 &&
          probe.rejected_live_switches == 4,
          "threads share global/memory updates and switching rejects live host callbacks");
    waste_exec_engine *foreign = calloc(1, sizeof(*foreign));
    check(foreign && exec_evaluator_state_exchange(foreign, inactive, &error) == EXEC_ERROR_TRAP &&
          inactive->owner == engine && foreign->evaluator.owner == NULL &&
          exec_evaluator_state_exchange(engine, &engine->evaluator, &error) == EXEC_ERROR_FORMAT,
          "wrong-instance and self exchanges fail without transferring ownership");
    exec_free(foreign);
cleanup:
    exec_evaluator_state_destroy(inactive);
    free(inactive);
    exec_free(engine);
    posix_kernel_destroy(kernel);
    free(bytes);
}

typedef struct {
    native_store *store;
    uint64_t sibling;
    unsigned rejected_switches;
    uint64_t primary_deadline;
    uint64_t sibling_deadline;
} thread_graph_probe;

static exec_status thread_graph_pause(void *data, const wasm_value *args,
        int arg_count, wasm_value *results, int *result_count, exec_error *error,
        const waste_exec_engine *caller) {
    thread_graph_probe *probe = data;
    (void)caller;
    if (arg_count != 1) return exec_fail(error, EXEC_ERROR_TRAP, "bad graph pause");
    uint64_t tid = posix_kernel_thread(probe->store->kernel)->tid;
    if (native_store_select_thread(probe->store, tid == 1 ? probe->sibling : 1) ==
            -POSIX_EBUSY) probe->rejected_switches++;
    int status = posix_kernel_wait_until(probe->store->kernel,
        tid == 1 ? probe->primary_deadline : probe->sibling_deadline);
    if (status == -POSIX_EAGAIN) {
        error->status = EXEC_YIELD;
        error->yield_reason = EXEC_YIELD_SELECT;
        return EXEC_YIELD;
    }
    if (status) return exec_fail(error, EXEC_ERROR_TRAP, "graph wait failed");
    results[0] = args[0];
    *result_count = 1;
    return EXEC_OK;
}

static int thread_graph_resolve(const char *module, const char *name,
        void *context, native_host_binding *binding) {
    if (strcmp(module, "thread-probe") || strcmp(name, "pause")) return 0;
    binding->function = thread_graph_pause;
    binding->host_data = context;
    return 1;
}

static waste_exec_engine *thread_graph_load(native_store *store,
        const char *wat, const char *name) {
    uint8_t *bytes = NULL;
    size_t length = 0;
    char message[256] = {0};
    waste_exec_engine *engine = NULL;
    exec_error error = {0};
    if (waste_wat_compile(wat, strlen(wat), &bytes, &length, message,
                          sizeof(message)) != 0) return NULL;
    exec_status status = native_load_module(store, NULL, bytes, length, &engine, &error);
    free(bytes);
    if (status != EXEC_OK || !native_store_add(store, engine, NULL, NULL)) {
        exec_free(engine);
        return NULL;
    }
    if (name) snprintf(native_store_registry(store)->modules[native_store_registry(store)->module_count - 1].registered,
        sizeof(native_store_registry(store)->modules[0].registered), "%s", name);
    return engine;
}

static int thread_graph_mount_dso(native_store *store, const char *wat) {
    /* A no-data/no-table PIC fixture. Real loader admission, constructor and
     * teardown paths see an ordinary dylink.0 module, in both C runtimes. */
    static const uint8_t dylink[] = {
        0, 15, 8, 'd', 'y', 'l', 'i', 'n', 'k', '.', '0', 1, 4, 0, 0, 0, 0
    };
    uint8_t *bytes = NULL;
    size_t length = 0;
    char message[256] = {0};
    if (waste_wat_compile(wat, strlen(wat), &bytes, &length, message,
                          sizeof(message)) != 0) return 0;
    uint8_t *grown = realloc(bytes, length + sizeof(dylink));
    if (!grown) { free(bytes); return 0; }
    bytes = grown;
    memcpy(bytes + length, dylink, sizeof(dylink));
    posix_path_metadata metadata = {.kind = POSIX_NODE_REGULAR, .mode = 0644,
        .size = (int64_t)(length + sizeof(dylink))};
    int status = posix_kernel_path_add_data(store->kernel, "/tmp/thread-graph.so.wasm",
        &metadata, bytes, length + sizeof(dylink));
    free(bytes);
    return status == 0;
}

/* Exercise actual linked calls with compiler ABI stack/TLS aliases. Private
 * ownership, atomic admission and stale handles are not guest-visible APIs. */
static void test_thread_graph_registry(void) {
    static const char resources_wat[] =
        "(module (memory (export \"memory\") 1)"
        " (global (export \"__stack_pointer\") (mut i32) (i32.const 4096))"
        " (global (export \"__tls_base\") (mut i32) (i32.const 128))"
        " (global (export \"shared\") (mut i32) (i32.const 0)))";
    static const char provider_wat[] =
        "(module (import \"env\" \"memory\" (memory 1))"
        " (import \"env\" \"__stack_pointer\" (global $sp (mut i32)))"
        " (import \"env\" \"__tls_base\" (global $tls (mut i32)))"
        " (import \"thread-probe\" \"pause\" (func $pause (param i32) (result i32)))"
        " (func (export \"work\") (param $seed i32) (result i32) (local $cookie i32)"
        "  local.get $seed i32.const 100 i32.add local.set $cookie"
        "  global.get $sp i32.const 16 i32.sub global.set $sp"
        "  global.get $sp local.get $seed i32.store"
        "  global.get $tls local.get $seed i32.store"
        "  local.get $seed call $pause drop"
        "  global.get $sp i32.load local.get $cookie i32.add"
        "  global.get $tls i32.load i32.add"
        "  global.get $sp i32.const 16 i32.add global.set $sp))";
    static const char root_wat[] =
        "(module (import \"env\" \"memory\" (memory 1))"
        " (import \"env\" \"__stack_pointer\" (global $sp (mut i32)))"
        " (import \"env\" \"shared\" (global $shared (mut i32)))"
        " (import \"provider\" \"work\" (func $work (param i32) (result i32)))"
        " (func (export \"run\") (param $seed i32) (result i32)"
        "  global.get $shared local.get $seed i32.add global.set $shared"
        "  global.get $sp i32.const 16 i32.sub global.set $sp"
        "  global.get $sp local.get $seed i32.const 1000 i32.add i32.store"
        "  local.get $seed call $work"
        "  global.get $sp i32.load i32.add"
        "  global.get $sp i32.const 16 i32.add global.set $sp))";
    native_store store;
    native_store_init(&store);
    thread_graph_probe probe = {&store, 0, 0, 1000, 2000};
    store.host_resolver = thread_graph_resolve;
    store.host_context = &probe;
    uint64_t now = 0;
    posix_kernel_set_clock(store.kernel, thread_clock, &now);
    waste_exec_engine *resources = thread_graph_load(&store, resources_wat, "env");
    waste_exec_engine *provider = resources ? thread_graph_load(&store, provider_wat, "provider") : NULL;
    waste_exec_engine *root = provider ? thread_graph_load(&store, root_wat, NULL) : NULL;
    check(resources && provider && root, "load the real linked thread graph");
    if (!root) goto cleanup;
    native_process_capsule *capsule = native_store_active_capsule(&store);
    exec_error error = {0};
    uint32_t run = 0;
    wasm_value arg = {.type = WASM_VALTYPE_I32, .i32 = 7}, result = {0};
    int count = 0;
    check(exec_find_export(root, "run", &run, &error) == EXEC_OK &&
          native_process_capsule_select_entry(capsule, root, run, &arg, 1) == 0,
          "select the initial thread entry for the shared graph");
    arg.i32 = 11;
    check(native_store_create_thread(&store, run, &arg, 1, 8192, 256, &probe.sibling) == 0 &&
          probe.sibling == 2 && capsule->thread_count == 2 &&
          capsule->initial_thread.module_count == 3 &&
          capsule->thread_stack_global == resources->globals[0] &&
          provider->globals[0] == resources->globals[0] &&
          capsule->initial_thread.modules[1].tls_global == provider->globals[1],
          "thread admission preserves process objects and discovers unexported ABI imports");
    if (!probe.sibling) goto cleanup;
    arg.i32 = 7;
    check(exec_invoke(root, run, &arg, 1, &result, &count, &error) == EXEC_YIELD &&
          resources->globals[0]->value.i32 == 4064 &&
          native_process_capsule_thread_engine_busy(capsule, provider),
          "initial thread suspends with nested stack frames in both modules");
    check(native_store_select_thread(&store, probe.sibling) == 0 &&
          native_process_capsule_thread(capsule)->tid == probe.sibling &&
          posix_kernel_thread(store.kernel)->tid == probe.sibling &&
          resources->globals[0]->value.i32 == 8192 &&
          resources->globals[1]->value.i32 == 256 &&
          native_process_capsule_thread_engine_busy(capsule, provider),
          "selection switches all evaluator and ABI contexts while retaining dormant providers");
    arg.i32 = 11;
    check(exec_invoke(root, run, &arg, 1, &result, &count, &error) == EXEC_YIELD &&
          resources->globals[0]->value.i32 == 8160,
          "sibling suspends on its own nested C stack and kernel wait");
    uint64_t third = 0;
    check(native_store_create_thread(&store, run, &arg, 1, 12288, 384, &third) == 0 &&
          third == 3 && capsule->thread_count == 3 &&
          native_store_remove_thread(&store, third) == 0 &&
          capsule->thread_count == 2,
          "admission and removal preserve both existing suspended graph states");
    waste_exec_engine *late = thread_graph_load(&store,
        "(module (func (export \"late\") (result i32) i32.const 23))", NULL);
    check(late && capsule->initial_thread.module_count == 4 &&
          capsule->initial_thread.next->module_count == 4,
          "provider growth reserves evaluator slots for every dormant thread");
    uint32_t library_work = 0;
    waste_exec_engine *library = NULL;
    check(thread_graph_mount_dso(&store, provider_wat) &&
          native_store_load_library(&store, "/tmp/thread-graph.so.wasm", &error) == 0 &&
          capsule->loaded_library_count == 1 && capsule->initial_thread.module_count == 5 &&
          capsule->initial_thread.next->module_count == 5,
          "dynamic loader enrolls a new PIC provider in every thread graph");
    if (capsule->loaded_library_count) library = capsule->loaded_libraries[0].engine;
    check(library && exec_find_export(library, "work", &library_work, &error) == EXEC_OK &&
          exec_invoke(library, library_work, &arg, 1, &result, &count, &error) == EXEC_YIELD &&
          native_store_unload_library(&store, 0) == -POSIX_EBUSY,
          "dlclose rejects a provider whose selected thread has suspended frames");
    check(!thread_graph_load(&store,
        "(module (global (export \"__stack_pointer\") (mut i32) (i32.const 16384)))", NULL) &&
          capsule->initial_thread.module_count == 5 && capsule->selected_tid == probe.sibling &&
          resources->globals[0]->value.i32 == 8144,
          "independent provider stack globals are rejected without changing the active graph");
    native_process_capsule child;
    native_process_capsule_init(&child);
    check(native_process_capsule_clone(&child, capsule) &&
          child.initial_thread.tid == probe.sibling && child.selected_tid == probe.sibling &&
          child.thread_count == 1 && !child.initial_thread.next &&
          child.initial_thread.root_args[0].i32 == 11,
          "fork capsule retains only the calling thread identity and entry");
    native_process_capsule_destroy(&child);
    check(native_store_remove_thread(&store, probe.sibling) == -POSIX_EBUSY &&
          native_store_select_thread(&store, third) == -POSIX_ESRCH &&
          capsule->selected_tid == probe.sibling,
          "active removal and stale selection leave the selected graph intact");
    now = 1000;
    check(native_store_select_thread(&store, 1) == 0 &&
          resources->globals[0]->value.i32 == 4064 &&
          resources->globals[1]->value.i32 == 128 &&
          posix_kernel_wait_poll(store.kernel) == POSIX_WAIT_TIMEOUT,
          "restore caller stack/TLS values and its independent expired wait");
    check(native_store_unload_library(&store, 0) == -POSIX_EBUSY &&
          capsule->loaded_libraries[0].engine == library,
          "dlclose also sees retained activations in a dormant sibling");
    arg.i32 = 7;
    check(exec_invoke(root, run, &arg, 1, &result, &count, &error) == EXEC_OK &&
          count == 1 && result.i32 == 1128 && resources->globals[0]->value.i32 == 4096,
          "initial linked call resumes preserved locals and stack/TLS data exactly once");
    now = 2000;
    check(native_store_select_thread(&store, probe.sibling) == 0,
          "select the suspended sibling after initial thread completion");
    arg.i32 = 11;
    check(library && exec_invoke(library, library_work, &arg, 1,
              &result, &count, &error) == EXEC_OK &&
          result.i32 == 133 && resources->globals[0]->value.i32 == 8160,
          "new provider resumes its own retained frames after graph switches");
    check(exec_invoke(root, run, &arg, 1, &result, &count, &error) == EXEC_OK &&
          count == 1 && result.i32 == 1144 && resources->globals[0]->value.i32 == 8192 &&
          resources->globals[2]->value.i32 == 18 && probe.rejected_switches == 6 &&
          !native_process_capsule_thread_engine_busy(capsule, provider),
          "sibling completes with shared ordinary globals and independent ABI state");
    check(native_store_select_thread(&store, 1) == 0 &&
          native_store_remove_thread(&store, probe.sibling) == 0 &&
          native_store_select_thread(&store, probe.sibling) == -POSIX_ESRCH &&
          capsule->thread_count == 1 && store.kernel->thread_count == 1 &&
          !capsule->initial_thread.module_count && !capsule->thread_stack_global,
          "thread removal releases all inactive module states and its kernel context");
    check(native_store_unload_library(&store, 0) == 0 &&
          !capsule->loaded_libraries[0].engine && capsule->initial_thread.module_count == 0,
          "dlclose reclaims finished provider states from all surviving thread records");
    third = 999;
    check(native_store_create_thread(&store, run, &arg, 1, 8193, 256, &third) == -POSIX_EINVAL &&
          third == 999 && capsule->thread_count == 1 && store.kernel->thread_count == 1 &&
          !capsule->initial_thread.module_count && !capsule->thread_stack_global &&
          resources->globals[0]->value.i32 == 4096,
          "invalid ABI stack admission leaves output handles and both registries intact");
    native_process_driver *driver = calloc(1, sizeof(*driver));
    check(driver != NULL, "allocate production thread driver");
    if (!driver) goto cleanup;
    native_process_driver_init(driver);
    probe.primary_deadline = 4000;
    probe.sibling_deadline = 3000;
    check(native_store_create_thread(&store, run, &arg, 1, 8192, 256, &probe.sibling) == 0 &&
          probe.sibling == 4,
          "prepare a fresh monotonic handle for production thread scheduling");
    arg.i32 = 7;
    check(native_process_driver_invoke(driver, &store, root, run, &arg, 1,
              &result, &count, &error) == EXEC_YIELD &&
          error.yield_reason == EXEC_YIELD_SELECT && driver->selection.pid == 1 &&
          driver->selection.tid == probe.sibling &&
          resources->globals[0]->value.i32 == 8160,
          "production driver runs the sibling and publishes the earliest blocked thread");
    uint64_t remaining = 0;
    check(native_process_driver_wait_timeout(&store, &remaining) && remaining == 1000,
          "driver publishes the minimum timer across blocked siblings");
    now = 3000;
    check(native_process_driver_invoke(driver, &store, driver->selection.engine,
              driver->selection.func_idx, driver->selection.args, driver->selection.arg_count,
              &result, &count, &error) == EXEC_YIELD &&
          driver->selection.tid == 1 &&
          capsule->initial_thread.next->state == NATIVE_PROCESS_EXITED &&
          capsule->initial_thread.next->return_value.i32 == 1144 &&
          resources->globals[0]->value.i32 == 4064,
          "thread return retains its result while the process and blocked sibling survive");
    now = 4000;
    check(native_process_driver_invoke(driver, &store, driver->selection.engine,
              driver->selection.func_idx, driver->selection.args, driver->selection.arg_count,
              &result, &count, &error) == EXEC_OK &&
          result.i32 == 1128 && resources->globals[2]->value.i32 == 36 &&
          probe.rejected_switches == 10 &&
          native_store_select_thread(&store, probe.sibling) == -POSIX_ESRCH &&
          native_store_remove_thread(&store, probe.sibling) == 0,
          "driver resumes the remaining thread without restarting the exited entry");
    native_process_driver_destroy(driver);
    free(driver);
cleanup:
    native_store_free(&store);
}

/* Private ownership and host-signal routing cannot be selected by a guest
 * syscall. Public session behavior is asserted in clang/session/session.wast. */
static void test_session_terminal_ownership(void) {
    native_store store;
    memset(&store, 0, sizeof(store));
    store.kernel = posix_kernel_create(1);
    check(store.kernel != NULL, "allocate session terminal owner");
    if (!store.kernel) return;
    store.processes[0].used = 1;
    store.processes[0].pid = store.active_pid = 1;
    store.processes[0].kernel = store.kernel;
    store.process_count = 1;
    store.next_pid = 2;
    native_process_capsule_init(&store.processes[0].capsule);
    posix_kernel *parent = store.kernel;
    posix_ofd *terminal = parent->fds[2].ofd;
    int child = 0, status = 0;
    check(native_store_fork_process(&store, &child) == 0 &&
          native_store_set_active_process(&store, child) == 0,
          "fork retains session terminal owner");
    posix_kernel *detached = store.kernel;
    int refs = terminal->ref_count;
    check(native_store_setsid(&store) == child &&
          detached->fds[2].ofd == terminal && terminal->ref_count == refs &&
          terminal->terminal.controlling_session_id == 1 &&
          terminal->terminal.foreground_pgid == 1,
          "detachment keeps shared terminal identity and references");
    check(posix_kernel_terminal_session(detached, 2) == -POSIX_ENOTTY &&
          posix_kernel_isatty(detached, 2) &&
          posix_kernel_terminal_session(parent, 2) == 1,
          "descriptor capability and controlling ownership are independent");
    /* Force a private group-ID collision: host routing must still use the
     * device's session, rather than the currently selected process kernel. */
    posix_kernel_setpgid(detached, 1);
    posix_kernel_signal_set_disposition(parent, 2, POSIX_SIGNAL_HANDLER);
    posix_kernel_signal_set_disposition(detached, 2, POSIX_SIGNAL_HANDLER);
    check(native_store_signal_foreground(&store, 2) == 1 &&
          posix_kernel_signal_interrupt(detached) == 0 &&
          posix_kernel_signal_interrupt(parent) == -POSIX_EINTR,
          "host foreground signal excludes detached session even with group collision");
    posix_termios mode;
    posix_kernel_tcgetattr(parent, 2, &mode);
    mode.lflag |= POSIX_TERMIOS_LFLAG_ISIG;
    posix_kernel_tcsetattr(parent, 2, &mode);
    uint8_t interrupt = 3;
    check(posix_kernel_terminal_enqueue(detached, 2, &interrupt, 1) == 0 &&
          posix_kernel_signal_interrupt(detached) == 0 &&
          posix_kernel_signal_interrupt(parent) == -POSIX_EINTR,
          "detached alias queues terminal interrupt for controlling session");
    posix_kernel_close_all_fds(detached);
    check(terminal->ref_count == refs - 3 &&
          native_store_signal_foreground(&store, 2) == 1 &&
          posix_kernel_signal_interrupt(detached) == 0 &&
          posix_kernel_signal_interrupt(parent) == -POSIX_EINTR,
          "closed detached aliases retain host routing through parent device");
    check(native_store_exit_process(&store, 0) == 0 &&
          native_store_set_active_process(&store, 1) == 0 &&
          native_store_wait_process(&store, child, 0, &status) == child &&
          terminal->ref_count == refs - 3,
          "reap releases detached aliases without revoking parent terminal");
    /* Another allocated process group also prevents setsid, even when the
     * caller itself is not a group leader. Check the transaction is atomic. */
    check(native_store_fork_process(&store, &child) == 0 &&
          posix_kernel_setpgid(parent, child) == child &&
          native_store_set_active_process(&store, child) == 0,
          "prepare cross-process session-group collision");
    check(native_store_setsid(&store) == -POSIX_EPERM &&
          store.kernel->session_id == 1 &&
          store.kernel->has_controlling_terminal,
          "existing group ID rejects session creation without ownership change");
    native_store_exit_process(&store, 0);
    native_store_set_active_process(&store, 1);
    native_store_wait_process(&store, child, 0, &status);
    posix_kernel_setpgid(parent, 1);
    check(native_store_fork_process(&store, &child) == 0 &&
          native_store_set_active_process(&store, child) == 0 &&
          native_store_setsid(&store) == child,
          "prepare detached child without surviving terminal aliases");
    detached = store.kernel;
    posix_kernel_close_all_fds(detached);
    posix_kernel_signal_set_disposition(parent, 2, POSIX_SIGNAL_DEFAULT);
    check(native_store_signal_foreground(&store, 2) == 1 &&
          store.processes[0].zombie && !parent->fds[2].ofd &&
          posix_kernel_signal_interrupt(detached) == 0,
          "foreground delivery safely releases the last controlling-device alias");
    native_store_exit_process(&store, 0);
    posix_kernel_destroy(detached);
    posix_kernel_destroy(parent);
}

/* Backing ownership and allocation rollback are private invariants; the
 * compiled Zero memory probe exercises the corresponding public mmap calls. */
static void test_shared_file_views(void) {
    native_store *first = calloc(1, sizeof(*first));
    native_store *second = calloc(1, sizeof(*second));
    waste_resource_budget budget = {.memory_limit = 2,
        .file_limit = 4 * EXEC_PAGE_SIZE};
    if (!first || !second) { check(0, "allocate shared file view stores"); free(first); free(second); return; }
    native_store_init(first);
    native_store_init(second);
    first->execution_control.resources = &budget;
    second->execution_control.resources = &budget;
    first->kernel->resources = &budget;
    const uint8_t path[] = "/shared-view";
    int fd = posix_kernel_open(first->kernel, path, sizeof(path) - 1,
                               POSIX_O_CREAT | POSIX_O_RDWR, 0600);
    posix_file_object *file = NULL;
    int writable = 0;
    exec_memory_page *page = NULL, *last = NULL, *alias = NULL;
    check(fd >= 0 && posix_kernel_ftruncate(first->kernel, fd, EXEC_PAGE_SIZE + 8) == 0 &&
          posix_kernel_file_retain(first->kernel, fd, &file, &writable) == 0 && writable,
          "create budgeted inode for stable backing views");
    if (!file) { native_store_free(first); native_store_free(second); free(first); free(second); return; }
    check(native_store_shared_file_page(first, file, 0, &page) == 0 &&
          native_store_shared_file_page(first, file, EXEC_PAGE_SIZE, &last) == 0 &&
          budget.memory_pages == 2,
          "each inode backing view owns one charged page");
    if (!page || !last) goto finish;
    check(native_store_shared_file_page(second, file, 0, &alias) == 0 && alias == page &&
          page->refs == 3 && budget.memory_pages == 2,
          "independent callers retain the same inode backing view");
    exec_memory_page *unchanged = page;
    uint32_t refs = file->refs;
    check(native_store_shared_file_page(first, file, 2 * EXEC_PAGE_SIZE, &unchanged) == -POSIX_ENOMEM &&
          unchanged == page && file->refs == refs &&
          !posix_kernel_file_find_view(file, 2 * EXEC_PAGE_SIZE, EXEC_PAGE_SIZE),
          "backing allocation failure preserves output, references and inode views");
    check(posix_kernel_file_add_view(file, 1, 1, page->bytes, page,
              file->views->release) == -POSIX_EEXIST &&
          posix_kernel_file_add_view(file, UINT64_MAX, 2, page->bytes, page,
              file->views->release) == -POSIX_EINVAL && page->refs == 3,
          "invalid or overlapping views transfer no backing ownership");
    page->bytes[0] = 71; page->bytes[1] = 72; last->bytes[0] = 73;
    uint8_t bytes[2] = {0};
    check(posix_kernel_read(first->kernel, fd, bytes, 2) == 2 && bytes[0] == 71 && bytes[1] == 72 &&
          posix_kernel_pread(first->kernel, fd, bytes, 1, EXEC_PAGE_SIZE) == 1 && bytes[0] == 73,
          "descriptor read and pread see mapped bytes without msync");
    page->bytes[2] = 74;
    check(posix_kernel_file_read_at(first->kernel, fd, 2, bytes, 1) == 1 && bytes[0] == 74,
          "private mapping input reads current shared backing");
    uint8_t value = 81;
    check(posix_kernel_pwrite(first->kernel, fd, &value, 1, 0) == 1 &&
          page->bytes[0] == 81 && page->bytes[1] == 72 && page->bytes[2] == 74,
          "positional writes refresh only their overlap with dirty mapped bytes");
    value = 82;
    check(posix_kernel_write(first->kernel, fd, &value, 1) == 1 && page->bytes[2] == 82,
          "ordinary writes update live backing without moving positional I/O cursor");
    uint8_t *snapshot = NULL;
    size_t length = 0;
    posix_path_metadata metadata;
    page->bytes[3] = 83;
    check(posix_kernel_path_read_snapshot(first->kernel, path, sizeof(path) - 1, 0,
              &snapshot, &length, &metadata) == 0 && length == EXEC_PAGE_SIZE + 8 &&
          snapshot[3] == 83 && snapshot[EXEC_PAGE_SIZE] == 73,
          "loader snapshots capture current mapped bytes");
    free(snapshot);
    int append_fd = posix_kernel_open(first->kernel, path, sizeof(path) - 1,
        POSIX_O_WRONLY | POSIX_O_APPEND, 0);
    value = 84;
    check(append_fd >= 0 && posix_kernel_write(first->kernel, append_fd, &value, 1) == 1 &&
          last->bytes[8] == 84 && last->bytes[0] == 73 && page->bytes[3] == 83,
          "append into the cached partial page preserves pending mapped writes");
    if (append_fd >= 0) (void)posix_kernel_close(first->kernel, append_fd);
    last->bytes[9] = 99;
    check(posix_kernel_ftruncate(first->kernel, fd, EXEC_PAGE_SIZE + 10) == 0 && last->bytes[9] == 0 &&
          last->bytes[8] == 84 && page->bytes[3] == 83 && last->bytes[0] == 73,
          "growth zeros new file bytes and preserves dirty bytes below prior EOF");
    check(posix_kernel_ftruncate(first->kernel, fd, 2) == 0 && page->bytes[0] == 81 &&
          page->bytes[1] == 72 && page->bytes[2] == 0 && last->bytes[0] == 0 &&
          posix_kernel_ftruncate(first->kernel, fd, EXEC_PAGE_SIZE + 9) == 0 &&
          page->bytes[2] == 0 && last->bytes[0] == 0,
          "shrink and regrowth cannot resurrect discarded mapped contents");
    page->bytes[0] = 91;
    int truncated = posix_kernel_open(first->kernel, path, sizeof(path) - 1,
        POSIX_O_RDWR | POSIX_O_TRUNC, 0);
    check(truncated >= 0 && page->bytes[0] == 0 && file->data_capacity == 0 && budget.file_bytes == 0,
          "open truncation invalidates backing bytes and releases file charges");
    if (truncated >= 0) (void)posix_kernel_close(first->kernel, truncated);
    check(posix_kernel_ftruncate(first->kernel, fd, 4) == 0 &&
          posix_kernel_path_unlink(first->kernel, path, sizeof(path) - 1, 0) == 0 &&
          posix_kernel_close(first->kernel, fd) == 0,
          "backing inode remains owned after unlink and last descriptor close");
    /* Detached namespace snapshots must copy dirty shared-memory bytes without
     * borrowing the original inode's backing storage or ownership callbacks. */
    budget.memory_limit = 3;
    const uint8_t shm_name[] = "/view-snapshot";
    int shm_fd = posix_kernel_shm_open(first->kernel, shm_name, sizeof(shm_name) - 1,
        POSIX_O_CREAT | POSIX_O_RDWR, 0600);
    posix_file_object *shm_file = NULL;
    exec_memory_page *shm_page = NULL;
    int shm_ready = shm_fd >= 0 && !posix_kernel_ftruncate(first->kernel, shm_fd, 4) &&
        !posix_kernel_file_retain(first->kernel, shm_fd, &shm_file, &writable) &&
        !native_store_shared_file_page(first, shm_file, 0, &shm_page);
    check(shm_ready, "prepare mapped shared-memory namespace snapshot");
    if (shm_ready) {
        shm_page->bytes[0] = 121;
        posix_shm_namespace *detached = posix_shm_namespace_clone(first->shm_namespace);
        check(detached && detached->count == 1 && detached->objects[0].file != shm_file &&
              !detached->objects[0].file->views && detached->objects[0].file->data[0] == 121,
              "namespace snapshot copies mapped bytes into independent inode storage");
        shm_page->bytes[0] = 122;
        check(detached && detached->objects[0].file->data[0] == 121,
              "later mapped writes leave detached namespace snapshot unchanged");
        posix_shm_namespace_release(detached);
    }
    posix_kernel_file_release(shm_file);
    if (shm_fd >= 0) (void)posix_kernel_close(first->kernel, shm_fd);
    (void)posix_kernel_shm_unlink(first->kernel, shm_name, sizeof(shm_name) - 1);
    exec_memory_page_release(shm_page);
    /* Bare C page interests need not have a POSIX mapping record. The inode
     * can disappear first; releasing another page alias must not call it. */
    const uint8_t orphan_path[] = "/orphan-view";
    int orphan_fd = posix_kernel_open(first->kernel, orphan_path, sizeof(orphan_path) - 1,
        POSIX_O_CREAT | POSIX_O_RDWR, 0600);
    exec_memory_page *orphan_page = NULL;
    int orphan_ready = orphan_fd >= 0 && !posix_kernel_ftruncate(first->kernel, orphan_fd, 4) &&
        !native_store_shared_file_page(first, first->kernel->fds[orphan_fd].ofd->regular.file,
            0, &orphan_page);
    check(orphan_ready, "prepare caller-owned backing that outlives its inode");
    if (orphan_ready) orphan_page->bytes[0] = 123;
    if (orphan_fd >= 0) (void)posix_kernel_close(first->kernel, orphan_fd);
    (void)posix_kernel_path_unlink(first->kernel, orphan_path, sizeof(orphan_path) - 1, 0);
    if (orphan_page) {
        exec_memory_page_retain(orphan_page);
        exec_memory_page_release(orphan_page);
        check(orphan_page->refs == 1 && orphan_page->bytes[0] == 123 &&
              !orphan_page->on_idle && !orphan_page->idle_context,
              "inode destruction detaches the idle hook while an owned page survives");
        exec_memory_page_release(orphan_page);
    }
    native_store_free(first);
    exec_memory_page_release(page);
    page = NULL;
    exec_memory_page_release(last);
    last = NULL;
    alias->bytes[0] = 92;
    posix_kernel_file_sync_views(file);
    check(file->data[0] == 92 && budget.memory_pages == 1 && alias->refs == 2,
          "remaining owned interest and inode survive the creating store's teardown");
finish:
    native_store_free(first);
    native_store_free(second);
    exec_memory_page_release(page);
    exec_memory_page_release(last);
    exec_memory_page_release(alias);
    posix_kernel_file_release(file);
    check(budget.memory_pages == 0 && budget.file_bytes == 0,
          "final inode and page-interest destruction return every backing charge");
    free(first);
    free(second);
}

int main(void) {
    test_shared_file_views();
    test_session_terminal_ownership();
    test_kernel_thread_contexts();
    test_thread_record_lock_waits();
    test_thread_evaluator_exchange();
    test_thread_graph_registry();
    native_store store;
    memset(&store, 0, sizeof(store));
    store.kernel = posix_kernel_create(0);
    if (!store.kernel) return 2;
    store.processes[0].used = 1;
    store.processes[0].pid = 1;
    store.processes[0].kernel = store.kernel;
    store.process_count = 1;
    store.active_pid = 1;
    store.next_pid = 2;
    native_process_capsule_init(&store.processes[0].capsule);

    {
        exec_memory borrowed_memory;
        waste_exec_engine *importer = calloc(1, sizeof(*importer));
        native_process_capsule parent;
        native_process_capsule child;
        memset(&borrowed_memory, 0, sizeof(borrowed_memory));
        native_process_capsule_init(&parent);
        native_process_capsule_init(&child);
        check(importer != NULL, "allocate imported-memory clone fixture");
        if (!importer) return 2;
        importer->memory_count = importer->import_memory_count = 1;
        importer->memory = importer->memories[0] = &borrowed_memory;
        borrowed_memory.access_check_context = &parent;
        parent.engine = importer;
        parent.initial_thread.root_arg_count = 1;
        parent.initial_thread.root_args[0].type = WASM_VALTYPE_I32;
        parent.initial_thread.root_args[0].i32 = 73;
        parent.initial_thread.wait_reason = EXEC_YIELD_READ;
        check(native_process_capsule_clone(&child, &parent) == 1 &&
              child.engine && child.engine->memory == &borrowed_memory &&
              borrowed_memory.access_check_context == &parent,
              "fork does not attach child access checks to borrowed parent memory");
        check(parent.initial_thread.tid == 1 && child.initial_thread.tid == 1 &&
              child.initial_thread.root_arg_count == 1 &&
              child.initial_thread.root_args[0].i32 == 73 &&
              child.initial_thread.wait_reason == EXEC_YIELD_NONE &&
              parent.initial_thread.wait_reason == EXEC_YIELD_READ,
              "fork copies the initial thread entry without inheriting its wait");
        child.initial_thread.root_args[0].i32 = 91;
        child.initial_thread.pending_result = 7;
        child.initial_thread.pending_result_valid = 1;
        check(parent.initial_thread.root_args[0].i32 == 73 &&
              !parent.initial_thread.pending_result_valid &&
              child.engine->memory == parent.engine->memory,
              "thread invocation state is private while explicit memory aliases survive fork");
        native_process_capsule_destroy(&child);
        exec_free(importer);
    }

    {
        native_process_capsule regions;
        native_process_capsule region_clone;
        native_process_region_kind region_kind = 0;
        uint64_t allocated_region = 0;
        native_process_capsule_init(&regions);
        native_process_capsule_init(&region_clone);
        regions.virtual_page_limit = 32;
        check(native_process_capsule_reserve_region(
                  &regions, 0, 4, NATIVE_PROCESS_REGION_MODULE) == 0 &&
              native_process_capsule_reserve_region(
                  &regions, 8, 2, NATIVE_PROCESS_REGION_STARTUP) == 0 &&
              native_process_capsule_region_is_reserved(
                  &regions, 8, 1, &region_kind) &&
              region_kind == NATIVE_PROCESS_REGION_STARTUP,
              "process address-space regions record module and startup ranges");
        check(native_process_capsule_reserve_region(
                  &regions, 3, 2, NATIVE_PROCESS_REGION_BRK) ==
                  -POSIX_EINVAL &&
              native_process_capsule_region_is_reserved(
                  &regions, 4, 4, NULL) == 0,
              "process regions reject overlap without merging adjacent ranges");
        check(native_process_capsule_allocate_region(
                  &regions, 2, NATIVE_PROCESS_REGION_STACK, 1,
                  &allocated_region) == 0 && allocated_region == 30 &&
              native_process_capsule_allocate_region(
                  &regions, 2, NATIVE_PROCESS_REGION_MAPPING, 0,
                  &allocated_region) == 0 && allocated_region == 4,
              "process layout allocator places top-down and low regions");
        check(native_process_capsule_clone(&region_clone, &regions) == 1 &&
              native_process_capsule_region_is_reserved(
                  &region_clone, 0, 1, &region_kind) &&
              region_kind == NATIVE_PROCESS_REGION_MODULE,
              "forked process capsules preserve region metadata");
        native_process_capsule_destroy(&regions);
        native_process_capsule_destroy(&region_clone);
    }

    int fds[2];
    check(posix_kernel_pipe(store.kernel, fds) == 0, "parent pipe creates");
    uint8_t *handler_source = (uint8_t *)malloc(5);
    if (handler_source) memcpy(handler_source, "(mod)", 5);
    check(native_process_capsule_install_handler(
              native_store_active_capsule(&store), NATIVE_PROCESS_HANDLER_WAST,
              handler_source, 5, NULL, NULL) == 0,
          "parent can own a WAST process handler");
    check(native_process_handler_default_exit_code(EXEC_OK, 9) == 0 &&
          native_process_handler_default_exit_code(EXEC_ERROR_FORMAT, 9) == 126 &&
          native_process_handler_default_exit_code(EXEC_ERROR_UNSUPPORTED, 9) == 126 &&
          native_process_handler_default_exit_code(EXEC_ERROR_TRAP, 9) == 127 &&
          native_process_handler_default_exit_code(EXEC_ERROR_EXIT, 9) == 9,
          "handler result mapping covers shell and explicit exit statuses");
    int child_pid = 0;
    check(native_store_fork_process(&store, &child_pid) == 0 && child_pid == 2,
          "fork allocates child pid");
    check(&store.processes[0].capsule != &store.processes[1].capsule,
          "fork creates distinct parent and child capsules");
    check(native_store_getpid(&store) == 1 && native_store_getppid(&store) == 0,
          "parent pid and ppid are stable");
    check(native_store_active_capsule(&store) != NULL &&
          native_store_active_capsule(&store)->initial_thread.state == NATIVE_PROCESS_RUNNABLE,
          "parent execution capsule is selected");
    check(native_process_capsule_select_entry(
              native_store_active_capsule(&store), NULL, 0, NULL, 0) ==
              -POSIX_EINVAL,
          "entry selection rejects a missing engine");
    {
        native_process_capsule probe;
        waste_exec_engine fake_engine;
        memset(&fake_engine, 0, sizeof(fake_engine));
        fake_engine.func_count = 1;
        native_process_capsule_init(&probe);
        check(native_process_capsule_select_entry(
                  &probe, &fake_engine, 1, NULL, 0) == -POSIX_EINVAL &&
              probe.engine == NULL,
              "entry selection rejects an out-of-range function atomically");
        check(native_process_capsule_select_entry(
                  &probe, &fake_engine, 0, NULL, 0) == 0 &&
              probe.engine == &fake_engine && probe.initial_thread.root_func_idx == 0,
              "entry selection accepts a valid function index");
        native_process_capsule wide_probe;
        waste_exec_engine wide_engine;
        memset(&wide_engine, 0, sizeof(wide_engine));
        wide_engine.import_func_count = UINT32_MAX;
        wide_engine.func_count = 1;
        native_process_capsule_init(&wide_probe);
        check(native_process_capsule_select_entry(
                  &wide_probe, &wide_engine, 0, NULL, 0) == 0,
              "entry validation uses widened function-count arithmetic");
        native_process_capsule size_probe;
        uint8_t *oversized_source = (uint8_t *)malloc(1);
        native_process_capsule_init(&size_probe);
        check(native_process_capsule_install_handler(
                  &size_probe, NATIVE_PROCESS_HANDLER_WAST,
                  oversized_source, NATIVE_EXEC_BYTES_MAX + 1u,
                  NULL, NULL) == -POSIX_EINVAL &&
              size_probe.handler.kind == NATIVE_PROCESS_HANDLER_NONE,
              "handler installer rejects oversized source atomically");
        free(oversized_source);
        uint8_t *unknown_source = (uint8_t *)malloc(1);
        check(native_process_capsule_install_handler(
                  &size_probe, (native_process_handler_kind)99,
                  unknown_source, 1, NULL, NULL) == -POSIX_EINVAL &&
              size_probe.handler.kind == NATIVE_PROCESS_HANDLER_NONE,
              "handler installer rejects unknown handler kinds");
        free(unknown_source);
        {
            native_process_capsule blocked_source;
            native_process_capsule blocked_child;
            uint8_t *blocked_bytes = (uint8_t *)malloc(5);
            if (blocked_bytes) memcpy(blocked_bytes, "(mod)", 5);
            native_process_capsule_init(&blocked_source);
            native_process_capsule_init(&blocked_child);
            check(native_process_capsule_install_handler(
                      &blocked_source, NATIVE_PROCESS_HANDLER_WAST,
                      blocked_bytes, 5, NULL, NULL) == 0 &&
                  native_process_capsule_suspend_handler(
                      &blocked_source, NATIVE_PROCESS_BROWSER_BLOCKED) == 0,
                  "context-free blocked handler can be cloned");
            blocked_source.handler.wait_reason = EXEC_YIELD_SELECT;
            check(native_process_capsule_clone(
                      &blocked_child, &blocked_source) == 1 &&
                  blocked_child.initial_thread.state == NATIVE_PROCESS_RUNNABLE &&
                  blocked_child.handler.wait_reason == EXEC_YIELD_NONE &&
                  blocked_source.initial_thread.state == NATIVE_PROCESS_BROWSER_BLOCKED &&
                  blocked_source.handler.wait_reason == EXEC_YIELD_SELECT,
                  "forked handler child resets without changing parent wait state");
            native_process_capsule_destroy(&blocked_source);
            native_process_capsule_destroy(&blocked_child);
        }
    }
    {
        native_process_capsule probe;
        uint8_t *source = (uint8_t *)malloc(5);
        int attached_steps = 0;
        if (source) memcpy(source, "(mod)", 5);
        native_process_capsule_init(&probe);
        check(native_process_capsule_install_handler(
                  &probe, NATIVE_PROCESS_HANDLER_WAST, source, 5,
                  NULL, NULL) == 0 &&
              native_process_capsule_attach_handler_context(
                  &probe, &attached_steps, NULL) == 0 &&
              native_process_capsule_run_attached_handler_step(
                  &probe, handler_step_probe) == EXEC_YIELD &&
              attached_steps == 1 &&
              probe.handler.stream_offset == 0 &&
              probe.handler.stream_line == 1 &&
              probe.handler.status == EXEC_YIELD,
              "attached handler step uses capsule-owned context");
    check(native_process_capsule_run_handler_step(
                  &probe, handler_step_yield_advance, NULL) == EXEC_YIELD &&
              probe.handler.stream_offset == 2 &&
              probe.handler.stream_line == 2 &&
              probe.handler.status == EXEC_YIELD,
              "explicit handler step context remains available");
        native_process_capsule_clear_handler(&probe);
    }
    {
        native_store driver_store;
        native_process_capsule *driver_capsule;
        int driver_steps = 0;
        uint8_t *source = (uint8_t *)malloc(5);
        memset(&driver_store, 0, sizeof(driver_store));
        driver_store.processes[0].used = 1;
        driver_store.processes[0].pid = 1;
        native_process_capsule_init(&driver_store.processes[0].capsule);
        driver_store.process_count = 1;
        driver_store.active_pid = 1;
        if (source) memcpy(source, "(mod)", 5);
        driver_capsule = native_store_active_capsule(&driver_store);
        check(native_process_capsule_install_handler(
                  driver_capsule, NATIVE_PROCESS_HANDLER_WAST, source, 5,
                  &driver_steps, NULL) == 0 &&
              native_store_run_process_handler_step(
                  &driver_store, handler_step_probe) == EXEC_YIELD &&
              driver_steps == 1 && driver_capsule->handler.stream_offset == 0,
              "store dispatches a handler step through the active process");
        {
            const uint8_t *cursor_source = NULL;
            size_t cursor_size = 0;
            size_t cursor_offset = 0;
            unsigned cursor_line = 0;
            check(native_store_process_handler_cursor(
                      &driver_store, &cursor_source, &cursor_size,
                      &cursor_offset, &cursor_line) == 0 &&
                  cursor_source == source && cursor_size == 5 &&
                  cursor_offset == 0 && cursor_line == 1 &&
                  native_store_advance_process_handler(
                      &driver_store, 2, 2) == 0 &&
                  native_store_process_handler_cursor(
                      &driver_store, NULL, &cursor_size, &cursor_offset,
                      &cursor_line) == -POSIX_EINVAL,
                  "store cursor bridge enforces complete output arguments");
            {
                void *stored_context = NULL;
                check(native_store_process_handler_context(
                          &driver_store, &stored_context) == 0 &&
                      stored_context == &driver_steps &&
                      native_store_process_handler_context(
                          &driver_store, NULL) == -POSIX_EINVAL,
                      "store context bridge returns the owned driver context");
            }
            {
                exec_status handler_status = EXEC_ERROR_TRAP;
                int handler_exit_code = -1;
                check(native_store_process_handler_result(
                          &driver_store, &handler_status,
                          &handler_exit_code) == 0 &&
                      handler_status == EXEC_YIELD && handler_exit_code == 0 &&
                      native_store_process_handler_result(
                          &driver_store, &handler_status, NULL) == -POSIX_EINVAL,
                      "store result bridge exposes yielded handler status");
            }
            check(native_store_suspend_process_handler(
                      &driver_store, NATIVE_PROCESS_BROWSER_BLOCKED) == 0 &&
                  native_store_resume_process_handler(&driver_store) == 0 &&
                  driver_capsule->handler.stream_offset == 2 &&
                  driver_capsule->handler.stream_line == 2,
                  "store wait bridge resumes without changing the cursor");
            check(native_store_suspend_process_handler(
                      &driver_store, NATIVE_PROCESS_WAIT_BLOCKED) == 0 &&
                  native_store_resume_process_handler(&driver_store) == 0 &&
                  driver_capsule->initial_thread.state == NATIVE_PROCESS_RUNNABLE,
                  "store readiness bridge covers both blocked states");
            {
                exec_yield_reason reason = EXEC_YIELD_NONE;
                check(native_store_suspend_process_handler_for_yield(
                          &driver_store, EXEC_YIELD_READ) == 0 &&
                      native_store_process_handler_wait_reason(
                          &driver_store, &reason) == 0 &&
                      reason == EXEC_YIELD_READ &&
                      native_store_resume_process_handler(&driver_store) == 0 &&
                      native_store_suspend_process_handler_for_yield(
                          &driver_store, EXEC_YIELD_SELECT) == 0 &&
                      native_store_process_handler_wait_reason(
                          &driver_store, &reason) == 0 &&
                      reason == EXEC_YIELD_SELECT &&
                      native_store_resume_process_handler(&driver_store) == 0 &&
                      native_store_suspend_process_handler_for_yield(
                          &driver_store, EXEC_YIELD_FORK) == -POSIX_EINVAL &&
                      driver_capsule->initial_thread.state == NATIVE_PROCESS_RUNNABLE,
                      "yield bridge accepts external waits and rejects transitions");
            }
            check(native_store_process_handler_cursor(
                      &driver_store, &cursor_source, &cursor_size,
                      &cursor_offset, &cursor_line) == 0 &&
                  cursor_offset == 2 && cursor_line == 2,
                  "store cursor bridge preserves advanced source position");
        }
        native_process_capsule_clear_handler(driver_capsule);
    }
    native_exec_request request;
    memset(&request, 0, sizeof(request));
    request.active = 1;
    request.pid = 1;
    request.pid = 99;
    check(native_store_prepare_process_exec(&store, &request) == -POSIX_EINVAL &&
          native_store_active_capsule(&store)->pending_transition ==
              NATIVE_PROCESS_TRANSITION_NONE,
          "exec preparation rejects a request for another pid atomically");
    request.pid = 1;
    check(native_store_prepare_process_exec(&store, &request) == 0 &&
          native_store_active_capsule(&store)->pending_transition ==
              NATIVE_PROCESS_TRANSITION_EXEC,
          "exec transition is prepared on parent capsule");
    check(native_store_prepare_process_exec(&store, &request) == -POSIX_EBUSY &&
          native_store_active_capsule(&store)->pending_transition ==
              NATIVE_PROCESS_TRANSITION_EXEC,
          "duplicate exec preparation preserves the active transition");
    native_store_abort_process_exec(&store);
    check(native_store_active_capsule(&store)->pending_transition ==
              NATIVE_PROCESS_TRANSITION_NONE,
          "exec transition abort clears pending state");
    check(native_store_set_active_process(&store, child_pid) == 0,
          "child can be selected");
    check(native_store_getpid(&store) == child_pid && native_store_getppid(&store) == 1,
          "child observes pid and parent pid");
    check(native_store_active_capsule(&store) != NULL &&
          native_store_active_capsule(&store)->initial_thread.state == NATIVE_PROCESS_RUNNABLE,
          "child execution capsule is selected");
    check(native_store_active_capsule(&store)->handler.kind ==
              NATIVE_PROCESS_HANDLER_WAST &&
          native_store_active_capsule(&store)->handler.source_size == 5 &&
          memcmp(native_store_active_capsule(&store)->handler.source,
                 "(mod)", 5) == 0,
          "fork clones WAST handler source and cursor state");
    check(native_process_capsule_set_handler_exit_code(
              native_store_active_capsule(&store), 9) == 0 &&
          native_store_active_capsule(&store)->handler.exit_code == 9 &&
          store.processes[0].capsule.handler.exit_code == 0,
          "child handler exit code is isolated from parent");
    check(native_process_capsule_set_handler_exit_code(
              native_store_active_capsule(&store), 256) == -POSIX_EINVAL &&
          native_store_active_capsule(&store)->handler.exit_code == 9,
          "handler rejects an exit code outside the shell byte range");
    check(native_process_capsule_set_handler_exit_code(
              native_store_active_capsule(&store), -1) == -POSIX_EINVAL &&
          native_store_active_capsule(&store)->handler.exit_code == 9,
          "handler rejects a negative exit code");
    check(native_process_handler_default_exit_code(EXEC_OK, 9) == 0 &&
              native_process_handler_default_exit_code(
                  EXEC_ERROR_FORMAT, 9) == 126 &&
              native_process_handler_default_exit_code(
                  EXEC_ERROR_EXIT, 9) == 9 &&
              native_process_handler_default_exit_code(
                  EXEC_ERROR_TRAP, 9) == 127,
          "handler completion maps success, format, exit, and trap statuses");
    store.processes[0].capsule.initial_thread.pending_result = 44;
    store.processes[0].capsule.initial_thread.pending_result_valid = 1;
    check(native_store_complete_process_handler_and_wake_default(
              &store, EXEC_ERROR_FORMAT) == -POSIX_EBUSY &&
              native_store_active_capsule(&store)->handler.kind ==
                  NATIVE_PROCESS_HANDLER_WAST &&
              !store.processes[1].zombie &&
              handler_context_destroyed == 0,
          "handler wake refuses to overwrite a queued parent result");
    store.processes[0].capsule.initial_thread.pending_result_valid = 0;
    store.processes[0].capsule.pending_transition =
        NATIVE_PROCESS_TRANSITION_EXEC;
    check(native_store_complete_process_handler_and_wake_default(
              &store, EXEC_ERROR_FORMAT) == -POSIX_EBUSY &&
              native_store_active_capsule(&store)->handler.kind ==
                  NATIVE_PROCESS_HANDLER_WAST &&
              !store.processes[1].zombie &&
              handler_context_destroyed == 0 &&
              store.processes[0].capsule.pending_transition ==
                  NATIVE_PROCESS_TRANSITION_EXEC,
          "handler wake refuses to overwrite a parent transition");
    store.processes[0].capsule.pending_transition =
        NATIVE_PROCESS_TRANSITION_NONE;
    store.processes[0].zombie = 1;
    check(native_store_complete_process_handler_and_wake_default(
              &store, EXEC_ERROR_FORMAT) == -POSIX_EBUSY &&
              native_store_active_capsule(&store)->handler.kind ==
                  NATIVE_PROCESS_HANDLER_WAST &&
              !store.processes[1].zombie &&
              handler_context_destroyed == 0,
          "handler wake refuses a disappeared parent atomically");
    store.processes[0].zombie = 0;
    {
        const uint8_t *handler_source = NULL;
        size_t handler_size = 0;
        size_t handler_offset = 0;
        unsigned handler_line = 0;
        check(native_process_capsule_handler_cursor(
                  native_store_active_capsule(&store), &handler_source,
                  &handler_size, &handler_offset, &handler_line) == 0 &&
              handler_source && handler_size == 5 && handler_offset == 0 &&
              handler_line == 1,
              "handler cursor exposes owned source position");
        check(native_process_capsule_advance_handler(
                  native_store_active_capsule(&store), 3, 2) == 0 &&
              native_store_active_capsule(&store)->handler.stream_offset == 3 &&
              native_store_active_capsule(&store)->handler.stream_line == 2,
              "handler cursor advances monotonically");
        check(store.processes[0].capsule.handler.stream_offset == 0 &&
              store.processes[0].capsule.handler.stream_line == 1,
              "child cursor advance leaves parent cursor unchanged");
        check(native_process_capsule_advance_handler(
                  native_store_active_capsule(&store), 2, 2) == -POSIX_EINVAL &&
              native_store_active_capsule(&store)->handler.stream_offset == 3,
              "handler cursor rejects backward movement");
        check(native_process_capsule_advance_handler(
                  native_store_active_capsule(&store), 6, 3) == -POSIX_EINVAL &&
              native_store_active_capsule(&store)->handler.stream_offset == 3,
              "handler cursor rejects movement beyond source");
        check(native_process_capsule_suspend_handler(
                  native_store_active_capsule(&store),
                  NATIVE_PROCESS_BROWSER_BLOCKED) == 0 &&
              native_store_active_capsule(&store)->initial_thread.state ==
                  NATIVE_PROCESS_BROWSER_BLOCKED &&
              native_store_active_capsule(&store)->handler.stream_offset == 3,
              "handler yield preserves cursor at browser wait");
        check(native_store_complete_process_handler(
                  &store, EXEC_OK, 0) == -POSIX_EBUSY &&
              native_store_active_capsule(&store)->initial_thread.state ==
                  NATIVE_PROCESS_BROWSER_BLOCKED &&
              native_store_active_capsule(&store)->handler.kind ==
                  NATIVE_PROCESS_HANDLER_WAST,
              "blocked handler cannot complete before resume");
        check(native_process_capsule_resume_handler(
                  native_store_active_capsule(&store)) == 0 &&
              native_store_active_capsule(&store)->initial_thread.state ==
                  NATIVE_PROCESS_RUNNABLE &&
              native_store_active_capsule(&store)->handler.stream_offset == 3,
              "handler resumes with the same cursor");
        check(native_process_capsule_suspend_handler(
                  native_store_active_capsule(&store),
                  NATIVE_PROCESS_WAIT_BLOCKED) == 0 &&
              native_store_active_capsule(&store)->initial_thread.state ==
                  NATIVE_PROCESS_WAIT_BLOCKED,
              "handler enters wait-blocked state");
        check(native_process_capsule_resume_handler(
                  native_store_active_capsule(&store)) == 0 &&
              native_store_active_capsule(&store)->initial_thread.state ==
                  NATIVE_PROCESS_RUNNABLE &&
              native_store_active_capsule(&store)->handler.stream_offset == 3,
              "handler resumes after wait-blocked state");
        {
            int steps = 0;
            check(native_process_capsule_suspend_handler(
                      native_store_active_capsule(&store),
                      NATIVE_PROCESS_BROWSER_BLOCKED) == 0 &&
                  native_process_capsule_run_handler_step(
                      native_store_active_capsule(&store),
                      handler_step_probe, &steps) == EXEC_ERROR_FORMAT &&
                  steps == 0 &&
                  native_store_active_capsule(&store)->handler.stream_offset == 3,
                  "blocked handler cannot dispatch a command step");
            check(native_process_capsule_suspend_handler(
                      native_store_active_capsule(&store),
                      NATIVE_PROCESS_WAIT_BLOCKED) == -POSIX_EINVAL &&
                  native_store_active_capsule(&store)->initial_thread.state ==
                      NATIVE_PROCESS_BROWSER_BLOCKED,
                  "blocked handler rejects a second suspend transition");
            check(native_process_capsule_resume_handler(
                      native_store_active_capsule(&store)) == 0,
                  "handler resumes before command-step dispatch");
            check(native_process_capsule_resume_handler(
                      native_store_active_capsule(&store)) == -POSIX_EINVAL &&
                  native_store_active_capsule(&store)->initial_thread.state ==
                      NATIVE_PROCESS_RUNNABLE,
                  "runnable handler rejects a duplicate resume");
            check(native_process_capsule_run_handler_step(
                      native_store_active_capsule(&store),
                      handler_step_probe, &steps) == EXEC_YIELD &&
                  native_store_active_capsule(&store)->handler.stream_offset == 3 &&
                  native_store_active_capsule(&store)->handler.status == EXEC_YIELD,
                  "handler step can yield without losing cursor");
            check(native_process_capsule_run_handler_step(
                      native_store_active_capsule(&store),
                      handler_step_probe, &steps) == EXEC_OK && steps == 2 &&
                  native_store_active_capsule(&store)->handler.stream_offset == 3 &&
                  native_store_active_capsule(&store)->handler.stream_line == 2 &&
                  native_store_active_capsule(&store)->handler.status == EXEC_OK,
                  "handler step commits cursor after command completion");
            check(native_process_capsule_run_handler_step(
                      native_store_active_capsule(&store),
                      handler_step_probe, &steps) == EXEC_ERROR_FORMAT &&
                  native_store_active_capsule(&store)->handler.stream_offset == 3 &&
                  native_store_active_capsule(&store)->handler.stream_line == 2 &&
                  native_store_active_capsule(&store)->handler.status ==
                      EXEC_ERROR_FORMAT,
                  "invalid handler step advance leaves cursor unchanged");
            check(native_process_capsule_run_handler_step(
                      native_store_active_capsule(&store),
                      handler_step_trap, NULL) == EXEC_ERROR_TRAP &&
                  native_store_active_capsule(&store)->handler.stream_offset == 3 &&
                  native_store_active_capsule(&store)->handler.status ==
                      EXEC_ERROR_TRAP,
                  "failed handler step records trap without cursor commit");
            check(store.processes[0].capsule.handler.status == EXEC_OK &&
                  store.processes[0].capsule.handler.exit_code == 0,
                  "child handler result remains isolated from parent");
        }
    }
    int *handler_context = (int *)malloc(sizeof(*handler_context));
    if (handler_context) *handler_context = 7;
    check(native_process_capsule_attach_handler_context(
              native_store_active_capsule(&store), handler_context,
              destroy_handler_context) == 0 &&
              native_store_active_capsule(&store)->handler.context == handler_context,
          "child attaches runtime handler context ownership");
    {
        native_process_capsule clone;
        native_process_capsule_init(&clone);
        check(native_process_capsule_clone(
                  &clone, native_store_active_capsule(&store)) == 0 &&
                  native_store_active_capsule(&store)->handler.context ==
                      handler_context && handler_context_destroyed == 0,
              "capsules reject cloning an attached handler context");
        native_process_capsule_destroy(&clone);
    }
    check(posix_kernel_write(store.kernel, fds[1], "x", 1) == 1,
          "child inherited shared open-file description");
    native_store_active_capsule(&store)->initial_thread.pending_result = 77;
    native_store_active_capsule(&store)->initial_thread.pending_result_valid = 1;
    check(native_store_complete_process_handler(&store, EXEC_OK, 0) ==
              -POSIX_EINVAL &&
          native_store_active_capsule(&store)->handler.kind ==
              NATIVE_PROCESS_HANDLER_WAST &&
          native_store_active_capsule(&store)->initial_thread.pending_result == 77,
          "handler completion does not overwrite a queued result");
    native_store_active_capsule(&store)->initial_thread.pending_result_valid = 0;
    check(native_store_complete_process_handler(&store, EXEC_ERROR_EXIT, 256) ==
              -POSIX_EINVAL &&
          native_store_active_capsule(&store)->handler.kind ==
              NATIVE_PROCESS_HANDLER_WAST &&
          !native_store_active_capsule(&store)->initial_thread.pending_result_valid,
          "handler completion rejects an out-of-range exit code atomically");
    native_store_active_capsule(&store)->handler.status = EXEC_ERROR_EXIT;
    native_store_active_capsule(&store)->handler.exit_code = 9;
    check(native_store_complete_process_handler_result_and_wake(&store) == 0 &&
              native_store_getpid(&store) == 1 &&
              store.processes[1].capsule.handler.kind ==
                  NATIVE_PROCESS_HANDLER_NONE &&
              store.processes[1].capsule.initial_thread.state == NATIVE_PROCESS_EXITED &&
              store.processes[1].capsule.pending_transition ==
                  NATIVE_PROCESS_TRANSITION_EXIT &&
              native_store_active_capsule(&store)->initial_thread.pending_result_valid &&
              native_store_active_capsule(&store)->initial_thread.pending_result == child_pid &&
              native_store_active_capsule(&store)->pending_transition ==
                  NATIVE_PROCESS_TRANSITION_WAKE &&
              store.processes[1].capsule.initial_thread.pending_error == EXEC_ERROR_EXIT &&
              store.processes[1].exit_status == (9 << 8),
          "handler completion publishes explicit exit before waking parent");
    {
        int helper_wake = 0;
        check(native_store_take_process_wake(&store, &helper_wake) == 0 &&
                  helper_wake == child_pid &&
                  native_store_active_capsule(&store)->pending_transition ==
                      NATIVE_PROCESS_TRANSITION_NONE,
              "handler completion wake is consumed exactly once");
        check(native_store_complete_process_handler_and_wake_default(
                  &store, EXEC_OK) == -POSIX_EINVAL &&
                  native_store_getpid(&store) == 1 &&
                  !native_store_active_capsule(&store)->initial_thread.pending_result_valid,
              "completed handler cannot be completed or woken twice");
    }
    check(store.processes[1].zombie &&
              store.processes[1].exit_status == (9 << 8),
          "completed child remains a reapable zombie");
    check(native_store_set_active_process(&store, 1) == 0,
          "parent is selected before wake validation");
    store.processes[0].capsule.initial_thread.state = NATIVE_PROCESS_BROWSER_BLOCKED;
    {
        int wake_result = 0;
        check(native_store_take_process_wake(&store, &wake_result) ==
                  -POSIX_EINVAL &&
              native_store_active_capsule(&store)->pending_transition ==
                  NATIVE_PROCESS_TRANSITION_NONE,
              "parent rejects wake consumption before child wake");
    }
    check(native_store_wake_process(&store, 1, child_pid) == 0 &&
          native_store_getpid(&store) == 1 &&
          native_store_active_capsule(&store)->initial_thread.state ==
              NATIVE_PROCESS_RUNNABLE &&
          native_store_active_capsule(&store)->initial_thread.pending_result_valid &&
          native_store_active_capsule(&store)->initial_thread.pending_result == child_pid &&
          native_store_active_capsule(&store)->pending_transition ==
              NATIVE_PROCESS_TRANSITION_WAKE,
          "child exit wakes parent with child pid before reap");
    check(native_store_prepare_process_exec(&store, &request) == -POSIX_EBUSY &&
          native_store_active_capsule(&store)->pending_transition ==
              NATIVE_PROCESS_TRANSITION_WAKE,
          "exec preparation cannot overwrite a queued wake");
    check(native_store_wake_process(&store, child_pid, 1) == -POSIX_ECHILD,
          "zombie child rejects a wake transition");
    check(native_store_wake_process(&store, 1, child_pid) == -POSIX_EBUSY,
          "parent rejects a duplicate pending wake");
    {
        int wake_result = 0;
        check(native_store_take_process_wake(&store, NULL) == -POSIX_EINVAL,
              "wake result rejects a missing destination");
        check(native_store_take_process_wake(&store, &wake_result) == 0 &&
              wake_result == child_pid &&
              !native_store_active_capsule(&store)->initial_thread.pending_result_valid &&
              native_store_active_capsule(&store)->pending_transition ==
                  NATIVE_PROCESS_TRANSITION_NONE,
              "parent consumes wake result before reap");
        check(native_store_take_process_wake(&store, &wake_result) ==
                  -POSIX_EINVAL &&
              native_store_active_capsule(&store)->pending_transition ==
                  NATIVE_PROCESS_TRANSITION_NONE,
              "wake result cannot be consumed twice");
        native_store_active_capsule(&store)->initial_thread.pending_result = 77;
        native_store_active_capsule(&store)->initial_thread.pending_result_valid = 1;
        native_store_active_capsule(&store)->pending_transition =
            NATIVE_PROCESS_TRANSITION_EXEC;
        check(native_store_take_process_wake(&store, &wake_result) == 0 &&
              wake_result == 77 &&
              !native_store_active_capsule(&store)->initial_thread.pending_result_valid &&
              native_store_active_capsule(&store)->pending_transition ==
                  NATIVE_PROCESS_TRANSITION_EXEC,
              "wake consumption preserves an unrelated transition label");
        native_store_active_capsule(&store)->pending_transition =
            NATIVE_PROCESS_TRANSITION_NONE;
    }

    int status = 0;
    check(native_store_wait_process(&store, child_pid, 0, &status) == child_pid,
          "parent reaps requested child");
    check(handler_context_destroyed == 1,
          "reaping child destroys attached handler context exactly once");
    check(status == (9 << 8), "wait status uses POSIX exit encoding");
    check(native_store_wait_process(&store, child_pid, 0, &status) == -POSIX_ECHILD,
          "child can only be reaped once");
    char byte = 0;
    check(posix_kernel_read(store.kernel, fds[0], &byte, 1) == 1 && byte == 'x',
          "parent descriptors remain usable after reaping");
    check(native_store_wait_process(&store, -1, 0, &status) == -POSIX_ECHILD,
          "wait without children reports ECHILD");
    check(native_store_wait_process(&store, 0, 0, &status) == -POSIX_ECHILD,
          "empty process-group wait reports ECHILD");

    int group_child = 0;
    check(native_store_fork_process(&store, &group_child) == 0,
          "fork for group signal status");
    check(posix_kernel_setpgid(store.processes[1].kernel, 7) == 7,
          "assign child signal group");
    check(native_store_signal_process(&store, group_child, 15) == 0,
          "group member receives signal");
    check(native_store_set_active_process(&store, 1) == 0,
          "restore parent after group signal");
    check(native_store_wait_process(&store, group_child, 0, &status) == group_child &&
          status == 15,
          "group signal status is reapable");

    {
        waste_exec_engine parent_engine;
        native_process_capsule *parent_capsule =
            native_store_active_capsule(&store);
        native_process_capsule *child_capsule;
        waste_exec_engine *child_engine;
        exec_memory *parent_private;
        exec_memory *parent_shared;
        uint8_t value = 0x31;
        uint8_t observed = 0;
        uint64_t mapped_address = 0;
        posix_file_object *mapping_object = NULL;
        int mapping_fd = -1;
        int mapping_writable = 0;
        int shared_child = 0;
        memset(&parent_engine, 0, sizeof(parent_engine));
        parent_private = &parent_engine.owned_memories[0];
        parent_shared = &parent_engine.owned_memories[1];
        parent_private->max_pages = 2;
        parent_shared->max_pages = 2;
        check(exec_memory_resize_pages(parent_private, 2, NULL) == EXEC_OK &&
              exec_memory_resize_pages(parent_shared, 1, NULL) == EXEC_OK &&
              exec_memory_write(parent_private, 13, &value, 1, NULL) ==
                  EXEC_OK &&
              exec_memory_share_pages(parent_shared, 0, parent_private, 0, 1,
                                      NULL) == EXEC_OK,
              "process fixture creates an explicit shared page");
        check(exec_memory_page_is_dirty(parent_private, 0) &&
              exec_memory_clear_dirty_pages(parent_private, 0, 1, NULL) ==
                  EXEC_OK &&
              !exec_memory_page_is_dirty(parent_shared, 0),
              "shared backing exposes and clears one dirty-page identity");
        parent_engine.memories[0] = parent_private;
        parent_engine.memories[1] = parent_shared;
        parent_engine.memory_count = 2;
        parent_engine.memory = parent_private;
        parent_engine.owns_memories[0] = 1;
        parent_engine.owns_memories[1] = 1;
        parent_engine.func_count = 1;
        parent_capsule->engine = &parent_engine;
        check(native_process_capsule_munmap_range(
                  parent_capsule, EXEC_PAGE_SIZE, 16) == 0 &&
              native_process_capsule_mmap_range(
                  parent_capsule, 0, 1,
                  EXEC_MEMORY_PROT_READ | EXEC_MEMORY_PROT_WRITE,
                  EXEC_MEMORY_MAPPING_SHARED,
                  &mapped_address) == 0 &&
              mapped_address == EXEC_PAGE_SIZE,
              "process capsule translates byte ranges to virtual pages");
        {
            uint32_t region_count = parent_capsule->region_count;
            uint64_t rejected_address = 0;
            check(native_process_capsule_mmap_range(
                      parent_capsule, mapped_address, 1,
                      EXEC_MEMORY_PROT_READ | EXEC_MEMORY_PROT_WRITE,
                      EXEC_MEMORY_MAPPING_FIXED_NOREPLACE,
                      &rejected_address) == -POSIX_EEXIST &&
                  parent_capsule->region_count == region_count &&
                  rejected_address == 0,
                  "failed fixed mapping leaves process region metadata unchanged");
        }
        check(native_process_capsule_mprotect_range(
                  parent_capsule, mapped_address, 1,
                  EXEC_MEMORY_PROT_READ) == 0 &&
              exec_memory_write(parent_private, mapped_address, &value, 1,
                                NULL) == EXEC_ERROR_TRAP &&
              native_process_capsule_mprotect_range(
                  parent_capsule, mapped_address, EXEC_PAGE_SIZE * 2,
                  EXEC_MEMORY_PROT_READ | EXEC_MEMORY_PROT_WRITE) ==
                  -POSIX_EINVAL &&
              exec_memory_write(parent_private, mapped_address, &value, 1,
                                NULL) == EXEC_ERROR_TRAP &&
              native_process_capsule_mprotect_range(
                  parent_capsule, mapped_address, EXEC_PAGE_SIZE,
                  EXEC_MEMORY_PROT_READ | EXEC_MEMORY_PROT_WRITE) == 0 &&
                  exec_memory_write(parent_private, mapped_address, &value, 1,
                                NULL) == EXEC_OK,
              "process capsule translates protection ranges");
        check(exec_memory_mark_shared_pages(parent_private, 1, 1, NULL) ==
                  EXEC_OK,
              "file-style shared mapping marks materialized pages shared");
        {
            exec_memory_page *page = parent_private->page_data[1];
            uint32_t refs = page->refs;
            uint32_t regions = parent_capsule->region_count;
            uint32_t mappings = parent_private->mapping_count;
            check(native_process_capsule_advise_range(
                      parent_capsule, mapped_address, 1,
                      POSIX_MADV_DONTNEED) == 0 &&
                  parent_private->page_data[1] == page &&
                  page->refs == refs &&
                  exec_memory_page_is_dirty(parent_private, 1) &&
                  parent_capsule->region_count == regions &&
                  parent_private->mapping_count == mappings,
                  "advice preserves page identity, references, dirty state and VMAs");
            check(native_process_capsule_mprotect_range(
                      parent_capsule, mapped_address, 1, 0) == 0 &&
                  native_process_capsule_advise_range(
                      parent_capsule, mapped_address, 1,
                      POSIX_MADV_WILLNEED) == 0 &&
                  parent_private->page_data[1] == page &&
                  parent_private->page_protection[1] == 0 &&
                  native_process_capsule_mprotect_range(
                      parent_capsule, mapped_address, 1,
                      EXEC_MEMORY_PROT_READ | EXEC_MEMORY_PROT_WRITE) == 0,
                  "advice validates inaccessible pages without materializing or granting access");
            check(native_process_capsule_advise_range(
                      NULL, mapped_address, 1, POSIX_MADV_NORMAL) == -POSIX_EINVAL &&
                  native_process_capsule_advise_range(
                      parent_capsule, mapped_address, UINT64_MAX,
                      POSIX_MADV_NORMAL) == -POSIX_EINVAL &&
                  native_process_capsule_advise_range(
                      parent_capsule, UINT64_MAX - (EXEC_PAGE_SIZE - 1),
                      EXEC_PAGE_SIZE, POSIX_MADV_NORMAL) == -POSIX_ENOMEM &&
                  parent_private->page_data[1] == page && page->refs == refs,
                  "invalid and overflowing advice preserves opaque ownership");
        }
        {
            const uint8_t mapping_byte = 0x5a;
            posix_path_metadata mapping_metadata = {
                POSIX_NODE_REGULAR, 0666, 0, 0, 1, 7007, 0, 0
            };
            check(posix_kernel_path_add_data(
                      store.kernel, "/mapping-record", &mapping_metadata,
                      &mapping_byte, 1) == 0 &&
                  (mapping_fd = posix_kernel_open(
                       store.kernel, (const uint8_t *)"/mapping-record", 15,
                       POSIX_O_RDWR, 0)) >= 0 &&
                  posix_kernel_file_retain(
                      store.kernel, mapping_fd, &mapping_object,
                      &mapping_writable) == 0 && mapping_writable,
                  "process fixture obtains a retained file object");
            check(posix_kernel_close(store.kernel, mapping_fd) == 0,
                  "process fixture can close the source descriptor");
            check(posix_kernel_path_unlink(
                      store.kernel, (const uint8_t *)"/mapping-record", 15, 0) == 0,
                  "file mapping object survives descriptor close and unlink");
        }
        check(native_process_capsule_record_file_mapping(
                  parent_capsule, EXEC_PAGE_SIZE * 3, EXEC_PAGE_SIZE * 2,
                  mapping_object, 0, 1, mapping_writable) == 0 &&
              native_process_capsule_forget_file_mapping(
                  parent_capsule, EXEC_PAGE_SIZE * 3, EXEC_PAGE_SIZE) == 0 &&
              parent_capsule->file_mapping_count == 1 &&
              parent_capsule->file_mappings[0].address == EXEC_PAGE_SIZE * 4 &&
              parent_capsule->file_mappings[0].length == EXEC_PAGE_SIZE &&
              parent_capsule->file_mappings[0].file_offset == EXEC_PAGE_SIZE,
              "file mapping ownership records split on partial unmap");
        {
            exec_memory independent_memory;
            exec_memory_page *cached_page = NULL;
            uint8_t independent_value = 0;
            int cache_status;
            exec_status parent_bind_status;
            exec_status independent_bind_status;
            memset(&independent_memory, 0, sizeof(independent_memory));
            independent_memory.max_pages = 2;
            check(exec_memory_resize_pages(&independent_memory, 1, NULL) ==
                      EXEC_OK,
                  "independent process memory is mapped");
            cache_status = native_store_shared_file_page(
                &store, mapping_object, 0, &cached_page);
            check(cache_status == 0 && cached_page != NULL,
                  "store creates a shared file page");
            parent_bind_status = exec_memory_bind_shared_page(
                parent_private, 1, cached_page, NULL);
            independent_bind_status = exec_memory_bind_shared_page(
                &independent_memory, 0, cached_page, NULL);
            check(parent_bind_status == EXEC_OK &&
                  independent_bind_status == EXEC_OK,
                  "independent process memories bind one cached file page");
            exec_memory_page_release(cached_page);
            value = 0x94;
            check(exec_memory_write(parent_private, EXEC_PAGE_SIZE, &value, 1,
                                    NULL) == EXEC_OK &&
                  exec_memory_read(&independent_memory, 0,
                                   &independent_value, 1, NULL) == EXEC_OK &&
                  independent_value == value,
                  "independent MAP_SHARED pages observe one another");
            exec_memory_release(&independent_memory);
        }
        check(native_store_fork_process(&store, &shared_child) == 0 &&
              native_store_set_active_process(&store, shared_child) == 0,
              "process fork clones the shared-page image");
        child_capsule = native_store_active_capsule(&store);
        child_engine = child_capsule ? child_capsule->engine : NULL;
        check(child_engine && child_capsule->owned_fork_engine == child_engine,
              "capsule owns the fork root clone independently of its selected engine");
        check(child_capsule && child_capsule->file_mapping_count == 1 &&
              child_capsule->file_mappings[0].address == EXEC_PAGE_SIZE * 4 &&
              child_capsule->file_mappings[0].file_offset == EXEC_PAGE_SIZE &&
              child_capsule->file_mappings[0].file_object == mapping_object &&
              child_capsule->file_mappings[0].writable,
              "fork clones file mapping ownership records");
        check(child_engine &&
              child_engine->owned_memories[0].page_data[0] ==
                  child_engine->owned_memories[1].page_data[0] &&
              child_engine->owned_memories[0].page_data[0] ==
              parent_private->page_data[0] &&
              child_engine->owned_memories[0].page_data[1] ==
              parent_private->page_data[1] &&
              parent_private->mapping_count == 2 &&
              (parent_private->mappings[0].flags &
               EXEC_MEMORY_MAPPING_SHARED) &&
              child_engine->owned_memories[1].mapping_count == 1 &&
              (child_engine->owned_memories[1].mappings[0].flags &
               EXEC_MEMORY_MAPPING_SHARED),
              "fork preserves shared backing and VMA identity");
        value = 0x72;
        check(child_engine &&
              exec_memory_write(&child_engine->owned_memories[0], 13, &value,
                                1, NULL) == EXEC_OK &&
              exec_memory_read(parent_shared, 13, &observed, 1, NULL) ==
                  EXEC_OK && observed == value &&
              exec_memory_page_is_dirty(parent_shared, 0),
              "forked shared-page writes reach the parent");
        value = 0x83;
        check(child_engine &&
              exec_memory_write(&child_engine->owned_memories[0],
                                EXEC_PAGE_SIZE, &value, 1, NULL) == EXEC_OK &&
              exec_memory_read(parent_private, EXEC_PAGE_SIZE, &observed, 1,
                               NULL) == EXEC_OK && observed == value,
              "forked MAP_SHARED page writes reach the parent");
        parent_capsule->engine = NULL;
        if (child_capsule) child_capsule->engine = NULL;
        /* Reaping, not the harness, releases the fork root clone. */
        exec_memory_release(parent_private);
        exec_memory_release(parent_shared);
        check(native_store_set_active_process(&store, shared_child) == 0 &&
              native_store_exit_process(&store, 0) == 0 &&
              native_store_set_active_process(&store, 1) == 0 &&
              native_store_wait_process(&store, shared_child, 0, &status) ==
                  shared_child,
              "shared-page child can exit and be reaped");
    }

    posix_kernel_destroy(store.kernel);
    printf("C-engine process lifecycle: %d checks, %d failures\n", checks, failures);
    return failures ? 1 : 0;
}
