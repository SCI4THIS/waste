#ifndef WASTE_TEST_THREAD_FIXTURE_H
#define WASTE_TEST_THREAD_FIXTURE_H

#include "store.h"
#include "process_driver.h"
#include "guest_posix.h"
#include "wast/runner.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* Private scheduling/lifetime checks. These imports exercise internal engine
 * APIs; they do not enable the guest SDK's still-unavailable pthread surface. */
static int checks, failures;
static char first_failure[256];
#ifdef __wasm__
__attribute__((export_name("probe_checks")))
int thread_probe_checks(void) { return checks; }
__attribute__((export_name("probe_failures")))
int thread_probe_failures(void) { return failures; }
__attribute__((export_name("probe_error")))
const char *thread_probe_error(void) { return first_failure; }
#endif

static void check(int condition, const char *message) {
    checks++;
    if (condition) return;
    failures++;
    if (!first_failure[0]) snprintf(first_failure, sizeof(first_failure), "%s", message);
    fprintf(stderr, "FAIL: %s\n", message);
}

typedef struct fixture fixture;
struct fixture {
    native_store store;
    native_process_driver *driver;
    waste_exec_engine *engine;
    uint32_t main, worker;
    uint64_t now, realtime, tids[8];
    unsigned spawns, starts, joins, exit_requests, exec_requests, ctors, calls;
    int last_join_error;
    int last_spawn_error, tolerate_create_failure;
    int ctor_trap;
    int ctor_wait, ctor_wait_released;
    int loader_fork_probe;
    unsigned loader_fork_probes;
    int yield_ctor_wait, yield_ctor_released, yield_ctor_calls;
    int yield_ctor_cancel_probe;
    uint32_t ctor_pin_slot;
    int ctor_pin, ctor_nested, ctor_nested_status, ctor_close_status;
    int ctor_fork_status, ctor_checkpoint_status, dtors, dtor_trap, dtor_yield;
    int dtor_yield_released, dtor_body_runs_seen;
    const waste_exec_engine *dtor_yield_owner;
    uint32_t dtor_exit_release;
    int dtor_exit_probe, dtor_exit_admission;
    int explicit_tls;
    int auto_tls;
    unsigned auto_attempts, auto_failures, auto_initial_value;
    uint32_t auto_initial_values[16];
    const native_thread_tls_binding *tls_bindings;
    uint32_t tls_binding_count;
    void (*before_create)(fixture *);
    void (*after_create)(fixture *, int);
    wasm_value result;
    int result_count;
    exec_error error;
};

static uint64_t clock_now(void *context) { return ((fixture *)context)->now; }

static exec_status host_spawn(void *data, const wasm_value *args, int argc,
        wasm_value *results, int *count, exec_error *error,
        const waste_exec_engine *caller) {
    fixture *f = data;
    if (argc != 1 || f->spawns == 8) return exec_fail(error, EXEC_ERROR_TRAP, "bad spawn");
    if (f->auto_tls) {
        uint64_t tid = 0;
        f->auto_attempts++;
        if (f->before_create) f->before_create(f);
        int status = native_store_create_thread_auto(&f->store, f->worker, args, 1,
            EXEC_PAGE_SIZE, EXEC_PAGE_SIZE, &tid);
        if (f->after_create) f->after_create(f, status);
        if (status == NATIVE_THREAD_CREATE_PENDING) {
            error->status = EXEC_YIELD;
            error->yield_reason = EXEC_YIELD_THREAD_CREATE;
            return EXEC_YIELD;
        }
        f->last_spawn_error = status;
        if (status) {
            f->auto_failures++;
            if (!f->tolerate_create_failure) return exec_fail(error, EXEC_ERROR_TRAP, "automatic TLS creation failed");
        } else f->tids[f->spawns++] = tid;
        results[0] = (wasm_value){.type = WASM_VALTYPE_I64, .i64 = (int64_t)tid};
        *count = 1;
        return EXEC_OK;
    }
    uint64_t self = posix_kernel_thread(f->store.kernel)->tid, tid = 0;
    check(caller->evaluator.active_call_depth != 0, "creation begins inside a live guest call");
    if (f->before_create) f->before_create(f);
    int status = f->explicit_tls ?
        native_store_create_thread_with_tls(&f->store, f->worker, args, 1,
            8192 + f->spawns * 4096, f->tls_bindings, f->tls_binding_count, &tid) :
        native_store_create_thread(&f->store, f->worker, args, 1,
            8192 + f->spawns * 4096, 256 + f->spawns * 128, &tid);
    f->last_spawn_error = status;
    if (f->after_create) f->after_create(f, status);
    if (status && f->tolerate_create_failure) {
        results[0] = (wasm_value){.type = WASM_VALTYPE_I64};
        *count = 1;
        return EXEC_OK;
    }
    if (status) return exec_fail(error, EXEC_ERROR_TRAP, "live thread creation failed");
    f->tids[f->spawns++] = tid;
    posix_thread_context *context = &f->store.kernel->initial_thread;
    while (context && context->tid != tid) context = context->next;
    check(context && context->signal_mask.words[0] ==
          posix_kernel_thread(f->store.kernel)->signal_mask.words[0] &&
          posix_kernel_thread(f->store.kernel)->tid == self && !f->starts,
          "admission inherits the mask and leaves the caller selected until a scheduling boundary");
    check(native_store_select_thread(&f->store, tid) == -POSIX_EBUSY &&
          native_store_finish_thread(&f->store, NULL) == -POSIX_EBUSY,
          "live imports cannot switch or destroy the selected evaluator");
    results[0] = (wasm_value){.type = WASM_VALTYPE_I64, .i64 = (int64_t)tid};
    *count = 1;
    return EXEC_OK;
}

static exec_status host_join(void *data, const wasm_value *args, int argc,
        wasm_value *results, int *count, exec_error *error,
        const waste_exec_engine *caller) {
    fixture *f = data;
    (void)caller;
    if (argc != 1) return exec_fail(error, EXEC_ERROR_TRAP, "bad join");
    f->joins++;
    wasm_value value = {.type = WASM_VALTYPE_I32};
    int status = native_store_join_thread(&f->store, (uint64_t)args[0].i64, &value);
    f->last_join_error = status;
    if (status == -POSIX_EAGAIN) {
        error->status = EXEC_YIELD;
        error->yield_reason = EXEC_YIELD_THREAD_JOIN;
        return EXEC_YIELD;
    }
    results[0] = status ? (wasm_value){.type = WASM_VALTYPE_I32, .i32 = status} : value;
    *count = 1;
    return EXEC_OK;
}

static exec_status host_detach(void *data, const wasm_value *args, int argc,
        wasm_value *results, int *count, exec_error *error,
        const waste_exec_engine *caller) {
    (void)caller;
    if (argc != 1) return exec_fail(error, EXEC_ERROR_TRAP, "bad detach");
    results[0] = (wasm_value){.type = WASM_VALTYPE_I32,
        .i32 = native_store_detach_thread(&((fixture *)data)->store, (uint64_t)args[0].i64)};
    *count = 1;
    return EXEC_OK;
}

