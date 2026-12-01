#ifndef WASTE_TEST_IO_RESULT_FIXTURE_H
#define WASTE_TEST_IO_RESULT_FIXTURE_H
#include "../../vfs/usr/include/waste/abi/io.h"

static exec_status io_result_call(fixture *f, uint32_t operation, int fd,
        uint32_t buffer, uint32_t length, int64_t offset, int whence, uint32_t receipt) {
    native_host_binding binding = {0};
    if (!guest_posix_host_resolver("waste_kernel", "io_result_v1", &f->store, &binding))
        return exec_fail(&f->error, EXEC_ERROR_UNSUPPORTED, "missing I/O-result binding");
    wasm_value args[7] = {i32_value(operation), i32_value((uint32_t)fd), i32_value(buffer),
        i32_value(length), i64_value((uint64_t)offset), i32_value((uint32_t)whence), i32_value(receipt)};
    f->result_count = 0;
    memset(&f->error, 0, sizeof(f->error));
    return binding.function(&f->store, args, 7, &f->result, &f->result_count, &f->error,
        native_store_active_capsule(&f->store)->engine);
}
static int io_result_zero(fixture *f, uint32_t address) {
    uint8_t zero[WASTE_IO_RESULT_BYTES] = {0};
    return exec_memory_write(native_store_active_capsule(&f->store)->engine->memory,
                              address, zero, sizeof(zero), &f->error) == EXEC_OK;
}
static uint64_t io_result_word(fixture *f, uint32_t address, unsigned offset, unsigned width) {
    uint8_t bytes[8] = {0};
    if (exec_memory_read(native_store_active_capsule(&f->store)->engine->memory,
            (uint64_t)address + offset, bytes, width, &f->error) != EXEC_OK) return UINT64_MAX;
    return load_le(bytes, 0, width);
}
static int io_result_file(fixture *f) {
    const uint8_t path[] = "/tmp/io-receipt";
    int fd = posix_kernel_open(f->store.kernel, path, sizeof(path) - 1, POSIX_O_CREAT | POSIX_O_RDWR, 0600);
    int64_t position = -1;
    return fd >= 0 && posix_kernel_write(f->store.kernel, fd, "abcd", 4) == 4 &&
        !posix_kernel_seek(f->store.kernel, fd, 0, 0, INT64_MAX, &position) ? fd : -1;
}
#endif
