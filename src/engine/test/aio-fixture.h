#ifndef WASTE_TEST_AIO_FIXTURE_H
#define WASTE_TEST_AIO_FIXTURE_H
static exec_status aio_call(fixture *f, uint32_t operation, uint32_t a, uint32_t b, uint32_t c, uint32_t d) {
    native_host_binding binding = {0};
    if (!guest_posix_host_resolver("waste_kernel", "aio_v1", &f->store, &binding))
        return exec_fail(&f->error, EXEC_ERROR_UNSUPPORTED, "missing asynchronous I/O binding");
    wasm_value args[] = {i32_value(operation), i32_value(a), i32_value(b), i32_value(c), i32_value(d)};
    f->result_count = 0; memset(&f->error, 0, sizeof(f->error));
    return binding.function(&f->store, args, 5, &f->result, &f->result_count, &f->error,
        native_store_active_capsule(&f->store)->engine);
}
static int aio_control(fixture *f, uint32_t key, int fd, uint32_t buffer, uint32_t count) {
    uint8_t wire[WASTE_AIO_CB_BYTES] = {0};
    uint32_t words[] = {(uint32_t)fd, 0, buffer, count};
    for (unsigned i = 0; i < 4; i++) for (unsigned j = 0; j < 4; j++) wire[i * 4 + j] = (uint8_t)(words[i] >> (j * 8));
    wire[40] = 1; /* SIGEV_NONE */
    return exec_memory_write(f->engine->memory, key, wire, sizeof(wire), &f->error) == EXEC_OK;
}
#endif