static exec_status host_sleep(void *data, const wasm_value *args, int argc,
        wasm_value *results, int *count, exec_error *error,
        const waste_exec_engine *caller) {
    fixture *f = data;
    (void)caller; (void)results;
    if (argc != 1) return exec_fail(error, EXEC_ERROR_TRAP, "bad sleep");
    *count = 0;
    int status = posix_kernel_wait_until(f->store.kernel, (uint64_t)args[0].i64);
    if (status == -POSIX_EAGAIN) {
        error->status = EXEC_YIELD;
        error->yield_reason = EXEC_YIELD_SELECT;
        return EXEC_YIELD;
    }
    return status ? exec_fail(error, EXEC_ERROR_TRAP, "sleep failed") : EXEC_OK;
}

static exec_status host_exit(void *data, const wasm_value *args, int argc,
        wasm_value *results, int *count, exec_error *error,
        const waste_exec_engine *caller) {
    fixture *f = data;
    (void)caller; (void)results;
    if (argc != 1 || native_store_request_thread_exit(&f->store, args))
        return exec_fail(error, EXEC_ERROR_TRAP, "bad thread exit");
    f->exit_requests++;
    *count = 0;
    error->status = EXEC_YIELD;
    error->yield_reason = EXEC_YIELD_THREAD_EXIT;
    return EXEC_YIELD;
}

static exec_status host_self(void *data, const wasm_value *args, int argc,
        wasm_value *results, int *count, exec_error *error,
        const waste_exec_engine *caller) {
    (void)args; (void)caller;
    if (argc) return exec_fail(error, EXEC_ERROR_TRAP, "bad self");
    results[0] = (wasm_value){.type = WASM_VALTYPE_I64,
        .i64 = (int64_t)posix_kernel_thread(((fixture *)data)->store.kernel)->tid};
    *count = 1;
    return EXEC_OK;
}

static exec_status host_started(void *data, const wasm_value *args, int argc,
        wasm_value *results, int *count, exec_error *error,
        const waste_exec_engine *caller) {
    fixture *f = data;
    (void)caller; (void)results;
    if (argc != 1) return exec_fail(error, EXEC_ERROR_TRAP, "bad started");
    check(args[0].i64 != 1 && (uint64_t)args[0].i64 ==
        native_process_capsule_thread(native_store_active_capsule(&f->store))->tid,
        "worker sees its own stable kernel/evaluator identity");
    f->starts++;
    if (f->auto_tls) {
        uint32_t value = 0;
        check(exec_memory_read(f->engine->memory, (uint32_t)f->engine->globals[1]->value.i32,
                  &value, sizeof(value), error) == EXEC_OK,
              "worker entry sees initialized TLS backing before its own first store");
        f->auto_initial_value = value;
        if ((uint64_t)args[0].i64 < 16) f->auto_initial_values[(uint64_t)args[0].i64] = value;
    }
    *count = 0;
    return EXEC_OK;
}

static exec_status host_replace(void *data, const wasm_value *args, int argc,
        wasm_value *results, int *count, exec_error *error,
        const waste_exec_engine *caller) {
    fixture *f = data;
    (void)caller;
    if (argc != 1) return exec_fail(error, EXEC_ERROR_TRAP, "bad exec request");
    native_exec_request *request = &f->store.exec_request;
    if (request->failure_errno) {
        results[0] = (wasm_value){.type = WASM_VALTYPE_I32, .i32 = -request->failure_errno};
        *count = 1;
        native_exec_request_destroy(request);
        return EXEC_OK;
    }
    native_exec_request_init(request);
    request->active = 1;
    request->pid = native_store_getpid(&f->store);
    snprintf(request->path, sizeof(request->path), "%s",
        args[0].i32 ? "/bin/replacement" : "/bin/rejected");
    f->exec_requests++;
    error->status = EXEC_YIELD;
    error->yield_reason = EXEC_YIELD_EXEC;
    return EXEC_YIELD;
}

static void host_loader_fork_probe(fixture *f) {
    if (!f->loader_fork_probe) return;
    native_host_binding binding = {0};
    exec_error error = {0};
    wasm_value result = {0};
    int count = 0;
    uint32_t value = 0;
    check(guest_posix_host_resolver("env", "fork", &f->store, &binding) &&
          binding.function(&f->store, NULL, 0, &result, &count, &error, f->engine) == EXEC_OK &&
          count == 1 && result.i32 == -1 &&
          exec_memory_read(f->engine->memory, 144, &value, 4, NULL) == EXEC_OK && value == POSIX_EDEADLK,
          "fork inside an active loader hook returns EDEADLK through guest errno");
    f->loader_fork_probes++;
}

static exec_status host_ctor(void *data, const wasm_value *args, int argc,
        wasm_value *results, int *count, exec_error *error,
        const waste_exec_engine *caller) {
    (void)args; (void)results;
    if (argc) return exec_fail(error, EXEC_ERROR_TRAP, "bad constructor");
    fixture *f = data;
    f->ctors++;
    host_loader_fork_probe(f);
    if (f->ctor_wait && !f->ctor_wait_released) {
        error->status = EXEC_YIELD;
        error->yield_reason = EXEC_YIELD_PUMP;
        return EXEC_YIELD;
    }
    if (f->ctor_pin_slot) {
        native_process_capsule *capsule = native_store_active_capsule(&f->store);
        check(capsule->loaded_library_count && capsule->loaded_libraries[0].engine == caller &&
              capsule->loaded_libraries[0].initializing,
              "a constructor sees its published stable module owner");
        f->ctor_close_status = native_store_unload_library(&f->store, 0);
        int child = 0;
        f->ctor_fork_status = native_store_fork_process(&f->store, &child);
        native_store_checkpoint checkpoint;
        exec_error checkpoint_error = {0};
        native_store_checkpoint_init(&checkpoint);
        f->ctor_checkpoint_status = native_store_checkpoint_capture(&f->store, &checkpoint, &checkpoint_error);
        native_store_checkpoint_destroy(&checkpoint);
        f->ctor_pin = native_store_retain_callback(&f->store, caller, f->ctor_pin_slot);
        if (f->ctor_pin < 0) return exec_fail(error,
            f->ctor_pin == -POSIX_ENOMEM ? EXEC_ERROR_RESOURCE : EXEC_ERROR_TRAP, "constructor callback admission failed");
        if (f->ctor_nested) {
            f->ctor_nested_status = native_store_load_library(&f->store, "/usr/lib/leaf.so.wasm", error);
            if (f->ctor_nested_status) return error->status;
        }
    }
    if (((fixture *)data)->ctor_trap)
        return exec_fail(error, EXEC_ERROR_TRAP, "constructor fixture trap");
    *count = 0;
    return EXEC_OK;
}

