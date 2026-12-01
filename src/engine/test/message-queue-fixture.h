#ifndef WASTE_TEST_MESSAGE_QUEUE_FIXTURE_H
#define WASTE_TEST_MESSAGE_QUEUE_FIXTURE_H

static exec_status mqueue_call(fixture *f, uint32_t operation, uint32_t descriptor,
        uint32_t buffer, uint32_t length, uint32_t priority, uint32_t extra, uint32_t timeout) {
    native_host_binding binding = {0};
    if (!guest_posix_host_resolver("waste_kernel", "mqueue_v1", &f->store, &binding))
        return exec_fail(&f->error, EXEC_ERROR_UNSUPPORTED, "missing POSIX message queue binding");
    wasm_value args[] = {i32_value(operation), i32_value(descriptor), i32_value(buffer),
        i32_value(length), i32_value(priority), i32_value(extra), i32_value(timeout)};
    f->result_count = 0; memset(&f->error, 0, sizeof(f->error));
    return binding.function(&f->store, args, 7, &f->result, &f->result_count, &f->error,
        native_store_active_capsule(&f->store)->engine);
}

static exec_status message_call(fixture *f, uint32_t operation, int id, uint32_t buffer,
                               uint32_t length, int64_t selector, int flags) {
    native_host_binding binding = {0};
    if (!guest_posix_host_resolver("waste_kernel", "message_v1", &f->store, &binding))
        return exec_fail(&f->error, EXEC_ERROR_UNSUPPORTED, "missing message queue binding");
    wasm_value args[] = {i32_value(operation), i32_value((uint32_t)id), i32_value(buffer),
        i32_value(length), i64_value((uint64_t)selector), i32_value((uint32_t)flags)};
    f->result_count = 0; memset(&f->error, 0, sizeof(f->error));
    return binding.function(&f->store, args, 6, &f->result, &f->result_count, &f->error,
        native_store_active_capsule(&f->store)->engine);
}
#endif
