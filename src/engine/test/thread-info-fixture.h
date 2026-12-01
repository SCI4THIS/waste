#ifndef WASTE_TEST_THREAD_INFO_FIXTURE_H
#define WASTE_TEST_THREAD_INFO_FIXTURE_H

#include "thread-fixture.h"
#include "../../vfs/usr/include/waste/abi/thread.h"

static fixture *create_thread_info_fixture(void) {
    fixture *f = create_tls_memory("i32.const 0", "local.get $n", 1, "", 4);
    if (!f) return NULL;
    native_store_active_capsule(&f->store)->is_application = 1;
    if (native_store_prepare_main_tls(&f->store)) { destroy(f); return NULL; }
    native_store_finish_main_tls(&f->store);
    return f;
}

static int thread_info_import(fixture *f, uint64_t tid, uint32_t output, uint32_t bytes) {
    native_host_binding binding = {0};
    wasm_value args[] = {{.type = WASM_VALTYPE_I64, .i64 = (int64_t)tid},
        {.type = WASM_VALTYPE_I32, .i32 = (int32_t)output},
        {.type = WASM_VALTYPE_I32, .i32 = (int32_t)bytes}}, result = {0};
    int count = 0;
    check(guest_posix_host_resolver("waste_kernel", "thread_info_v1", &f->store, &binding) &&
          binding.scalar_signature && binding.scalar_signature->param_count == 3 &&
          binding.scalar_signature->params[0] == WASM_VALTYPE_I64 &&
          binding.scalar_signature->params[1] == WASM_VALTYPE_I32 &&
          binding.scalar_signature->params[2] == WASM_VALTYPE_I32 &&
          binding.scalar_signature->result_count == 1 && binding.control == EXEC_HOST_CONTROL_MUTATION_SAFE,
          "thread metadata exposes the typed full-width nonblocking ABI");
    check(binding.function(&f->store, args, 3, &result, &count, &f->error, f->engine) == EXEC_OK && count == 1,
          "thread metadata returns ordinary status rather than trapping");
    return result.i32;
}

static uint32_t thread_info_word(fixture *f, uint32_t address, unsigned index) {
    uint8_t bytes[4] = {0};
    check(exec_memory_read(f->engine->memory, address + index * 4, bytes, 4, &f->error) == EXEC_OK,
          "read a complete metadata wire word");
    return (uint32_t)bytes[0] | (uint32_t)bytes[1] << 8 | (uint32_t)bytes[2] << 16 | (uint32_t)bytes[3] << 24;
}

#endif