static exec_status host_dtor(void *data, const wasm_value *args, int argc,
        wasm_value *results, int *count, exec_error *error, const waste_exec_engine *caller) {
    (void)args; (void)results;
    if (argc) return exec_fail(error, EXEC_ERROR_TRAP, "bad destructor");
    fixture *f = data;
    f->dtors++;
    host_loader_fork_probe(f);
    exec_global *body_runs = NULL;
    if (caller && exec_find_export_global(caller, "destructor_runs",
            &body_runs, NULL) == EXEC_OK)
        f->dtor_body_runs_seen = body_runs->value.i32;
    *count = 0;
    if (f->dtor_trap) return exec_fail(error, EXEC_ERROR_TRAP, "fixture teardown trapped");
    if (f->dtor_yield && !f->dtor_yield_released &&
        (!f->dtor_yield_owner || f->dtor_yield_owner == caller)) {
        error->status = EXEC_YIELD;
        error->yield_reason = EXEC_YIELD_PUMP;
        return EXEC_YIELD;
    }
    if (f->dtor_exit_probe) {
        native_process_capsule *capsule = native_store_active_capsule(&f->store);
        native_loaded_library *home = NULL;
        for (uint32_t i = 0; i < capsule->loaded_library_count; i++)
            if (capsule->loaded_libraries[i].engine == caller) home = &capsule->loaded_libraries[i];
        int pin = home ? native_store_retain_exit_callback(&f->store, caller, 1, home->memory_base, 0) : -POSIX_EINVAL;
        f->dtor_exit_admission = pin > 0 &&
            native_store_publish_exit_callback(&f->store, (uint32_t)pin) == 0 &&
            native_store_claim_exit_callback(&f->store, (uint32_t)pin) == 0 &&
            native_store_release_callback(&f->store, (uint32_t)pin) == 0;
    }
    if (f->dtor_exit_release) {
        check(native_store_release_callback(&f->store, f->dtor_exit_release) == 0,
              "teardown releases its scoped exit callback before code removal");
        f->dtor_exit_release = 0;
    }
    return EXEC_OK;
}

static exec_status host_yield_ctor(void *data, const wasm_value *args, int argc,
        wasm_value *results, int *count, exec_error *error,
        const waste_exec_engine *caller) {
    (void)args; (void)caller;
    if (argc) return exec_fail(error, EXEC_ERROR_TRAP, "bad yielding constructor");
    fixture *f = data;
    f->yield_ctor_calls++;
    host_loader_fork_probe(f);
    if (f->yield_ctor_wait && !f->yield_ctor_released) {
        error->status = EXEC_YIELD;
        error->yield_reason = EXEC_YIELD_PUMP;
        return EXEC_YIELD;
    }
    results[0] = (wasm_value){.type = WASM_VALTYPE_I32,
        .i32 = f->yield_ctor_cancel_probe};
    *count = 1;
    return EXEC_OK;
}

static int resolve(const char *module, const char *name, void *data,
        native_host_binding *binding) {
    if (!strcmp(module, "env") && !strcmp(name, "thread_probe_ctor")) {
        binding->function = host_ctor;
        binding->host_data = data;
        return 1;
    }
    if (strcmp(module, "lifecycle"))
        return guest_posix_host_resolver(module, name, &((fixture *)data)->store, binding);
    static const struct { const char *name; exec_host_func function; } functions[] = {
        {"spawn", host_spawn}, {"join", host_join}, {"detach", host_detach},
        {"sleep", host_sleep}, {"exit", host_exit}, {"self", host_self}, {"started", host_started},
        {"replace", host_replace}, {"ctor", host_ctor}, {"dtor", host_dtor}
    };
    if (!strcmp(name, "yield_ctor")) {
        binding->function = host_yield_ctor;
        binding->host_data = data;
        return 1;
    }
    for (unsigned i = 0; i < sizeof(functions) / sizeof(*functions); i++) {
        if (strcmp(name, functions[i].name)) continue;
        binding->function = functions[i].function;
        binding->host_data = data;
        return 1;
    }
    return 0;
}

static void destroy(fixture *f) {
    if (!f) return;
    if (f->driver) native_process_driver_destroy(f->driver);
    free(f->driver);
    native_store_free(&f->store);
    free(f);
}

static fixture *create_empty(void) {
    fixture *f = calloc(1, sizeof(*f));
    if (!f) return NULL;
    native_store_init(&f->store);
    f->driver = calloc(1, sizeof(*f->driver));
    if (!f->driver || !f->store.kernel) { destroy(f); return NULL; }
    native_process_driver_init(f->driver);
    f->store.host_resolver = resolve;
    f->store.host_context = f;
    posix_kernel_set_clock(f->store.kernel, clock_now, f);
    posix_sigset mask = {{2}};
    posix_kernel_set_signal_mask(f->store.kernel, &mask);
    return f;
}

static fixture *create_tls_memory(const char *main_body, const char *worker_body, int shared,
        const char *initializer_body, unsigned tls_size) {
    fixture *f = create_empty();
    if (!f) return NULL;
    char wat[8192], message[256] = {0}, metadata[2048] = {0};
    if (initializer_body) {
        int size = snprintf(metadata, sizeof(metadata),
            " (global (export \"__tls_size\") i32 (i32.const %u))"
            " (global (export \"__tls_align\") i32 (i32.const %u))"
            " (func (export \"__wasm_init_tls\") (param $base i32) (local $spin i32) %s)",
            tls_size, tls_size ? 4 : 0, initializer_body);
        if (size < 0 || (size_t)size >= sizeof(metadata)) { destroy(f); return NULL; }
    }
    int written = snprintf(wat, sizeof(wat),
        "(module"
        " (import \"lifecycle\" \"spawn\" (func $spawn (param i32) (result i64)))"
        " (import \"lifecycle\" \"join\" (func $join (param i64) (result i32)))"
        " (import \"lifecycle\" \"detach\" (func $detach (param i64) (result i32)))"
        " (import \"lifecycle\" \"sleep\" (func $sleep (param i64)))"
        " (import \"lifecycle\" \"exit\" (func $exit (param i32)))"
        " (import \"lifecycle\" \"self\" (func $self (result i64)))"
        " (import \"lifecycle\" \"started\" (func $started (param i64)))"
        " (import \"lifecycle\" \"replace\" (func $replace (param i32) (result i32)))"
        " (import \"waste_kernel\" \"wait_word_v1\" (func $word_wait (param i32 i32 i32 i64) (result i32)))"
        " (import \"waste_kernel\" \"wake_word_v1\" (func $word_wake (param i32 i32) (result i32)))"
        " (memory %s)"
        " (global $sp (export \"__stack_pointer\") (mut i32) (i32.const 4096))"
        " (global $tls (export \"__tls_base\") (mut i32) (i32.const 128))"
        " (global $shared (export \"shared\") (mut i32) (i32.const 0))"
        " %s"
        " (func (export \"word-handler\") (param i32)"
        "  i32.const 96 i32.const 96 i32.load i32.const 1 i32.add i32.store)"
        " (func (export \"worker\") (param $n i32) (result i32)"
        "  call $self call $started"
        "  global.get $sp i32.const 16 i32.sub global.set $sp"
        "  global.get $sp local.get $n i32.store"
        "  global.get $tls local.get $n i32.store"
        "  global.get $shared i32.const 1 i32.add global.set $shared %s"
        "  global.get $sp i32.const 16 i32.add global.set $sp)"
        " (func (export \"main\") (result i32) (local $tid i64) %s))",
        shared ? "1 2 shared" : "1", metadata, worker_body, main_body);
    uint8_t *bytes = NULL;
    size_t length = 0;
    int ok = written > 0 && (size_t)written < sizeof(wat) &&
        waste_wat_compile(wat, (size_t)written, &bytes, &length, message, sizeof(message)) == 0 &&
        native_load_module(&f->store, NULL, bytes, length, &f->engine, &f->error) == EXEC_OK;
    free(bytes);
    if (!ok) {
        fprintf(stderr, "thread fixture: %s %s\n", message, f->error.message);
        exec_free(f->engine); f->engine = NULL; destroy(f); return NULL;
    }
    if (!native_store_add(&f->store, f->engine, NULL, NULL)) {
        exec_free(f->engine); f->engine = NULL; destroy(f); return NULL;
    }
    if (exec_find_export(f->engine, "main", &f->main, &f->error) != EXEC_OK ||
        exec_find_export(f->engine, "worker", &f->worker, &f->error) != EXEC_OK ||
        native_process_capsule_select_entry(native_store_active_capsule(&f->store),
            f->engine, f->main, NULL, 0)) { destroy(f); return NULL; }
    return f;
}

