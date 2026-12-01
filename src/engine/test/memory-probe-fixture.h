#ifndef WASTE_TEST_MEMORY_PROBE_FIXTURE_H
#define WASTE_TEST_MEMORY_PROBE_FIXTURE_H

#include "thread-fixture.h"

static int memory_probe(fixture *f, uint32_t source, uint32_t output) {
    native_host_binding binding = {0};
    wasm_value args[2] = {{.type = WASM_VALTYPE_I32, .i32 = (int32_t)source},
        {.type = WASM_VALTYPE_I32, .i32 = (int32_t)output}}, result = {0};
    int count = 0;
    check(guest_posix_host_resolver("waste_kernel", "probe_read32_v1", &f->store, &binding) &&
          binding.scalar_signature && binding.scalar_signature->param_count == 2 &&
          binding.scalar_signature->result_count == 1 && binding.control == EXEC_HOST_CONTROL_MUTATION_SAFE,
          "checked reads expose the strict two-pointer nonblocking mutation-safe ABI");
    check(binding.function(&f->store, args, 2, &result, &count, &f->error, f->engine) == EXEC_OK && count == 1,
          "checked reads return ordinary status instead of a memory trap");
    return result.i32;
}

static void probe_bytes(fixture *f, uint32_t address, const uint8_t *expected, size_t length) {
    uint8_t bytes[8] = {0};
    check(length <= sizeof(bytes) &&
          exec_memory_read(f->engine->memory, address, bytes, length, &f->error) == EXEC_OK &&
          !memcmp(bytes, expected, length), "checked-read destination retains the expected complete bytes");
}

#endif
