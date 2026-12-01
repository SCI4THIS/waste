#ifndef WASTE_TEST_SPAWN_FIXTURE_H
#define WASTE_TEST_SPAWN_FIXTURE_H

#include "../thread-fixture.h"
#include "../../../vfs/usr/include/waste/abi/spawn.h"

static void spawn_word(fixture *f, uint32_t address, uint32_t value) {
    uint8_t bytes[4];
    for (unsigned i = 0; i < 4; i++) bytes[i] = value >> (8 * i);
    check(exec_memory_write(f->engine->memory, address, bytes, sizeof(bytes), &f->error) == EXEC_OK,
          "write a bounded spawn protocol word");
}

static fixture *create_spawn_fixture(void) {
    fixture *f = create_empty();
    if (!f) return NULL;
    static const char wat[] =
        "(module (import \"waste_kernel\" \"spawn_v1\""
        " (func $spawn (param i32 i32 i32) (result i32)))"
        " (memory 1)"
        " (global (export \"__stack_pointer\") (mut i32) (i32.const 32768))"
        " (global (export \"__tls_base\") (mut i32) (i32.const 128))"
        " (data (i32.const 640) \"/bin/replacement\\00\")"
        " (data (i32.const 1024) \"first\\00\")"
        " (data (i32.const 1088) \"A=B\\00\")"
        " (data (i32.const 1152) \"/dev/null\\00\")"
        " (func (export \"main\") (result i32)"
        "  i32.const 256 i32.const 80 i32.const 512 call $spawn))";
    uint8_t *bytes = NULL; size_t size = 0; char message[256] = {0};
    int ok = !waste_wat_compile(wat, sizeof(wat) - 1, &bytes, &size, message, sizeof(message)) &&
        native_load_module(&f->store, NULL, bytes, size, &f->engine, &f->error) == EXEC_OK;
    free(bytes);
    if (!ok || !native_store_add(&f->store, f->engine, NULL, NULL)) {
        exec_free(f->engine); f->engine = NULL; destroy(f); return NULL;
    }
    if (exec_find_export(f->engine, "main", &f->main, &f->error) != EXEC_OK ||
        native_process_capsule_select_entry(native_store_active_capsule(&f->store),
            f->engine, f->main, NULL, 0)) { destroy(f); return NULL; }
    native_store_active_capsule(&f->store)->is_application = 1;
    uint32_t words[20] = {WASTE_SPAWN_VERSION, 0, 640, 768, 800, 896, 1};
    for (unsigned i = 0; i < 20; i++) spawn_word(f, 256 + 4 * i, words[i]);
    spawn_word(f, 512, 999); spawn_word(f, 768, 1024); spawn_word(f, 800, 1088);
    spawn_word(f, 896, WASTE_SPAWN_OPEN); spawn_word(f, 900, 3); spawn_word(f, 916, 1152);
    return f;
}

static exec_status spawn_import(fixture *f, uint32_t size, uint32_t output, int *result) {
    native_host_binding binding = {0};
    wasm_value args[3] = {{.type = WASM_VALTYPE_I32, .i32 = 256},
        {.type = WASM_VALTYPE_I32, .i32 = (int32_t)size},
        {.type = WASM_VALTYPE_I32, .i32 = (int32_t)output}}, value = {0};
    int count = 0;
    if (!guest_posix_host_resolver("waste_kernel", "spawn_v1", &f->store, &binding))
        return EXEC_ERROR_NOT_FOUND;
    exec_status status = binding.function(&f->store, args, 3, &value, &count, &f->error, f->engine);
    *result = status == EXEC_OK && count == 1 ? value.i32 : INT32_MIN;
    return status;
}

static uint32_t spawn_output(fixture *f) {
    uint8_t bytes[4] = {0};
    check(exec_memory_read(f->engine->memory, 512, bytes, sizeof(bytes), &f->error) == EXEC_OK,
          "read the parent's spawn output");
    return (uint32_t)bytes[0] | (uint32_t)bytes[1] << 8 | (uint32_t)bytes[2] << 16 | (uint32_t)bytes[3] << 24;
}

#endif