static fixture *create_callback_fixture(void) {
    fixture *f = create_empty();
    if (!f) return NULL;
    static const char wat[] =
        "(module"
        " (import \"waste_kernel\" \"dlopen_v1\" (func $dlopen (param i32 i32 i32) (result i32)))"
        " (import \"waste_kernel\" \"dlclose_v1\" (func $dlclose (param i32) (result i32)))"
        " (import \"waste_kernel\" \"thread_cancel_v1\" (func $cancel (param i64) (result i32)))"
        " (memory (export \"memory\") 1 32768 shared) (memory 1)"
        " (table (export \"__indirect_function_table\") 2 funcref)"
        " (global (export \"__stack_pointer\") (mut i32) (i32.const 4096))"
        " (global (export \"__tls_base\") (mut i32) (i32.const 128))"
        " (global (export \"__tls_size\") i32 (i32.const 0))"
        " (global (export \"__tls_align\") i32 (i32.const 0))"
        " (func (export \"__wasm_init_tls\") (param i32))"
        " (data (i32.const 256) \"/usr/lib/constructor.so.wasm\")"
        " (data (i32.const 320) \"/usr/lib/yieldparent.so.wasm\")"
        " (data (i32.const 384) \"/usr/lib/otherparent.so.wasm\")"
        " (data (i32.const 448) \"/usr/lib/start-library.so.wasm\")"
        " (data (i32.const 512) \"/usr/lib/recover.so.wasm\")"
        " (data \"pin\")"
        " (func $callback (export \"callback\") (param i32) (result i32) local.get 0)"
        " (elem (i32.const 1) $callback)"
        " (elem func $callback)"
        " (func (export \"load_library\") (result i32)"
        "  i32.const 256 i32.const 28 i32.const 1 call $dlopen)"
        " (func (export \"load_dependent_library\") (result i32)"
        "  i32.const 320 i32.const 28 i32.const 257 call $dlopen)"
        " (func (export \"load_other_library\") (result i32)"
        "  i32.const 384 i32.const 28 i32.const 257 call $dlopen)"
        " (func (export \"load_start_library\") (result i32)"
        "  i32.const 448 i32.const 30 i32.const 1 call $dlopen)"
        " (func (export \"load_recovery_library\") (result i32)"
        "  i32.const 512 i32.const 24 i32.const 257 call $dlopen)"
        " (func (export \"load_path\") (param i32 i32) (result i32)"
        "  local.get 0 local.get 1 i32.const 257 call $dlopen)"
        " (func (export \"cancel_thread\") (param $tid i64) (result i32)"
        "  local.get $tid call $cancel)"
        " (func (export \"close_library\") (result i32) i32.const 1 call $dlclose)"
        " (func (export \"close_handle\") (param i32) (result i32) local.get 0 call $dlclose)"
        " (func (export \"close_dependent_library\") (result i32) i32.const 3 call $dlclose)"
        " (func (export \"finalizer\"))"
        " (func (export \"reason-finalizer\") (param i32) local.get 0 drop)"
        " (func (export \"main\") (result i32) i32.const 0)"
        " (func (export \"__errno_location\") (result i32) i32.const 144))";
    uint8_t *bytes = NULL; size_t length = 0; char message[256] = {0};
    int ok = waste_wat_compile(wat, sizeof(wat)-1, &bytes, &length, message, sizeof(message)) == 0 &&
        native_load_module(&f->store, NULL, bytes, length, &f->engine, &f->error) == EXEC_OK;
    free(bytes);
    if (!ok || !native_store_add(&f->store, f->engine, NULL, NULL)) {
        exec_free(f->engine); f->engine = NULL; destroy(f); return NULL;
    }
    if (exec_find_export(f->engine, "main", &f->main, &f->error) != EXEC_OK ||
        native_process_capsule_select_entry(native_store_active_capsule(&f->store),
            f->engine, f->main, NULL, 0)) { destroy(f); return NULL; }
    return f;
}

static fixture *create_memory(const char *main_body, const char *worker_body, int shared) {
    return create_tls_memory(main_body, worker_body, shared, NULL, 0);
}

static int mount_fixture_library(fixture *f, const char *path, const char *wat) {
    static const uint8_t dylink[] = {0,15,8,'d','y','l','i','n','k','.', '0',1,4,16,0,0,0};
    uint8_t *bytes = NULL;
    size_t size = 0;
    char message[256] = {0};
    if (waste_wat_compile(wat, strlen(wat), &bytes, &size, message, sizeof(message))) {
        free(bytes);
        return 0;
    }
    uint8_t *image = realloc(bytes, size + sizeof(dylink));
    if (!image) { free(bytes); return 0; }
    memcpy(image + size, dylink, sizeof(dylink));
    size += sizeof(dylink);
    posix_path_metadata file = {.kind = POSIX_NODE_REGULAR, .mode = 0644, .size = (int64_t)size};
    int mounted = !posix_kernel_path_add_data(f->store.kernel, path, &file, image, size);
    free(image);
    return mounted;
}

