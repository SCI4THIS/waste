#ifndef WASTE_TEST_LATE_TLS_FIXTURE_H
#define WASTE_TEST_LATE_TLS_FIXTURE_H

#include "thread-fixture.h"

static const char late_tls_path[] = "/usr/lib/late-tls.so.wasm";

static fixture *create_late_tls_fixture(const char *initializer) {
    fixture *f = create_tls_memory("i32.const 0", "local.get $n", 1,
        "local.get $base global.set $tls local.get $base i32.const 17 i32.store", 4);
    if (!f) return NULL;
    int ready = !native_store_prepare_main_tls(&f->store) &&
        native_store_step_thread_tls(&f->store, &f->error) == EXEC_OK;
    if (!ready) { destroy(f); return NULL; }
    native_store_finish_main_tls(&f->store);
    native_process_capsule *capsule = native_store_active_capsule(&f->store);
    wasm_value argument = {.type = WASM_VALTYPE_I32, .i32 = 1};
    uint64_t peer = 0;
    int status = native_store_create_thread_auto(&f->store, f->worker, &argument, 1, 8192, 256, &peer);
    peer = capsule->initial_thread.creating_tid;
    ready = status == NATIVE_THREAD_CREATE_PENDING && !native_store_select_thread(&f->store, peer) &&
        native_store_step_thread_tls(&f->store, &f->error) == EXEC_OK &&
        native_store_finish_thread_tls(&f->store, EXEC_OK) == 1 &&
        !native_store_select_thread(&f->store, 1) &&
        !native_store_create_thread_auto(&f->store, f->worker, &argument, 1, 8192, 256, &peer);
    if (!ready) { destroy(f); return NULL; }
    char wat[4096];
    snprintf(wat, sizeof(wat),
        "(module (import \"env\" \"memory\" (memory 1 2 shared))"
        " (import \"env\" \"__stack_pointer\" (global (mut i32)))"
        " (global $tls (export \"__tls_base\") (mut i32) (i32.const 0))"
        " (global (export \"__tls_size\") i32 (i32.const 4))"
        " (global (export \"__tls_align\") i32 (i32.const 4))"
        " (global $ctors (export \"ctors\") (mut i32) (i32.const 0))"
        " (func (export \"__wasm_init_tls\") (param $base i32) %s)"
        " (func (export \"__wasm_call_ctors\")"
        "  (if (i32.ne (i32.load (global.get $tls)) (i32.const 41)) (then unreachable))"
        "  (global.set $ctors (i32.add (global.get $ctors) (i32.const 1))))"
        " (func (export \"read\") (result i32) (i32.load (global.get $tls)))"
        " (func (export \"write\") (param i32) (i32.store (global.get $tls) (local.get 0))))",
        initializer);
    posix_path_metadata directory = {.kind = POSIX_NODE_DIRECTORY, .mode = 0755};
    if (posix_kernel_path_add(f->store.kernel, "/usr/lib", &directory) ||
        posix_kernel_path_add(f->store.kernel, "/usr/lib/waste", &directory) ||
        posix_kernel_path_add(f->store.kernel, "/usr/lib/waste/shared-v1", &directory) ||
        !mount_fixture_library(f, late_tls_path, wat) ||
        !mount_fixture_library(f, "/usr/lib/waste/shared-v1/late-tls.so.wasm", wat)) {
        destroy(f); return NULL;
    }
    return f;
}

#define LATE_TLS_INITIALIZER "local.get $base global.set $tls local.get $base i32.const 41 i32.store"

#endif