static fixture *create_constructor_fixture(void) {
    fixture *f = create_callback_fixture();
    if (!f) return NULL;
    static const struct { const char *path, *wat; } modules[] = {
        {"/usr/lib/constructor.so.wasm",
         "(module (import \"env\" \"memory\" (memory 1 32768 shared))"
         " (import \"env\" \"__indirect_function_table\" (table 2 funcref))"
         " (import \"lifecycle\" \"ctor\" (func $ctor))"
         " (import \"lifecycle\" \"dtor\" (func $dtor))"
         " (global $constructor_runs (export \"constructor_runs\") (mut i32) (i32.const 0))"
         " (global $destructor_runs (export \"destructor_runs\") (mut i32) (i32.const 0))"
         " (func $callback (param i32) (result i32) local.get 0)"
         " (elem (i32.const 1) $callback)"
         " (func (export \"__wasm_call_ctors\")"
         "  global.get $constructor_runs i32.const 1 i32.add global.set $constructor_runs"
         "  call $ctor)"
         " (func (export \"__wasm_call_dtors\")"
         "  global.get $destructor_runs i32.const 1 i32.add global.set $destructor_runs"
         "  call $dtor))"},
        {"/usr/lib/leaf.so.wasm", "(module (func (export \"leaf_marker\") (result i32) i32.const 202))"},
        {"/usr/lib/start-library.so.wasm",
         "(module (import \"lifecycle\" \"yield_ctor\" (func $wait (result i32)))"
         " (import \"lifecycle\" \"ctor\" (func $ctor))"
         " (global $runs (export \"start_runs\") (mut i32) (i32.const 0))"
         " (start $start)"
         " (func $start global.get $runs i32.const 1 i32.add global.set $runs call $wait drop)"
         " (func (export \"__wasm_call_ctors\") call $ctor))"},
        {"/usr/lib/start-bad-got.so.wasm",
         "(module (import \"lifecycle\" \"yield_ctor\" (func $wait (result i32)))"
         " (import \"env\" \"memory\" (memory 1 32768 shared))"
         " (import \"env\" \"__indirect_function_table\" (table 4 funcref))"
         " (import \"GOT.func\" \"main\" (global (mut i32)))"
         " (import \"GOT.func\" \"missing_start_provider\" (global (mut i32)))"
         " (elem (i32.const 1) $start)"
         " (data (i32.const 200) \"mutated\")"
         " (start $start) (func $start call $wait drop))"},
        {"/usr/lib/start-trap.so.wasm",
         "(module (import \"lifecycle\" \"ctor\" (func $ctor))"
         " (start $start) (func $start call $ctor unreachable))"},
        {"/usr/lib/waste/shared-v1/leafdep.so.wasm",
         "(module (func (export \"dependency_value\") (result i32) i32.const 73))"},
        {"/usr/lib/waste/shared-v1/stageleaf.so.wasm",
         "(module (import \"env\" \"memory\" (memory 1 32768 shared))"
         " (import \"env\" \"__indirect_function_table\" (table 2 funcref))"
         " (import \"lifecycle\" \"yield_ctor\" (func $wait (result i32)))"
         " (import \"lifecycle\" \"ctor\" (func $ctor))"
         " (func $marker (export \"marker\") (result i32) i32.const 73)"
         " (elem (i32.const 1) $marker) (data (i32.const 200) \"new\")"
         " (func $start call $wait drop) (start $start)"
         " (func (export \"__wasm_call_ctors\") call $ctor))"},
        {"/usr/lib/stage-failure.so.wasm",
         "(module (import \"stageleaf\" \"marker\" (func (result i32)))"
         " (import \"leafdep\" \"dependency_value\" (func (result i32)))"
         " (import \"GOT.func\" \"missing_stage_provider\" (global (mut i32))))"},
        {"/usr/lib/stage-fits.so.wasm",
         "(module (import \"stageleaf\" \"marker\" (func (result i32)))"
         " (import \"leafdep\" \"dependency_value\" (func (result i32)))"
         " (import \"GOT.func\" \"main\" (global (mut i32))))"},
        {"/usr/lib/waste/shared-v1/forwardleaf.so.wasm",
         "(module (type $sig (func (param i32) (result i32)))"
         " (import \"env\" \"memory\" (memory 1 32768 shared))"
         " (import \"env\" \"__indirect_function_table\" (table 2 funcref))"
         " (import \"env\" \"forward_fn\" (func $forward (type $sig)))"
         " (import \"GOT.func\" \"forward_fn\" (global $address (mut i32)))"
         " (import \"GOT.mem\" \"forward_data\" (global $data (mut i32)))"
         " (func (export \"forward_address\") (result i32) global.get $address)"
         " (func (export \"probe\") (result i32) i32.const 3 call $forward"
         "  i32.const 3 global.get $address call_indirect (type $sig) i32.add"
         "  global.get $data i32.load8_u i32.add))"},
        {"/usr/lib/waste/shared-v1/forwardsib.so.wasm",
         "(module (func (export \"forward_fn\") (param i32) (result i32)"
         " local.get 0 i32.const 10 i32.add))"},
        {"/usr/lib/forwardroot.so.wasm",
         "(module (import \"forwardleaf\" \"probe\" (func $probe (result i32)))"
         " (import \"forwardsib\" \"forward_fn\" (func (param i32) (result i32)))"
         " (import \"env\" \"memory\" (memory 1 32768 shared))"
         " (import \"env\" \"__memory_base\" (global $base i32))"
         " (global (export \"forward_data\") i32 (i32.const 0))"
         " (data (global.get $base) \"R\")"
         " (func (export \"run\") (result i32) call $probe))"},
        {"/usr/lib/forwardwrong.so.wasm",
         "(module (import \"forwardleaf\" \"probe\" (func (result i32)))"
         " (global (export \"forward_data\") i32 (i32.const 0))"
         " (func (export \"forward_fn\") (param i64) (result i32) i32.const 0))"},
        {"/usr/lib/waste/shared-v1/yielddep.so.wasm",
         "(module (import \"lifecycle\" \"yield_ctor\" (func $ctor (result i32)))"
         " (import \"env\" \"memory\" (memory 1 32768 shared))"
         " (import \"waste_kernel\" \"thread_testcancel_v1\" (func $testcancel (result i32)))"
         " (import \"waste_kernel\" \"thread_exit_v1\" (func $thread_exit (param i32)))"
         " (import \"lifecycle\" \"dtor\" (func $dtor))"
         " (global $constructor_runs (export \"constructor_runs\") (mut i32) (i32.const 0))"
         " (global $destructor_runs (export \"destructor_runs\") (mut i32) (i32.const 0))"
         " (global $cancel_dtor (export \"cancel_dtor\") (mut i32) (i32.const 0))"
         " (func (export \"dependency_value\") (result i32) i32.const 74)"
         " (func (export \"active_probe\") (result i32) call $ctor drop i32.const 74)"
         " (func (export \"__wasm_call_ctors\")"
         "  global.get $constructor_runs i32.const 1 i32.add global.set $constructor_runs"
         "  call $ctor if call $testcancel if i32.const -1 call $thread_exit end end)"
         " (func (export \"__wasm_call_dtors\")"
         "  global.get $destructor_runs i32.const 1 i32.add global.set $destructor_runs"
         "  call $dtor global.get $cancel_dtor"
         "  if call $testcancel if i32.const -1 call $thread_exit end end))"},
        {"/usr/lib/yieldparent.so.wasm",
         "(module (import \"leafdep\" \"dependency_value\" (func $leaf (result i32)))"
         " (import \"yielddep\" \"dependency_value\" (func $yield (result i32)))"
         " (func (export \"parent_value\") (result i32) call $leaf call $yield i32.add))"},
        {"/usr/lib/waste/shared-v1/latedtor.so.wasm",
         "(module (import \"lifecycle\" \"dtor\" (func $dtor))"
         " (import \"lifecycle\" \"yield_ctor\" (func $wait (result i32)))"
         " (import \"env\" \"memory\" (memory 1 32768 shared))"
         " (import \"waste_kernel\" \"thread_testcancel_v1\" (func $testcancel (result i32)))"
         " (import \"waste_kernel\" \"thread_exit_v1\" (func $exit (param i32)))"
         " (global $runs (export \"destructor_runs\") (mut i32) (i32.const 0))"
         " (global $cancel (export \"cancel_dtor\") (mut i32) (i32.const 0))"
         " (func (export \"dependency_value\") (result i32) i32.const 75)"
         " (func (export \"active_probe\") (result i32) call $wait drop i32.const 75)"
         " (func (export \"__wasm_call_dtors\")"
         "  global.get $runs i32.const 1 i32.add global.set $runs call $dtor"
         "  global.get $cancel if call $testcancel if i32.const -1 call $exit end end))"},
        {"/usr/lib/recover.so.wasm",
         "(module (import \"latedtor\" \"dependency_value\" (func (result i32)))"
         " (import \"yielddep\" \"dependency_value\" (func (result i32)))"
         " (import \"leafdep\" \"dependency_value\" (func (result i32))))"},
        {"/usr/lib/late-bad-hook.so.wasm",
         "(module (import \"yielddep\" \"dependency_value\" (func (result i32)))"
         " (func (export \"__wasm_call_ctors\") (param i32)))"},
        {"/usr/lib/late-bad-body.so.wasm",
         "(module (import \"yielddep\" \"dependency_value\" (func (result i32)))"
         " (func (result i32) i64.const 7))"},
        {"/usr/lib/dependent.so.wasm",
         "(module (import \"leafdep\" \"dependency_value\" (func $value (result i32)))"
         " (func (export \"dependent_value\") (result i32) call $value))"},
        {"/usr/lib/otherparent.so.wasm",
         "(module (import \"leafdep\" \"dependency_value\" (func $leaf (result i32)))"
         " (import \"yielddep\" \"dependency_value\" (func $yield (result i32)))"
         " (func (export \"other_value\") (result i32) call $leaf call $yield i32.add))"},
        {"/usr/lib/waste/shared-v1/datadep.so.wasm",
         "(module (global (export \"state\") (mut i32) (i32.const 31))"
         " (func (export \"data_provider_marker\") (result i32)"
         "  global.get 0))"},
        {"/usr/lib/dataimport.so.wasm",
         "(module (import \"datadep\" \"state\" (global $state (mut i32)))"
         " (func (export \"data_import_value\") (result i32)"
         "  global.get $state)"
         " (func (export \"data_import_increment\")"
         "  global.get $state i32.const 1 i32.add global.set $state))"},
        {"/usr/lib/waste/shared-v1/memdep.so.wasm",
         "(module (memory (export \"memory\") 1 32768 shared)"
         " (data (i32.const 512) \"BASE\")"
         " (func (export \"memory_value\") (result i32)"
         "  i32.const 512 i32.load))"},
        {"/usr/lib/memimport.so.wasm",
         "(module (import \"memdep\" \"memory\" (memory 1 32768 shared))"
         " (func (export \"memory_import_value\") (result i32)"
         "  i32.const 512 i32.load)"
         " (func (export \"memory_import_write\")"
         "  i32.const 512 i32.const 0x45564157 i32.store))"},
        {"/usr/lib/waste/shared-v1/tabledep.so.wasm",
         "(module (type $result_i32 (func (result i32)))"
         " (table (export \"table\") 1 funcref)"
         " (func $value (type $result_i32) (result i32) i32.const 73)"
         " (elem (i32.const 0) $value))"},
        {"/usr/lib/tableimport.so.wasm",
         "(module (type $result_i32 (func (result i32)))"
         " (import \"tabledep\" \"table\" (table 1 funcref))"
         " (func (export \"table_import_call\") (result i32)"
         "  i32.const 0 call_indirect (type $result_i32)))"},
        {"/usr/lib/waste/shared-v1/tagdep.so.wasm",
         "(module (tag (export \"exception_tag\") (param i32)))"},
        {"/usr/lib/tagimport.so.wasm",
         "(module (tag $exception (import \"tagdep\" \"exception_tag\")"
         " (export \"exception_tag\") (param i32))"
         " (func (export \"tag_import_marker\") (result i32) i32.const 77))"},
        {"/usr/lib/waste/shared-v1/gotdep.so.wasm",
         "(module (global (export \"got_data\") i32 (i32.const 512)))"},
        {"/usr/lib/gotimport.so.wasm",
         "(module (import \"GOT.mem\" \"got_data\" (global $got_data (mut i32)))"
         " (func (export \"got_import_data\") (result i32) global.get $got_data))"},
        {"/usr/lib/waste/shared-v1/cycle-a.so.wasm",
         "(module (import \"cycle-b\" \"cycle_b\" (func $b))"
         " (func (export \"cycle_a\")) (func (export \"call_b\") call $b))"},
        {"/usr/lib/waste/shared-v1/cycle-b.so.wasm",
         "(module (import \"cycle-a\" \"cycle_a\" (func $a))"
         " (func (export \"cycle_b\") call $a))"},
        {"/usr/lib/bad-ctor.so.wasm",
         "(module (import \"env\" \"memory\" (memory 1 32768 shared))"
         " (import \"env\" \"__indirect_function_table\" (table 2 funcref))"
         " (func $callback) (elem (i32.const 1) $callback)"
         " (func (export \"__wasm_call_ctors\") (param i32)))"},
        {"/usr/lib/missing-finalizer.so.wasm",
         "(module (import \"env\" \"__cxa_atexit\" (func (param i32 i32 i32) (result i32)))"
         " (import \"env\" \"memory\" (memory 1 32768 shared))"
         " (import \"lifecycle\" \"ctor\" (func $ctor))"
         " (func (export \"__wasm_call_ctors\") call $ctor))"},
        {"/usr/lib/global-finalizer-required.so.wasm",
         "(module (import \"libc\" \"__cxa_atexit\" (func (param i32 i32 i32) (result i32)))"
         " (global (export \"__wasm_call_dtors\") i32 (i32.const 0)))"},
        {"/usr/lib/missing-plain-finalizer.so.wasm",
         "(module (import \"libc\" \"__waste_dso_atexit\" (func (param i32 i32) (result i32)))"
         " (import \"lifecycle\" \"ctor\" (func $ctor))"
         " (func (export \"__wasm_call_ctors\") call $ctor))"},
        {"/usr/lib/parameter-finalizer.so.wasm",
         "(module (import \"env\" \"__indirect_function_table\" (table 2 funcref))"
         " (import \"lifecycle\" \"ctor\" (func $ctor))"
         " (func $callback) (elem (i32.const 1) $callback)"
         " (func (export \"__wasm_call_ctors\") call $ctor)"
         " (func (export \"__wasm_call_dtors\") (param i32)))"},
        {"/usr/lib/result-finalizer.so.wasm",
         "(module (import \"lifecycle\" \"ctor\" (func $ctor))"
         " (func (export \"__wasm_call_ctors\") call $ctor)"
         " (func (export \"__wasm_call_dtors\") (result i32) i32.const 0))"},
        {"/usr/lib/global-finalizer.so.wasm",
         "(module (import \"lifecycle\" \"ctor\" (func $ctor))"
         " (func (export \"__wasm_call_ctors\") call $ctor)"
         " (global (export \"__wasm_call_dtors\") i32 (i32.const 0)))"}
    };
    posix_path_metadata directory = {.kind = POSIX_NODE_DIRECTORY, .mode = 0755};
    int ok = posix_kernel_path_add(f->store.kernel, "/usr/lib", &directory) == 0;
    if (ok) ok = posix_kernel_path_add(f->store.kernel, "/usr/lib/waste", &directory) == 0 &&
        posix_kernel_path_add(f->store.kernel, "/usr/lib/waste/shared-v1", &directory) == 0;
    for (unsigned i = 0; ok && i < sizeof(modules) / sizeof(*modules); i++)
        ok = mount_fixture_library(f, modules[i].path, modules[i].wat);
    if (!ok) { destroy(f); return NULL; }
    f->ctor_pin_slot = 1;
    return f;
}

static int append_needed_dependency(fixture *f, const char *path, const char *dependency) {
    const char replacement[] = "/tmp/needed-dependency.wasm";
    uint8_t header[] = {0,0,8,'d','y','l','i','n','k','.','0',2,0,1,0};
    size_t length = strlen(dependency);
    if (length >= 128 - (sizeof(header) - 2)) return 0;
    header[1] = (uint8_t)(sizeof(header) - 2 + length);
    header[12] = (uint8_t)(2 + length);
    header[14] = (uint8_t)length;
    uint8_t *bytes = NULL;
    size_t size = 0;
    posix_path_metadata file;
    if (posix_kernel_path_read_snapshot(f->store.kernel, (const uint8_t *)path,
            strlen(path), NATIVE_EXEC_BYTES_MAX, &bytes, &size, &file)) return 0;
    uint8_t *image = realloc(bytes, size + sizeof(header) + length);
    if (!image) { free(bytes); return 0; }
    memcpy(image + size, header, sizeof(header));
    memcpy(image + size + sizeof(header), dependency, length);
    size += sizeof(header) + length;
    file.size = (int64_t)size;
    int mounted = !posix_kernel_path_add_data(f->store.kernel, replacement, &file, image, size) &&
        !posix_kernel_path_rename(f->store.kernel, (const uint8_t *)replacement,
                                  sizeof(replacement) - 1, (const uint8_t *)path, strlen(path));
    free(image);
    return mounted;
}

static fixture *create(const char *main_body, const char *worker_body) {
    return create_memory(main_body, worker_body, 0);
}

static waste_exec_engine *thread_tls_engine(fixture *f, int alias) {
    char wat[2048], message[256] = {0};
    int length = snprintf(wat, sizeof(wat),
        "(module (import \"env\" \"memory\" (memory 1))"
        " (import \"env\" \"__stack_pointer\" (global $sp (mut i32)))"
        " (import \"lifecycle\" \"sleep\" (func $sleep (param i64))) %s"
        " (global $shared (export \"shared\") (mut i32) (i32.const 0))"
        " (func (export \"work\") (param $n i32) (result i32)"
        "  global.get $sp i32.const 16 i32.sub global.set $sp"
        "  global.get $sp local.get $n i32.const 10 i32.add i32.store"
        "  global.get $tls local.get $n i32.store"
        "  i64.const 1000 call $sleep"
        "  global.get $shared i32.const 1 i32.add global.set $shared"
        "  global.get $sp i32.load global.get $tls i32.load i32.add"
        "  global.get $sp i32.const 16 i32.add global.set $sp))",
        alias ? "(import \"env\" \"__tls_base\" (global $tls (mut i32)))" :
                "(global $tls (export \"__tls_base\") (mut i32) (i32.const 1024))");
    uint8_t *bytes = NULL;
    size_t size = 0;
    waste_exec_engine *engine = NULL;
    exec_host_import sleep = {.module = "lifecycle", .name = "sleep", .function = host_sleep, .host_data = f};
    exec_global_import globals[] = {{"env", "__stack_pointer", f->engine->globals[0]},
                                   {"env", "__tls_base", f->engine->globals[1]}};
    exec_memory_import memory = {"env", "memory", f->engine->memory};
    exec_imports imports = {.functions = &sleep, .function_count = 1,
        .globals = globals, .global_count = 2, .memories = &memory, .memory_count = 1,
        .execution_control = &f->store.execution_control};
    if (length <= 0 || (size_t)length >= sizeof(wat) ||
        waste_wat_compile(wat, (size_t)length, &bytes, &size, message, sizeof(message)) ||
        exec_load_with_imports(bytes, size, &imports, &engine, &f->error) != EXEC_OK ||
        !native_store_add(&f->store, engine, NULL, NULL)) {
        exec_free(engine);
        engine = NULL;
    }
    free(bytes);
    return engine;
}

static exec_status drive(fixture *f) {
    if (!f->calls++)
        return native_process_driver_invoke(f->driver, &f->store, f->engine,
            f->main, NULL, 0, &f->result, &f->result_count, &f->error);
    native_driver_selection *selection = &f->driver->selection;
    return native_process_driver_invoke(f->driver, &f->store, selection->engine,
        selection->func_idx, selection->args, selection->arg_count,
        &f->result, &f->result_count, &f->error);
}

static waste_exec_engine *late_engine(void) {
    static const char wat[] = "(module (func (export \"late\") (result i32) i32.const 23))";
    uint8_t *bytes = NULL;
    size_t length = 0;
    char message[256] = {0};
    exec_error error = {0};
    waste_exec_engine *engine = NULL;
    if (waste_wat_compile(wat, sizeof(wat) - 1, &bytes, &length, message, sizeof(message)) == 0)
        (void)exec_load(bytes, length, &engine, &error);
    free(bytes);
    return engine;
}

static int register_replacement(fixture *f) {
    static const char wat[] =
        "(module"
        " (memory 2)"
        " (global (export \"__stack_pointer\") (mut i32) (i32.const 32768))"
        " (global (export \"__tls_base\") (mut i32) (i32.const 1024))"
        " (global $caller (export \"caller\") (mut i64) (i64.const 0))"
        " (func (export \"_start\") i64.const 73 global.set $caller))";
    uint8_t *bytes = NULL;
    size_t length = 0;
    char message[256] = {0};
    int status = waste_wat_compile(wat, sizeof(wat) - 1, &bytes, &length,
        message, sizeof(message));
    if (!status) status = native_store_register_executable(&f->store,
        "/bin/replacement", bytes, length, 0755, 1, "_start");
    if (status) fprintf(stderr, "replacement fixture: %d %s\n", status, message);
    free(bytes);
    return !status;
}

static native_process_image *prepare_replacement(fixture *f) {
    native_exec_request request = {.active = 1, .pid = 1};
    native_process_image *image = NULL;
    snprintf(request.path, sizeof(request.path), "%s", "/bin/replacement");
    if (native_store_prepare_process_exec(&f->store, &request) ||
        native_store_instantiate_executable(&f->store, &request, &image, &f->error) != EXEC_OK)
        native_store_abort_process_exec(&f->store);
    return image;
}

/* Active segments, relocator writes and table entries deliberately touch
 * imported process objects, so a failed preflight must discard a complete
 * private graph rather than just remove the last module registration. */
static int mount_namespace_images(fixture *f, int missing_entry) {
    static const char library[] =
        "(module"
        " (import \"env\" \"memory\" (memory 1))"
        " (import \"env\" \"__indirect_function_table\" (table 6 funcref))"
        " (import \"env\" \"__stack_pointer\" (global $sp (mut i32)))"
        " (import \"lifecycle\" \"ctor\" (func $ctor))"
        " (global $state (export \"state\") (mut i32) (i32.const 23))"
        " (data (i32.const 96) \"fresh\")"
        " (func $read (export \"read\") (result i32) i32.const 96 i32.load)"
        " (elem (i32.const 5) $read)"
        " (func (export \"__wasm_apply_data_relocs\")"
        "   i32.const 96 i32.const 42 i32.store i32.const 77 global.set $state)"
        " (func (export \"__wasm_call_ctors\") call $ctor"
        "   i32.const 96 i32.const 91 i32.store))";
    static const uint8_t dylink[] = {
        0, 15, 8, 'd', 'y', 'l', 'i', 'n', 'k', '.', '0', 1, 4, 16, 0, 8, 0
    };
    char root[2048];
    snprintf(root, sizeof(root),
        "(module (import \"libprobe\" \"read\" (func $read (result i32)))"
        " (import \"env\" \"memory\" (memory 1))"
        " (import \"env\" \"__indirect_function_table\" (table 6 funcref))"
        " (import \"env\" \"__stack_pointer\" (global $sp (mut i32)))"
        " (export \"__stack_pointer\" (global $sp))"
        " (func (export \"%s\") call $read drop)"
        " (func (export \"worker\") (param i32) (result i32) local.get 0 call $read i32.add))",
        missing_entry ? "absent" : "_start");
    const char *texts[] = {library, root};
    const char *paths[] = {"/usr/lib/libprobe.so.wasm", "/bin/replacement"};
    posix_path_metadata directory = {.kind = POSIX_NODE_DIRECTORY, .mode = 0755};
    if (posix_kernel_path_add(f->store.kernel, "/usr/lib", &directory)) return 0;
    for (unsigned i = 0; i < 2; i++) {
        uint8_t *bytes = NULL;
        size_t length = 0;
        char message[256] = {0};
        if (waste_wat_compile(texts[i], strlen(texts[i]), &bytes, &length,
                message, sizeof(message))) return 0;
        if (!i) {
            uint8_t *grown = realloc(bytes, length + sizeof(dylink));
            if (!grown) { free(bytes); return 0; }
            bytes = grown;
            memcpy(bytes + length, dylink, sizeof(dylink));
            length += sizeof(dylink);
        }
        posix_path_metadata metadata = {.kind = POSIX_NODE_REGULAR, .mode = i ? 0755 : 0644,
            .size = (int64_t)length};
        int status = posix_kernel_path_add_data(f->store.kernel, paths[i], &metadata, bytes, length);
        free(bytes);
        if (status) return 0;
    }
    return 1;
}

static exec_status prepare_namespace(fixture *f, native_process_image **image) {
    native_exec_request request = {.active = 1, .pid = native_store_getpid(&f->store)};
    snprintf(request.path, sizeof(request.path), "%s", "/bin/replacement");
    if (native_store_prepare_process_exec(&f->store, &request)) return EXEC_ERROR_TRAP;
    return native_store_instantiate_replacement(&f->store, &request, image, &f->error);
}

static int mount_main_tls_images(fixture *f, const char *initializer) {
    const char *directories[] = {"/bin", "/usr", "/usr/lib", "/usr/lib/waste", "/usr/lib/waste/shared-v1"};
    posix_path_metadata directory = {.kind = POSIX_NODE_DIRECTORY, .mode = 0755};
    for (unsigned i = 0; i < sizeof(directories) / sizeof(*directories); i++)
        if (posix_kernel_path_add(f->store.kernel, directories[i], &directory)) return 0;
    static const char library[] =
        "(module (import \"env\" \"memory\" (memory 1 65536 shared))"
        " (import \"env\" \"__stack_pointer\" (global $sp (mut i32)))"
        " (import \"lifecycle\" \"ctor\" (func $ctor))"
        " (global $tls (export \"__tls_base\") (mut i32) (i32.const 0))"
        " (global (export \"__tls_size\") i32 (i32.const 4))"
        " (global (export \"__tls_align\") i32 (i32.const 4))"
        " (func (export \"__wasm_init_tls\") (param $base i32)"
        "   local.get $base global.set $tls local.get $base i32.const 23 i32.store)"
        " (func (export \"observe\") (result i32) global.get $tls i32.load)"
        " (func (export \"__wasm_call_ctors\")"
        "   global.get $tls i32.load i32.const 23 i32.ne if unreachable end"
        "   i32.const 100 i32.load i32.const 5 i32.ne if unreachable end"
        "   i32.const 100 i32.const 6 i32.store call $ctor))";
    char root[4096];
    int length = snprintf(root, sizeof(root),
        "(module (import \"libmaintls\" \"observe\" (func $observe (result i32)))"
        " (import \"env\" \"thread_probe_ctor\" (func $ctor))"
        " (import \"env\" \"memory\" (memory 1 65536 shared))"
        " (global $sp (export \"__stack_pointer\") (mut i32) (i32.const 4096))"
        " (global $tls (export \"__tls_base\") (mut i32) (i32.const 0))"
        " (global (export \"__tls_size\") i32 (i32.const 4))"
        " (global (export \"__tls_align\") i32 (i32.const 64))"
        " (func (export \"__wasm_init_tls\") (param $base i32) (local $spin i32) %s)"
        " (func $phase (param $before i32)"
        "   global.get $tls i32.load i32.const 17 i32.ne if unreachable end"
        "   i32.const 100 i32.load local.get $before i32.ne if unreachable end"
        "   i32.const 100 local.get $before i32.const 1 i32.add i32.store)"
        " (func (export \"__waste_startup\") (param i32) i32.const 0 call $phase)"
        " (func (export \"__wasm_apply_data_relocs\") i32.const 1 call $phase)"
        " (func (export \"waste_allocator_init\") (param i32) (result i32)"
        "   i32.const 2 call $phase call $ctor i32.const 1)"
        " (func (export \"waste_environ_set\") (param i32) i32.const 3 call $phase call $ctor)"
        " (func (export \"waste_stdio_init\") (param i32) (result i32)"
        "   i32.const 4 call $phase call $ctor i32.const 1)"
        " (func (export \"_start\")"
        "   global.get $tls i32.load i32.const 17 i32.ne if unreachable end"
        "   call $observe i32.const 23 i32.ne if unreachable end"
        "   i32.const 100 i32.load i32.const 6 i32.ne if unreachable end call $ctor))",
        initializer);
    if (length < 0 || (size_t)length >= sizeof(root)) return 0;
    const char *texts[] = {library, root};
    const char *paths[] = {"/usr/lib/waste/shared-v1/libmaintls.so.wasm", "/bin/replacement"};
    static const uint8_t dylink[] = {0, 15, 8, 'd', 'y', 'l', 'i', 'n', 'k', '.', '0', 1, 4, 16, 0, 0, 0};
    for (unsigned i = 0; i < 2; i++) {
        uint8_t *bytes = NULL;
        size_t size = 0;
        char message[256] = {0};
        if (waste_wat_compile(texts[i], strlen(texts[i]), &bytes, &size, message, sizeof(message))) {
            fprintf(stderr, "main TLS fixture: %s\n", message);
            free(bytes); return 0;
        }
        if (!i) {
            uint8_t *next = realloc(bytes, size + sizeof(dylink));
            if (!next) { free(bytes); return 0; }
            bytes = next;
            memcpy(bytes + size, dylink, sizeof(dylink));
            size += sizeof(dylink);
        }
        posix_path_metadata metadata = {.kind = POSIX_NODE_REGULAR, .mode = i ? 0755 : 0644,
            .size = (int64_t)size};
        int status = posix_kernel_path_add_data(f->store.kernel, paths[i], &metadata, bytes, size);
        free(bytes);
        if (status) return 0;
    }
    return 1;
}

#endif
