#include "thread-fixture.h"
#include "instantiate.h"
#include "tls-context-fixtures.h"
#include "java-runtime/scalar-fixture.h"
#include "java-runtime/spawn-fixture.h"
#include "memory-probe-fixture.h"
#include "thread-info-fixture.h"
#include "late-tls-fixture.h"
#include "io-result-fixture.h"
#include "message-queue-fixture.h"
#include "aio-fixture.h"

static void test_asynchronous_io(void) {
    fixture *f = create("i32.const 0", "local.get $n");
    check(f != NULL, "create AIO ownership and ABI fixture");
    if (!f) return;
    posix_kernel *kernel = f->store.kernel;
    int descriptors[2];
    native_host_binding binding = {0};
    check(guest_posix_host_resolver("waste_kernel", "aio_v1", &f->store, &binding) && binding.scalar_signature &&
        binding.scalar_signature->param_count == 5 && binding.control == EXEC_HOST_CONTROL_NONE,
        "AIO has a fixed scalar signature and cannot enter a libc mutation scope");
    uint8_t keys[8] = {64}, interval[POSIX_TIMESPEC_BYTES] = {0}; interval[8] = 100;
    check(!posix_kernel_pipe(kernel, descriptors) && aio_control(f, 64, descriptors[0], 1024, 4) &&
        exec_memory_write(f->engine->memory, 512, keys, sizeof(keys), &f->error) == EXEC_OK &&
        exec_memory_write(f->engine->memory, 768, interval, sizeof(interval), &f->error) == EXEC_OK &&
        aio_call(f, WASTE_AIO_READ, 64, 0, 0, 0) == EXEC_OK && !f->result.i32,
        "submit a real empty-pipe request through a bounded control block");
    check(aio_call(f, WASTE_AIO_SUSPEND, 512, 2, 768, 0) == EXEC_YIELD &&
        posix_kernel_thread(kernel)->wait.aio_count == 1 && posix_kernel_wait_poll(kernel) == POSIX_WAIT_BLOCKED,
        "AIO suspension owns copied request references and an original deadline");
    posix_kernel *child = posix_kernel_clone(kernel);
    check(child && !posix_kernel_wait_active(child) && !posix_kernel_thread(child)->wait.aio_count &&
        posix_kernel_aio_error(child, 64) == -POSIX_EINVAL && posix_kernel_aio_error(kernel, 64) == POSIX_EINPROGRESS,
        "fork inherits neither requests nor wait references and leaves the parent pending");
    if (!child) { destroy(f); return; }
    f->now += 50;
    check(aio_call(f, WASTE_AIO_SUSPEND, UINT32_MAX, UINT32_MAX, UINT32_MAX, 0) == EXEC_YIELD &&
        posix_kernel_thread(kernel)->wait.deadline_ns == 100,
        "suspend retries never reread a changed selection or restart its relative deadline");
    f->now = 100;
    check(posix_kernel_wait_poll(kernel) == POSIX_WAIT_TIMEOUT &&
        aio_call(f, WASTE_AIO_SUSPEND, 512, 2, 768, 0) == EXEC_OK && f->result.i32 == -POSIX_EAGAIN &&
        !posix_kernel_wait_active(kernel) && posix_kernel_aio_error(kernel, 64) == POSIX_EINPROGRESS,
        "timeout retires only suspend references, leaving the I/O request pending");
    check(aio_call(f, WASTE_AIO_SUSPEND, 512, 2, 0, 0) == EXEC_YIELD &&
        posix_kernel_write(child, descriptors[1], "abcd", 4) == 4,
        "enroll a fresh waiter and satisfy the pipe request");
    guest_posix_aio_pump(kernel, f->engine->memory);
    check(posix_kernel_wait_poll(kernel) == POSIX_WAIT_READY && posix_kernel_aio_error(kernel, 64) == 0 &&
        io_result_word(f, 1024, 0, 4) == UINT32_C(0x64636261),
        "the asynchronous pump publishes bytes before completion without retiring its wait");
    native_thread_execution *thread = native_process_capsule_thread(native_store_active_capsule(&f->store));
    thread->cancel_pending = thread->cancel_enabled = thread->cancel_waiting = 1;
    check(aio_call(f, WASTE_AIO_SUSPEND, 512, 2, 0, 0) == EXEC_OK && f->result.i32 == -POSIX_ECANCELED &&
        !posix_kernel_wait_active(kernel) && posix_kernel_aio_return(kernel, 64) == 4,
        "cancellation wins a suspend/completion race but does not discard the completed I/O result");
    thread->cancel_pending = thread->cancel_waiting = 0;
    check(aio_call(f, WASTE_AIO_READ, 64, 0, 0, 0) == EXEC_OK && !f->result.i32 &&
        aio_call(f, WASTE_AIO_SUSPEND, 512, 2, 0, 0) == EXEC_YIELD &&
        posix_kernel_write(child, descriptors[1], "old!", 4) == 4,
        "enroll an old request before another thread collects it");
    guest_posix_aio_pump(kernel, f->engine->memory);
    check(posix_kernel_aio_return(kernel, 64) == 4 &&
        aio_call(f, WASTE_AIO_READ, 64, 0, 0, 0) == EXEC_OK && !f->result.i32 &&
        aio_call(f, WASTE_AIO_SUSPEND, 512, 2, 0, 0) == EXEC_OK && !f->result.i32 &&
        posix_kernel_aio_error(kernel, 64) == POSIX_EINPROGRESS,
        "control-block reuse cannot replace a completed request pinned by an old waiter");
    check(posix_kernel_aio_cancel(kernel, descriptors[0], 64) == WASTE_AIO_CANCELED &&
        posix_kernel_aio_return(kernel, 64) == -POSIX_ECANCELED,
        "a reused control block has an independent cancel/return lifetime");
    posix_kernel_destroy(child);
    check(aio_control(f, 64, descriptors[1], 1024, 4) &&
        exec_memory_write(f->engine->memory, 1024, "copy", 4, &f->error) == EXEC_OK &&
        aio_call(f, WASTE_AIO_WRITE, 64, 0, 0, 0) == EXEC_OK && !f->result.i32 &&
        exec_memory_write(f->engine->memory, 1024, "edit", 4, &f->error) == EXEC_OK,
        "write admission captures the original guest payload");
    guest_posix_aio_pump(kernel, f->engine->memory);
    uint8_t observed[4];
    check(posix_kernel_aio_return(kernel, 64) == 4 && posix_kernel_read(kernel, descriptors[0], observed, 4) == 4 &&
        !memcmp(observed, "copy", 4), "asynchronous write never borrows a mutable guest buffer");
    uint8_t full[POSIX_PIPE_CAPACITY] = {0};
    check(posix_kernel_write(kernel, descriptors[1], full, sizeof(full)) == (int)sizeof(full) &&
        aio_call(f, WASTE_AIO_WRITE, 64, 0, 0, 0) == EXEC_OK && !f->result.i32 &&
        !posix_kernel_close(kernel, descriptors[1]) && kernel->fds[descriptors[0]].ofd->pipe->writers == 1,
        "a pending write retains its real pipe endpoint after descriptor close");
    posix_kernel_aio_clear(kernel);
    check(!kernel->fds[descriptors[0]].ofd->pipe->writers &&
        posix_kernel_aio_error(kernel, 64) == -POSIX_EINVAL,
        "process/exec discard releases pending endpoint interests without performing I/O");
    destroy(f);
}

static void test_posix_message_queues(void) {
    fixture *f = create("i32.const 0", "local.get $n");
    check(f != NULL, "create named queue ABI fixture");
    if (!f) return;
    posix_kernel *kernel = f->store.kernel;
    posix_mqueue_attr attr = {.maxmsg = 1, .msgsize = 8};
    int descriptor = posix_kernel_mq_open(kernel, "/probe", POSIX_O_CREAT | POSIX_O_RDWR, 0600, &attr);
    posix_kernel *peer = posix_kernel_clone(kernel);
    check(descriptor >= 0 && peer != NULL, "fork retains queue open descriptions");
    if (descriptor < 0 || !peer) { posix_kernel_destroy(peer); destroy(f); return; }
    uint8_t initial = 'b', replacement = 'c', byte = 0;
    uint32_t priority = 0;
    check(!posix_kernel_mq_send(peer, descriptor, (const uint8_t *)"a", 1, 1, NULL) &&
        exec_memory_write(f->engine->memory, 64, &initial, 1, &f->error) == EXEC_OK &&
        mqueue_call(f, WASTE_MQ_SEND, descriptor, 64, 1, 7, 0, 0) == EXEC_YIELD &&
        posix_kernel_wait_poll(kernel) == POSIX_WAIT_BLOCKED,
        "full queue enrolls an owned priority/payload and a pinned open description");
    posix_kernel *during_wait = posix_kernel_clone(kernel);
    check(during_wait && !posix_kernel_thread(during_wait)->wait.mqueue_description &&
        !posix_kernel_thread(during_wait)->wait.mqueue_pending && posix_kernel_wait_active(kernel),
        "a fork never duplicates its caller's queue wait or pending payload ownership");
    posix_kernel_destroy(during_wait);
    check(exec_memory_write(f->engine->memory, 64, &replacement, 1, &f->error) == EXEC_OK &&
        posix_kernel_mq_receive(peer, descriptor, &byte, 8, &priority, NULL) == 1 && byte == 'a' &&
        posix_kernel_wait_poll(kernel) == POSIX_WAIT_READY &&
        mqueue_call(f, WASTE_MQ_SEND, descriptor, UINT32_MAX, 1, 7, 0, 0) == EXEC_OK && !f->result.i32 &&
        posix_kernel_mq_receive(peer, descriptor, &byte, 8, &priority, NULL) == 1 && byte == 'b' && priority == 7,
        "resumed send never rereads its changed/unmapped guest buffer or loses its original priority");
    check(mqueue_call(f, WASTE_MQ_RECEIVE, descriptor, 128, 8, 0, 256, 0) == EXEC_YIELD &&
        !posix_kernel_mq_send(peer, descriptor, (const uint8_t *)"z", 1, 3, NULL),
        "enroll a receiver and make it ready before a competing cancellation");
    native_thread_execution *thread = native_process_capsule_thread(native_store_active_capsule(&f->store));
    thread->cancel_pending = thread->cancel_enabled = thread->cancel_waiting = 1;
    check(mqueue_call(f, WASTE_MQ_RECEIVE, descriptor, 128, 8, 0, 256, 0) == EXEC_OK &&
        f->result.i32 == -POSIX_ECANCELED && !posix_kernel_wait_active(kernel) &&
        posix_kernel_mq_receive(peer, descriptor, &byte, 8, &priority, NULL) == 1 && byte == 'z',
        "enabled cancellation after receiver wake wins without consuming the message");
    thread->cancel_pending = thread->cancel_waiting = 0;
    check(!posix_kernel_mq_send(peer, descriptor, (const uint8_t *)"a", 1, 1, NULL) &&
        mqueue_call(f, WASTE_MQ_SEND, descriptor, 64, 1, 2, 0, 0) == EXEC_YIELD &&
        posix_kernel_mq_receive(peer, descriptor, &byte, 8, NULL, NULL) == 1,
        "make a copied blocked send ready for a cancellation race");
    thread->cancel_pending = thread->cancel_waiting = 1;
    check(mqueue_call(f, WASTE_MQ_SEND, descriptor, 64, 1, 2, 0, 0) == EXEC_OK &&
        f->result.i32 == -POSIX_ECANCELED && !posix_kernel_thread(kernel)->wait.mqueue_pending &&
        !posix_kernel_mq_getsetattr(peer, descriptor, NULL, &attr) && !attr.curmsgs,
        "cancellation wins the send wake race and releases its copied payload");
    thread->cancel_pending = thread->cancel_waiting = 0;
    check(mqueue_call(f, WASTE_MQ_RECEIVE, descriptor, 128, 8, 0, 0, 0) == EXEC_YIELD &&
        !posix_kernel_mq_close(kernel, descriptor) &&
        posix_kernel_mq_open(kernel, "/replacement", POSIX_O_CREAT | POSIX_O_RDWR, 0600, &attr) == descriptor &&
        posix_kernel_wait_poll(kernel) == POSIX_WAIT_READY &&
        mqueue_call(f, WASTE_MQ_RECEIVE, descriptor, 128, 8, 0, 0, 0) == EXEC_OK && f->result.i32 == -POSIX_EBADF,
        "descriptor close/reuse cannot satisfy a parked call on the old open description");
    check(!posix_kernel_mq_unlink(kernel, "/probe") &&
        !posix_kernel_mq_send(peer, descriptor, (const uint8_t *)"u", 1, 4, NULL) &&
        posix_kernel_mq_receive(peer, descriptor, &byte, 8, &priority, NULL) == 1 && byte == 'u',
        "unlink removes only the name and preserves another process's existing open description");
    check(!posix_kernel_mq_send(kernel, descriptor, (const uint8_t *)"p", 1, 5, NULL) &&
        mqueue_call(f, WASTE_MQ_RECEIVE, descriptor, 128, 8, 0, UINT32_MAX - 1, 0) == EXEC_OK &&
        f->result.i32 == -POSIX_EFAULT && !posix_kernel_mq_getsetattr(kernel, descriptor, NULL, &attr) && attr.curmsgs == 1,
        "invalid priority output cannot consume the selected message or write payload output");
    check(mqueue_call(f, WASTE_MQ_RECEIVE, descriptor, 128, 8, 0, 256, 0) == EXEC_OK && f->result.i32 == 1 &&
        io_result_word(f, 128, 0, 1) == 'p' && io_result_word(f, 256, 0, 4) == 5,
        "valid retry delivers original payload and priority");
    uint64_t deadline = f->now + 100;
    check(posix_kernel_mq_receive_peek(kernel, descriptor, 8, &deadline) == -POSIX_EAGAIN &&
        posix_kernel_wait_poll(kernel) == POSIX_WAIT_BLOCKED, "timed queue admission retains its original deadline");
    f->now = deadline;
    check(posix_kernel_wait_poll(kernel) == POSIX_WAIT_TIMEOUT &&
        posix_kernel_mq_receive_peek(kernel, descriptor, 8, NULL) == -POSIX_ETIMEDOUT &&
        !posix_kernel_wait_active(kernel), "timeout wakes once and cannot be restarted by a retry without a timeout argument");
    posix_kernel_close_on_exec(kernel);
    check(posix_kernel_mq_getsetattr(kernel, descriptor, NULL, &attr) == -POSIX_EBADF &&
        !posix_kernel_mq_getsetattr(peer, descriptor, NULL, &attr),
        "exec closes the caller's queue descriptors while leaving fork peers live");
    posix_kernel_destroy(peer); destroy(f);
}

static void test_message_queues(void) {
    fixture *f = create("i32.const 0", "local.get $n");
    check(f != NULL, "create System V queue ABI fixture");
    if (!f) return;
    posix_kernel *kernel = f->store.kernel;
    native_host_binding binding = {0};
    check(guest_posix_host_resolver("waste_kernel", "message_v1", &f->store, &binding) &&
          binding.scalar_signature && binding.scalar_signature->param_count == 6 &&
          binding.scalar_signature->params[4] == WASM_VALTYPE_I64 &&
          binding.scalar_signature->result_count == 1 && binding.control == EXEC_HOST_CONTROL_NONE,
          "message ABI has a strict wide selector signature and cannot enter libc mutation scopes");
    check(message_call(f, WASTE_MESSAGE_GET, 123, 1, 0, 0, WASTE_IPC_CREAT | 0600) == EXEC_OK &&
          f->result.i32 == -POSIX_EINVAL, "reserved queue-create arguments reject before namespace publication");
    int id = posix_kernel_msgget(kernel, 123, WASTE_IPC_CREAT | 0600);
    posix_message_info info;
    check(id > 0 && !posix_kernel_msgctl(kernel, id, WASTE_IPC_STAT, &info), "create a real named queue");
    info.capacity = 1;
    check(!posix_kernel_msgctl(kernel, id, WASTE_IPC_SET, &info), "bound message capacity before contention");
    check(message_call(f, WASTE_MESSAGE_CONTROL, id, 256, WASTE_MESSAGE_INFO_BYTES - 1, 0, WASTE_IPC_STAT) == EXEC_OK &&
          f->result.i32 == -POSIX_EINVAL &&
          message_call(f, WASTE_MESSAGE_RECEIVE, id, 128, 1, INT64_MAX, WASTE_IPC_NOWAIT) == EXEC_OK &&
          f->result.i32 == -POSIX_EINVAL && !posix_kernel_wait_active(kernel),
          "wrong status layout and out-of-range wasm32 selectors fail without enrolling a wait");
    check(message_call(f, WASTE_MESSAGE_CONTROL, id, 256, WASTE_MESSAGE_INFO_BYTES, 0, WASTE_IPC_STAT) == EXEC_OK &&
          !f->result.i32 && io_result_word(f, 256, 0, 4) == 123 && io_result_word(f, 256, 60, 4) == 1 &&
          !io_result_word(f, 256, 24, 8) && !io_result_word(f, 256, 80, 8),
          "message status uses the explicit little-endian layout and zeroes reserved output bytes");
    posix_kernel *peer = posix_kernel_clone(kernel);
    check(peer && posix_kernel_msgget(peer, 123, 0) == id, "fork shares queue names and identity");
    if (!peer) { destroy(f); return; }
    uint8_t original[] = {7, 0, 0, 0, 'b'}, changed[] = {9, 0, 0, 0, 'c'}, byte = 0;
    int32_t type = 0;
    check(!posix_kernel_msgsnd(kernel, id, (const uint8_t *)"a", 1, 4, 0) &&
          exec_memory_write(f->engine->memory, 64, original, sizeof(original), &f->error) == EXEC_OK,
          "prepare a full queue and caller-owned send buffer");
    check(message_call(f, WASTE_MESSAGE_SEND, id, 64, 1, 0, 0) == EXEC_YIELD &&
          f->error.yield_reason == EXEC_YIELD_SELECT && posix_kernel_thread(kernel)->wait.message_pending &&
          posix_kernel_wait_poll(kernel) == POSIX_WAIT_BLOCKED,
          "a blocked send enrolls an owned payload and copied queue interest");
    posix_kernel *during_wait = posix_kernel_clone(kernel);
    check(during_wait && !posix_kernel_wait_active(during_wait) &&
          !posix_kernel_thread(during_wait)->wait.message_pending &&
          !posix_kernel_thread(during_wait)->wait.message_queue && posix_kernel_wait_active(kernel),
          "fork during a copied send preserves the parent owner and gives the child no peer wait/payload reference");
    posix_kernel_destroy(during_wait);
    check(exec_memory_write(f->engine->memory, 64, changed, sizeof(changed), &f->error) == EXEC_OK &&
          posix_kernel_msgrcv(peer, id, &byte, 1, 0, 0, &type) == 1 && byte == 'a' &&
          posix_kernel_wait_poll(kernel) == POSIX_WAIT_READY,
          "a distinct fork peer creates space while the original caller buffer changes");
    check(message_call(f, WASTE_MESSAGE_SEND, id, UINT32_MAX, 1, 0, 0) == EXEC_OK && !f->result.i32 &&
          !posix_kernel_wait_active(kernel) && !posix_kernel_thread(kernel)->wait.message_pending &&
          posix_kernel_msgrcv(peer, id, &byte, 1, 0, 0, &type) == 1 && byte == 'b' && type == 7,
          "send retry uses only its copied original type/data and retires its wait exactly once");
    check(message_call(f, WASTE_MESSAGE_RECEIVE, id, 128, 1, 0, 0) == EXEC_YIELD &&
          posix_kernel_thread(kernel)->wait.message_queue && posix_kernel_wait_poll(kernel) == POSIX_WAIT_BLOCKED,
          "an empty receiver enrolls a queue identity without borrowed guest memory");
    check(!posix_kernel_msgsnd(peer, id, (const uint8_t *)"z", 1, 8, 0) &&
          posix_kernel_wait_poll(kernel) == POSIX_WAIT_READY, "a peer wakes the registered receiver");
    native_thread_execution *thread = native_process_capsule_thread(native_store_active_capsule(&f->store));
    thread->cancel_pending = thread->cancel_enabled = thread->cancel_waiting = 1;
    check(message_call(f, WASTE_MESSAGE_RECEIVE, id, 128, 1, 0, 0) == EXEC_OK &&
          f->result.i32 == -POSIX_ECANCELED && !posix_kernel_wait_active(kernel) &&
          posix_kernel_msgrcv(peer, id, &byte, 1, 0, 0, &type) == 1 && byte == 'z',
          "cancellation after wake retires the receiver without consuming its message");
    thread->cancel_pending = thread->cancel_waiting = 0;
    check(!posix_kernel_msgsnd(peer, id, (const uint8_t *)"q", 1, 4, 0) &&
          message_call(f, WASTE_MESSAGE_SEND, id, 64, 1, 0, 0) == EXEC_YIELD,
          "register a copied send before cancellation races with available space");
    thread->cancel_pending = thread->cancel_waiting = 1;
    check(posix_kernel_msgrcv(peer, id, &byte, 1, 0, 0, &type) == 1 &&
          message_call(f, WASTE_MESSAGE_SEND, id, 64, 1, 0, 0) == EXEC_OK &&
          f->result.i32 == -POSIX_ECANCELED && !posix_kernel_wait_active(kernel) &&
          !posix_kernel_thread(kernel)->wait.message_pending &&
          posix_kernel_msgrcv(peer, id, &byte, 1, 0, WASTE_IPC_NOWAIT, &type) == -POSIX_ENOMSG,
          "cancellation wins a send wake race without publishing or leaking the copied payload");
    thread->cancel_pending = thread->cancel_waiting = 0;
    check(message_call(f, WASTE_MESSAGE_RECEIVE, id, 128, 1, 0, 0) == EXEC_YIELD &&
          !posix_kernel_msgctl(peer, id, WASTE_IPC_RMID, NULL) &&
          posix_kernel_wait_poll(kernel) == POSIX_WAIT_READY &&
          message_call(f, WASTE_MESSAGE_RECEIVE, id, 128, 1, 0, 0) == EXEC_OK && f->result.i32 == -POSIX_EIDRM &&
          !posix_kernel_wait_active(kernel), "removed queues wake enrolled receivers with EIDRM and release the old identity");
    int next = posix_kernel_msgget(peer, 123, WASTE_IPC_CREAT | 0600);
    check(next > id && posix_kernel_msgctl(kernel, id, WASTE_IPC_STAT, &info) == -POSIX_EINVAL,
          "recreated queue names never make stale queue IDs valid");
    check(!posix_kernel_msgsnd(peer, next, (const uint8_t *)"f", 1, 4, 0) &&
          message_call(f, WASTE_MESSAGE_RECEIVE, next, UINT32_MAX - 1, 16, 0, 0) == EXEC_OK &&
          f->result.i32 == -POSIX_EFAULT && !posix_kernel_msgctl(peer, next, WASTE_IPC_STAT, &info) && info.count == 1,
          "invalid output storage cannot consume a queued message");
    check(exec_memory_set_protection(f->engine->memory, 0, 1, 1, &f->error) == EXEC_OK &&
          message_call(f, WASTE_MESSAGE_RECEIVE, next, 128, 16, 0, 0) == EXEC_OK && f->result.i32 == -POSIX_EFAULT &&
          !posix_kernel_msgctl(peer, next, WASTE_IPC_STAT, &info) && info.count == 1,
          "read-only output is rejected before consuming message bytes");
    check(exec_memory_set_protection(f->engine->memory, 0, 1, 3, &f->error) == EXEC_OK &&
          message_call(f, WASTE_MESSAGE_RECEIVE, next, 128, 16, 0, 0) == EXEC_OK && f->result.i32 == 1 &&
          io_result_word(f, 128, 0, 4) == 4 && io_result_word(f, 128, 4, 1) == 'f',
          "a valid retry copies the original type and bytes in the explicit guest ABI");
    posix_kernel *isolated = posix_kernel_create(0);
    check(isolated && posix_kernel_msgget(isolated, 123, 0) == -POSIX_ENOENT,
          "an independent sandbox cannot see another sandbox's IPC namespace");
    posix_kernel_destroy(isolated);
    check(!posix_kernel_msgctl(peer, next, WASTE_IPC_RMID, NULL), "retire the last shared test queue");
    check(!posix_kernel_set_credentials(kernel, 1000, 2000), "select an unprivileged queue owner");
    id = posix_kernel_msgget(kernel, 456, WASTE_IPC_CREAT | 0600);
    check(id > 0 && !posix_kernel_msgctl(kernel, id, WASTE_IPC_STAT, &info) &&
          info.uid == 1000 && info.gid == 2000 && info.cuid == 1000 && info.cgid == 2000,
          "queue ownership captures the creating process's effective credentials");
    check(message_call(f, WASTE_MESSAGE_RECEIVE, id, 128, 1, 0, 0) == EXEC_YIELD,
          "enroll an unprivileged receiver before a permission change");
    info.mode = 0;
    check(!posix_kernel_msgctl(peer, id, WASTE_IPC_SET, &info) &&
          posix_kernel_wait_poll(kernel) == POSIX_WAIT_READY &&
          message_call(f, WASTE_MESSAGE_RECEIVE, id, 128, 1, 0, 0) == EXEC_OK &&
          f->result.i32 == -POSIX_EACCES && !posix_kernel_wait_active(kernel),
          "a permission change wakes a blocked receiver and releases its private queue pin");
    check(!posix_kernel_set_credentials(kernel, 3000, 4000) &&
          posix_kernel_msgctl(kernel, id, WASTE_IPC_RMID, NULL) == -POSIX_EPERM &&
          posix_kernel_msgctl(kernel, id, WASTE_IPC_STAT, &info) == -POSIX_EACCES &&
          posix_kernel_msgsnd(kernel, id, (const uint8_t *)"x", 1, 1, WASTE_IPC_NOWAIT) == -POSIX_EACCES,
          "unrelated credentials cannot remove, inspect or send to an inaccessible queue");
    check(!posix_kernel_msgctl(peer, id, WASTE_IPC_STAT, &info) && info.cuid == 1000 && !info.count,
          "privileged inspection retains original creator identity and unchanged content");
    info.uid = UINT32_MAX; info.mode = 0666;
    check(posix_kernel_msgctl(peer, id, WASTE_IPC_SET, &info) == -POSIX_EINVAL &&
          !posix_kernel_msgctl(peer, id, WASTE_IPC_STAT, &info) && !info.mode && info.uid == 1000,
          "invalid credential changes fail atomically without changing permission bits");
    check(!posix_kernel_msgctl(peer, id, WASTE_IPC_RMID, NULL), "remove the credential fixture queue");
    posix_kernel_destroy(peer); destroy(f);
}

static void test_io_results(void) {
    fixture *f = create("i32.const 0", "local.get $n");
    check(f != NULL, "prepare versioned I/O receipt fixture");
    if (!f) return;
    int fd = io_result_file(f);
    uint32_t receipt = 512, buffer = 1024;
    check(fd >= 0 && io_result_zero(f, receipt), "prepare descriptor data and empty completion receipt");
    if (fd < 0) { destroy(f); return; }
    native_host_binding binding = {0};
    check(guest_posix_host_resolver("waste_kernel", "io_result_v1", &f->store, &binding) &&
          binding.scalar_signature && binding.scalar_signature->param_count == 7 &&
          binding.scalar_signature->params[4] == WASM_VALTYPE_I64 &&
          binding.control == EXEC_HOST_CONTROL_NONE,
          "I/O receipt has a typed offset and cannot run in a mutation scope");
    check(io_result_call(f, WASTE_IO_READ, fd, buffer, 2, 0, 0, receipt) == EXEC_OK && !f->result.i32 &&
          io_result_word(f, receipt, 0, 8) == 2 && io_result_word(f, receipt, 8, 4) == 1 &&
          io_result_word(f, buffer, 0, 2) == UINT32_C(0x6261),
          "read publishes transferred bytes and the completion receipt together");
    int64_t position = -1;
    check(io_result_call(f, WASTE_IO_READ, fd, buffer, 1, 0, 0, receipt) == EXEC_OK &&
          f->result.i32 == -POSIX_EINVAL &&
          !posix_kernel_seek(f->store.kernel, fd, 0, 1, INT64_MAX, &position) && position == 2,
          "reusing a completed receipt rejects without consuming more input");
    const uint32_t invalid[][4] = {{0, buffer, 1, receipt}, {4, buffer, 1, receipt},
        {WASTE_IO_READ, receipt + 8, 1, receipt}, {WASTE_IO_WRITE, receipt - 1, 2, receipt},
        {WASTE_IO_READ, buffer, UINT32_MAX, receipt}, {WASTE_IO_READ, buffer, 1, receipt + 1},
        {WASTE_IO_READ, buffer, 1, 0}, {WASTE_IO_SEEK, buffer, 1, receipt}};
    for (unsigned i = 0; i < sizeof(invalid) / sizeof(*invalid); i++) {
        io_result_zero(f, receipt);
        check(io_result_call(f, invalid[i][0], fd, invalid[i][1], invalid[i][2], 0, 0, invalid[i][3]) == EXEC_OK &&
              f->result.i32 == -POSIX_EINVAL && io_result_word(f, receipt, 8, 4) == 0 &&
              !posix_kernel_seek(f->store.kernel, fd, 0, 1, INT64_MAX, &position) && position == 2,
              "invalid I/O receipt arguments preserve descriptor and completion state");
    }
    io_result_zero(f, receipt);
    check(io_result_call(f, WASTE_IO_READ, fd, buffer, 1, 1, 0, receipt) == EXEC_OK && f->result.i32 == -POSIX_EINVAL,
          "read rejects a nonzero unused offset");
    uint8_t byte = 1;
    exec_memory_write(f->engine->memory, receipt + 12, &byte, 1, &f->error);
    check(io_result_call(f, WASTE_IO_READ, fd, buffer, 1, 0, 0, receipt) == EXEC_OK && f->result.i32 == -POSIX_EINVAL,
          "reserved receipt storage must be empty before admission");
    io_result_zero(f, receipt);
    check(io_result_call(f, WASTE_IO_READ, fd, buffer, 1, 0, 0, UINT32_C(0xfffffff8)) == EXEC_ERROR_TRAP &&
          !posix_kernel_seek(f->store.kernel, fd, 0, 1, INT64_MAX, &position) && position == 2,
          "out-of-range receipt fails before a descriptor effect");
    check(exec_memory_set_protection(f->engine->memory, 0, 1, EXEC_MEMORY_PROT_READ, &f->error) == EXEC_OK &&
          io_result_call(f, WASTE_IO_SEEK, fd, 0, 0, 0, 0, receipt) == EXEC_ERROR_TRAP &&
          !posix_kernel_seek(f->store.kernel, fd, 0, 1, INT64_MAX, &position) && position == 2,
          "read-only completion storage fails before seeking");
    check(exec_memory_set_protection(f->engine->memory, 0, 1, 3, &f->error) == EXEC_OK,
          "restore writable receipt storage after refusal");
    io_result_zero(f, receipt);
    check(io_result_call(f, WASTE_IO_SEEK, fd, 0, 0, INT64_MAX, 0, receipt) == EXEC_OK &&
          !f->result.i32 && io_result_word(f, receipt, 0, 8) == INT64_MAX &&
          io_result_word(f, receipt, 8, 4) == 1,
          "seek receipt preserves a full-width position");
    io_result_zero(f, receipt);
    check(io_result_call(f, WASTE_IO_SEEK, fd, 0, 0, 1, 1, receipt) == EXEC_OK &&
          !f->result.i32 && (int64_t)io_result_word(f, receipt, 0, 8) == -POSIX_EOVERFLOW,
          "failed seek publishes errno without changing its cursor");
    io_result_zero(f, receipt);
    check(io_result_call(f, WASTE_IO_WRITE, -1, buffer, 1, 0, 0, receipt) == EXEC_OK &&
          !f->result.i32 && (int64_t)io_result_word(f, receipt, 0, 8) == -POSIX_EBADF &&
          io_result_word(f, receipt, 8, 4) == 1,
          "write failure publishes a recoverable completed error");
    io_result_zero(f, receipt);
    int pipefd[2] = {-1, -1};
    check(!posix_kernel_pipe(f->store.kernel, pipefd), "create a real descriptor wait for I/O receipt");
    check(io_result_call(f, WASTE_IO_READ, pipefd[0], buffer, 1, 0, 0, receipt) == EXEC_YIELD &&
          f->error.yield_reason == EXEC_YIELD_READ && posix_kernel_thread(f->store.kernel)->wait.active &&
          !io_result_word(f, receipt, 8, 4),
          "blocked read retains its kernel wait and leaves the receipt uncompleted");
    check(posix_kernel_write(f->store.kernel, pipefd[1], "z", 1) == 1 &&
          io_result_call(f, WASTE_IO_READ, pipefd[0], buffer, 1, 0, 0, receipt) == EXEC_OK && !f->result.i32 &&
          io_result_word(f, receipt, 0, 8) == 1 && io_result_word(f, buffer, 0, 1) == 'z',
          "the resumed read consumes input once and publishes its receipt");
    destroy(f);
}

static void test_file_mapping_reclamation(void) {
    for (int mode = 0; mode < 3; mode++) {
        fixture *f = create("i32.const 0", "local.get $n");
        check(f != NULL, "prepare mapped-file reclamation fixture");
        if (!f) return;
        waste_resource_budget budget = {.memory_limit = 1, .file_limit = 2 * EXEC_PAGE_SIZE};
        f->store.execution_control.resources = &budget;
        f->store.kernel->resources = &budget;
        const uint8_t path[] = "/tmp/file-reclaim";
        int fd = posix_kernel_open(f->store.kernel, path, sizeof(path) - 1,
            POSIX_O_CREAT | POSIX_O_RDWR, 0600);
        native_host_binding map = {0}, unmap = {0};
        int ready = fd >= 0 && !posix_kernel_ftruncate(f->store.kernel, fd, EXEC_PAGE_SIZE) &&
            guest_posix_host_resolver("env", "mmap", &f->store, &map) &&
            guest_posix_host_resolver("env", "munmap", &f->store, &unmap);
        check(ready, "resolve production mapping imports for budgeted inode");
        if (!ready) { destroy(f); continue; }
        wasm_value args[6] = {{.type=WASM_VALTYPE_I32,.i32=(int32_t)UINT32_C(0x90000000)},
            {.type=WASM_VALTYPE_I32,.i32=EXEC_PAGE_SIZE}, {.type=WASM_VALTYPE_I32,.i32=3},
            {.type=WASM_VALTYPE_I32,.i32=1}, {.type=WASM_VALTYPE_I32,.i32=fd},
            {.type=WASM_VALTYPE_I64,.i64=0}}, result={0};
        int count=0;
        int mapped = map.function(&f->store,args,6,&result,&count,&f->error,f->engine)==EXEC_OK &&
            count==1 && (uint32_t)result.i32==UINT32_C(0x90000000);
        check(mapped && budget.memory_pages==1 && budget.file_bytes==EXEC_PAGE_SIZE,
              "shared map charges one page and one inode payload");
        if (!mapped) { destroy(f); continue; }
        uint8_t byte=77;
        check(exec_memory_write(f->engine->memory,(uint32_t)result.i32,&byte,1,&f->error)==EXEC_OK,
              "dirty backing before its last mapping retires");
        if (mode!=2) check(!posix_kernel_close(f->store.kernel,fd) &&
            !posix_kernel_path_unlink(f->store.kernel,path,sizeof(path)-1,0),
            "close and unlink while the mapping owns the inode");
        int child=0;
        if (mode==1) {
            /* Isolate the backing-page budget from fork's separate prepared
             * thread/stack admission; the shared page retains its own charge. */
            f->store.execution_control.resources=NULL;
            int fork_status=native_store_fork_process(&f->store,&child);
            f->store.execution_control.resources=&budget;
            check(!fork_status,"fork retains a peer mapping before parent unmap");
        }
        check(unmap.function(&f->store,args,2,&result,&count,&f->error,f->engine)==EXEC_OK &&
              count==1 && !result.i32,
              "public unmap retires the parent's file mapping");
        if (mode==1 && child>0) {
            check(budget.memory_pages==1 && budget.file_bytes==EXEC_PAGE_SIZE,
                  "peer mapping keeps the unlinked inode and page charged");
            int status=-1;
            check(!native_store_set_active_process(&f->store,child) &&
                  !native_store_exit_process(&f->store,0) &&
                  !native_store_set_active_process(&f->store,1) &&
                  native_store_wait_process(&f->store,child,0,&status)==child && !status,
                  "reap the last peer mapping owner");
        }
        check(!budget.memory_pages && budget.file_bytes==(mode==2 ? EXEC_PAGE_SIZE : 0),
              "last unmap returns backing and deleted-file charges before store teardown");
        if (mode==2) {
            byte=0;
            check(posix_kernel_pread(f->store.kernel,fd,&byte,1,0)==1 && byte==77 &&
                  !posix_kernel_close(f->store.kernel,fd) &&
                  !posix_kernel_path_unlink(f->store.kernel,path,sizeof(path)-1,0) && !budget.file_bytes,
                  "linked inode preserves mapped writes after resident backing retires");
        }
        destroy(f);
        check(!budget.memory_pages && !budget.file_bytes,"final reclamation fixture has no charges");
    }
}

static void test_file_mapping_faults(void) {
    fixture *f = create("i32.const 0", "local.get $n");
    check(f != NULL, "prepare mapped-file EOF fault fixture");
    if (!f) return;
    native_process_capsule *capsule = native_store_active_capsule(&f->store);
    exec_memory *memory = f->engine->memory;
    uint64_t base = UINT64_C(0x90000000), address = 0;
    const uint8_t path[] = "/tmp/file-eof";
    int fd = posix_kernel_open(f->store.kernel, path, sizeof(path) - 1,
        POSIX_O_CREAT | POSIX_O_RDWR, 0600);
    posix_file_object *file = NULL;
    int writable = 0;
    int ready = fd >= 0 && !posix_kernel_ftruncate(f->store.kernel, fd, EXEC_PAGE_SIZE + 8) &&
        !native_process_capsule_mmap_range(capsule, base, 3 * EXEC_PAGE_SIZE, 3, 0, &address) &&
        !posix_kernel_file_retain(f->store.kernel, fd, &file, &writable);
    check(ready, "prepare mapping beyond the current file size");
    if (!ready) { posix_kernel_file_release(file); destroy(f); return; }
    if (native_process_capsule_record_file_mapping(capsule, base, 3 * EXEC_PAGE_SIZE, file, 0, 0, writable)) {
        check(0, "record file-backed range"); posix_kernel_file_release(file); destroy(f); return;
    }
    uint8_t byte = 99;
    check(exec_memory_read(memory, base + EXEC_PAGE_SIZE + 8, &byte, 1, &f->error) == EXEC_OK && !byte &&
          exec_memory_read(memory, base + 2 * EXEC_PAGE_SIZE - 1, &byte, 1, &f->error) == EXEC_OK && !byte,
          "partial EOF page stays accessible beyond the last file byte");
    uint8_t output[4] = {91, 92, 93, 94}, saved[4];
    memcpy(saved, output, sizeof(saved));
    memset(&f->error, 0, sizeof(f->error));
    uint64_t crossing = base + 2 * EXEC_PAGE_SIZE - 2;
    check(exec_memory_read(memory, crossing, output, sizeof(output), &f->error) == EXEC_ERROR_TRAP &&
          !memcmp(output, saved, sizeof(saved)) && f->error.signal == POSIX_SIGBUS &&
          f->error.memory_fault == EXEC_MEMORY_FAULT_FILE_TRUNCATED &&
          f->error.memory_fault_address == crossing && f->error.memory_fault_length == 4 &&
          f->error.memory_fault_access == EXEC_MEMORY_PROT_READ,
          "cross-page EOF read retains destination and structured SIGBUS metadata");
    check(exec_memory_write(memory, crossing, saved, 2, &f->error) == EXEC_OK,
          "initialize the accessible end of the partial page");
    const uint8_t replacement[4] = {11, 12, 13, 14};
    memset(&f->error, 0, sizeof(f->error));
    check(exec_memory_write(memory, crossing, replacement, 4, &f->error) == EXEC_ERROR_TRAP &&
          f->error.signal == POSIX_SIGBUS && f->error.memory_fault_access == EXEC_MEMORY_PROT_WRITE &&
          exec_memory_read(memory, crossing, output, 2, NULL) == EXEC_OK && !memcmp(output, saved, 2),
          "cross-page EOF write preserves the valid prefix on failure");
    check(!posix_kernel_ftruncate(f->store.kernel, fd, 2) &&
          exec_memory_read(memory, base, &byte, 1, NULL) == EXEC_OK &&
          exec_memory_read(memory, base + EXEC_PAGE_SIZE, &byte, 1, &f->error) == EXEC_ERROR_TRAP &&
          f->error.signal == POSIX_SIGBUS,
          "truncate keeps the prefix readable and faults only whole pages past EOF");
    posix_file_object_retain(file);
    int recorded = native_process_capsule_mmap_range(capsule, base + 4 * EXEC_PAGE_SIZE,
        EXEC_PAGE_SIZE, 3, 0, &address) == 0 &&
        native_process_capsule_record_file_mapping(capsule, address, 1, file,
            2 * EXEC_PAGE_SIZE, 0, writable) == 0;
    check(recorded, "record one-byte request at a nonzero file offset beyond EOF");
    if (!recorded) posix_kernel_file_release(file);
    if (recorded) check(capsule->file_mappings[1].length == EXEC_PAGE_SIZE &&
          exec_memory_read(memory, address + EXEC_PAGE_SIZE - 1, &byte, 1, &f->error) == EXEC_ERROR_TRAP &&
          f->error.signal == POSIX_SIGBUS,
          "file access validation covers the entire rounded mapping page");
    check(!posix_kernel_ftruncate(f->store.kernel, fd, 0) &&
          exec_memory_read(memory, base, &byte, 1, &f->error) == EXEC_ERROR_TRAP &&
          f->error.signal == POSIX_SIGBUS,
          "an empty inode has no accessible file page");
    check(!posix_kernel_ftruncate(f->store.kernel, fd, 3 * EXEC_PAGE_SIZE) &&
          exec_memory_read(memory, base + 2 * EXEC_PAGE_SIZE, &byte, 1, NULL) == EXEC_OK,
          "growth permits access to pages that were wholly beyond EOF");
    check(!posix_kernel_ftruncate(f->store.kernel, fd, EXEC_PAGE_SIZE) &&
          exec_memory_read(memory, base + EXEC_PAGE_SIZE - 1, &byte, 1, NULL) == EXEC_OK &&
          exec_memory_read(memory, base + EXEC_PAGE_SIZE, &byte, 1, &f->error) == EXEC_ERROR_TRAP &&
          f->error.signal == POSIX_SIGBUS,
          "page-aligned EOF has no extra accessible partial page");
    destroy(f);
}

static void test_thread_info(void) {
    fixture *f = create_thread_info_fixture();
    check(f != NULL, "prepare real initial stack/TLS metadata");
    if (!f) return;
    native_process_capsule *capsule = native_store_active_capsule(&f->store);
    native_thread_storage *main_storage = capsule->initial_thread.storage;
    native_thread_info info = {0};
    check(!native_store_get_thread_info(&f->store, 0, &info) && info.tid == 1 &&
          info.flags == (WASTE_THREAD_INFO_CURRENT | WASTE_THREAD_INFO_INITIAL) &&
          info.stack_low == main_storage->stack_low && info.stack_high == main_storage->stack_high &&
          info.guard_low + info.guard_bytes == info.stack_low && info.stack_high <= main_storage->tls[0].base,
          "main metadata describes the owned C stack separately from its guard and TLS");
    capsule->thread_stack_global->value.i32 -= 32;
    check(!native_store_get_thread_info(&f->store, 1, &info) && info.stack_pointer == info.stack_high - 32,
          "current pointer is sampled from the live compiler global rather than its cached value");
    f->store.kernel->next_tid = UINT64_C(0x100000002);
    uint64_t tid = 0;
    wasm_value arg = {.type = WASM_VALTYPE_I32, .i32 = 7}, result = {.type = WASM_VALTYPE_I32};
    native_thread_storage *peer_storage = NULL;
    native_thread_tls_layout layout = {4, 4};
    check(!native_store_prepare_thread_storage(&f->store, EXEC_PAGE_SIZE + 1, 1, &layout, 1, &peer_storage),
          "prepare a separate peer stack and TLS arena");
    native_thread_tls_binding binding = {f->engine, peer_storage ? peer_storage->tls[0].base : 0};
    check(peer_storage && !native_store_create_thread_with_storage(&f->store, f->worker, &arg, 1,
              peer_storage, &binding, 1, &tid) && tid == UINT64_C(0x100000002),
          "create an owned peer with a thread identity beyond wasm32");
    check(!native_store_get_thread_info(&f->store, tid, &info) && !info.flags &&
          info.tid == tid && info.stack_high - info.stack_low == 2 * EXEC_PAGE_SIZE &&
          info.guard_bytes == EXEC_PAGE_SIZE && info.stack_pointer == info.stack_high &&
          info.stack_high <= main_storage->first_page * EXEC_PAGE_SIZE,
          "peer metadata retains full identity and page-rounded disjoint stack bounds");
    check(!thread_info_import(f, tid, 256, WASTE_THREAD_INFO_BYTES) &&
          thread_info_word(f, 256, 0) == WASTE_THREAD_INFO_VERSION &&
          thread_info_word(f, 256, 1) == 0 && thread_info_word(f, 256, 2) == 2 &&
          thread_info_word(f, 256, 3) == 1 && thread_info_word(f, 256, 9) == 0,
          "wire metadata uses explicit little-endian words with no ID truncation or padding leakage");
    check(!native_store_select_thread(&f->store, tid) &&
          !native_store_get_thread_info(&f->store, 0, &info) && info.tid == tid &&
          info.flags == WASTE_THREAD_INFO_CURRENT &&
          !native_store_get_thread_info(&f->store, 1, &info) &&
          info.flags == WASTE_THREAD_INFO_INITIAL && info.stack_pointer == main_storage->stack_high - 32,
          "selection exposes the caller's live pointer and the dormant peer's saved pointer");
    check(native_store_finish_thread(&f->store, &result) == 1 &&
          native_store_get_thread_info(&f->store, tid, &info) == -POSIX_ESRCH &&
          !native_store_select_thread(&f->store, 1),
          "finished thread metadata disappears before join consumes its retained result");
    check(!native_store_join_thread(&f->store, tid, &result) && !capsule->thread_stack_global &&
          !native_store_get_thread_info(&f->store, 0, &info) &&
          info.stack_pointer == main_storage->stack_high - 32,
          "joining the final sibling preserves the initial arena and its live root compiler stack export");
    peer_storage = NULL;
    f->store.kernel->next_tid = UINT64_MAX;
    check(!native_store_prepare_thread_storage(&f->store, EXEC_PAGE_SIZE, 0, &layout, 1, &peer_storage),
          "prepare metadata for the final representable thread identity");
    binding.base = peer_storage ? peer_storage->tls[0].base : 0;
    uint64_t last_tid = 0;
    check(peer_storage && !native_store_create_thread_with_storage(&f->store, f->worker, &arg, 1,
              peer_storage, &binding, 1, &last_tid) && last_tid == UINT64_MAX &&
          !thread_info_import(f, last_tid, 256, WASTE_THREAD_INFO_BYTES) &&
          thread_info_word(f, 256, 2) == UINT32_MAX && thread_info_word(f, 256, 3) == UINT32_MAX,
          "UINT64_MAX remains a valid identity rather than a pointer-width or signed sentinel");
    check(!native_store_select_thread(&f->store, last_tid) &&
          native_store_finish_thread(&f->store, &result) == 1 &&
          !native_store_select_thread(&f->store, 1) &&
          !native_store_join_thread(&f->store, last_tid, &result),
          "the final full-width thread identity retains normal selection and reaping");
    native_thread_info before = info;
    check(native_store_get_thread_info(&f->store, 2, &info) == -POSIX_ESRCH &&
          !memcmp(&before, &info, sizeof(info)) &&
          thread_info_import(f, tid, 256, WASTE_THREAD_INFO_BYTES) == -POSIX_ESRCH &&
          thread_info_import(f, 0, 256, WASTE_THREAD_INFO_BYTES - 1) == -POSIX_EINVAL &&
          thread_info_import(f, 0, 0, WASTE_THREAD_INFO_BYTES) == -POSIX_EFAULT &&
          thread_info_import(f, 0, UINT32_MAX - 20, WASTE_THREAD_INFO_BYTES) == -POSIX_EFAULT,
          "stale IDs, protocol size and invalid full output spans fail without changing metadata");
    uint64_t base = UINT64_C(0x90000000), mapped = 0;
    uint8_t sentinel[40], observed[20];
    memset(sentinel, 0x93, sizeof(sentinel));
    check(!native_process_capsule_mmap_range(capsule, base, 2 * EXEC_PAGE_SIZE, 3,
              EXEC_MEMORY_MAPPING_FIXED_NOREPLACE, &mapped) &&
          exec_memory_write(f->engine->memory, base + EXEC_PAGE_SIZE - 20, sentinel, 40, &f->error) == EXEC_OK &&
          !native_process_capsule_mprotect_range(capsule, base + EXEC_PAGE_SIZE, EXEC_PAGE_SIZE, 0) &&
          thread_info_import(f, 0, (uint32_t)(base + EXEC_PAGE_SIZE - 20), WASTE_THREAD_INFO_BYTES) == -POSIX_EFAULT &&
          exec_memory_read(f->engine->memory, base + EXEC_PAGE_SIZE - 20, observed, 20, &f->error) == EXEC_OK &&
          !memcmp(observed, sentinel, 20),
          "cross-page permission failure cannot publish a partial metadata record");
    capsule->initial_thread.mutation_depth = 1;
    f->store.execution_control.synchronous_callbacks = 1;
    check(!thread_info_import(f, 0, 256, WASTE_THREAD_INFO_BYTES),
          "stack metadata is available inside nonblocking mutation and synchronous callbacks");
    capsule->initial_thread.mutation_depth = 0;
    f->store.execution_control.synchronous_callbacks = 0;
    capsule->initial_thread.exit_pending = capsule->initial_thread.finalizing = 1;
    check(!thread_info_import(f, 0, 256, WASTE_THREAD_INFO_BYTES),
          "an exiting thread retains its readable stack metadata throughout finalization");
    capsule->initial_thread.exit_pending = capsule->initial_thread.finalizing = 0;
    capsule->is_application = 0;
    check(thread_info_import(f, 0, 256, WASTE_THREAD_INFO_BYTES) == -POSIX_ENOSYS,
          "raw metadata query rejects nonapplication contexts");
    destroy(f);
    f = create("i32.const 0", "local.get $n");
    check(f != NULL, "prepare an explicitly untracked compiler stack");
    if (!f) return;
    check(native_store_get_thread_info(&f->store, 0, &info) == -POSIX_ENOSYS,
          "untracked stacks are unsupported rather than guessed from memory size");
    destroy(f);
}

static int memory_budget_import(fixture *f, uint32_t address, uint32_t size) {
    native_host_binding binding = {0};
    wasm_value args[2] = {{.type = WASM_VALTYPE_I32, .i32 = (int32_t)address},
        {.type = WASM_VALTYPE_I32, .i32 = (int32_t)size}}, result = {0};
    int count = 0;
    check(guest_posix_host_resolver("waste_kernel", "memory_budget_v1", &f->store, &binding) &&
          binding.scalar_signature && binding.scalar_signature->param_count == 2 &&
          binding.scalar_signature->result_count == 1 && binding.control == EXEC_HOST_CONTROL_MUTATION_SAFE,
          "memory budget exposes its typed nonblocking import");
    check(binding.function(&f->store, args, 2, &result, &count, &f->error, f->engine) == EXEC_OK && count == 1,
          "memory budget reports ordinary status");
    return result.i32;
}

static void test_memory_budget(void) {
    fixture *f = create("i32.const 0", "local.get $n");
    check(f != NULL, "create memory budget fixture");
    if (!f) return;
    uint8_t bytes[32];
    check(!memory_budget_import(f, 128, 32) &&
          exec_memory_read(f->engine->memory, 128, bytes, sizeof(bytes), &f->error) == EXEC_OK &&
          bytes[0] == 1 && !bytes[4] && !bytes[8] && !bytes[16] && !bytes[24],
          "unaccounted sessions report unknown counts rather than zero usage");
    memset(bytes, 0x5a, sizeof(bytes));
    check(exec_memory_write(f->engine->memory, 128, bytes, sizeof(bytes), &f->error) == EXEC_OK &&
          memory_budget_import(f, 128, 31) == -POSIX_EINVAL &&
          memory_budget_import(f, 0, 32) == -POSIX_EFAULT &&
          memory_budget_import(f, UINT32_MAX - 15, 32) == -POSIX_EFAULT,
          "invalid memory budget output requests are rejected");
    uint8_t observed[32];
    check(exec_memory_read(f->engine->memory, 128, observed, sizeof(observed), &f->error) == EXEC_OK &&
          !memcmp(bytes, observed, sizeof(bytes)), "failed budget requests preserve destination bytes");
    waste_resource_budget budget = {.memory_limit = 9, .memory_pages = 5, .memory_peak = 7};
    f->store.execution_control.resources = &budget;
    f->engine->memory->resources = &budget;
    check(!memory_budget_import(f, 128, 32) &&
          exec_memory_read(f->engine->memory, 128, bytes, sizeof(bytes), &f->error) == EXEC_OK &&
          bytes[0] == 1 && bytes[4] == 1 && bytes[8] == 9 && bytes[16] == 5 && bytes[24] == 7,
          "budget snapshot reports the configured limit, live usage and peak");
    check(exec_memory_resize_pages(f->engine->memory, 2, &f->error) == EXEC_OK &&
          !memory_budget_import(f, EXEC_PAGE_SIZE + 8, 32) &&
          exec_memory_read(f->engine->memory, EXEC_PAGE_SIZE + 8, bytes, sizeof(bytes), &f->error) == EXEC_OK &&
          bytes[16] == 6 && budget.memory_pages == 6,
          "a destination page is charged before the usage snapshot");
    budget.memory_limit = 6;
    check(exec_memory_resize_pages(f->engine->memory, 3, &f->error) == EXEC_OK &&
          memory_budget_import(f, 2 * EXEC_PAGE_SIZE + 8, 32) == -POSIX_ENOMEM &&
          budget.memory_pages == 6 && f->engine->memory->page_data[2] == NULL,
          "budget query returns ENOMEM without publishing on destination allocation failure");
    budget.memory_limit = UINT64_C(0x100000005);
    budget.memory_pages = UINT64_C(0x100000001);
    budget.memory_peak = UINT64_C(0x100000002);
    check(!memory_budget_import(f, 128, 32) &&
          exec_memory_read(f->engine->memory, 128, bytes, sizeof(bytes), &f->error) == EXEC_OK &&
          bytes[8] == 5 && bytes[12] == 1 && bytes[16] == 1 && bytes[20] == 1 &&
          bytes[24] == 2 && bytes[28] == 1,
          "budget snapshots retain all 64 bits of their page counts");
    destroy(f);
}

static void test_checked_memory_read(void) {
    fixture *f = create("i32.const 0", "local.get $n");
    check(f != NULL, "create checked-read address-space fixture");
    if (!f) return;
    uint8_t source[] = {1, 2, 3, 4, 5}, sentinel[] = {99, 98, 97, 96};
    check(exec_memory_write(f->engine->memory, 0, source, sizeof(source), &f->error) == EXEC_OK &&
          exec_memory_write(f->engine->memory, 128, sentinel, sizeof(sentinel), &f->error) == EXEC_OK,
          "prepare zero, unaligned and output ranges");
    check(!memory_probe(f, 0, 128), "address zero is an ordinary readable guest address");
    probe_bytes(f, 128, source, 4);
    check(!memory_probe(f, 1, 128), "checked reads accept unaligned input");
    probe_bytes(f, 128, source + 1, 4);
    check(!memory_probe(f, 0, 1), "checked reads retain source bytes before overlapping output");
    probe_bytes(f, 1, source, 4);
    check(memory_probe(f, UINT32_MAX - 1, 128) == -POSIX_EFAULT &&
          memory_probe(f, 0, 0) == -POSIX_EFAULT &&
          memory_probe(f, 0, UINT32_MAX - 1) == -POSIX_EFAULT,
          "invalid complete input/output spans fail without trap delivery");
    uint64_t address = 0, base = UINT64_C(0x90000000);
    native_process_capsule *capsule = native_store_active_capsule(&f->store);
    check(!native_process_capsule_mmap_range(capsule, base, EXEC_PAGE_SIZE * 2, 3,
              EXEC_MEMORY_MAPPING_FIXED_NOREPLACE, &address) && address == base &&
          exec_memory_write(f->engine->memory, base + EXEC_PAGE_SIZE - 2, source, 4, &f->error) == EXEC_OK,
          "prepare a real upper-half page-crossing read");
    check(!memory_probe(f, (uint32_t)(base + EXEC_PAGE_SIZE - 2), 128),
          "checked-read addresses retain their unsigned wasm32 representation");
    probe_bytes(f, 128, source, 4);
    check(!native_process_capsule_mprotect_range(capsule, base + EXEC_PAGE_SIZE, EXEC_PAGE_SIZE, 0),
          "protect the second page of both crossing spans");
    check(memory_probe(f, (uint32_t)(base + EXEC_PAGE_SIZE - 2), 128) == -POSIX_EFAULT &&
          memory_probe(f, 0, (uint32_t)(base + EXEC_PAGE_SIZE - 2)) == -POSIX_EFAULT,
          "a page-crossing permission fault never publishes a partial word");
    probe_bytes(f, (uint32_t)(base + EXEC_PAGE_SIZE - 2), source, 2);
    probe_bytes(f, 128, source, 4);
    capsule->initial_thread.mutation_depth = 1;
    f->store.execution_control.synchronous_callbacks = 1;
    check(!memory_probe(f, 0, 128), "nonblocking checked reads remain usable in synchronous/mutation contexts");
    f->store.execution_control.synchronous_callbacks = 0;
    capsule->initial_thread.mutation_depth = 0;
    destroy(f);
}

static void test_spawn_ownership(void) {
    fixture *f = create_spawn_fixture();
    check(f != NULL, "create bounded spawn request fixture");
    if (!f) return;
    native_process_capsule *parent = native_store_active_capsule(&f->store);
    int result = 0;
    check(spawn_import(f, 79, 512, &result) == EXEC_OK && result == -POSIX_EINVAL,
          "spawn rejects a truncated protocol before retaining inputs");
    const struct { uint32_t address, invalid, valid; int error; } bad[] = {
        {256, 2, 1, POSIX_EINVAL}, {260, 128, 0, POSIX_EINVAL},
        {260, WASTE_SPAWN_SETSCHEDPARAM, 0, POSIX_ENOSYS},
        {320, 1, 0, POSIX_EINVAL}, {280, 129, 1, POSIX_EINVAL},
        {264, 0, 640, POSIX_EFAULT}, {268, 0, 768, POSIX_EFAULT},
        {276, UINT32_MAX, 896, POSIX_EFAULT},
        {896, 99, WASTE_SPAWN_OPEN, POSIX_EINVAL},
        {900, POSIX_KERNEL_FD_MAX, 3, POSIX_EBADF},
        {916, 0, 1152, POSIX_EFAULT}
    };
    for (unsigned i = 0; i < sizeof(bad) / sizeof(bad[0]); i++) {
        spawn_word(f, bad[i].address, bad[i].invalid);
        check(spawn_import(f, 80, 512, &result) == EXEC_OK && result == -bad[i].error &&
              !parent->initial_thread.spawn && spawn_output(f) == 999,
              "invalid spawn input preserves PID output and publishes no request");
        spawn_word(f, bad[i].address, bad[i].valid);
    }
    check(spawn_import(f, 80, UINT32_MAX - 1, &result) == EXEC_OK && result == -POSIX_EFAULT &&
          !parent->initial_thread.spawn, "spawn validates the complete PID output span before admission");
    f->store.execution_control.synchronous_callbacks = 1;
    check(spawn_import(f, 80, 512, &result) == EXEC_OK && result == -POSIX_ENOSYS,
          "a synchronous callback cannot publish a deferred spawn request");
    f->store.execution_control.synchronous_callbacks = 0;
    check(spawn_import(f, 80, 512, &result) == EXEC_YIELD &&
          f->error.yield_reason == EXEC_YIELD_SPAWN && parent->initial_thread.spawn,
          "valid spawn inputs are copied before the evaluator yields");
    native_spawn_request *request = parent->initial_thread.spawn;
    if (!request) { destroy(f); return; }
    spawn_word(f, 640, 0); spawn_word(f, 1024, 0); spawn_word(f, 1088, 0); spawn_word(f, 1152, 0);
    check(!strcmp(request->image.path, "/bin/replacement") && request->image.argc == 1 &&
          !strcmp(request->image.argv[0], "first") && request->image.envc == 1 &&
          !strcmp(request->image.envp[0], "A=B") && request->action_count == 1 &&
          !strcmp(request->actions[0].path, "/dev/null"),
          "owned request vectors and action paths survive mutation of all guest strings");
    native_store_checkpoint snapshot;
    native_store_checkpoint_init(&snapshot);
    check(native_store_checkpoint_capture(&f->store, &snapshot, &f->error) == EXEC_ERROR_UNSUPPORTED &&
          !snapshot.impl, "checkpoint refuses an owned pending spawn transition");
    native_store_checkpoint_destroy(&snapshot);
    check(spawn_import(f, 80, 512, &result) == EXEC_YIELD && parent->initial_thread.spawn == request,
          "retrying an incomplete spawn retains one request identity");
    request->result = -POSIX_ENOENT; request->completed = 1;
    check(spawn_import(f, 80, 512, &result) == EXEC_OK && result == -POSIX_ENOENT &&
          !parent->initial_thread.spawn && spawn_output(f) == 999,
          "the completed error is consumed exactly once without publishing a PID");
    destroy(f);

    f = create_spawn_fixture();
    check(f != NULL, "create isolated fresh-child spawn fixture");
    if (!f) return;
    parent = native_store_active_capsule(&f->store);
    posix_kernel *kernel = f->store.kernel;
    exec_memory_page *page = f->engine->memory->page_data[0];
    unsigned refs = page ? page->refs : 0;
    kernel->real_uid = 1000; kernel->real_gid = 1001;
    kernel->alarm_active = 1;
    int pipes[2] = {-1, -1};
    check(!posix_kernel_pipe(kernel, pipes) && !posix_kernel_set_cloexec(kernel, pipes[0], 1),
          "prepare a close-on-exec descriptor for the same-fd spawn action");
    int child = 999, next = f->store.next_pid;
    check(!native_store_begin_spawn(&f->store, &child) && child == next &&
          f->store.process_count == 1 && f->store.active_pid == child,
          "candidate spawn reserves identity before process-count publication");
    native_process_capsule *fresh = native_store_active_capsule(&f->store);
    check(fresh != parent && !fresh->engine && !fresh->namespace && !fresh->image &&
          !fresh->initial_thread.module_count && f->engine->memory->page_data[0] == page &&
          (!page || page->refs == refs) && !f->store.kernel->alarm_active,
          "fresh spawn inherits kernel resources without copying the parent's image or evaluator graph");
    native_spawn_action actions[2] = {{.operation = WASTE_SPAWN_CLOSE, .fd = 31},
        {.operation = WASTE_SPAWN_DUP2, .fd = pipes[0], .source = pipes[0]}};
    native_spawn_request attributes = {.flags = WASTE_SPAWN_RESETIDS | WASTE_SPAWN_SETPGROUP |
        WASTE_SPAWN_SETSIGMASK, .mask = {{1u << 9}}, .actions = actions, .action_count = 2};
    check(!native_store_spawn_attributes(&f->store, &attributes) &&
          f->store.kernel->uid == 1000 && f->store.kernel->gid == 1001 &&
          posix_kernel_getpgid(f->store.kernel) == child &&
          posix_kernel_thread(f->store.kernel)->signal_mask.words[0] == (1u << 9) &&
          !posix_kernel_get_cloexec(f->store.kernel, pipes[0]) &&
          posix_kernel_get_cloexec(kernel, pipes[0]) == 1 &&
          kernel->uid == 0 && kernel->gid == 0 && kernel->alarm_active,
          "spawn attributes alter only the child and closing an unopened valid descriptor succeeds");
    attributes.pgroup = INT32_MAX;
    check(native_store_spawn_attributes(&f->store, &attributes) == -POSIX_EPERM,
          "spawn cannot join a nonexistent process group");
    native_store_abort_spawn(&f->store, 1, child);
    check(f->store.active_pid == 1 && f->store.kernel == kernel && f->store.process_count == 1 &&
          !native_store_process_capsule(&f->store, child) && f->store.next_pid == next + 1 &&
          parent->engine == f->engine, "aborting a candidate restores the parent and retires its observed PID");
    destroy(f);
}

static void test_thread_signal_queues(void) {
    posix_kernel *kernel = posix_kernel_create(0);
    check(kernel != NULL, "create independent process/thread signal fixture");
    if (!kernel) return;
    uint64_t first = posix_kernel_thread(kernel)->tid, peer = 0;
    posix_sigset mask = {{UINT32_C(1) << 9, 0, 0, 0}};
    posix_kernel_set_signal_mask(kernel, &mask);
    check(!posix_kernel_thread_create(kernel, &peer), "create a peer with the creator's mask");
    check(!posix_kernel_thread_signal_raise(kernel, first, 10) &&
          !posix_kernel_thread_select(kernel, peer) && !posix_kernel_signal_pending(kernel, 10) &&
          posix_kernel_thread(kernel)->signal_mask.words[0] == mask.words[0],
          "the new thread inherits a mask, never its creator's targeted pending signals");
    check(!posix_kernel_signal_raise(kernel, 10) && posix_kernel_signal_pending(kernel, 10) &&
          !posix_kernel_signal_unmasked_pending(kernel),
          "a blocked process notification is visible independently of the thread queue");
    mask.words[0] = 0;
    posix_kernel_set_signal_mask(kernel, &mask);
    check(posix_kernel_signal_interrupt(kernel) == -POSIX_EINTR &&
          posix_kernel_signal_last_delivered(kernel) == 10 && !posix_kernel_signal_pending(kernel, 10),
          "one eligible peer consumes the process notification only");
    check(!posix_kernel_thread_select(kernel, first) && posix_kernel_signal_pending(kernel, 10),
          "a peer cannot consume the original targeted notification");
    posix_kernel_set_signal_mask(kernel, &mask);
    check(!posix_kernel_signal_raise(kernel, 10) &&
          posix_kernel_signal_interrupt(kernel) == -POSIX_EINTR &&
          posix_kernel_signal_pending(kernel, 10) &&
          posix_kernel_signal_interrupt(kernel) == -POSIX_EINTR &&
          !posix_kernel_signal_pending(kernel, 10),
          "separate thread and process occurrences are consumed one at a time");
    check(!posix_kernel_thread_signal_raise(kernel, peer, 12) &&
          !posix_kernel_signal_set_disposition(kernel, 12, POSIX_SIGNAL_IGNORE) &&
          !posix_kernel_thread_select(kernel, peer) && !posix_kernel_signal_pending(kernel, 12),
          "ignoring a signal discards every thread's pending occurrence");
    check(posix_kernel_thread_signal_raise(kernel, UINT64_MAX, 0) == -POSIX_ESRCH &&
          posix_kernel_thread_signal_raise(kernel, peer, 129) == -POSIX_EINVAL &&
          !posix_kernel_thread_signal_raise(kernel, peer, 0),
          "null-signal queries and invalid handles/numbers leave queues unchanged");
    check(!posix_kernel_thread_signal_raise(kernel, peer, 10) && !posix_kernel_signal_raise(kernel, 10),
          "queue both kinds before fork and exec");
    posix_kernel *clone = posix_kernel_clone(kernel);
    check(clone && !posix_kernel_signal_pending(clone, 10) && clone->thread_count == 1 &&
          clone->initial_thread.tid == peer,
          "fork clears both pending queues and retains only its calling thread");
    posix_kernel_destroy(clone);
    posix_kernel_thread_exec(kernel);
    posix_kernel_signal_exec(kernel);
    check(kernel->thread_count == 1 && kernel->initial_thread.tid == peer &&
          posix_kernel_signal_pending(kernel, 10) &&
          kernel->initial_thread.pending_signals.words[0] == (UINT32_C(1) << 9),
          "exec preserves the caller's directed and process pending occurrences");
    posix_kernel_destroy(kernel);
}

static uint64_t signal_wait_clock(void *data) {
    return *(const uint64_t *)data;
}

static void test_kernel_signal_metadata(void) {
    posix_kernel *kernel = posix_kernel_create(0);
    check(kernel != NULL, "create signal sender metadata fixture");
    if (!kernel) return;
    uint64_t first = posix_kernel_thread(kernel)->tid, peer = 0, now = 100;
    posix_kernel_set_clock(kernel, signal_wait_clock, &now);
    posix_sigset set = {{UINT32_C(1) << 9, 0, 0, 0}};
    posix_kernel_set_signal_mask(kernel, &set);
    posix_signal_info process = {.code = POSIX_SI_USER, .pid = 41, .uid = 1001};
    posix_signal_info directed = {.code = POSIX_SI_TKILL, .pid = 42, .uid = 1002};
    posix_signal_info later = {.code = POSIX_SI_USER, .pid = 43, .uid = 1003};
    posix_signal_info observed = {.code = 99, .pid = 98, .uid = 97, .status = 96};
    posix_signal_info sentinel = observed;
    check(!posix_kernel_thread_create(kernel, &peer) &&
          !posix_kernel_signal_raise_info(kernel, 10, &process) &&
          !posix_kernel_signal_raise_info(kernel, 10, &later) &&
          !posix_kernel_thread_signal_raise_info(kernel, first, 10, &directed) &&
          !posix_kernel_thread_signal_raise_info(kernel, peer, 10, &later),
          "queue separate process and directed occurrences with distinct senders");
    check(posix_kernel_signal_wait_info(kernel, &set, NULL, &observed) == 10 &&
          !memcmp(&observed, &directed, sizeof(observed)) &&
          posix_kernel_signal_pending(kernel, 10),
          "accepting the caller's directed occurrence reports its sender and retains the process occurrence");
    check(posix_kernel_signal_wait_info(kernel, &set, NULL, &observed) == 10 &&
          !memcmp(&observed, &process, sizeof(observed)) &&
          !posix_kernel_signal_pending(kernel, 10),
          "standard process signal coalescing retains the first sender and consumes once");
    observed = sentinel;
    check(posix_kernel_signal_wait_info(kernel, &set, &now, &observed) == -POSIX_EAGAIN &&
          !memcmp(&observed, &sentinel, sizeof(observed)),
          "timeout leaves metadata output untouched and cannot steal a peer's occurrence");
    check(!posix_kernel_thread_select(kernel, peer) &&
          posix_kernel_signal_wait_info(kernel, &set, NULL, &observed) == 10 &&
          !memcmp(&observed, &later, sizeof(observed)),
          "the peer alone accepts its targeted sender metadata");
    check(!posix_kernel_signal_raise_info(kernel, 10, &process) &&
          !posix_kernel_thread_signal_raise_info(kernel, peer, 10, &directed),
          "queue both metadata owners before cloning");
    posix_kernel *clone = posix_kernel_clone(kernel);
    observed = sentinel;
    check(clone && posix_kernel_signal_wait_info(clone, &set, &now, &observed) == -POSIX_EAGAIN &&
          !memcmp(&observed, &sentinel, sizeof(observed)) &&
          !clone->pending_signal_info[10].pid && !clone->initial_thread.pending_signal_info[10].pid,
          "fork inherits neither pending occurrences nor their sender metadata");
    posix_kernel_destroy(clone);
    posix_kernel_thread_exec(kernel);
    posix_kernel_signal_exec(kernel);
    check(posix_kernel_signal_wait_info(kernel, &set, NULL, &observed) == 10 &&
          !memcmp(&observed, &directed, sizeof(observed)) &&
          posix_kernel_signal_wait_info(kernel, &set, NULL, &observed) == 10 &&
          !memcmp(&observed, &process, sizeof(observed)),
          "in-place exec preserves the caller's and process's pending sender metadata");
    check(!posix_kernel_signal_raise_info(kernel, 10, &later) &&
          !posix_kernel_signal_clear(kernel, 10) && !kernel->pending_signal_info[10].pid &&
          !posix_kernel_signal_raise(kernel, 10) &&
          posix_kernel_signal_wait_info(kernel, &set, NULL, &observed) == 10 &&
          observed.code == POSIX_SI_KERNEL && !observed.pid && !observed.uid,
          "clearing and regenerating a signal cannot leak an earlier user sender");
    check(!posix_kernel_signal_raise_info(kernel, 10, &process) &&
          !posix_kernel_thread_signal_raise_info(kernel, peer, 10, &directed) &&
          !posix_kernel_signal_set_disposition(kernel, 10, POSIX_SIGNAL_IGNORE) &&
          !posix_kernel_signal_pending(kernel, 10) && !kernel->pending_signal_info[10].pid &&
          !posix_kernel_thread(kernel)->pending_signal_info[10].pid,
          "ignoring a signal retires process and directed sender metadata together");
    posix_kernel_destroy(kernel);
}

static void test_process_signal_metadata(void) {
    fixture *f = create("i32.const 0", "local.get $n");
    check(f != NULL, "create process signal sender fixture");
    if (!f) return;
    posix_sigset set = {{(UINT32_C(1) << 9) | (UINT32_C(1) << 16), 0, 0, 0}};
    posix_signal_info observed = {0};
    posix_kernel_set_signal_mask(f->store.kernel, &set);
    f->store.kernel->real_uid = 1001;
    int child = 0;
    check(!native_store_fork_process(&f->store, &child) && child > 1 &&
          !native_store_set_active_process(&f->store, child),
          "fork a distinct signal sender with inherited blocked masks");
    f->store.kernel->real_uid = 1002;
    check(!native_store_signal_process(&f->store, 1, 10) &&
          !native_store_set_active_process(&f->store, 1) &&
          posix_kernel_signal_wait_info(f->store.kernel, &set, NULL, &observed) == 10 &&
          observed.code == POSIX_SI_USER && observed.pid == child && observed.uid == 1002,
          "cross-process kill reports the sender's real UID and PID rather than the recipient's");
    check(!native_store_signal_thread(&f->store, 1, 10) &&
          posix_kernel_signal_wait_info(f->store.kernel, &set, NULL, &observed) == 10 &&
          observed.code == POSIX_SI_TKILL && observed.pid == 1 && observed.uid == 1001,
          "pthread signal requests retain their calling process identity and directed origin");
    check(!native_store_set_active_process(&f->store, child) &&
          !native_store_exit_process(&f->store, 37) &&
          !native_store_set_active_process(&f->store, 1) &&
          posix_kernel_signal_wait_info(f->store.kernel, &set, NULL, &observed) == 17 &&
          observed.code == POSIX_CLD_EXITED && observed.pid == child &&
          observed.uid == 1002 && observed.status == 37,
          "SIGCHLD acceptance reports the exiting child's identity and normal status");
    destroy(f);
}

static void test_kernel_signal_wait(void) {
    posix_kernel *kernel = posix_kernel_create(0);
    check(kernel != NULL, "create copied synchronous signal wait fixture");
    if (!kernel) return;
    uint64_t first = posix_kernel_thread(kernel)->tid, peer = 0;
    uint64_t now = 100;
    posix_kernel_set_clock(kernel, signal_wait_clock, &now);
    posix_sigset mask = {{UINT32_C(1) << 9, 0, 0, 0}}, set = mask;
    posix_kernel_set_signal_mask(kernel, &mask);
    check(!posix_kernel_thread_create(kernel, &peer) &&
          posix_kernel_signal_wait(kernel, &set) == -POSIX_EAGAIN &&
          posix_kernel_thread(kernel)->wait.active,
          "empty synchronous selection registers an ordinary copied wait");
    memset(&set, 0, sizeof(set));
    check(!posix_kernel_thread_signal_raise(kernel, peer, 10) &&
          posix_kernel_wait_poll(kernel) == POSIX_WAIT_BLOCKED,
          "a peer's targeted signal cannot satisfy this synchronous waiter");
    check(!posix_kernel_thread_signal_raise(kernel, first, 10) &&
          posix_kernel_wait_poll(kernel) == POSIX_WAIT_READY &&
          posix_kernel_signal_pending(kernel, 10) &&
          posix_kernel_signal_wait(kernel, &set) == 10 &&
          !posix_kernel_thread(kernel)->wait.active && !posix_kernel_signal_last_delivered(kernel),
          "readiness never consumes and acceptance uses the original copied set without a handler");
    set = mask;
    check(posix_kernel_signal_wait(kernel, &set) == -POSIX_EAGAIN &&
          !posix_kernel_signal_set_disposition(kernel, 12, POSIX_SIGNAL_HANDLER) &&
          !posix_kernel_thread_signal_raise(kernel, first, 12) &&
          posix_kernel_wait_poll(kernel) == POSIX_WAIT_SIGNAL &&
          posix_kernel_signal_wait(kernel, &set) == -POSIX_EINTR &&
          posix_kernel_signal_last_delivered(kernel) == 12 &&
          !posix_kernel_thread(kernel)->wait.active,
          "an unrelated caught signal transfers delivery ownership without consuming a selected signal");
    check(!posix_kernel_signal_raise(kernel, 10) && posix_kernel_signal_wait(kernel, &set) == 10 &&
          !posix_kernel_signal_pending(kernel, 10),
          "a process-directed signal also satisfies exactly one synchronous waiter");
    mask.words[0] |= UINT32_C(1) << 16;
    set.words[0] = UINT32_C(1) << 16;
    posix_kernel_set_signal_mask(kernel, &mask);
    check(!posix_kernel_signal_raise(kernel, 17) && posix_kernel_signal_pending(kernel, 17) &&
          posix_kernel_signal_wait(kernel, &set) == 17,
          "blocked default notifications are available to synchronous signal acceptance");
    check(!posix_kernel_signal_raise(kernel, 17), "queue a default notification before unmasking");
    memset(&mask, 0, sizeof(mask));
    posix_kernel_set_signal_mask(kernel, &mask);
    check(!posix_kernel_signal_pending(kernel, 17) && !posix_kernel_signal_interrupt(kernel),
          "unmasking a default ignored notification discards it without interrupting a wait");
    set = (posix_sigset){{UINT32_C(1) << 9, 0, 0, 0}};
    check(posix_kernel_signal_timedwait(kernel, &set, now) == -POSIX_EAGAIN &&
          !posix_kernel_thread(kernel)->wait.active,
          "an expired signal deadline is a nonblocking timeout without retaining wait state");
    check(posix_kernel_signal_timedwait(kernel, &set, now + 10) == -POSIX_EAGAIN &&
          posix_kernel_thread(kernel)->wait.active &&
          posix_kernel_thread(kernel)->wait.has_deadline &&
          posix_kernel_thread(kernel)->wait.deadline_ns == now + 10,
          "timed signal acceptance registers its absolute deadline in the copied wait record");
    now += 10;
    check(posix_kernel_wait_poll(kernel) == POSIX_WAIT_TIMEOUT &&
          posix_kernel_signal_timedwait(kernel, &set, now + 100) == -POSIX_EAGAIN &&
          !posix_kernel_thread(kernel)->wait.active,
          "scheduler timeout resumes timed signal acceptance with EAGAIN and clears the wait");
    check(posix_kernel_signal_timedwait(kernel, &set, now + 10) == -POSIX_EAGAIN &&
          !posix_kernel_signal_raise(kernel, 10) &&
          posix_kernel_signal_timedwait(kernel, &set, now + 20) == 10 &&
          !posix_kernel_thread(kernel)->wait.active,
          "a selected signal arriving before its deadline wins and consumes one occurrence");
    check(posix_kernel_signal_timedwait(kernel, &set, UINT64_MAX) == -POSIX_EAGAIN &&
          posix_kernel_thread(kernel)->wait.deadline_ns == UINT64_MAX,
          "the largest deadline is retained without signed truncation");
    uint64_t generation = posix_kernel_wait_generation(kernel);
    posix_sigset changed = {{0}};
    check(posix_kernel_signal_timedwait(kernel, &changed, now) == -POSIX_EAGAIN &&
          posix_kernel_wait_generation(kernel) == generation &&
          posix_kernel_thread(kernel)->wait.deadline_ns == UINT64_MAX &&
          posix_kernel_thread(kernel)->wait.signal_wait_set.words[0] == set.words[0],
          "a resumed timed wait retains its original selection and deadline");
    check(!posix_kernel_thread_signal_raise(kernel, first, 12) &&
          posix_kernel_wait_poll(kernel) == POSIX_WAIT_SIGNAL &&
          posix_kernel_signal_timedwait(kernel, &changed, now) == -POSIX_EINTR &&
          !posix_kernel_wait_active(kernel) &&
          posix_kernel_signal_last_delivered(kernel) == 12,
          "an unrelated caught signal interrupts a timed wait and releases its deadline");
    posix_kernel_set_clock(kernel, NULL, NULL);
    check(posix_kernel_signal_timedwait(kernel, &set, UINT64_MAX) == -POSIX_ENOSYS &&
          !posix_kernel_wait_active(kernel),
          "timed signal acceptance rejects a missing clock without registering a wait");
    posix_kernel_destroy(kernel);
}

static void test_pselect_delivery_mask(void) {
    const posix_sigset original = {{2050, 1, 0, 0}};
    const posix_sigset temporary = {{512, 0, 1, 0}};
    const posix_sigset action = {{16384, 0, 0, UINT32_C(0x80000000)}};
    const posix_sigset expected = {{16898, 0, 1, UINT32_C(0x80000000)}};
    for (int mode = 0; mode < 3; mode++) {
        posix_kernel *kernel = posix_kernel_create(0);
        check(kernel != NULL, "create a pselect delivery-mask ownership fixture");
        if (!kernel) continue;
        uint64_t caller = posix_kernel_thread(kernel)->tid, peer = 0;
        posix_kernel_set_signal_mask(kernel, &original);
        check(!posix_kernel_signal_set_action_mask(kernel, 2, &action),
              "prepare a handler action distinct from both pselect masks");
        if (mode) check(posix_kernel_pselect(kernel, 0, NULL, NULL, NULL, NULL,
                              &temporary) == -POSIX_EAGAIN,
                        "pselect owns a copied temporary mask while suspended");
        check(!posix_kernel_thread_signal_raise(kernel, caller, 2),
              "queue the selected thread's pselect interrupt");
        int result = mode == 2 ? posix_kernel_signal_interrupt(kernel) :
            posix_kernel_pselect(kernel, 0, NULL, NULL, NULL, NULL, &temporary);
        posix_sigset entry = {{0}}, saved = {{0}}, nested_saved = {{0}};
        check(result == -POSIX_EINTR && !posix_kernel_thread(kernel)->wait.active &&
              !memcmp(&posix_kernel_thread(kernel)->signal_mask, &original, sizeof(original)) &&
              posix_kernel_signal_take_delivery(kernel, &entry) == 2 &&
              !memcmp(&entry, &temporary, sizeof(entry)) &&
              !posix_kernel_signal_take_delivery(kernel, NULL),
              "claim transfers the temporary mask exactly once while restoring the caller's wait scope");
        check(!posix_kernel_signal_enter_handler(kernel, 2, &entry, &saved) &&
              !memcmp(&saved, &original, sizeof(saved)) &&
              !memcmp(&posix_kernel_thread(kernel)->signal_mask, &expected, sizeof(expected)),
              "handler combines the claimed temporary mask, action mask and self bit");
        check(!posix_kernel_thread_create(kernel, &peer) &&
              !posix_kernel_thread_select(kernel, peer) &&
              !memcmp(&posix_kernel_thread(kernel)->signal_mask, &expected, sizeof(expected)) &&
              !posix_kernel_signal_last_delivered(kernel) &&
              !posix_kernel_thread_select(kernel, caller),
              "a kernel context created in the handler inherits its actual mask without delivery ownership");
        check(!posix_kernel_signal_enter_handler(kernel, 12, NULL, &nested_saved) &&
              !memcmp(&nested_saved, &expected, sizeof(expected)) &&
              posix_kernel_thread(kernel)->signal_mask.words[0] == (expected.words[0] | 2048),
              "nested handler entry uses the live outer scope rather than an old delivered mask");
        posix_kernel_signal_leave_handler(kernel, &nested_saved);
        check(!memcmp(&posix_kernel_thread(kernel)->signal_mask, &expected, sizeof(expected)),
              "nested return restores the outer handler mask");
        posix_kernel *child = posix_kernel_clone(kernel);
        check(child && !memcmp(&child->initial_thread.signal_mask, &expected, sizeof(expected)) &&
              !posix_kernel_signal_last_delivered(child),
              "fork in a handler inherits its effective mask without a claimed delivery");
        posix_kernel_destroy(child);
        posix_kernel_signal_leave_handler(kernel, &saved);
        check(!memcmp(&posix_kernel_thread(kernel)->signal_mask, &original, sizeof(original)),
              "outer return restores every original mask word");
        posix_kernel_destroy(kernel);
    }
}

static void test_scalar_ownership(void) {
    fixture *f=create_scalar_fixture();
    check(f!=NULL,"load the owned scalar-call fixture");
    if(!f)return;
    exec_status initial=drive(f);
    if(initial!=EXEC_YIELD)fprintf(stderr,"scalar admission: status=%d result=%d error=%s\n",initial,f->result.i32,f->error.message);
    check(initial==EXEC_YIELD,"suspend a real scalar target through its ordinary guest import");
    native_process_capsule *capsule=native_store_active_capsule(&f->store);
    native_scalar_call *call=capsule->initial_thread.scalar_calls;
    check(call && !call->entered && call->count==4 && call->arguments[0].i32==7 &&
          call->arguments[1].i64==INT64_C(0x100000003) && call->token && capsule->scalar_call_count==1 &&
          f->engine->evaluator.host_call_tokens[call->depth]==call->token,
          "the yielded activation owns copied arguments and a stable import identity");
    if(!call){destroy(f);return;}
    native_store_checkpoint snapshot;native_store_checkpoint_init(&snapshot);
    check(native_store_checkpoint_capture(&f->store,&snapshot,&f->error)==EXEC_ERROR_UNSUPPORTED && !snapshot.impl,
          "checkpoint rejects a live scalar activation");
    native_store_checkpoint_destroy(&snapshot);
    int child=-1;
    check(native_store_fork_process(&f->store,&child)==0 &&
          native_store_clone_process_graph(&f->store,1,child)==0,
          "fork clones the suspended scalar activation and its private graph");
    native_process_capsule *copy=NULL;
    for(int i=0;i<NATIVE_PROCESS_MAX;i++)if(f->store.processes[i].used && f->store.processes[i].pid==child)copy=&f->store.processes[i].capsule;
    check(copy && copy->scalar_call_count==1 && copy->initial_thread.scalar_calls!=call &&
          copy->initial_thread.scalar_calls->caller==copy->engine &&
          copy->initial_thread.scalar_calls->target==copy->engine &&
          copy->initial_thread.scalar_calls->token==call->token,
          "child request storage is deep copied and code interests are remapped");
    if(copy){
        copy->initial_thread.scalar_calls->arguments[0].i32=99;
        native_process_capsule_stop_threads(copy);
        check(!copy->scalar_call_count && !copy->initial_thread.scalar_calls && call->arguments[0].i32==7,
              "child retirement releases only the child's owned arguments");
        for(int i=0;i<NATIVE_PROCESS_MAX;i++)if(f->store.processes[i].used && f->store.processes[i].pid==child)
            f->store.processes[i].zombie=1;
    }
    memset(&f->engine->tables[0]->elements[1],0,sizeof(exec_table_element));
    uint32_t changed=UINT32_MAX;
    check(exec_memory_write(f->engine->memory,68,&changed,4,&f->error)==EXEC_OK,
          "edit the old wire request after its first admission");
    f->now=1000;
    exec_status status=drive(f);
    check((status==EXEC_OK || (status==EXEC_ERROR_EXIT && !f->error.exit_code)) &&
          f->result.i32==0 && !capsule->scalar_call_count && !capsule->initial_thread.scalar_calls,
          "resume uses captured identity after table/request mutation and releases the completed node");
    destroy(f);
}

static const char worker_wait[] =
    "i64.const 1000 call $sleep global.get $sp i32.load global.get $tls i32.load i32.add i32.const 100 i32.add";
static const char main_join[] =
    "i32.const 41 call $spawn call $join global.get $shared i32.add";

/* The fork barrier has no guest addresses or allocator side effects. Public
 * compiled probes below cover real initializer publication and teardown. */
static int once_import(fixture *f, const char *name, int argc, exec_status expected) {
    native_host_binding binding = {0};
    wasm_value result = {0};
    int count = 0;
    check(guest_posix_host_resolver("waste_kernel", name, &f->store, &binding) &&
          binding.scalar_signature && binding.scalar_signature->param_count == 0 &&
          binding.scalar_signature->result_count == 1,
          "once protocol imports have strict zero-argument i32 signatures");
    check(binding.function(&f->store, NULL, argc, &result, &count, &f->error, f->engine) == expected,
          "once protocol returns the expected scheduler status");
    return expected == EXEC_OK && count == 1 ? result.i32 : INT32_MIN;
}

static void test_once_barrier(void) {
    fixture *f = create_memory("i32.const 0", "i32.const 0", 1);
    check(f != NULL, "load once barrier protocol fixture");
    if (!f) return;
    native_process_capsule *capsule = native_store_active_capsule(&f->store);
    native_thread_execution *thread = &capsule->initial_thread;
    check(once_import(f, "once_begin_v1", 0, EXEC_OK) == -POSIX_ENOSYS,
          "non-application once admission is unavailable");
    check(once_import(f, "once_owned_v1", 0, EXEC_OK) == -POSIX_ENOSYS,
          "non-application once ownership metadata is unavailable");
    capsule->is_application = 1;
    check(once_import(f, "once_owned_v1", 0, EXEC_OK) == 0 &&
          once_import(f, "once_owned_v1", 1, EXEC_OK) == -POSIX_EINVAL &&
          !thread->once_depth && !capsule->once_active,
          "read-only once ownership validates arity without changing admission");
    check(once_import(f, "once_begin_v1", 0, EXEC_OK) == -POSIX_EINVAL &&
          once_import(f, "once_end_v1", 0, EXEC_OK) == -POSIX_EINVAL,
          "once metadata updates require a short mutation scope");
    thread->mutation_depth = 1;
    check(once_import(f, "once_begin_v1", 1, EXEC_OK) == -POSIX_EINVAL &&
          once_import(f, "once_end_v1", 0, EXEC_OK) == -POSIX_EINVAL &&
          !thread->once_depth && !capsule->once_active,
          "bad arity and underflow leave once accounting untouched");
    check(once_import(f, "once_begin_v1", 0, EXEC_OK) == 0 &&
          once_import(f, "once_begin_v1", 0, EXEC_OK) == 0 &&
          thread->once_depth == 2 && capsule->once_active == 2,
          "nested initialization owns two counted interests");
    thread->mutation_depth = 0;
    check(once_import(f, "once_owned_v1", 0, EXEC_OK) == 1 &&
          thread->once_depth == 2 && capsule->once_active == 2,
          "nested ownership is observable outside mutation without consuming a count");
    int child = -1;
    check(native_store_fork_process(&f->store, &child) == -POSIX_EDEADLK && child == -1 &&
          native_store_finish_thread(&f->store, NULL) == -POSIX_EBUSY,
          "direct fork and terminal publication reject an active initializer");
    native_store_checkpoint snapshot;
    native_store_checkpoint_init(&snapshot);
    check(native_store_checkpoint_capture(&f->store, &snapshot, &f->error) == EXEC_ERROR_UNSUPPORTED &&
          !snapshot.impl, "once accounting cannot escape through checkpoint");
    native_store_checkpoint_destroy(&snapshot);
    thread->mutation_depth = 1;
    thread->once_depth = capsule->once_active = UINT32_MAX;
    check(once_import(f, "once_begin_v1", 0, EXEC_OK) == -POSIX_EOVERFLOW &&
          thread->once_depth == UINT32_MAX && capsule->once_active == UINT32_MAX,
          "once nesting overflow consumes no count");
    thread->once_depth = capsule->once_active = 2;
    thread->mutation_depth = 0;
    uint64_t tid = 0;
    wasm_value argument = {.type=WASM_VALTYPE_I32};
    check(native_store_create_thread(&f->store, f->worker, &argument, 1, 8192, 256, &tid) == 0,
          "create a second barrier participant");
    native_thread_execution *peer = capsule->initial_thread.next;
    if (!peer) { destroy(f); return; }
    peer->once_wait_kind = NATIVE_ONCE_WAIT_FORK;
    peer->wait_reason = EXEC_YIELD_ONCE;
    peer->state = NATIVE_PROCESS_BROWSER_BLOCKED;
    thread->mutation_depth = 1;
    check(native_process_once_fork_waiters(capsule) &&
          once_import(f, "once_begin_v1", 0, EXEC_OK) == 0 && thread->once_depth == 3,
          "an existing initializer may nest while fork drains its peers");
    for (int i=0;i<3;i++) check(once_import(f, "once_end_v1", 0, EXEC_OK) == 0,
          "each normal or abandoned initializer releases its counted interest");
    check(once_import(f, "once_begin_v1", 0, EXEC_OK) == -POSIX_EAGAIN && !capsule->once_active,
          "fresh initialization cannot overtake a waiting fork");
    thread->mutation_depth = 0;
    once_import(f, "once_wait_v1", 0, EXEC_YIELD);
    check(f->error.yield_reason == EXEC_YIELD_ONCE && thread->once_wait_kind == NATIVE_ONCE_WAIT_ADMISSION,
          "admission suspension retains only an internal wait kind");
    /* Model the peer still draining an initializer in another live context. */
    capsule->once_active = 1;
    check(once_import(f, "once_owned_v1", 0, EXEC_OK) == 0 && capsule->once_active == 1,
          "a peer's initializer cannot grant the caller fork protection");
    check(!native_process_driver_internal_wait_ready(&f->store),
          "neither once admission nor fork is ready while the count is nonzero");
    capsule->once_active = 0;
    check(native_process_driver_internal_wait_ready(&f->store),
          "final initializer publication makes the fork wait ready");
    peer->once_wait_kind = NATIVE_ONCE_WAIT_NONE;
    peer->wait_reason = EXEC_YIELD_NONE;
    check(once_import(f, "once_wait_v1", 0, EXEC_OK) == 0 && !thread->once_wait_kind,
          "gate removal resumes an admission without a lost notification");
    thread->once_depth = capsule->once_active = 1;
    peer->once_wait_kind = NATIVE_ONCE_WAIT_ADMISSION;
    native_process_capsule_stop_threads(capsule);
    check(!capsule->once_active && !thread->once_depth && !peer->once_wait_kind,
          "process stop abandons all once depths and barriers");
    destroy(f);
}

static void test_library_teardown_failure(void) {
    for (int trap = 0; trap < 2; trap++) {
        fixture *f = create_constructor_fixture();
        check(f != NULL, "mount terminal teardown ownership fixture");
        if (!f) continue;
        f->ctor_pin_slot = 0;
        check(native_store_load_library(&f->store, "/usr/lib/constructor.so.wasm", &f->error) == 0,
              "initialize the library before testing teardown failure");
        f->dtor_trap = trap; f->dtor_yield = !trap;
        native_process_capsule *capsule = native_store_active_capsule(&f->store);
        waste_exec_engine *owner = capsule->loaded_libraries[0].engine;
        check(native_store_unload_library(&f->store, 0) == -POSIX_ENOEXEC && f->dtors == 1 &&
              capsule->loaded_libraries[0].engine == owner && capsule->loaded_libraries[0].failed &&
              !capsule->loaded_libraries[0].unloading &&
              capsule->loader_error.status == (trap ? EXEC_ERROR_TRAP : EXEC_ERROR_UNSUPPORTED),
              "a trapped/waiting teardown retains its owner and faults the image");
        check(native_store_unload_library(&f->store, 0) == -POSIX_EBUSY && f->dtors == 1,
              "a failed teardown cannot retry or free its published owner");
        native_store_release_process_libraries(&f->store, capsule);
        check(f->dtors == 1, "process discard does not reenter a failed teardown");
        destroy(f);
    }
}

static void test_stopped_process_library_reclamation(void) {
    for (int mode = 0; mode < 3; mode++) {
        fixture *f = create_constructor_fixture();
        check(f != NULL, "create stopped-process library reclamation fixture");
        if (!f) continue;
        f->ctor_pin_slot = 0;
        int child = 0;
        if (mode < 2) {
            check(!native_store_fork_process(&f->store, &child) && child > 0 &&
                  !native_store_set_active_process(&f->store, child),
                  "select a private child before loading its library");
        }
        check(!native_store_load_library(&f->store, "/usr/lib/constructor.so.wasm", &f->error) &&
              !f->dtors, "load an initialized library with an uncalled destructor");
        if (mode < 2) {
            check(!(mode ? native_store_exit_process(&f->store, 0) :
                    native_store_terminate_process(&f->store, POSIX_SIGKILL)) &&
                  !native_store_set_active_process(&f->store, 1),
                  "stop the child and restore its waiting parent");
            int status = -1;
            check(native_store_wait_process(&f->store, child, 0, &status) == child &&
                  status == (mode ? 0 : POSIX_SIGKILL), "reap the stopped child with its original status");
        } else {
            native_process_capsule *capsule = native_store_active_capsule(&f->store);
            native_process_capsule_stop_threads(capsule);
            native_store_release_process_libraries(&f->store, capsule);
        }
        check(!f->dtors, "discarding a stopped process never executes guest destructors in the host or parent");
        destroy(f);
    }
}

static void test_library_dependency_lifetime(void) {
    fixture *f = create_constructor_fixture();
    check(f != NULL, "mount transitive DSO dependency fixtures");
    if (!f) return;
    int status = native_store_load_library(&f->store,
        "/usr/lib/dependent.so.wasm", &f->error);
    native_process_capsule *capsule = native_store_active_capsule(&f->store);
    check(status == 0 && capsule->loaded_library_count == 2 &&
          capsule->loaded_libraries[0].engine &&
          strcmp(capsule->loaded_libraries[0].name, "leafdep") == 0 &&
          capsule->loaded_libraries[0].ref_count == 1 &&
          capsule->loaded_libraries[1].engine &&
          strcmp(capsule->loaded_libraries[1].name, "dependent") == 0 &&
          capsule->loaded_libraries[1].dependency_count == 1 &&
          capsule->loaded_libraries[1].dependency_handles[0] == 1,
          "loading a DSO recursively publishes and retains its imported provider");
    check(native_store_unload_library(&f->store, 1) == 0 &&
          !capsule->loaded_libraries[1].engine &&
          !capsule->loaded_libraries[0].engine,
          "final importer close releases its provider dependency reference");
    status = native_store_load_library(&f->store,
        "/usr/lib/dataimport.so.wasm", &f->error);
    native_loaded_library *data_provider = NULL, *data_importer = NULL;
    for (uint32_t i = 0; i < capsule->loaded_library_count; i++) {
        native_loaded_library *library = &capsule->loaded_libraries[i];
        if (!strcmp(library->path,
                    "/usr/lib/waste/shared-v1/datadep.so.wasm"))
            data_provider = library;
        if (!strcmp(library->path, "/usr/lib/dataimport.so.wasm"))
            data_importer = library;
    }
    uint32_t read_global = 0, increment_global = 0;
    wasm_value data_result = {0};
    int data_result_count = 0;
    int data_import_calls = data_importer && data_importer->engine &&
        exec_find_export(data_importer->engine, "data_import_value",
            &read_global, &f->error) == EXEC_OK &&
        exec_find_export(data_importer->engine, "data_import_increment",
            &increment_global, &f->error) == EXEC_OK &&
        exec_invoke(data_importer->engine, read_global, NULL, 0,
            &data_result, &data_result_count, &f->error) == EXEC_OK &&
        data_result_count == 1 && data_result.i32 == 31 &&
        exec_invoke(data_importer->engine, increment_global, NULL, 0,
            NULL, NULL, &f->error) == EXEC_OK &&
        exec_invoke(data_importer->engine, read_global, NULL, 0,
            &data_result, &data_result_count, &f->error) == EXEC_OK &&
        data_result_count == 1 && data_result.i32 == 32;
    check(status == 0 && data_provider && data_provider->engine &&
          data_provider->ref_count == 1 && data_importer &&
          data_importer->dependency_count == 1 &&
          data_importer->dependency_handles[0] ==
              (uint32_t)(data_provider - capsule->loaded_libraries) + 1 &&
          data_import_calls,
          "a mutable global import resolves to shared provider state and retains its DSO");
    uint32_t importer_index = data_importer ?
        (uint32_t)(data_importer - capsule->loaded_libraries) : UINT32_MAX;
    uint32_t provider_index = data_provider ?
        (uint32_t)(data_provider - capsule->loaded_libraries) : UINT32_MAX;
    check(importer_index != UINT32_MAX && provider_index != UINT32_MAX &&
          native_store_unload_library(&f->store, importer_index) == 0 &&
          !data_importer->engine && !data_provider->engine,
          "closing the global-data importer releases its provider after importer teardown");

    status = native_store_load_library(&f->store,
        "/usr/lib/memimport.so.wasm", &f->error);
    native_loaded_library *memory_provider = NULL, *memory_importer = NULL;
    for (uint32_t i = 0; i < capsule->loaded_library_count; i++) {
        native_loaded_library *library = &capsule->loaded_libraries[i];
        if (!strcmp(library->path, "/usr/lib/waste/shared-v1/memdep.so.wasm"))
            memory_provider = library;
        if (!strcmp(library->path, "/usr/lib/memimport.so.wasm"))
            memory_importer = library;
    }
    uint32_t imported_read = 0, imported_write = 0, provider_read = 0;
    int memory_import_calls = memory_provider && memory_provider->engine &&
        memory_importer && memory_importer->engine &&
        exec_find_export(memory_importer->engine, "memory_import_value",
            &imported_read, &f->error) == EXEC_OK &&
        exec_find_export(memory_importer->engine, "memory_import_write",
            &imported_write, &f->error) == EXEC_OK &&
        exec_find_export(memory_provider ? memory_provider->engine : NULL,
            "memory_value", &provider_read, &f->error) == EXEC_OK;
    data_result_count = 0;
    int memory_alias_ok = memory_import_calls &&
        exec_invoke(memory_importer->engine, imported_read, NULL, 0,
            &data_result, &data_result_count, &f->error) == EXEC_OK &&
        data_result_count == 1 && (uint32_t)data_result.i32 == UINT32_C(0x45534142) &&
        exec_invoke(memory_importer->engine, imported_write, NULL, 0,
            NULL, NULL, &f->error) == EXEC_OK &&
        exec_invoke(memory_provider->engine, provider_read, NULL, 0,
            &data_result, &data_result_count, &f->error) == EXEC_OK &&
        data_result_count == 1 && (uint32_t)data_result.i32 == UINT32_C(0x45564157);
    check(status == 0 && memory_provider && memory_provider->engine &&
          memory_provider->ref_count == 1 && memory_importer &&
          memory_importer->dependency_count == 1 && memory_alias_ok,
          "an imported DSO memory aliases provider pages and retains the owning library");
    importer_index = memory_importer ?
        (uint32_t)(memory_importer - capsule->loaded_libraries) : UINT32_MAX;
    provider_index = memory_provider ?
        (uint32_t)(memory_provider - capsule->loaded_libraries) : UINT32_MAX;
    check(importer_index != UINT32_MAX && provider_index != UINT32_MAX &&
          native_store_unload_library(&f->store, importer_index) == 0 &&
          !memory_importer->engine && !memory_provider->engine,
          "closing the imported-memory consumer retires its provider afterward");

    status = native_store_load_library(&f->store,
        "/usr/lib/tableimport.so.wasm", &f->error);
    native_loaded_library *table_provider = NULL, *table_importer = NULL;
    for (uint32_t i = 0; i < capsule->loaded_library_count; i++) {
        native_loaded_library *library = &capsule->loaded_libraries[i];
        if (!strcmp(library->path, "/usr/lib/waste/shared-v1/tabledep.so.wasm"))
            table_provider = library;
        if (!strcmp(library->path, "/usr/lib/tableimport.so.wasm"))
            table_importer = library;
    }
    uint32_t imported_call = 0;
    int table_import_ok = table_importer && table_importer->engine &&
        exec_find_export(table_importer->engine, "table_import_call",
            &imported_call, &f->error) == EXEC_OK &&
        exec_invoke(table_importer->engine, imported_call, NULL, 0,
            &data_result, &data_result_count, &f->error) == EXEC_OK &&
        data_result_count == 1 && data_result.i32 == 73;
    check(status == 0 && table_provider && table_provider->engine &&
          table_provider->ref_count == 1 && table_importer &&
          table_importer->dependency_count == 1 && table_import_ok,
          "an imported DSO table calls provider-owned code while retaining its owner");
    importer_index = table_importer ?
        (uint32_t)(table_importer - capsule->loaded_libraries) : UINT32_MAX;
    provider_index = table_provider ?
        (uint32_t)(table_provider - capsule->loaded_libraries) : UINT32_MAX;
    check(importer_index != UINT32_MAX && provider_index != UINT32_MAX &&
          native_store_unload_library(&f->store, importer_index) == 0 &&
          !table_importer->engine && !table_provider->engine,
          "closing the imported-table consumer releases the provider code owner");

    status = native_store_load_library(&f->store,
        "/usr/lib/tagimport.so.wasm", &f->error);
    native_loaded_library *tag_provider = NULL, *tag_importer = NULL;
    for (uint32_t i = 0; i < capsule->loaded_library_count; i++) {
        native_loaded_library *library = &capsule->loaded_libraries[i];
        if (!strcmp(library->path, "/usr/lib/waste/shared-v1/tagdep.so.wasm"))
            tag_provider = library;
        if (!strcmp(library->path, "/usr/lib/tagimport.so.wasm"))
            tag_importer = library;
    }
    exec_tag *provider_tag = NULL, *imported_tag = NULL;
    int tag_identity_ok = tag_provider && tag_provider->engine &&
        tag_importer && tag_importer->engine &&
        exec_find_export_tag(tag_provider->engine, "exception_tag",
            &provider_tag, &f->error) == EXEC_OK &&
        exec_find_export_tag(tag_importer->engine, "exception_tag",
            &imported_tag, &f->error) == EXEC_OK &&
        provider_tag && imported_tag == provider_tag;
    check(status == 0 && tag_provider && tag_provider->engine &&
          tag_provider->ref_count == 1 && tag_importer &&
          tag_importer->dependency_count == 1 && tag_identity_ok,
          "an imported exception tag resolves to the provider object and retains its DSO");
    importer_index = tag_importer ?
        (uint32_t)(tag_importer - capsule->loaded_libraries) : UINT32_MAX;
    provider_index = tag_provider ?
        (uint32_t)(tag_provider - capsule->loaded_libraries) : UINT32_MAX;
    check(importer_index != UINT32_MAX && provider_index != UINT32_MAX &&
          native_store_unload_library(&f->store, importer_index) == 0 &&
          !tag_importer->engine && !tag_provider->engine,
          "closing the exception-tag importer releases its provider afterward");

    status = native_store_load_library(&f->store,
        "/usr/lib/waste/shared-v1/gotdep.so.wasm", &f->error);
    native_loaded_library *got_provider = NULL, *got_importer = NULL;
    for (uint32_t i = 0; i < capsule->loaded_library_count; i++) {
        native_loaded_library *library = &capsule->loaded_libraries[i];
        if (!strcmp(library->path,
                    "/usr/lib/waste/shared-v1/gotdep.so.wasm"))
            got_provider = library;
    }
    uint32_t got_load = 0;
    if (status == 0)
        status = native_store_load_library(&f->store,
            "/usr/lib/gotimport.so.wasm", &f->error);
    for (uint32_t i = 0; i < capsule->loaded_library_count; i++) {
        native_loaded_library *library = &capsule->loaded_libraries[i];
        if (!strcmp(library->path, "/usr/lib/gotimport.so.wasm"))
            got_importer = library;
    }
    int got_relocation_ok = got_provider && got_provider->engine &&
        got_importer && got_importer->engine &&
        exec_find_export(got_importer->engine, "got_import_data",
            &got_load, &f->error) == EXEC_OK &&
        exec_invoke(got_importer->engine, got_load, NULL, 0, &data_result,
            &data_result_count, &f->error) == EXEC_OK &&
        data_result_count == 1 &&
        (uint32_t)data_result.i32 == got_provider->memory_base + 512;
    check(status == 0 && got_relocation_ok && got_provider->ref_count == 2 &&
          got_importer->dependency_count == 1 && !got_importer->scope_dependency_count &&
          got_importer->dependency_handles[0] ==
              (uint32_t)(got_provider - capsule->loaded_libraries) + 1,
          "a GOT.mem relocation retains the DSO that owns its data address");
    importer_index = got_importer ?
        (uint32_t)(got_importer - capsule->loaded_libraries) : UINT32_MAX;
    provider_index = got_provider ?
        (uint32_t)(got_provider - capsule->loaded_libraries) : UINT32_MAX;
    int got_provider_close = provider_index != UINT32_MAX &&
        got_importer && got_importer->engine &&
        native_store_unload_library(&f->store, provider_index) == 0 &&
        got_provider->engine && got_provider->ref_count == 1 &&
        exec_invoke(got_importer->engine, got_load, NULL, 0, &data_result,
            &data_result_count, &f->error) == EXEC_OK &&
        data_result_count == 1 &&
        (uint32_t)data_result.i32 == got_provider->memory_base + 512;
    check(got_provider_close,
          "closing the provider handle leaves GOT.mem consumers valid");
    check(importer_index != UINT32_MAX &&
          native_store_unload_library(&f->store, importer_index) == 0 &&
          !got_importer->engine && !got_provider->engine,
          "closing the GOT.mem consumer releases the final provider reference");

    status = native_store_load_library(&f->store,
        "/usr/lib/waste/shared-v1/cycle-a.so.wasm", &f->error);
    uint32_t active_libraries = 0;
    for (uint32_t i = 0; i < capsule->loaded_library_count; i++)
        active_libraries += capsule->loaded_libraries[i].engine != NULL;
    check(status == -POSIX_ELOOP && !active_libraries,
          "cyclic dependency failure rolls back the complete unpublished load set");
    destroy(f);
}

static void test_exit_callback_scope(void) {
    fixture *f = create_constructor_fixture();
    check(f != NULL, "mount scoped exit callback fixture");
    if (!f) return;
    f->ctor_pin_slot = 0;
    check(native_store_load_library(&f->store, "/usr/lib/constructor.so.wasm", &f->error) == 0,
          "publish a finalizable callback home");
    native_process_capsule *capsule = native_store_active_capsule(&f->store);
    uint32_t home = capsule->loaded_libraries[0].memory_base;
    uint32_t serial = f->store.processes[0].last_callback_pin;
    check(native_store_retain_exit_callback(&f->store, f->engine, 1, home, 2) == -POSIX_EINVAL &&
          f->store.processes[0].last_callback_pin == serial,
          "invalid finalizer-context bits consume no lease");
    int pin = native_store_retain_exit_callback(&f->store, f->engine, 1, home, 0);
    check(pin > 0 && capsule->callback_pins[0].dso_library == 1 &&
          capsule->callback_pins[0].flags == (NATIVE_CALLBACK_EXIT | NATIVE_CALLBACK_UNLOAD_SCOPE) &&
          native_store_unload_library(&f->store, 0) == -POSIX_EBUSY && !f->dtors,
          "a provisional scoped lease blocks close before publication");
    check(native_store_claim_exit_callback(&f->store, (uint32_t)pin) == -POSIX_EINVAL &&
          native_store_publish_exit_callback(&f->store, (uint32_t)pin) == 0 &&
          native_store_claim_exit_callback(&f->store, (uint32_t)pin) == 0 &&
          native_store_claim_exit_callback(&f->store, (uint32_t)pin) == -POSIX_EINVAL &&
          native_store_unload_library(&f->store, 0) == -POSIX_EBUSY && !f->dtors,
          "a claimed callback blocks home close and cannot be claimed twice");
    check(native_store_release_callback(&f->store, (uint32_t)pin) == 0,
          "retire the running scoped callback");
    native_loaded_library *home_library = &capsule->loaded_libraries[0];
    home_library->unloading = 1;
    home_library->unloader_tid = UINT64_MAX;
    serial = f->store.processes[0].last_callback_pin;
    check(native_store_retain_exit_callback(&f->store, f->engine, 1, home, 0) == -POSIX_EBUSY &&
          f->store.processes[0].last_callback_pin == serial,
          "an unrelated registrar cannot add work to an unloading home");
    pin = native_store_retain_exit_callback(&f->store, f->engine, 1, home, 1);
    check(pin > 0 && native_store_publish_exit_callback(&f->store, (uint32_t)pin) == 0 &&
          native_store_release_callback(&f->store, (uint32_t)pin) == 0,
          "a serialized finalizer may register work while another close awaits it");
    home_library->unload_stage = 1;
    serial = f->store.processes[0].last_callback_pin;
    check(native_store_retain_exit_callback(&f->store, f->engine, 1, home, 1) == -POSIX_EBUSY &&
          f->store.processes[0].last_callback_pin == serial,
          "no finalizer hint can admit work after teardown completed");
    home_library->unloading = 0;
    home_library->unload_stage = 0;
    home_library->unloader_tid = 0;
    pin = native_store_retain_exit_callback(&f->store, f->engine, 1, home + 1, 0);
    check(pin > 0 && !(capsule->callback_pins[0].flags & NATIVE_CALLBACK_UNLOAD_SCOPE) &&
          native_store_publish_exit_callback(&f->store, (uint32_t)pin) == 0 &&
          native_store_unload_library(&f->store, 0) == -POSIX_EBUSY && !f->dtors &&
          native_store_release_callback(&f->store, (uint32_t)pin) == 0,
          "an opaque sub-tag retains the home until explicit selective finalization");
    int regular = native_store_retain_callback(&f->store, f->engine, 1);
    check(regular > 0 && native_store_publish_exit_callback(&f->store, (uint32_t)regular) == -POSIX_EINVAL &&
          native_store_claim_exit_callback(&f->store, (uint32_t)regular) == -POSIX_EINVAL &&
          native_store_release_callback(&f->store, (uint32_t)regular) == 0,
          "ordinary callback leases cannot masquerade as exit registrations");
    pin = native_store_retain_exit_callback(&f->store, f->engine, 1, home, 0);
    check(pin > regular && native_store_publish_exit_callback(&f->store, (uint32_t)pin) == 0,
          "publish a pending callback that teardown may drain");
    int child = 0;
    check(native_store_fork_process(&f->store, &child) == 0 &&
          native_store_clone_process_graph(&f->store, 1, child) == 0 &&
          native_store_set_active_process(&f->store, child) == 0,
          "fork copies scoped publication state privately");
    f->dtor_exit_release = (uint32_t)pin;
    f->dtor_exit_probe = 1;
    check(native_store_unload_library(&f->store, 0) == 0 && f->dtor_exit_admission &&
          !native_store_active_capsule(&f->store)->loaded_libraries[0].engine,
          "child teardown can register/release its own callback and drain copied leases");
    check(native_store_set_active_process(&f->store, 1) == 0 &&
          capsule->loaded_libraries[0].engine && capsule->callback_pins[0].id == (uint32_t)pin,
          "child unload preserves the parent's scope and table ownership");
    f->dtor_exit_release = (uint32_t)pin;
    f->dtor_exit_admission = 0;
    check(native_store_unload_library(&f->store, 0) == 0 && f->dtor_exit_admission && f->dtors == 2 &&
          !capsule->loaded_libraries[0].engine && !f->engine->tables[0]->elements[1].owner,
          "parent independently drains its scope before invalidating callback slots");
    destroy(f);

    f = create_constructor_fixture();
    check(f != NULL, "mount incomplete finalization fixture");
    if (!f) return;
    f->ctor_pin_slot = 0;
    check(native_store_load_library(&f->store, "/usr/lib/constructor.so.wasm", &f->error) == 0,
          "publish a home with a deliberately non-draining teardown");
    capsule = native_store_active_capsule(&f->store);
    waste_exec_engine *owner = capsule->loaded_libraries[0].engine;
    pin = native_store_retain_exit_callback(&f->store, f->engine, 1,
        capsule->loaded_libraries[0].memory_base, 0);
    check(pin > 0 && native_store_publish_exit_callback(&f->store, (uint32_t)pin) == 0,
          "publish an exit interest not released by the fixture hook");
    memset(&f->error, 0, sizeof(f->error));
    check(native_store_unload_library_with_error(&f->store, 0, &f->error) == -POSIX_ENOEXEC &&
          f->error.status == EXEC_ERROR_TRAP &&
          !strcmp(f->error.message, "shared-library teardown left live callback registrations") &&
          capsule->loaded_libraries[0].engine == owner && capsule->loaded_libraries[0].failed &&
          !capsule->loaded_libraries[0].unloading && f->engine->tables[0]->elements[1].owner == owner,
          "a hook cannot free code/data with remaining exit interests");
    child = 0;
    check(capsule->loader_error.status == EXEC_ERROR_TRAP &&
          native_store_fork_process(&f->store, &child) == -POSIX_EBUSY && !child &&
          native_store_load_library(&f->store, "/usr/lib/leaf.so.wasm", &f->error) == -POSIX_ENOEXEC,
          "unfinished finalization poisons subsequent fork and library admission");
    check(native_store_release_callback(&f->store, (uint32_t)pin) == 0 &&
          native_store_unload_library(&f->store, 0) == -POSIX_EBUSY && f->dtors == 1,
          "incomplete finalization remains owned and cannot rerun teardown");
    destroy(f);

    f = create_constructor_fixture();
    check(f != NULL, "mount non-finalizable callback home fixture");
    if (!f) return;
    f->ctor_pin_slot = 0;
    check(native_store_load_library(&f->store, "/usr/lib/leaf.so.wasm", &f->error) == 0,
          "load a home without a teardown hook");
    capsule = native_store_active_capsule(&f->store);
    uint32_t function = 0;
    check(exec_find_export(f->engine, "callback", &function, &f->error) == EXEC_OK,
          "find a permanent callback for a non-finalizable home");
    f->engine->tables[0]->elements[1].owner = f->engine;
    f->engine->tables[0]->elements[1].func_idx = function;
    pin = native_store_retain_exit_callback(&f->store, f->engine, 1,
        capsule->loaded_libraries[0].memory_base, 0);
    check(pin > 0 && !(capsule->callback_pins[0].flags & NATIVE_CALLBACK_UNLOAD_SCOPE) &&
          native_store_publish_exit_callback(&f->store, (uint32_t)pin) == 0 &&
          native_store_unload_library(&f->store, 0) == -POSIX_EBUSY,
          "a home without finalization retains a strict lifetime interest");
    check(native_store_release_callback(&f->store, (uint32_t)pin) == 0 &&
          native_store_unload_library(&f->store, 0) == 0,
          "explicit finalization makes a non-finalizable home closable");
    destroy(f);
}

static void test_callback_home_dso(void) {
    fixture *f = create_constructor_fixture();
    check(f != NULL, "mount independent callback/home DSO fixture");
    if (!f) return;
    f->ctor_pin_slot = 0;
    check(native_store_load_library(&f->store, "/usr/lib/constructor.so.wasm", &f->error) == 0,
          "publish a data-owning DSO for a root-defined destructor");
    native_process_capsule *capsule = native_store_active_capsule(&f->store);
    native_loaded_library *library = &capsule->loaded_libraries[0];
    uint32_t home = library->memory_base;
    uint32_t function = 0;
    check(home && exec_find_export(f->engine, "callback", &function, &f->error) == EXEC_OK,
          "find distinct permanent callback code and DSO data");
    exec_table_element *entry = &f->engine->tables[0]->elements[1];
    entry->owner = f->engine; entry->func_idx = function;
    uint32_t serial = f->store.processes[0].last_callback_pin;
    check(native_store_retain_callback_dso(&f->store, f->engine, 1, UINT32_MAX) == -POSIX_EINVAL &&
          f->store.processes[0].last_callback_pin == serial,
          "unknown DSO identity consumes no callback handle");
    library->unloading = 1;
    check(native_store_retain_callback_dso(&f->store, f->engine, 1, home) == -POSIX_EBUSY,
          "unloading data ownership cannot acquire a new interest");
    library->unloading = 0;
    int pin = native_store_retain_callback_dso(&f->store, f->engine, 1, home);
    check(pin > 0 && capsule->callback_pins[0].library == 0 &&
          capsule->callback_pins[0].dso_library == 1 &&
          native_store_unload_library(&f->store, 0) == -POSIX_EBUSY,
          "a root callback independently retains its home DSO");
    int child = 0;
    check(native_store_fork_process(&f->store, &child) == 0 &&
          native_store_clone_process_graph(&f->store, 1, child) == 0 &&
          native_store_set_active_process(&f->store, child) == 0,
          "clone both callback interests into a private fork graph");
    check(native_store_unload_library(&f->store, 0) == -POSIX_EBUSY &&
          native_store_release_callback(&f->store, (uint32_t)pin) == 0 &&
          native_store_unload_library(&f->store, 0) == 0,
          "child unload becomes possible only after releasing its own home interest");
    check(native_store_set_active_process(&f->store, 1) == 0 &&
          native_store_unload_library(&f->store, 0) == -POSIX_EBUSY &&
          native_store_release_callback(&f->store, (uint32_t)pin) == 0 &&
          native_store_unload_library(&f->store, 0) == 0,
          "child release and unload leave the parent's retained data intact");
    destroy(f);
}

static void test_constructor_ownership(void) {
    for (int trap = 0; trap < 2; trap++) {
        fixture *f = create_constructor_fixture();
        check(f != NULL, "mount constructor ownership fixture");
        if (!f) continue;
        f->ctor_trap = trap;
        f->ctor_nested = 1;
        f->store.library_load_ctx.active = 1;
        f->store.library_load_ctx.memory_base_global.value.i32 = 123;
        f->store.library_load_ctx.table_base_global.value.i32 = 456;
        int status = native_store_load_library(&f->store, "/usr/lib/constructor.so.wasm", &f->error);
        native_process_capsule *capsule = native_store_active_capsule(&f->store);
        check(f->ctors == 1 && f->ctor_pin > 0 && !f->ctor_nested_status &&
              capsule->loaded_library_count == 2 &&
              f->ctor_close_status == -POSIX_EBUSY && f->ctor_fork_status == -POSIX_EBUSY &&
              f->ctor_checkpoint_status == EXEC_ERROR_UNSUPPORTED,
              "constructor callback admission, nested publication and transaction guards work together");
        check(f->store.library_load_ctx.active &&
              f->store.library_load_ctx.memory_base_global.value.i32 == 123 &&
              f->store.library_load_ctx.table_base_global.value.i32 == 456,
              "nested library loading restores its caller's relocation context");
        if (trap) {
            check(status == -POSIX_ENOEXEC && capsule->loader_error.status == EXEC_ERROR_TRAP &&
                  capsule->loaded_libraries[0].failed && !capsule->loaded_libraries[0].initialized &&
                  !capsule->loaded_libraries[0].initializing && capsule->callback_pins[0].id == (uint32_t)f->ctor_pin,
                  "a trapping constructor retains its published code and registrations in a failed image");
            exec_error saved = capsule->loader_error;
            native_store_checkpoint checkpoint;
            native_store_checkpoint_init(&checkpoint);
            int child = 0;
            check(native_store_load_library(&f->store, "/usr/lib/constructor.so.wasm", &f->error) == -POSIX_ENOEXEC &&
                  !strcmp(f->error.message, saved.message) && f->ctors == 1 &&
                  native_store_initialize_libraries(&f->store, &f->error) == EXEC_ERROR_TRAP &&
                  drive(f) == EXEC_ERROR_TRAP &&
                  native_store_checkpoint_capture(&f->store, &checkpoint, &f->error) == EXEC_ERROR_UNSUPPORTED &&
                  native_store_fork_process(&f->store, &child) == -POSIX_EBUSY,
                  "failed initialization is terminal for load, initialize, invocation, checkpoint and fork");
            native_store_checkpoint_destroy(&checkpoint);
            check(native_store_release_callback(&f->store, (uint32_t)f->ctor_pin) == 0 &&
                  native_store_unload_library(&f->store, 0) == -POSIX_EBUSY,
                  "even released callbacks do not make a failed image resumable or unloadable");
            native_store_release_process_libraries(&f->store, capsule);
            check(!f->dtors, "failed constructor cleanup never invokes the incomplete module's teardown hook");
        } else {
            check(!status && capsule->loaded_libraries[0].initialized && !capsule->loader_error.status &&
                  native_store_unload_library(&f->store, 0) == -POSIX_EBUSY &&
                  native_store_release_callback(&f->store, (uint32_t)f->ctor_pin) == 0,
                  "a successful constructor's callback lease retains code after its activation ends");
            capsule->loaded_libraries[0].ref_count = UINT32_MAX;
            check(native_store_load_library(&f->store, "/usr/lib/constructor.so.wasm", &f->error) == -POSIX_EOVERFLOW &&
                  capsule->loaded_libraries[0].ref_count == UINT32_MAX && f->ctors == 1,
                  "reopen reference exhaustion cannot wrap or restart constructors");
            capsule->loaded_libraries[0].ref_count = 1;
            check(native_store_unload_library(&f->store, 0) == 0 && f->dtors == 1 &&
                  !f->engine->tables[0]->elements[1].owner,
                  "final close runs initialized teardown once and clears constructor callback references");
        }
        destroy(f);
    }
    fixture *f = create_constructor_fixture();
    check(f != NULL, "mount invalid constructor signature fixture");
    if (f) {
        native_process_capsule *capsule = native_store_active_capsule(&f->store);
        const waste_exec_engine *original_owner = f->engine->tables[0]->elements[1].owner;
        check(native_store_load_library(&f->store, "/usr/lib/bad-ctor.so.wasm", &f->error) == -POSIX_ENOEXEC &&
              f->error.status == EXEC_ERROR_FORMAT && !capsule->loaded_library_count &&
              !capsule->loader_error.status && !f->ctors &&
              f->engine->tables[0]->elements[1].owner == original_owner,
              "invalid hook metadata leaves the imported table untouched");
        check(drive(f) == EXEC_OK, "a metadata-only load failure leaves the original image usable");
        destroy(f);
    }
}

/* Forward relocation will produce these additional provider interests. Keep
 * the reclamation probe independent of forward-load admission: instantiate
 * real providers first, then install the owned back-binding edges explicitly. */
static fixture *create_library_cycle_fixture(int pair) {
    fixture *f = create_constructor_fixture();
    if (!f) return NULL;
    f->ctor_pin_slot = 0;
    if (native_store_load_library(&f->store, "/usr/lib/constructor.so.wasm", &f->error) ||
        (pair && native_store_load_library(&f->store, "/usr/lib/leaf.so.wasm", &f->error))) {
        destroy(f);
        return NULL;
    }
    native_process_capsule *capsule = native_store_active_capsule(&f->store);
    native_loaded_library *root = &capsule->loaded_libraries[0];
    root->dependency_handles[0] = pair ? 2 : 1;
    root->dependency_count = 1;
    root->scope_dependency_count = 0;
    root->ref_count++;
    if (pair) {
        native_loaded_library *peer = &capsule->loaded_libraries[1];
        peer->dependency_handles[0] = 1;
        peer->dependency_count = 1;
        peer->scope_dependency_count = 0;
        peer->ref_count++;
        check(!native_store_unload_library(&f->store, 1) && root->ref_count == 2 &&
              peer->ref_count == 1 && !f->dtors,
              "closing a peer user handle preserves a cycle with an outside root");
    }
    return f;
}

static void test_library_cycle_reclamation(void) {
    for (int pair = 0; pair < 2; pair++) {
        fixture *f = create_library_cycle_fixture(pair);
        check(f != NULL, "create retained provider cycle fixture");
        if (!f) continue;
        native_process_capsule *capsule = native_store_active_capsule(&f->store);
        check(!native_store_unload_library(&f->store, 0) &&
              !capsule->loaded_libraries[0].engine &&
              (!pair || !capsule->loaded_libraries[1].engine) && f->dtors == 1 &&
              !f->engine->tables[0]->elements[1].owner,
              "final outside close reclaims self/two-provider cycles and clears code slots");
        destroy(f);
    }
}

static void test_library_cycle_guards(void) {
    for (int mode = 0; mode < 5; mode++) {
        fixture *f = create_library_cycle_fixture(1);
        check(f != NULL, "mount provider cycle admission guards");
        if (!f) continue;
        native_process_capsule *capsule = native_store_active_capsule(&f->store);
        native_loaded_library *root = &capsule->loaded_libraries[0];
        native_loaded_library *peer = &capsule->loaded_libraries[1];
        int pin = 0;
        if (!mode) pin = native_store_retain_callback(&f->store, f->engine, 1);
        if (mode == 1) peer->engine->evaluator.active_call_depth = 1;
        if (mode == 2) capsule->thread_finalizer_owner = peer->engine;
        if (mode >= 3) {
            pin = native_store_retain_exit_callback(&f->store, f->engine, 1, root->memory_base, 0);
            if (mode == 4 && pin > 0) {
                check(!native_store_publish_exit_callback(&f->store, (uint32_t)pin) &&
                      !native_store_claim_exit_callback(&f->store, (uint32_t)pin),
                      "mark a scoped cycle callback as running");
            }
        }
        check((mode == 1 || mode == 2 || pin > 0) &&
              native_store_unload_library(&f->store, 0) == -POSIX_EBUSY &&
              root->ref_count == 2 && peer->ref_count == 1 && root->engine && peer->engine &&
              !root->unloading && !peer->unloading && !f->dtors,
              "busy cycle admission consumes no user or provider reference and runs no hook");
        if (pin > 0) check(!native_store_release_callback(&f->store, (uint32_t)pin),
              "release the blocking cycle callback");
        if (mode == 1) peer->engine->evaluator.active_call_depth = 0;
        if (mode == 2) capsule->thread_finalizer_owner = NULL;
        check(!native_store_unload_library(&f->store, 0) && !root->engine && !peer->engine && f->dtors == 1,
              "cycle close succeeds after its outside guard is released");
        destroy(f);
    }
}

static void test_library_cycle_fork(void) {
    fixture *f = create_library_cycle_fixture(1);
    check(f != NULL, "mount forked provider cycle");
    if (!f) return;
    native_process_capsule *parent = native_store_active_capsule(&f->store);
    int child = 0;
    check(!native_store_fork_process(&f->store, &child) &&
          !native_store_clone_process_graph(&f->store, 1, child) &&
          !native_store_set_active_process(&f->store, child),
          "clone retention edges and engines privately before cycle teardown");
    native_process_capsule *capsule = native_store_active_capsule(&f->store);
    check(capsule != parent && !native_store_unload_library(&f->store, 0) &&
          !capsule->loaded_libraries[0].engine && !capsule->loaded_libraries[1].engine &&
          parent->loaded_libraries[0].engine && parent->loaded_libraries[1].engine &&
          parent->loaded_libraries[0].ref_count == 2 && f->dtors == 1,
          "child cycle reclamation leaves the parent and its references intact");
    check(!native_store_set_active_process(&f->store, 1) &&
          !native_store_unload_library(&f->store, 0) &&
          !parent->loaded_libraries[0].engine && !parent->loaded_libraries[1].engine && f->dtors == 2,
          "the parent independently finalizes and reclaims its provider cycle");
    destroy(f);
}

static void test_library_cycle_teardown(void) {
    for (int mode = 0; mode < 6; mode++) {
        fixture *f = create_library_cycle_fixture(1);
        check(f != NULL, "mount cyclic provider teardown continuation");
        if (!f) continue;
        native_process_capsule *capsule = native_store_active_capsule(&f->store);
        uint32_t close = 0;
        check(exec_find_export(f->engine, "close_library", &close, &f->error) == EXEC_OK,
              "find guest cycle close activation");
        f->dtor_yield = 1;
        exec_status status = exec_invoke(f->engine, close, NULL, 0,
            &f->result, &f->result_count, &f->error);
        check(status == EXEC_YIELD && capsule->loaded_libraries[0].unloading &&
              capsule->loaded_libraries[1].unloading && capsule->loaded_libraries[0].engine &&
              capsule->loaded_libraries[1].engine && f->dtors == 1 &&
              f->engine->tables[0]->elements[1].owner == capsule->loaded_libraries[0].engine,
              "a yielding destructor keeps the entire cycle published and retained");
        if (status != EXEC_YIELD) { destroy(f); continue; }
        check(native_store_unload_library(&f->store, 1) == -POSIX_EBUSY,
              "another activation cannot consume a group member during teardown");
        if (mode == 1) f->dtor_trap = 1;
        int pin = 0;
        if (mode == 2 || mode == 3) {
            pin = native_store_retain_exit_callback(&f->store, f->engine, 1,
                capsule->loaded_libraries[0].memory_base, 0);
            check(pin > 0 && !native_store_publish_exit_callback(&f->store, (uint32_t)pin),
                  "the teardown owner may publish a scoped finalizer while suspended");
            if (mode == 2) f->dtor_exit_release = (uint32_t)pin;
        }
        if (mode == 4) capsule->loaded_libraries[1].engine->evaluator.active_call_depth = 1;
        if (mode == 5) capsule->thread_finalizer_owner = capsule->loaded_libraries[1].engine;
        f->dtor_yield_released = 1;
        memset(&f->error, 0, sizeof(f->error));
        status = exec_invoke(f->engine, close, NULL, 0,
            &f->result, &f->result_count, &f->error);
        if (!mode || mode == 2) {
            check(status == EXEC_OK && !f->result.i32 && f->dtors == 2 && f->dtor_body_runs_seen == 1 &&
                  !capsule->loaded_libraries[0].engine && !capsule->loaded_libraries[1].engine &&
                  !capsule->loader_error.status,
                  "resuming cycle close finishes each guest destructor body once before reclamation");
        } else {
            check(status == EXEC_ERROR_TRAP && f->error.status == EXEC_ERROR_TRAP &&
                  capsule->loaded_libraries[0].engine && capsule->loaded_libraries[1].engine &&
                  capsule->loaded_libraries[0].failed && capsule->loaded_libraries[1].failed &&
                  !capsule->loaded_libraries[0].unloading && !capsule->loaded_libraries[1].unloading &&
                  capsule->loader_error.status == EXEC_ERROR_TRAP &&
                  native_store_unload_library(&f->store, 0) == -POSIX_EBUSY,
                  "failed or newly busy cycle teardown retains every owner and cannot rerun hooks");
            if (mode == 3 && pin > 0) (void)native_store_release_callback(&f->store, (uint32_t)pin);
            if (mode == 4) capsule->loaded_libraries[1].engine->evaluator.active_call_depth = 0;
            if (mode == 5) capsule->thread_finalizer_owner = NULL;
            native_store_release_process_libraries(&f->store, capsule);
            check(f->dtors == 2, "discarding a failed cycle never reenters its destructor");
        }
        destroy(f);
    }
}

static void test_library_cycle_capacity(void) {
    fixture *f = create_constructor_fixture();
    check(f != NULL, "mount maximum-size retention cycle");
    if (!f) return;
    f->ctor_pin_slot = 0;
    static const char wat[] = "(module (func (export \"marker\") (result i32) i32.const 7))";
    static const uint8_t dylink[] = {0,15,8,'d','y','l','i','n','k','.', '0',1,4,16,0,0,0};
    uint8_t *bytes = NULL; size_t size = 0; char message[256] = {0};
    int ready = !waste_wat_compile(wat, sizeof(wat) - 1, &bytes, &size, message, sizeof(message));
    uint8_t *grown = ready ? realloc(bytes, size + sizeof(dylink)) : NULL;
    if (grown) {
        bytes = grown;
        memcpy(bytes + size, dylink, sizeof(dylink));
        size += sizeof(dylink);
    } else ready = 0;
    if (ready) ready = !native_store_load_library(&f->store, "/usr/lib/constructor.so.wasm", &f->error);
    for (uint32_t i = 1; ready && i < NATIVE_LOADED_LIBRARY_MAX; i++) {
        char path[80];
        snprintf(path, sizeof(path), "/usr/lib/cycle%u.so.wasm", i);
        posix_path_metadata file = {.kind = POSIX_NODE_REGULAR, .mode = 0644, .size = (int64_t)size};
        ready = !posix_kernel_path_add_data(f->store.kernel, path, &file, bytes, size) &&
                !native_store_load_library(&f->store, path, &f->error);
    }
    free(bytes);
    check(ready, "instantiate the full bounded set of distinct cycle engines");
    if (!ready) { destroy(f); return; }
    native_process_capsule *capsule = native_store_active_capsule(&f->store);
    for (uint32_t i = 0; i < NATIVE_LOADED_LIBRARY_MAX; i++) {
        native_loaded_library *lib = &capsule->loaded_libraries[i];
        lib->dependency_count = 1;
        lib->scope_dependency_count = i ? 0 : 1;
        lib->dependency_handles[0] = (i + 1) % NATIVE_LOADED_LIBRARY_MAX + 1;
        lib->ref_count++;
    }
    for (uint32_t i = 1; i < NATIVE_LOADED_LIBRARY_MAX; i++)
        check(!native_store_unload_library(&f->store, i) &&
              capsule->loaded_libraries[i].engine && !f->dtors,
              "an outside root retains the entire maximum-size cycle");
    int reclaimed = !native_store_unload_library(&f->store, 0) && f->dtors == 1;
    for (uint32_t i = 0; i < NATIVE_LOADED_LIBRARY_MAX; i++)
        reclaimed &= !capsule->loaded_libraries[i].engine && !capsule->loaded_libraries[i].ref_count;
    check(reclaimed, "the bounded journal reclaims every distinct member of a full cycle once");
    destroy(f);
}

static void test_library_cycle_parent(void) {
    fixture *f = create_library_cycle_fixture(1);
    check(f != NULL, "mount an acyclic importer of a provider cycle");
    if (!f) return;
    check(!native_store_load_library(&f->store, "/usr/lib/yieldparent.so.wasm", &f->error),
          "load two ordinary providers and their parent beside the retention cycle");
    native_process_capsule *capsule = native_store_active_capsule(&f->store);
    if (capsule->loaded_library_count != 5) { destroy(f); return; }
    native_loaded_library *parent = &capsule->loaded_libraries[4];
    parent->dependency_handles[parent->dependency_count++] = 1;
    capsule->loaded_libraries[0].ref_count++;
    check(!native_store_unload_library(&f->store, 0) && !f->dtors,
          "an acyclic importer's interest keeps both cyclic providers live");
    uint32_t close = 0;
    check(exec_find_export(f->engine, "close_handle", &close, &f->error) == EXEC_OK,
          "find the guest close entry for the acyclic group root");
    wasm_value handle = {.type = WASM_VALTYPE_I32, .i32 = 5};
    f->dtor_yield = 1;
    exec_status status = exec_invoke(f->engine, close, &handle, 1,
        &f->result, &f->result_count, &f->error);
    int retained = status == EXEC_YIELD;
    for (uint32_t i = 0; i < 5; i++) retained &= capsule->loaded_libraries[i].engine != NULL;
    check(retained && capsule->loaded_libraries[4].unload_group_count == 5,
          "closing an acyclic parent journals its complete unreachable cyclic dependency group");
    f->dtor_yield_released = 1;
    memset(&f->error, 0, sizeof(f->error));
    status = exec_invoke(f->engine, close, &handle, 1,
        &f->result, &f->result_count, &f->error);
    int reclaimed = status == EXEC_OK && !f->result.i32 && f->dtors == 3;
    for (uint32_t i = 0; i < 5; i++) reclaimed &= !capsule->loaded_libraries[i].engine;
    check(reclaimed, "acyclic and cyclic members finish yielding teardown before all engines retire");
    destroy(f);
}

static void test_library_cycle_outside_release(void) {
    fixture *f = create_library_cycle_fixture(1);
    check(f != NULL, "mount a cycle retaining an outside provider");
    if (!f) return;
    check(!native_store_load_library(&f->store, "/usr/lib/waste/shared-v1/yielddep.so.wasm", &f->error),
          "load an outside provider with an independent user reference");
    native_process_capsule *capsule = native_store_active_capsule(&f->store);
    if (capsule->loaded_library_count != 3) { destroy(f); return; }
    native_loaded_library *root = &capsule->loaded_libraries[0];
    root->dependency_handles[root->dependency_count++] = 3;
    capsule->loaded_libraries[2].ref_count++;
    uint32_t close = 0;
    check(exec_find_export(f->engine, "close_library", &close, &f->error) == EXEC_OK,
          "find cycle close before outside-provider release");
    f->dtor_yield = 1;
    exec_status status = exec_invoke(f->engine, close, NULL, 0,
        &f->result, &f->result_count, &f->error);
    check(status == EXEC_YIELD && capsule->loaded_libraries[0].unload_group_count == 2 &&
          !native_store_unload_library(&f->store, 2) && capsule->loaded_libraries[2].ref_count == 1,
          "an outside user close during group teardown leaves the pending provider interest intact");
    f->dtor_yield_owner = capsule->loaded_libraries[2].engine;
    memset(&f->error, 0, sizeof(f->error));
    status = exec_invoke(f->engine, close, NULL, 0,
        &f->result, &f->result_count, &f->error);
    check(status == EXEC_YIELD && capsule->loaded_libraries[0].unload_group_stage == 1 &&
          capsule->loaded_libraries[0].unload_dependency_cursor == 2 &&
          capsule->loaded_libraries[0].engine && capsule->loaded_libraries[1].engine &&
          capsule->loaded_libraries[2].engine && capsule->loaded_libraries[2].unloading &&
          !f->engine->tables[0]->elements[1].owner && f->dtors == 3,
          "the unpublished cycle retains its journal and engines across an outside destructor yield");
    f->dtor_yield_released = 1;
    memset(&f->error, 0, sizeof(f->error));
    status = exec_invoke(f->engine, close, NULL, 0,
        &f->result, &f->result_count, &f->error);
    check(status == EXEC_OK && !f->result.i32 && f->dtors == 4 &&
          !capsule->loaded_libraries[0].engine && !capsule->loaded_libraries[1].engine &&
          !capsule->loaded_libraries[2].engine && !capsule->loader_error.status,
          "resuming an outside release consumes each pending interest once and reclaims the cycle");
    destroy(f);
}

static void test_library_cycle_abandoned(void) {
    fixture *f = create_library_cycle_fixture(1);
    check(f != NULL, "mount a cycle with a removable teardown owner");
    if (!f) return;
    native_process_capsule *capsule = native_store_active_capsule(&f->store);
    uint32_t close = 0; uint64_t tid = 0;
    int ready = exec_find_export(f->engine, "close_library", &close, &f->error) == EXEC_OK &&
        !native_store_create_thread(&f->store, close, NULL, 0, 8192, 256, &tid) &&
        !native_store_select_thread(&f->store, tid);
    check(ready, "create a peer to own the cyclic close continuation");
    if (!ready) { destroy(f); return; }
    f->dtor_yield = 1;
    check(exec_invoke(f->engine, close, NULL, 0,
              &f->result, &f->result_count, &f->error) == EXEC_YIELD &&
          !native_store_select_thread(&f->store, 1) && !native_store_remove_thread(&f->store, tid) &&
          capsule->loaded_libraries[0].failed && capsule->loaded_libraries[1].failed &&
          !capsule->loaded_libraries[0].unloading && !capsule->loaded_libraries[1].unloading &&
          capsule->loader_error.status == EXEC_ERROR_UNSUPPORTED,
          "removing the teardown owner makes every cyclic member terminal without freeing code");
    native_store_release_process_libraries(&f->store, capsule);
    check(f->dtors == 1 && !capsule->loaded_libraries[0].engine &&
          !capsule->loaded_libraries[1].engine,
          "raw process reclamation releases an abandoned cycle without guest hook reentry");
    destroy(f);
}

static void check_loader_fork_refusal(fixture *f, int expected) {
    native_host_binding binding = {0};
    wasm_value result = {0};
    exec_error error = {0};
    int count = 0, child = -1, processes = f->store.process_count, next_pid = f->store.next_pid;
    uint32_t value = 0;
    native_process_capsule *capsule = native_store_active_capsule(&f->store);
    native_thread_execution *thread = native_process_capsule_thread(capsule);
    uint8_t once_wait = thread->once_wait_kind;
    check(native_store_library_fork_admission(&f->store) == -expected &&
          native_store_fork_process(&f->store, &child) == -POSIX_EBUSY && child == -1,
          "host fork rejects a loader transaction before publishing a child");
    /* Only a running import or a fresh peer can enter the errno accessor.
     * Never invoke unrelated guest code on a dormant loader continuation. */
    if (f->engine->evaluator.yield_frames[0].valid && !f->engine->evaluator.active_call_depth) return;
    int resolved = guest_posix_host_resolver("env", "fork", &f->store, &binding);
    exec_status status = resolved ? binding.function(&f->store, NULL, 0, &result, &count, &error, f->engine) : EXEC_ERROR_TRAP;
    check(resolved && status == EXEC_OK && count == 1 && result.i32 == -1,
          "guest fork refuses pending loader work without a driver yield");
    /* Errno's exported accessor cannot reenter a dormant owner's evaluator.
     * Active hook probes above exercise that path under actual guest calls. */
    if (expected == POSIX_EAGAIN) check(exec_memory_read(f->engine->memory, 144, &value, 4, NULL) == EXEC_OK &&
          value == (uint32_t)expected,
          "guest fork publishes the loader admission errno");
    check(!error.status &&
          f->store.process_count == processes && f->store.next_pid == next_pid &&
          thread->once_wait_kind == once_wait,
          "guest loader fork refusal leaves barriers and process admission untouched");
}

static void test_loader_fork_admission(void) {
    /* Each real hook suspends through the ordinary loader. Check both the
     * owning continuation and a peer, then complete it and fork successfully. */
    static const char *entries[] = {"load_start_library", "load_library",
        "load_dependent_library", "load_library", "close_library"};
    for (unsigned phase = 0; phase < sizeof(entries) / sizeof(*entries); phase++) {
        fixture *f = create_constructor_fixture();
        check(f != NULL, "prepare fork during a resumable loader hook");
        if (!f) continue;
        f->ctor_pin_slot = 0;
        if (phase == 3) {
            check(mount_fixture_library(f, "/usr/lib/constructor.so.wasm",
                "(module (import \"lifecycle\" \"ctor\" (func $pause))"
                " (func (export \"__wasm_apply_data_relocs\") call $pause))"),
                "mount a yielding data relocation hook for fork admission");
        }
        uint32_t entry = 0, load = 0;
        int ready = exec_find_export(f->engine, entries[phase], &entry, &f->error) == EXEC_OK;
        if (phase == 4) ready = ready &&
            exec_find_export(f->engine, "load_library", &load, &f->error) == EXEC_OK &&
            exec_invoke(f->engine, load, NULL, 0, &f->result, &f->result_count, &f->error) == EXEC_OK;
        check(ready, "prepare the guest load or close activation");
        if (!ready) { destroy(f); continue; }
        f->ctor_wait = phase == 1 || phase == 3;
        f->yield_ctor_wait = phase == 0 || phase == 2;
        f->dtor_yield = phase == 4;
        f->loader_fork_probe = 1;
        exec_status status = exec_invoke(f->engine, entry, NULL, 0,
            &f->result, &f->result_count, &f->error);
        check(status == EXEC_YIELD && f->error.yield_reason == EXEC_YIELD_PUMP,
              "suspend Wasm start, constructor, dependency, relocation or destructor before fork");
        if (status != EXEC_YIELD) { destroy(f); continue; }
        check_loader_fork_refusal(f, POSIX_EDEADLK);
        native_process_capsule *capsule = native_store_active_capsule(&f->store);
        uint64_t peer = 0;
        ready = !native_store_create_thread(&f->store, f->main, NULL, 0, 8192, 256, &peer) &&
            !native_store_select_thread(&f->store, peer);
        check(ready, "select an independent peer while the hook owner is suspended");
        if (!ready) { destroy(f); continue; }
        /* An active once initializer must not turn loader refusal into a wait
         * while libc's fork admission is held. */
        capsule->once_active = 1;
        check_loader_fork_refusal(f, POSIX_EAGAIN);
        capsule->once_active = 0;
        check(!native_store_select_thread(&f->store, 1), "restore the loader owner after peer refusal");
        f->ctor_wait_released = f->yield_ctor_released = f->dtor_yield_released = 1;
        memset(&f->error, 0, sizeof(f->error));
        status = exec_invoke(f->engine, entry, NULL, 0,
            &f->result, &f->result_count, &f->error);
        check(status == EXEC_OK && !capsule->loader_error.status &&
              !native_store_library_fork_admission(&f->store) && f->loader_fork_probes >= 2,
              "fork refusal preserves the original loader continuation through completion");
        check(!native_store_remove_thread(&f->store, peer), "retire the independent fork peer");
        f->loader_fork_probe = 0;
        int child = -1, reaped = -1;
        check(!native_store_fork_process(&f->store, &child) && child > 1 &&
              !native_store_set_active_process(&f->store, child),
              "retry fork after loader completion and select its private child");
        native_process_capsule *copy = native_store_active_capsule(&f->store);
        check(copy != capsule && copy->loaded_library_count == capsule->loaded_library_count &&
              !native_store_library_fork_admission(&f->store),
              "the child inherits a committed namespace with no orphan loader activation");
        check(!native_store_exit_process(&f->store, 0) &&
              !native_store_set_active_process(&f->store, 1) &&
              native_store_wait_process(&f->store, child, 0, &reaped) == child && !reaped &&
              !native_store_library_fork_admission(&f->store),
              "child teardown preserves parent fork and library ownership");
        destroy(f);
    }
    fixture *f = create_constructor_fixture();
    check(f != NULL, "prepare unpublished loader-plan fork admission");
    if (!f) return;
    native_process_capsule *capsule = native_store_active_capsule(&f->store);
    native_library_load_transaction *transaction = &f->store.library_load_transactions[0];
    *transaction = (native_library_load_transaction){.active = 1, .capsule = capsule, .tid = 99};
    check_loader_fork_refusal(f, POSIX_EAGAIN);
    transaction->tid = 1;
    check_loader_fork_refusal(f, POSIX_EDEADLK);
    native_process_capsule foreign = {0};
    transaction->capsule = &foreign;
    check(!native_store_library_fork_admission(&f->store),
          "another process's captured loader plan does not bar this fork");
    memset(transaction, 0, sizeof(*transaction));
    int loaded = !native_store_load_library(&f->store, "/usr/lib/leaf.so.wasm", &f->error);
    check(loaded, "publish a stable slot before testing abandoned close admission");
    if (!loaded) { destroy(f); return; }
    capsule->loaded_libraries[0].unload_abandoned = 1;
    capsule->loaded_libraries[0].unloader_tid = 1;
    check_loader_fork_refusal(f, POSIX_EAGAIN);
    capsule->loaded_libraries[0].unload_abandoned = 0;
    check(!native_store_library_fork_admission(&f->store),
          "cleared plans and abandoned close journals no longer bar fork");
    destroy(f);
}

static void test_resumable_library_destructor(void) {
    static const char *invalid[] = {"/usr/lib/missing-finalizer.so.wasm",
        "/usr/lib/global-finalizer-required.so.wasm", "/usr/lib/missing-plain-finalizer.so.wasm",
        "/usr/lib/parameter-finalizer.so.wasm",
        "/usr/lib/result-finalizer.so.wasm", "/usr/lib/global-finalizer.so.wasm"};
    for (unsigned i = 0; i < sizeof(invalid) / sizeof(*invalid); i++) {
        fixture *invalid_fixture = create_constructor_fixture();
        check(invalid_fixture != NULL, "mount invalid DSO finalization contract fixture");
        if (!invalid_fixture) continue;
        native_process_capsule *invalid_capsule = native_store_active_capsule(&invalid_fixture->store);
        uint32_t regions = invalid_capsule->region_count;
        const waste_exec_engine *original_owner = invalid_fixture->engine->tables[0]->elements[1].owner;
        check(native_store_load_library(&invalid_fixture->store, invalid[i], &invalid_fixture->error) == -POSIX_ENOEXEC &&
              invalid_fixture->error.status == EXEC_ERROR_FORMAT &&
              !strcmp(invalid_fixture->error.message, i < 3 ?
                  "shared library using scoped exit registrations requires a function __wasm_call_dtors" :
                  "shared-library lifecycle hook must have type () -> ()") &&
              !invalid_capsule->loaded_library_count && !invalid_capsule->loader_error.status &&
              !invalid_fixture->ctors && !invalid_fixture->dtors &&
              invalid_fixture->engine->tables[0]->elements[1].owner == original_owner,
              "invalid finalization contracts fail before constructors/publication without dangling table entries");
        check(regions == invalid_capsule->region_count,
            "invalid lifecycle hooks fail before module region allocation");
        check(drive(invalid_fixture) == EXEC_OK, "a finalization contract rejection leaves the process usable");
        destroy(invalid_fixture);
    }
    fixture *f = create_constructor_fixture();
    check(f != NULL, "mount a DSO whose destructor yields through guest dlclose");
    if (!f) return;
    f->ctor_pin_slot = 0;
    uint32_t load = 0, close = 0;
    check(exec_find_export(f->engine, "load_library", &load, &f->error) == EXEC_OK &&
          exec_find_export(f->engine, "close_library", &close, &f->error) == EXEC_OK,
          "find guest load and close entry points");
    exec_status status = exec_invoke(f->engine, load, NULL, 0,
        &f->result, &f->result_count, &f->error);
    native_process_capsule *capsule = native_store_active_capsule(&f->store);
    native_loaded_library *library = capsule->loaded_library_count ?
        &capsule->loaded_libraries[0] : NULL;
    check(status == EXEC_OK && f->result_count == 1 && f->result.i32 == 1 &&
          library && library->initialized && library->ref_count == 1,
          "publish the initialized library before testing resumable close");
    if (!library || !library->engine) { destroy(f); return; }
    f->dtor_yield = 1;
    memset(&f->error, 0, sizeof(f->error));
    status = exec_invoke(f->engine, close, NULL, 0,
        &f->result, &f->result_count, &f->error);
    exec_global *destructor_runs = NULL;
    int found_counter = exec_find_export_global(library->engine,
        "destructor_runs", &destructor_runs, &f->error) == EXEC_OK;
    check(status == EXEC_YIELD && f->error.yield_reason == EXEC_YIELD_PUMP &&
          library->engine && library->unloading && library->initializing &&
          !library->failed && f->dtors == 1 && found_counter &&
          destructor_runs->value.i32 == 1 && !capsule->loader_error.status,
          "a yielding destructor preserves its owner and suspended dlclose activation");
    f->dtor_yield_released = 1;
    memset(&f->error, 0, sizeof(f->error));
    status = exec_invoke(f->engine, close, NULL, 0,
        &f->result, &f->result_count, &f->error);
    check(status == EXEC_OK && f->result_count == 1 && f->result.i32 == 0 &&
          !library->engine && !library->unloading && f->dtors == 2 &&
          f->dtor_body_runs_seen == 1 && !capsule->loader_error.status,
          "resuming dlclose completes the destructor once and retires the library");
    destroy(f);
}

static void test_library_group_validation(void) {
    const char *paths[] = {"/usr/lib/late-bad-hook.so.wasm",
                           "/usr/lib/late-bad-body.so.wasm"};
    for (unsigned i = 0; i < sizeof(paths) / sizeof(paths[0]); i++) {
        fixture *f = create_constructor_fixture();
        check(f != NULL, "mount a group with a valid dependency and an invalid root");
        if (!f) continue;
        native_process_capsule *capsule = native_store_active_capsule(&f->store);
        uint32_t regions = capsule->region_count;
        uint64_t table_size = f->engine->tables[0]->size;
        const char *diagnostic = i ? "function 0:" : "shared-library lifecycle hook";
        check(native_store_load_library(&f->store, paths[i], &f->error) == -POSIX_ENOEXEC &&
              f->error.status == EXEC_ERROR_FORMAT &&
              !strncmp(f->error.message, diagnostic, strlen(diagnostic)) &&
              !f->yield_ctor_calls && !f->dtors && !capsule->loaded_library_count &&
              capsule->region_count == regions && f->engine->tables[0]->size == table_size &&
              !capsule->loader_error.status,
              "invalid body or hook fails before dependency initialization and reservation");
        memset(&f->error, 0, sizeof(f->error));
        check(!native_store_load_library(&f->store, "/usr/lib/yieldparent.so.wasm", &f->error) &&
              f->yield_ctor_calls == 1 && capsule->loaded_library_count == 3,
              "a valid group can retry after a validation refusal in the same process");
        destroy(f);
    }
}

static void test_library_start_boundary(void) {
    fixture *f = create_constructor_fixture();
    check(f != NULL, "mount dynamic Wasm start fixtures");
    if (!f) return;
    f->ctor_pin_slot = 0;
    native_process_capsule *capsule = native_store_active_capsule(&f->store);
    exec_memory *memory = f->engine->memory;
    exec_table *table = f->engine->tables[0];
    exec_table_element original = table->elements[1];
    uint64_t pages = memory->pages, table_size = table->size, table_max = table->max_size;
    uint32_t regions = capsule->region_count, mappings = memory->mapping_count;
    for (int shared = 0; shared < 2; shared++) {
        char bytes[8] = {0};
        check(exec_memory_write(memory, 200, "initial", 7, NULL) == EXEC_OK &&
              (!shared || exec_memory_mark_shared_pages(memory, 0, 1, NULL) == EXEC_OK) &&
              exec_memory_clear_dirty_pages(memory, 0, 1, NULL) == EXEC_OK,
              "prepare existing bytes and clean backing before a failed library link");
        exec_memory_page *page = memory->page_data[0];
        memset(&f->error, 0, sizeof(f->error));
        check(native_store_load_library(&f->store, "/usr/lib/start-bad-got.so.wasm", &f->error) == -POSIX_ENOEXEC &&
              f->error.status == EXEC_ERROR_NOT_FOUND && !f->yield_ctor_calls &&
              !capsule->loaded_library_count && !capsule->loader_error.status,
              "reject an unresolved GOT before invoking Wasm start or publishing its owner");
        check(memory->pages == pages && memory->mapping_count == mappings &&
              capsule->region_count == regions && memory->page_data[0] == page &&
              !exec_memory_page_is_dirty(memory, 0) &&
              exec_memory_read(memory, 200, bytes, 7, NULL) == EXEC_OK && !strcmp(bytes, "initial"),
              "failed link restores page identity, bytes, dirty flag and region reservation");
        check(table->size == table_size && table->max_size == table_max &&
              table->elements[1].owner == original.owner &&
              table->elements[1].func_idx == original.func_idx,
              "failed link restores table growth, GOT slots and overwritten elements");
    }
    uint32_t load = 0;
    int ready = exec_find_export(f->engine, "load_start_library", &load, &f->error) == EXEC_OK;
    check(ready, "find guest dlopen entry for Wasm start");
    if (ready) {
        f->yield_ctor_wait = 1;
        memset(&f->error, 0, sizeof(f->error));
        exec_status status = exec_invoke(f->engine, load, NULL, 0,
                                         &f->result, &f->result_count, &f->error);
        native_loaded_library *lib = capsule->loaded_library_count ? &capsule->loaded_libraries[0] : NULL;
        exec_global *runs = NULL;
        int suspended = status == EXEC_YIELD && f->error.yield_reason == EXEC_YIELD_PUMP &&
            lib && lib->engine && lib->initializing && !lib->initialized &&
            exec_find_export_global(lib->engine, "start_runs", &runs, NULL) == EXEC_OK;
        check(suspended && runs->value.i32 == 1 && f->yield_ctor_calls == 1 && !f->ctors,
              "Wasm start yields with a stable owner and constructor still pending");
        if (suspended) {
            f->yield_ctor_released = 1;
            memset(&f->error, 0, sizeof(f->error));
            status = exec_invoke(f->engine, load, NULL, 0,
                                 &f->result, &f->result_count, &f->error);
            check(status == EXEC_OK && f->result.i32 == 1 && lib->initialized &&
                  runs->value.i32 == 1 && f->yield_ctor_calls == 2 && f->ctors == 1,
                  "resume the original start body exactly once before invoking constructors");
        }
    }
    destroy(f);

    f = create_constructor_fixture();
    check(f != NULL, "mount trapping Wasm start fixture");
    if (!f) return;
    f->ctor_pin_slot = 0;
    capsule = native_store_active_capsule(&f->store);
    check(native_store_load_library(&f->store, "/usr/lib/start-trap.so.wasm", &f->error) == -POSIX_ENOEXEC &&
          capsule->loader_error.status == EXEC_ERROR_TRAP && f->ctors == 1 &&
          capsule->loaded_library_count == 1 && capsule->loaded_libraries[0].engine &&
          capsule->loaded_libraries[0].failed && !capsule->loaded_libraries[0].initialized,
          "a start trap after guest effects retains the failed image owner");
    destroy(f);
}

static void test_library_group_link_rollback(void) {
    fixture *f = create_constructor_fixture();
    check(f != NULL, "mount a group with real imported memory, table and provider bindings");
    if (!f) return;
    f->ctor_pin_slot = 0;
    native_process_capsule *capsule = native_store_active_capsule(&f->store);
    exec_memory *memory = f->engine->memory;
    exec_table *table = f->engine->tables[0];
    check(!native_store_load_library_with_flags(&f->store,
              "/usr/lib/waste/shared-v1/leafdep.so.wasm", 0, &f->error) &&
          exec_memory_write(memory, 200, "old", 3, &f->error) == EXEC_OK,
          "open a warm provider and initialize the live memory and table state");
    uint32_t regions = capsule->region_count, mappings = memory->mapping_count;
    uint64_t pages = memory->pages, slots = table->size;
    exec_table_element element = table->elements[1];
    native_call_block *calls = native_store_registry(&f->store)->call_blocks;
    table->has_max = 1;
    table->max_size = slots;
    for (int capacity = 0; capacity < 2; capacity++) {
        memset(&f->error, 0, sizeof(f->error));
        const char *root = capacity ? "/usr/lib/stage-fits.so.wasm" : "/usr/lib/stage-failure.so.wasm";
        check(native_store_load_library_with_flags(&f->store, root, 0, &f->error) == -POSIX_ENOEXEC &&
              f->error.status == (capacity ? EXEC_ERROR_RESOURCE : EXEC_ERROR_NOT_FOUND),
              "report a late root relocation failure after staging a dependency");
        char observed[4] = {0};
        check(capsule->loaded_library_count == 1 && capsule->loaded_libraries[0].ref_count == 1 &&
              capsule->region_count == regions && memory->mapping_count == mappings &&
              memory->pages == pages && table->size == slots && table->max_size == slots &&
              table->elements[1].owner == element.owner && table->elements[1].func_idx == element.func_idx &&
              native_store_registry(&f->store)->call_blocks == calls &&
              exec_memory_read(memory, 200, observed, 3, NULL) == EXEC_OK && !strcmp(observed, "old") &&
              !f->yield_ctor_calls && !f->ctors && !capsule->loader_error.status,
              "late group failure restores earlier segments, allocations and warm references without hooks");
    }
    table->max_size = slots + 1;
    memset(&f->error, 0, sizeof(f->error));
    check(!native_store_load_library_with_flags(&f->store, "/usr/lib/stage-fits.so.wasm", 0, &f->error) &&
          capsule->loaded_library_count == 3 && capsule->loaded_libraries[0].ref_count == 2 &&
          capsule->loaded_libraries[2].dependency_count == 2 && table->size == slots + 1 &&
          f->yield_ctor_calls == 1 && f->ctors == 1,
          "retry fits the exact GOT capacity and initializes the group once");
    destroy(f);
}

static void test_library_group_forward_bindings(void) {
    fixture *f = create_constructor_fixture();
    check(f != NULL, "mount parent data and later sibling call fixtures");
    if (!f) return;
    native_process_capsule *capsule = native_store_active_capsule(&f->store);
    uint32_t regions = capsule->region_count;
    uint64_t slots = f->engine->tables[0]->size;
    check(native_store_load_library_with_flags(&f->store, "/usr/lib/forwardwrong.so.wasm", 0, &f->error) ==
              -POSIX_ENOEXEC && f->error.status == EXEC_ERROR_FORMAT &&
          !capsule->loaded_library_count && capsule->region_count == regions &&
          f->engine->tables[0]->size == slots && !capsule->loader_error.status,
          "a wrong typed forward function refuses the whole group before guest code");
    for (unsigned pass = 0; pass < 2; pass++) {
        memset(&f->error, 0, sizeof(f->error));
        int opened = native_store_load_library_with_flags(&f->store,
            "/usr/lib/forwardroot.so.wasm", 0, &f->error) == 0;
        check(opened, "link parent data and later sibling function before initializers");
        if (!opened) break;
        uint32_t root = capsule->loaded_library_count - 1;
        native_loaded_library *leaf = &capsule->loaded_libraries[root - 2];
        waste_exec_engine *engine = capsule->loaded_libraries[root].engine;
        uint32_t entry = 0, address = 0, slot = 0;
        wasm_value result = {0};
        int count = 0;
        check(exec_find_export(engine, "run", &entry, NULL) == EXEC_OK &&
              exec_invoke(engine, entry, NULL, 0, &result, &count, &f->error) == EXEC_OK &&
              count == 1 && result.i32 == 108,
              "call the same sibling directly and indirectly and read parent data");
        check(exec_find_export(leaf->engine, "forward_address", &address, NULL) == EXEC_OK &&
              exec_invoke(leaf->engine, address, NULL, 0, &result, &count, &f->error) == EXEC_OK &&
              !native_store_lookup_symbol(&f->store, root + 1, "forward_fn", 10, &slot) &&
              slot && (uint32_t)result.i32 == slot && leaf->dependency_count == 2 &&
              !leaf->scope_dependency_count,
              "the forward address is canonical and both providers are retained without broadening named lookup");
        check(!native_store_unload_library(&f->store, root) && !leaf->engine &&
              !capsule->loaded_libraries[root - 1].engine && !capsule->loaded_libraries[root].engine,
              "closing the last handle reclaims the group including its parent back-reference");
    }
    destroy(f);
}

static void test_resumable_dependency_destructor(int other_root) {
    fixture *f = create_constructor_fixture();
    check(f != NULL, "mount dependent DSOs for resumable destructor unwind");
    if (!f) return;
    uint32_t load = 0, close = 0, peer_load = 0;
    check(exec_find_export(f->engine, "load_dependent_library", &load,
              &f->error) == EXEC_OK &&
          exec_find_export(f->engine, "close_dependent_library", &close,
              &f->error) == EXEC_OK &&
          exec_find_export(f->engine, other_root ? "load_other_library" : "load_dependent_library",
              &peer_load, &f->error) == EXEC_OK,
          "find dependent-library load and close entry points");
    const char *requested = other_root ? "/usr/lib/otherparent.so.wasm" : "/usr/lib/yieldparent.so.wasm";
    const char *blocked = other_root ? "/usr/lib/waste/shared-v1/yielddep.so.wasm" : requested;
    exec_status status = exec_invoke(f->engine, load, NULL, 0,
        &f->result, &f->result_count, &f->error);
    native_process_capsule *capsule = native_store_active_capsule(&f->store);
    native_loaded_library *provider = capsule->loaded_library_count > 0 ?
        &capsule->loaded_libraries[0] : NULL;
    native_loaded_library *yielding = capsule->loaded_library_count > 1 ?
        &capsule->loaded_libraries[1] : NULL;
    native_loaded_library *parent = capsule->loaded_library_count > 2 ?
        &capsule->loaded_libraries[2] : NULL;
    check(status == EXEC_OK && f->result_count == 1 && f->result.i32 == 3 &&
          provider && provider->engine && yielding && yielding->initialized &&
          parent && parent->initialized && parent->dependency_count == 2,
          "publish the two-provider graph before closing its parent");
    if (!parent || !parent->engine || !yielding || !yielding->engine) {
        destroy(f); return;
    }
    f->dtor_yield = 1;
    memset(&f->error, 0, sizeof(f->error));
    status = exec_invoke(f->engine, close, NULL, 0,
        &f->result, &f->result_count, &f->error);
    check(status == EXEC_YIELD && f->error.yield_reason == EXEC_YIELD_PUMP &&
          parent->engine && parent->unloading && parent->unload_stage == 2 &&
          parent->unload_dependency_cursor == 2 && yielding->engine &&
          yielding->unloading && yielding->initializing && provider->engine &&
          provider->ref_count == 1 && f->dtors == 1,
          "a provider destructor yield preserves the unpublished parent and unwind cursor");
    uint64_t waiter_tid = 0;
    int waiter_status = native_store_create_thread(&f->store, peer_load, NULL, 0,
        8192, 256, &waiter_tid);
    if (!waiter_status)
        waiter_status = native_store_select_thread(&f->store, waiter_tid);
    check(waiter_status == 0 && waiter_tid > 1,
          "create a peer to dlopen the parent while its dependencies unwind");
    if (waiter_status) { destroy(f); return; }
    native_thread_execution *waiter =
        native_process_capsule_find_thread(capsule, waiter_tid);
    memset(&f->error, 0, sizeof(f->error));
    exec_status waiter_first = exec_invoke(f->engine, peer_load, NULL, 0,
        &f->result, &f->result_count, &f->error);
    check(waiter_first == EXEC_YIELD &&
          f->error.yield_reason == EXEC_YIELD_ATOMIC_WAIT && waiter &&
          waiter->library_waiting &&
          waiter->atomic_kind == NATIVE_WORD_WAIT_LOADER &&
          waiter->atomic_state == NATIVE_ATOMIC_WAITING &&
          !strcmp(waiter->library_wait_path, requested) &&
          !strcmp(waiter->library_wait_dependency, blocked),
          "a load waits for teardown of its requested root or a dependency");
    check(native_store_select_thread(&f->store, 1) == 0,
          "restore the unload owner before resuming its destructor");
    f->dtor_yield_released = 1;
    memset(&f->error, 0, sizeof(f->error));
    status = exec_invoke(f->engine, close, NULL, 0,
        &f->result, &f->result_count, &f->error);
    check(status == EXEC_OK && f->result_count == 1 && f->result.i32 == 0 &&
          !parent->engine && !yielding->engine && !provider->engine &&
          !parent->unloading && !yielding->unloading && f->dtors == 2 &&
          !capsule->loader_error.status,
          "resuming the parent close finishes reverse dependency teardown exactly once");
    check(waiter && waiter->atomic_state == NATIVE_ATOMIC_NOTIFIED &&
          native_store_select_thread(&f->store, waiter_tid) == 0,
          "final unload wakes the loader waiter");
    memset(&f->error, 0, sizeof(f->error));
    exec_status waiter_resume = exec_invoke(f->engine, peer_load, NULL, 0,
        &f->result, &f->result_count, &f->error);
    check(waiter_resume == EXEC_OK && f->result_count == 1 &&
          f->result.i32 == 6 && !waiter->library_waiting &&
          capsule->loaded_library_count == 6 &&
          capsule->loaded_libraries[3].engine &&
          capsule->loaded_libraries[4].engine &&
          capsule->loaded_libraries[5].engine &&
          !strcmp(capsule->loaded_libraries[5].path, requested),
          "the awakened caller loads fresh providers and its requested root");
    check(native_store_select_thread(&f->store, 1) == 0,
          "restore the initial thread before process teardown");
    native_store_release_process_libraries(&f->store, capsule);
    destroy(f);
}

static void test_cancelled_dependency_destructor(int pinned, int active_call) {
    fixture *f = create_constructor_fixture();
    check(f != NULL, "mount the interrupted dependency-teardown fixture");
    if (!f) return;
    const char left_path[] = "/usr/lib/waste/shared-v1/leafdep.so.wasm";
    const char parent_path[] = "/usr/lib/yieldparent.so.wasm";
    uint32_t load = 0, close = 0, cancel = 0;
    int ready = exec_find_export(f->engine, "load_dependent_library", &load, &f->error) == EXEC_OK &&
        exec_find_export(f->engine, "close_dependent_library", &close, &f->error) == EXEC_OK &&
        exec_find_export(f->engine, "cancel_thread", &cancel, &f->error) == EXEC_OK &&
        (!pinned || !native_store_load_library(&f->store, left_path, &f->error)) &&
        exec_invoke(f->engine, load, NULL, 0, &f->result, &f->result_count, &f->error) == EXEC_OK &&
        f->result.i32 == 3;
    check(ready, "load a parent and two providers before interrupting reverse teardown");
    if (!ready) { destroy(f); return; }
    native_process_capsule *capsule = native_store_active_capsule(&f->store);
    capsule->is_application = 1;
    native_loaded_library *libraries = capsule->loaded_libraries;
    exec_global *cancel_dtor = NULL;
    ready = exec_find_export_global(libraries[1].engine, "cancel_dtor", &cancel_dtor, NULL) == EXEC_OK;
    check(ready, "enable the provider fixture's destructor cancellation check");
    if (!ready) { destroy(f); return; }
    cancel_dtor->value.i32 = 1;
    int pin = 0;
    if (pinned) {
        uint32_t address = 0;
        if (!native_store_lookup_symbol(&f->store, 2, "dependency_value",
                                       sizeof("dependency_value") - 1, &address))
            pin = native_store_retain_exit_callback(&f->store, f->engine, address,
                                                    libraries[1].memory_base, 0);
        ready = pin > 0 && !native_store_publish_exit_callback(&f->store, (uint32_t)pin);
        check(ready, "publish a scoped callback pin on the provider before closing");
        if (!ready) { destroy(f); return; }
    }
    uint64_t owner = 0, peer = 0, caller = 0;
    uint32_t probe = 0;
    f->dtor_yield = 1;
    ready = !native_store_create_thread(&f->store, close, NULL, 0, 8192, 256, &owner) &&
        !native_store_select_thread(&f->store, owner) &&
        exec_invoke(f->engine, close, NULL, 0, &f->result, &f->result_count, &f->error) == EXEC_YIELD &&
        f->error.yield_reason == EXEC_YIELD_PUMP;
    check(ready && libraries[2].unload_stage == 2 && libraries[2].unload_dependency_cursor == 2 &&
          libraries[1].unloading && f->dtor_body_runs_seen == 1,
          "the importer unpublishes before its last provider destructor suspends");
    if (!ready) { destroy(f); return; }
    if (active_call) {
        f->yield_ctor_wait = 1;
        ready = exec_find_export(libraries[1].engine, "active_probe", &probe, &f->error) == EXEC_OK &&
            !native_store_create_thread(&f->store, load, NULL, 0, 8192, 256, &caller) &&
            !native_store_select_thread(&f->store, caller) &&
            exec_invoke(libraries[1].engine, probe, NULL, 0, &f->result, &f->result_count, &f->error) == EXEC_YIELD &&
            f->error.yield_reason == EXEC_YIELD_PUMP;
        check(ready, "a peer enters the still-published provider and suspends its call");
        if (!ready) { destroy(f); return; }
    }
    ready = !native_store_create_thread(&f->store, load, NULL, 0, 8192, 256, &peer) &&
        !native_store_select_thread(&f->store, peer) &&
        exec_invoke(f->engine, load, NULL, 0, &f->result, &f->result_count, &f->error) == EXEC_YIELD &&
        f->error.yield_reason == EXEC_YIELD_ATOMIC_WAIT;
    check(ready, "a peer parks on the unpublished importer");
    if (!ready) { destroy(f); return; }
    wasm_value argument = {.type = WASM_VALTYPE_I64, .i64 = (int64_t)owner};
    f->dtor_yield_released = 1;
    ready = !native_store_select_thread(&f->store, 1) &&
        exec_invoke(f->engine, cancel, &argument, 1, &f->result, &f->result_count, &f->error) == EXEC_OK &&
        !f->result.i32 && !native_store_select_thread(&f->store, owner) &&
        exec_invoke(f->engine, close, NULL, 0, &f->result, &f->result_count, &f->error) == EXEC_YIELD &&
        f->error.yield_reason == EXEC_YIELD_THREAD_EXIT &&
        !native_store_begin_thread_finalization(&f->store, NULL) &&
        native_store_finish_thread(&f->store, NULL) == 2 + active_call;
    check(ready, "cancel the real guest activation during its provider destructor");
    if (!ready) { destroy(f); return; }
    native_thread_execution *waiter = native_process_capsule_find_thread(capsule, peer);
    check(waiter && waiter->atomic_state == NATIVE_ATOMIC_NOTIFIED && !capsule->loader_error.status &&
          f->dtor_body_runs_seen == 1 && f->dtors == 2,
          "cancellation wakes the waiter without repeating a destructor body or poisoning the process");
    if (pinned || active_call) {
        check(native_store_library_fork_admission(&f->store) == -POSIX_EAGAIN,
              "fork refuses abandoned provider edges while callbacks or active calls retain them");
        check(libraries[1].engine && libraries[2].engine &&
              libraries[0].ref_count == 1u + (uint32_t)pinned && libraries[1].failed && libraries[2].failed,
              "the callback or suspended call defers reclamation and preserves pending edges");
        check(!native_store_select_thread(&f->store, peer) &&
              exec_invoke(f->engine, load, NULL, 0, &f->result, &f->result_count, &f->error) == EXEC_OK &&
              !f->result.i32, "the waiter receives a local failure while a peer still needs the code");
        if (pinned)
            check(!native_store_select_thread(&f->store, 1) && !native_store_release_callback(&f->store, (uint32_t)pin),
                  "release the last callback lease before retrying");
        if (active_call) {
            f->yield_ctor_released = 1;
            check(!native_store_select_thread(&f->store, caller) &&
                  exec_invoke(libraries[1].engine, probe, NULL, 0, &f->result, &f->result_count, &f->error) == EXEC_OK &&
                  f->result_count == 1 && f->result.i32 == 74,
                  "the suspended provider call returns before the load retries");
            check(!native_store_select_thread(&f->store, 1), "restore the main thread to retry the load");
        }
    } else {
        check(!libraries[0].engine && !libraries[1].engine && !libraries[2].engine,
              "reclaim the abandoned close and its unreferenced hookless dependency");
        check(!native_store_select_thread(&f->store, peer), "schedule the waiter after reclamation");
    }
    memset(&f->error, 0, sizeof(f->error));
    ready = exec_invoke(f->engine, load, NULL, 0, &f->result, &f->result_count, &f->error) == EXEC_OK &&
        f->result.i32 > 3;
    check(ready && !libraries[1].engine && !libraries[2].engine && f->dtors == 2 &&
          (pinned ? libraries[0].engine && libraries[0].ref_count == 2 : !libraries[0].engine),
          "fresh same-path load releases old edges once, preserves outside handles and skips abandoned hooks");
    if (ready) {
        native_loaded_library *fresh = native_store_find_library(&f->store, "yieldparent");
        check(fresh && !strcmp(fresh->path, parent_path) && fresh->initialized,
              "the replacement owns a new initialized graph");
    }
    destroy(f);
}

typedef enum {
    RESUME_CLOSE, RESUME_CLOSE_WITH_ACTIVE_CALL, CANCEL_RESUMED_CLOSE,
    CANCEL_AFTER_GROUP_RELEASE
} interrupted_close_schedule;

static void test_resume_interrupted_close(int cyclic, interrupted_close_schedule schedule) {
    fixture *f = create_constructor_fixture();
    check(f != NULL, "mount a close with an unstarted provider destructor");
    if (!f) return;
    const char root_path[] = "/usr/lib/recover.so.wasm";
    const char late_path[] = "/usr/lib/waste/shared-v1/latedtor.so.wasm";
    native_process_capsule *capsule = native_store_active_capsule(&f->store);
    capsule->is_application = 1;
    uint32_t load = 0, close = 0, cancel = 0;
    int ready = (!cyclic || append_needed_dependency(f, late_path, root_path)) &&
        exec_find_export(f->engine, "load_recovery_library", &load, NULL) == EXEC_OK &&
        exec_find_export(f->engine, "close_handle", &close, NULL) == EXEC_OK &&
        exec_find_export(f->engine, "cancel_thread", &cancel, NULL) == EXEC_OK &&
        exec_invoke(f->engine, load, NULL, 0, &f->result, &f->result_count, &f->error) == EXEC_OK &&
        f->result.i32 == 4;
    check(ready, "load the graph with a pending destructor and a last-listed leaf");
    if (!ready) { destroy(f); return; }
    native_loaded_library *libraries = capsule->loaded_libraries;
    native_loaded_library *late = native_store_find_library(&f->store, "latedtor");
    native_loaded_library *interrupted = native_store_find_library(&f->store, "yielddep");
    native_loaded_library *leaf = native_store_find_library(&f->store, "leafdep");
    native_loaded_library *root = &libraries[3];
    exec_global *cancel_dtor = NULL, *late_runs = NULL;
    ready = late && interrupted && leaf &&
        exec_find_export_global(interrupted->engine, "cancel_dtor", &cancel_dtor, NULL) == EXEC_OK &&
        exec_find_export_global(late->engine, "destructor_runs", &late_runs, NULL) == EXEC_OK;
    check(ready, "identify the pending and interrupted hooks");
    if (!ready) { destroy(f); return; }
    cancel_dtor->value.i32 = 1;
    if (schedule == CANCEL_AFTER_GROUP_RELEASE) {
        ready = !native_store_load_library(&f->store, interrupted->path, &f->error) &&
            interrupted->ref_count == 2;
        check(ready, "retain an outside provider across cyclic close admission");
        if (!ready) { destroy(f); return; }
    }
    f->dtor_yield = 1;
    uint64_t owner = 0, successor = 0;
    wasm_value handle = {.type = WASM_VALTYPE_I32, .i32 = 4};
    ready = !native_store_create_thread(&f->store, close, &handle, 1, 8192, 256, &owner) &&
        !native_store_select_thread(&f->store, owner) &&
        exec_invoke(f->engine, close, &handle, 1, &f->result, &f->result_count, &f->error) == EXEC_YIELD &&
        f->error.yield_reason == EXEC_YIELD_PUMP && f->dtor_body_runs_seen == 1;
    if (schedule == CANCEL_AFTER_GROUP_RELEASE) {
        ready = ready && root->unload_group_count == 3 && !interrupted->unloading &&
            late_runs->value.i32 == 1 && !native_store_select_thread(&f->store, 1) &&
            !native_store_unload_library(&f->store, (uint32_t)(interrupted - libraries)) &&
            interrupted->ref_count == 1 && !native_store_select_thread(&f->store, owner);
        check(ready, "drop the outside handle while an admitted cycle member's hook is suspended");
        if (!ready) { destroy(f); return; }
        f->dtor_yield_owner = interrupted->engine;
        ready = exec_invoke(f->engine, close, &handle, 1, &f->result, &f->result_count,
                            &f->error) == EXEC_YIELD && f->error.yield_reason == EXEC_YIELD_PUMP &&
            root->unload_stage == 2 && root->unload_dependency_cursor == 2 &&
            leaf->engine && !leaf->ref_count && interrupted->unloading && f->dtors == 3;
        check(ready, "the unpublished cycle has committed an internal release before the outside hook waits");
    } else {
        check(ready && interrupted->unloading && !late_runs->value.i32,
              "the first destructor parks before the later provider starts");
        check(cyclic ? root->unload_group_count == 4 && root->unload_group_cursor == 2 :
              !leaf->engine && root->unload_dependency_cursor == 2,
              "the cursor records earlier completed group members or the retired leaf");
    }
    if (!ready) { destroy(f); return; }
    ready = !native_store_create_thread(&f->store, load, NULL, 0, 8192, 256, &successor) &&
        !native_store_select_thread(&f->store, successor) &&
        exec_invoke(f->engine, load, NULL, 0, &f->result, &f->result_count, &f->error) == EXEC_YIELD &&
        f->error.yield_reason == EXEC_YIELD_ATOMIC_WAIT;
    check(ready, "a same-path caller waits behind the original close");
    if (!ready) { destroy(f); return; }
    wasm_value tid = {.type = WASM_VALTYPE_I64, .i64 = (int64_t)owner};
    f->dtor_yield_released = 1;
    ready = !native_store_select_thread(&f->store, 1) &&
        exec_invoke(f->engine, cancel, &tid, 1, &f->result, &f->result_count, &f->error) == EXEC_OK &&
        !f->result.i32 && !native_store_select_thread(&f->store, owner) &&
        exec_invoke(f->engine, close, &handle, 1, &f->result, &f->result_count, &f->error) == EXEC_YIELD &&
        f->error.yield_reason == EXEC_YIELD_THREAD_EXIT &&
        !native_store_begin_thread_finalization(&f->store, NULL) &&
        native_store_finish_thread(&f->store, NULL) == 2;
    if (schedule == CANCEL_AFTER_GROUP_RELEASE) {
        check(ready && !root->engine && !leaf->engine && !late->engine && !interrupted->engine &&
              f->dtors == 4 && !capsule->loader_error.status,
              "canceling the outside hook retires the cycle after its committed release");
        check(ready && !native_store_select_thread(&f->store, successor) &&
              exec_invoke(f->engine, load, NULL, 0, &f->result, &f->result_count, &f->error) == EXEC_OK &&
              f->result.i32 == 8 && f->dtors == 4,
              "the waiter reloads the former cycle without reentering its teardown");
        destroy(f);
        return;
    }
    check(ready && late->engine && !late_runs->value.i32 && f->dtors == 2 &&
          !capsule->loader_error.status, "cancel the old owner and keep the unstarted hook");
    if (!ready || !late->engine) { destroy(f); return; }
    native_thread_execution *waiter = native_process_capsule_find_thread(capsule, successor);
    check(waiter && waiter->atomic_state == NATIVE_ATOMIC_NOTIFIED,
          "retiring the old owner notifies the same-path caller");
    int child = 0;
    native_store_checkpoint checkpoint = {0};
    exec_error snapshot_error = {0};
    check(!native_store_select_thread(&f->store, 1) &&
          native_store_fork_process(&f->store, &child) == -POSIX_EBUSY && !child &&
          native_store_checkpoint_capture(&f->store, &checkpoint, &snapshot_error) == EXEC_ERROR_UNSUPPORTED &&
          !strcmp(snapshot_error.message, "checkpointing loader teardown is unsupported"),
          "an ownerless close journal cannot be copied into a fork or checkpoint");
    native_store_checkpoint_destroy(&checkpoint);
    check_loader_fork_refusal(f, POSIX_EAGAIN);
    if (schedule == CANCEL_RESUMED_CLOSE) {
        ready = exec_find_export_global(late->engine, "cancel_dtor", &cancel_dtor, NULL) == EXEC_OK;
        check(ready, "enable cancellation in the successor's destructor");
        if (!ready) { destroy(f); return; }
        cancel_dtor->value.i32 = 1;
    }
    f->dtor_yield_released = 0;
    ready = !native_store_select_thread(&f->store, successor) &&
        exec_invoke(f->engine, load, NULL, 0, &f->result, &f->result_count, &f->error) == EXEC_YIELD &&
        f->error.yield_reason == EXEC_YIELD_PUMP;
    check(ready && root->unloader_tid == successor && late->unloader_tid == successor &&
          late_runs->value.i32 == 1 && f->dtors == 3,
          "the successor starts only the pending hook and owns its suspended frame");
    if (!ready) { destroy(f); return; }
    check_loader_fork_refusal(f, POSIX_EDEADLK);
    ready = !native_store_select_thread(&f->store, 1);
    if (ready) check_loader_fork_refusal(f, POSIX_EAGAIN);
    if (schedule == CANCEL_RESUMED_CLOSE) {
        tid.i64 = (int64_t)successor;
        ready = ready && exec_invoke(f->engine, cancel, &tid, 1, &f->result,
                                     &f->result_count, &f->error) == EXEC_OK && !f->result.i32;
        check(ready, "request cancellation of the successor during the new hook");
    }
    ready = ready &&
        exec_invoke(f->engine, load, NULL, 0, &f->result, &f->result_count, &f->error) == EXEC_YIELD &&
        f->error.yield_reason == EXEC_YIELD_ATOMIC_WAIT;
    check(ready, "another caller waits for the successor's destructor");
    if (!ready) { destroy(f); return; }
    uint64_t caller = 0;
    uint32_t probe = 0;
    if (schedule == RESUME_CLOSE_WITH_ACTIVE_CALL) {
        f->yield_ctor_wait = 1;
        ready = exec_find_export(late->engine, "active_probe", &probe, NULL) == EXEC_OK &&
            !native_store_create_thread(&f->store, load, NULL, 0, 8192, 256, &caller) &&
            !native_store_select_thread(&f->store, caller) &&
            exec_invoke(late->engine, probe, NULL, 0, &f->result, &f->result_count, &f->error) == EXEC_YIELD &&
            f->error.yield_reason == EXEC_YIELD_PUMP;
        check(ready, "a peer suspends inside the pending provider before its destructor finishes");
        if (!ready) { destroy(f); return; }
    }
    f->dtor_yield_released = 1;
    if (native_store_select_thread(&f->store, successor)) { destroy(f); return; }
    exec_status resumed = exec_invoke(f->engine, load, NULL, 0, &f->result, &f->result_count, &f->error);
    if (schedule == CANCEL_RESUMED_CLOSE) {
        ready = resumed == EXEC_YIELD && f->error.yield_reason == EXEC_YIELD_THREAD_EXIT &&
            !native_store_begin_thread_finalization(&f->store, NULL) &&
            native_store_finish_thread(&f->store, NULL) == 1;
        check(ready && !root->engine && !late->engine && f->dtors == 4,
              "cancel the successor and retire both abandoned hooks without running either again");
    } else if (schedule == RESUME_CLOSE_WITH_ACTIVE_CALL) {
        ready = resumed == EXEC_OK && !f->result.i32 && late->engine &&
            late->unload_stage == 1 && !late->unloading && f->dtors == 4;
        check(ready, "a busy provider keeps its completed hook stage for a later retry");
        if (!ready) { destroy(f); return; }
        f->yield_ctor_released = 1;
        ready = !native_store_select_thread(&f->store, caller) &&
            exec_invoke(late->engine, probe, NULL, 0, &f->result, &f->result_count, &f->error) == EXEC_OK &&
            f->result.i32 == 75;
        check(ready, "the peer's provider call completes before the old graph is retired");
    } else {
        check(resumed == EXEC_OK && f->result.i32 == 8 && !root->engine,
              "the successor completes its close and loads a fresh root");
    }
    ready = !native_store_select_thread(&f->store, 1) &&
        exec_invoke(f->engine, load, NULL, 0, &f->result, &f->result_count, &f->error) == EXEC_OK &&
        f->result.i32 == 8;
    check(ready && !root->engine && !late->engine && !interrupted->engine &&
          !leaf->engine && f->dtors == 4 && f->dtor_body_runs_seen == 1 &&
          !capsule->loader_error.status,
          "a waiting caller loads the new graph after every old provider retires");
    check(ready && libraries[7].ref_count == 1u + (schedule == RESUME_CLOSE) + (uint32_t)cyclic &&
          libraries[4].ref_count == 1 && libraries[5].ref_count == 1 && libraries[6].ref_count == 1,
          "the fresh graph retains exactly one reference to each provider");
    destroy(f);
}

static void test_abandoned_library_destructor(void) {
    fixture *f = create_constructor_fixture();
    check(f != NULL, "mount a destructor fixture for owner-thread removal");
    if (!f) return;
    f->ctor_pin_slot = 0;
    uint32_t load = 0, close = 0;
    check(exec_find_export(f->engine, "load_library", &load, &f->error) == EXEC_OK &&
          exec_find_export(f->engine, "close_library", &close, &f->error) == EXEC_OK &&
          exec_invoke(f->engine, load, NULL, 0, &f->result,
              &f->result_count, &f->error) == EXEC_OK,
          "initialize the library before moving dlclose to a removable peer");
    native_process_capsule *capsule = native_store_active_capsule(&f->store);
    native_loaded_library *library = capsule->loaded_library_count ?
        &capsule->loaded_libraries[0] : NULL;
    uint64_t owner_tid = 0;
    int create_status = native_store_create_thread(&f->store, close, NULL, 0,
        8192, 256, &owner_tid);
    if (!create_status)
        create_status = native_store_select_thread(&f->store, owner_tid);
    check(library && library->engine && create_status == 0,
          "create a peer to own the close continuation");
    if (!library || !library->engine || create_status) { destroy(f); return; }
    f->dtor_yield = 1;
    memset(&f->error, 0, sizeof(f->error));
    exec_status status = exec_invoke(f->engine, close, NULL, 0,
        &f->result, &f->result_count, &f->error);
    check(status == EXEC_YIELD && library->unloading &&
          library->unloader_tid == owner_tid && f->dtors == 1,
          "peer destructor suspends with its owning TID recorded");
    check(native_store_select_thread(&f->store, 1) == 0 &&
          native_store_remove_thread(&f->store, owner_tid) == 0 &&
          library->failed && !library->unloading && !library->initializing &&
          capsule->loader_error.status == EXEC_ERROR_UNSUPPORTED,
          "removing the destructor owner makes partial teardown terminal");
    check_loader_fork_refusal(f, POSIX_EAGAIN);
    native_store_release_process_libraries(&f->store, capsule);
    check(f->dtors == 1 && !library->engine,
          "process teardown releases the abandoned image without rerunning its destructor");
    destroy(f);
}

static void test_resumable_library_constructor(void) {
    fixture *f = create_constructor_fixture();
    check(f != NULL, "mount a DSO whose constructor blocks during guest dlopen");
    if (!f) return;
    uint32_t load = 0;
    exec_global *constructor_runs = NULL;
    check(exec_find_export(f->engine, "load_library", &load, &f->error) == EXEC_OK,
          "find the guest dlopen entry point");
    f->ctor_wait = 1;
    exec_status status = exec_invoke(f->engine, load, NULL, 0,
        &f->result, &f->result_count, &f->error);
    native_process_capsule *capsule = native_store_active_capsule(&f->store);
    native_loaded_library *library = capsule->loaded_library_count ?
        &capsule->loaded_libraries[0] : NULL;
    native_library_load_transaction *load_transaction = NULL;
    for (uint32_t i = 0; i < NATIVE_LOADED_LIBRARY_MAX; i++) {
        native_library_load_transaction *candidate =
            &f->store.library_load_transactions[i];
        if (candidate->active && candidate->capsule == capsule &&
            !strcmp(candidate->path, "/usr/lib/constructor.so.wasm"))
            load_transaction = candidate;
    }
    int found_constructor_runs = library && library->engine &&
        exec_find_export_global(library->engine, "constructor_runs",
            &constructor_runs, &f->error) == EXEC_OK;
    check(found_constructor_runs, "find the guest constructor body counter");
    check(status == EXEC_YIELD && f->error.yield_reason == EXEC_YIELD_PUMP &&
          library && library->engine && library->initializing &&
          !library->initialized && library->initialization_stage == 1 &&
          library->initializer_caller == f->engine &&
          library->initializer_token != 0 && f->ctors == 1 &&
          found_constructor_runs && constructor_runs->value.i32 == 1 &&
          load_transaction && load_transaction->dlopen_flags == 1 &&
          capsule->loader_error.status == EXEC_OK,
          "constructor wait retains RTLD_LAZY with its published owner and activation");
    if (!library || !library->engine || !load_transaction) { destroy(f); return; }
    native_library_load_activation saved_activation = f->store.library_load_activation;
    f->store.library_load_activation = (native_library_load_activation){
        .caller = load_transaction->caller, .depth = load_transaction->depth,
        .dlopen_flags = 2, .tid = load_transaction->tid,
        .token = load_transaction->token, .active = 1
    };
    check(native_store_load_library_with_flags(&f->store, load_transaction->path,
              0, &f->error) == -POSIX_EINVAL && load_transaction->active &&
          library->initializing && capsule->loader_error.status == EXEC_OK,
          "a resumed load rejects mismatched RTLD flags without discarding its continuation");
    f->store.library_load_activation = saved_activation;
    f->ctor_wait_released = 1;
    memset(&f->error, 0, sizeof(f->error));
    status = exec_invoke(f->engine, load, NULL, 0,
        &f->result, &f->result_count, &f->error);
    check(status == EXEC_OK && f->result_count == 1 && f->result.i32 == 1 &&
          library->initialized && !library->initializing &&
          library->initialization_stage == 2 && library->ref_count == 1 &&
          f->ctors == 2 && found_constructor_runs &&
          constructor_runs->value.i32 == 1 &&
          capsule->loader_error.status == EXEC_OK,
          "resuming the same stateful dlopen activation completes initialization once");
    native_store_release_process_libraries(&f->store, capsule);
    check(f->dtors == 1 && !capsule->loaded_libraries[0].engine,
          "process teardown finalizes a completed resumed constructor once");
    destroy(f);
}

static void test_startup_global_group(void) {
    fixture *f = create_constructor_fixture();
    check(f != NULL, "create startup dependency-group fixture");
    if (!f) return;
    f->store.exec_preparing = 1;
    int loaded = native_store_load_library(&f->store, "/usr/lib/yieldparent.so.wasm", &f->error);
    f->store.exec_preparing = 0;
    native_process_capsule *capsule = native_store_active_capsule(&f->store);
    int prepared = !loaded && capsule->loaded_library_count == 3;
    for (uint32_t i = 0; i < capsule->loaded_library_count; i++) {
        native_loaded_library *library = &capsule->loaded_libraries[i];
        prepared &= library->global_scope && !library->global_requested &&
            !library->initialized && library->initialization_stage == 1;
    }
    check(prepared && !f->yield_ctor_calls,
          "an isolated prepared image exposes its whole startup group after relocation and before constructors");
    exec_status initialized = native_store_initialize_libraries(&f->store, &f->error);
    int ready = initialized == EXEC_OK && !capsule->loader_error.status;
    for (uint32_t i = 0; i < capsule->loaded_library_count; i++)
        ready &= capsule->loaded_libraries[i].initialized && capsule->loaded_libraries[i].global_scope;
    check(ready && f->yield_ctor_calls == 1,
          "startup constructors complete once without losing transitive visibility");
    destroy(f);
}

static void test_resumable_dependency_constructor(void) {
    fixture *f = create_constructor_fixture();
    check(f != NULL, "mount a parent DSO with a yielding dependent constructor");
    if (!f) return;
    uint32_t load = 0;
    check(exec_find_export(f->engine, "load_dependent_library", &load,
          &f->error) == EXEC_OK, "find the dependent DSO load entry point");
    f->yield_ctor_wait = 1;
    exec_status status = exec_invoke(f->engine, load, NULL, 0,
        &f->result, &f->result_count, &f->error);
    native_process_capsule *capsule = native_store_active_capsule(&f->store);
    native_loaded_library *prerequisite = capsule->loaded_library_count > 0 ?
        &capsule->loaded_libraries[0] : NULL;
    native_loaded_library *dependency = capsule->loaded_library_count > 1 ?
        &capsule->loaded_libraries[1] : NULL;
    native_library_load_transaction *parent_transaction = NULL;
    for (uint32_t i = 0; i < NATIVE_LOADED_LIBRARY_MAX; i++) {
        native_library_load_transaction *candidate =
            &f->store.library_load_transactions[i];
        if (candidate->active &&
            !strcmp(candidate->path, "/usr/lib/yieldparent.so.wasm"))
            parent_transaction = candidate;
    }
    native_loaded_library *staged_parent = capsule->loaded_library_count > 2 ?
        &capsule->loaded_libraries[2] : NULL;
    exec_global *constructor_runs = NULL;
    int found_counter = dependency && dependency->engine &&
        exec_find_export_global(dependency->engine, "constructor_runs",
            &constructor_runs, &f->error) == EXEC_OK;
    uint32_t pending_address = 0;
    check(status == EXEC_YIELD && f->error.yield_reason == EXEC_YIELD_PUMP &&
          capsule->loaded_library_count == 3 && prerequisite && prerequisite->initialized &&
          prerequisite->ref_count == 1 && dependency && dependency->engine &&
          dependency->initializing && !dependency->initialized &&
          !dependency->global_scope && !prerequisite->global_scope &&
          dependency->initializer_caller == f->engine &&
          dependency->initializer_token != 0 && f->yield_ctor_calls == 1 && found_counter &&
          constructor_runs->value.i32 == 1 && parent_transaction &&
          parent_transaction->plan && parent_transaction->dlopen_flags == 257 &&
          staged_parent && staged_parent->engine && staged_parent->staged &&
          !staged_parent->initialized && staged_parent->global_requested &&
          staged_parent->dependency_count == 2 && staged_parent->dependency_handles[0] == 1 &&
          staged_parent->dependency_handles[1] == 2 &&
          native_store_unload_library(&f->store, 2) == -POSIX_EBUSY &&
          !native_registered_module(&f->store, "yieldparent") &&
          native_store_lookup_symbol(&f->store, 3, "parent_value", 12, &pending_address) == -POSIX_EINVAL &&
          !capsule->loader_error.status,
          "a dependency yield preserves global intent without exposing an unfinished load group");
    int fork_pid = 0;
    native_store_checkpoint checkpoint;
    native_store_checkpoint_init(&checkpoint);
    exec_error checkpoint_error = {0};
    check(native_store_exec_threads_ready(&f->store) == -POSIX_EBUSY &&
          native_store_fork_process(&f->store, &fork_pid) == -POSIX_EBUSY &&
          native_store_checkpoint_capture(&f->store, &checkpoint,
              &checkpoint_error) == EXEC_ERROR_UNSUPPORTED && !checkpoint.impl,
          "a suspended loader transaction rejects exec, fork and checkpoint snapshots");
    native_store_checkpoint_destroy(&checkpoint);
    if (!dependency || !dependency->engine) { destroy(f); return; }
    uint64_t waiter_tid = 0;
    int waiter_status = native_store_create_thread(&f->store, load, NULL, 0,
        8192, 256, &waiter_tid);
    if (!waiter_status)
        waiter_status = native_store_select_thread(&f->store, waiter_tid);
    check(waiter_status == 0 && waiter_tid > 1,
          "create a peer thread to open the DSO while its dependency initializes");
    if (waiter_status) { destroy(f); return; }
    memset(&f->error, 0, sizeof(f->error));
    exec_status waiter_first = exec_invoke(f->engine, load, NULL, 0,
        &f->result, &f->result_count, &f->error);
    native_thread_execution *waiter =
        native_process_capsule_find_thread(capsule, waiter_tid);
    check(waiter_first == EXEC_YIELD &&
          f->error.yield_reason == EXEC_YIELD_ATOMIC_WAIT && waiter &&
          waiter->library_waiting &&
          waiter->atomic_kind == NATIVE_WORD_WAIT_LOADER &&
          waiter->atomic_state == NATIVE_ATOMIC_WAITING &&
          !strcmp(waiter->library_wait_path, "/usr/lib/yieldparent.so.wasm"),
          "the competing thread parks on the same path without starting a second initializer");
    check(native_store_select_thread(&f->store, 1) == 0,
          "restore the constructor owner to finish its dependency transaction");
    f->yield_ctor_released = 1;
    memset(&f->error, 0, sizeof(f->error));
    status = exec_invoke(f->engine, load, NULL, 0,
        &f->result, &f->result_count, &f->error);
    native_loaded_library *parent = capsule->loaded_library_count > 2 ?
        &capsule->loaded_libraries[2] : NULL;
    check(status == EXEC_OK && f->result_count == 1 && f->result.i32 == 3 &&
          capsule->loaded_library_count == 3 && prerequisite->ref_count == 1 &&
          dependency->initialized &&
          !dependency->initializing && dependency->initialization_stage == 2 &&
          dependency->ref_count == 1 && dependency->global_scope &&
          f->yield_ctor_calls == 2 && found_counter &&
          constructor_runs->value.i32 == 1 && parent && parent->initialized &&
          parent->dependency_count == 2 && parent->dependency_handles[0] == 1 &&
          parent->dependency_handles[1] == 2 && parent->global_scope &&
          parent_transaction && !parent_transaction->active &&
          !capsule->loader_error.status,
          "resuming a dependency completes its parent without repeating the constructor body");
    check(waiter && waiter->atomic_state == NATIVE_ATOMIC_NOTIFIED &&
          native_store_select_thread(&f->store, waiter_tid) == 0,
          "publishing the parent wakes its same-path loader waiter");
    memset(&f->error, 0, sizeof(f->error));
    exec_status waiter_resume = exec_invoke(f->engine, load, NULL, 0,
        &f->result, &f->result_count, &f->error);
    check(waiter_resume == EXEC_OK && f->result_count == 1 && f->result.i32 == 3 &&
          parent && parent->ref_count == 2 && !waiter->library_waiting &&
          waiter->atomic_state == NATIVE_ATOMIC_IDLE && f->yield_ctor_calls == 2,
          "the waiting caller receives the ready handle and shares its reference count");
    check(native_store_select_thread(&f->store, 1) == 0,
          "restore the initial thread before process teardown");
    native_store_release_process_libraries(&f->store, capsule);
    check(f->dtors == 1 && !capsule->loaded_libraries[0].engine &&
          !capsule->loaded_libraries[1].engine &&
          !capsule->loaded_libraries[2].engine,
          "teardown finalizes the resumed dependency and parent in order");
    destroy(f);
}

static void test_overlapping_library_plans(void) {
    fixture *f = create_constructor_fixture();
    check(f != NULL, "create overlapping source-plan scheduling fixture");
    if (!f) return;
    uint32_t load = 0, other = 0;
    check(exec_find_export(f->engine, "load_dependent_library", &load, &f->error) == EXEC_OK &&
          exec_find_export(f->engine, "load_other_library", &other, &f->error) == EXEC_OK,
          "find distinct roots sharing a planned dependency");
    f->yield_ctor_wait = 1;
    exec_status status = exec_invoke(f->engine, load, NULL, 0,
        &f->result, &f->result_count, &f->error);
    native_process_capsule *capsule = native_store_active_capsule(&f->store);
    check(status == EXEC_YIELD && !f->store.library_group_plan &&
          native_store_library_wait_owner(&f->store, 2,
              "/usr/lib/waste/shared-v1/leafdep.so.wasm") == 1,
          "a yielded group reserves even its completed new dependency until group release");
    uint64_t tid = 0;
    int ready = !native_store_create_thread(&f->store, other, NULL, 0, 8192, 256, &tid) &&
                !native_store_select_thread(&f->store, tid);
    check(ready, "select a competing distinct-root loader");
    if (!ready) { destroy(f); return; }
    memset(&f->error, 0, sizeof(f->error));
    status = exec_invoke(f->engine, other, NULL, 0,
        &f->result, &f->result_count, &f->error);
    native_thread_execution *waiter = native_process_capsule_find_thread(capsule, tid);
    check(status == EXEC_YIELD && f->error.yield_reason == EXEC_YIELD_ATOMIC_WAIT &&
          waiter && waiter->library_waiting && waiter->atomic_state == NATIVE_ATOMIC_WAITING &&
          !strcmp(waiter->library_wait_path, "/usr/lib/otherparent.so.wasm") &&
          !strcmp(waiter->library_wait_dependency, "/usr/lib/waste/shared-v1/leafdep.so.wasm") &&
          !f->store.library_group_plan && capsule->loaded_library_count == 3,
          "overlapping root parks with separate requested and blocking dependency identities");
    check(!native_store_select_thread(&f->store, 1), "restore overlapping group's owner");
    f->yield_ctor_released = 1;
    memset(&f->error, 0, sizeof(f->error));
    status = exec_invoke(f->engine, load, NULL, 0,
        &f->result, &f->result_count, &f->error);
    check(status == EXEC_OK && f->result.i32 == 3 && waiter &&
          waiter->atomic_state == NATIVE_ATOMIC_NOTIFIED &&
          !native_store_library_wait_owner(&f->store, tid,
              "/usr/lib/waste/shared-v1/leafdep.so.wasm"),
          "last plan release wakes an overlapping root by its blocking dependency");
    check(!native_store_select_thread(&f->store, tid), "resume overlapping-root waiter");
    memset(&f->error, 0, sizeof(f->error));
    status = exec_invoke(f->engine, other, NULL, 0,
        &f->result, &f->result_count, &f->error);
    check(status == EXEC_OK && f->result.i32 == 4 && capsule->loaded_library_count == 4 &&
          capsule->loaded_libraries[0].ref_count == 2 && capsule->loaded_libraries[1].ref_count == 2 &&
          !waiter->library_waiting && !waiter->library_wait_dependency[0] &&
          f->yield_ctor_calls == 2 && !f->store.library_group_plan,
          "overlapping roots share initialized providers once and clear the dependency wait identity");
    check(!native_store_select_thread(&f->store, 1), "restore owner before overlapping teardown");
    native_store_release_process_libraries(&f->store, capsule);
    check(f->dtors == 1, "overlapping groups finalize their shared dependency once");
    destroy(f);
}

static void test_competing_constructor_loads(unsigned actors, int bridge, int cancel_actor) {
    static const char *const paths[] = {
        "/usr/lib/enter-a.so.wasm", "/usr/lib/enter-b.so.wasm", "/usr/lib/enter-c.so.wasm",
        "/usr/lib/enter-bridge.so.wasm"
    };
    fixture *f = create_constructor_fixture();
    check(f != NULL, "mount a process for competing reentrant constructors");
    if (!f) return;
    native_process_capsule *capsule = native_store_active_capsule(&f->store);
    capsule->is_application = 1;
    uint32_t load = 0, cancel = 0;
    int ready = exec_find_export(f->engine, "load_path", &load, NULL) == EXEC_OK &&
        exec_find_export(f->engine, "cancel_thread", &cancel, NULL) == EXEC_OK;
    for (unsigned i = 0; ready && i < 4; i++)
        ready = exec_memory_write(f->engine->memory, 1024 + 128 * i, paths[i], strlen(paths[i]), NULL) == EXEC_OK;
    if (bridge)
        ready = ready && mount_fixture_library(f, paths[3], "(module)") &&
            append_needed_dependency(f, paths[3], paths[1]);
    for (unsigned i = 0; ready && i < actors; i++) {
        unsigned target = bridge && !i ? 3 : (i + 1) % actors;
        char wat[2048];
        int length = snprintf(wat, sizeof(wat),
            "(module (import \"env\" \"memory\" (memory 1 32768 shared))"
            " (import \"lifecycle\" \"yield_ctor\" (func $pause (result i32)))"
            " (import \"waste_kernel\" \"dlopen_v1\" (func $open (param i32 i32 i32) (result i32)))"
            " (import \"waste_kernel\" \"dlclose_v1\" (func $close (param i32) (result i32)))"
            " (import \"waste_kernel\" \"thread_testcancel_v1\" (func $testcancel (result i32)))"
            " (import \"waste_kernel\" \"thread_exit_v1\" (func $exit (param i32)))"
            " (global $runs (export \"runs\") (mut i32) (i32.const 0))"
            " (global $nested (export \"nested\") (mut i32) (i32.const -1))"
            " (func (export \"__wasm_call_ctors\")"
            "  global.get $runs i32.const 1 i32.add global.set $runs"
            "  call $pause drop i32.const %u i32.const %zu i32.const 257 call $open global.set $nested"
            "  call $testcancel if"
            "   global.get $nested if global.get $nested call $close drop end"
            "   i32.const -1 call $exit end))",
            1024 + 128 * target, strlen(paths[target]));
        ready = length > 0 && (size_t)length < sizeof(wat) && mount_fixture_library(f, paths[i], wat);
    }
    check(ready, "build independent source plans with constructor-only reentry");
    if (!ready) { destroy(f); return; }
    uint64_t tids[3] = {0};
    wasm_value args[3][2] = {0};
    exec_global *nested[3] = {0}, *runs[3] = {0};
    f->yield_ctor_wait = 1;
    for (unsigned i = 0; i < actors; i++) {
        args[i][0] = (wasm_value){.type = WASM_VALTYPE_I32, .i32 = (int32_t)(1024 + 128 * i)};
        args[i][1] = (wasm_value){.type = WASM_VALTYPE_I32, .i32 = (int32_t)strlen(paths[i])};
        ready = !native_store_create_thread(&f->store, load, args[i], 2, 8192, 256, &tids[i]) &&
            !native_store_select_thread(&f->store, tids[i]) &&
            exec_invoke(f->engine, load, args[i], 2, &f->result, &f->result_count, &f->error) == EXEC_YIELD &&
            f->error.yield_reason == EXEC_YIELD_PUMP && capsule->loaded_library_count == i + 1;
        if (ready) {
            native_loaded_library *lib = &capsule->loaded_libraries[i];
            ready = lib->initializing && lib->initializer_tid == tids[i] &&
                exec_find_export_global(lib->engine, "runs", &runs[i], NULL) == EXEC_OK &&
                exec_find_export_global(lib->engine, "nested", &nested[i], NULL) == EXEC_OK &&
                runs[i]->value.i32 == 1 && nested[i]->value.i32 == -1;
        }
        check(ready, "each thread owns a different unpublished initializer before reentry");
        if (!ready) { destroy(f); return; }
    }
    f->yield_ctor_released = 1;
    for (unsigned i = 0; i + 1 < actors; i++) {
        native_thread_execution *thread = native_process_capsule_find_thread(capsule, tids[i]);
        ready = !native_store_select_thread(&f->store, tids[i]) &&
            exec_invoke(f->engine, load, args[i], 2, &f->result, &f->result_count, &f->error) == EXEC_YIELD &&
            f->error.yield_reason == EXEC_YIELD_ATOMIC_WAIT && thread && thread->library_waiting &&
            thread->atomic_state == NATIVE_ATOMIC_WAITING &&
            !strcmp(thread->library_wait_path, paths[bridge && !i ? 3 : i + 1]) &&
            !strcmp(thread->library_wait_dependency, paths[i + 1]);
        check(ready, "an acyclic prefix parks on the owning root or its captured dependency");
        if (!ready) { destroy(f); return; }
    }
    unsigned last = actors - 1;
    if (cancel_actor >= 0) {
        wasm_value tid = {.type = WASM_VALTYPE_I64, .i64 = (int64_t)tids[cancel_actor]};
        ready = !native_store_select_thread(&f->store, 1) &&
            exec_invoke(f->engine, cancel, &tid, 1, &f->result, &f->result_count, &f->error) == EXEC_OK &&
            f->result.i32 == 0;
        check(ready, "request deferred cancellation of a constructor in the wait chain");
        if (!ready) { destroy(f); return; }
    }
    if (native_store_select_thread(&f->store, tids[last])) { destroy(f); return; }
    exec_status status = exec_invoke(f->engine, load, args[last], 2, &f->result, &f->result_count, &f->error);
    int cancel_last = cancel_actor == (int)last;
    ready = nested[last]->value.i32 == 0 && runs[last]->value.i32 == 1 &&
        (cancel_last ? status == EXEC_YIELD && f->error.yield_reason == EXEC_YIELD_THREAD_EXIT :
                       status == EXEC_OK && f->result.i32 == (int32_t)actors);
    check(ready, "only the closing nested request fails, leaving the outer initializer in control");
    if (!ready) { destroy(f); return; }
    if (cancel_last) {
        ready = !native_store_begin_thread_finalization(&f->store, NULL) &&
            native_store_finish_thread(&f->store, NULL) == (int)actors &&
            capsule->loaded_libraries[last].failed && !capsule->loader_error.status;
        check(ready, "deferred cancellation retires the owner's plan without poisoning the process");
        if (!ready) { destroy(f); return; }
    }
    for (unsigned i = last; i-- > 0;) {
        native_thread_execution *thread = native_process_capsule_find_thread(capsule, tids[i]);
        int32_t handle = (int)(i + 1) == cancel_actor ? 0 :
            (int32_t)(bridge && !i ? actors + 1 : i + 2);
        ready = thread && thread->atomic_state == NATIVE_ATOMIC_NOTIFIED &&
            !native_store_select_thread(&f->store, tids[i]);
        if (!ready) { check(ready, "notify the parked constructor before resuming it"); destroy(f); return; }
        status = exec_invoke(f->engine, load, args[i], 2, &f->result, &f->result_count, &f->error);
        ready = nested[i]->value.i32 == handle &&
            runs[i]->value.i32 == 1 && !thread->library_waiting;
        if ((int)i == cancel_actor)
            ready = ready && status == EXEC_YIELD && f->error.yield_reason == EXEC_YIELD_THREAD_EXIT &&
                !native_store_begin_thread_finalization(&f->store, NULL) &&
                native_store_finish_thread(&f->store, NULL) == (int)actors;
        else
            ready = ready && status == EXEC_OK && f->result.i32 == (int32_t)(i + 1);
        check(ready, "notified constructors return once and keep only their successful nested handles");
        if (!ready) { destroy(f); return; }
    }
    native_loaded_library *libraries = capsule->loaded_libraries;
    uint32_t expected = actors + (bridge && !cancel_last);
    ready = capsule->loaded_library_count == expected && !capsule->loader_error.status;
    for (unsigned i = 0; ready && i < expected; i++) {
        int failed = (int)i == cancel_actor;
        int retained = i > 0 && i < actors && !failed && (int)i - 1 != cancel_actor;
        ready = libraries[i].failed == failed && libraries[i].global_scope == !failed &&
            libraries[i].ref_count == (uint32_t)(retained ? 2 : 1);
    }
    check(ready, "the wait chain publishes once and preserves the expected provider interests");
    if (ready && cancel_actor < 0) {
        int32_t handles[3] = {0};
        for (unsigned i = 0; i < actors; i++) handles[i] = nested[i]->value.i32;
        ready = !native_store_select_thread(&f->store, 1);
        for (unsigned i = 0; ready && i < actors; i++)
            ready = !native_store_unload_library(&f->store, i);
        for (unsigned i = 0; ready && i < actors; i++)
            if (handles[i]) ready = !native_store_unload_library(&f->store, (uint32_t)handles[i] - 1);
        for (unsigned i = 0; ready && i < expected; i++) ready = !libraries[i].engine;
        check(ready, "closing outer and nested handles reclaims all successfully published providers");
    }
    destroy(f);
}

static void test_abandoned_library_initializer(void) {
    fixture *f = create_constructor_fixture();
    check(f != NULL, "mount a yielding DSO fixture for initializer thread removal");
    if (!f) return;
    uint32_t load = 0;
    check(exec_find_export(f->engine, "load_dependent_library", &load,
          &f->error) == EXEC_OK, "find the dependency load entry point");
    f->yield_ctor_wait = 1;
    uint64_t owner_tid = 0, waiter_tid = 0;
    int owner_status = native_store_create_thread(&f->store, load, NULL, 0,
        8192, 256, &owner_tid);
    if (!owner_status) owner_status = native_store_select_thread(&f->store, owner_tid);
    check(owner_status == 0 && owner_tid > 1,
          "create and select a peer thread to own the suspended load");
    if (owner_status) { destroy(f); return; }
    memset(&f->error, 0, sizeof(f->error));
    exec_status status = exec_invoke(f->engine, load, NULL, 0,
        &f->result, &f->result_count, &f->error);
    native_process_capsule *capsule = native_store_active_capsule(&f->store);
    native_loaded_library *provider = capsule->loaded_library_count > 0 ?
        &capsule->loaded_libraries[0] : NULL;
    native_loaded_library *dependency = capsule->loaded_library_count > 1 ?
        &capsule->loaded_libraries[1] : NULL;
    native_library_load_transaction *parent_transaction = NULL;
    for (uint32_t i = 0; i < NATIVE_LOADED_LIBRARY_MAX; i++) {
        native_library_load_transaction *candidate =
            &f->store.library_load_transactions[i];
        if (candidate->active && candidate->tid == owner_tid &&
            !strcmp(candidate->path, "/usr/lib/yieldparent.so.wasm"))
            parent_transaction = candidate;
    }
    check(status == EXEC_YIELD && f->error.yield_reason == EXEC_YIELD_PUMP &&
          provider && provider->initialized && provider->ref_count == 1 &&
          dependency && dependency->initializing &&
          dependency->initializer_tid == owner_tid && parent_transaction &&
          parent_transaction->plan && capsule->loaded_library_count == 3 &&
          capsule->loaded_libraries[2].staged &&
          capsule->loaded_libraries[2].dependency_count == 2 &&
          capsule->loaded_libraries[2].dependency_handles[0] == 1,
          "a peer-owned dependency constructor yields with its provider retained");

    int waiter_status = native_store_create_thread(&f->store, load, NULL, 0,
        8192, 256, &waiter_tid);
    if (!waiter_status) waiter_status = native_store_select_thread(&f->store, waiter_tid);
    check(waiter_status == 0 && waiter_tid > owner_tid,
          "create a second peer to wait on the active dependency load");
    if (waiter_status) { destroy(f); return; }
    memset(&f->error, 0, sizeof(f->error));
    exec_status waiter_first = exec_invoke(f->engine, load, NULL, 0,
        &f->result, &f->result_count, &f->error);
    native_thread_execution *waiter =
        native_process_capsule_find_thread(capsule, waiter_tid);
    check(waiter_first == EXEC_YIELD &&
          f->error.yield_reason == EXEC_YIELD_ATOMIC_WAIT && waiter &&
          waiter->library_waiting &&
          waiter->atomic_kind == NATIVE_WORD_WAIT_LOADER &&
          waiter->atomic_state == NATIVE_ATOMIC_WAITING,
          "the second peer parks until the initializer completes or exits");

    check(native_store_select_thread(&f->store, 1) == 0 &&
          native_store_remove_thread(&f->store, owner_tid) == 0,
          "removing the suspended initializer abandons its activation safely");
    int transactions_active = 0;
    for (uint32_t i = 0; i < NATIVE_LOADED_LIBRARY_MAX; i++)
        if (f->store.library_load_transactions[i].active &&
            f->store.library_load_transactions[i].capsule == capsule)
            transactions_active++;
    check(!transactions_active && provider && provider->engine &&
          provider->ref_count == 1 && dependency && dependency->failed &&
          !dependency->initializing && !dependency->initialized &&
          capsule->loader_error.status == EXEC_ERROR_UNSUPPORTED && waiter &&
          waiter->atomic_state == NATIVE_ATOMIC_NOTIFIED,
          "initializer removal fails the image, retains acquired providers, and wakes waiters");
    check(native_store_select_thread(&f->store, waiter_tid) == 0,
          "select the awakened loader waiter");
    memset(&f->error, 0, sizeof(f->error));
    exec_status waiter_resume = exec_invoke(f->engine, load, NULL, 0,
        &f->result, &f->result_count, &f->error);
    check(waiter_resume == EXEC_ERROR_UNSUPPORTED &&
          f->error.status == EXEC_ERROR_UNSUPPORTED && waiter &&
          !waiter->library_waiting && provider->ref_count == 1,
          "an awakened caller observes terminal loader failure without duplicating provider references");
    check(native_store_select_thread(&f->store, 1) == 0,
          "restore the initial thread before process teardown");
    native_store_release_process_libraries(&f->store, capsule);
    check(!provider->engine && !dependency->engine,
          "process teardown releases retained providers after abandoned initialization");
    destroy(f);
}

static void test_cancelled_library_initializer(int cyclic) {
    fixture *f = create_constructor_fixture();
    check(f != NULL, "mount a DSO whose constructor checks deferred cancellation");
    if (!f) return;
    if (cyclic) {
        const char parent[] = "/usr/lib/yieldparent.so.wasm";
        int mounted = append_needed_dependency(f, "/usr/lib/waste/shared-v1/leafdep.so.wasm", parent) &&
            append_needed_dependency(f, "/usr/lib/waste/shared-v1/yielddep.so.wasm", parent);
        check(mounted, "make the completed and suspended dependencies part of one declared cycle");
        if (!mounted) { destroy(f); return; }
    }
    uint32_t load = 0, cancel = 0;
    check(exec_find_export(f->engine, "load_dependent_library", &load, &f->error) == EXEC_OK &&
          exec_find_export(f->engine, "cancel_thread", &cancel, &f->error) == EXEC_OK,
          "find guest load and cancellation entry points");
    native_process_capsule *capsule = native_store_active_capsule(&f->store);
    capsule->is_application = 1;
    f->yield_ctor_wait = 1;
    f->yield_ctor_cancel_probe = 1;
    uint64_t owner_tid = 0, waiter_tid = 0;
    int owner_status = native_store_create_thread(&f->store, load, NULL, 0,
        8192, 256, &owner_tid);
    if (!owner_status) owner_status = native_store_select_thread(&f->store, owner_tid);
    check(!owner_status && owner_tid > 1,
          "create and select a guest thread to own the constructor transaction");
    if (owner_status) { destroy(f); return; }
    exec_status first = exec_invoke(f->engine, load, NULL, 0,
        &f->result, &f->result_count, &f->error);
    native_loaded_library *dependency = capsule->loaded_library_count > 1 ?
        &capsule->loaded_libraries[1] : NULL;
    native_library_load_transaction *parent_before_cancel = NULL;
    for (uint32_t i = 0; i < NATIVE_LOADED_LIBRARY_MAX; i++) {
        native_library_load_transaction *transaction =
            &f->store.library_load_transactions[i];
        if (transaction->active && transaction->tid == owner_tid &&
            !strcmp(transaction->path, "/usr/lib/yieldparent.so.wasm"))
            parent_before_cancel = transaction;
    }
    check(first == EXEC_YIELD && f->error.yield_reason == EXEC_YIELD_PUMP &&
          dependency && dependency->initializing && dependency->initializer_tid == owner_tid,
          "the loader owner suspends inside the dependency constructor");
    if (cyclic)
        check(capsule->loaded_library_count == 3 && capsule->loaded_libraries[0].initialized &&
              capsule->loaded_libraries[0].scope_dependency_count == 1 &&
              capsule->loaded_libraries[0].dependency_handles[0] == 3,
              "the first dependency completes while retaining its still-staged parent");
    check(parent_before_cancel && parent_before_cancel->plan &&
          capsule->loaded_library_count == 3 && capsule->loaded_libraries[2].staged &&
          capsule->loaded_libraries[2].dependency_count == 2,
          "the staged parent owns both provider leases before cancellation");
    int waiter_status = native_store_create_thread(&f->store, load, NULL, 0,
        8192, 256, &waiter_tid);
    if (!waiter_status) waiter_status = native_store_select_thread(&f->store, waiter_tid);
    check(!waiter_status && waiter_tid > owner_tid,
          "create a peer that waits for the same library path");
    if (waiter_status) { destroy(f); return; }
    memset(&f->error, 0, sizeof(f->error));
    exec_status waiter_first = exec_invoke(f->engine, load, NULL, 0,
        &f->result, &f->result_count, &f->error);
    native_thread_execution *waiter =
        native_process_capsule_find_thread(capsule, waiter_tid);
    check(waiter_first == EXEC_YIELD && waiter && waiter->library_waiting &&
          waiter->atomic_kind == NATIVE_WORD_WAIT_LOADER &&
          waiter->atomic_state == NATIVE_ATOMIC_WAITING,
          "the competing guest thread parks on the constructor transaction");
    wasm_value cancel_arg = {.type = WASM_VALTYPE_I64, .i64 = (int64_t)owner_tid};
    check(!native_store_select_thread(&f->store, 1) &&
          exec_invoke(f->engine, cancel, &cancel_arg, 1, &f->result,
              &f->result_count, &f->error) == EXEC_OK && f->result.i32 == 0,
          "guest pthread_cancel records a request for the constructor owner");
    check(!native_store_select_thread(&f->store, owner_tid),
          "resume the canceled constructor owner");
    f->yield_ctor_released = 1;
    memset(&f->error, 0, sizeof(f->error));
    exec_status canceled = exec_invoke(f->engine, load, NULL, 0,
        &f->result, &f->result_count, &f->error);
    check(canceled == EXEC_YIELD && f->error.yield_reason == EXEC_YIELD_THREAD_EXIT &&
          native_process_capsule_thread(capsule)->cancellation_exit_pending,
          "the constructor's pthread_testcancel exits through the guest thread-finalization path");
    int finalization_status = native_store_begin_thread_finalization(&f->store, NULL);
    int remaining = finalization_status ? finalization_status :
        native_store_finish_thread(&f->store, NULL);
    check(remaining == 2 && dependency &&
          dependency->failed && !dependency->initializing &&
          !capsule->loader_error.status && waiter->atomic_state == NATIVE_ATOMIC_NOTIFIED,
          "cancellation retires the partial image, wakes its waiter and preserves the process");
    check(parent_before_cancel && !parent_before_cancel->active && !parent_before_cancel->plan &&
          capsule->loaded_library_count == 3 && capsule->loaded_libraries[2].failed &&
          !capsule->loaded_libraries[2].staged &&
          capsule->loaded_libraries[2].dependency_count == 2 &&
          capsule->loaded_libraries[2].dependency_handles[0] == 1,
          "the failed parent retains both leases without keeping a source transaction");
    check(!native_store_select_thread(&f->store, waiter_tid),
          "select the waiter after cancellation finalization");
    memset(&f->error, 0, sizeof(f->error));
    exec_status retry = exec_invoke(f->engine, load, NULL, 0,
        &f->result, &f->result_count, &f->error);
    check(retry == EXEC_OK && f->result_count == 1 && f->result.i32 == 0 &&
          !waiter->library_waiting && !capsule->loader_error.status,
          "the awakened dlopen fails locally and the process continues");
    check(exec_invoke(f->engine, f->main, NULL, 0, &f->result,
              &f->result_count, &f->error) == EXEC_OK &&
          f->result_count == 1 && f->result.i32 == 0,
          "subsequent guest work runs after the canceled constructor");
    check(!native_store_select_thread(&f->store, 1),
          "restore the initial thread before cancellation fixture teardown");
    if (cyclic) {
        memset(&f->error, 0, sizeof(f->error));
        uint32_t slot = 0;
        check(capsule->loaded_libraries[0].failed && !capsule->loader_error.status &&
              native_store_load_library_with_flags(&f->store,
                  "/usr/lib/waste/shared-v1/leafdep.so.wasm", 0, &f->error) == -POSIX_EBUSY &&
              native_store_lookup_symbol(&f->store, 1, "dependency_value",
                  sizeof("dependency_value") - 1, &slot) == -POSIX_EINVAL && !slot,
              "a completed cycle member cannot reopen against its canceled parent");
    } else {
        check(!capsule->loaded_libraries[0].failed &&
              !native_store_load_library_with_flags(&f->store,
                  "/usr/lib/waste/shared-v1/leafdep.so.wasm", 0, &f->error) &&
              !native_store_unload_library(&f->store, 0),
              "an independent completed dependency remains usable after cancellation");
    }
    native_store_release_process_libraries(&f->store, capsule);
    destroy(f);
}

static fixture *create_finalization(const char *main_body, const char *worker_body,
        const char *finalizer_body) {
    fixture *f = create_empty();
    if (!f) return NULL;
    char wat[8192], message[256] = {0};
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
        " (import \"env\" \"fork\" (func $fork (result i32)))"
        " (memory (export \"memory\") 1 32768 shared)"
        " (table (export \"__indirect_function_table\") 4 funcref)"
        " (global $sp (export \"__stack_pointer\") (mut i32) (i32.const 4096))"
        " (global $tls (export \"__tls_base\") (mut i32) (i32.const 128))"
        " (global (export \"__tls_size\") i32 (i32.const 4))"
        " (global (export \"__tls_align\") i32 (i32.const 4))"
        " (func (export \"__wasm_init_tls\") (param i32) local.get 0 i32.const 0 i32.store)"
        " (func $finalize (export \"finalize\") %s)"
        " (func $other) (func $wrong (param i32))"
        " (elem (i32.const 1) $finalize $other $wrong)"
        " (func (export \"worker\") (param $n i32) (result i32)"
        "  call $self call $started global.get $tls local.get $n i32.store %s)"
        " (func (export \"main\") (result i32) (local $tid i64) %s))",
        finalizer_body, worker_body, main_body);
    uint8_t *bytes = NULL;
    size_t length = 0;
    int ok = written > 0 && (size_t)written < sizeof(wat) &&
        waste_wat_compile(wat, (size_t)written, &bytes, &length, message, sizeof(message)) == 0 &&
        native_load_module(&f->store, NULL, bytes, length, &f->engine, &f->error) == EXEC_OK;
    free(bytes);
    if (!ok || !native_store_add(&f->store, f->engine, NULL, NULL)) {
        fprintf(stderr, "finalization fixture: %s %s\n", message, f->error.message);
        exec_free(f->engine); f->engine = NULL; destroy(f); return NULL;
    }
    if (exec_find_export(f->engine, "main", &f->main, &f->error) != EXEC_OK ||
        exec_find_export(f->engine, "worker", &f->worker, &f->error) != EXEC_OK ||
        native_process_capsule_select_entry(native_store_active_capsule(&f->store),
            f->engine, f->main, NULL, 0)) { destroy(f); return NULL; }
    f->auto_tls = 1;
    return f;
}

static uint32_t finalization_word(fixture *f, uint32_t address) {
    uint32_t result = 0;
    check(exec_memory_read(f->engine->memory, address, &result, 4, &f->error) == EXEC_OK,
          "read a thread finalization observation");
    return result;
}

static void test_thread_finalizer_v2(void) {
    for (int explicit_exit = 0; explicit_exit < 2; explicit_exit++) {
        fixture *f = create_finalization("i32.const 41 call $spawn call $join",
            explicit_exit ? "global.get $sp i32.const 64 i32.sub global.set $sp i32.const 55 call $exit unreachable" : "local.get $n",
            "(param $reason i32) i32.const 84 local.get $reason i32.store "
            "i32.const 76 global.get $sp i32.store i64.const 1000 call $sleep");
        check(f != NULL, "load version-2 finalizer reason/stack fixture");
        if (!f) continue;
        native_process_capsule *capsule = native_store_active_capsule(&f->store);
        check(native_store_bind_thread_finalizer_v2(&f->store, f->engine, 2) == -POSIX_EINVAL &&
              native_store_bind_thread_finalizer(&f->store, f->engine, 1) == -POSIX_EINVAL,
              "each finalizer version enforces its distinct dispatcher type");
        check(native_store_bind_thread_finalizer_v2(&f->store, f->engine, 1) == 0 &&
              native_store_bind_thread_finalizer_v2(&f->store, f->engine, 1) == 0 &&
              capsule->thread_finalizer_version == 2,
              "version-2 reason dispatcher binds idempotently without a callback lease");
        check(drive(f) == EXEC_YIELD && f->driver->selection.tid == 2,
              "version-2 finalizer suspends through the ordinary shared driver");
        native_thread_execution *worker = native_process_capsule_find_thread(capsule, 2);
        check(worker && worker->finalizing && worker->finalization_reason == explicit_exit && worker->storage &&
              finalization_word(f, 84) == (uint32_t)explicit_exit &&
              finalization_word(f, 76) == worker->storage->stack_high - (explicit_exit ? 64 : 0),
              "version-2 dispatch preserves suspended C stack data and distinguishes explicit exit");
        int child = 0;
        check(native_store_fork_process(&f->store, &child) == 0 &&
              native_store_clone_process_graph(&f->store, 1, child) == 0,
              "fork a suspended version-2 cleanup phase");
        native_process_capsule *copy = NULL;
        for (int i = 0; i < NATIVE_PROCESS_MAX; i++)
            if (f->store.processes[i].used && f->store.processes[i].pid == child) copy = &f->store.processes[i].capsule;
        check(copy && copy->thread_finalizer_version == 2 && copy->initial_thread.finalizing &&
              copy->initial_thread.finalization_reason == explicit_exit &&
              !copy->initial_thread.cancel_enabled && !copy->initial_thread.cancel_pending &&
              copy->initial_thread.cancellation_exit_pending == worker->cancellation_exit_pending,
              "fork retains the dispatcher version and calling thread's cleanup origin");
        f->now = 1000;
        check(drive(f) == EXEC_OK && f->result.i32 == (explicit_exit ? 55 : 41),
              "version-2 completion publishes the original result after its callback returns");
        destroy(f);
    }
    fixture *f = create_finalization("i32.const 41 call $spawn call $join",
        "i64.const 1000 call $sleep local.get $n", "(param i32)");
    check(f != NULL, "load version-2 stack validation rollback fixture");
    if (f) {
        check(native_store_bind_thread_finalizer_v2(&f->store,f->engine,1)==0 && drive(f)==EXEC_YIELD,
              "pause a managed routine before cleanup begins");
        native_process_capsule *capsule=native_store_active_capsule(&f->store);
        native_thread_execution *thread=native_process_capsule_thread(capsule);
        uint32_t saved=(uint32_t)capsule->thread_stack_global->value.i32;
        native_process_run_state state=thread->state;
        uint8_t enabled=thread->cancel_enabled;
        thread->cancel_pending=thread->cancel_waiting=1;
        thread->cancel_enabled=1;
        capsule->thread_stack_global->value.i32=(int32_t)(thread->storage->stack_low-16);
        check(native_store_begin_thread_finalization(&f->store,NULL)==-POSIX_EINVAL &&
              !thread->finalizing && thread->state==state && f->engine->evaluator.yield_frames[0].valid &&
              thread->cancel_pending && thread->cancel_waiting && thread->cancel_enabled,
              "invalid version-2 SP preserves frames, run state and cancellation interests");
        thread->cancel_pending=thread->cancel_waiting=0;
        thread->cancel_enabled=enabled;
        capsule->thread_stack_global->value.i32=(int32_t)saved;
        f->now=1000;
        check(drive(f)==EXEC_OK && f->result.i32==41,
              "the untouched routine resumes after correcting its stack pointer");
        destroy(f);
    }

}

static int32_t cancellation_import(fixture *f, const char *name, const wasm_value *args, int argc) {
    native_host_binding binding = {0};
    wasm_value result = {0};
    int count = 0;
    check(guest_posix_host_resolver("waste_kernel", name, &f->store, &binding) &&
          binding.scalar_signature && binding.scalar_signature->param_count == (uint32_t)argc &&
          binding.scalar_signature->result_count == 1,
          "cancellation boundary resolves the typed kernel import");
    check(binding.function(&f->store, args, argc, &result, &count, &f->error, f->engine) == EXEC_OK &&
          count == 1 && result.type == WASM_VALTYPE_I32,
          "cancellation boundary returns one ordinary i32 result");
    return result.i32;
}

static void test_finalizer_cancellation(void) {
    fixture *f = create_memory("i32.const 0", "i32.const 0", 1);
    check(f != NULL, "create a committed-exit cancellation fixture");
    if (!f) return;
    native_process_capsule *capsule = native_store_active_capsule(&f->store);
    capsule->is_application = 1;
    native_thread_execution *thread = native_process_capsule_thread(capsule);
    wasm_value value = {.type = WASM_VALTYPE_I32, .i32 = 71};
    wasm_value tid = {.type = WASM_VALTYPE_I64, .i64 = (int64_t)thread->tid};
    thread->cancel_pending = thread->cancel_waiting = 1;
    check(!native_store_request_thread_exit(&f->store, &value) &&
          !cancellation_import(f, "thread_testcancel_v1", NULL, 0) &&
          thread->exit_pending && !thread->cancellation_exit_pending && thread->cancel_pending,
          "a selected explicit exit cannot be replaced by a pending cancellation");
    check(!native_store_begin_thread_finalization(&f->store, &value) && thread->finalizing &&
          thread->finalization_reason == 1 && thread->return_value.i32 == 71 &&
          !thread->cancel_pending && !thread->cancel_waiting && !thread->cancel_enabled,
          "dispatcher entry retires pending/wait interests and disables cancellation");
    check(!cancellation_import(f, "thread_cancel_v1", &tid, 1) && !thread->cancel_pending &&
          !cancellation_import(f, "thread_testcancel_v1", NULL, 0) && !thread->cancellation_exit_pending,
          "a live terminating TID accepts a request without entering thread exit again");
    wasm_value state = {.type = WASM_VALTYPE_I32};
    check(cancellation_import(f, "thread_cancel_state_v1", &state, 1) == 0 && !thread->cancel_enabled,
          "cleanup observes cancellation already disabled at entry");
    state.i32 = 1;
    check(cancellation_import(f, "thread_cancel_state_v1", &state, 1) == 0 && thread->cancel_enabled,
          "a private state change cannot remove the committed termination boundary");
    /* Defensive stale interests must not override a genuine wait or join
     * result even if a private caller retained bits from an older phase. */
    thread->cancel_pending = thread->cancel_waiting = 1;
    check(!cancellation_import(f, "thread_testcancel_v1", NULL, 0),
          "stale pending bits cannot recursively cancel a dispatcher");
    wasm_value join_args[2] = {tid, {.type = WASM_VALTYPE_I32}};
    check(cancellation_import(f, "thread_join_v1", join_args, 2) == -POSIX_EDEADLK,
          "a dispatcher gets the actual self-join error rather than a stale cancellation");
    uint32_t zero = 0;
    check(exec_memory_write(f->engine->memory, 1024, &zero, 4, &f->error) == EXEC_OK,
          "prepare a dispatcher-owned wait predicate");
    int32_t result = 0;
    check(native_store_wait_word(&f->store, f->engine, f->engine->memory, 1024, 0,
              0, 0, &result, &f->error) == EXEC_YIELD &&
          thread->atomic_state == NATIVE_ATOMIC_WAITING,
          "cleanup can genuinely park despite stale cancellation interests");
    check(native_store_wake_word(&f->store, f->engine->memory, 1024, 1, &result, &f->error) == EXEC_OK &&
          result == 1 &&
          native_store_wait_word(&f->store, f->engine, f->engine->memory, 1024, 0,
              0, 0, &result, &f->error) == EXEC_OK && !result,
          "cleanup resumes from its actual notification without cancellation substitution");
    check(!native_store_finish_thread(&f->store, &value) &&
          !thread->cancel_pending && !thread->cancel_waiting && !thread->cancellation_exit_pending &&
          thread->return_value.i32 == 71 &&
          cancellation_import(f, "thread_cancel_v1", &tid, 1) == -POSIX_ESRCH,
          "finished thread drops cancellation interests and rejects subsequent requests");
    destroy(f);

    f = create_memory("i32.const 0", "i32.const 0", 1);
    check(f != NULL, "create ordinary-return cancellation state fixture");
    if (!f) return;
    thread = native_process_capsule_thread(native_store_active_capsule(&f->store));
    value.i32 = 79;
    check(thread->cancel_enabled && !native_store_begin_thread_finalization(&f->store, &value) &&
          thread->finalizing && !thread->finalization_reason && !thread->cancel_enabled &&
          thread->return_value.i32 == 79,
          "ordinary return also enters destruction with cancellation disabled and its own result");
    destroy(f);

    f = create_memory("i32.const 0", "i32.const 0", 1);
    check(f != NULL, "create cancellation-origin fork fixture");
    if (!f) return;
    capsule = native_store_active_capsule(&f->store);
    capsule->is_application = 1;
    thread = native_process_capsule_thread(capsule);
    tid.i64 = (int64_t)thread->tid;
    value.i32 = -1;
    check(!cancellation_import(f, "thread_cancel_v1", &tid, 1) &&
          cancellation_import(f, "thread_testcancel_v1", NULL, 0) == 1 &&
          !native_store_request_thread_exit(&f->store, &value) &&
          !native_store_begin_thread_finalization(&f->store, &value) &&
          thread->cancellation_exit_pending && thread->finalizing,
          "acted-on cancellation enters the common dispatcher with its origin retained");
    int child = 0;
    check(!native_store_fork_process(&f->store, &child) &&
          !native_store_clone_process_graph(&f->store, 1, child),
          "fork the cancellation-origin dispatcher");
    native_process_capsule *copy = NULL;
    for (int i = 0; i < NATIVE_PROCESS_MAX; i++)
        if (f->store.processes[i].used && f->store.processes[i].pid == child)
            copy = &f->store.processes[i].capsule;
    check(copy && copy->initial_thread.finalizing && copy->initial_thread.finalization_reason == 1 &&
          copy->initial_thread.cancellation_exit_pending && !copy->initial_thread.exit_pending &&
          !copy->initial_thread.cancel_enabled && !copy->initial_thread.cancel_pending &&
          copy->initial_thread.return_value.i32 == -1 && thread->cancellation_exit_pending,
          "child and parent independently retain canceled origin, result and disabled cleanup state");
    destroy(f);
}

static void test_thread_finalization(void) {
    static const char main[] = "i32.const 41 call $spawn call $join i32.const 68 i32.load i32.add";
    static const char hook[] =
        "i32.const 64 i32.const 64 i32.load i32.const 1 i32.add i32.store "
        "i32.const 72 global.get $tls i32.load i32.store "
        "i32.const 76 global.get $sp i32.store "
        "i64.const 1000 call $sleep "
        "i32.const 80 i32.const 1 i32.store i64.const 2000 call $sleep "
        "i32.const 68 i32.const 68 i32.load i32.const 1 i32.add i32.store";
    fixture *unbound = create_callback_fixture();
    check(unbound != NULL, "load unbound finalization checkpoint boundary fixture");
    if (unbound) {
        native_store_checkpoint checkpoint;
        native_store_checkpoint_init(&checkpoint);
        check(native_store_checkpoint_capture(&unbound->store, &checkpoint, &unbound->error) == EXEC_OK &&
              native_store_begin_thread_finalization(&unbound->store, NULL) == 0 &&
              native_store_checkpoint_capture(&unbound->store, &checkpoint, &unbound->error) == EXEC_ERROR_UNSUPPORTED &&
              native_store_checkpoint_restore(&checkpoint, &unbound->error) == EXEC_ERROR_UNSUPPORTED,
              "even a dispatcher-free finalization phase cannot be rewound by checkpoint restore");
        check(drive(unbound) == EXEC_ERROR_EXIT && !unbound->error.exit_code,
              "an unbound dispatcher preserves ordinary last-thread exit");
        native_store_checkpoint_destroy(&checkpoint);
        destroy(unbound);
    }
    for (int explicit_exit = 0; explicit_exit < 2; explicit_exit++) {
        fixture *f = create_finalization(main, explicit_exit ?
            "global.get $sp i32.const 16 i32.sub global.set $sp "
            "i32.const 55 call $exit unreachable" : "local.get $n", hook);
        check(f != NULL, "load resumable thread finalization fixture");
        if (!f) continue;
        native_process_capsule *capsule = native_store_active_capsule(&f->store);
        check(native_store_bind_thread_finalizer(&f->store, f->engine, 0) == -POSIX_EINVAL &&
              native_store_bind_thread_finalizer(&f->store, f->engine, 4) == -POSIX_EINVAL &&
              native_store_bind_thread_finalizer(&f->store, f->engine, 3) == -POSIX_EINVAL &&
              !capsule->thread_finalizer_owner, "invalid finalizer targets publish no binding");
        capsule->initial_thread.mutation_depth = 1;
        check(native_store_bind_thread_finalizer(&f->store, f->engine, 1) == -POSIX_EINVAL &&
              native_store_begin_thread_finalization(&f->store, NULL) == -POSIX_EBUSY,
              "dispatcher admission and finalization cannot run in a mutation scope");
        capsule->initial_thread.mutation_depth = 0;
        native_store_checkpoint checkpoint;
        native_store_checkpoint_init(&checkpoint);
        check(native_store_checkpoint_capture(&f->store, &checkpoint, &f->error) == EXEC_OK,
              "capture an unbound thread finalizer checkpoint");
        void *saved = checkpoint.impl;
        check(native_store_bind_thread_finalizer(&f->store, f->engine, 1) == 0 &&
              native_store_bind_thread_finalizer(&f->store, f->engine, 1) == 0 &&
              native_store_bind_thread_finalizer(&f->store, f->engine, 2) == -POSIX_EBUSY &&
              !capsule->callback_pin_count && !f->store.processes[0].last_callback_pin,
              "one idempotent dispatcher binding retains code without consuming callback IDs");
        check(native_store_checkpoint_capture(&f->store, &checkpoint, &f->error) == EXEC_ERROR_UNSUPPORTED &&
              checkpoint.impl == saved &&
              native_store_checkpoint_restore(&checkpoint, &f->error) == EXEC_ERROR_UNSUPPORTED,
              "registered finalizers reject checkpoint operations without discarding existing state");
        native_store_checkpoint_destroy(&checkpoint);
        f->engine->tables[0]->elements[1].owner = NULL;
        check(drive(f) == EXEC_YIELD && f->starts == 1 &&
              f->driver->selection.tid == 2, "finalization yields after return or explicit exit");
        native_thread_execution *worker = native_process_capsule_find_thread(capsule, 2);
        check(worker && worker->finalizing && worker->storage &&
              worker->state != NATIVE_PROCESS_EXITED && worker->return_value.i32 == (explicit_exit ? 55 : 41) &&
              finalization_word(f, 64) == 1 && finalization_word(f, 68) == 0 &&
              finalization_word(f, 72) == 41 && finalization_word(f, 76) == worker->storage->stack_high,
              "a suspended dispatcher keeps TLS/storage and its saved result, with a fresh stack top");
        f->now = 1000;
        check(drive(f) == EXEC_YIELD && worker->finalizing && finalization_word(f, 80) == 1 &&
              finalization_word(f, 64) == 1 && finalization_word(f, 68) == 0,
              "repeated waits resume the dispatcher without restarting its side effects");
        f->now = 2000;
        check(drive(f) == EXEC_OK && f->result.i32 == (explicit_exit ? 56 : 42) &&
              finalization_word(f, 64) == 1 && finalization_word(f, 68) == 1 && capsule->thread_count == 1,
              "join publishes the original worker result only after the dispatcher returns");
        destroy(f);
    }
    fixture *f = create_finalization(
        "i32.const 41 call $spawn drop i32.const 1337 call $exit unreachable",
        "i64.const 1 call $join local.get $n i32.add", hook);
    check(f != NULL, "load initial-thread dispatcher fixture");
    if (f) {
        native_process_capsule *capsule = native_store_active_capsule(&f->store);
        check(native_store_bind_thread_finalizer(&f->store, f->engine, 1) == 0 &&
              drive(f) == EXEC_YIELD && capsule->initial_thread.finalizing &&
              capsule->initial_thread.state != NATIVE_PROCESS_EXITED,
              "initial-thread pthread_exit remains joinable only after its cleanup");
        f->now = 2000;
        check(drive(f) == EXEC_ERROR_EXIT && !f->error.exit_code && capsule->initial_thread.joined &&
              capsule->initial_thread.next->return_value.i32 == 1378 &&
              finalization_word(f, 64) == 2 && finalization_word(f, 68) == 2,
              "initial and last-worker dispatchers finish before process completion");
        destroy(f);
    }
    f = create_finalization("i32.const 17 i32.const 2 call_indirect (param i32) (result i32)",
        "local.get $n", "unreachable");
    check(f != NULL, "load sole-thread provider exit fixture");
    if (f) {
        static const char wat[] =
            "(module (import \"env\" \"memory\" (memory 1 32768 shared))"
            " (import \"env\" \"__indirect_function_table\" (table 4 funcref))"
            " (import \"lifecycle\" \"exit\" (func $exit (param i32)))"
            " (import \"lifecycle\" \"sleep\" (func $sleep (param i64)))"
            " (import \"env\" \"fork\" (func $fork (result i32)))"
            " (func $finish i32.const 100 i32.const 100 i32.load i32.const 1 i32.add i32.store "
            "  i32.const 104 call $fork i32.store i64.const 1000 call $sleep "
            "  i32.const 108 i32.const 1 i32.store)"
            " (func $quit (param i32) (result i32) local.get 0 call $exit unreachable)"
            " (elem (i32.const 1) $finish $quit))";
        uint8_t *bytes = NULL;
        size_t size = 0;
        char message[256] = {0};
        waste_exec_engine *provider = NULL;
        int ok = waste_wat_compile(wat, sizeof(wat)-1, &bytes, &size, message, sizeof(message)) == 0 &&
            native_load_module(&f->store, NULL, bytes, size, &provider, &f->error) == EXEC_OK &&
            native_store_add(&f->store, provider, NULL, NULL);
        free(bytes);
        check(ok, "install a separate sole-thread exit/cleanup provider");
        if (ok) {
            check(native_store_bind_thread_finalizer(&f->store, f->engine, 1) == 0 &&
              !native_store_active_capsule(&f->store)->initial_thread.module_count &&
              drive(f) == EXEC_YIELD && f->exit_requests == 1 && f->driver->forks == 1,
              "cleanup abandons provider exit frames even without an enrolled thread graph");
            f->now = 1000;
            check(drive(f) == EXEC_ERROR_EXIT && !f->error.exit_code &&
                  f->store.processes[1].zombie &&
                  f->store.processes[1].capsule.initial_thread.return_value.i32 == 17 &&
                  finalization_word(f, 100) == 1 && finalization_word(f, 108) == 1,
                  "a separate provider dispatcher survives fork/wait without a root invocation frame");
        } else exec_free(provider);
        destroy(f);
    }
    f = create_finalization("i32.const 41 call $spawn call $detach drop "
        "i64.const 3000 call $sleep i32.const 68 i32.load", "local.get $n", hook);
    check(f != NULL, "load detached-thread dispatcher fixture");
    if (f) {
        native_process_capsule *capsule = native_store_active_capsule(&f->store);
        check(native_store_bind_thread_finalizer(&f->store, f->engine, 1) == 0 &&
              drive(f) == EXEC_YIELD && capsule->thread_count == 2 &&
              native_process_capsule_find_thread(capsule, 2)->finalizing,
              "a detached worker retains its record while cleanup blocks");
        f->now = 2000;
        check(drive(f) == EXEC_YIELD && capsule->thread_count == 1 &&
              !native_process_capsule_find_thread(capsule, 2),
              "detached reclamation follows cleanup completion and context selection");
        f->now = 3000;
        check(drive(f) == EXEC_OK && f->result.i32 == 1,
              "the surviving initial thread observes completed detached cleanup");
        destroy(f);
    }
    f = create_finalization("i32.const 41 call $spawn drop i32.const 77", "local.get $n", hook);
    check(f != NULL, "load process-return dispatcher boundary fixture");
    if (f) {
        native_store_active_capsule(&f->store)->is_application = 1;
        check(native_store_bind_thread_finalizer(&f->store, f->engine, 1) == 0 &&
              drive(f) == EXEC_ERROR_EXIT && !f->starts && finalization_word(f, 64) == 0,
              "normal process return abandons pending threads without running their dispatchers");
        destroy(f);
    }
    f = create_finalization(main, "local.get $n", "unreachable");
    check(f != NULL, "load trapping dispatcher fixture");
    if (f) {
        native_process_capsule *capsule = native_store_active_capsule(&f->store);
        capsule->is_application = 1;
        check(native_store_bind_thread_finalizer(&f->store, f->engine, 1) == 0 &&
              drive(f) == EXEC_ERROR_EXIT && f->error.exit_code == 127 &&
              capsule->initial_thread.state == NATIVE_PROCESS_EXITED && !capsule->initial_thread.next->finalizing,
              "a dispatcher trap stops the process without publishing a successful join");
        destroy(f);
    }
    f = create_finalization(main, "local.get $n",
        "call $self i64.const 2 i64.eq if "
        "i32.const 104 i32.const 7 call $spawn call $join i32.store end "
        "i32.const 68 i32.const 68 i32.load i32.const 1 i32.add i32.store");
    check(f != NULL, "load peer creation/join during cleanup fixture");
    if (f) {
        check(native_store_bind_thread_finalizer(&f->store, f->engine, 1) == 0 &&
              drive(f) == EXEC_OK && f->result.i32 == 43 && f->starts == 2 &&
              finalization_word(f, 104) == 7 && finalization_word(f, 68) == 2,
              "cleanup can create/join a peer while its own original result remains unpublished");
        destroy(f);
    }
    f = create_finalization(main, "local.get $n", hook);
    check(f != NULL, "load interruption during suspended cleanup fixture");
    if (f) {
        native_process_capsule *capsule = native_store_active_capsule(&f->store);
        check(native_store_bind_thread_finalizer(&f->store, f->engine, 1) == 0 && drive(f) == EXEC_YIELD,
              "suspend cleanup before a host interruption");
        f->store.execution_control.stopped = EXEC_STOP_CANCELLED;
        check(drive(f) == EXEC_ERROR_INTERRUPTED && finalization_word(f, 64) == 1 &&
              finalization_word(f, 68) == 0 && capsule->initial_thread.next->finalizing,
              "host interruption does not publish a successful cleanup result");
        native_process_capsule_stop_threads(capsule);
        check(!capsule->initial_thread.next->finalizing && finalization_word(f, 68) == 0,
              "whole-process stop abandons suspended cleanup without invoking it again");
        destroy(f);
    }
    f = create_finalization(main, "local.get $n",
        "i32.const 92 call $fork i32.store i64.const 1000 call $sleep "
        "i32.const 68 i32.const 1 i32.store");
    check(f != NULL, "load fork during suspended cleanup fixture");
    if (f) {
        native_process_capsule *parent = native_store_active_capsule(&f->store);
        check(native_store_bind_thread_finalizer(&f->store, f->engine, 1) == 0 &&
              drive(f) == EXEC_YIELD && f->driver->forks == 1,
              "a dispatcher can fork through the ordinary continuation path");
        f->now = 1000;
        check(drive(f) == EXEC_OK && f->result.i32 == 42 && f->starts == 1 &&
              parent->thread_count == 1 && f->store.processes[1].zombie &&
              !f->store.processes[1].exit_status &&
              !f->store.processes[1].capsule.initial_thread.finalizing,
              "fork clones cleanup phase/result and child completion does not restart the worker entry");
        destroy(f);
    }
    for (unsigned version=1;version<=2;version++) {
        f = create_finalization(main,"local.get $n",version==2 ?
            "(param i32) i32.const 1 call $replace drop" : "i32.const 1 call $replace drop");
        check(f != NULL, "load exec from versioned thread cleanup fixture");
        if (f) {
            check(register_replacement(f) &&
                  (version==2 ? native_store_bind_thread_finalizer_v2(&f->store,f->engine,1) :
                    native_store_bind_thread_finalizer(&f->store,f->engine,1)) == 0 &&
                  drive(f) == EXEC_ERROR_EXIT && !f->error.exit_code && f->exec_requests == 1 &&
                  !native_store_active_capsule(&f->store)->thread_finalizer_owner &&
                  !native_store_active_capsule(&f->store)->thread_finalizer_version &&
                  !native_store_active_capsule(&f->store)->initial_thread.finalizing &&
                  !native_store_active_capsule(&f->store)->initial_thread.finalization_reason,
                  "successful exec discards binding/version/phase/reason without resuming abandoned cleanup");
            destroy(f);
        }
    }
}

static void test_callback_pins(void) {
    fixture *f = create_callback_fixture();
    check(f != NULL, "load callback lease ownership fixture");
    if (!f) return;
    native_process_capsule *capsule = native_store_active_capsule(&f->store);
    check(native_store_retain_callback(&f->store, f->engine, 0) == -POSIX_EINVAL &&
          native_store_retain_callback(&f->store, f->engine, 2) == -POSIX_EINVAL &&
          native_store_retain_callback(&f->store, f->engine, UINT32_MAX) == -POSIX_EINVAL &&
          !capsule->callback_pin_count && !f->store.processes[0].last_callback_pin,
          "null/out-of-range callbacks allocate no record or lease identifier");
    waste_exec_engine foreign = *f->engine;
    foreign.execution_control = NULL;
    check(native_store_retain_callback(&f->store, &foreign, 1) == -POSIX_EINVAL,
          "a callback caller must belong to this process execution graph");
    exec_table_element original = f->engine->tables[0]->elements[1];
    f->engine->tables[0]->elements[1].owner = &foreign;
    check(native_store_retain_callback(&f->store, f->engine, 1) == -POSIX_EINVAL,
          "a callback target must belong to the process namespace, not merely share its table");
    f->engine->tables[0]->elements[1] = original;
    f->engine->tables[0]->elements[1].type = WASM_VALTYPE_EXTERNREF;
    check(native_store_retain_callback(&f->store, f->engine, 1) == -POSIX_EINVAL,
          "an extern reference cannot be retained as a callback even when its index names a function");
    f->engine->tables[0]->elements[1] = original;
    f->engine->tables[0]->elements[1].func_idx = UINT32_MAX;
    check(native_store_retain_callback(&f->store, f->engine, 1) == -POSIX_EINVAL,
          "a malformed callback target function index consumes no lease identifier");
    f->engine->tables[0]->elements[1] = original;
    capsule->initial_thread.mutation_depth = 1;
    check(native_store_retain_callback(&f->store, f->engine, 1) == -POSIX_EINVAL,
          "callback admission cannot allocate inside a libc mutation scope");
    capsule->initial_thread.mutation_depth = 0;
    int first = native_store_retain_callback(&f->store, f->engine, 1);
    check(first == 1 && capsule->callback_pin_count == 1 &&
          native_store_release_callback(&f->store, 0) == -POSIX_EINVAL &&
          native_store_release_callback(&f->store, UINT32_MAX) == -POSIX_EINVAL &&
          native_store_release_callback(&f->store, first) == 0 &&
          native_store_release_callback(&f->store, first) == -POSIX_EINVAL,
          "callback leases are single-release integer identities");
    native_store_checkpoint snapshot;
    native_store_checkpoint_init(&snapshot);
    check(native_store_checkpoint_capture(&f->store, &snapshot, &f->error) == EXEC_OK && snapshot.impl,
          "capture a quiescent callback-free store before publishing a new lease");
    void *saved_snapshot = snapshot.impl;
    int second = native_store_retain_callback(&f->store, f->engine, 1);
    check(second > first && capsule->callback_pin_count == 1,
          "record-slot reuse never recycles a callback identifier");
    check(native_store_checkpoint_capture(&f->store, &snapshot, &f->error) == EXEC_ERROR_UNSUPPORTED &&
          snapshot.impl == saved_snapshot &&
          native_store_checkpoint_restore(&snapshot, &f->error) == EXEC_ERROR_UNSUPPORTED &&
          capsule->callback_pins[0].id == (uint32_t)second,
          "unsupported checkpoint operations preserve existing snapshots and live callback leases");
    check(native_store_release_callback(&f->store, (uint32_t)second) == 0 &&
          native_store_checkpoint_restore(&snapshot, &f->error) == EXEC_OK,
          "a callback-free checkpoint can be restored after the last lease is released");
    int old_second = second;
    second = native_store_retain_callback(&f->store, f->engine, 1);
    check(second > old_second,
          "checkpoint restore never rewinds the process callback identifier serial");
    native_store_checkpoint_destroy(&snapshot);
    int child = 0;
    check(native_store_fork_process(&f->store, &child) == 0 &&
          native_store_clone_process_graph(&f->store, 1, child) == 0 &&
          native_store_set_active_process(&f->store, child) == 0 &&
          native_store_release_callback(&f->store, second) == 0 &&
          native_store_release_callback(&f->store, second) == -POSIX_EINVAL &&
          native_store_retain_callback(&f->store, native_store_active_capsule(&f->store)->engine, 1) > second &&
          native_store_set_active_process(&f->store, 1) == 0 &&
          native_store_release_callback(&f->store, second) == 0,
          "fork copies leases and their serial privately without borrowing parent engine pointers");
    uint32_t ids[NATIVE_CALLBACK_PIN_MAX];
    for (unsigned i = 0; i < NATIVE_CALLBACK_PIN_MAX; i++) {
        int id = native_store_retain_callback(&f->store, f->engine, 1);
        check(id > 0, "admit a callback lease up to the configured live bound");
        ids[i] = (uint32_t)id;
    }
    uint32_t serial = f->store.processes[0].last_callback_pin;
    check(native_store_retain_callback(&f->store, f->engine, 1) == -POSIX_ENOSPC &&
          f->store.processes[0].last_callback_pin == serial,
          "live callback exhaustion consumes no identifier");
    for (unsigned i = 0; i < NATIVE_CALLBACK_PIN_MAX; i++)
        check(native_store_release_callback(&f->store, ids[i]) == 0,
              "release every admitted callback lease without allocation");
    f->store.processes[0].last_callback_pin = INT32_MAX;
    check(native_store_retain_callback(&f->store, f->engine, 1) == -POSIX_EAGAIN &&
          !capsule->callback_pins[0].id,
          "callback identifier exhaustion refuses wraparound even with a free physical record");
    f->store.processes[0].last_callback_pin = serial; /* End the exhaustion injection. */
    int abandoned = native_store_retain_callback(&f->store, f->engine, 1);
    uint32_t finalizer = 0;
    check(exec_find_export(f->engine, "reason-finalizer", &finalizer, &f->error) == EXEC_OK,
          "find dispatcher code for compatibility image replacement");
    exec_table_element saved_target = f->engine->tables[0]->elements[1];
    f->engine->tables[0]->elements[1].func_idx = finalizer;
    check(native_store_bind_thread_finalizer_v2(&f->store, f->engine, 1) == 0 &&
          capsule->thread_finalizer_version == 2,
          "bind a dispatcher before replacing the image with a WAST handler");
    f->engine->tables[0]->elements[1] = saved_target;
    native_exec_request request = {.active = 1, .pid = 1,
        .handler_kind = NATIVE_EXEC_HANDLER_WAST, .handler_size = 8};
    request.handler_bytes = malloc(8);
    check(request.handler_bytes != NULL, "prepare handler replacement with a live callback lease");
    if (request.handler_bytes) {
        memcpy(request.handler_bytes, "(module)", 8);
        check(native_store_prepare_process_exec(&f->store, &request) == 0 &&
              native_store_commit_process_handler(&f->store, &request, NATIVE_PROCESS_HANDLER_WAST) == 0 &&
              !capsule->callback_pins && !capsule->callback_pin_count &&
              !capsule->thread_finalizer_owner && !capsule->thread_finalizer_version &&
              f->store.processes[0].last_callback_pin == (uint32_t)abandoned &&
              native_store_release_callback(&f->store, abandoned) == -POSIX_EINVAL,
              "handler replacement discards old leases without resetting the process serial");
        native_exec_request_destroy(&request);
    }
    destroy(f);
}

static void test_callback_unload(void) {
    fixture *f = create_callback_fixture();
    check(f != NULL, "load callback table invalidation fixture");
    if (!f) return;
    static const char source[] =
        "(module (import \"env\" \"memory\" (memory 1 32768 shared))"
        " (import \"env\" \"__indirect_function_table\" (table 2 funcref))"
        " (func $callback (export \"callback\") (param i32) (result i32) local.get 0)"
        " (elem (i32.const 1) $callback))";
    static const uint8_t dylink[] = {0,15,8,'d','y','l','i','n','k','.', '0',1,4,16,0,0,0};
    uint8_t *bytes = NULL; size_t length = 0; char message[256] = {0};
    int compiled = waste_wat_compile(source, sizeof(source)-1, &bytes, &length, message, sizeof(message)) == 0;
    uint8_t *grown = compiled ? realloc(bytes, length + sizeof(dylink)) : NULL;
    check(grown != NULL, "prepare a library with a table element inherited through fork");
    if (!grown) { free(bytes); destroy(f); return; }
    bytes = grown; memcpy(bytes + length, dylink, sizeof(dylink)); length += sizeof(dylink);
    posix_path_metadata directory = {.kind = POSIX_NODE_DIRECTORY, .mode = 0755};
    posix_path_metadata file = {.kind = POSIX_NODE_REGULAR, .mode = 0644, .size = (int64_t)length};
    int mounted = posix_kernel_path_add(f->store.kernel, "/usr/lib", &directory) == 0 &&
        posix_kernel_path_add_data(f->store.kernel, "/usr/lib/callback.so.wasm", &file, bytes, length) == 0;
    free(bytes);
    check(mounted && native_store_load_library(&f->store, "/usr/lib/callback.so.wasm", &f->error) == 0,
          "load the callback owner into the active process");
    native_process_capsule *parent = native_store_active_capsule(&f->store);
    if (!parent->loaded_library_count) { destroy(f); return; }
    int id = native_store_retain_callback(&f->store, f->engine, 1);
    check(id > 0 && native_store_unload_library(&f->store, 0) == -POSIX_EBUSY &&
          parent->loaded_libraries[0].ref_count == 1,
          "the last library close preserves its reference while a callback lease exists");
    int child = 0;
    check(native_store_fork_process(&f->store, &child) == 0 &&
          native_store_clone_process_graph(&f->store, 1, child) == 0 &&
          native_store_set_active_process(&f->store, child) == 0,
          "clone the registered callback module and its canonical table owner");
    native_process_capsule *peer = native_store_active_capsule(&f->store);
    check(native_store_release_callback(&f->store, id) == 0 &&
          native_store_unload_library(&f->store, 0) == 0 &&
          !peer->engine->tables[0]->elements[1].owner &&
          native_store_retain_callback(&f->store, peer->engine, 1) == -POSIX_EINVAL,
          "child unload clears lazy canonical table references before freeing the cloned owner");
    check(native_store_set_active_process(&f->store, 1) == 0 &&
          parent->engine->tables[0]->elements[1].owner &&
          native_store_release_callback(&f->store, id) == 0 &&
          native_store_unload_library(&f->store, 0) == 0 &&
          !parent->engine->tables[0]->elements[1].owner,
          "the parent retains an independent callback owner and clears its own table on final close");
    destroy(f);
}

static void test_live_join(void) {
    fixture *f = create(main_join, worker_wait);
    check(f != NULL, "load live create/join fixture");
    if (!f) return;
    native_process_capsule *capsule = native_store_active_capsule(&f->store);
    check(drive(f) == EXEC_YIELD && f->error.yield_reason == EXEC_YIELD_SELECT &&
          f->driver->selection.tid == 2 && f->spawns == 1 && f->starts == 1 &&
          capsule->initial_thread.join_target == 2 && capsule->initial_thread.next->joiner_tid == 1,
          "join suspends only the caller and the driver runs its newly created worker");
    f->now = 999;
    check(drive(f) == EXEC_YIELD && f->joins == 1 && f->starts == 1,
          "premature timer resume neither retries a blocked join nor restarts the worker");
    f->now = 1000;
    check(drive(f) == EXEC_OK && f->result.i32 == 183 && f->joins == 2 &&
          f->spawns == 1 && f->starts == 1 && capsule->thread_count == 1 &&
          f->store.kernel->thread_count == 1 && !capsule->initial_thread.join_target &&
          !capsule->initial_thread.module_count && f->engine->globals[0]->value.i32 == 4096,
          "join resumes once, consumes the worker result and reclaims its state from a live import");
    check(native_store_join_thread(&f->store, 2, NULL) == -POSIX_ESRCH,
          "a consumed join handle cannot name another thread");
    destroy(f);
}

static void test_exit_and_detach(void) {
    fixture *f = create(main_join,
        "i32.const 55 call $exit i32.const 999 global.set $shared i32.const 99");
    check(f != NULL, "load worker exit fixture");
    if (!f) return;
    check(drive(f) == EXEC_OK && f->result.i32 == 56 && f->exit_requests == 1 &&
          f->joins == 2 && f->starts == 1,
          "explicit worker exit is consumed without retrying its nonreturning import");
    destroy(f);
    f = create("i32.const 41 call $spawn drop i32.const 1337 call $exit "
        "i32.const 999 global.set $shared i32.const 99",
        "i64.const 1 call $join local.get $n i32.add");
    check(f != NULL, "load initial-thread exit fixture");
    if (!f) return;
    native_process_capsule *capsule = native_store_active_capsule(&f->store);
    check(drive(f) == EXEC_ERROR_EXIT && !f->error.exit_code && f->starts == 1 &&
          f->exit_requests == 1 && f->last_join_error == 0 &&
          capsule->initial_thread.state == NATIVE_PROCESS_EXITED &&
          capsule->initial_thread.joined && capsule->initial_thread.next->state == NATIVE_PROCESS_EXITED &&
          capsule->initial_thread.next->return_value.i32 == 1378 &&
          f->engine->globals[2]->value.i32 == 1,
          "initial thread exit leaves its worker alive and last-thread return exits with status zero");
    destroy(f);
    f = create("i32.const 41 call $spawn local.tee $tid call $detach drop "
        "local.get $tid call $join drop i64.const 2000 call $sleep global.get $shared", worker_wait);
    check(f != NULL, "load detached worker fixture");
    if (!f) return;
    capsule = native_store_active_capsule(&f->store);
    check(drive(f) == EXEC_YIELD && f->last_join_error == -POSIX_EINVAL &&
          f->driver->selection.tid == 2, "detaching a live worker does not terminate it and excludes joins");
    f->now = 1000;
    check(drive(f) == EXEC_YIELD && f->driver->selection.tid == 1 &&
          capsule->thread_count == 1 && f->store.kernel->thread_count == 1 &&
          !native_process_capsule_find_thread(capsule, 2),
          "detached return is reaped after another evaluator and kernel context are selected");
    f->now = 2000;
    check(drive(f) == EXEC_OK && f->result.i32 == 1 && f->starts == 1,
          "surviving initial thread resumes after detached worker teardown");
    destroy(f);
    f = create("i32.const 41 call $spawn drop i32.const 77", worker_wait);
    check(f != NULL, "load process-return fixture");
    if (!f) return;
    capsule = native_store_active_capsule(&f->store);
    capsule->is_application = f->driver->image_active = 1;
    check(drive(f) == EXEC_ERROR_EXIT && !f->error.exit_code && !f->starts &&
          capsule->initial_thread.state == NATIVE_PROCESS_EXITED &&
          capsule->initial_thread.next->state == NATIVE_PROCESS_EXITED,
          "returning from an application entry stops all its threads without running pending workers");
    destroy(f);
}

static void test_worker_result_without_host_output(void) {
    fixture *f = create("i32.const 41 call $spawn call $join global.set $shared i32.const 0", "local.get $n");
    check(f != NULL, "create a thread return with no host application result buffer");
    if (!f) return;
    check(native_process_driver_invoke(f->driver, &f->store, f->engine, f->main, NULL, 0,
              NULL, &f->result_count, &f->error) == EXEC_OK && f->starts == 1 &&
          f->engine->globals[2]->value.i32 == 41,
          "join retains the worker's result independently of the host's discarded root result");
    destroy(f);
}

static void test_join_ownership(void) {
    fixture *f = create("i32.const 0", "local.get $n");
    check(f != NULL, "load join ownership fixture");
    if (!f) return;
    native_process_capsule *capsule = native_store_active_capsule(&f->store);
    wasm_value arg = {.type = WASM_VALTYPE_I64, .i64 = 9}, result = {.type = WASM_VALTYPE_I32, .i32 = 123};
    uint64_t b = 999, c = 0, d = 0;
    check(native_store_create_thread(&f->store, f->worker, &arg, 1, 8192, 256, &b) == -POSIX_EINVAL &&
          native_store_create_thread(&f->store, f->worker, NULL, 0, 8192, 256, &b) == -POSIX_EINVAL &&
          b == 999 && capsule->thread_count == 1 && !capsule->initial_thread.module_count,
          "entry type/count admission rejects invalid arguments without publishing state");
    arg.type = WASM_VALTYPE_I32;
    check(native_store_create_thread(&f->store, f->worker, &arg, 1, 8192, 256, &b) == 0 && b == 2 &&
          native_store_create_thread(&f->store, f->worker, &arg, 1, 12288, 384, &c) == 0 && c == 3,
          "prepare three independent join contexts");
    check(native_store_join_thread(&f->store, b, &result) == -POSIX_EAGAIN && result.i32 == 123 &&
          native_store_select_thread(&f->store, b) == 0 &&
          native_store_join_thread(&f->store, c, NULL) == -POSIX_EAGAIN &&
          native_store_select_thread(&f->store, c) == 0,
          "blocked joins retain copied handle interests without changing output storage");
    check(native_store_join_thread(&f->store, 1, NULL) == -POSIX_EDEADLK &&
          !native_process_capsule_thread(capsule)->join_target &&
          !capsule->initial_thread.joiner_tid,
          "a three-thread join cycle is rejected without publishing an edge");
    check(native_store_join_thread(&f->store, b, NULL) == -POSIX_EINVAL &&
          native_store_detach_thread(&f->store, b) == -POSIX_EINVAL &&
          native_store_remove_thread(&f->store, b) == -POSIX_EBUSY &&
          native_store_join_thread(&f->store, c, NULL) == -POSIX_EDEADLK,
          "competing joins, detach and removal preserve the original join owner's claim");
    check(native_store_select_thread(&f->store, 1) == 0,
          "select initial join owner for cancellation");
    native_store_cancel_thread_join(&f->store);
    check(!capsule->initial_thread.join_target &&
          !native_process_capsule_find_thread(capsule, b)->joiner_tid,
          "canceling a join releases its claim and leaves the target joinable");
    check(native_store_select_thread(&f->store, b) == 0,
          "select the second join owner for cancellation");
    native_store_cancel_thread_join(&f->store);
    check(native_store_select_thread(&f->store, c) == 0 &&
          native_store_join_thread(&f->store, b, NULL) == -POSIX_EAGAIN &&
          native_store_finish_thread(&f->store, &arg) == 2 &&
          !native_process_capsule_find_thread(capsule, b)->joiner_tid,
          "terminating a joiner releases its claim without detaching its target");
    check(native_store_select_thread(&f->store, 1) == 0 &&
          native_store_detach_thread(&f->store, c) == 0 &&
          native_store_join_thread(&f->store, c, NULL) == -POSIX_ESRCH,
          "detaching an already finished worker reclaims its stale handle");
    check(native_store_create_thread(&f->store, f->worker, &arg, 1, 12288, 384, &d) == 0 && d > c &&
          native_store_detach_thread(&f->store, d) == 0 &&
          native_store_detach_thread(&f->store, d) == -POSIX_EINVAL &&
          native_store_select_thread(&f->store, d) == 0 &&
          native_store_finish_thread(&f->store, NULL) == 2 &&
          native_store_select_thread(&f->store, 1) == 0,
          "detached handles are nonrecycled and remain alive until their entry completes");
    native_store_reap_detached_threads(&f->store);
    check(!native_process_capsule_find_thread(capsule, d) &&
          native_store_select_thread(&f->store, b) == 0 &&
          native_store_finish_thread(&f->store, &arg) == 1 &&
          native_store_select_thread(&f->store, 1) == 0 &&
          native_store_join_thread(&f->store, b, &result) == 0 && result.i32 == 9 &&
          capsule->thread_count == 1 && f->store.kernel->thread_count == 1 &&
          !capsule->initial_thread.module_count,
          "completed joins and detached reaping release every inactive evaluator and kernel context");
    destroy(f);
}

static void test_process_termination(void) {
    fixture *f = create("i32.const 0", "local.get $n");
    check(f != NULL, "load process-wide signal fixture");
    if (!f) return;
    uint64_t tid = 0;
    wasm_value arg = {.type = WASM_VALTYPE_I32, .i32 = 9};
    native_process_capsule *capsule = native_store_active_capsule(&f->store);
    check(native_store_create_thread(&f->store, f->worker, &arg, 1, 8192, 256, &tid) == 0 &&
          native_store_select_thread(&f->store, tid) == 0 &&
          posix_kernel_wait_until(f->store.kernel, 1000) == -POSIX_EAGAIN &&
          native_store_select_thread(&f->store, 1) == 0 &&
          posix_kernel_wait_until(f->store.kernel, 2000) == -POSIX_EAGAIN,
          "prepare two blocked sibling kernel contexts for a fatal process signal");
    check(native_store_signal_process(&f->store, 1, 15) == 0 &&
          f->store.processes[0].zombie && f->store.processes[0].exit_status == 15 &&
          capsule->initial_thread.state == NATIVE_PROCESS_EXITED &&
          capsule->initial_thread.next->state == NATIVE_PROCESS_EXITED &&
          !f->store.kernel->initial_thread.wait.active &&
          !f->store.kernel->initial_thread.next->wait.active,
          "one fatal process status stops all siblings and cancels every wait");
    destroy(f);
    f = create("i32.const 0", "local.get $n");
    check(f != NULL, "load child process exit fixture");
    if (!f) return;
    int child = 0, status = 0;
    check(native_store_fork_process(&f->store, &child) == 0 &&
          native_store_set_active_process(&f->store, child) == 0 &&
          native_store_create_thread(&f->store, f->worker, &arg, 1, 8192, 256, &tid) == 0,
          "create a child process with two thread records");
    capsule = native_store_active_capsule(&f->store);
    check(native_store_exit_process(&f->store, 7) == 0 &&
          capsule->initial_thread.state == NATIVE_PROCESS_EXITED &&
          capsule->initial_thread.next->state == NATIVE_PROCESS_EXITED &&
          native_store_set_active_process(&f->store, 1) == 0 &&
          native_store_wait_process(&f->store, child, 0, &status) == child && status == (7 << 8),
          "process exit stops and reaps all thread records with one child wait status");
    destroy(f);
}

static uint64_t pump_tick(void *context) { return ++((fixture *)context)->now; }

static void test_process_thread_fairness(void) {
    fixture *f = create(
        "global.get $shared i32.const 100 i32.eq if (result i32) "
        "block $done loop $cpu global.get $shared i32.const 2100 i32.ge_u br_if $done "
        "global.get $shared i32.const 1 i32.add global.set $shared br $cpu end end i32.const 23 "
        "else i64.const 2 call $join drop i64.const 3 call $join drop "
        "i64.const 4 call $join drop i64.const 5 call $join drop i32.const 0 end",
        "block $done loop $cpu local.get $n i32.eqz br_if $done "
        "local.get $n i32.const 1 i32.sub local.set $n br $cpu end end i32.const 7");
    check(f != NULL, "load CPU-bound process/thread fairness fixture");
    if (!f) return;
    int child = 0;
    check(native_store_fork_process(&f->store, &child) == 0,
          "create a CPU-bound peer process before adding parent worker threads");
    native_process_capsule *peer = native_store_process_capsule(&f->store, child);
    if (!peer || !peer->engine) { destroy(f); return; }
    peer->is_application = 1;
    peer->engine->globals[2]->value.i32 = 100;
    wasm_value arg = {.type = WASM_VALTYPE_I32, .i32 = 10000};
    for (unsigned i = 0; i < 4; i++) {
        uint64_t tid = 0;
        check(native_store_create_thread(&f->store, f->worker, &arg, 1,
                  8192 + i * 4096, 256 + i * 128, &tid) == 0 && tid == i + 2,
              "add a runnable worker without multiplying the parent process's scheduling share");
    }
    f->store.execution_control.pump_quantum_ns = 1;
    f->store.execution_control.pump_clock_now = pump_tick;
    f->store.execution_control.pump_clock_context = f;
    exec_status status = EXEC_OK;
    unsigned pumps = 0, previous = 0, share_errors = 0, peer_turns = 0;
    for (unsigned i = 0; i < 512; i++) {
        status = drive(f);
        if (status != EXEC_YIELD) break;
        if (f->error.yield_reason != EXEC_YIELD_PUMP) { share_errors++; break; }
        pumps++;
        if (!f->store.processes[1].zombie) {
            unsigned pid = (unsigned)f->driver->selection.pid;
            if (pid == previous) share_errors++;
            previous = pid;
            if (pid == (unsigned)child) peer_turns++;
        }
    }
    check(status == EXEC_OK && f->result.i32 == 0 && pumps > 8 && !share_errors &&
          peer_turns > 1 && f->starts == 4 && f->engine->globals[2]->value.i32 == 4 &&
          f->store.processes[1].zombie && peer->engine->globals[2]->value.i32 == 2100,
          "bounded opcode yields rotate processes before threads while every CPU-bound worker progresses");
    int wait_status = -1;
    check(native_store_wait_process(&f->store, child, 0, &wait_status) == child &&
          wait_status == 0 && native_store_active_capsule(&f->store)->thread_count == 1,
          "CPU-bound peer exit remains independently waitable after all parent joins");
    destroy(f);
}

static fixture *create_sched_yield(unsigned mode, int shared, const char *body) {
    static const char *forms[] = {
        "call $yield", "i32.const 0 call_indirect (type $y)", "ref.func $yield call_ref $y",
        "return_call $yield", "i32.const 0 return_call_indirect (type $y)",
        "ref.func $yield return_call_ref $y"
    };
    fixture *f = create_empty();
    if (!f || mode >= sizeof(forms) / sizeof(*forms)) { destroy(f); return NULL; }
    char wat[4096], message[256] = {0};
    int size = snprintf(wat, sizeof(wat),
        "(module (type $y (func (result i32)))"
        " (import \"waste_kernel\" \"sched_yield_v1\" (func $yield (type $y)))"
        " (import \"lifecycle\" \"join\" (func $join (param i64) (result i32)))"
        " (import \"env\" \"sigsetjmp\" (func $setjmp (param i32 i32) (result i32)))"
        " (import \"env\" \"siglongjmp\" (func $longjmp (param i32 i32)))"
        " (import \"waste_kernel\" \"sigaction_v1\" (func $action (param i32 i32 i32) (result i32)))"
        " (memory %s) (table 3 funcref) (elem (i32.const 0) $yield) (elem (i32.const 2) $handler)"
        " (data (i32.const 128) \"\\02\\00\\00\\00\")"
        " (global (export \"__stack_pointer\") (mut i32) (i32.const 4096))"
        " (global (export \"__tls_base\") (mut i32) (i32.const 128))"
        " (global $before (export \"before\") (mut i32) (i32.const 0))"
        " (global $after (export \"after\") (mut i32) (i32.const 0))"
        " (global $payload (mut i32) (i32.const 0))"
        " (global $child (mut i32) (i32.const 0))"
        " (func $handler (param i32) i32.const 64 i32.const 23 call $longjmp)"
        " (func $leaf (param $n i32) (result i32)"
        "  global.get $before i32.const 1 i32.add global.set $before"
        "  local.get $n global.set $payload %s %s)"
        " (func (export \"worker\") (param $n i32) (result i32) (local $i i32)"
        "  loop $again local.get $n call $leaf drop"
        "   local.get $i i32.const 1 i32.add local.tee $i i32.const 16 i32.lt_u br_if $again end local.get $n)"
        " (func (export \"main\") (result i32) (local $i i32) %s))",
        shared ? "1 2 shared" : "1", forms[mode],
        mode < 3 ? "global.get $after i32.const 1 i32.add global.set $after" : "", body);
    uint8_t *bytes = NULL; size_t length = 0;
    int ok = size > 0 && (size_t)size < sizeof(wat) &&
        !waste_wat_compile(wat, (size_t)size, &bytes, &length, message, sizeof(message)) &&
        native_load_module(&f->store, NULL, bytes, length, &f->engine, &f->error) == EXEC_OK;
    free(bytes);
    if (!ok || !native_store_add(&f->store, f->engine, NULL, NULL)) {
        fprintf(stderr, "yield fixture: %s %s\n", message, f->error.message);
        exec_free(f->engine); f->engine = NULL; destroy(f); return NULL;
    }
    native_process_capsule *capsule = native_store_active_capsule(&f->store);
    if (exec_find_export(f->engine, "main", &f->main, &f->error) != EXEC_OK ||
        exec_find_export(f->engine, "worker", &f->worker, &f->error) != EXEC_OK ||
        native_process_capsule_select_entry(capsule, f->engine, f->main, NULL, 0)) {
        destroy(f); return NULL;
    }
    capsule->is_application = 1;
    return f;
}

static void test_sched_yield(void) {
    const char *twice = "i32.const 123 call $leaf drop i32.const 456 call $leaf drop i32.const 0";
    for (unsigned mode = 0; mode < 6; mode++) for (int shared = 0; shared < 2; shared++) {
        fixture *f = create_sched_yield(mode, shared, twice);
        check(f != NULL, "load real zero-argument scheduler import and call-form fixture");
        if (!f) continue;
        posix_kernel_set_clock(f->store.kernel, NULL, NULL);
        exec_status status = drive(f);
        unsigned pumps = status == EXEC_YIELD;
        native_process_capsule *capsule = native_store_active_capsule(&f->store);
        check(status == EXEC_YIELD && f->error.yield_reason == EXEC_YIELD_PUMP &&
              capsule->initial_thread.state == NATIVE_PROCESS_RUNNABLE &&
              !posix_kernel_wait_active(f->store.kernel) && f->engine->globals[2]->value.i32 == 1,
              "explicit yield hands off without a clock, descriptor or kernel wait");
        exec_continuation *saved = calloc(1, sizeof(*saved));
        check(saved && exec_continuation_capture(f->engine, saved, &f->error) == EXEC_OK,
              "capture a pending scheduler import, including tail-called imports");
        if (!saved) { destroy(f); continue; }
        memset(f->engine->evaluator.host_call_tokens, 0, sizeof(f->engine->evaluator.host_call_tokens));
        check(exec_continuation_restore(saved, &f->error) == EXEC_OK,
              "restore the activation token before retrying the scheduler import");
        exec_continuation_destroy(saved); free(saved);
        for (unsigned i = 0; status == EXEC_YIELD && i < 8; i++) {
            status = drive(f);
            if (status == EXEC_YIELD) pumps++;
        }
        int resumed = status == EXEC_ERROR_EXIT && !f->error.exit_code && pumps == 2 &&
              f->engine->globals[2]->value.i32 == 2 &&
              f->engine->globals[3]->value.i32 == (mode < 3 ? 2 : 0) &&
              f->engine->globals[4]->value.i32 == 456;
        if (!resumed) fprintf(stderr, "scheduler mode=%u shared=%d status=%d pumps=%u before=%d after=%d payload=%d: %s\n",
            mode, shared, status, pumps, f->engine->globals[2]->value.i32,
            f->engine->globals[3]->value.i32, f->engine->globals[4]->value.i32, f->error.message);
        check(resumed,
              "direct, indirect, reference and tail calls resume once without repeating wrapper effects");
        destroy(f);
    }
    fixture *f = create_sched_yield(0, 0, twice);
    check(f != NULL, "load scheduler admission and activation-exhaustion fixture");
    if (!f) return;
    native_host_binding binding = {0};
    check(guest_posix_host_resolver("waste_kernel", "sched_yield_v1", &f->store, &binding) &&
          binding.control == EXEC_HOST_CONTROL_YIELD && binding.scalar_signature &&
          !binding.scalar_signature->param_count && binding.scalar_signature->result_count == 1,
          "scheduler import exposes an immutable zero-argument i32 contract");
    wasm_value result = {0}; int count = 0;
    check(binding.function(&f->store, NULL, 1, &result, &count, &f->error, f->engine) == EXEC_OK &&
          result.i32 == -POSIX_EINVAL, "scheduler admission rejects argument-count mismatches");
    native_process_capsule *capsule = native_store_active_capsule(&f->store);
    capsule->is_application = 0;
    check(binding.function(&f->store, NULL, 0, &result, &count, &f->error, f->engine) == EXEC_OK &&
          result.i32 == -POSIX_ENOSYS, "scheduler admission rejects isolated non-application contexts");
    capsule->is_application = 1; f->store.execution_control.synchronous_callbacks = 1;
    check(binding.function(&f->store, NULL, 0, &result, &count, &f->error, f->engine) == EXEC_OK &&
          result.i32 == -POSIX_ENOSYS, "synchronous handlers cannot publish a scheduler handoff");
    f->store.execution_control.synchronous_callbacks = 0;
    f->engine->evaluator.next_host_call_token = UINT64_MAX;
    check(exec_invoke(f->engine, f->main, NULL, 0, &result, &count, &f->error) == EXEC_ERROR_RESOURCE &&
          !strcmp(f->error.message, "host call activation space exhausted") && !posix_kernel_wait_active(f->store.kernel),
          "scheduler activation exhaustion is a resource error without a partial handoff");
    destroy(f);

    for (unsigned mode = 0; mode < 6; mode++) for (int shared = 0; shared < 2; shared++) {
        f = create_sched_yield(mode, shared,
            "i32.const 10 i32.const 128 i32.const 0 call $action drop "
            "i32.const 64 i32.const 1 call $setjmp if (result i32) "
            "i32.const 789 call $leaf drop i32.const 0 else i32.const 123 call $leaf drop i32.const 0 end");
        check(f != NULL, "load signal recovery after a pending scheduler handoff");
        if (!f) return;
        check(drive(f) == EXEC_YIELD && f->error.yield_reason == EXEC_YIELD_PUMP &&
              f->engine->globals[2]->value.i32 == 1 &&
              !native_store_signal_thread(&f->store, 1, 10), "queue a directed signal while the scheduler import is pending");
        exec_status recovery = drive(f);
        if (recovery != EXEC_YIELD || f->engine->globals[4]->value.i32 != 789)
            fprintf(stderr, "yield recovery status=%d before=%d payload=%d: %s\n", recovery,
                f->engine->globals[2]->value.i32, f->engine->globals[4]->value.i32, f->error.message);
        check(recovery == EXEC_YIELD && f->error.yield_reason == EXEC_YIELD_PUMP &&
              f->engine->globals[2]->value.i32 == 2 && f->engine->globals[4]->value.i32 == 789,
              "a pending signal jumps before the next caller opcode and the reused depth yields afresh");
        check(drive(f) == EXEC_ERROR_EXIT && !f->error.exit_code && f->engine->globals[2]->value.i32 == 2,
              "the fresh scheduler import resumes once after non-local recovery");
        destroy(f);
    }

    for (unsigned mode = 0; mode <= 3; mode += 3) for (int shared = 0; shared < 2; shared++) {
        f = create_sched_yield(mode, shared,
            "i32.const 123 call $leaf drop i32.const 456 call $leaf drop "
            "global.get $child i32.eqz if call $yield drop end i32.const 0");
        check(f != NULL, "load fork of a pending scheduler activation");
        if (!f) return;
        posix_kernel_set_clock(f->store.kernel, NULL, NULL);
        check(drive(f) == EXEC_YIELD, "suspend once before cloning the scheduler activation");
        int child = 0;
        check(!native_store_fork_process(&f->store, &child), "fork the pending scheduler continuation");
        native_process_capsule *peer = native_store_process_capsule(&f->store, child);
        if (peer && peer->engine) peer->engine->globals[5]->value.i32 = 1;
        exec_status status = EXEC_YIELD;
        unsigned pumps = 0;
        for (unsigned i = 0; status == EXEC_YIELD && i < 16; i++) {
            status = drive(f);
            if (status == EXEC_YIELD) pumps++;
        }
        if (status != EXEC_ERROR_EXIT || pumps != 3 || !f->store.processes[1].zombie ||
            !peer || !peer->engine || peer->engine->globals[2]->value.i32 != 2)
            fprintf(stderr, "fork yield mode=%u shared=%d status=%d pumps=%u zombie=%d before=%d child=%d: %s\n",
                mode, shared, status, pumps, f->store.processes[1].zombie,
                f->engine->globals[2]->value.i32, peer && peer->engine ? peer->engine->globals[2]->value.i32 : -1,
                f->error.message);
        check(status == EXEC_ERROR_EXIT && !f->error.exit_code && pumps == 3 &&
              peer && peer->engine && f->store.processes[1].zombie &&
              f->engine->globals[2]->value.i32 == 2 && peer->engine->globals[2]->value.i32 == 2 &&
              f->engine->globals[3]->value.i32 == (mode ? 0 : 2) &&
              peer->engine->globals[3]->value.i32 == (mode ? 0 : 2),
              "parent and child complete the inherited handoff once without replay or an extra pump");
        destroy(f);
    }

    f = create_sched_yield(0, 0,
        "loop $again i32.const 123 call $leaf drop local.get $i i32.const 1 i32.add "
        "local.tee $i i32.const 16 i32.lt_u br_if $again end "
        "i64.const 2 call $join drop i64.const 3 call $join drop i32.const 0");
    check(f != NULL, "load clockless cooperative process/thread fairness fixture");
    if (!f) return;
    int child = 0;
    check(!native_store_fork_process(&f->store, &child), "fork a runnable peer before adding threads");
    native_process_capsule *peer = native_store_process_capsule(&f->store, child);
    wasm_value argument = {.type = WASM_VALTYPE_I32, .i32 = 17};
    uint64_t tid = 0;
    check(!native_store_create_thread(&f->store, f->worker, &argument, 1, 8192, 256, &tid) && tid == 2 &&
          !native_store_create_thread(&f->store, f->worker, &argument, 1, 12288, 512, &tid) && tid == 3,
          "admit two peers sharing the process scheduling share");
    posix_kernel_set_clock(f->store.kernel, NULL, NULL);
    exec_status status; unsigned pumps = 0, previous = 0, share_errors = 0;
    for (unsigned i = 0; i < 128; i++) {
        status = drive(f);
        if (status != EXEC_YIELD) break;
        pumps++;
        if (f->error.yield_reason != EXEC_YIELD_PUMP) share_errors++;
        if (!f->store.processes[1].zombie) {
            unsigned pid = (unsigned)f->driver->selection.pid;
            if (pid == previous) share_errors++;
            previous = pid;
        }
    }
    check(status == EXEC_ERROR_EXIT && !f->error.exit_code && pumps == 64 && !share_errors &&
          f->engine->globals[2]->value.i32 == 48 && f->engine->globals[3]->value.i32 == 48 &&
          peer && peer->engine && peer->engine->globals[2]->value.i32 == 16 &&
          peer->engine->globals[3]->value.i32 == 16 && f->store.processes[1].zombie,
          "explicit handoffs rotate processes before threads and preserve every continuation");
    destroy(f);
}

static int parse_dylink_body(const uint8_t *body, size_t size, native_dylink_info *info) {
    uint8_t bytes[1024] = {0,97,115,109,1,0,0,0,0};
    if (size > sizeof(bytes) - 32) return -1;
    size_t offset = 9;
    uint32_t length = (uint32_t)size + 9;
    do {
        uint8_t byte = length & 127; length >>= 7;
        bytes[offset++] = byte | (length ? 128 : 0);
    } while (length);
    bytes[offset++] = 8; memcpy(bytes + offset, "dylink.0", 8); offset += 8;
    memcpy(bytes + offset, body, size);
    /* The parser borrows names, so validate them here while bytes are alive. */
    int status = native_parse_dylink(bytes, offset + size, info);
    if (!status) for (uint32_t i = 0; i < info->needed_count; i++)
        check(info->needed_names[i] >= bytes + offset &&
              info->needed_names[i] + info->needed_lengths[i] <= bytes + offset + size,
              "NEEDED names borrow bounded source slices");
    return status;
}

static void test_dylink_metadata(void) {
    native_dylink_info info;
    static const uint8_t needed_first[] = {2,5,2,1,'a',1,'b',1,4,16,21,3,2};
    static const uint8_t needed_last[] = {1,4,16,21,3,2,2,5,2,1,'a',1,'b'};
    check(!parse_dylink_body(needed_first, sizeof(needed_first), &info) &&
          info.needed_count == 2 && info.memory_size == 16 && info.memory_alignment == 21 &&
          info.table_size == 3 && info.table_alignment == 2,
          "NEEDED before memory info preserves both metadata subsections");
    check(!parse_dylink_body(needed_last, sizeof(needed_last), &info) &&
          info.needed_count == 2 && info.memory_size == 16,
          "NEEDED after memory info is not skipped by an early parser return");
    check(!parse_dylink_body(needed_first, 7, &info) && !info.memory_size &&
          !info.table_size && info.needed_count == 2,
          "optional absent memory info defaults to zero without discarding dependencies");
    static const struct { uint8_t body[16]; size_t size; } bad[] = {
        {{2,1,33},3}, {{2,2,1,0},4}, {{2,3,1,1,0},5},
        {{2,4,1,2,0xc0,0x80},6}, {{2,3,1,2,'a'},5}, {{2,2,0,0},4},
        {{1,4,0,32,0,0},6}, {{1,4,0,0,0,32},6}, {{1,5,0,0,0,0,0},7},
        {{1,4,0,0,0,0,1,4,0,0,0,0},12}, {{2,0},2}, {{1,4,0,0},4}
    };
    for (size_t i = 0; i < sizeof(bad) / sizeof(*bad); i++)
        check(parse_dylink_body(bad[i].body, bad[i].size, &info) != 0,
              "malformed dependency and memory metadata are rejected");
    uint8_t maximum[67] = {2,65,32};
    for (unsigned i = 0; i < 32; i++) { maximum[3 + 2*i] = 1; maximum[4 + 2*i] = 'a'; }
    check(!parse_dylink_body(maximum, sizeof(maximum), &info) && info.needed_count == 32,
          "dependency metadata accepts the exact bounded maximum");
    uint8_t header[] = {0,97,115,109,2,0,0,0};
    check(native_parse_dylink(header, sizeof(header), &info) != 0,
          "metadata parser rejects unsupported Wasm versions");
}

static void test_library_region_alignment(void) {
    static const uint8_t metadata[][21] = {
        {0,15,8,'d','y','l','i','n','k','.','0',1,4,16,21,1,2},
        {0,19,8,'d','y','l','i','n','k','.','0',1,8,255,255,255,255,15,0,0,0},
        {0,15,8,'d','y','l','i','n','k','.','0',1,4,16,0,7,0}
    };
    static const size_t lengths[] = {17,21,17};
    static const char module[] =
        "(module (import \"env\" \"memory\" (memory 1 32768 shared))"
        " (import \"env\" \"__indirect_function_table\" (table 2 funcref))"
        " (import \"lifecycle\" \"yield_ctor\" (func $ctor (result i32)))"
        " (func (export \"__wasm_call_ctors\") call $ctor drop)"
        " (func (export \"marker\") (result i32) i32.const 9))";
    for (unsigned test = 0; test < 3; test++) {
        fixture *f = create_constructor_fixture();
        check(f != NULL, "create actual dylink region-alignment fixture");
        if (!f) return;
        f->engine->tables[0]->has_max = 1;
        f->engine->tables[0]->max_size = 8;
        uint32_t region_count = native_store_active_capsule(&f->store)->region_count;
        uint64_t memory_pages = f->engine->memory->pages;
        uint8_t *bytes = NULL; size_t length = 0; char message[256] = {0};
        int ok = !waste_wat_compile(module, sizeof(module) - 1, &bytes, &length, message, sizeof(message));
        uint8_t *grown = ok ? realloc(bytes, length + lengths[test]) : NULL;
        if (grown) {
            bytes = grown; memcpy(bytes + length, metadata[test], lengths[test]); length += lengths[test];
            posix_path_metadata file = {.kind = POSIX_NODE_REGULAR, .mode = 0644, .size = (int64_t)length};
            ok = !posix_kernel_path_add_data(f->store.kernel, "/usr/lib/aligned.so.wasm", &file, bytes, length);
        } else ok = 0;
        free(bytes);
        check(ok, "mount bounded region metadata without large guest allocations");
        if (!ok) { destroy(f); continue; }
        int status = native_store_load_library_with_flags(&f->store, "/usr/lib/aligned.so.wasm", 0, &f->error);
        native_process_capsule *capsule = native_store_active_capsule(&f->store);
        if (!test) {
            native_loaded_library *library = capsule->loaded_library_count ? &capsule->loaded_libraries[0] : NULL;
            check(!status && library && library->memory_base && !(library->memory_base & ((1u << 21) - 1)) &&
                  library->table_base == 4 && f->engine->tables[0]->size == 5,
                  "region allocation honors memory-page and function-table alignment before publication");
        } else {
            check(status == -POSIX_ENOMEM && !capsule->loaded_library_count &&
                  f->engine->tables[0]->size == 2 && f->engine->tables[0]->max_size == 8 &&
                  !f->yield_ctor_calls && capsule->region_count == region_count &&
                  f->engine->memory->pages == memory_pages && !f->store.library_group_plan,
                  "oversized memory or bounded table rejects before region mutation and constructors");
        }
        destroy(f);
    }
}

static void test_got_table_admission_case(const char *symbol, unsigned retained) {
    fixture *f = create_constructor_fixture();
    check(f != NULL, "create bounded GOT function-publication fixture");
    if (!f) return;
    if (retained) {
        int status = native_store_load_library(&f->store, "/usr/lib/leaf.so.wasm", &f->error);
        check(!status, "publish a dynamic provider before bounded GOT admission");
        if (status) { destroy(f); return; }
    }
    char module[512];
    int written = snprintf(module, sizeof(module),
        "(module (import \"GOT.func\" \"%s\" (global $target (mut i32)))"
        " (import \"lifecycle\" \"yield_ctor\" (func $ctor (result i32)))"
        " (func (export \"__wasm_call_ctors\") call $ctor drop)"
        " (func (export \"target\") (result i32) global.get $target))", symbol);
    static const uint8_t metadata[] = {0,15,8,'d','y','l','i','n','k','.','0',1,4,0,0,0,0};
    uint8_t *bytes = NULL; size_t length = 0; char message[256] = {0};
    int ok = written > 0 && (size_t)written < sizeof(module) &&
        !waste_wat_compile(module, (size_t)written, &bytes, &length, message, sizeof(message));
    uint8_t *grown = ok ? realloc(bytes, length + sizeof(metadata)) : NULL;
    if (grown) {
        bytes = grown; memcpy(bytes + length, metadata, sizeof(metadata)); length += sizeof(metadata);
        posix_path_metadata file = {.kind = POSIX_NODE_REGULAR, .mode = 0644, .size = (int64_t)length};
        ok = !posix_kernel_path_add_data(f->store.kernel, "/usr/lib/bounded-got.so.wasm", &file, bytes, length);
    } else ok = 0;
    free(bytes);
    check(ok, "mount GOT reference to a function with no existing table slot");
    if (!ok) { destroy(f); return; }
    exec_table *table = f->engine->tables[0];
    table->has_max = 1; table->max_size = table->size;
    uint64_t size = table->size;
    native_process_capsule *capsule = native_store_active_capsule(&f->store);
    int status = native_store_load_library_with_flags(&f->store, "/usr/lib/bounded-got.so.wasm", 0, &f->error);
    check(status == -POSIX_ENOEXEC && f->error.status == EXEC_ERROR_RESOURCE &&
          capsule->loaded_library_count == retained &&
          table->size == size && table->max_size == size && !f->yield_ctor_calls,
          "GOT function publication respects the process maximum without entering constructors");
    if (retained) check(capsule->loaded_libraries[0].ref_count == 1,
          "failed GOT publication rolls back its provisional provider interest");
    table->max_size = size + 1;
    memset(&f->error, 0, sizeof(f->error));
    if (retained) {
        static const char path[] = "/usr/lib/bounded-got.so.wasm";
        uint32_t load = 0;
        int ready = exec_memory_write(f->engine->memory, 256, path, sizeof(path) - 1, &f->error) == EXEC_OK &&
            exec_find_export(f->engine, "load_library", &load, &f->error) == EXEC_OK;
        check(ready, "select a real yielding guest activation for a lifetime-only GOT provider");
        if (!ready) { destroy(f); return; }
        f->yield_ctor_wait = 1;
        exec_status yielded = exec_invoke(f->engine, load, NULL, 0,
            &f->result, &f->result_count, &f->error);
        check(yielded == EXEC_YIELD && capsule->loaded_library_count == 2 &&
              !capsule->loaded_libraries[1].scope_dependency_count &&
              capsule->loaded_libraries[1].dependency_count == 1 &&
              capsule->loaded_libraries[0].ref_count == 2,
              "a suspended constructor owns the extra provider without adding it to its search scope");
        f->yield_ctor_released = 1;
        memset(&f->error, 0, sizeof(f->error));
        yielded = exec_invoke(f->engine, load, NULL, 0, &f->result, &f->result_count, &f->error);
        check(yielded == EXEC_OK && !capsule->loaded_libraries[1].scope_dependency_count &&
              capsule->loaded_libraries[1].dependency_count == 1,
              "resuming the same activation preserves the declared prefix and its provider interest");
        status = yielded == EXEC_OK ? 0 : -POSIX_ENOEXEC;
    } else status = native_store_load_library_with_flags(&f->store, "/usr/lib/bounded-got.so.wasm", 0, &f->error);
    check(!status && capsule->loaded_library_count == retained + 1 &&
          table->size == size + 1 && table->max_size == size + 1 && f->yield_ctor_calls == (retained ? 2 : 1) &&
          (!retained || capsule->loaded_libraries[0].ref_count == 2),
          "corrected GOT capacity retries successfully and retains its selected provider once");
    check(!native_store_unload_library(&f->store, retained) &&
          (!retained || capsule->loaded_libraries[0].ref_count == 1),
          "closing the corrected consumer releases its provider interest once");
    if (retained) check(!native_store_unload_library(&f->store, 0),
          "the dynamic provider retires after the final user closes");
    destroy(f);
}

static void test_got_table_admission(void) {
    test_got_table_admission_case("main", 0);
    test_got_table_admission_case("leaf_marker", 1);
}

static int mount_table_plan_member(fixture *f, const char *path, const char *imports, uint8_t slots) {
    char module[1024], message[256] = {0};
    int written = snprintf(module, sizeof(module),
        "(module (import \"env\" \"memory\" (memory 1 32768 shared))"
        " (import \"env\" \"__indirect_function_table\" (table 0 funcref))"
        " (import \"lifecycle\" \"yield_ctor\" (func $ctor (result i32))) %s"
        " (func (export \"value\") (result i32) i32.const 42)"
        " (func (export \"__wasm_call_ctors\") call $ctor drop))", imports);
    uint8_t metadata[] = {0,15,8,'d','y','l','i','n','k','.','0',1,4,16,0,0,0};
    metadata[15] = slots;
    uint8_t *bytes = NULL; size_t size = 0;
    int ok = written > 0 && (size_t)written < sizeof(module) &&
        !waste_wat_compile(module, (size_t)written, &bytes, &size, message, sizeof(message));
    uint8_t *grown = ok ? realloc(bytes, size + sizeof(metadata)) : NULL;
    if (grown) {
        bytes = grown; memcpy(bytes + size, metadata, sizeof(metadata)); size += sizeof(metadata);
        posix_path_metadata file = {.kind = POSIX_NODE_REGULAR, .mode = 0644, .size = (int64_t)size};
        ok = !posix_kernel_path_add_data(f->store.kernel, path, &file, bytes, size);
    } else ok = 0;
    free(bytes);
    return ok;
}

static void test_group_table_admission(void) {
    fixture *f = create_constructor_fixture();
    check(f != NULL, "create aggregate table-admission fixture");
    if (!f) return;
    int ready = mount_table_plan_member(f, "/usr/lib/waste/shared-v1/table-plan-leaf.so.wasm", "", 3) &&
        mount_table_plan_member(f, "/usr/lib/table-plan-parent.so.wasm",
            "(import \"table-plan-leaf\" \"value\" (func (result i32)))", 4);
    check(ready, "mount two members that fit individually and exceed aggregate capacity");
    if (!ready) { destroy(f); return; }
    native_process_capsule *capsule = native_store_active_capsule(&f->store);
    exec_table *table = f->engine->tables[0];
    table->has_max = 1; table->max_size = 8;
    uint32_t regions = capsule->region_count;
    uint64_t pages = f->engine->memory->pages;
    int status = native_store_load_library_with_flags(&f->store, "/usr/lib/table-plan-parent.so.wasm", 0, &f->error);
    check(status == -POSIX_ENOMEM && f->error.status == EXEC_ERROR_RESOURCE &&
          !capsule->loaded_library_count && table->size == 2 && table->max_size == 8 &&
          capsule->region_count == regions && f->engine->memory->pages == pages && !f->yield_ctor_calls,
          "aggregate metadata rejection occurs before the first dependency constructor or region reservation");
    table->max_size = 9;
    memset(&f->error, 0, sizeof(f->error));
    status = native_store_load_library_with_flags(&f->store, "/usr/lib/table-plan-parent.so.wasm", 0, &f->error);
    check(!status && capsule->loaded_library_count == 2 && table->size == 9 && table->max_size == 9 &&
          capsule->loaded_libraries[0].table_base == 2 && capsule->loaded_libraries[1].table_base == 5 &&
          f->yield_ctor_calls == 2,
          "an explicitly corrected capacity admits the same dependency group at its exact bound");
    check(!native_store_unload_library(&f->store, 1) &&
          !capsule->loaded_libraries[0].engine && !capsule->loaded_libraries[1].engine && table->max_size == 9,
          "exact-bound unload releases both owners without changing the declared maximum");
    destroy(f);
}

static void test_executable_got_start(void) {
    fixture *f = create_empty();
    check(f != NULL, "allocate an initial executable GOT fixture");
    if (!f) return;
    const char *paths[] = {"/usr/lib/execdep.so.wasm", "/bin/exec-got-bad", "/bin/exec-got"};
    const char provider[] =
        "(module (import \"env\" \"memory\" (memory 1))"
        " (import \"env\" \"thread_probe_ctor\" (func $record))"
        " (import \"env\" \"__memory_base\" (global $base i32))"
        " (import \"GOT.mem\" \"root_value\" (global $root (mut i32)))"
        " (global (export \"value\") i32 (i32.const 0))"
        " (func $init call $record) (start $init)"
        " (func (export \"__wasm_apply_data_relocs\")"
        "   global.get $root i32.load i32.const 77 i32.ne if unreachable end)"
        " (data (global.get $base) \"\\2a\\00\\00\\00\"))";
    const uint8_t provider_dylink[] = {
        0,15,8,'d','y','l','i','n','k','.','0',1,4,16,0,0,0
    };
    const uint8_t executable_dylink[] = {
        0,20,8,'d','y','l','i','n','k','.','0',2,9,1,7,'e','x','e','c','d','e','p'
    };
    posix_path_metadata directory = {.kind = POSIX_NODE_DIRECTORY, .mode = 0755};
    int ready = !posix_kernel_path_add(f->store.kernel, "/usr/lib", &directory);
    for (unsigned i = 0; ready && i < 3; i++) {
        char module[1024], diagnostic[256];
        snprintf(module, sizeof(module),
            "(module (import \"env\" \"memory\" (memory 1))"
            " (import \"env\" \"thread_probe_ctor\" (func $record))"
            " (import \"GOT.mem\" \"%s\" (global $value (mut i32)))"
            " (global (export \"root_value\") i32 (i32.const 32))"
            " (func $init call $record i32.const 32 i32.const 77 i32.store"
            "   global.get $value i32.load i32.const 42 i32.ne if unreachable end)"
            " (start $init) (func (export \"_start\")))",
            i == 1 ? "missing_value" : "value");
        const char *source = i ? module : provider;
        const uint8_t *dylink = i ? executable_dylink : provider_dylink;
        size_t dylink_size = i ? sizeof(executable_dylink) : sizeof(provider_dylink);
        uint8_t *bytes = NULL;
        size_t size = 0;
        ready = !waste_wat_compile(source, strlen(source), &bytes, &size,
                                  diagnostic, sizeof(diagnostic));
        uint8_t *image = ready ? realloc(bytes, size + dylink_size) : NULL;
        if (image) {
            bytes = image;
            memcpy(bytes + size, dylink, dylink_size);
            size += dylink_size;
            posix_path_metadata file = {.kind = POSIX_NODE_REGULAR, .mode = i ? 0755 : 0644,
                                        .size = (int64_t)size};
            ready = !posix_kernel_path_add_data(f->store.kernel, paths[i], &file, bytes, size);
        } else ready = 0;
        free(bytes);
    }
    check(ready, "mount executable GOT imports and a declared data-only dependency");
    if (!ready) { destroy(f); return; }

    const char *argv[] = {paths[1]};
    exec_status status = native_process_driver_start(f->driver, &f->store,
        argv[0], argv, 1, NULL, 0, &f->error);
    native_process_capsule *capsule = native_store_active_capsule(&f->store);
    const char missing[] = "cannot resolve PIC relocation: GOT.mem.missing_value";
    check(status == EXEC_ERROR_NOT_FOUND && !strncmp(f->error.message, missing, sizeof(missing) - 1) &&
          !f->ctors && !capsule->loaded_library_count && !capsule->engine &&
          !native_store_registry(&f->store)->call_blocks,
          "unresolved executable GOT rejects before either Wasm start and restores the fresh store");
    argv[0] = paths[2];
    memset(&f->error, 0, sizeof(f->error));
    status = native_process_driver_start(f->driver, &f->store,
        argv[0], argv, 1, NULL, 0, &f->error);
    check(status == EXEC_OK && f->ctors == 2 && capsule->loaded_library_count == 1,
          "retry resolves both GOT directions and runs each Wasm start before the DSO relocator");
    if (status == EXEC_OK && capsule->loaded_library_count == 1) {
        native_loaded_library *library = &capsule->loaded_libraries[0];
        check(library->executable_owner && library->ref_count == 1 &&
              !native_store_load_library(&f->store, paths[0], &f->error) &&
              library->ref_count == 2 && !native_store_unload_library(&f->store, 0) &&
              library->ref_count == 1 && native_store_unload_library(&f->store, 0) == -POSIX_EBUSY,
              "closing a user handle preserves the executable's data-only provider interest");
        int child = 0;
        int forked = !native_store_fork_process(&f->store, &child) &&
                     !native_store_clone_process_graph(&f->store, 1, child);
        check(forked, "fork a running image with a data-only provider interest");
        int selected = forked && !native_store_set_active_process(&f->store, child);
        check(selected, "select the child's image with its private loader graph");
        if (selected) {
            const native_process_capsule *peer = native_store_active_capsule(&f->store);
            check(peer->loaded_libraries[0].executable_owner &&
                  peer->loaded_libraries[0].engine != library->engine &&
                  native_store_unload_library(&f->store, 0) == -POSIX_EBUSY,
                  "the child inherits a private provider lease");
            native_process_image *replacement = NULL;
            int replaced = register_replacement(f) &&
                           prepare_namespace(f, &replacement) == EXEC_OK &&
                           replacement && !native_store_commit_process_image(&f->store, replacement);
            check(replaced && !peer->loaded_library_count,
                  "replacing the child's image discards its previous executable interest");
            if (replacement && !replaced) native_process_image_release(replacement);
            int wait_status = -1;
            check(!native_store_exit_process(&f->store, 0) &&
                  !native_store_set_active_process(&f->store, 1) &&
                  native_store_wait_process(&f->store, child, 0, &wait_status) == child &&
                  !wait_status && library->engine && library->ref_count == 1,
                  "reaping the child preserves the parent's executable interest");
        }
    }
    destroy(f);
}

static void test_startup_table_profile(void) {
    for (unsigned bounded = 0; bounded < 2; bounded++) {
        fixture *f = create_empty();
        check(f != NULL, "create isolated synthetic startup table fixture");
        if (!f) return;
        f->engine = native_store_create_resources(2, 1, NULL, &f->error);
        int ready = f->engine && native_store_add(&f->store, f->engine, NULL, NULL);
        check(ready, "publish only the unpublished synthetic resource provider");
        if (!ready) { if (f->engine) exec_free(f->engine); destroy(f); return; }
        native_store_active_capsule(&f->store)->engine = f->engine;
        snprintf(native_store_registry(&f->store)->modules[0].registered,
            sizeof(native_store_registry(&f->store)->modules[0].registered), "%s", "waste-runtime");
        char module[512], message[256] = {0};
        int written = snprintf(module, sizeof(module),
            "(module (import \"env\" \"memory\" (memory 2))"
            " (import \"env\" \"__indirect_function_table\" (table %s funcref))"
            " (global (export \"__stack_pointer\") (mut i32) (i32.const 65536))"
            " (func (export \"_start\")))", bounded ? "2 4" : "2");
        uint8_t *bytes = NULL; size_t size = 0;
        ready = written > 0 && (size_t)written < sizeof(module) &&
            !waste_wat_compile(module, (size_t)written, &bytes, &size, message, sizeof(message));
        if (ready) {
            posix_path_metadata file = {.kind = POSIX_NODE_REGULAR, .mode = 0755, .size = (int64_t)size};
            ready = !posix_kernel_path_add_data(f->store.kernel, "/bin/table-profile", &file, bytes, size);
        }
        free(bytes);
        check(ready, "mount the startup executable's actual bounded or unbounded table import");
        if (!ready) { destroy(f); continue; }
        native_exec_request request = {.active = 1, .pid = 1};
        snprintf(request.path, sizeof(request.path), "%s", "/bin/table-profile");
        native_process_image *image = NULL;
        exec_status status = native_store_instantiate_executable(&f->store, &request, &image, &f->error);
        exec_table *table = f->engine->tables[0];
        check(status == EXEC_OK && image && table->size == 2 && table->has_max == bounded &&
              (!bounded || table->max_size == 4),
              "fresh synthetic startup selects the executable table profile before import instantiation");
        if (image) native_process_image_release(image);
        native_exec_request_destroy(&request);
        destroy(f);
    }
}

static fixture *create_lookup_fixture(void) {
    fixture *f = create_empty();
    if (!f) return NULL;
    static const char root[] =
        "(module (memory 1) (table 0 8 funcref)"
        " (global (export \"__stack_pointer\") (mut i32) (i32.const 4096))"
        " (global (export \"zero\") i32 (i32.const 0))"
        " (global (export \"datum\") i32 (i32.const 64))"
        " (global (export \"bad-data\") i64 (i64.const 9))"
        " (data (i32.const 64) \"MAIN\")"
        " (func (export \"late\") (result i32) i32.const 42)"
        " (func (export \"main\") (result i32) i32.const 0))";
    uint8_t *bytes = NULL; size_t length = 0; char message[256] = {0};
    int ok = !waste_wat_compile(root, sizeof(root) - 1, &bytes, &length, message, sizeof(message)) &&
        native_load_module(&f->store, NULL, bytes, length, &f->engine, &f->error) == EXEC_OK;
    free(bytes);
    if (!ok || !native_store_add(&f->store, f->engine, NULL, NULL)) {
        exec_free(f->engine); f->engine = NULL; destroy(f); return NULL;
    }
    if (exec_find_export(f->engine, "main", &f->main, &f->error) != EXEC_OK ||
        native_process_capsule_select_entry(native_store_active_capsule(&f->store), f->engine, f->main, NULL, 0)) {
        destroy(f); return NULL;
    }
    static const char library[] =
        "(module (import \"env\" \"memory\" (memory 1))"
        " (import \"env\" \"__indirect_function_table\" (table 0 funcref))"
        " (import \"env\" \"__memory_base\" (global $base i32))"
        " (global (export \"datum\") i32 (i32.const 4))"
        " (global (export \"huge\") i32 (i32.const -1))"
        " (global (export \"hidden\") i32 (i32.const 8))"
        " (global (export \"tls\") i32 (i32.const 0))"
        " (global (export \"absolute\") i32 (i32.const 123))"
        " (data (global.get $base) \"DSOLdata\")"
        " (func (export \"late\") (result i32) i32.const 99)"
        " (func (export \"onlylib\") (result i32) i32.const 7))";
    static const uint8_t dylink[] = {0,43,8,100,121,108,105,110,107,46,48,1,4,16,0,0,0,3,26,3,6,104,105,100,100,101,110,4,3,116,108,115,128,2,8,97,98,115,111,108,117,116,101,128,4};
    static const uint8_t bad_dylink[] = {0,19,8,100,121,108,105,110,107,46,48,1,4,16,0,0,0,3,2,1,42};
    bytes = NULL; length = 0;
    ok = !waste_wat_compile(library, sizeof(library) - 1, &bytes, &length, message, sizeof(message));
    uint8_t *pic = ok && length >= 8 ? malloc(length + sizeof(dylink)) : NULL;
    if (pic) {
        memcpy(pic, bytes, 8); memcpy(pic + 8, dylink, sizeof(dylink));
        memcpy(pic + 8 + sizeof(dylink), bytes + 8, length - 8);
        posix_path_metadata file = {.kind = POSIX_NODE_REGULAR, .mode = 0644};
        posix_path_metadata directory = {.kind = POSIX_NODE_DIRECTORY, .mode = 0755};
        ok = !posix_kernel_path_add(f->store.kernel, "/usr", &directory) &&
             !posix_kernel_path_add(f->store.kernel, "/usr/lib", &directory) &&
             !posix_kernel_path_add_data(f->store.kernel, "/usr/lib/lookup.so.wasm", &file,
                                        pic, length + sizeof(dylink));
    } else ok = 0;
    if (ok) {
        uint8_t *bad = malloc(length + sizeof(bad_dylink));
        if (!bad) ok = 0;
        else {
            memcpy(bad, bytes, 8); memcpy(bad + 8, bad_dylink, sizeof(bad_dylink));
            memcpy(bad + 8 + sizeof(bad_dylink), bytes + 8, length - 8);
            posix_path_metadata file = {.kind = POSIX_NODE_REGULAR, .mode = 0644};
            ok = !posix_kernel_path_add_data(f->store.kernel, "/usr/lib/bad-lookup.so.wasm", &file,
                                            bad, length + sizeof(bad_dylink));
            free(bad);
        }
    }
    free(bytes); free(pic);
    if (!ok) { destroy(f); return NULL; }
    return f;
}

static int stage_relocation_check(fixture *f, const char *wat, uint8_t own_flags) {
    uint8_t *bytes = NULL; size_t size = 0; char message[256] = {0};
    static const uint8_t dylink[] = {0,15,8,'d','y','l','i','n','k','.','0',1,4,0,0,0,0};
    uint8_t own_dylink[] = {0,28,8,'d','y','l','i','n','k','.','0',1,4,64,0,0,0,
                            3,11,1,8,'a','b','s','o','l','u','t','e',own_flags};
    const uint8_t *metadata = own_flags ? own_dylink : dylink;
    size_t metadata_size = own_flags ? sizeof(own_dylink) : sizeof(dylink);
    int ok = !waste_wat_compile(wat, strlen(wat), &bytes, &size, message, sizeof(message));
    uint8_t *pic = ok ? realloc(bytes, size + metadata_size) : NULL;
    if (pic) {
        bytes = pic; memcpy(bytes + size, metadata, metadata_size);
        posix_path_metadata file = {.kind = POSIX_NODE_REGULAR, .mode = 0644};
        ok = !posix_kernel_path_add_data(f->store.kernel, "/usr/lib/relocation-check.so.wasm",
                                        &file, bytes, size + metadata_size);
    } else ok = 0;
    free(bytes); return ok;
}

static void test_relocation_export_validation(void) {
    static const struct {
        const char *name, *module;
        uint32_t flags;
        int mutable_, wide;
        exec_status expected;
    } cases[] = {
        {"absolute", "GOT.mem", 4, 0, 0, EXEC_ERROR_NOT_FOUND},
        {"absolute", "GOT.mem", 2, 0, 0, EXEC_ERROR_NOT_FOUND},
        {"absolute", "GOT.mem", 16, 0, 0, EXEC_ERROR_NOT_FOUND},
        {"absolute", "GOT.mem", 256, 0, 0, EXEC_ERROR_UNSUPPORTED},
        {"absolute", "GOT.mem", 0, 1, 0, EXEC_ERROR_FORMAT},
        {"absolute", "GOT.mem", 0, 0, 1, EXEC_ERROR_FORMAT},
        {"huge", "GOT.mem", 0, 0, 0, EXEC_ERROR_FORMAT},
        {"onlylib", "GOT.mem", 0, 0, 0, EXEC_ERROR_FORMAT},
        {"absolute", "GOT.mem", 512, 0, 0, EXEC_OK},
        {"onlylib", "GOT.func", 4, 0, 0, EXEC_ERROR_NOT_FOUND},
        {"onlylib", "GOT.func", 2, 0, 0, EXEC_ERROR_NOT_FOUND},
        {"onlylib", "GOT.func", 16, 0, 0, EXEC_ERROR_NOT_FOUND},
        {"absolute", "GOT.func", 512, 0, 0, EXEC_ERROR_FORMAT},
        {"onlylib", "GOT.func", 0, 0, 0, EXEC_OK}
    };
    for (unsigned i = 0; i < sizeof(cases) / sizeof(cases[0]); i++) {
        fixture *f = create_lookup_fixture();
        check(f != NULL, "create isolated relocation export-validation fixture");
        if (!f) continue;
        native_process_capsule *capsule = native_store_active_capsule(&f->store);
        int loaded = native_store_load_library(&f->store, "/usr/lib/lookup.so.wasm", &f->error);
        native_loaded_library *provider = loaded ? NULL : &capsule->loaded_libraries[0];
        if (!provider) { check(0, "load relocation validation provider"); destroy(f); continue; }
        /* Private malformed/export-class cases mutate this isolated provider
         * before linking a consumer; production export metadata is immutable. */
        for (uint32_t j = 0; j < provider->engine->export_count; j++)
            if (!strcmp(provider->engine->exports[j].name, cases[i].name))
                provider->engine->exports[j].symbol_flags = cases[i].flags;
        exec_global *global = NULL;
        if (exec_find_export_global(provider->engine, cases[i].name, &global, NULL) == EXEC_OK) {
            global->mutable_ = cases[i].mutable_;
            if (cases[i].wide) global->value.type = WASM_VALTYPE_I64;
        }
        char wat[512];
        snprintf(wat, sizeof(wat),
            "(module (import \"%s\" \"%s\" (global $address (mut i32)))"
            " (func (export \"address\") (result i32) global.get $address))",
            cases[i].module, cases[i].name);
        check(stage_relocation_check(f, wat, 0), "stage a real PIC relocation-validation consumer");
        memset(&f->error, 0, sizeof(f->error));
        int result = native_store_load_library(&f->store, "/usr/lib/relocation-check.so.wasm", &f->error);
        if (cases[i].expected != EXEC_OK) {
            check(result == -POSIX_ENOEXEC && f->error.status == cases[i].expected &&
                  capsule->loaded_library_count == 1 && provider->ref_count == 1 &&
                  !capsule->loader_error.status,
                  "invalid relocation binding fails before publication or provider-reference changes");
        } else {
            uint32_t getter = 0; wasm_value value = {0}; int count = 0;
            int ok = !result && capsule->loaded_library_count == 2 && provider->ref_count == 2 &&
                exec_find_export(capsule->loaded_libraries[1].engine, "address", &getter, NULL) == EXEC_OK &&
                exec_invoke(capsule->loaded_libraries[1].engine, getter, NULL, 0,
                            &value, &count, &f->error) == EXEC_OK && count == 1;
            if (!strcmp(cases[i].module, "GOT.mem")) ok &= value.i32 == 123;
            else ok &= value.i32 > 0 && (uint32_t)value.i32 < f->engine->tables[0]->size &&
                f->engine->tables[0]->elements[(uint32_t)value.i32].owner == provider->engine;
            check(ok && !native_store_unload_library(&f->store, 0) && provider->ref_count == 1 &&
                  !native_store_unload_library(&f->store, 1) && !provider->engine,
                  "absolute data and function relocations retain and release their actual provider");
        }
        destroy(f);
    }
    for (unsigned flags = 2; flags <= 4; flags += 2) {
        fixture *f = create_lookup_fixture();
        check(f != NULL, "create an internal hidden/local relocation fixture");
        if (!f) continue;
        native_process_capsule *capsule = native_store_active_capsule(&f->store);
        int loaded = native_store_load_library(&f->store, "/usr/lib/lookup.so.wasm", &f->error);
        static const char own[] =
            "(module (import \"GOT.mem\" \"absolute\" (global $address (mut i32)))"
            " (global (export \"absolute\") i32 (i32.const 42))"
            " (func (export \"address\") (result i32) global.get $address))";
        int staged = !loaded && stage_relocation_check(f, own, (uint8_t)flags);
        check(staged, "stage valid private export metadata with a conflicting earlier global");
        if (!staged) { destroy(f); continue; }
        int result = native_store_load_library(&f->store, "/usr/lib/relocation-check.so.wasm", &f->error);
        uint32_t getter = 0; wasm_value value = {0}; int count = 0;
        int ok = !result && capsule->loaded_library_count == 2 &&
            !capsule->loaded_libraries[1].dependency_count && capsule->loaded_libraries[0].ref_count == 1 &&
            exec_find_export(capsule->loaded_libraries[1].engine, "address", &getter, NULL) == EXEC_OK &&
            exec_invoke(capsule->loaded_libraries[1].engine, getter, NULL, 0,
                        &value, &count, &f->error) == EXEC_OK && count == 1 &&
            (uint32_t)value.i32 == capsule->loaded_libraries[1].memory_base + 42;
        check(ok && !native_store_unload_library(&f->store, 0) &&
              !capsule->loaded_libraries[0].engine && !native_store_unload_library(&f->store, 1),
              "hidden/local self relocations precede globals without acquiring a foreign provider");
        destroy(f);
    }
}

static void test_declared_library_cycle(void) {
    fixture *f = create_lookup_fixture();
    check(f != NULL, "mount a declared cycle with one explicit instance dependency");
    if (!f) return;
    const char *paths[] = {"/usr/lib/hard-a.so.wasm", "/usr/lib/hard-b.so.wasm", "/tmp/repaired-a.wasm"};
    const char *a =
        "(module (import \"env\" \"memory\" (memory 1))"
        " (import \"env\" \"b\" (func $peer (result i32)))"
        " (import \"lookup\" \"onlylib\" (func $warm (result i32)))"
        " (import \"env\" \"thread_probe_ctor\" (func $record))"
        " %s"
        " (data (i32.const 128) \"cycle\")"
        " (func (export \"a\") (result i32) i32.const 17)"
        " (func (export \"observe\") (result i32) call $peer call $warm i32.add)"
        " (func (export \"__wasm_call_ctors\") call $record"
        "   call $peer i32.const 19 i32.ne if unreachable end))";
    const char b[] =
        "(module (import \"hard-a\" \"a\" (func $peer (result i32)))"
        " (import \"env\" \"thread_probe_ctor\" (func $record))"
        " (func (export \"b\") (result i32) call $peer i32.const 2 i32.add)"
        " (func (export \"__wasm_call_ctors\") call $record))";
    int ready = 1;
    for (unsigned i = 0; ready && i < sizeof(paths) / sizeof(*paths); i++) {
        char source[1024], diagnostic[256];
        snprintf(source, sizeof(source), a, i == 0 ?
                 "(import \"GOT.mem\" \"missing_cycle_data\" (global (mut i32)))" : "");
        const char *wat = i == 1 ? b : source;
        uint8_t metadata[] = {
            0,25,8,'d','y','l','i','n','k','.','0',1,4,0,0,1,0,
            2,8,1,6,'h','a','r','d','-', i == 1 ? 'a' : 'b'
        };
        uint8_t *bytes = NULL;
        size_t size = 0;
        ready = !waste_wat_compile(wat, strlen(wat), &bytes, &size,
                                  diagnostic, sizeof(diagnostic));
        uint8_t *image = ready ? realloc(bytes, size + sizeof(metadata)) : NULL;
        if (image) {
            bytes = image;
            memcpy(bytes + size, metadata, sizeof(metadata));
            size += sizeof(metadata);
            posix_path_metadata file = {.kind = POSIX_NODE_REGULAR, .mode = 0644, .size = (int64_t)size};
            ready = !posix_kernel_path_add_data(f->store.kernel, paths[i], &file, bytes, size);
        } else ready = 0;
        free(bytes);
    }
    const char warm_path[] = "/usr/lib/lookup.so.wasm";
    ready = ready && !native_store_load_library(&f->store, warm_path, &f->error);
    check(ready, "stage the rejected and repaired cycle plus a warm provider");
    if (!ready) { destroy(f); return; }
    native_process_capsule *capsule = native_store_active_capsule(&f->store);
    uint64_t old_slots = f->engine->tables[0]->size;
    uint32_t old_regions = capsule->region_count;
    native_call_block *old_calls = native_store_registry(&f->store)->call_blocks;
    uint8_t marker = 0xff;
    check(native_store_load_library_with_flags(&f->store, paths[0], 0, &f->error) == -POSIX_ENOEXEC &&
          f->error.status == EXEC_ERROR_NOT_FOUND && !f->ctors && !capsule->loader_error.status &&
          capsule->loaded_library_count == 1 && capsule->loaded_libraries[0].ref_count == 1 &&
          capsule->region_count == old_regions && f->engine->tables[0]->size == old_slots &&
          native_store_registry(&f->store)->call_blocks == old_calls &&
          exec_memory_read(f->engine->memory, 128, &marker, sizeof(marker), NULL) == EXEC_OK && !marker,
          "late cycle rejection restores memory, table, registry and warm interests before both constructors");
    memset(&f->error, 0, sizeof(f->error));
    int loaded = !posix_kernel_path_rename(f->store.kernel,
        (const uint8_t *)paths[2], strlen(paths[2]), (const uint8_t *)paths[0], strlen(paths[0])) &&
        !native_store_load_library_with_flags(&f->store, paths[0], 0, &f->error);
    check(loaded && f->ctors == 2 && capsule->loaded_library_count == 3,
          "retry materializes the explicitly imported member first and binds the opposite PIC edge before hooks");
    if (loaded && capsule->loaded_library_count == 3) {
        native_loaded_library *first = native_store_find_library(&f->store, "hard-a");
        native_loaded_library *second = native_store_find_library(&f->store, "hard-b");
        check(first == &capsule->loaded_libraries[1] && second == &capsule->loaded_libraries[2] &&
              first->scope_dependency_count == 2 && first->dependency_handles[0] == 3 &&
              second->scope_dependency_count == 1 && second->dependency_handles[0] == 2 &&
              first->ref_count == 2 && second->ref_count == 1 && capsule->loaded_libraries[0].ref_count == 2,
              "each declared cycle edge has one stable interest with scope separate from link order");
        uint32_t index;
        check(first && exec_find_export(first->engine, "observe", &index, &f->error) == EXEC_OK &&
              exec_invoke(first->engine, index, NULL, 0, &f->result, &f->result_count, &f->error) == EXEC_OK &&
              f->result.i32 == 26,
              "mixed cycle calls return through the explicit and bare PIC bindings");
        check(!native_store_unload_library(&f->store, 1) && !capsule->loaded_libraries[1].engine &&
              !capsule->loaded_libraries[2].engine && capsule->loaded_libraries[0].ref_count == 1,
              "final close retires the cycle and releases precisely its warm dependency interest");
    }
    destroy(f);
}

static void test_weak_pic_imports(void) {
    fixture *f = create_lookup_fixture();
    check(f != NULL, "allocate a weak PIC import fixture");
    if (!f) return;
    const char *paths[] = {"/usr/lib/weak-missing.so.wasm", "/usr/lib/weak-mismatch.so.wasm",
                           "/usr/lib/weak-malformed.so.wasm", "/usr/lib/unsupported-arch.so.wasm",
                           "/usr/lib/bad-runtime-path.so.wasm", "/usr/lib/weak-namespaced.so.wasm",
                           "/usr/lib/weak-named-consumer.so.wasm"};
    const char missing[] =
        "(module (import \"env\" \"nft\" (func $optional (result i32)))"
        " (import \"GOT.func\" \"nft\" (global $address (mut i32)))"
        " (import \"env\" \"__indirect_function_table\" (table 0 funcref))"
        " (export \"reexported_weak\" (func $optional))"
        " (func (export \"address\") (result i32) global.get $address)"
        " (func (export \"call\") (result i32) call $optional))";
    const char mismatch[] =
        "(module (import \"env\" \"late\" (func (result i64))))";
    const char empty[] = "(module)";
    const char namespaced[] = "(module (func (export \"nft\") (result i32) i32.const 19))";
    const char named_consumer[] =
        "(module (import \"weak-namespaced\" \"nft\" (func $named (result i32)))"
        " (import \"GOT.func\" \"nft\" (global $address (mut i32)))"
        " (func (export \"addresses\") (result i32) call $named global.get $address i32.add))";
    const uint8_t missing_meta[] = {
        0,27,8,'d','y','l','i','n','k','.','0',1,4,0,0,0,0,
        4,10,1,3,'e','n','v',3,'n','f','t',17
    };
    const uint8_t mismatch_meta[] = {
        0,28,8,'d','y','l','i','n','k','.','0',1,4,0,0,0,0,
        4,11,1,3,'e','n','v',4,'l','a','t','e',17
    };
    const uint8_t malformed_meta[] = {
        0,27,8,'d','y','l','i','n','k','.','0',1,4,0,0,0,0,
        4,10,2,3,'e','n','v',3,'n','f','t',17
    };
    const uint8_t target_meta[] = {
        0,24,8,'d','y','l','i','n','k','.','0',1,4,0,0,0,0,
        6,7,6,'w','a','s','m','6','4'
    };
    const uint8_t path_meta[] = {
        0,20,8,'d','y','l','i','n','k','.','0',1,4,0,0,0,0,
        5,3,1,1,0
    };
    const uint8_t hidden_meta[] = {
        0,23,8,'d','y','l','i','n','k','.','0',1,4,0,0,0,0,
        3,6,1,3,'n','f','t',4
    };
    const char *sources[] = {missing, mismatch, missing, empty, empty, namespaced, named_consumer};
    const uint8_t *metadata[] = {missing_meta, mismatch_meta, malformed_meta, target_meta,
                                 path_meta, hidden_meta, missing_meta};
    const size_t metadata_sizes[] = {sizeof(missing_meta), sizeof(mismatch_meta), sizeof(malformed_meta),
                                    sizeof(target_meta), sizeof(path_meta), sizeof(hidden_meta), sizeof(missing_meta)};
    int ready = 1;
    for (unsigned i = 0; ready && i < sizeof(paths) / sizeof(*paths); i++) {
        uint8_t *bytes = NULL;
        size_t size = 0;
        char diagnostic[256];
        ready = !waste_wat_compile(sources[i], strlen(sources[i]), &bytes, &size,
                                  diagnostic, sizeof(diagnostic));
        uint8_t *image = ready ? realloc(bytes, size + metadata_sizes[i]) : NULL;
        if (image) {
            bytes = image;
            memcpy(bytes + size, metadata[i], metadata_sizes[i]);
            size += metadata_sizes[i];
            posix_path_metadata file = {.kind = POSIX_NODE_REGULAR, .mode = 0644, .size = (int64_t)size};
            ready = !posix_kernel_path_add_data(f->store.kernel, paths[i], &file, bytes, size);
        } else ready = 0;
        free(bytes);
    }
    check(ready, "mount direct and address-taken weak imports and rejected metadata");
    if (!ready) { destroy(f); return; }
    native_process_capsule *capsule = native_store_active_capsule(&f->store);
    const exec_status errors[] = {EXEC_ERROR_FORMAT, EXEC_ERROR_FORMAT, EXEC_ERROR_UNSUPPORTED, EXEC_ERROR_FORMAT};
    for (unsigned i = 1; i <= sizeof(errors) / sizeof(*errors); i++) {
        memset(&f->error, 0, sizeof(f->error));
        check(native_store_load_library(&f->store, paths[i], &f->error) == -POSIX_ENOEXEC &&
              f->error.status == errors[i - 1] && !capsule->loaded_library_count,
              "reject wrong-typed weak binding or invalid metadata before publication");
    }
    memset(&f->error, 0, sizeof(f->error));
    uint64_t table_size = f->engine->tables[0]->size;
    int loaded = !native_store_load_library(&f->store, paths[0], &f->error);
    check(loaded, "load a typed unresolved weak function");
    if (loaded) {
        waste_exec_engine *image = capsule->loaded_libraries[0].engine;
        uint32_t function = 0, address = 7;
        check(exec_find_export(image, "address", &function, &f->error) == EXEC_OK &&
              exec_invoke(image, function, NULL, 0, &f->result, &f->result_count, &f->error) == EXEC_OK &&
              f->result.i32 == 0 && f->engine->tables[0]->size == table_size,
              "the absent weak function has a null GOT value and consumes no table slot");
        check(native_store_lookup_symbol(&f->store, 1, "reexported_weak", 15, &address) == -POSIX_ENOENT &&
              address == 7,
              "the unresolved weak import does not publish a callable symbol");
        check(exec_find_export(image, "call", &function, &f->error) == EXEC_OK &&
              exec_invoke(image, function, NULL, 0, &f->result, &f->result_count, &f->error) == EXEC_ERROR_TRAP &&
              !strcmp(f->error.message, "called an unresolved weak function"),
              "an unguarded direct call to the absent weak function traps");
        check(!native_store_unload_library(&f->store, 0), "close the weak import after its call traps");
    }
    memset(&f->error, 0, sizeof(f->error));
    loaded = !native_store_load_library(&f->store, paths[6], &f->error);
    native_loaded_library *consumer = loaded ? native_store_find_library(&f->store, "weak-named-consumer") : NULL;
    uint32_t observe;
    check(consumer && exec_find_export(consumer->engine, "addresses", &observe, &f->error) == EXEC_OK &&
          exec_invoke(consumer->engine, observe, NULL, 0, &f->result, &f->result_count, &f->error) == EXEC_OK &&
          f->result.i32 == 19,
          "an explicit namespace can call its hidden export while the bare weak GOT stays null");
    destroy(f);
}

static void test_executable_legacy_alias(void) {
    fixture *f = create_lookup_fixture();
    check(f != NULL, "allocate the executable legacy-alias fixture");
    if (!f) return;
    const char *paths[] = {"/usr/lib/first.so.wasm", "/usr/lib/libc.so.wasm", "/bin/alias", "/usr/lib/alias.so.wasm"};
    const uint8_t dylink[] = {0,15,8,'d','y','l','i','n','k','.','0',1,4,0,0,0,0};
    const char consumer[] =
        "(module (type $signature (func (param i32) (result i32)))"
        " (import \"env\" \"atexit\" (func $direct (type $signature)))"
        " (import \"env\" \"__indirect_function_table\" (table 0 funcref))"
        " (import \"GOT.func\" \"atexit\" (global $address (mut i32)))"
        " (func (export \"_start\"))"
        " (func (export \"observed\") (result i32)"
        "   i32.const 0 call $direct i32.const 100 i32.mul"
        "   i32.const 0 global.get $address call_indirect (type $signature) i32.add))";
    int ready = 1;
    for (unsigned i = 0; ready && i < 4; i++) {
        char module[192], diagnostic[256];
        snprintf(module, sizeof(module),
            "(module (func (export \"atexit\") (param i32) (result i32) i32.const %u))",
            i ? 23 : 42);
        const char *source = i < 2 ? module : consumer;
        uint8_t *bytes = NULL;
        size_t size = 0;
        ready = !waste_wat_compile(source, strlen(source), &bytes, &size, diagnostic, sizeof(diagnostic));
        uint8_t *target = ready ? realloc(bytes, size + sizeof(dylink)) : NULL;
        if (target) {
            bytes = target;
            memcpy(bytes + size, dylink, sizeof(dylink));
            size += sizeof(dylink);
            posix_path_metadata metadata = {.kind = POSIX_NODE_REGULAR, .mode = i == 2 ? 0755 : 0644,
                                            .size = (int64_t)size};
            ready = !posix_kernel_path_add_data(f->store.kernel, paths[i], &metadata, bytes, size);
        } else ready = 0;
        free(bytes);
    }
    ready = ready && !native_store_load_library(&f->store, paths[0], &f->error) &&
        !native_store_load_library_with_flags(&f->store, paths[1], 0, &f->error);
    check(ready, "publish an earlier global alias and a distinct local libc");
    if (!ready) { destroy(f); return; }

    native_exec_request request = {.active = 1, .pid = 1};
    snprintf(request.path, sizeof(request.path), "%s", paths[2]);
    native_process_image *image = NULL;
    exec_status status = native_store_instantiate_executable(&f->store, &request, &image, &f->error);
    uint32_t observed = 0;
    check(status == EXEC_OK && image &&
          exec_find_export(image->engine, "observed", &observed, &f->error) == EXEC_OK &&
          exec_invoke(image->engine, observed, NULL, 0, &f->result, &f->result_count, &f->error) == EXEC_OK &&
          f->result.i32 == 2323,
          "executable uses the same libc alias for direct and address-taken calls despite an earlier global");
    native_process_capsule *capsule = native_store_active_capsule(&f->store);
    native_loaded_library *libc = &capsule->loaded_libraries[1];
    check(!capsule->loaded_libraries[0].executable_owner &&
          libc->executable_owner && libc->ref_count == 2 &&
          !native_store_unload_library(&f->store, 1) && libc->ref_count == 1 &&
          native_store_unload_library(&f->store, 1) == -POSIX_EBUSY,
          "only the bound local alias provider gains an executable interest");

    int loaded = native_store_load_library_with_flags(&f->store, paths[3], 0, &f->error);
    waste_exec_engine *library = loaded ? NULL : capsule->loaded_libraries[2].engine;
    check(library && exec_find_export(library, "observed", &observed, &f->error) == EXEC_OK &&
          exec_invoke(library, observed, NULL, 0, &f->result, &f->result_count, &f->error) == EXEC_OK &&
          f->result.i32 == 2323,
          "staged DSO pairs the same legacy direct alias with its GOT entry");
    check(!loaded && !native_store_unload_library(&f->store, 2) &&
          capsule->loaded_libraries[1].ref_count == 1,
          "closing the DSO releases its lease while the executable retains libc");
    native_process_image_release(image);
    native_exec_request_destroy(&request);
    destroy(f);
}

static void test_default_lookup(void) {
    fixture *f = create_lookup_fixture();
    check(f != NULL, "create real root/PIC provider lookup fixture");
    if (!f) return;
    native_process_capsule *capsule = native_store_active_capsule(&f->store);
    exec_table *table = f->engine->tables[0];
    uint32_t address = 77, root_function = 0, library_function = 0;
    check(!native_store_lookup_symbol(&f->store, 0, "late", 4, &address) && address == 1 &&
          table->size == 2 && !table->elements[0].owner && table->elements[1].owner == f->engine,
          "empty tables reserve null and publish a real callable function at slot one");
    root_function = address;
    check(!native_store_lookup_symbol(&f->store, 0, "late", 4, &address) && address == root_function &&
          table->size == 2, "repeated lookup preserves function pointer identity without growth");
    address = 77;
    check(!native_store_lookup_symbol(&f->store, 0, "zero", 4, &address) && !address,
          "successful address zero is distinct from missing symbols");
    address = 77;
    check(native_store_lookup_symbol(&f->store, 0, "bad-data", 8, &address) == -POSIX_ENOEXEC && address == 77,
          "non-pointer globals cannot be exposed as C addresses");
    check(native_store_lookup_symbol(&f->store, 0, "late\0x", 6, &address) == -POSIX_EINVAL && address == 77,
          "embedded NUL names are rejected without altering output");
    int handle = native_store_open_main_library(&f->store);
    check(handle == (int)NATIVE_DL_MAIN_HANDLE && native_store_open_main_library(&f->store) == handle &&
          capsule->main_library_refs == 2, "process handles retain independently counted interests");
    check(!native_store_close_main_library(&f->store) &&
          !native_store_lookup_symbol(&f->store, (uint32_t)handle, "late", 4, &address) &&
          !native_store_close_main_library(&f->store) &&
          native_store_lookup_symbol(&f->store, (uint32_t)handle, "late", 4, &address) == -POSIX_EINVAL &&
          native_store_close_main_library(&f->store) == -POSIX_EINVAL,
          "closing the final process handle retires it without unloading root code");
    capsule->main_library_refs = UINT32_MAX;
    check(native_store_open_main_library(&f->store) == -POSIX_EOVERFLOW && capsule->main_library_refs == UINT32_MAX,
          "process handle overflow cannot wrap ownership");
    capsule->main_library_refs = 0;
    uint64_t pages_before = f->engine->memory->pages;
    check(native_store_load_library(&f->store, "/usr/lib/bad-lookup.so.wasm", &f->error) == -POSIX_ENOEXEC &&
          f->error.status == EXEC_ERROR_FORMAT && !capsule->loaded_library_count &&
          f->engine->memory->pages == pages_before && table->size == 2,
          "malformed symbol metadata fails before memory/table or namespace publication");
    memset(&f->error, 0, sizeof(f->error));
    int loaded = native_store_load_library(&f->store, "/usr/lib/lookup.so.wasm", &f->error);
    if (loaded) fprintf(stderr, "lookup provider: %d: %s\n", loaded, f->error.message);
    check(!loaded,
          "load a production PIC module with relocated data");
    if (!capsule->loaded_library_count) { destroy(f); return; }
    native_loaded_library *library = &capsule->loaded_libraries[0];
    check(!native_store_lookup_symbol(&f->store, 0, "late", 4, &address) && address == root_function,
          "root exports precede later providers in the published namespace");
    check(!native_store_lookup_symbol(&f->store, 0, "onlylib", 7, &address),
          "default lookup finds published provider functions");
    library_function = address;
    check(!native_store_lookup_symbol(&f->store, 1, "onlylib", 7, &address) && address == library_function,
          "named and default lookups share one function identity");
    uint8_t data[4] = {0};
    uint32_t data_address = 0;
    check(!native_store_lookup_symbol(&f->store, 1, "datum", 5, &data_address) &&
          data_address == library->memory_base + 4 &&
          exec_memory_read(f->engine->memory, data_address, data, sizeof(data), &f->error) == EXEC_OK &&
          !memcmp(data, "data", 4), "data lookup adds the owning library's relocation base");
    address = 77;
    check(native_store_lookup_symbol(&f->store, 1, "huge", 4, &address) == -POSIX_EOVERFLOW && address == 77,
          "data-address overflow cannot publish a wrapped pointer");
    address = 77;
    check(native_store_lookup_symbol(&f->store, 1, "hidden", 6, &address) == -POSIX_ENOENT && address == 77,
          "hidden export metadata prevents exposing a private symbol");
    check(native_store_lookup_symbol(&f->store, 1, "tls", 3, &address) == -POSIX_ENOSYS && address == 77,
          "unsupported dynamic TLS cannot be mistaken for static data");
    check(!native_store_lookup_symbol(&f->store, 1, "absolute", 8, &address) && address == 123,
          "absolute symbol metadata bypasses the library relocation base");
    address = 77;
    check(native_store_lookup_symbol(&f->store, 0, "__stack_pointer", 15, &address) == -POSIX_ENOEXEC && address == 77,
          "mutable runtime globals cannot be mistaken for memory-address exports");
    native_host_binding binding = {0};
    check(guest_posix_host_resolver("waste_kernel", "dlsym_v2", &f->store, &binding) &&
          binding.scalar_signature && binding.scalar_signature->param_count == 4,
          "lookup v2 exposes an immutable four-scalar signature");
    check(exec_memory_write(f->engine->memory, 128, "main", 4, &f->error) == EXEC_OK,
          "stage a bounded raw lookup name");
    wasm_value args[] = {i32_value(0), i32_value(128), i32_value(4), i32_value(65535)};
    wasm_value result = {0}; int count = 0; uint64_t table_size = table->size;
    check(binding.function(&f->store, args, 4, &result, &count, &f->error, f->engine) == EXEC_OK &&
          result.i32 == -POSIX_EFAULT && table->size == table_size,
          "an invalid output range rejects lookup before publishing a table entry");
    check(native_store_open_main_library(&f->store) == handle, "retain the process handle before fork");
    int child = 0;
    check(!native_store_fork_process(&f->store, &child) && !native_store_set_active_process(&f->store, child),
          "fork and select the cloned lookup namespace");
    native_process_capsule *peer = native_store_active_capsule(&f->store);
    check(peer != capsule && peer->main_library_refs == 1 &&
          peer->loaded_libraries[0].global_order == library->global_order && library->global_order &&
          !native_store_lookup_symbol(&f->store, 0, "late", 4, &address) && address == root_function &&
          !native_store_lookup_symbol(&f->store, 0, "onlylib", 7, &address) && address == library_function &&
          peer->engine->tables[0]->size == table_size,
          "fork resolves canonical table owners without changing inherited function pointers");
    check(!native_store_close_main_library(&f->store) && !peer->main_library_refs && capsule->main_library_refs == 1,
          "child process-handle close cannot consume the parent's interest");
    check(!native_store_lookup_symbol(&f->store, 1, "datum", 5, &address) && address == data_address &&
          exec_memory_write(peer->engine->memory, address, "CHLD", 4, &f->error) == EXEC_OK,
          "fork lookup resolves child storage at the same guest address");
    check(!native_store_set_active_process(&f->store, 1) &&
          exec_memory_read(f->engine->memory, data_address, data, sizeof(data), &f->error) == EXEC_OK &&
          !memcmp(data, "data", 4), "child symbol storage retains copy-on-write isolation");
    check(!native_store_close_main_library(&f->store) && !native_store_unload_library(&f->store, 0) &&
          !table->elements[library_function].owner &&
          native_store_lookup_symbol(&f->store, 0, "onlylib", 7, &address) == -POSIX_ENOENT,
          "unload retires provider lookup and its published table entries");
    table->has_max = 1; table->max_size = table->size;
    address = 77;
    check(native_store_lookup_symbol(&f->store, 0, "main", 4, &address) == -POSIX_ENOMEM &&
          address == 77 && table->size == table_size && table->max_size == table_size,
          "lookup cannot expand a declared table maximum or alter failed output");
    table->max_size = 8;
    check(!native_store_lookup_symbol(&f->store, 0, "main", 4, &address) && address == table_size,
          "lookup can be retried after table capacity becomes available");
    capsule->loader_error.status = EXEC_ERROR_TRAP;
    address = 77;
    check(native_store_open_main_library(&f->store) == -POSIX_ENOEXEC &&
          native_store_lookup_symbol(&f->store, 0, "late", 4, &address) == -POSIX_ENOEXEC && address == 77,
          "terminal constructor failure cannot become a new successful lookup");
    memset(&capsule->loader_error, 0, sizeof(capsule->loader_error));
    destroy(f);
}

static void test_dependency_lookup_bounds(void) {
    fixture *f = create_lookup_fixture();
    check(f != NULL, "create bounded dependency-scope fixture");
    if (!f) return;
    native_process_capsule *capsule = native_store_active_capsule(&f->store);
    int loaded = native_store_load_library(&f->store, "/usr/lib/lookup.so.wasm", &f->error);
    native_loaded_library *libraries = calloc(NATIVE_LOADED_LIBRARY_MAX, sizeof(*libraries));
    check(!loaded && libraries && capsule->loaded_library_count == 1,
          "prepare a full private dependency-slot graph");
    if (loaded || !libraries || capsule->loaded_library_count != 1) {
        free(libraries); destroy(f); return;
    }
    /* Borrow the same real engine in synthetic metadata only. Restore the
     * sole owning slot before teardown; public compiled fixtures own the
     * ordinary distinct-module graph and ordering assertions. */
    for (uint32_t i = 0; i < NATIVE_LOADED_LIBRARY_MAX; i++) {
        libraries[i] = capsule->loaded_libraries[0];
        libraries[i].dependency_count = 1;
        libraries[i].scope_dependency_count = 1;
        libraries[i].dependency_handles[0] = (i + 1) % NATIVE_LOADED_LIBRARY_MAX + 1;
    }
    free(capsule->loaded_libraries);
    capsule->loaded_libraries = libraries;
    capsule->loaded_library_count = capsule->loaded_library_capacity = NATIVE_LOADED_LIBRARY_MAX;
    libraries[0].dependency_count = 3;
    libraries[0].scope_dependency_count = 3;
    libraries[0].dependency_handles[0] = libraries[0].dependency_handles[1] = 2;
    libraries[0].dependency_handles[2] = 3;
    uint32_t address = 77;
    uint64_t size = f->engine->tables[0]->size;
    libraries[0].scope_dependency_count = 4;
    check(native_store_lookup_symbol(&f->store, 1, "absent", 6, &address) == -POSIX_ENOEXEC && address == 77,
          "a search prefix cannot exceed its retained ownership array");
    check(native_store_load_library_with_flags(&f->store, "/usr/lib/lookup.so.wasm", 1, &f->error) ==
              -POSIX_ENOEXEC && libraries[0].ref_count == 1,
          "invalid search-prefix metadata rejects promotion before acquiring a reference");
    libraries[0].scope_dependency_count = 3;
    check(native_store_lookup_symbol(&f->store, 1, "absent", 6, &address) == -POSIX_ENOENT &&
          address == 77 && f->engine->tables[0]->size == size && libraries[0].ref_count == 1,
          "a full cyclic graph with duplicate edges finishes without table growth or refcount changes");
    libraries[0].dependency_count = NATIVE_LOADED_LIBRARY_MAX + 1;
    check(native_store_lookup_symbol(&f->store, 1, "absent", 6, &address) == -POSIX_ENOEXEC && address == 77,
          "oversized dependency counts fail before reading an edge");
    libraries[0].dependency_count = 3;
    libraries[0].dependency_handles[0] = 0;
    check(native_store_lookup_symbol(&f->store, 1, "absent", 6, &address) == -POSIX_ENOEXEC && address == 77,
          "zero dependency handles cannot underflow the slot index");
    libraries[0].dependency_handles[0] = NATIVE_LOADED_LIBRARY_MAX + 1;
    check(native_store_lookup_symbol(&f->store, 1, "absent", 6, &address) == -POSIX_ENOEXEC && address == 77,
          "out-of-range dependency handles cannot escape the process catalogue");
    libraries[0].dependency_handles[0] = 2;
    waste_exec_engine *engine = libraries[1].engine;
    libraries[1].engine = NULL;
    check(native_store_lookup_symbol(&f->store, 1, "absent", 6, &address) == -POSIX_ENOEXEC && address == 77,
          "retired dependency slots cannot become a successful lookup");
    libraries[1].engine = engine;
    libraries[1].failed = 1;
    check(native_store_lookup_symbol(&f->store, 1, "absent", 6, &address) == -POSIX_ENOEXEC && address == 77,
          "failed dependency owners are rejected without publishing output");
    libraries[1].failed = 0;
    libraries[1].ref_count = 0;
    check(native_store_lookup_symbol(&f->store, 1, "absent", 6, &address) == -POSIX_ENOEXEC && address == 77,
          "dependency search requires a retained lifetime interest");
    libraries[1].ref_count = 1;
    for (uint32_t i = 0; i < NATIVE_LOADED_LIBRARY_MAX; i++) {
        libraries[i].global_scope = 0;
        libraries[i].global_order = 0;
    }
    libraries[NATIVE_LOADED_LIBRARY_MAX - 1].dependency_handles[0] = NATIVE_LOADED_LIBRARY_MAX + 1;
    static const char relocation[] =
        "(module (import \"GOT.func\" \"onlylib\" (global $f (mut i32)))"
        " (func (export \"address\") (result i32) global.get $f))";
    uint8_t *bytes = NULL; size_t length = 0; char message[256] = {0};
    int compiled = !waste_wat_compile(relocation, sizeof(relocation) - 1,
        &bytes, &length, message, sizeof(message));
    native_library_load_context saved_context = f->store.library_load_ctx;
    uint32_t dependencies[NATIVE_LOADED_LIBRARY_MAX] = {1}; uint8_t dependency_count = 1;
    f->store.library_load_ctx = (native_library_load_context){
        .active = 1, .dependency_handles = dependencies, .dependency_count = &dependency_count,
        .scope_dependency_count = 1
    };
    waste_exec_engine *consumer = NULL;
    memset(&f->error, 0, sizeof(f->error));
    exec_status linked = compiled ? native_load_module(&f->store, NULL, bytes, length,
        &consumer, &f->error) : EXEC_ERROR_FORMAT;
    check(compiled && linked == EXEC_ERROR_FORMAT && !consumer &&
          f->engine->tables[0]->size == size && libraries[0].ref_count == 1 && dependency_count == 1,
          "a late invalid local-scope edge rejects GOT.func before address or lifetime publication");
    exec_free(consumer); consumer = NULL;
    libraries[NATIVE_LOADED_LIBRARY_MAX - 1].dependency_handles[0] = 1;
    memset(&f->error, 0, sizeof(f->error));
    linked = compiled ? native_load_module(&f->store, NULL, bytes, length,
        &consumer, &f->error) : EXEC_ERROR_FORMAT;
    check(compiled && linked == EXEC_OK && consumer && libraries[0].ref_count == 1 &&
          dependency_count == 1 && f->engine->tables[0]->size == size + (size ? 1 : 2),
          "a complete cyclic private worklist resolves a local GOT function once without new dependency interests");
    exec_free(consumer); free(bytes);
    f->store.library_load_ctx = saved_context;
    libraries[NATIVE_LOADED_LIBRARY_MAX - 1].dependency_handles[0] = NATIVE_LOADED_LIBRARY_MAX + 1;
    memset(&f->error, 0, sizeof(f->error));
    int promoted = native_store_load_library_with_flags(&f->store, "/usr/lib/lookup.so.wasm", 1, &f->error);
    int unchanged = libraries[0].ref_count == 1;
    for (uint32_t i = 0; i < NATIVE_LOADED_LIBRARY_MAX; i++)
        unchanged &= !libraries[i].global_scope && !libraries[i].global_order;
    check(promoted == -POSIX_ENOEXEC && unchanged && !capsule->loader_error.status,
          "a late invalid edge rejects promotion without partial flags, references or image poisoning");
    libraries[NATIVE_LOADED_LIBRARY_MAX - 1].dependency_handles[0] = 1;
    libraries[NATIVE_LOADED_LIBRARY_MAX - 1].unloading = 1;
    promoted = native_store_load_library_with_flags(&f->store, "/usr/lib/lookup.so.wasm", 1, &f->error);
    unchanged = libraries[0].ref_count == 1;
    for (uint32_t i = 0; i < NATIVE_LOADED_LIBRARY_MAX; i++)
        unchanged &= !libraries[i].global_scope && !libraries[i].global_order;
    check(promoted == -POSIX_EBUSY && unchanged,
          "an unloading transitive owner leaves the entire promotion uncommitted");
    libraries[NATIVE_LOADED_LIBRARY_MAX - 1].unloading = 0;
    libraries[0].ref_count = UINT32_MAX;
    check(native_store_load_library_with_flags(&f->store, "/usr/lib/lookup.so.wasm", 1, &f->error) ==
              -POSIX_EOVERFLOW && !libraries[0].global_scope && !libraries[1].global_scope,
          "reference overflow rejects global reopen before visibility changes");
    libraries[0].ref_count = 1;
    libraries[NATIVE_LOADED_LIBRARY_MAX - 1].global_scope = 1;
    libraries[NATIVE_LOADED_LIBRARY_MAX - 1].global_order = UINT32_MAX;
    promoted = native_store_load_library_with_flags(&f->store, "/usr/lib/lookup.so.wasm", 1, &f->error);
    unchanged = libraries[0].ref_count == 1 &&
        libraries[NATIVE_LOADED_LIBRARY_MAX - 1].global_scope &&
        libraries[NATIVE_LOADED_LIBRARY_MAX - 1].global_order == UINT32_MAX;
    for (uint32_t i = 0; i < NATIVE_LOADED_LIBRARY_MAX - 1; i++)
        unchanged &= !libraries[i].global_scope && !libraries[i].global_order;
    check(promoted == -POSIX_EOVERFLOW && unchanged && !capsule->loader_error.status,
          "global order overflow rejects the complete promotion before flags, ranks or references change");
    libraries[NATIVE_LOADED_LIBRARY_MAX - 1].global_scope = 0;
    libraries[NATIVE_LOADED_LIBRARY_MAX - 1].global_order = 0;
    promoted = native_store_load_library_with_flags(&f->store, "/usr/lib/lookup.so.wasm", 1, &f->error);
    int committed = libraries[0].ref_count == 2;
    for (uint32_t i = 0; i < NATIVE_LOADED_LIBRARY_MAX; i++)
        committed &= libraries[i].global_scope && libraries[i].global_order == i + 1 &&
            (i == 0 || libraries[i].ref_count == 1);
    check(!promoted && committed,
          "a bounded full graph promotes once without acquiring new dependency references");
    /* The lookup-only graph above deliberately aliases one engine into many
     * slots and fabricates duplicate edges without acquiring leases. Restore
     * valid ownership before exercising actual user-reference release. */
    for (uint32_t i = 0; i < NATIVE_LOADED_LIBRARY_MAX; i++)
        libraries[i].dependency_count = libraries[i].scope_dependency_count = 0;
    check(!native_store_load_library_with_flags(&f->store, "/usr/lib/lookup.so.wasm", 0, &f->error) &&
          libraries[0].global_scope && libraries[1].global_scope && libraries[0].ref_count == 3 &&
          !native_store_unload_library(&f->store, 0) && !native_store_unload_library(&f->store, 0) &&
          libraries[0].ref_count == 1 && libraries[1].ref_count == 1 && libraries[1].global_scope,
          "local reopen and user-reference close do not demote or leak a promoted graph");
    memset(libraries + 1, 0, (NATIVE_LOADED_LIBRARY_MAX - 1) * sizeof(*libraries));
    libraries[0].dependency_count = 0;
    libraries[0].scope_dependency_count = 0;
    capsule->loaded_library_count = 1;
    destroy(f);
}

static void test_retired_provider(void) {
    fixture *f = create("i32.const 0", "local.get $n");
    check(f != NULL, "load retired-provider namespace fixture");
    if (!f) return;
    waste_exec_engine *provider = late_engine();
    native_process_capsule *capsule = native_store_active_capsule(&f->store);
    if (!provider || !native_store_keep_orphan(&f->store, provider)) {
        check(0, "retain a canonical provider owned outside the fork namespace");
        exec_free(provider);
        destroy(f);
        return;
    }
    /* dlclose leaves a null clone slot while its source can remain retained
     * by another process. This private namespace shape is not guest-mutable. */
    capsule->linked_engines = calloc(2, sizeof(*capsule->linked_engines));
    capsule->linked_engine_sources = calloc(2, sizeof(*capsule->linked_engine_sources));
    check(capsule->linked_engines && capsule->linked_engine_sources,
          "prepare an inherited provider tombstone without changing its canonical owner");
    if (!capsule->linked_engines || !capsule->linked_engine_sources) { destroy(f); return; }
    capsule->linked_engine_sources[0] = provider;
    capsule->linked_engine_count = 1;
    waste_exec_engine *registered = late_engine();
    int registered_added = registered && native_store_add(&f->store, registered, NULL, NULL);
    check(registered_added,
          "retain a registered canonical provider alongside the orphan tombstone");
    if (!registered_added) {
        exec_free(registered); destroy(f); return;
    }
    native_module_registry *registry = native_store_registry(&f->store);
    native_linked_module *module = &registry->modules[registry->module_count - 1];
    snprintf(module->registered, sizeof(module->registered), "%s", "retired-provider");
    snprintf(module->id, sizeof(module->id), "%s", "retired-provider");
    capsule->linked_engine_sources[1] = registered;
    capsule->linked_engine_count = 2;
    check(!native_registered_module(&f->store, "retired-provider") &&
          !native_selected_module(&f->store, "retired-provider") && module->engine == registered &&
          !native_store_process_engine(&f->store, registered),
          "discovery excludes an unloaded child binding without freeing its retained canonical registration");
    wasm_value arg = {.type = WASM_VALTYPE_I32, .i32 = 9};
    uint64_t tid = 0;
    check(native_store_create_thread(&f->store, f->worker, &arg, 1, 8192, 256, &tid) == 0 &&
          capsule->initial_thread.module_count == 1 &&
          native_store_remove_thread(&f->store, tid) == 0,
          "thread admission skips retired provider bindings and preserves retained source ownership");
    destroy(f);
}

static void test_mapping_replacement(void) {
    fixture *f = create("i32.const 0", "local.get $n");
    check(f != NULL, "create sparse reservation and replacement fixture");
    if (!f) return;
    native_process_capsule *capsule = native_store_active_capsule(&f->store);
    exec_memory *memory = f->engine->memory;
    uint64_t linear = memory->linear_pages, base = UINT64_C(0x90000000), address = 77;
    uint8_t byte = 42, copied = 0;
    check(!native_process_capsule_mmap_range(capsule, base, EXEC_PAGE_SIZE * 3, 0,
              EXEC_MEMORY_MAPPING_FIXED_NOREPLACE | EXEC_MEMORY_MAPPING_NORESERVE, &address) &&
          address == base && memory->linear_pages == linear &&
          !memory->page_data[base / EXEC_PAGE_SIZE] &&
          !memory->page_data[base / EXEC_PAGE_SIZE + 1],
          "upper-half PROT_NONE reservation publishes no resident backing or linear growth");
    exec_error fault = {0};
    check(exec_memory_read(memory, base, &copied, 1, &fault) == EXEC_ERROR_TRAP &&
          fault.memory_fault == EXEC_MEMORY_FAULT_PROTECTION,
          "reserved mapped pages remain distinct from unmapped holes");
    uint64_t middle = base + EXEC_PAGE_SIZE;
    check(!native_process_capsule_mprotect_range(capsule, middle, EXEC_PAGE_SIZE, 3) &&
          exec_memory_read(memory, middle, &copied, 1, &f->error) == EXEC_OK && !copied &&
          exec_memory_write(memory, middle, &byte, 1, &f->error) == EXEC_OK,
          "protection commit admits demand-zero reads and materializes first write");
    uint32_t regions = capsule->region_count, mappings = memory->mapping_count;
    exec_memory_page *old = memory->page_data[middle / EXEC_PAGE_SIZE];
    check(native_process_capsule_mmap_range(capsule, middle, EXEC_PAGE_SIZE, 0,
              EXEC_MEMORY_MAPPING_FIXED_NOREPLACE, &address) == -POSIX_EEXIST &&
          memory->page_data[middle / EXEC_PAGE_SIZE] == old &&
          capsule->region_count == regions && memory->mapping_count == mappings,
          "no-replace collision preserves page identity and both metadata views");
    int child = 0;
    check(!native_store_fork_process(&f->store, &child), "fork retains a committed page before parent uncommit");
    native_process_capsule *peer = native_store_process_capsule(&f->store, child);
    if (!peer || !peer->engine) { check(0, "retain the child mapping fixture"); destroy(f); return; }
    check(peer && peer->engine->memory->page_data[middle / EXEC_PAGE_SIZE] == old && old->refs == 2,
          "fork keeps the old private backing identity until replacement");
    check(!native_process_capsule_mmap_range(capsule, middle, EXEC_PAGE_SIZE, 0,
              EXEC_MEMORY_MAPPING_REPLACE | EXEC_MEMORY_MAPPING_NORESERVE, &address) && address == middle &&
          !memory->page_data[middle / EXEC_PAGE_SIZE] && exec_memory_page_is_mapped(memory, middle / EXEC_PAGE_SIZE) &&
          old->refs == 1 && !memory->page_protection[middle / EXEC_PAGE_SIZE],
          "uncommit replaces backing with a protected demand-zero reservation");
    check(!native_process_capsule_mprotect_range(capsule, middle, EXEC_PAGE_SIZE, 3) &&
          exec_memory_read(memory, middle, &copied, 1, &f->error) == EXEC_OK && !copied &&
          peer && exec_memory_read(peer->engine->memory, middle, &copied, 1, &f->error) == EXEC_OK && copied == 42,
          "recommit zeroes the parent without discarding the child's retained bytes");
    int guard = native_process_capsule_reserve_region(capsule, base / EXEC_PAGE_SIZE - 1, 1, NATIVE_PROCESS_REGION_THREAD);
    check(!guard && native_process_capsule_mmap_range(capsule, base - EXEC_PAGE_SIZE, EXEC_PAGE_SIZE * 2, 0,
              EXEC_MEMORY_MAPPING_REPLACE, &address) == -POSIX_EINVAL,
          "fixed replacement cannot cross engine-owned stack/TLS regions");
    check(!native_process_capsule_munmap_range(capsule, middle, EXEC_PAGE_SIZE) &&
          !native_process_capsule_mmap_range(capsule, middle, EXEC_PAGE_SIZE, 1,
              EXEC_MEMORY_MAPPING_REPLACE, &address) &&
          exec_memory_read(memory, middle, &copied, 1, &f->error) == EXEC_OK && !copied,
          "fixed replacement also admits a fresh zero mapping in a released hole");
    address = 77;
    check(native_process_capsule_mmap_range(capsule, UINT64_C(0xffff0000), EXEC_PAGE_SIZE * 2, 0,
              EXEC_MEMORY_MAPPING_REPLACE, &address) == -POSIX_ENOMEM && address == 77 &&
          native_process_capsule_mmap_range(capsule, middle, EXEC_PAGE_SIZE, 0x80,
              EXEC_MEMORY_MAPPING_REPLACE, &address) == -POSIX_EINVAL && address == 77,
          "replacement bounds and protection are validated before output publication");
    destroy(f);
}

static void test_task_limits(void) {
    check(native_store_task_admission(NULL) == -POSIX_EINVAL, "task admission requires a live process owner");
    fixture *f = create("i32.const 0", "local.get $n");
    check(f != NULL, "create per-UID task admission fixture");
    if (!f) return;
    posix_kernel *kernel = f->store.kernel;
    native_process_capsule *capsule = native_store_active_capsule(&f->store);
    wasm_value arg = {.type = WASM_VALTYPE_I32, .i32 = 9};
    uint64_t tid = 999;
    int child = 999, next_pid = f->store.next_pid;
    uint64_t next_tid = kernel->next_tid;
    check(!posix_kernel_setrlimit(kernel, WASTE_RLIMIT_NPROC, 1, 3) &&
          !posix_kernel_setrlimit(kernel, WASTE_RLIMIT_STACK, 8192, UINT64_MAX) &&
          !posix_kernel_set_credentials(kernel, 1000, 1000), "set task tuple before dropping privilege");
    check(native_store_fork_process(&f->store, &child) == -POSIX_EAGAIN &&
          child == 999 && f->store.next_pid == next_pid && f->store.process_count == 1,
          "task denial precedes PID allocation or child publication");
    check(native_store_create_thread(&f->store, f->worker, &arg, 1, 8192, 256, &tid) == -POSIX_EAGAIN &&
          tid == 999 && kernel->next_tid == next_tid && capsule->thread_count == 1 &&
          !capsule->initial_thread.module_count,
          "task denial precedes thread graph allocation or handle publication");
    check(!posix_kernel_setrlimit(kernel, WASTE_RLIMIT_NPROC, 2, 3) &&
          !native_store_fork_process(&f->store, &child), "fork consumes one shared real-UID task slot");
    check(native_store_create_thread(&f->store, f->worker, &arg, 1, 8192, 256, &tid) == -POSIX_EAGAIN,
          "live same-UID child blocks pthread admission");
    native_process *peer = NULL;
    for (int i = 0; i < NATIVE_PROCESS_MAX; i++)
        if (f->store.processes[i].used && f->store.processes[i].pid == child) peer = &f->store.processes[i];
    check(peer && peer->kernel->nproc_cur == 2 && peer->kernel->nproc_max == 3 &&
          peer->kernel->stack_cur == 8192 && peer->kernel->stack_max == UINT64_MAX &&
          !posix_kernel_setrlimit(peer->kernel, WASTE_RLIMIT_STACK, 4096, UINT64_MAX) &&
          kernel->stack_cur == 8192,
          "fork copies stack limits privately with the task tuple");
    if (peer) {
        check(!posix_kernel_set_credentials(peer->kernel, 2000, 2000) &&
              !native_store_create_thread(&f->store, f->worker, &arg, 1, 8192, 256, &tid),
              "different real UID no longer consumes the creator's task limit");
        if (tid != 999) check(!native_store_remove_thread(&f->store, tid), "remove the admitted private worker");
        check(!posix_kernel_set_credentials(peer->kernel, 1000, 1000), "restore same-UID accounting fixture");
        peer->zombie = 1;
        check(!native_store_create_thread(&f->store, f->worker, &arg, 1, 8192, 256, &tid),
              "zombie process records retain no live task charge");
        if (tid != 999) check(!native_store_remove_thread(&f->store, tid), "remove worker after zombie exclusion");
        peer->zombie = 0;
        kernel->uid = 0;
        check(native_store_fork_process(&f->store, &child) == -POSIX_EAGAIN,
              "effective UID alone does not exempt a nonzero real UID");
        kernel->real_uid = 0;
        check(!posix_kernel_setrlimit(kernel, WASTE_RLIMIT_NPROC, 0, 0) &&
              !native_store_fork_process(&f->store, &child),
              "real UID zero is exempt even from a zero task soft limit");
    }
    destroy(f);
}

static void test_thread_budget(void) {
    fixture *f = create("i32.const 0", "local.get $n");
    check(f != NULL, "load retained-thread accounting fixture");
    if (!f) return;
    waste_resource_budget budget = {.thread_limit = 3, .process_limit = NATIVE_PROCESS_MAX,
        .memory_pages = 7, .memory_limit = 32, .file_bytes = 11, .file_limit = 64};
    f->store.execution_control.resources = &budget;
    check(native_store_attach_thread_resources(&f->store) == 0 &&
          native_store_attach_thread_resources(&f->store) == 0 &&
          budget.thread_records == 1 && budget.thread_peak == 1,
          "initial record attachment is charged once and repeated attachment is inert");
    wasm_value arg = {.type = WASM_VALTYPE_I32, .i32 = 9};
    uint64_t a = 0, b = 0, rejected = 999;
    check(native_store_create_thread(&f->store, f->worker, &arg, 1, 8192, 256, &a) == 0 &&
          native_store_create_thread(&f->store, f->worker, &arg, 1, 12288, 384, &b) == 0 &&
          budget.thread_records == 3 && budget.thread_peak == 3,
          "worker admission reserves independent session thread slots");
    if (!a || !b) { destroy(f); return; }
    uint64_t next_tid = f->store.kernel->next_tid;
    int rejected_pid = 999, next_pid = f->store.next_pid;
    check(native_store_create_thread(&f->store, f->worker, &arg, 1, 16384, 512, &rejected) ==
              -POSIX_EAGAIN && rejected == 999 && f->store.kernel->next_tid == next_tid &&
          budget.thread_records == 3 && budget.exhausted == WASTE_RESOURCE_THREADS,
          "session thread exhaustion publishes no record or handle and has a distinct quota cause");
    budget.exhausted = WASTE_RESOURCE_NONE; /* Private probe may retry after inspecting a policy stop. */
    check(native_store_fork_process(&f->store, &rejected_pid) == -POSIX_EAGAIN &&
          rejected_pid == 999 && f->store.next_pid == next_pid &&
          f->store.process_count == 1 && budget.exhausted == WASTE_RESOURCE_THREADS,
          "fork requires one initial-thread slot even when process capacity remains");
    budget.exhausted = WASTE_RESOURCE_NONE;
    check(native_store_select_thread(&f->store, a) == 0 &&
          native_store_finish_thread(&f->store, &arg) == 2 && budget.thread_records == 3 &&
          native_store_select_thread(&f->store, 1) == 0 &&
          native_store_join_thread(&f->store, a, NULL) == 0 && budget.thread_records == 2,
          "finished joinable records remain charged until join consumes them");
    check(native_store_detach_thread(&f->store, b) == 0 &&
          native_store_select_thread(&f->store, b) == 0 &&
          native_store_finish_thread(&f->store, NULL) == 1 && budget.thread_records == 2 &&
          native_store_select_thread(&f->store, 1) == 0,
          "detached completion retains its charge until a safe reaping boundary");
    native_store_reap_detached_threads(&f->store);
    check(budget.thread_records == 1 &&
          native_store_create_thread(&f->store, f->worker, &arg, 1, 8192, 256, &a) == 0 &&
          a == next_tid && budget.thread_records == 2,
          "reaping releases capacity without recycling a stale handle");
    int child = 0;
    check(native_store_fork_process(&f->store, &child) == 0 &&
          budget.thread_records == 3 && budget.thread_peak == 3 &&
          native_store_process_capsule(&f->store, child)->thread_count == 1,
          "fork charges only its calling thread rather than copying the parent's thread charges");
    int status = -1;
    check(native_store_set_active_process(&f->store, child) == 0 &&
          native_store_exit_process(&f->store, 0) == 0 && budget.thread_records == 3 &&
          native_store_set_active_process(&f->store, 1) == 0 &&
          native_store_wait_process(&f->store, child, 0, &status) == child &&
          status == 0 && budget.thread_records == 2 &&
          native_store_remove_thread(&f->store, a) == 0 && budget.thread_records == 1,
          "child zombie records stay charged until process reaping, then release exactly once");
    destroy(f);
    check(!budget.thread_records && budget.memory_pages == 7 && budget.file_bytes == 11,
          "session teardown releases all thread charges independently of memory/file backing charges");
}

static void test_exec_threads(void) {
    fixture *f = create(main_join,
        "i32.const 0 call $replace drop i64.const 1000 call $sleep local.get $n");
    check(f != NULL, "load failed-exec thread continuation fixture");
    if (!f) return;
    native_process_capsule *capsule = native_store_active_capsule(&f->store);
    check(drive(f) == EXEC_YIELD && f->error.yield_reason == EXEC_YIELD_SELECT &&
          f->exec_requests == 1 && f->driver->selection.tid == 2 &&
          capsule->thread_count == 2 && capsule->initial_thread.join_target == 2 &&
          capsule->pending_transition == NATIVE_PROCESS_TRANSITION_NONE,
          "rejected exec returns through the caller's existing activation and keeps its sibling join");
    f->now = 1000;
    check(drive(f) == EXEC_OK && f->result.i32 == 42 && f->exec_requests == 1 &&
          f->spawns == 1 && f->starts == 1 && capsule->thread_count == 1,
          "both original threads complete after failed exec without repeating side effects");
    destroy(f);

    for (unsigned exited = 0; exited < 2; exited++) {
        f = create(exited ?
            "i32.const 41 call $spawn drop i32.const 7 call $exit i32.const 99" :
            "i32.const 41 call $spawn drop i64.const 2000 call $sleep i32.const 99",
            "i64.const 1000 call $sleep i32.const 1 call $replace drop "
            "i32.const 999 global.set $shared i32.const 99");
        check(f != NULL, "load worker exec with a sleeping or exited embedded initial thread");
        if (!f) continue;
        waste_resource_budget budget = {.thread_limit = 2, .process_limit = NATIVE_PROCESS_MAX,
            .memory_limit = 32, .file_limit = 1048576};
        f->store.execution_control.resources = &budget;
        check(native_store_attach_thread_resources(&f->store) == 0 && register_replacement(f),
              "prepare independent executable and a fully occupied session thread quota");
        capsule = native_store_active_capsule(&f->store);
        check(drive(f) == EXEC_YIELD && f->driver->selection.tid == 2 &&
              budget.thread_records == 2 && f->starts == 1,
              "worker suspends while the initial record retains a wait or exit result");
        uint64_t next_tid = f->store.kernel->next_tid;
        posix_sigset mask = {{UINT64_C(1) << 10}};
        posix_kernel_set_signal_mask(f->store.kernel, &mask);
        check(posix_kernel_alarm(f->store.kernel, 3) == 0,
              "set a process alarm independently of the exec caller's wait");
        f->now = 1000;
        exec_status status = drive(f);
        check(status == EXEC_ERROR_EXIT && f->error.exit_code == 0 &&
              f->exec_requests == 1 && f->driver->execs == 1 && capsule->image &&
              capsule->image->engine != f->engine &&
              capsule->image->engine->globals[2]->value.i64 == 73 &&
              f->engine->globals[2]->value.i32 == 1,
              "worker exec enters the replacement once and abandons every old guest activation");
        check(capsule->selected_tid == 2 && capsule->initial_thread.tid == 2 &&
              capsule->thread_count == 1 && !capsule->initial_thread.next &&
              !capsule->initial_thread.module_count && !capsule->thread_stack_global &&
              !native_process_capsule_find_thread(capsule, 1) &&
              f->store.kernel->initial_thread.tid == 2 &&
              f->store.kernel->current_thread == &f->store.kernel->initial_thread &&
              f->store.kernel->thread_count == 1 && f->store.kernel->next_tid == next_tid,
              "exec moves the surviving caller into both embedded slots without recycling old identities");
        check(budget.thread_records == 1 && budget.thread_peak == 2 &&
              !budget.exhausted && !posix_kernel_wait_active(f->store.kernel) &&
              posix_kernel_thread(f->store.kernel)->signal_mask.words[0] == mask.words[0] &&
              f->store.kernel->alarm_active,
              "exec transfers the caller's slot, releases siblings and preserves its mask and process alarm");
        destroy(f);
        check(!budget.thread_records, "replacement teardown releases the transferred thread charge exactly once");
    }

    f = create("i32.const 0", "local.get $n");
    check(f && register_replacement(f), "prepare rejected image-layout commit fixture");
    if (!f) return;
    waste_resource_budget single = {.thread_limit = 1, .process_limit = NATIVE_PROCESS_MAX,
        .memory_limit = 32, .file_limit = 1048576};
    f->store.execution_control.resources = &single;
    check(native_store_attach_thread_resources(&f->store) == 0 && single.thread_records == 1,
          "fill a one-slot session quota before replacing its only thread");
    int fd = posix_kernel_open(f->store.kernel, (const uint8_t *)"/dev/null", 9,
        POSIX_O_CLOEXEC, 0);
    check(fd >= 0 && posix_kernel_signal_set_handler(f->store.kernel, 12, 123) == 0 &&
          posix_kernel_signal_set_disposition(f->store.kernel, 12, POSIX_SIGNAL_HANDLER) == 0,
          "prepare close-on-exec descriptor and a caught signal disposition");
    capsule = native_store_active_capsule(&f->store);
    check(native_process_capsule_reserve_region(capsule, 20, 3,
              NATIVE_PROCESS_REGION_MAPPING) == 0,
          "retain an old address-space reservation before preparing the replacement");
    native_process_image *image = prepare_replacement(f);
    check(image != NULL, "load candidate image without committing the old execution state");
    if (image) {
        uint32_t startup = image->startup_ptr;
        native_process_region *regions = capsule->regions;
        image->startup_ptr = UINT32_MAX;
        check(native_store_commit_process_image(&f->store, image) == -POSIX_EINVAL &&
              capsule->engine == f->engine && capsule->regions == regions &&
              capsule->region_count == 1 && capsule->regions[0].first_page == 20 &&
              capsule->pending_transition == NATIVE_PROCESS_TRANSITION_EXEC &&
              !image->engine->memory->process_virtual_memory && single.thread_records == 1 &&
              posix_kernel_get_cloexec(f->store.kernel, fd) == 1 &&
              f->store.kernel->signal_disposition[12] == POSIX_SIGNAL_HANDLER,
              "invalid replacement layout leaves old reservations and candidate memory callbacks unchanged");
        image->startup_ptr = startup;
        check(native_store_commit_process_image(&f->store, image) == 0 &&
              capsule->engine == image->engine && capsule->region_count >= 4 &&
              single.thread_records == 1 && single.thread_peak == 1 && !single.exhausted &&
              posix_kernel_get_cloexec(f->store.kernel, fd) == -POSIX_EBADF &&
              f->store.kernel->signal_disposition[12] == POSIX_SIGNAL_DEFAULT,
              "corrected image commits under a one-slot quota and then applies descriptor/signal exec effects");
    }
    destroy(f);
    check(!single.thread_records && !single.memory_pages,
          "single-slot replacement teardown releases its record and new image backing charges");
}

static void test_exec_handler_threads(void) {
    fixture *f = create(main_join, worker_wait);
    check(f != NULL, "load threaded handler replacement fixture");
    if (!f) return;
    waste_resource_budget budget = {.thread_limit = 2, .process_limit = NATIVE_PROCESS_MAX};
    f->store.execution_control.resources = &budget;
    check(drive(f) == EXEC_YIELD && f->driver->selection.tid == 2 &&
          budget.thread_records == 2,
          "suspend both original contexts before committing a non-Wasm handler");
    native_process_capsule *capsule = native_store_active_capsule(&f->store);
    native_exec_request request = {.active = 1, .pid = 1,
        .handler_kind = NATIVE_EXEC_HANDLER_WAST, .handler_size = 8};
    request.handler_bytes = malloc(request.handler_size);
    check(request.handler_bytes != NULL, "own replacement handler source outside the commit boundary");
    if (!request.handler_bytes) { destroy(f); return; }
    memcpy(request.handler_bytes, "(module)", 8);
    /* A sibling's unconsumed wake result does not belong to the exec caller. */
    capsule->initial_thread.pending_result_valid = 1;
    f->store.kernel->signal_disposition[12] = POSIX_SIGNAL_HANDLER;
    f->store.kernel->signal_handlers[12] = 123;
    check(native_store_prepare_process_exec(&f->store, &request) == 0 &&
          native_store_commit_process_handler(&f->store, &request,
              NATIVE_PROCESS_HANDLER_WAST) == 0,
          "handler exec validates the selected caller rather than a sibling's wake result");
    check(capsule->handler.kind == NATIVE_PROCESS_HANDLER_WAST &&
          capsule->handler.source_size == 8 && capsule->selected_tid == 2 &&
          capsule->initial_thread.tid == 2 && capsule->thread_count == 1 &&
          !capsule->initial_thread.next && !capsule->initial_thread.pending_result_valid &&
          capsule->initial_thread.state == NATIVE_PROCESS_RUNNABLE &&
          f->store.kernel->thread_count == 1 &&
          posix_kernel_thread(f->store.kernel)->tid == 2 &&
          !posix_kernel_wait_active(f->store.kernel) && budget.thread_records == 1 &&
          f->store.kernel->signal_disposition[12] == POSIX_SIGNAL_DEFAULT,
          "handler commit applies the same sibling teardown, wait cancellation and signal-reset rules");
    native_exec_request_destroy(&request);
    destroy(f);
    check(!budget.thread_records, "handler teardown releases the surviving caller's transferred charge");
}

static void test_exec_namespace(void) {
    fixture *f = create(main_join, worker_wait);
    check(f && mount_namespace_images(f, 1), "mount replacement and dependency mutation fixtures");
    if (!f) return;
    waste_exec_engine *resources = native_store_create_resources(2, 8, NULL, &f->error);
    check(resources && native_store_add(&f->store, resources, NULL, NULL),
          "retain an old table provider alongside the original executable");
    if (!resources) { destroy(f); return; }
    native_linked_module *registration = &native_store_registry(&f->store)->modules[1];
    snprintf(registration->registered, sizeof(registration->registered), "%s", "waste-runtime");
    check(native_store_load_library(&f->store, "/usr/lib/libprobe.so.wasm", &f->error) == 0 &&
          f->ctors == 1, "load and initialize the original process's dependency");
    native_process_capsule *capsule = native_store_active_capsule(&f->store);
    waste_exec_engine *old_library = capsule->loaded_library_count ? capsule->loaded_libraries[0].engine : NULL;
    if (!old_library) { destroy(f); return; }
    old_library->globals[1]->value.i32 = 131;
    uint64_t table_size = resources->tables[0]->size;
    check(drive(f) == EXEC_YIELD && f->driver->selection.tid == 2,
          "suspend both original contexts before dependency preparation");
    native_module_registry *original = native_store_registry(&f->store);
    posix_kernel *kernel = f->store.kernel;
    native_process_image *image = NULL;
    check(prepare_namespace(f, &image) != EXEC_OK && !image &&
          native_store_registry(&f->store) == original && f->store.kernel == kernel &&
          capsule->engine == f->engine && capsule->thread_count == 2 &&
          capsule->loaded_libraries[0].engine == old_library &&
          old_library->globals[1]->value.i32 == 131 && resources->tables[0]->size == table_size &&
          resources->tables[0]->elements[5].owner == old_library && f->ctors == 1,
          "failure after dependency loading leaves old registrations, globals, tables and constructor effects intact");
    int32_t old_word = 0;
    check(exec_memory_read(f->engine->memory, 96, &old_word, sizeof(old_word), &f->error) == EXEC_OK &&
          old_word == 91 && posix_kernel_wait_active(kernel) && capsule->initial_thread.join_target == 2,
          "candidate data/relocation writes cannot alter the old memory or suspended wait graph");
    native_store_abort_process_exec(&f->store);
    f->now = 1000;
    check(drive(f) == EXEC_OK && f->result.i32 == 183 && f->starts == 1 && f->ctors == 1,
          "both original guest continuations resume after the isolated loader fails");
    /* The probe's non-application completion leaves the initial record reusable. */
    check(mount_namespace_images(f, 0), "replace the rejected image with a valid entry");
    check(prepare_namespace(f, &image) == EXEC_OK && image && image->preparation &&
          f->store.kernel == kernel && native_store_registry(&f->store) == original && f->ctors == 1,
          "successful preflight also leaves the old namespace selected until explicit commit");
    if (!image) { destroy(f); return; }
    waste_exec_engine *prepared_library = image->preparation->capsule.loaded_libraries[0].engine;
    check(prepared_library != old_library && prepared_library->memory != f->engine->memory &&
          prepared_library->globals[1]->value.i32 == 77 &&
          native_store_commit_process_image(&f->store, image) == 0 &&
          native_store_registry(&f->store) != original && f->store.kernel != kernel &&
          native_store_find_library(&f->store, "libprobe")->engine == prepared_library &&
          native_store_registry(&f->store)->module_count == 2 && !image->preparation,
          "commit publishes only fresh providers, memory, table and globals for the replacement");
    check(native_store_initialize_libraries(&f->store, &f->error) == EXEC_OK &&
          native_store_initialize_libraries(&f->store, &f->error) == EXEC_OK && f->ctors == 2,
          "replacement library constructors run exactly once after publication");
    uint32_t worker = 0;
    uint64_t tid = 0;
    wasm_value arg = {.type = WASM_VALTYPE_I32, .i32 = 5}, value = {0};
    int count = 0;
    check(exec_find_export(image->engine, "worker", &worker, &f->error) == EXEC_OK &&
          native_store_create_thread(&f->store, worker, &arg, 1, 16384, 0, &tid) == 0 && tid == 3 &&
          native_store_select_thread(&f->store, tid) == 0 &&
          exec_invoke(image->engine, worker, &arg, 1, &value, &count, &f->error) == EXEC_OK &&
          value.i32 == 96 && native_store_finish_thread(&f->store, &value) == 1 &&
          native_store_select_thread(&f->store, 1) == 0 &&
          native_store_join_thread(&f->store, tid, &value) == 0 && value.i32 == 96,
          "new threads enroll only the replacement's ABI aliases and call its new DSO");
    int child = 0;
    check(native_store_fork_process(&f->store, &child) == 0 &&
          native_store_clone_process_graph(&f->store, 1, child) == 0,
          "fork snapshots the new namespace names and clones its process graph");
    if (!child) { destroy(f); return; }
    check(native_store_unload_library(&f->store, 0) == -POSIX_EBUSY &&
          native_store_find_library(&f->store, "libprobe"),
          "parent dlclose preserves a provider still imported by its executable");
    check(register_replacement(f) && prepare_namespace(f, &image) == EXEC_OK && image &&
          native_store_commit_process_image(&f->store, image) == 0,
          "parent can replace its private namespace again while a forked child retains the old graph");
    check(native_store_set_active_process(&f->store, child) == 0,
          "select the independently retained child namespace after parent replacement");
    native_process_capsule *peer = native_store_active_capsule(&f->store);
    native_loaded_library *library = native_store_find_library(&f->store, "libprobe");
    check(library && library->engine != prepared_library && peer->namespace &&
          native_store_registry(&f->store)->module_count == 2 &&
          exec_invoke(peer->engine, worker, &arg, 1, &value, &count, &f->error) == EXEC_OK && value.i32 == 96,
          "child resolves its inherited names and linked calls after the parent replaces its image");
    check(native_store_unload_library(&f->store, 0) == -POSIX_EBUSY &&
          native_registered_module(&f->store, "libprobe") &&
          native_store_find_library(&f->store, "libprobe"),
          "child dlclose preserves its own import dependency after parent replacement");
    int wait_status = -1;
    check(native_store_exit_process(&f->store, 0) == 0 &&
          native_store_set_active_process(&f->store, 1) == 0 &&
          native_store_wait_process(&f->store, child, 0, &wait_status) == child && wait_status == 0,
          "reaping the child releases the retired namespace and clone owners safely");
    destroy(f);

    f = create("i32.const 1 call $replace drop i32.const 999", "local.get $n");
    check(f && mount_namespace_images(f, 0), "mount post-commit constructor failure fixture");
    if (!f) return;
    f->ctor_trap = 1;
    check(drive(f) == EXEC_ERROR_EXIT && f->error.exit_code == 127 &&
          f->driver->completion_status == EXEC_ERROR_TRAP &&
          native_store_active_capsule(&f->store)->initial_thread.state == NATIVE_PROCESS_EXITED &&
          f->ctors == 1 && f->exec_requests == 1 &&
          f->driver->execs == 1 && native_store_active_capsule(&f->store)->namespace &&
          f->driver->active_engine == native_store_active_capsule(&f->store)->image->engine &&
          f->driver->selection.engine == f->driver->active_engine &&
          !strncmp(f->error.message, "constructor fixture trap", sizeof("constructor fixture trap") - 1),
          "constructor failure faults the committed image and never resumes the abandoned exec caller");
    destroy(f);
}

static void test_pid_exhaustion(void) {
    fixture *f = create("i32.const 0", "local.get $n");
    check(f != NULL, "prepare final-PID admission fixture");
    if (!f) return;
    f->store.next_pid = INT32_MAX;
    int child = 0, status = -1;
    check(native_store_fork_process(&f->store, &child) == 0 && child == INT32_MAX &&
          f->store.next_pid == -1, "the last representable PID is published without signed overflow");
    check(native_store_set_active_process(&f->store, child) == 0 &&
          native_store_exit_process(&f->store, 0) == 0 &&
          native_store_set_active_process(&f->store, 1) == 0 &&
          native_store_wait_process(&f->store, child, 0, &status) == child && status == 0,
          "the final PID remains independently waitable and reapable");
    child = 999;
    check(native_store_fork_process(&f->store, &child) == -POSIX_EAGAIN && child == 999 &&
          f->store.next_pid == -1 && f->store.process_count == 1,
          "PID exhaustion stays terminal for admission instead of recycling a stale process identity");
    destroy(f);
}

static void test_atomic_signal_delivery(void) {
    fixture *f = create_memory(
        "i32.const 64 i32.const 0 i64.const -1 memory.atomic.wait32 i32.const 96 i32.load i32.add",
        "i32.const 0", 1);
    check(f != NULL, "load a caught signal on a parked Wasm atomic wait");
    if (!f) return;
    native_process_capsule *capsule = native_store_active_capsule(&f->store);
    capsule->is_application = 1;
    uint32_t handler = 0;
    check(exec_find_export(f->engine, "word-handler", &handler, &f->error) == EXEC_OK &&
          !posix_kernel_signal_set_disposition(f->store.kernel, 10, POSIX_SIGNAL_HANDLER) &&
          !posix_kernel_signal_set_handler(f->store.kernel, 10, handler) && drive(f) == EXEC_YIELD,
          "register a real guest handler and park its thread before signaling it");
    check(!native_store_signal_thread(&f->store, capsule->selected_tid, 10) && drive(f) == EXEC_YIELD,
          "a directed caught signal selects the parked application without completing its atomic wait");
    uint8_t bytes[4] = {0};
    check(exec_memory_read(f->engine->memory, 96, bytes, 4, &f->error) == EXEC_OK && bytes[0] == 1 &&
          capsule->initial_thread.atomic_state == NATIVE_ATOMIC_WAITING &&
          !posix_kernel_signal_pending(f->store.kernel, 10),
          "the handler ran exactly once while preserving the original word interest");
    uint32_t notified = 0;
    exec_status notified_status = native_store_atomic_notify(&f->store, f->engine->memory, 64, 1, &notified, &f->error);
    exec_status completed = drive(f);
    if (notified_status != EXEC_OK || notified != 1 || completed != EXEC_ERROR_EXIT ||
        f->error.exit_code || f->result.i32 != 1)
        fprintf(stderr, "atomic signal completion: notify=%d/%u status=%d value=%d error=%s\n",
                notified_status, notified, completed, f->result.i32, f->error.message);
    check(notified_status == EXEC_OK && notified == 1 && completed == EXEC_ERROR_EXIT &&
          !f->error.exit_code && f->result.i32 == 1,
          "only the later notification completes the original atomic wait with zero");
    destroy(f);
}

static fixture *create_atomic_jump_fixture(void) {
    fixture *f = create_empty();
    if (!f) return NULL;
    static const char wat[] =
        "(module (import \"env\" \"sigsetjmp\" (func $save (param i32 i32) (result i32)))"
        " (import \"env\" \"siglongjmp\" (func $jump (param i32 i32)))"
        " (memory 1 2 shared)"
        " (global (export \"__stack_pointer\") (mut i32) (i32.const 4096))"
        " (global (export \"__tls_base\") (mut i32) (i32.const 128))"
        " (func (export \"jump-handler\") (param i32)"
        "  i32.const 96 i32.const 96 i32.load i32.const 1 i32.add i32.store"
        "  i32.const 300 i32.const 7 call $jump)"
        " (func (export \"main\") (result i32)"
        "  i32.const 300 i32.const 1 call $save if (result i32)"
        "   i32.const 64 i32.const 0 i64.const 0 memory.atomic.wait32"
        "   i32.const 96 i32.load i32.add"
        "  else i32.const 64 i32.const 0 i64.const -1 memory.atomic.wait32 drop i32.const -1 end))";
    char message[256] = {0}; uint8_t *bytes = NULL; size_t length = 0;
    int ok = waste_wat_compile(wat, sizeof(wat)-1, &bytes, &length, message, sizeof(message)) == 0 &&
        native_load_module(&f->store, NULL, bytes, length, &f->engine, &f->error) == EXEC_OK;
    free(bytes);
    if (!ok) { exec_free(f->engine); f->engine = NULL; destroy(f); return NULL; }
    if (!native_store_add(&f->store, f->engine, NULL, NULL)) {
        exec_free(f->engine); f->engine = NULL; destroy(f); return NULL;
    }
    if (exec_find_export(f->engine, "main", &f->main, &f->error) != EXEC_OK ||
        native_process_capsule_select_entry(native_store_active_capsule(&f->store), f->engine, f->main, NULL, 0)) {
        destroy(f); return NULL;
    }
    native_store_active_capsule(&f->store)->is_application = 1;
    return f;
}

static void test_atomic_signal_jump(void) {
    for (unsigned checkpoint = 0; checkpoint < 2; checkpoint++) {
        fixture *f = create_atomic_jump_fixture();
        check(f != NULL, "load a signal jump out of an active Wasm wait");
        if (!f) continue;
        uint32_t handler = 0;
        check(exec_find_export(f->engine, "jump-handler", &handler, &f->error) == EXEC_OK &&
              !posix_kernel_signal_set_disposition(f->store.kernel, 10, POSIX_SIGNAL_HANDLER) &&
              !posix_kernel_signal_set_handler(f->store.kernel, 10, handler) && drive(f) == EXEC_YIELD,
              "capture a live jump checkpoint before parking the original atomic instruction");
        check(!native_store_signal_thread(&f->store, 1, 10), "queue a directed nonlocal handler");
        f->store.execution_control.remaining = checkpoint;
        exec_status completed = drive(f);
        native_thread_execution *thread = &native_store_active_capsule(&f->store)->initial_thread;
        if (completed != EXEC_ERROR_EXIT || f->error.exit_code || f->result.i32 != 3 ||
            thread->atomic_state != NATIVE_ATOMIC_IDLE || thread->atomic_memory)
            fprintf(stderr, "atomic jump case %u: status=%d exit=%d value=%d state=%d error=%s\n",
                    checkpoint, completed, f->error.exit_code, f->result.i32, thread->atomic_state, f->error.message);
        check(completed == EXEC_ERROR_EXIT && !f->error.exit_code && f->result.i32 == 3 &&
              thread->atomic_state == NATIVE_ATOMIC_IDLE && !thread->atomic_memory,
              "opcode and wait-hook delivery both retire a jumped-away wait before a new timeout-zero call");
        destroy(f);
    }
}

static void test_atomic_waits(void) {
    fixture *f = create_memory(
        "i32.const 41 call $spawn local.set $tid "
        "i32.const 64 i32.const 0 i64.const -1 memory.atomic.wait32 "
        "local.get $tid call $join i32.add",
        "i32.const 64 i32.const 9 i32.atomic.store "
        "i32.const 64 i32.const 1 memory.atomic.notify local.get $n i32.add", 1);
    check(f != NULL, "load shared-memory atomic wait/notify guest fixture");
    if (!f) return;
    check(f->engine->memory->is_shared && drive(f) == EXEC_OK && f->result.i32 == 42 &&
          f->spawns == 1 && f->starts == 1 &&
          native_store_active_capsule(&f->store)->initial_thread.atomic_state == NATIVE_ATOMIC_IDLE,
          "compare/enqueue yields once and a sibling notification resumes with zero even after the word changes");
    destroy(f);
    f = create_memory(main_join,
        "i32.const 64 i32.const 0 i64.const 1000 memory.atomic.wait32", 1);
    check(f != NULL, "load atomic deadline and blocked join fixture");
    if (!f) return;
    uint64_t remaining = 0;
    check(drive(f) == EXEC_YIELD && f->error.yield_reason == EXEC_YIELD_SELECT &&
          !posix_kernel_wait_active(f->store.kernel) &&
          native_process_driver_wait_timeout(&f->store, &remaining) && remaining == 1000,
          "atomic deadlines share the ordinary host timer boundary without becoming terminal input");
    f->now = 999;
    check(drive(f) == EXEC_YIELD && f->starts == 1 && f->joins == 1,
          "premature timer service neither repeats atomic registration nor restarts the guest worker");
    f->now = 1000;
    uint32_t notified = 99;
    check(native_store_atomic_notify(&f->store, f->engine->memory, 64, 1, &notified, &f->error) == EXEC_OK &&
          !notified && drive(f) == EXEC_OK && f->result.i32 == 3,
          "a notification at the expired deadline cannot steal a timeout or complete a wait twice");
    destroy(f);
    f = create_memory(
        "i32.const 41 call $spawn local.set $tid i32.const 42 call $spawn drop "
        "i64.const 1000 call $sleep "
        "i32.const 64 i32.const 1 memory.atomic.notify "
        "i32.const 64 i32.const -1 memory.atomic.notify i32.add "
        "local.get $tid call $join i32.add i64.const 3 call $join i32.add",
        "i32.const 64 i32.const 0 i64.const -1 memory.atomic.wait32 local.get $n i32.add", 1);
    check(f != NULL, "load two atomic waiters and counted guest notifications");
    if (!f) return;
    check(drive(f) == EXEC_YIELD && f->starts == 2 && f->spawns == 2,
          "two waiting evaluator contexts leave their sleeping notifier scheduled independently");
    f->now = 1000;
    check(drive(f) == EXEC_OK && f->result.i32 == 85 && f->starts == 2,
          "notify count one wakes one waiter and a subsequent notification wakes only the remaining waiter");
    destroy(f);
    f = create_memory("i32.const 41 call $spawn drop i64.const 1000 call $sleep i32.const 0",
        "i32.const 64 i32.const 0 i64.const -1 memory.atomic.wait32", 1);
    check(f && drive(f) == EXEC_YIELD, "retain a blocked atomic wait before unmap and address reuse");
    if (!f) return;
    exec_memory *memory = f->engine->memory;
    native_thread_execution *worker = native_process_capsule_find_thread(native_store_active_capsule(&f->store), 2);
    check(exec_memory_unmap_pages(memory, 0, 1, &f->error) == EXEC_OK &&
          worker->atomic_state == NATIVE_ATOMIC_INVALID && !worker->atomic_memory &&
          exec_memory_map_pages(memory, 0, 1, EXEC_MEMORY_PROT_READ | EXEC_MEMORY_PROT_WRITE, 0, &f->error) == EXEC_OK &&
          native_store_atomic_notify(&f->store, memory, 64, 1, &notified, &f->error) == EXEC_OK && !notified,
          "unmapping retires the old wait before the same virtual address can identify new backing");
    check(drive(f) == EXEC_ERROR_TRAP && !strncmp(f->error.message,
              "atomic wait mapping invalidated", sizeof("atomic wait mapping invalidated") - 1),
          "late address reuse faults the old continuation instead of returning a fabricated wake");
    destroy(f);
    f = create_memory("i32.const 41 call $spawn drop i64.const 1000 call $sleep i32.const 0",
        "i32.const 64 i64.const 0 i64.const -1 memory.atomic.wait64", 1);
    check(f && drive(f) == EXEC_YIELD, "retain a 64-bit waiter before binding a shared alias");
    if (!f) return;
    exec_memory alias = {0};
    check(wasm_instance_allocate_memory(&alias, 1, 2, 3, &f->error) == EXEC_OK &&
          exec_memory_share_pages(&alias, 0, f->engine->memory, 0, 1, &f->error) == EXEC_OK &&
          native_store_atomic_notify(&f->store, &alias, 64, 1, &notified, &f->error) == EXEC_OK && notified == 1,
          "notifications match shared backing and byte offset across distinct memory objects and wait widths");
    exec_memory_release(&alias);
    check(drive(f) == EXEC_YIELD && f->starts == 1 &&
          !native_process_capsule_find_thread(native_store_active_capsule(&f->store), 2)->atomic_state,
          "releasing an unrelated alias leaves the notified source waiter valid");
    f->now = 1000;
    check(drive(f) == EXEC_OK && f->result.i32 == 0,
          "notified shared-alias waiter finishes while the original timer keeps its deadline");
    destroy(f);

    f = create_memory("i32.const 0", "local.get $n", 1);
    check(f != NULL, "load atomic wait capability and overflow fixture");
    if (!f) return;
    native_thread_execution *self = &native_store_active_capsule(&f->store)->initial_thread;
    uint32_t outcome = 99;
    posix_kernel_set_clock(f->store.kernel, NULL, NULL);
    check(native_store_atomic_wait(&f->store, f->engine, f->engine->memory,
              64, 0, 4, 1, &outcome, &f->error) == EXEC_ERROR_UNSUPPORTED &&
          self->atomic_state == NATIVE_ATOMIC_IDLE && !self->atomic_memory && outcome == 99,
          "a missing monotonic clock rejects a finite wait before registration or result writes");
    posix_kernel_set_clock(f->store.kernel, clock_now, f);
    f->store.execution_control.synchronous_callbacks = 1;
    check(native_store_atomic_wait(&f->store, f->engine, f->engine->memory,
              64, 0, 4, -1, &outcome, &f->error) == EXEC_ERROR_UNSUPPORTED &&
          self->atomic_state == NATIVE_ATOMIC_IDLE && !self->atomic_memory && outcome == 99 &&
          native_store_atomic_wait(&f->store, f->engine, f->engine->memory,
              64, 1, 4, -1, &outcome, &f->error) == EXEC_OK && outcome == 1,
          "synchronous callbacks reject blocking while retaining immediate mismatch behavior");
    f->store.execution_control.synchronous_callbacks = 0;
    f->now = UINT64_MAX - 5;
    check(native_store_atomic_wait(&f->store, f->engine, f->engine->memory,
              64, 0, 4, 10, &outcome, &f->error) == EXEC_YIELD &&
          self->atomic_deadline == UINT64_MAX &&
          native_process_driver_wait_timeout(&f->store, &remaining) && remaining == 5,
          "a finite deadline saturates without wrapping into an already expired time");
    f->now = UINT64_MAX;
    check(native_store_atomic_wait(&f->store, f->engine, f->engine->memory,
              64, 0, 4, 10, &outcome, &f->error) == EXEC_OK && outcome == 2 &&
          self->atomic_state == NATIVE_ATOMIC_IDLE && !self->atomic_memory,
          "the saturated deadline completes once and releases the borrowed memory identity");
    destroy(f);

    f = create_memory(main_join,
        "i32.const 64 i32.const 0 i64.const 1000 memory.atomic.wait32", 1);
    check(f != NULL, "load atomic checkpoint rejection fixture");
    if (!f) return;
    native_store_checkpoint snapshot;
    native_store_checkpoint_init(&snapshot);
    check(native_store_checkpoint_capture(&f->store, &snapshot, &f->error) == EXEC_OK && snapshot.impl,
          "capture a quiescent shared-memory snapshot before thread creation");
    void *saved_snapshot = snapshot.impl;
    check(drive(f) == EXEC_YIELD &&
          native_store_checkpoint_capture(&f->store, &snapshot, &f->error) == EXEC_ERROR_UNSUPPORTED &&
          snapshot.impl == saved_snapshot &&
          native_store_checkpoint_restore(&snapshot, &f->error) == EXEC_ERROR_UNSUPPORTED &&
          native_process_capsule_find_thread(native_store_active_capsule(&f->store), 2)->atomic_state == NATIVE_ATOMIC_WAITING,
          "unsupported capture and restore preserve both the original snapshot and live wait queue");
    f->now = 1000;
    check(drive(f) == EXEC_OK && f->result.i32 == 3,
          "a waiter survives rejected checkpoint operations and completes with its original timeout");
    native_store_checkpoint_destroy(&snapshot);
    destroy(f);

    f = create_memory("i32.const 41 call $spawn drop "
        "i32.const 64 i32.const 0 i64.const -1 memory.atomic.wait32",
        "i32.const 64 i32.const 0 i64.const -1 memory.atomic.wait32", 1);
    check(f && drive(f) == EXEC_YIELD && f->error.yield_reason == EXEC_YIELD_PARK &&
          !native_process_driver_wait_timeout(&f->store, &remaining),
          "indefinitely blocked peers park without requesting input or fabricating a timer");
    if (!f) return;
    native_process_capsule *capsule = native_store_active_capsule(&f->store);
    check(drive(f) == EXEC_YIELD && f->error.yield_reason == EXEC_YIELD_PARK &&
          capsule->initial_thread.atomic_state == NATIVE_ATOMIC_WAITING &&
          capsule->initial_thread.next->atomic_state == NATIVE_ATOMIC_WAITING,
          "a control-only resume preserves both indefinite wait registrations");
    check(native_store_signal_process(&f->store, 1, 15) == 0 &&
          f->store.processes[0].zombie && f->store.processes[0].exit_status == 15 &&
          capsule->initial_thread.atomic_state == NATIVE_ATOMIC_IDLE &&
          !capsule->initial_thread.atomic_memory &&
          capsule->initial_thread.next->atomic_state == NATIVE_ATOMIC_IDLE &&
          !capsule->initial_thread.next->atomic_memory &&
          native_store_atomic_notify(&f->store, f->engine->memory, 64, UINT32_MAX,
              &notified, &f->error) == EXEC_OK && !notified,
          "fatal process termination retires every atomic waiter before a later notification");
    destroy(f);

    f = create_memory("i32.const 64 i32.const 0 i64.const -1 memory.atomic.wait32",
                      "i32.const 0", 1);
    check(f && drive(f) == EXEC_YIELD && f->error.yield_reason == EXEC_YIELD_PARK &&
          native_store_atomic_notify(&f->store, f->engine->memory, 64, 1,
              &notified, &f->error) == EXEC_OK && notified == 1 &&
          drive(f) == EXEC_OK && f->result.i32 == 0 &&
          native_store_atomic_notify(&f->store, f->engine->memory, 64, 1,
              &notified, &f->error) == EXEC_OK && !notified,
          "host notification resumes a parked continuation once and releases its wait identity");
    destroy(f);

    f = create_memory("i32.const 64 i32.const 0 i64.const -1 memory.atomic.wait32",
                      "i32.const 0", 1);
    check(f != NULL, "load parked application fatal-signal fixture");
    if (!f) return;
    capsule = native_store_active_capsule(&f->store);
    capsule->is_application = f->driver->image_active = 1;
    check(drive(f) == EXEC_YIELD && f->error.yield_reason == EXEC_YIELD_PARK &&
          native_store_signal_process(&f->store, 1, 15) == 0 &&
          drive(f) == EXEC_ERROR_EXIT && f->error.signal == 15 &&
          capsule->initial_thread.atomic_state == NATIVE_ATOMIC_IDLE &&
          !capsule->initial_thread.atomic_memory,
          "fatal signal on parked application follows process completion and retires its wait");
    destroy(f);
}

static uint64_t realtime_now(void *context) { return ((fixture *)context)->realtime; }

static int mount_profile_image(fixture *f, int root_shared, int library_kind) {
    static const uint8_t dylink[] = {
        0, 15, 8, 'd', 'y', 'l', 'i', 'n', 'k', '.', '0', 1, 4, 16, 0, 8, 0
    };
    char root[1024], library[1024];
    snprintf(root, sizeof(root),
        "(module (import \"env\" \"memory\" (memory %s))"
        " (import \"libprobe\" \"read\" (func $read (result i32)))"
        " (func (export \"_start\") call $read drop))", root_shared ? "1 32768 shared" : "1");
    snprintf(library, sizeof(library),
        "(module (import \"env\" \"memory\" (memory %s))"
        " (import \"lifecycle\" \"ctor\" (func $ctor))"
        " (data (i32.const 96) \"new\")"
        " (func (export \"read\") (result i32) i32.const 96 i32.load)"
        " (func (export \"__wasm_call_ctors\") call $ctor))",
        library_kind ? "1 65536 shared" : "1");
    posix_path_metadata directory = {.kind = POSIX_NODE_DIRECTORY, .mode = 0755};
    if (posix_kernel_path_add(f->store.kernel, "/usr/lib/waste", &directory)) return 0;
    if (posix_kernel_path_add(f->store.kernel, "/usr/lib/waste/shared-v1", &directory)) return 0;
    for (int i = 0; i < (library_kind < 0 ? 1 : 2); i++) {
        uint8_t *bytes = NULL;
        size_t length = 0;
        char message[256] = {0};
        const char *source = i ? library : root;
        if (waste_wat_compile(source, strlen(source), &bytes, &length, message, sizeof(message))) return 0;
        if (i) {
            uint8_t *grown = realloc(bytes, length + sizeof(dylink));
            if (!grown) { free(bytes); return 0; }
            bytes = grown;
            memcpy(bytes + length, dylink, sizeof(dylink));
            length += sizeof(dylink);
        }
        posix_path_metadata metadata = {.kind = POSIX_NODE_REGULAR, .mode = i ? 0644 : 0755,
            .size = (int64_t)length};
        int status = posix_kernel_path_add_data(f->store.kernel,
            i ? "/usr/lib/waste/shared-v1/libprobe.so.wasm" : "/bin/replacement",
            &metadata, bytes, length);
        free(bytes);
        if (status) return 0;
    }
    return 1;
}

static void test_memory_profiles(void) {
    for (int variant = -1; variant <= 1; variant++) {
        fixture *f = create(main_join, "i64.const 1000 call $sleep local.get $n");
        check(f && mount_namespace_images(f, 0) && mount_profile_image(f, 1, variant),
              "mount a shared replacement beside an existing legacy provider closure");
        if (!f) return;
        check(drive(f) == EXEC_YIELD, "retain the legacy caller and peer before a profile-changing exec");
        native_process_image *image = NULL;
        exec_status status = prepare_namespace(f, &image);
        if (variant < 1) {
            check(status == (variant < 0 ? EXEC_ERROR_NOT_FOUND : EXEC_ERROR_FORMAT) && !image && !f->ctors &&
                  !f->engine->memory->is_shared && native_store_active_capsule(&f->store)->thread_count == 2,
                  "missing or incompatible shared providers reject preparation without a legacy fallback or original graph mutation");
            native_store_abort_process_exec(&f->store);
            f->now = 1000;
            check(drive(f) == EXEC_OK && f->result.i32 == 42,
                  "both legacy contexts finish normally after a rejected profile change");
        } else {
            check(status == EXEC_OK && image && image->engine->memory->is_shared &&
                  image->engine->memory->has_max && image->engine->memory->max_pages == 32768 &&
                  !f->engine->memory->is_shared && !f->ctors,
                  "shared preflight selects a bounded fresh provider while the original legacy graph remains untouched");
            if (!image) { destroy(f); continue; }
            check(native_store_commit_process_image(&f->store, image) == 0 &&
                  native_store_active_capsule(&f->store)->engine->memory->is_shared &&
                  native_store_initialize_libraries(&f->store, &f->error) == EXEC_OK && f->ctors == 1,
                  "commit publishes the shared graph and runs its constructor once");
            int child = 0;
            check(native_store_fork_process(&f->store, &child) == 0 &&
                  native_store_clone_process_graph(&f->store, 1, child) == 0 &&
                  native_store_set_active_process(&f->store, child) == 0 &&
                  native_store_active_capsule(&f->store)->engine->memory->is_shared &&
                  native_store_active_capsule(&f->store)->engine->memory->max_pages == 32768 &&
                  native_store_set_active_process(&f->store, 1) == 0,
                  "fork preserves the selected shared memory profile and maximum");
            image = NULL;
            check(mount_profile_image(f, 0, -1) && prepare_namespace(f, &image) == EXEC_OK &&
                  image && !image->engine->memory->is_shared &&
                  native_store_commit_process_image(&f->store, image) == 0,
                  "a later exec can return the parent to a complete legacy provider graph");
            char path[POSIX_PATH_NODE_NAME_MAX];
            check(native_store_resolve_library(&f->store, "libprobe", path, sizeof(path)) == 0 &&
                  !strcmp(path, "/usr/lib/libprobe.so.wasm") &&
                  native_store_set_active_process(&f->store, child) == 0 &&
                  native_store_resolve_library(&f->store, "libprobe", path, sizeof(path)) == 0 &&
                  !strcmp(path, "/usr/lib/waste/shared-v1/libprobe.so.wasm") &&
                  native_store_active_capsule(&f->store)->engine->memory->is_shared,
                  "the child's inherited shared namespace remains selected after its parent execs a legacy image");
        }
        destroy(f);
    }
}

static void test_word_waits(void) {
    static const char wait_and_join[] =
        "i32.const 41 call $spawn local.set $tid "
        "i32.const 64 i32.const 0 i32.const 0 i64.const 0 call $word_wait "
        "local.get $tid call $join i32.add";
    fixture *f = create(wait_and_join,
        "i32.const 64 i32.const 9 i32.store "
        "i32.const 64 i32.const 1 call $word_wake local.get $n i32.add");
    check(f && drive(f) == EXEC_OK && f->result.i32 == 42 && f->starts == 1,
          "production word imports compare/enqueue and wake on an unshared memory without losing the changed word");
    destroy(f);
    f = create_memory(wait_and_join,
        "i32.const 64 i32.const 1 memory.atomic.notify local.get $n i32.add", 1);
    check(f && drive(f) == EXEC_OK && f->result.i32 == 42,
          "Wasm notification selects a libc waiter on the same shared backing");
    destroy(f);
    f = create_memory(
        "i32.const 41 call $spawn local.set $tid "
        "i32.const 64 i32.const 0 i64.const -1 memory.atomic.wait32 "
        "local.get $tid call $join i32.add",
        "i32.const 64 i32.const 1 call $word_wake local.get $n i32.add", 1);
    check(f && drive(f) == EXEC_OK && f->result.i32 == 42,
          "the libc wake primitive and Wasm wait instructions share one scheduler queue");
    destroy(f);
    f = create(main_join, "i32.const 64 i32.const 0 i32.const 1 i64.const 1000 call $word_wait");
    uint64_t remaining = 0;
    check(f && drive(f) == EXEC_YIELD && native_process_driver_wait_timeout(&f->store, &remaining) && remaining == 1000,
          "an absolute monotonic word deadline reaches the ordinary timer boundary");
    if (!f) return;
    f->now = 999;
    check(drive(f) == EXEC_YIELD && native_process_driver_wait_timeout(&f->store, &remaining) && remaining == 1,
          "a premature word-wait resume preserves the original absolute deadline");
    f->now = 1000;
    check(drive(f) == EXEC_OK && f->result.i32 == 1 - POSIX_ETIMEDOUT,
          "absolute word timeout returns a negative error number through the original guest invocation");
    destroy(f);

    f = create(main_join, "i32.const 64 i32.const 0 i32.const 2 i64.const 5000 call $word_wait");
    check(f != NULL, "load absolute realtime wait fixture");
    if (!f) return;
    f->realtime = 4000;
    posix_kernel_set_realtime_clock(f->store.kernel, realtime_now, f);
    check(drive(f) == EXEC_YIELD && native_process_driver_wait_timeout(&f->store, &remaining) && remaining == 1000,
          "a realtime word deadline is converted to a relative host timer independently of monotonic epoch");
    f->now = 9000;
    f->realtime = 4800;
    check(drive(f) == EXEC_YIELD && native_process_driver_wait_timeout(&f->store, &remaining) && remaining == 200,
          "monotonic clock movement cannot expire a realtime wait");
    f->realtime = 3900;
    check(drive(f) == EXEC_YIELD && native_process_driver_wait_timeout(&f->store, &remaining) && remaining == 1100,
          "a backward realtime adjustment retains the absolute deadline instead of an obsolete translation");
    f->realtime = 5000;
    check(drive(f) == EXEC_OK && f->result.i32 == 1 - POSIX_ETIMEDOUT,
          "a realtime deadline completes at the selected clock's exact expiry");
    destroy(f);

    static const char sleep_and_join[] =
        "i32.const 41 call $spawn local.set $tid i64.const 1000 call $sleep local.get $tid call $join";
    static const char infinite_word[] =
        "i32.const 64 i32.const 0 i32.const 0 i64.const 0 call $word_wait";
    f = create(infinite_word, "i32.const 0");
    check(f != NULL, "load alarm-driven indefinite word wait");
    if (!f) return;
    uint32_t alarm_handler = 0;
    check(exec_find_export(f->engine, "word-handler", &alarm_handler, &f->error) == EXEC_OK &&
          !posix_kernel_signal_set_handler(f->store.kernel, POSIX_SIGALRM, alarm_handler) &&
          !posix_kernel_signal_set_disposition(f->store.kernel, POSIX_SIGALRM, POSIX_SIGNAL_HANDLER) &&
          posix_kernel_alarm(f->store.kernel, 1) == 0 && drive(f) == EXEC_YIELD,
          "a process alarm supplies the host deadline for an indefinite word wait");
    f->now = UINT64_C(1000000000);
    posix_kernel_alarm_poll(f->store.kernel);
    posix_thread_context *selected = posix_kernel_thread(f->store.kernel);
    check(!native_process_driver_wait_timeout(&f->store, &remaining) &&
          native_process_driver_internal_wait_ready(&f->store) &&
          native_process_driver_internal_wait_ready(&f->store) &&
          posix_kernel_thread(f->store.kernel) == selected &&
          posix_kernel_signal_pending(f->store.kernel, POSIX_SIGALRM),
          "host readiness sees an already-queued alarm after its timer is retired without claiming the signal");
    check(drive(f) == EXEC_OK && f->result.i32 == -POSIX_EINTR,
          "the original indefinite word invocation delivers the alarm and completes EINTR");
    destroy(f);
    f = create(sleep_and_join, infinite_word);
    check(f != NULL, "load caught-signal word wait fixture");
    if (!f) return;
    uint32_t handler = 0;
    check(exec_find_export(f->engine, "word-handler", &handler, &f->error) == EXEC_OK &&
          !posix_kernel_signal_set_handler(f->store.kernel, 10, handler) &&
          !posix_kernel_signal_set_disposition(f->store.kernel, 10, POSIX_SIGNAL_HANDLER),
          "register a real guest signal handler for an interruptible word wait");
    f->store.kernel->signal_action_flags[10] = POSIX_SA_RESTART;
    check(drive(f) == EXEC_YIELD && f->starts == 1 &&
          !posix_kernel_signal_raise(f->store.kernel, 10) && drive(f) == EXEC_YIELD,
          "an unblocked caught signal schedules the word waiter while its parent timer stays blocked");
    uint8_t delivered[4] = {0};
    native_thread_execution *worker = native_process_capsule_find_thread(native_store_active_capsule(&f->store), 2);
    check(exec_memory_read(f->engine->memory, 96, delivered, sizeof(delivered), &f->error) == EXEC_OK &&
          load_le(delivered, 0, 4) == 1 && worker->state == NATIVE_PROCESS_EXITED &&
          worker->return_value.i32 == -POSIX_EINTR && worker->atomic_state == NATIVE_ATOMIC_IDLE &&
          !posix_kernel_signal_pending(f->store.kernel, 10),
          "signal delivery precedes EINTR and SA_RESTART does not silently register the word wait again");
    f->now = 1000;
    check(drive(f) == EXEC_OK && f->result.i32 == -POSIX_EINTR,
          "the surviving parent joins the interrupted worker normally");
    destroy(f);

    f = create(sleep_and_join, infinite_word);
    check(f && drive(f) == EXEC_YIELD, "retain a libc word waiter before mapping reuse");
    if (!f) return;
    int32_t woke = -1;
    check(exec_memory_unmap_pages(f->engine->memory, 0, 1, &f->error) == EXEC_OK &&
          exec_memory_map_pages(f->engine->memory, 0, 1,
              EXEC_MEMORY_PROT_READ | EXEC_MEMORY_PROT_WRITE, 0, &f->error) == EXEC_OK &&
          native_store_wake_word(&f->store, f->engine->memory, 64, UINT32_MAX, &woke, &f->error) == EXEC_OK && !woke &&
          drive(f) == EXEC_YIELD,
          "a remapped word cannot wake an invalidated older libc wait");
    f->now = 1000;
    check(drive(f) == EXEC_OK && f->result.i32 == -POSIX_EFAULT,
          "mapping destruction completes the libc wait with EFAULT without killing its peer");
    destroy(f);

    f = create(main_join, "i32.const 64 i32.const 0 i32.const 1 i64.const 1000 call $word_wait");
    check(f && drive(f) == EXEC_YIELD, "retain a finite word wait before clock withdrawal");
    if (!f) return;
    posix_kernel_set_clock(f->store.kernel, NULL, NULL);
    check(drive(f) == EXEC_OK && f->result.i32 == 1 - POSIX_ENOSYS,
          "clock capability withdrawal completes a pending libc wait explicitly instead of hanging");
    destroy(f);

    f = create_memory("i32.const 0", "local.get $n", 1);
    check(f != NULL, "load nested synchronous wait fixture");
    if (!f) return;
    uint32_t outcome = 99, notified = 0;
    native_thread_execution *self = &native_store_active_capsule(&f->store)->initial_thread;
    check(native_store_atomic_wait(&f->store, f->engine, f->engine->memory,
              64, 0, 4, 1000, &outcome, &f->error) == EXEC_YIELD &&
          native_store_atomic_notify(&f->store, f->engine->memory, 64, 1, &notified, &f->error) == EXEC_OK && notified == 1,
          "commit a notification before entering a synchronous callback on the same thread");
    f->store.execution_control.synchronous_callbacks = 1;
    check(native_store_atomic_wait(&f->store, f->engine, f->engine->memory,
              64, 0, 4, 0, &outcome, &f->error) == EXEC_OK && outcome == 2 &&
          self->atomic_state == NATIVE_ATOMIC_NOTIFIED &&
          native_store_atomic_wait(&f->store, f->engine, f->engine->memory,
              64, 0, 4, -1, &outcome, &f->error) == EXEC_ERROR_UNSUPPORTED &&
          self->atomic_state == NATIVE_ATOMIC_NOTIFIED,
          "a new synchronous atomic invocation neither consumes nor replaces the suspended invocation's completion");
    f->store.execution_control.synchronous_callbacks = 0;
    check(native_store_atomic_wait(&f->store, f->engine, f->engine->memory,
              64, 0, 4, 1000, &outcome, &f->error) == EXEC_OK && outcome == 0 &&
          self->atomic_state == NATIVE_ATOMIC_IDLE,
          "the original atomic continuation still consumes its one committed notification");
    destroy(f);
}

static waste_exec_engine *compiled_tls_engine(fixture *f, const uint8_t *bytes,
        size_t size, exec_global *memory_base, exec_global *table_base) {
    exec_host_import sleep = {.module = "lifecycle", .name = "sleep", .function = host_sleep, .host_data = f};
    exec_global_import globals[] = {{"env", "__stack_pointer", f->engine->globals[0]},
        {"env", "__memory_base", memory_base}, {"env", "__table_base", table_base}};
    exec_memory_import memory = {"env", "memory", f->engine->memory};
    exec_imports imports = {.functions = &sleep, .function_count = 1,
        .globals = globals, .global_count = 3, .memories = &memory, .memory_count = 1,
        .execution_control = &f->store.execution_control};
    waste_exec_engine *engine = NULL;
    if (exec_load_with_imports(bytes, size, &imports, &engine, &f->error) != EXEC_OK ||
        !native_store_add(&f->store, engine, NULL, NULL)) {
        exec_free(engine);
        return NULL;
    }
    return engine;
}

/* These assertions concern private evaluator/module ownership: the compiler
 * emits the C frames, TLS accesses and sleep continuations being exchanged. */
static void test_compiled_tls_contexts(void) {
    fixture *f = create_tls_memory("i32.const 0", "local.get $n", 1,
        "local.get $base global.set $tls local.get $base i32.const 17 i32.store", 4);
    check(f != NULL, "create shared process memory for actual C/C++ TLS contexts");
    if (!f) return;
    exec_global bases[3] = {
        {.value = {.type = WASM_VALTYPE_I32, .i32 = 16384}},
        {.value = {.type = WASM_VALTYPE_I32, .i32 = 24576}},
        {.value = {.type = WASM_VALTYPE_I32}}
    };
    waste_exec_engine *engines[2] = {
        compiled_tls_engine(f, tls_context_c, sizeof(tls_context_c), &bases[0], &bases[2]),
        compiled_tls_engine(f, tls_context_cxx, sizeof(tls_context_cxx), &bases[1], &bases[2])
    };
    check(engines[0] && engines[1], "load actual compiled C and C++ modules over the shared process graph");
    if (!engines[0] || !engines[1]) { destroy(f); return; }
    uint32_t work[2], calls[2], init[2];
    exec_global *tls[2] = {0};
    wasm_value arg = {.type = WASM_VALTYPE_I32}, result = {0};
    int count = 0;
    for (unsigned i = 0; i < 2; i++) {
        exec_global *size = NULL, *alignment = NULL;
        int valid = exec_find_export(engines[i], "java_tls_work", &work[i], &f->error) == EXEC_OK &&
            exec_find_export(engines[i], "java_tls_calls", &calls[i], &f->error) == EXEC_OK &&
            exec_find_export(engines[i], "__wasm_init_tls", &init[i], &f->error) == EXEC_OK &&
            exec_find_export_global(engines[i], "__tls_base", &tls[i], &f->error) == EXEC_OK &&
            exec_find_export_global(engines[i], "__tls_size", &size, &f->error) == EXEC_OK &&
            exec_find_export_global(engines[i], "__tls_align", &alignment, &f->error) == EXEC_OK &&
            tls[i]->mutable_ && !size->mutable_ && !alignment->mutable_ &&
            (uint32_t)size->value.i32 > 0 && (uint32_t)size->value.i32 <= 256 &&
            alignment->value.i32 == 64 && engines[i]->memory == f->engine->memory;
        check(valid, "discover the compiler's actual TLS ABI without sharing unrelated module globals");
        if (!valid) { destroy(f); return; }
        arg.i32 = 8192 + (int)i * 256;
        check(exec_invoke(engines[i], init[i], &arg, 1, &result, &count, &f->error) == EXEC_OK,
              "initialize the current thread's own copy at an idle setup boundary");
    }
    uint64_t tid = 999;
    arg.i32 = 11;
    native_process_capsule *capsule = native_store_active_capsule(&f->store);
    check(native_store_create_thread_auto(&f->store, f->worker, &arg, 1, EXEC_PAGE_SIZE,
              EXEC_PAGE_SIZE, &tid) == NATIVE_THREAD_CREATE_PENDING && tid == 999 &&
          capsule->initial_thread.create_pending && tls[0]->value.i32 == 8192 && tls[1]->value.i32 == 8448,
          "automatic metadata discovery prepares C/C++ templates without mutating the caller or publishing a handle");
    uint64_t candidate = capsule->initial_thread.creating_tid;
    if (!candidate) { destroy(f); return; }
    check(native_store_select_thread(&f->store, candidate) == 0 &&
          native_store_step_thread_tls(&f->store, &f->error) == EXEC_OK &&
          native_store_finish_thread_tls(&f->store, EXEC_OK) > 0 &&
          native_store_select_thread(&f->store, 1) == 0 &&
          native_store_create_thread_auto(&f->store, f->worker, &arg, 1, EXEC_PAGE_SIZE,
              EXEC_PAGE_SIZE, &tid) == 0 && tid == candidate && tls[0] != tls[1],
          "engine executes the actual linker initializers and publishes only the completed C/C++ context");
    native_thread_storage *storage = native_process_capsule_find_thread(capsule, tid)->storage;
    uint32_t bases_b[] = {storage->tls[1].base, storage->tls[2].base};
    for (unsigned i = 0; i < 2; i++) {
        arg.i32 = 7 + (int)i * 10;
        check(exec_invoke(engines[i], work[i], &arg, 1, &result, &count, &f->error) == EXEC_YIELD,
              "real compiled C stack and TLS accesses suspend in both initial-thread modules");
    }
    check(native_store_select_thread(&f->store, tid) == 0 && (uint32_t)tls[0]->value.i32 == bases_b[0] &&
          (uint32_t)tls[1]->value.i32 == bases_b[1],
          "restore the candidate's distinct native TLS bases before compiled code runs");
    for (unsigned i = 0; i < 2; i++) {
        arg.i32 = 11 + (int)i * 10;
        check(exec_invoke(engines[i], work[i], &arg, 1, &result, &count, &f->error) == EXEC_YIELD,
              "compiled sibling calls retain separate locals, C stack and TLS bytes");
    }
    f->now = 1000;
    check(native_store_select_thread(&f->store, 1) == 0 && tls[0]->value.i32 == 8192 &&
          tls[1]->value.i32 == 8448,
          "switch back to both initial native TLS copies after the sibling mutates its own");
    for (int i = 1; i >= 0; i--) {
        arg.i32 = 7 + i * 10;
        check(exec_invoke(engines[i], work[i], &arg, 1, &result, &count, &f->error) == EXEC_OK &&
              result.i32 == 48 + i * 40,
              "the compiler's first-thread frame and TLS sum survive both module/thread switches");
    }
    check(native_store_select_thread(&f->store, tid) == 0,
          "resume the compiled sibling after both initial provider frames finish");
    for (int i = 1; i >= 0; i--) {
        arg.i32 = 11 + i * 10;
        check(exec_invoke(engines[i], work[i], &arg, 1, &result, &count, &f->error) == EXEC_OK &&
              result.i32 == 64 + i * 40 &&
              exec_invoke(engines[i], calls[i], NULL, 0, &result, &count, &f->error) == EXEC_OK &&
              result.i32 == 2,
              "each compiled module shares its ordinary counter while retaining thread-local storage");
    }
    check(native_store_finish_thread(&f->store, &result) == 1 &&
          native_store_select_thread(&f->store, 1) == 0 &&
          native_store_join_thread(&f->store, tid, &result) == 0 &&
          tls[0]->value.i32 == 8192 && tls[1]->value.i32 == 8448,
          "compiled provider states retire without changing the surviving thread's TLS");
    destroy(f);
}

static void test_thread_checkpoint_boundary(void) {
    fixture *f = create(main_join, worker_wait);
    check(f != NULL, "create a non-atomic multi-thread checkpoint boundary fixture");
    if (!f) return;
    native_store_checkpoint snapshot;
    native_store_checkpoint_init(&snapshot);
    check(native_store_checkpoint_capture(&f->store, &snapshot, &f->error) == EXEC_OK && snapshot.impl,
          "retain a valid single-context checkpoint before creating peers");
    void *original = snapshot.impl;
    check(drive(f) == EXEC_YIELD &&
          native_store_checkpoint_capture(&f->store, &snapshot, &f->error) == EXEC_ERROR_UNSUPPORTED &&
          snapshot.impl == original &&
          native_store_checkpoint_restore(&snapshot, &f->error) == EXEC_ERROR_UNSUPPORTED &&
          native_store_active_capsule(&f->store)->selected_tid == 2 &&
          f->engine->globals[1]->value.i32 == 256 && posix_kernel_wait_active(f->store.kernel),
          "unsupported multi-context snapshots preserve the original checkpoint, active TLS and dormant join");
    f->now = 1000;
    check(drive(f) == EXEC_OK && f->result.i32 == 183,
          "both original continuations complete after rejected checkpoint operations");
    native_store_checkpoint_destroy(&snapshot);
    destroy(f);
}

static void test_module_tls_contexts(void) {
    fixture *f = create("i32.const 0", "local.get $n");
    check(f != NULL, "create independent module TLS context fixture");
    if (!f) return;
    waste_exec_engine *provider = thread_tls_engine(f, 0);
    check(provider != NULL, "load provider with a distinct TLS base and an aliased C stack");
    if (!provider) { destroy(f); return; }
    native_process_capsule *capsule = native_store_active_capsule(&f->store);
    wasm_value arg = {.type = WASM_VALTYPE_I32, .i32 = 7}, result = {0};
    uint64_t tid = 999;
    uint64_t next = f->store.kernel->next_tid;
    check(native_store_create_thread(&f->store, f->worker, &arg, 1, 8192, 256, &tid) == -POSIX_ENOSYS &&
          tid == 999 && !capsule->initial_thread.module_count && f->store.kernel->next_tid == next,
          "single-base admission rejects independent templates without consuming an ID or retaining enrollment");
    native_thread_tls_binding bindings[] = {{f->engine, 512}, {provider, 1536}};
    check(native_store_create_thread_with_tls(&f->store, f->worker, &arg, 1, 8192, NULL, 1, &tid) == -POSIX_EINVAL &&
          native_store_create_thread_with_tls(&f->store, f->worker, &arg, 1, 8192, bindings, 1, &tid) == -POSIX_EINVAL &&
          tid == 999 && !capsule->initial_thread.module_count && f->store.kernel->next_tid == next,
          "incomplete prepared contexts fail before any thread identity is published");
    bindings[1].engine = f->engine;
    check(native_store_create_thread_with_tls(&f->store, f->worker, &arg, 1, 8192, bindings, 2, &tid) == -POSIX_EINVAL &&
          !capsule->initial_thread.module_count && tid == 999,
          "duplicate TLS-global bindings cannot substitute for a missing module");
    bindings[1].engine = provider;
    waste_exec_engine *non_tls = late_engine();
    check(non_tls != NULL, "prepare a foreign engine without TLS for binding rejection");
    if (non_tls) {
        bindings[1].engine = non_tls;
        check(native_store_create_thread_with_tls(&f->store, f->worker, &arg, 1, 8192, bindings, 2, &tid) == -POSIX_EINVAL &&
              tid == 999 && !capsule->initial_thread.module_count && f->store.kernel->next_tid == next,
              "a foreign engine cannot name another module's prepared TLS storage");
        int added = native_store_add(&f->store, non_tls, NULL, NULL);
        check(added, "enroll a memory-neutral provider in the process namespace");
        if (added)
            check(native_store_create_thread_with_tls(&f->store, f->worker, &arg, 1, 8192, bindings, 2, &tid) == -POSIX_EINVAL &&
                  tid == 999 && !capsule->initial_thread.module_count && f->store.kernel->next_tid == next,
                  "a registered non-TLS engine cannot substitute for an independent TLS template");
        else exec_free(non_tls);
        bindings[1].engine = provider;
    }
    check(native_store_create_thread_with_tls(&f->store, f->worker, &arg, 1, 8192, bindings, 2, &tid) == 0 &&
          tid == next && capsule->thread_count == 2 &&
          f->engine->globals[1]->value.i32 == 128 && provider->globals[1]->value.i32 == 1024,
          "prepared multi-module admission preserves the live caller's TLS values");
    uint32_t work = 0;
    int count = 0;
    check(exec_find_export(provider, "work", &work, &f->error) == EXEC_OK &&
          exec_invoke(provider, work, &arg, 1, &result, &count, &f->error) == EXEC_YIELD,
          "initial provider activation suspends with its own TLS and C-stack bytes");
    f->engine->globals[1]->value.i32 = 192;
    check(native_store_select_thread(&f->store, tid) == 0 &&
          f->engine->globals[1]->value.i32 == 512 && provider->globals[1]->value.i32 == 1536,
          "selection restores every module-local base instead of overwriting them with one value");
    arg.i32 = 11;
    check(exec_invoke(provider, work, &arg, 1, &result, &count, &f->error) == EXEC_YIELD,
          "second thread retains a separate provider activation and TLS word");
    uint32_t before_alias = capsule->initial_thread.module_count;
    waste_exec_engine *alias = thread_tls_engine(f, 1);
    check(alias && capsule->initial_thread.module_count == before_alias + 1 &&
          capsule->initial_thread.next->module_count == before_alias + 1,
          "a newly enrolled provider may alias already prepared TLS in every thread");
    if (alias) {
        native_thread_tls_binding alias_bindings[] = {{alias, 768}, {provider, 2048}};
        uint64_t third = 0;
        check(native_store_create_thread_with_tls(&f->store, f->worker, &arg, 1, 16384,
                  alias_bindings, 2, &third) == 0 &&
              native_store_select_thread(&f->store, third) == 0 &&
              f->engine->globals[1]->value.i32 == 768 && provider->globals[1]->value.i32 == 2048 &&
              native_store_select_thread(&f->store, tid) == 0 &&
              native_store_remove_thread(&f->store, third) == 0 &&
              f->engine->globals[1]->value.i32 == 512 && provider->globals[1]->value.i32 == 1536,
              "one binding named through an importing engine initializes every explicit alias consistently");
        native_thread_tls_binding duplicate[] = {{f->engine, 768}, {alias, 768}, {provider, 2048}};
        uint64_t rejected = 999, next_id = f->store.kernel->next_tid;
        check(native_store_create_thread_with_tls(&f->store, f->worker, &arg, 1, 16384,
                  duplicate, 3, &rejected) == -POSIX_EINVAL && rejected == 999 &&
              f->store.kernel->next_tid == next_id && capsule->thread_count == 2,
              "naming both sides of one TLS alias is rejected without consuming an identity");
    }
    uint32_t modules = capsule->initial_thread.module_count;
    check(!thread_tls_engine(f, 0) && capsule->initial_thread.module_count == modules &&
          capsule->initial_thread.next->module_count == modules,
          "new independent TLS is rejected after threads exist until storage for all contexts can be prepared");
    f->now = 1000;
    arg.i32 = 7;
    check(native_store_select_thread(&f->store, 1) == 0 &&
          f->engine->globals[1]->value.i32 == 192 && provider->globals[1]->value.i32 == 1024 &&
          exec_invoke(provider, work, &arg, 1, &result, &count, &f->error) == EXEC_OK &&
          count == 1 && result.i32 == 24 && provider->globals[2]->value.i32 == 1,
          "resumption preserves changed root TLS, private provider TLS and shared ordinary state");
    arg.i32 = 11;
    check(native_store_select_thread(&f->store, tid) == 0 &&
          f->engine->globals[1]->value.i32 == 512 && provider->globals[1]->value.i32 == 1536 &&
          exec_invoke(provider, work, &arg, 1, &result, &count, &f->error) == EXEC_OK &&
          result.i32 == 32 && provider->globals[2]->value.i32 == 2,
          "both provider continuations complete with isolated storage and one process-global counter");
    native_thread_execution *caller = native_process_capsule_thread(capsule);
    check(caller && caller->tid == tid && caller != &capsule->initial_thread &&
          capsule->initial_thread.cancel_enabled && !capsule->initial_thread.cancel_pending,
          "fork cancellation context comes from the selected worker rather than the initial peer");
    caller->cancel_enabled = 0;
    caller->cancel_pending = caller->cancel_waiting = 1;
    int child = 0;
    check(native_store_fork_process(&f->store, &child) == 0 &&
          native_store_clone_process_graph(&f->store, 1, child) == 0,
          "fork clones the selected thread's live module TLS globals with its process graph");
    if (child) {
        check(native_store_set_active_process(&f->store, child) == 0,
              "select the child without retaining its parent's dormant thread records");
        native_process_capsule *forked = native_store_active_capsule(&f->store);
        check(!forked->initial_thread.cancel_enabled && forked->initial_thread.cancel_pending &&
              forked->initial_thread.cancel_waiting && !forked->initial_thread.atomic_state &&
              !forked->initial_thread.atomic_memory && !forked->initial_thread.join_target &&
              !forked->initial_thread.wait_pid,
              "child inherits logical cancellation state without borrowing kernel wait records");
        forked->initial_thread.cancel_pending = forked->initial_thread.cancel_waiting = 0;
        forked->initial_thread.cancel_enabled = 1;
        check(!caller->cancel_enabled && caller->cancel_pending && caller->cancel_waiting,
              "retiring a child's cancellation interests leaves its parent's request intact");
        waste_exec_engine *child_provider = native_store_process_engine(&f->store, provider);
        exec_global *child_tls = NULL;
        check(child_provider && child_provider != provider &&
              exec_find_export_global(child_provider, "__tls_base", &child_tls, &f->error) == EXEC_OK &&
              forked->initial_thread.tid == tid && forked->thread_count == 1 &&
              forked->engine->globals[1]->value.i32 == 512 && child_tls->value.i32 == 1536 &&
              child_tls != provider->globals[1],
              "the child retains independent defining TLS globals for every module");
        native_thread_tls_binding child_bindings[] = {{forked->engine, 2560}, {child_provider, 3072}};
        uint64_t child_tid = 0;
        check(child_provider && native_store_create_thread_with_tls(&f->store, f->worker, &arg, 1,
                  16384, child_bindings, 2, &child_tid) == 0 &&
              native_store_select_thread(&f->store, child_tid) == 0 &&
              forked->engine->globals[1]->value.i32 == 2560 && child_tls->value.i32 == 3072 &&
              f->engine->globals[1]->value.i32 == 512 && provider->globals[1]->value.i32 == 1536,
              "child admission restores only cloned TLS objects and preserves the parent's graph");
        check(native_store_select_thread(&f->store, tid) == 0 &&
              native_store_remove_thread(&f->store, child_tid) == 0 &&
              forked->engine->globals[1]->value.i32 == 512 && child_tls->value.i32 == 1536 &&
              native_store_exit_process(&f->store, 0) == 0 &&
              native_store_set_active_process(&f->store, 1) == 0,
              "child teardown restores its caller context and leaves the parent selected as before fork");
        int status = -1;
        check(native_store_wait_process(&f->store, child, 0, &status) == child && status == 0,
              "multi-module TLS fork resources are reaped through the ordinary process lifecycle");
    }
    caller->cancel_pending = caller->cancel_waiting = 0;
    caller->cancel_enabled = 1;
    check(native_store_finish_thread(&f->store, &result) == 1 &&
          native_store_select_thread(&f->store, 1) == 0 &&
          native_store_join_thread(&f->store, tid, &result) == 0 && result.i32 == 32 &&
          !capsule->initial_thread.module_count && f->engine->globals[1]->value.i32 == 192,
          "join retires all per-module contexts while preserving the surviving live globals");
    destroy(f);
}

static void test_owned_thread_storage(void) {
    fixture *f = create("i32.const 0", "global.get $tls i32.load");
    check(f != NULL, "create guarded stack/TLS arena ownership fixture");
    if (!f) return;
    waste_resource_budget budget = {.memory_limit = 32, .thread_limit = 8, .process_limit = NATIVE_PROCESS_MAX};
    f->store.execution_control.resources = &budget;
    native_process_capsule *capsule = native_store_active_capsule(&f->store);
    exec_memory *memory = f->engine->memory;
    uint64_t linear = memory->linear_pages;
    memory->resources = &budget;
    native_thread_tls_layout layout = {4, 64};
    native_thread_storage *storage = (void *)(uintptr_t)1;
    uint64_t stack_cur = 0, stack_max = 0;
    check(!posix_kernel_getrlimit(f->store.kernel, WASTE_RLIMIT_STACK, &stack_cur, &stack_max) &&
          stack_cur == UINT64_MAX && stack_max == UINT64_MAX &&
          !posix_kernel_setrlimit(f->store.kernel, WASTE_RLIMIT_STACK,
                                  EXEC_PAGE_SIZE - 1, UINT64_MAX) &&
          native_store_prepare_thread_storage(&f->store, EXEC_PAGE_SIZE, 1,
                                              &layout, 1, &storage) == -POSIX_EAGAIN &&
          storage == (void *)(uintptr_t)1 && !capsule->thread_storage && !budget.memory_pages &&
          !posix_kernel_setrlimit(f->store.kernel, WASTE_RLIMIT_STACK, UINT64_MAX, UINT64_MAX),
          "RLIMIT_STACK defaults to infinity and rejects oversized guest stacks before allocation");
    check(native_store_prepare_thread_storage(&f->store, 0, 1, &layout, 1, &storage) == -POSIX_EINVAL &&
          storage == (void *)(uintptr_t)1 && !capsule->thread_storage,
          "invalid stack size leaves output ownership and the process layout intact");
    layout.alignment = 3;
    check(native_store_prepare_thread_storage(&f->store, 16384, 1, &layout, 1, &storage) == -POSIX_EINVAL &&
          !budget.memory_pages && memory->linear_pages == linear,
          "non-power-of-two TLS alignment fails without committing or charging backing");
    layout.alignment = 64;
    storage = NULL;
    native_store_checkpoint snapshot;
    native_store_checkpoint_init(&snapshot);
    check(native_store_checkpoint_capture(&f->store, &snapshot, &f->error) == EXEC_OK,
          "capture the pre-arena address space before testing unsupported restore boundaries");
    void *saved = snapshot.impl;
    check(native_store_prepare_thread_storage(&f->store, 16384, 1, &layout, 1, &storage) == 0 && storage &&
          storage->stack_high - storage->stack_low == EXEC_PAGE_SIZE && storage->guard_pages == 1 &&
          storage->tls[0].base % 64 == 0 && storage->tls[0].base >= storage->stack_high &&
          memory->linear_pages == linear && budget.memory_pages == 2 && !storage->owner_tid,
          "publish a rounded guarded C stack and aligned TLS with exact backing charges and unchanged memory.size");
    if (!storage) { native_store_checkpoint_destroy(&snapshot); destroy(f); return; }
    check(native_store_checkpoint_capture(&f->store, &snapshot, &f->error) == EXEC_ERROR_UNSUPPORTED &&
          snapshot.impl == saved && native_store_checkpoint_restore(&snapshot, &f->error) == EXEC_ERROR_UNSUPPORTED,
          "snapshots cannot discard live arena ownership or replace an older valid snapshot");
    native_store_checkpoint_destroy(&snapshot);
    native_thread_storage *peer_storage = NULL;
    check(native_store_prepare_thread_storage(&f->store, 16384, 1, &layout, 1, &peer_storage) == 0 && peer_storage &&
          peer_storage->first_page + peer_storage->page_count <= storage->first_page &&
          exec_memory_page_is_mapped(memory, peer_storage->first_page) &&
          exec_memory_page_is_mapped(memory, storage->first_page) && budget.memory_pages == 4 &&
          native_store_release_thread_storage(&f->store, peer_storage) == 0 && budget.memory_pages == 2,
          "multiple top-down arenas preserve ordered VMAs, nonoverlap and independent backing ownership");
    uint32_t value = 99;
    uint64_t guard = storage->first_page * EXEC_PAGE_SIZE;
    check(exec_memory_read(memory, guard, &value, sizeof(value), &f->error) == EXEC_ERROR_TRAP &&
          f->error.signal == POSIX_SIGSEGV && f->error.memory_fault == EXEC_MEMORY_FAULT_STACK &&
          f->error.memory_fault_address == guard && memory->page_data[storage->first_page] == NULL,
          "guard access returns an explicit guest stack fault without native signal recovery or backing allocation");
    check(native_process_capsule_munmap_range(capsule, storage->stack_low, EXEC_PAGE_SIZE) == -POSIX_EINVAL &&
          native_process_capsule_mprotect_range(capsule, guard, EXEC_PAGE_SIZE, EXEC_MEMORY_PROT_READ) == -POSIX_EINVAL &&
          native_process_capsule_mprotect_range(capsule, storage->stack_low, EXEC_PAGE_SIZE, EXEC_MEMORY_PROT_READ) == 0 &&
          native_process_capsule_mprotect_range(capsule, storage->stack_low, EXEC_PAGE_SIZE,
              EXEC_MEMORY_PROT_READ | EXEC_MEMORY_PROT_WRITE) == 0,
          "owned arenas reject unmap and guard removal while data-page protection remains supported");
    native_thread_tls_binding binding = {f->engine, storage->tls[0].base};
    wasm_value arg = {.type = WASM_VALTYPE_I32, .i32 = 41}, result = {0};
    uint64_t tid = 0;
    check(native_store_create_thread_with_storage(&f->store, f->worker, &arg, 1, storage, &binding, 1, &tid) == 0 &&
          storage->owner_tid == tid && native_store_release_thread_storage(&f->store, storage) == -POSIX_EBUSY,
          "creation transfers an arena once and prevents release while a thread owns its storage");
    if (tid) {
        int count = 0;
        uint64_t duplicate = 999;
        check(native_store_create_thread_with_storage(&f->store, f->worker, &arg, 1, storage,
                  &binding, 1, &duplicate) == -POSIX_EINVAL && duplicate == 999,
              "one arena cannot be attached to two thread identities");
        check(native_store_select_thread(&f->store, tid) == 0 &&
              exec_invoke(f->engine, f->worker, &arg, 1, &result, &count, &f->error) == EXEC_OK &&
              result.i32 == 41, "run a worker on its engine-owned stack and TLS");
        int child = 0;
        check(native_store_fork_process(&f->store, &child) == 0 &&
              native_store_clone_process_graph(&f->store, 1, child) == 0 &&
              native_store_set_active_process(&f->store, child) == 0,
              "fork an owned-stack caller and rebind the child's memory graph");
        if (child) {
            native_process_capsule *forked = native_store_active_capsule(&f->store);
            native_thread_storage *copy = forked->initial_thread.storage;
            value = 99;
            uint32_t parent_value = 0;
            check(copy && copy != storage && copy->owner_tid == tid &&
                  copy->stack_low == storage->stack_low && copy->tls[0].base == binding.base &&
                  exec_memory_write(forked->engine->memory, binding.base, &value, 4, &f->error) == EXEC_OK &&
                  exec_memory_read(memory, binding.base, &parent_value, 4, &f->error) == EXEC_OK && parent_value == 41 &&
                  native_store_check_stack(&f->store, forked->engine, copy->stack_low - 16, &f->error) == EXEC_ERROR_TRAP,
                  "child storage metadata is private, backing uses COW and stack limits still apply");
            check(native_store_exit_process(&f->store, 0) == 0 &&
                  native_store_set_active_process(&f->store, 1) == 0,
                  "retire the child without changing the parent's arena owner");
            int status = -1;
            check(native_store_wait_process(&f->store, child, 0, &status) == child && !status &&
                  budget.memory_pages == 2 && storage->owner_tid == tid,
                  "child reaping releases only its COW backing and cloned arena metadata");
        }
        check(native_store_finish_thread(&f->store, &result) == 1 &&
              native_store_select_thread(&f->store, 1) == 0 &&
              native_store_join_thread(&f->store, tid, &result) == 0 &&
              !capsule->thread_storage && !budget.memory_pages &&
              !exec_memory_page_is_mapped(memory, guard / EXEC_PAGE_SIZE),
              "join releases backing and all split VMAs only after compiled evaluator ownership has left the stack");
    }
    layout = (native_thread_tls_layout){8, 131072};
    storage = NULL;
    check(native_store_prepare_thread_storage(&f->store, 16384, 0, &layout, 1, &storage) == 0 && storage &&
          !storage->guard_pages && storage->tls[0].base % 131072 == 0 &&
          (uint64_t)storage->tls[0].base + 8 <= (storage->first_page + storage->page_count) * EXEC_PAGE_SIZE &&
          native_store_release_thread_storage(&f->store, storage) == 0 && !budget.memory_pages,
          "zero-sized guards and alignments larger than a guest page remain bounded and releasable");
    budget.memory_limit = 1;
    storage = NULL;
    check(native_store_prepare_thread_storage(&f->store, 16384, 1, &layout, 1, &storage) == -POSIX_ENOMEM &&
          !storage && !capsule->thread_storage && !budget.memory_pages && budget.exhausted == WASTE_RESOURCE_MEMORY,
          "backing quota rejection occurs before an oversized arena can allocate or publish metadata");
    destroy(f);
    check(!budget.memory_pages && !budget.thread_records,
          "session teardown releases every arena backing and retained thread charge");

    f = create("i32.const 0", "global.get $sp i32.const 131072 i32.sub global.set $sp i32.const 0");
    check(f != NULL, "create compiler stack-pointer overflow fixture");
    if (!f) return;
    layout = (native_thread_tls_layout){4, 4};
    storage = NULL;
    check(native_store_prepare_thread_storage(&f->store, 16384, EXEC_PAGE_SIZE, &layout, 1, &storage) == 0 && storage,
          "prepare bounded storage for a stack decrement that skips the guard page");
    if (storage) {
        uint32_t top = storage->stack_high;
        binding = (native_thread_tls_binding){f->engine, storage->tls[0].base};
        tid = 0;
        int count = 0;
        check(native_store_create_thread_with_storage(&f->store, f->worker, &arg, 1, storage, &binding, 1, &tid) == 0 &&
              native_store_select_thread(&f->store, tid) == 0 &&
              exec_invoke(f->engine, f->worker, &arg, 1, &result, &count, &f->error) == EXEC_ERROR_TRAP &&
              f->error.memory_fault == EXEC_MEMORY_FAULT_STACK && f->error.signal == POSIX_SIGSEGV &&
              (uint32_t)f->engine->globals[0]->value.i32 == top - 16,
              "global.set rejects an out-of-bounds C stack pointer before publication, even if it skips the guard");
    }
    destroy(f);
}

static void test_storage_transitions(void) {
    for (unsigned mode = 0; mode < 3; mode++) {
        fixture *f = create("i32.const 0", mode == 2 ? "i64.const 1000 call $sleep local.get $n" : "local.get $n");
        check(f != NULL, "create owned-storage detach/exec/fatal transition fixture");
        if (!f) continue;
        waste_resource_budget budget = {.memory_limit = 64, .thread_limit = 4, .process_limit = NATIVE_PROCESS_MAX};
        f->store.execution_control.resources = &budget;
        native_thread_tls_layout layout = {4, 4};
        native_thread_storage *storage = NULL;
        check(native_store_prepare_thread_storage(&f->store, 16384, EXEC_PAGE_SIZE, &layout, 1, &storage) == 0 && storage,
              "prepare an engine-owned arena for lifecycle transition");
        if (!storage) { destroy(f); continue; }
        uint64_t first = storage->first_page;
        exec_memory *old_memory = f->engine->memory;
        native_thread_tls_binding binding = {f->engine, storage->tls[0].base};
        wasm_value arg = {.type = WASM_VALTYPE_I32, .i32 = 41}, result = {0};
        uint64_t tid = 0;
        check(native_store_create_thread_with_storage(&f->store, f->worker, &arg, 1, storage, &binding, 1, &tid) == 0 &&
              native_store_select_thread(&f->store, tid) == 0, "select the owned-stack transition caller");
        if (mode == 0) {
            int count = 0;
            check(native_store_detach_thread(&f->store, tid) == 0 &&
                  exec_invoke(f->engine, f->worker, &arg, 1, &result, &count, &f->error) == EXEC_OK &&
                  native_store_finish_thread(&f->store, &result) == 1 &&
                  native_store_release_thread_storage(&f->store, storage) == -POSIX_EBUSY &&
                  budget.memory_pages == 2,
                  "detached exit keeps the selected stack until control selects another context");
            check(native_store_select_thread(&f->store, 1) == 0,
                  "leave the detached caller's evaluator and C stack before reaping");
            native_store_reap_detached_threads(&f->store);
            check(!native_store_active_capsule(&f->store)->thread_storage && !budget.memory_pages &&
                  !exec_memory_page_is_mapped(old_memory, first),
                  "detached reaping releases arena metadata, mappings and backing once");
        } else if (mode == 1) {
            check(register_replacement(f), "register an isolated replacement before exec with owned storage");
            native_process_image *image = prepare_replacement(f);
            check(image != NULL, "prepare replacement without mutating the old arena");
            if (image) {
                int committed = native_store_commit_process_image(&f->store, image);
                check(!committed && !native_store_active_capsule(&f->store)->thread_storage &&
                      !native_store_active_capsule(&f->store)->initial_thread.storage &&
                      native_store_active_capsule(&f->store)->initial_thread.tid == tid &&
                      !exec_memory_page_is_mapped(old_memory, first),
                      "exec retires every old arena after evaluator teardown and before publishing replacement storage");
                if (committed) native_process_image_release(image);
            }
        } else {
            int count = 0;
            check(exec_invoke(f->engine, f->worker, &arg, 1, &result, &count, &f->error) == EXEC_YIELD &&
                  native_store_signal_process(&f->store, 1, 15) == 0 && budget.memory_pages == 2,
                  "fatal process teardown does not free a stack while its suspended evaluator is retained");
        }
        destroy(f);
        check(!budget.memory_pages && !budget.thread_records,
              "final lifecycle teardown releases all arena pages and thread charges");
    }
}

static void test_storage_wait_identity(void) {
    fixture *f = create("i32.const 0", "local.get $n");
    check(f != NULL, "create arena publication/invalidation wait identity fixture");
    if (!f) return;
    native_thread_tls_layout layout = {4, 4};
    native_thread_storage *storage = NULL;
    exec_memory *memory = f->engine->memory;
    int32_t result = 99;
    check(native_store_wait_word(&f->store, f->engine, memory, 64, 0, 0, 0, &result, &f->error) == EXEC_YIELD &&
          native_store_prepare_thread_storage(&f->store, 16384, EXEC_PAGE_SIZE, &layout, 1, &storage) == 0 && storage &&
          native_store_wake_word(&f->store, memory, 64, 1, &result, &f->error) == EXEC_OK && result == 1 &&
          native_store_wait_word(&f->store, f->engine, memory, 64, 0, 0, 0, &result, &f->error) == EXEC_OK && !result,
          "arena publication preserves the memory object and unrelated wait identities");
    if (storage) {
        uint32_t address = storage->tls[0].base;
        check(native_store_wait_word(&f->store, f->engine, memory, address, 0, 0, 0, &result, &f->error) == EXEC_YIELD &&
              native_store_release_thread_storage(&f->store, storage) == 0,
              "arena release invalidates interests before releasing their backing");
        storage = NULL;
        check(native_store_prepare_thread_storage(&f->store, 16384, EXEC_PAGE_SIZE, &layout, 1, &storage) == 0 && storage &&
              storage->tls[0].base == address &&
              native_store_wait_word(&f->store, f->engine, memory, address, 0, 0, 0, &result, &f->error) == EXEC_OK &&
              result == -POSIX_EFAULT &&
              native_store_wake_word(&f->store, memory, address, 1, &result, &f->error) == EXEC_OK && !result,
              "address reuse cannot turn an invalidated old arena wait into a notification on new storage");
    }
    destroy(f);
}

static void test_pending_tls_lifetime(void) {
    for (unsigned mode = 0; mode < 3; mode++) {
        fixture *f = create_tls_memory("i32.const 0", "local.get $n", 1,
            "local.get $base global.set $tls local.get $base i32.const 17 i32.store", 4);
        check(f != NULL, "create pending TLS creator lifetime fixture");
        if (!f) continue;
        waste_resource_budget budget = {.memory_limit = 16, .thread_limit = 4,
            .process_limit = NATIVE_PROCESS_MAX};
        f->store.execution_control.resources = &budget;
        native_process_capsule *capsule = native_store_active_capsule(&f->store);
        wasm_value arg = {.type = WASM_VALTYPE_I32, .i32 = 41};
        uint64_t creator = 1, output = 999;
        if (mode) {
            check(native_store_create_thread(&f->store, f->worker, &arg, 1, 8192, 256, &creator) == 0 &&
                  native_store_select_thread(&f->store, creator) == 0,
                  "select a secondary creator before preparing its hidden candidate");
        }
        check(native_store_create_thread_auto(&f->store, f->worker, &arg, 1,
                  EXEC_PAGE_SIZE, EXEC_PAGE_SIZE, &output) == NATIVE_THREAD_CREATE_PENDING && output == 999,
              "pending initialization exposes no caller-visible ID");
        native_thread_execution *parent = native_process_capsule_find_thread(capsule, creator);
        uint64_t candidate = parent->creating_tid;
        check(native_process_capsule_thread_engine_busy(capsule, f->engine),
              "queued initializer pins its defining module before any activation exists");
        if (mode == 2) {
            check(native_store_select_thread(&f->store, candidate) == 0 &&
                  native_store_step_thread_tls(&f->store, &f->error) == EXEC_OK &&
                  native_process_capsule_thread_engine_busy(capsule, f->engine),
                  "completed initializer code stays pinned until its whole phase commits");
            check(native_store_remove_thread(&f->store, creator) == 0 &&
                  native_store_step_thread_tls(&f->store, &f->error) == EXEC_ERROR_TRAP &&
                  native_store_finish_thread_tls(&f->store, EXEC_ERROR_TRAP) == 1 &&
                  native_store_select_thread(&f->store, 1) == 0,
                  "removing a dormant creator makes the selected private candidate retire at the next boundary");
            native_store_reap_detached_threads(&f->store);
        } else if (mode == 1) {
            check(native_store_select_thread(&f->store, 1) == 0 &&
                  native_store_remove_thread(&f->store, creator) == 0,
                  "removing a dormant creator also removes its inactive uncommitted candidate");
        } else {
            check(native_store_finish_thread(&f->store, NULL) == 0,
                  "creator exit cancels its uncommitted candidate without keeping the process alive");
        }
        check(capsule->thread_count == 1 && !capsule->thread_storage && !budget.memory_pages &&
              budget.thread_records == 1 && !native_process_capsule_find_thread(capsule, candidate) &&
              !native_process_capsule_thread_engine_busy(capsule, f->engine),
              "creator teardown releases pending plans, pinned modules, arenas and candidate charges");
        destroy(f);
        check(!budget.memory_pages && !budget.thread_records,
              "pending initialization teardown releases the surviving process charges");
    }
}

static const char automatic_tls_initializer[] =
    "i32.const 12000 local.set $spin loop $initialize "
    "local.get $spin i32.const 1 i32.sub local.tee $spin br_if $initialize end "
    "local.get $base global.set $tls local.get $base i32.const 17 i32.store";

static void test_late_library_tls_failures(void) {
    const char *initializers[] = {
        "local.get $base global.set $tls i32.const 1 global.set $ctors",
        "local.get $base global.set $tls i32.const 200 i32.const 99 i32.store",
        "local.get $base global.set $tls unreachable",
        "local.get $base global.set $tls i32.const 0 global.set 0",
        "i32.const 0 global.set $tls"
    };
    for (unsigned mode = 0; mode < sizeof(initializers) / sizeof(initializers[0]); mode++) {
        fixture *f = create_late_tls_fixture(initializers[mode]);
        check(f != NULL, "prepare a malformed late initializer with already live peers");
        if (!f) continue;
        native_process_capsule *capsule = native_store_active_capsule(&f->store);
        native_thread_storage *storage = capsule->initial_thread.storage;
        uint32_t stack = (uint32_t)capsule->thread_stack_global->value.i32;
        uint32_t tls = capsule->initial_thread.modules[0].tls_base;
        uint32_t modules = capsule->initial_thread.module_count;
        uint32_t sentinel = 1234, observed = 0;
        check(exec_memory_write(f->engine->memory, 200, &sentinel, sizeof(sentinel), &f->error) == EXEC_OK,
              "retain an unrelated caller word before a rejected TLS initializer");
        int status = native_store_load_library(&f->store, late_tls_path, &f->error);
        check(status && capsule->selected_tid == 1 && capsule->initial_thread.storage == storage &&
              (uint32_t)capsule->thread_stack_global->value.i32 == stack &&
              capsule->initial_thread.modules[0].tls_base == tls &&
              exec_memory_read(f->engine->memory, 200, &observed, sizeof(observed), NULL) == EXEC_OK &&
              observed == sentinel,
              "invalid late initialization restores the caller context and cannot write unrelated memory");
        if (!mode) {
            check(!capsule->loaded_library_count && !capsule->loader_error.status &&
                  capsule->initial_thread.module_count == modules,
                  "a process-global initializer write is rejected before any guest hook or TLS publication");
        } else {
            native_loaded_library *library = &capsule->loaded_libraries[0];
            exec_global *ctors = NULL;
            check(capsule->loaded_library_count == 1 && library->engine && library->failed &&
                  capsule->loader_error.status &&
                  exec_find_export_global(library->engine, "ctors", &ctors, NULL) == EXEC_OK &&
                  !ctors->value.i32 && !library->engine->evaluator.active_call_depth,
                  "post-hook initializer faults retain the failed owner without running constructors or frames");
        }
        destroy(f);
    }
}

static void test_late_library_tls_alias(void) {
    fixture *f = create_late_tls_fixture(LATE_TLS_INITIALIZER);
    check(f != NULL, "prepare preexisting threads before loading a TLS provider and alias together");
    if (!f) return;
    const char alias_path[] = "/usr/lib/late-alias.so.wasm";
    const char alias_wat[] =
        "(module (import \"env\" \"memory\" (memory 1 2 shared))"
        " (import \"late-tls\" \"__tls_base\" (global $tls (mut i32)))"
        " (export \"__tls_base\" (global $tls))"
        " (func (export \"__wasm_call_ctors\")"
        "  (if (i32.ne (i32.load (global.get $tls)) (i32.const 41)) (then unreachable)))"
        " (func (export \"read\") (result i32) (i32.load (global.get $tls)))"
        " (func (export \"write\") (param i32) (i32.store (global.get $tls) (local.get 0))))";
    int alias_loaded = mount_fixture_library(f, alias_path, alias_wat) &&
          !native_store_load_library(&f->store, alias_path, &f->error);
    if (!alias_loaded) fprintf(stderr, "late TLS alias: %s\n", f->error.message);
    check(alias_loaded,
          "group TLS publication initializes provider and alias before either constructor");
    native_process_capsule *capsule = native_store_active_capsule(&f->store);
    if (capsule->loaded_library_count != 2) { destroy(f); return; }
    uint32_t alias_index = 0;
    while (alias_index < capsule->loaded_library_count &&
           strcmp(capsule->loaded_libraries[alias_index].path, alias_path)) alias_index++;
    waste_exec_engine *alias = alias_index < capsule->loaded_library_count ?
        capsule->loaded_libraries[alias_index].engine : NULL;
    uint32_t read = 0, write = 0;
    int ready = alias && exec_find_export(alias, "read", &read, &f->error) == EXEC_OK &&
        exec_find_export(alias, "write", &write, &f->error) == EXEC_OK;
    check(ready, "resolve typed accesses through the jointly staged TLS alias");
    if (!ready) { destroy(f); return; }
    wasm_value argument = i32_value(87), value = {0};
    int count = 0;
    uint64_t peer = capsule->initial_thread.next->tid;
    check(exec_invoke(alias, write, &argument, 1, NULL, NULL, &f->error) == EXEC_OK &&
          !native_store_select_thread(&f->store, peer) &&
          exec_invoke(alias, read, NULL, 0, &value, &count, &f->error) == EXEC_OK && value.i32 == 41 &&
          !native_store_select_thread(&f->store, 1) &&
          exec_invoke(alias, read, NULL, 0, &value, &count, &f->error) == EXEC_OK && value.i32 == 87,
          "aliases save the prepared per-thread base rather than the provider's provisional base");
    check(!native_store_remove_thread(&f->store, peer), "reap a peer while the late TLS provider remains loaded");
    uint32_t late_arenas = 0;
    for (native_thread_storage *storage = capsule->thread_storage; storage; storage = storage->next)
        if (storage->tls_owner) late_arenas++;
    check(late_arenas == 1 && exec_invoke(alias, read, NULL, 0, &value, &count, &f->error) == EXEC_OK &&
          value.i32 == 87, "peer retirement reclaims only its late TLS arena and preserves the survivor");
    check(!native_store_unload_library(&f->store, alias_index), "close the alias and its retained TLS provider");
    late_arenas = 0;
    for (native_thread_storage *storage = capsule->thread_storage; storage; storage = storage->next)
        if (storage->tls_owner) late_arenas++;
    check(!late_arenas, "last alias/provider close reclaims the remaining late TLS storage");
    destroy(f);
}

static void test_late_library_tls_exec(void) {
    fixture *f = create_late_tls_fixture(LATE_TLS_INITIALIZER);
    check(f && !native_store_load_library(&f->store, late_tls_path, &f->error),
          "initialize late TLS in both threads before image replacement");
    if (!f) return;
    native_process_capsule *capsule = native_store_active_capsule(&f->store);
    uint64_t survivor = capsule->initial_thread.next->tid;
    check(!native_store_select_thread(&f->store, survivor) && register_replacement(f),
          "select a peer with its own late TLS as the exec caller");
    native_exec_request request = {.active = 1, .pid = 1};
    snprintf(request.path, sizeof(request.path), "%s", "/bin/replacement");
    native_process_image *image = NULL;
    int prepared = !native_store_prepare_process_exec(&f->store, &request) &&
        native_store_instantiate_replacement(&f->store, &request, &image, &f->error) == EXEC_OK;
    int committed = prepared && image && image->preparation ?
        native_store_commit_process_image(&f->store, image) : -1;
    if (!image || committed || capsule->initial_thread.tid != survivor || capsule->thread_storage ||
        capsule->loaded_library_count || capsule->initial_thread.module_count)
        fprintf(stderr, "late TLS exec: image=%d commit=%d survivor=%llu actual=%llu arenas=%d libraries=%u modules=%u: %s\n",
            image != NULL, committed, (unsigned long long)survivor,
            (unsigned long long)capsule->initial_thread.tid, capsule->thread_storage != NULL,
            capsule->loaded_library_count, capsule->initial_thread.module_count, f->error.message);
    check(image && committed == 0 &&
          capsule->initial_thread.tid == survivor && capsule->selected_tid == survivor &&
          capsule->thread_count == 1 && !capsule->thread_storage &&
          !capsule->loaded_library_count && !capsule->initial_thread.module_count,
          "exec retires every old late TLS arena and library while preserving the surviving TID");
    destroy(f);
}

static void test_late_library_tls(void) {
    fixture *f = create_tls_memory("i32.const 0", "local.get $n", 1, automatic_tls_initializer, 4);
    check(f != NULL, "create a running TLS process before a late DSO is present");
    if (!f) return;
    waste_resource_budget budget = {.memory_limit = 128, .thread_limit = 8,
        .process_limit = NATIVE_PROCESS_MAX};
    f->store.execution_control.resources = &budget;
    f->engine->memory->resources = &budget;
    native_process_capsule *capsule = native_store_active_capsule(&f->store);
    int ready = !native_store_prepare_main_tls(&f->store) &&
        native_store_step_thread_tls(&f->store, &f->error) == EXEC_OK;
    check(ready, "initialize the caller's original TLS and owned C stack");
    if (!ready) { destroy(f); return; }
    native_store_finish_main_tls(&f->store);
    wasm_value arg = i32_value(1), value = {0};
    uint64_t peer = 0;
    int create_status = native_store_create_thread_auto(&f->store, f->worker, &arg, 1, 8192, 256, &peer);
    peer = capsule->initial_thread.creating_tid;
    ready = create_status == NATIVE_THREAD_CREATE_PENDING && !native_store_select_thread(&f->store, peer) &&
        native_store_step_thread_tls(&f->store, &f->error) == EXEC_OK &&
        native_store_finish_thread_tls(&f->store, EXEC_OK) == 1 &&
        !native_store_select_thread(&f->store, 1) &&
        !native_store_create_thread_auto(&f->store, f->worker, &arg, 1, 8192, 256, &peer);
    check(ready, "publish an existing peer with an independent original TLS context");
    if (!ready) { destroy(f); return; }
    const char path[] = "/usr/lib/late-tls.so.wasm";
    const char wat[] =
        "(module (import \"env\" \"memory\" (memory 1 2 shared))"
        " (import \"env\" \"__stack_pointer\" (global (mut i32)))"
        " (global $tls (export \"__tls_base\") (mut i32) (i32.const 0))"
        " (global (export \"__tls_size\") i32 (i32.const 4))"
        " (global (export \"__tls_align\") i32 (i32.const 4))"
        " (global $ctors (export \"ctors\") (mut i32) (i32.const 0))"
        " (func (export \"__wasm_init_tls\") (param $base i32)"
        "  (global.set $tls (local.get $base)) (i32.store (local.get $base) (i32.const 41)))"
        " (func (export \"__wasm_call_ctors\")"
        "  (if (i32.ne (i32.load (global.get $tls)) (i32.const 41)) (then unreachable))"
        "  (global.set $ctors (i32.add (global.get $ctors) (i32.const 1))))"
        " (func (export \"read\") (result i32) (i32.load (global.get $tls)))"
        " (func (export \"write\") (param i32) (i32.store (global.get $tls) (local.get 0))))";
    posix_path_metadata directory = {.kind = POSIX_NODE_DIRECTORY, .mode = 0755};
    check(!posix_kernel_path_add(f->store.kernel, "/usr/lib", &directory) &&
          mount_fixture_library(f, path, wat), "stage a late independent TLS template and constructor");
    uint64_t pages = budget.memory_pages;
    uint32_t regions = capsule->region_count;
    uint32_t modules = capsule->initial_thread.module_count;
    budget.memory_limit = pages + 1;
    check(native_store_load_library(&f->store, path, &f->error) != 0 &&
          budget.memory_pages == pages && capsule->region_count == regions &&
          capsule->initial_thread.module_count == modules && !capsule->loaded_library_count &&
          !capsule->loader_error.status,
          "partial late TLS storage refusal restores every thread, page and region before hooks");
    budget.memory_limit = 128;
    budget.exhausted = WASTE_RESOURCE_NONE; /* Inspect and reset this private policy refusal before retry. */
    memset(&f->error, 0, sizeof(f->error));
    int loaded = !native_store_load_library(&f->store, path, &f->error);
    if (!loaded) fprintf(stderr, "late TLS load: %s\n", f->error.message);
    check(loaded && capsule->loaded_library_count == 1 && budget.memory_pages >= pages + 2,
          "retry allocates one TLS-only page per existing thread before the constructor");
    if (!loaded) { destroy(f); return; }
    waste_exec_engine *library = capsule->loaded_libraries[0].engine;
    uint32_t read_fn = 0, write_fn = 0;
    exec_global *ctors = NULL;
    ready = exec_find_export(library, "read", &read_fn, &f->error) == EXEC_OK &&
        exec_find_export(library, "write", &write_fn, &f->error) == EXEC_OK &&
        exec_find_export_global(library, "ctors", &ctors, &f->error) == EXEC_OK;
    check(ready && ctors->value.i32 == 1, "TLS initialization precedes exactly one DSO constructor");
    int count = 0;
    check(exec_invoke(library, read_fn, NULL, 0, &value, &count, &f->error) == EXEC_OK && value.i32 == 41,
          "the loading thread observes its initialized late template");
    arg = i32_value(87);
    check(exec_invoke(library, write_fn, &arg, 1, NULL, NULL, &f->error) == EXEC_OK &&
          !native_store_select_thread(&f->store, peer) &&
          exec_invoke(library, read_fn, NULL, 0, &value, &count, &f->error) == EXEC_OK && value.i32 == 41,
          "a dormant preexisting peer receives a separate initialized late template");
    arg = i32_value(99);
    check(exec_invoke(library, write_fn, &arg, 1, NULL, NULL, &f->error) == EXEC_OK &&
          !native_store_select_thread(&f->store, 1) &&
          exec_invoke(library, read_fn, NULL, 0, &value, &count, &f->error) == EXEC_OK && value.i32 == 87,
          "switching peers preserves each late TLS value and the original module contexts");
    uint64_t future = 0;
    create_status = native_store_create_thread_auto(&f->store, f->worker, &arg, 1, 8192, 256, &future);
    future = capsule->initial_thread.creating_tid;
    int future_ok = create_status == NATIVE_THREAD_CREATE_PENDING && !native_store_select_thread(&f->store, future) &&
          native_store_step_thread_tls(&f->store, &f->error) == EXEC_OK &&
          native_store_finish_thread_tls(&f->store, EXEC_OK) == 1 &&
          exec_invoke(library, read_fn, NULL, 0, &value, &count, &f->error) == EXEC_OK && value.i32 == 41 &&
          !native_store_select_thread(&f->store, 1) &&
          !native_store_create_thread_auto(&f->store, f->worker, &arg, 1, 8192, 256, &future) &&
          !native_store_remove_thread(&f->store, future);
    if (!future_ok) fprintf(stderr, "late TLS future: create=%d tid=%llu selected=%llu status=%d value=%d: %s\n",
        create_status, (unsigned long long)future, (unsigned long long)capsule->selected_tid,
        f->error.status, value.i32, f->error.message);
    check(future_ok,
          "threads created after dlopen initialize the new template through ordinary startup");
    if (!future_ok) { destroy(f); return; }
    int child = 0, child_status = 0;
    check(!native_store_fork_process(&f->store, &child) &&
          !native_store_clone_process_graph(&f->store, 1, child) &&
          !native_store_set_active_process(&f->store, child),
          "fork retains the calling thread's late TLS with private ownership");
    native_process_capsule *forked = native_store_active_capsule(&f->store);
    waste_exec_engine *child_library = forked->loaded_libraries[0].engine;
    arg = i32_value(111);
    check(exec_invoke(child_library, read_fn, NULL, 0, &value, &count, &f->error) == EXEC_OK && value.i32 == 87 &&
          exec_invoke(child_library, write_fn, &arg, 1, NULL, NULL, &f->error) == EXEC_OK &&
          !native_store_unload_library(&f->store, 0) &&
          !native_store_exit_process(&f->store, 0) && !native_store_set_active_process(&f->store, 1) &&
          native_store_wait_process(&f->store, child, 0, &child_status) == child &&
          exec_invoke(library, read_fn, NULL, 0, &value, &count, &f->error) == EXEC_OK && value.i32 == 87,
          "child TLS writes and library unload leave the parent's live value and storage intact");
    check(!native_store_unload_library(&f->store, 0) && budget.memory_pages == pages &&
          capsule->initial_thread.module_count == modules,
          "unloading the late DSO reclaims its per-thread arenas and enrollment");
    check(!native_store_remove_thread(&f->store, peer) && !capsule->initial_thread.module_count,
          "reaping the final peer drops enrollment while preserving the caller's original arena");
    check(!native_store_load_library(&f->store, path, &f->error),
          "a single surviving thread can load an independent template after graph retirement");
    uint32_t reopened_index = capsule->loaded_library_count - 1;
    library = capsule->loaded_libraries[reopened_index].engine;
    check(library && exec_find_export(library, "read", &read_fn, &f->error) == EXEC_OK &&
          exec_invoke(library, read_fn, NULL, 0, &value, &count, &f->error) == EXEC_OK && value.i32 == 41 &&
          !native_store_unload_library(&f->store, reopened_index),
          "reload initializes fresh TLS in the survivor and reclaims it on close");
    destroy(f);
    check(!budget.memory_pages && !budget.thread_records, "late TLS teardown leaves no owned pages or threads");
}

static void test_main_tls_startup(void) {
    for (unsigned mode = 0; mode < 5; mode++) {
        fixture *f = create_empty();
        check(f && mount_main_tls_images(f, mode == 1 ? "unreachable" :
                  mode == 4 ? "call $ctor" : automatic_tls_initializer),
              "prepare a fresh executable and preloaded DSO with independent main-thread TLS");
        if (!f) continue;
        waste_resource_budget budget = {.memory_limit = 128, .thread_limit = 4,
            .process_limit = NATIVE_PROCESS_MAX};
        f->store.execution_control.resources = &budget;
        posix_kernel *original = f->store.kernel;
        exec_status status = native_process_driver_start(f->driver, &f->store, "/bin/replacement",
            NULL, 0, NULL, 0, &f->error);
        if (status != EXEC_OK && (mode != 4 || status != EXEC_ERROR_UNSUPPORTED))
            fprintf(stderr, "main TLS startup mode %u: status %d: %s\n", mode, status, f->error.message);
        native_process_capsule *capsule = native_store_active_capsule(&f->store);
        if (mode == 4) {
            check(status == EXEC_ERROR_UNSUPPORTED && !f->ctors && f->store.kernel == original &&
                  !capsule->engine && !capsule->image && !capsule->thread_storage &&
                  !native_store_registry(&f->store)->module_count,
                  "unsupported TLS effects reject startup and restore the original empty store before hooks or constructors");
        } else {
            check(status == EXEC_OK && capsule->image && !capsule->image->runtime_initialized &&
                  capsule->initial_thread.tls_main && capsule->initial_thread.storage && !f->ctors &&
                  capsule->loaded_library_count == 1 && !capsule->loaded_libraries[0].initialized,
                  "startup prepares main storage while deferring TLS code, startup hooks, libc bootstrap and DSO constructors");
            if (status != EXEC_OK) { destroy(f); continue; }
            f->engine = capsule->engine;
            f->main = capsule->image->entry_func;
            f->store.execution_control.pump_quantum_ns = 1;
            f->store.execution_control.pump_clock_now = pump_tick;
            f->store.execution_control.pump_clock_context = f;
            status = drive(f);
            if (mode != 1) check(status == EXEC_YIELD && f->error.yield_reason == EXEC_YIELD_PUMP && !f->ctors,
                "main TLS initializer pumps before any startup consumer runs");
            if (mode == 2) f->store.execution_control.stopped = EXEC_STOP_CANCELLED;
            if (mode == 3) check(posix_kernel_signal_raise(f->store.kernel, 15) == 0,
                "queue a fatal signal while the initial thread is initializing");
            for (unsigned i = 0; status == EXEC_YIELD && i < 128; i++) status = drive(f);
            if (!mode) {
                check(status == EXEC_ERROR_EXIT && !f->error.exit_code && f->ctors == 5 &&
                      capsule->image->runtime_initialized && !capsule->initial_thread.tls_main &&
                      !capsule->initial_thread.tls_initializers &&
                      capsule->loaded_libraries[0].initialized && capsule->initial_thread.storage->tls_count == 2,
                      "main templates precede startup hook, relocations, three libc initializers, DSO constructor and entry exactly once");
                exec_global *library_stack = capsule->loaded_libraries[0].engine->globals[0];
                check(library_stack == capsule->thread_stack_global &&
                      capsule->initial_thread.storage->tls[0].base != capsule->initial_thread.storage->tls[1].base,
                      "preloaded DSO stack imports select the executable's guarded stack and retain independent TLS blocks");
            } else if (mode == 1) check(status == EXEC_ERROR_EXIT && f->error.exit_code == 127 &&
                    f->driver->completion_status == EXEC_ERROR_TRAP && !f->ctors,
                    "trapping main TLS faults the committed image before any bootstrap or constructor effect");
            else if (mode == 2) check(status == EXEC_ERROR_INTERRUPTED && !f->ctors,
                    "host cancellation stops main TLS without running startup consumers");
            else check(status == EXEC_ERROR_EXIT && f->error.signal == 15 && !f->ctors,
                    "fatal signals stop main TLS without running startup consumers");
        }
        destroy(f);
        check(!budget.memory_pages && !budget.thread_records,
              "main TLS startup success, rejection and interruption release every storage/thread charge");
    }

    fixture *f = create("i32.const 1 call $replace drop i32.const 0", "local.get $n");
    check(f && mount_main_tls_images(f, automatic_tls_initializer),
          "prepare exec from an existing invocation into a main-TLS executable/DSO graph");
    if (!f) return;
    f->store.execution_control.pump_quantum_ns = 1;
    f->store.execution_control.pump_clock_now = pump_tick;
    f->store.execution_control.pump_clock_context = f;
    exec_status status = drive(f);
    if (status != EXEC_YIELD) fprintf(stderr, "main TLS exec: status %d: %s\n", status, f->error.message);
    check(status == EXEC_YIELD && f->error.yield_reason == EXEC_YIELD_PUMP && !f->ctors,
          "exec commits before its main TLS phase yields to the host");
    for (unsigned i = 0; status == EXEC_YIELD && i < 128; i++) status = drive(f);
    check(status == EXEC_ERROR_EXIT && !f->error.exit_code && f->ctors == 5 && f->driver->execs == 1,
          "replacement main TLS resumes through the same driver before all startup consumers");
    destroy(f);
    f = create("i32.const 1 call $replace drop i32.const 999", "local.get $n");
    check(f && mount_main_tls_images(f, "unreachable"), "prepare exec into a trapping main TLS initializer");
    if (!f) return;
    check(drive(f) == EXEC_ERROR_EXIT && f->error.exit_code == 127 && !f->ctors &&
          f->driver->completion_status == EXEC_ERROR_TRAP && f->driver->execs == 1 &&
          native_store_active_capsule(&f->store)->initial_thread.state == NATIVE_PROCESS_EXITED,
          "post-commit main TLS failure becomes a process fault without resuming the replaced caller");
    destroy(f);
}

static void test_automatic_tls_rejection(void) {
    fixture *f = create_tls_memory("i32.const 41 call $spawn drop i32.const 77", "local.get $n", 1,
        "local.get $base global.set $tls", 4);
    check(f != NULL, "create automatic creation thread-limit rejection fixture");
    if (!f) return;
    waste_resource_budget budget = {.memory_limit = 16, .thread_limit = 1,
        .process_limit = NATIVE_PROCESS_MAX};
    f->store.execution_control.resources = &budget;
    check(native_store_attach_thread_resources(&f->store) == 0,
          "charge the existing creator before rejecting a second thread");
    native_process_capsule *capsule = native_store_active_capsule(&f->store);
    wasm_value arg = {.type = WASM_VALTYPE_I32, .i32 = 41};
    uint64_t output = 999;
    check(native_store_create_thread_auto(&f->store, f->worker, &arg, 1,
              EXEC_PAGE_SIZE, EXEC_PAGE_SIZE, &output) == -POSIX_EAGAIN && output == 999 &&
          !capsule->initial_thread.create_pending && !capsule->initial_thread.module_count &&
          !capsule->thread_storage && !budget.memory_pages && budget.thread_records == 1 &&
          budget.exhausted == WASTE_RESOURCE_THREADS && f->store.kernel->next_tid == 2,
          "thread quota EAGAIN is an admission error with no pending wait, arena, handle or consumed ID");
    budget.thread_limit = 2;
    budget.exhausted = WASTE_RESOURCE_NONE;
    check(native_store_create_thread_auto(&f->store, f->worker, &arg, 1,
              EXEC_PAGE_SIZE, EXEC_PAGE_SIZE, &output) == NATIVE_THREAD_CREATE_PENDING && output == 999 &&
          capsule->initial_thread.creating_tid == 2,
          "raising the quota permits the same creator to enter initialization");
    native_store_cancel_thread_creation(&f->store, &capsule->initial_thread);
    check(!capsule->thread_storage && !budget.memory_pages && budget.thread_records == 1,
          "canceling a newly pending creation releases its complete reservation");
    f->auto_tls = f->tolerate_create_failure = 1;
    f->store.kernel->next_tid = 0;
    check(drive(f) == EXEC_OK && f->result.i32 == 77 && f->last_spawn_error == -POSIX_EAGAIN &&
          f->auto_attempts == 1 && !f->spawns && !f->starts && !capsule->initial_thread.create_pending &&
          !capsule->thread_storage && !budget.memory_pages,
          "ID exhaustion returns through a live create import without becoming an unready creation wait");
    destroy(f);
    check(!budget.thread_records && !budget.memory_pages,
          "admission rejection and retry leave no retained reservation after teardown");
}

static void test_automatic_tls_interruptions(void) {
    for (unsigned mode = 0; mode < 3; mode++) {
        fixture *f = create_tls_memory(main_join, "local.get $n", 1, automatic_tls_initializer, 4);
        check(f != NULL, "create automatic TLS interruption fixture");
        if (!f) continue;
        waste_resource_budget budget = {.memory_limit = 64, .thread_limit = 4,
            .process_limit = NATIVE_PROCESS_MAX};
        f->store.execution_control.resources = &budget;
        f->auto_tls = 1;
        native_store_active_capsule(&f->store)->is_application = f->driver->image_active = 1;
        f->store.execution_control.pump_quantum_ns = 1;
        f->store.execution_control.pump_clock_now = pump_tick;
        f->store.execution_control.pump_clock_context = f;
        check(drive(f) == EXEC_YIELD && f->error.yield_reason == EXEC_YIELD_PUMP &&
              !f->starts && !f->spawns,
              "interrupt a real initializer continuation before handle publication and worker entry");
        native_process_capsule *capsule = native_store_active_capsule(&f->store);
        if (mode == 0) {
            f->store.execution_control.stopped = EXEC_STOP_CANCELLED;
            check(drive(f) == EXEC_ERROR_INTERRUPTED && f->error.status == EXEC_ERROR_INTERRUPTED &&
                  !f->starts && !f->spawns,
                  "host cancellation interrupts pending TLS initialization through the normal driver policy");
        } else if (mode == 1) {
            check(posix_kernel_signal_raise(f->store.kernel, 15) == 0 &&
                  drive(f) == EXEC_ERROR_EXIT && f->error.signal == 15 && !f->starts && !f->spawns,
                  "fatal process signals remain deliverable while caught handlers are deferred during initialization");
        } else {
            check(native_store_select_thread(&f->store, 1) == 0 && register_replacement(f),
                  "select a safe caller for exec while a sibling initializer is suspended");
            native_process_image *image = prepare_replacement(f);
            check(image != NULL, "prepare an isolated replacement alongside a pending initializer");
            if (image) {
                int committed = native_store_commit_process_image(&f->store, image);
                check(!committed && capsule->thread_count == 1 && !capsule->thread_storage &&
                      !capsule->initial_thread.create_pending && !capsule->initial_thread.tls_initializers &&
                      !f->starts && !f->spawns,
                      "exec discards pending plans, dormant continuations and unpublished candidates atomically");
                if (committed) native_process_image_release(image);
            }
        }
        destroy(f);
        check(!budget.memory_pages && !budget.thread_records,
              "interrupted initialization releases every arena and thread charge on teardown");
    }
}

static void test_automatic_tls_creation(void) {
    const char *initializer = automatic_tls_initializer;
    fixture *f = create_tls_memory(main_join, "local.get $n", 1, initializer, 4);
    check(f != NULL, "create resumable automatic TLS initialization fixture");
    if (!f) return;
    f->auto_tls = 1;
    f->store.execution_control.pump_quantum_ns = 1;
    f->store.execution_control.pump_clock_now = pump_tick;
    f->store.execution_control.pump_clock_context = f;
    exec_status status = drive(f);
    native_process_capsule *capsule = native_store_active_capsule(&f->store);
    native_thread_execution *creator = &capsule->initial_thread;
    uint64_t candidate = creator->creating_tid;
    check(status == EXEC_YIELD && f->error.yield_reason == EXEC_YIELD_PUMP &&
          creator->create_pending && !creator->create_done && candidate && !f->spawns && !f->starts &&
          creator->wait_reason == EXEC_YIELD_THREAD_CREATE && creator->stack_pointer == 4096 &&
          creator->modules[0].tls_base == 128,
          "creation yields through ordinary returns while the original caller's complete ABI context remains dormant");
    check(native_store_join_thread(&f->store, candidate, NULL) == -POSIX_ESRCH &&
          native_store_detach_thread(&f->store, candidate) == -POSIX_ESRCH && !f->tids[0],
          "an initializing candidate is not a published join/detach handle");
    unsigned pumps = 1;
    for (unsigned i = 0; status == EXEC_YIELD && i < 128; i++) {
        status = drive(f);
        if (status == EXEC_YIELD) {
            check(f->error.yield_reason == EXEC_YIELD_PUMP,
                  "TLS initialization never leaks a create wait as browser input");
            pumps++;
        }
    }
    check(status == EXEC_OK && f->result.i32 == 42 && pumps > 1 && f->spawns == 1 && f->starts == 1 &&
          f->auto_attempts == 2 && f->auto_initial_value == 17 && capsule->thread_count == 1 &&
          !capsule->thread_storage && !creator->create_pending &&
          f->engine->globals[0]->value.i32 == 4096 && f->engine->globals[1]->value.i32 == 128,
          "the initializer resumes once, precedes worker entry, and creation returns through the original caller");
    destroy(f);

    f = create_tls_memory(
        "i32.const 41 call $spawn call $join i64.const 2 call $join i32.add",
        "local.get $n i32.const 7 i32.eq if (result i32) "
        "i32.const 43 call $spawn call $join else local.get $n end", 1, initializer, 4);
    check(f != NULL, "create concurrent TLS creation fixture");
    if (!f) return;
    f->auto_tls = 1;
    wasm_value argument = {.type = WASM_VALTYPE_I32, .i32 = 7};
    uint64_t peer = 0;
    check(native_store_create_thread(&f->store, f->worker, &argument, 1, 8192, 256, &peer) == 0 && peer == 2,
          "admit a runnable peer that creates a second candidate while the initial thread waits");
    f->store.execution_control.pump_quantum_ns = 1;
    f->store.execution_control.pump_clock_now = pump_tick;
    f->store.execution_control.pump_clock_context = f;
    status = drive(f);
    int concurrent = 0;
    for (unsigned i = 0; status == EXEC_YIELD && i < 256; i++) {
        capsule = native_store_active_capsule(&f->store);
        native_thread_execution *first = native_process_capsule_find_thread(capsule, 3);
        native_thread_execution *second = native_process_capsule_find_thread(capsule, 4);
        if (first && second && first->tls_initializing && second->tls_initializing) concurrent = 1;
        status = drive(f);
    }
    capsule = native_store_active_capsule(&f->store);
    check(status == EXEC_OK && f->result.i32 == 84 && concurrent && f->auto_attempts == 4 &&
          f->spawns == 2 && f->starts == 3 && f->auto_initial_values[3] == 17 &&
          f->auto_initial_values[4] == 17 && capsule->thread_count == 1 && !capsule->thread_storage,
          "concurrent creators retain separate plans, ABI contexts, completion results and initialized arenas");
    destroy(f);

    f = create_tls_memory(
        "i32.const 41 call $spawn drop i32.const 96 i32.const 1 i32.store "
        "i32.const 43 call $spawn call $join global.get $shared i32.add",
        "local.get $n", 1,
        "local.get $base global.set $tls local.get $base i32.const 17 i32.store "
        "i32.const 96 i32.load i32.eqz if i32.const 64 i32.const 99 i32.store end", 4);
    check(f != NULL, "create trapped TLS initialization and same-store retry fixture");
    if (!f) return;
    f->auto_tls = f->tolerate_create_failure = 1;
    uint32_t untouched = 99;
    check(drive(f) == EXEC_OK && f->result.i32 == 44 && f->auto_failures == 1 && f->spawns == 1 &&
          f->starts == 1 && f->auto_initial_value == 17 && f->tids[0] == 3 &&
          native_store_active_capsule(&f->store)->thread_count == 1 &&
          !native_store_active_capsule(&f->store)->thread_storage &&
          exec_memory_read(f->engine->memory, 64, &untouched, 4, &f->error) == EXEC_OK && !untouched,
          "out-of-arena writes fail creation without shared mutation, and a later valid initializer succeeds in the same store");
    destroy(f);

    const char *unsupported[] = {
        "i64.const 1000 call $sleep", "i32.const 99 global.set $shared", "i32.const 1 memory.grow drop"
    };
    for (unsigned i = 0; i < sizeof(unsupported) / sizeof(*unsupported); i++) {
        f = create_tls_memory("i32.const 41 call $spawn drop i32.const 77", "local.get $n", 1, unsupported[i], 4);
        check(f != NULL, "create unsupported TLS initializer effect fixture");
        if (!f) continue;
        f->auto_tls = f->tolerate_create_failure = 1;
        check(drive(f) == EXEC_OK && f->result.i32 == 77 && f->last_spawn_error == -POSIX_ENOSYS &&
              f->store.kernel->next_tid == 2 && !f->starts && !f->spawns &&
              !native_store_active_capsule(&f->store)->thread_storage &&
              f->engine->globals[2]->value.i32 == 0 && f->engine->memory->linear_pages == 1,
              "host services, process-global writes and linear growth are rejected before candidate publication");
        destroy(f);
    }
    f = create_tls_memory(main_join, "local.get $n", 1, "local.get $base global.set $tls", 0);
    check(f != NULL, "create empty linker TLS template fixture");
    if (!f) return;
    f->auto_tls = 1;
    check(drive(f) == EXEC_OK && f->result.i32 == 42 && f->auto_initial_value == 0 && f->starts == 1,
          "empty TLS templates retain a valid distinct initialized context");
    destroy(f);
}

static fixture *create_mutation(const char *body) {
    fixture *f = create_empty();
    if (!f) return NULL;
    char wat[8192], message[256] = {0};
    int written = snprintf(wat, sizeof(wat),
        "(module"
        " (import \"waste_kernel\" \"mutation_enter_v1\" (func $enter (result i32)))"
        " (import \"waste_kernel\" \"mutation_leave_v1\" (func $leave (result i32)))"
        " (import \"waste_kernel\" \"thread_self_v1\" (func $self (result i64)))"
        " (import \"waste_kernel\" \"wait_word_v1\" (func $wait (param i32 i32 i32 i64) (result i32)))"
        " (import \"waste_kernel\" \"wake_word_v1\" (func $wake (param i32 i32) (result i32)))"
        " (import \"lifecycle\" \"spawn\" (func $spawn (param i32) (result i64)))"
        " (import \"lifecycle\" \"join\" (func $join (param i64) (result i32)))"
        " (import \"lifecycle\" \"started\" (func $started (param i64)))"
        " (import \"lifecycle\" \"replace\" (func $replace (param i32) (result i32)))"
        " (import \"env\" \"sigsetjmp\" (func $setjmp (param i32 i32) (result i32)))"
        " (import \"env\" \"exit\" (func $exit (param i32)))"
        " (memory 1 2 shared)"
        " (global $sp (export \"__stack_pointer\") (mut i32) (i32.const 4096))"
        " (global $tls (export \"__tls_base\") (mut i32) (i32.const 128))"
        " (global $shared (mut i32) (i32.const 0))"
        " (func (export \"mutation-handler\") (param i32)"
        "  i32.const 72 i32.const 72 i32.load i32.const 1 i32.add i32.store)"
        " (func (export \"worker\") (param i32) (result i32)"
        "  call $self call $started i32.const 64 i32.const 99 i32.store i32.const 42)"
        " (func (export \"main\") (result i32) (local $i i32) (local $tid i64) %s))", body);
    uint8_t *bytes = NULL;
    size_t length = 0;
    int ok = written > 0 && (size_t)written < sizeof(wat) &&
        waste_wat_compile(wat, (size_t)written, &bytes, &length, message, sizeof(message)) == 0 &&
        native_load_module(&f->store, NULL, bytes, length, &f->engine, &f->error) == EXEC_OK;
    free(bytes);
    if (!ok) {
        fprintf(stderr, "mutation fixture: %s %s\n", message, f->error.message);
        exec_free(f->engine); f->engine = NULL; destroy(f); return NULL;
    }
    if (!native_store_add(&f->store, f->engine, NULL, NULL)) {
        exec_free(f->engine); f->engine = NULL; destroy(f); return NULL;
    }
    if (exec_find_export(f->engine, "main", &f->main, &f->error) != EXEC_OK ||
        exec_find_export(f->engine, "worker", &f->worker, &f->error) != EXEC_OK ||
        native_process_capsule_select_entry(native_store_active_capsule(&f->store),
            f->engine, f->main, NULL, 0)) { destroy(f); return NULL; }
    native_store_active_capsule(&f->store)->is_application = 1;
    return f;
}

typedef struct { fixture *owner; exec_stop_reason reason; } mutation_policy;
static exec_stop_reason mutation_stop(void *data) {
    mutation_policy *policy = data;
    return native_store_mutation_active(&policy->owner->store) ? policy->reason : EXEC_STOP_NONE;
}

static void test_mutation_scopes(void) {
    static const char spin[] =
        "i32.const 12000 local.set $i loop $spin local.get $i i32.const 1 i32.sub "
        "local.tee $i br_if $spin end ";
    char body[4096];
    snprintf(body, sizeof(body),
        "i32.const 41 call $spawn local.set $tid call $enter drop call $enter drop "
        "i32.const 64 i32.const 7 i32.store %s "
        "call $leave drop %s "
        "i32.const 68 i32.const 64 i32.load i32.store call $leave drop %s "
        "local.get $tid call $join", spin, spin, spin);
    fixture *f = create_mutation(body);
    check(f != NULL, "load nested libc mutation scope fixture");
    if (!f) return;
    f->store.execution_control.pump_quantum_ns = 1;
    f->store.execution_control.pump_clock_now = pump_tick;
    f->store.execution_control.pump_clock_context = f;
    f->store.execution_control.remaining = 4095;
    uint32_t handler = 0;
    check(exec_find_export(f->engine, "mutation-handler", &handler, &f->error) == EXEC_OK &&
          !posix_kernel_signal_set_handler(f->store.kernel, 10, handler) &&
          !posix_kernel_signal_set_disposition(f->store.kernel, 10, POSIX_SIGNAL_HANDLER),
          "install an actual caught signal for mutation deferral");
    exec_status status = EXEC_OK;
    unsigned pumps = 0, violation = 0, boundary_checks = 0;
    native_store_checkpoint snapshot;
    native_store_checkpoint_init(&snapshot);
    for (unsigned i = 0; i < 256; i++) {
        status = drive(f);
        if (status != EXEC_YIELD) break;
        pumps++;
        native_thread_execution *thread = native_process_capsule_thread(native_store_active_capsule(&f->store));
        if (thread->mutation_depth) {
            uint32_t delivered = 0;
            if (exec_memory_read(f->engine->memory, 72, &delivered, 4, &f->error) != EXEC_OK ||
                f->starts || delivered || thread->tid != 1) violation++;
            if (!boundary_checks++) {
                check(!posix_kernel_signal_raise(f->store.kernel, 10), "queue caught signal during libc mutation");
                int child = -1;
                uint64_t tid = 0;
                wasm_value argument = {.type = WASM_VALTYPE_I32, .i32 = 9};
                check(native_store_select_thread(&f->store, 2) == -POSIX_EBUSY &&
                      native_store_fork_process(&f->store, &child) == -POSIX_EBUSY && child == -1 &&
                      native_store_exec_threads_ready(&f->store) == -POSIX_EBUSY &&
                      native_store_create_thread(&f->store, f->worker, &argument, 1, 12288, 512, &tid) == -POSIX_EBUSY &&
                      native_store_join_thread(&f->store, 2, NULL) == -POSIX_EBUSY &&
                      native_store_request_thread_exit(&f->store, NULL) == -POSIX_EBUSY,
                      "host thread/process mutations reject a suspended critical owner without publication");
                check(native_store_checkpoint_capture(&f->store, &snapshot, &f->error) == EXEC_ERROR_UNSUPPORTED &&
                      !snapshot.impl, "checkpoint cannot capture an incomplete libc mutation");
            }
        }
    }
    uint32_t observed = 0, delivered = 0;
    int completed = status == EXEC_OK || (status == EXEC_ERROR_EXIT && !f->error.exit_code &&
        f->driver->completion_status == EXEC_OK);
    check(completed && f->result.i32 == 42 && pumps > 4 && !violation &&
          boundary_checks && f->starts == 1 &&
          exec_memory_read(f->engine->memory, 72, &delivered, 4, &f->error) == EXEC_OK && delivered == 1 &&
          exec_memory_read(f->engine->memory, 68, &observed, 4, &f->error) == EXEC_OK && observed == 7,
          "nested mutation defers peers and caught handlers across pumps until the final leave");
    native_store_checkpoint_destroy(&snapshot);
    destroy(f);

    const exec_stop_reason stops[] = {EXEC_STOP_CANCELLED, EXEC_STOP_TIMEOUT, EXEC_STOP_RESOURCE};
    for (unsigned i = 0; i < sizeof(stops) / sizeof(*stops); i++) {
        f = create_mutation("call $enter drop loop $forever br $forever end i32.const 0");
        check(f != NULL, "load host interruption during libc mutation fixture");
        if (!f) continue;
        mutation_policy policy = {f, stops[i]};
        f->store.execution_control.poll = mutation_stop;
        f->store.execution_control.context = &policy;
        check(drive(f) == EXEC_ERROR_INTERRUPTED &&
              f->store.execution_control.stopped == stops[i] &&
              native_store_mutation_active(&f->store),
              "libc mutation keeps bounded host cancellation/deadline/resource checks active");
        destroy(f);
    }
    f = create_mutation("call $enter drop loop $forever br $forever end i32.const 0");
    check(f != NULL, "load fatal signal during libc mutation fixture");
    if (f) {
        f->store.execution_control.pump_quantum_ns = 1;
        f->store.execution_control.pump_clock_now = pump_tick;
        f->store.execution_control.pump_clock_context = f;
        check(drive(f) == EXEC_YIELD && native_store_mutation_active(&f->store) &&
              !posix_kernel_signal_raise(f->store.kernel, 15) &&
              drive(f) == EXEC_ERROR_EXIT && f->error.signal == 15 &&
              !native_store_mutation_active(&f->store),
              "fatal process signals stop every thread and discard the incomplete mutation scope");
        destroy(f);
    }

    const char *forbidden[] = {
        "i32.const 0 call $exit i32.const 0",
        "i32.const 0 call $replace",
        "i32.const 0 i32.const 0 call $setjmp",
        "i32.const 64 i32.const 0 i32.const 0 i64.const 0 call $wait",
        "i32.const 64 i32.const 0 i64.const -1 memory.atomic.wait32"
    };
    for (unsigned i = 0; i < sizeof(forbidden) / sizeof(*forbidden); i++) {
        snprintf(body, sizeof(body), "call $enter drop %s", forbidden[i]);
        f = create_mutation(body);
        check(f != NULL, "load forbidden operation during libc mutation fixture");
        if (!f) continue;
        check(drive(f) == EXEC_ERROR_TRAP &&
              (!strcmp(f->error.message, "host operation during libc mutation") ||
               !strcmp(f->error.message, "atomic wait during libc mutation")) &&
              !f->exec_requests &&
              native_process_capsule_thread(native_store_active_capsule(&f->store))->atomic_state == NATIVE_ATOMIC_IDLE,
              "blocking/nonlocal host effects and direct atomic waits trap before queue or process publication");
        destroy(f);
    }
    f = create_mutation("call $enter drop i32.const 0");
    check(f != NULL, "load unmatched libc mutation return fixture");
    if (f) {
        check(drive(f) == EXEC_ERROR_TRAP && !strcmp(f->error.message, "return during libc mutation"),
              "an invocation cannot return with an incomplete mutation");
        destroy(f);
    }
    f = create_mutation("call $leave");
    check(f != NULL, "load unbalanced libc mutation leave fixture");
    if (f) {
        check(drive(f) == EXEC_OK && f->result.i32 == -POSIX_EINVAL &&
              !native_store_mutation_active(&f->store), "unbalanced leave returns an error without underflow");
        destroy(f);
    }
}

static void test_mutation_limits_and_process_fairness(void) {
    fixture *f = create_mutation(
        "i32.const 64 local.set $i loop $enters call $enter drop "
        "local.get $i i32.const 1 i32.sub local.tee $i br_if $enters end "
        "i32.const 64 call $enter i32.store "
        "i32.const 64 local.set $i loop $leaves call $leave drop "
        "local.get $i i32.const 1 i32.sub local.tee $i br_if $leaves end "
        "i32.const 68 call $leave i32.store i32.const 64 i32.load");
    check(f != NULL, "load bounded libc mutation nesting fixture");
    if (f) {
        uint32_t value = 0;
        check(drive(f) == EXEC_OK && f->result.i32 == -POSIX_EOVERFLOW &&
              !native_store_mutation_active(&f->store) &&
              exec_memory_read(f->engine->memory, 68, &value, 4, &f->error) == EXEC_OK &&
              (int32_t)value == -POSIX_EINVAL,
              "nesting overflow preserves all outstanding scope levels and final leave does not underflow");
        destroy(f);
    }
    f = create_mutation("call $enter");
    check(f != NULL, "load unsupported raw mutation caller fixture");
    if (f) {
        native_store_active_capsule(&f->store)->is_application = 0;
        check(drive(f) == EXEC_OK && f->result.i32 == -POSIX_ENOSYS &&
              !native_store_mutation_active(&f->store), "raw contexts cannot acquire application mutation scopes");
        destroy(f);
    }
    f = create_mutation(
        "global.get $shared if (result i32) "
        "i32.const 20000 local.set $i loop $child local.get $i i32.const 1 i32.sub "
        "local.tee $i br_if $child end i32.const 23 else call $enter drop "
        "i32.const 40000 local.set $i loop $parent local.get $i i32.const 1 i32.sub "
        "local.tee $i br_if $parent end call $leave drop i32.const 7 end");
    check(f != NULL, "load process fairness during libc mutation fixture");
    if (!f) return;
    int child = 0;
    check(native_store_fork_process(&f->store, &child) == 0, "fork peer process before entering libc mutation");
    native_process_capsule *parent = native_store_active_capsule(&f->store);
    native_process_capsule *peer = native_store_process_capsule(&f->store, child);
    if (!peer || !peer->engine) { destroy(f); return; }
    peer->is_application = 1;
    peer->engine->globals[2]->value.i32 = 1;
    f->store.execution_control.pump_quantum_ns = 1;
    f->store.execution_control.pump_clock_now = pump_tick;
    f->store.execution_control.pump_clock_context = f;
    f->store.execution_control.remaining = 4095;
    exec_status status = EXEC_OK;
    unsigned peer_pumps = 0;
    for (unsigned i = 0; i < 256; i++) {
        status = drive(f);
        if (status != EXEC_YIELD) break;
        if (parent->initial_thread.mutation_depth && f->driver->selection.pid == child) peer_pumps++;
    }
    check(status == EXEC_ERROR_EXIT && !f->error.exit_code && f->result.i32 == 7 &&
          peer_pumps > 1 && f->store.processes[1].zombie && !parent->initial_thread.mutation_depth,
          "process-local mutation scopes preserve cross-process round-robin progress through host pumps");
    destroy(f);
}

static void test_cross_module_exceptions(void) {
    fixture *f = create_constructor_fixture();
    check(f != NULL, "mount cross-module exception fixture");
    if (!f) return;
    static const struct { const char *path; const char *wat; } libs[] = {
        {"/usr/lib/waste/shared-v1/exndep.so.wasm",
         "(module"
         " (import \"lifecycle\" \"yield_ctor\" (func $wait (result i32)))"
         " (tag $e (export \"e\") (param i32))"
         " (func $throw (export \"throw\") (param i32) (throw $e (local.get 0)))"
         " (func (export \"yield_throw\") (param i32)"
         "  (drop (call $wait)) (throw $e (local.get 0)))"
         " (func (export \"capture\") (param i32) (result exnref)"
         "  (block $c (result exnref)"
         "   (try_table (catch_all_ref $c) (call $throw (local.get 0)))"
         "   (unreachable)))"
         " (func (export \"read\") (param exnref) (result i32)"
         "  (block $c (result i32)"
         "   (try_table (catch $e $c) (throw_ref (local.get 0)))"
         "   (unreachable))))"},
        {"/usr/lib/exnimport.so.wasm",
         "(module"
         " (tag $e (import \"exndep\" \"e\") (param i32))"
         " (import \"exndep\" \"throw\" (func $throw (param i32)))"
         " (import \"exndep\" \"yield_throw\" (func $yield_throw (param i32)))"
         " (import \"lifecycle\" \"yield_ctor\" (func $wait (result i32)))"
         " (import \"exndep\" \"capture\" (func $capture (param i32) (result exnref)))"
         " (import \"exndep\" \"read\" (func $read (param exnref) (result i32)))"
         " (global $saved (mut exnref) (ref.null exn))"
         " (func (export \"catch_yielded\") (param i32) (result i32)"
         "  (block $c (result i32)"
         "   (try_table (catch $e $c) (call $yield_throw (local.get 0)))"
         "   (unreachable)))"
         " (func (export \"yield_ref\") (param i32) (result i32)"
         "  (local $r exnref)"
         "  (local.set $r (call $capture (local.get 0)))"
         "  (drop (call $wait))"
         "  (call $read (local.get $r)))"
         " (func (export \"save\") (param i32)"
         "  (global.set $saved (call $capture (local.get 0))))"
         " (func (export \"throw_saved\") (result i32)"
         "  (block $c (result i32)"
         "   (try_table (catch $e $c) (throw_ref (global.get $saved)))"
         "   (unreachable)))"
         " (func (export \"pass\") (param i32) (result i32)"
         "  (block $c (result exnref)"
         "   (try_table (catch_all_ref $c) (throw $e (local.get 0)))"
         "   (unreachable))"
         "  (call $read)))"},
        {"/usr/lib/exnsolo.so.wasm",
         "(module"
         " (tag $priv (param i32))"
         " (func (export \"throw\") (param i32) (throw $priv (local.get 0)))"
         " (func (export \"capture\") (param i32) (result exnref)"
         "  (block $c (result exnref)"
         "   (try_table (catch_all_ref $c) (throw $priv (local.get 0)))"
         "   (unreachable))))"},
        {"/usr/lib/exnholder.so.wasm",
         "(module"
         " (import \"env\" \"__indirect_function_table\" (table 2 funcref))"
         " (type $thrower (func (param i32)))"
         " (tag $own (param i32))"
         " (global $saved (mut exnref) (ref.null exn))"
         " (func (export \"capture_indirect\") (result exnref)"
         "  (block $c (result exnref)"
         "   (try_table (catch_all_ref $c)"
         "    (i32.const 77) (i32.const 1) (call_indirect (type $thrower)))"
         "   (unreachable)))"
         " (func (export \"own_catch\") (param exnref) (result i32)"
         "  (block $all"
         "   (try_table (catch_all $all)"
         "    (block $typed (result i32)"
         "     (try_table (catch $own $typed) (throw_ref (local.get 0)))"
         "     (unreachable)) (return)))"
         "  (i32.const 1))"
         " (func (export \"store\") (param exnref) (global.set $saved (local.get 0)))"
         " (func (export \"rethrow\") (result i32)"
         "  (block $c"
         "   (try_table (catch_all $c) (throw_ref (global.get $saved)))"
         "   (unreachable))"
         "  (i32.const 1)))"},
        {"/usr/lib/exn-tag-limit.so.wasm", "(module (tag (export \"tag\") (param i32)))"},
    };
    int mounted = 1;
    for (unsigned i = 0; mounted && i < sizeof(libs) / sizeof(*libs); i++)
        mounted = mount_fixture_library(f, libs[i].path, libs[i].wat);
    check(mounted, "mount cross-module exception DSOs");
    if (!mounted) { destroy(f); return; }

    check(native_store_load_library(&f->store, "/usr/lib/exnimport.so.wasm",
                                    &f->error) == 0,
          "load consumer DSO with imported tag and exnref calls");
    native_process_capsule *capsule = native_store_active_capsule(&f->store);
    waste_exec_engine *importer = capsule && capsule->loaded_library_count >= 2 ?
        capsule->loaded_libraries[1].engine : NULL;
    uint32_t save_fn = 0, throw_saved_fn = 0, pass_fn = 0;
    check(importer &&
          exec_find_export(importer, "save", &save_fn, &f->error) == EXEC_OK &&
          exec_find_export(importer, "throw_saved", &throw_saved_fn, &f->error) == EXEC_OK &&
          exec_find_export(importer, "pass", &pass_fn, &f->error) == EXEC_OK,
          "resolve cross-module exception DSO exports");
    wasm_value arg = i32_value(91), out = {0};
    int out_count = 0;
    check(exec_invoke(importer, save_fn, &arg, 1, NULL, NULL, &f->error) == EXEC_OK &&
          exec_invoke(importer, throw_saved_fn, NULL, 0, &out, &out_count, &f->error) == EXEC_OK &&
          out_count == 1 && out.i32 == 91,
          "DSO captures provider exnref and rethrows into imported tag catch");
    arg = i32_value(42);
    check(exec_invoke(importer, pass_fn, &arg, 1, &out, &out_count, &f->error) == EXEC_OK &&
          out_count == 1 && out.i32 == 42,
          "DSO captures imported-tag exnref and passes it back to provider");

    static const char *resumable[] = {"catch_yielded", "yield_ref"};
    for (unsigned i = 0; i < sizeof(resumable) / sizeof(*resumable); i++) {
        uint32_t fn = 0;
        check(exec_find_export(importer, resumable[i], &fn, &f->error) == EXEC_OK,
              "find resumable cross-module exception entry");
        f->yield_ctor_wait = 1;
        f->yield_ctor_released = 0;
        arg = i32_value(600 + i);
        memset(&f->error, 0, sizeof(f->error));
        check(exec_invoke(importer, fn, &arg, 1, &out, &out_count, &f->error) == EXEC_YIELD,
              "suspend imported throw or retained exnref before cross-module return");
        memset(&f->error, 0, sizeof(f->error));
        check(exec_invoke(importer, fn, &arg, 1, &out, &out_count, &f->error) == EXEC_YIELD,
              "repeated suspension preserves pending catch and exnref locals");
        f->yield_ctor_released = 1;
        memset(&f->error, 0, sizeof(f->error));
        check(exec_invoke(importer, fn, &arg, 1, &out, &out_count, &f->error) == EXEC_OK &&
              out_count == 1 && out.i32 == (int32_t)(600 + i),
              "resume cross-module catch with exact payload and provider identity");
    }

    int child = 0;
    check(native_store_fork_process(&f->store, &child) == 0 &&
          native_store_clone_process_graph(&f->store, 1, child) == 0 &&
          native_store_set_active_process(&f->store, child) == 0,
          "fork process while DSO global retains cross-module exnref");
    native_process_capsule *child_capsule = native_store_active_capsule(&f->store);
    waste_exec_engine *child_importer = child_capsule &&
        child_capsule->loaded_library_count >= 2 ?
        child_capsule->loaded_libraries[1].engine : NULL;
    check(child_importer && child_importer != importer &&
          exec_invoke(child_importer, throw_saved_fn, NULL, 0, &out, &out_count, &f->error) == EXEC_OK &&
          out_count == 1 && out.i32 == 91,
          "fork child resolves inherited cross-module exnref and rebound tag");
    arg = i32_value(105);
    check(exec_invoke(child_importer, save_fn, &arg, 1, NULL, NULL, &f->error) == EXEC_OK &&
          exec_invoke(child_importer, throw_saved_fn, NULL, 0, &out, &out_count, &f->error) == EXEC_OK &&
          out_count == 1 && out.i32 == 105,
          "fork child creates independent exnref after fork");

    int grandchild = 0;
    check(native_store_fork_process(&f->store, &grandchild) == 0 &&
          native_store_clone_process_graph(&f->store, child, grandchild) == 0 &&
          native_store_set_active_process(&f->store, child) == 0 &&
          native_store_exit_process(&f->store, 0) == 0 &&
          native_store_set_active_process(&f->store, 1) == 0,
          "fork grandchild then exit intermediate parent");
    int reaped_status = -1;
    check(native_store_wait_process(&f->store, child, 0, &reaped_status) == child,
          "reap intermediate parent process");
    check(exec_invoke(importer, throw_saved_fn, NULL, 0, &out, &out_count, &f->error) == EXEC_OK &&
          out_count == 1 && out.i32 == 91,
          "parent exnref remains isolated after child update and exit");
    check(native_store_set_active_process(&f->store, grandchild) == 0,
          "switch to grandchild after intermediate parent was freed");
    native_process_capsule *grand_capsule = native_store_active_capsule(&f->store);
    waste_exec_engine *grand_importer = grand_capsule &&
        grand_capsule->loaded_library_count >= 2 ?
        grand_capsule->loaded_libraries[1].engine : NULL;
    check(grand_importer &&
          exec_invoke(grand_importer, throw_saved_fn, NULL, 0, &out, &out_count, &f->error) == EXEC_OK &&
          out_count == 1 && out.i32 == 105,
          "grandchild exnref remains valid after intermediate parent is freed");

    check(native_store_set_active_process(&f->store, 1) == 0 &&
          native_store_load_library(&f->store, "/usr/lib/exnsolo.so.wasm", &f->error) == 0 &&
          native_store_load_library(&f->store, "/usr/lib/exnholder.so.wasm", &f->error) == 0,
          "load independent exnref producer and holder DSOs");
    uint32_t solo_index = UINT32_MAX, holder_index = UINT32_MAX;
    for (uint32_t i = 0; i < capsule->loaded_library_count; i++) {
        if (!strcmp(capsule->loaded_libraries[i].path, "/usr/lib/exnsolo.so.wasm"))
            solo_index = i;
        if (!strcmp(capsule->loaded_libraries[i].path, "/usr/lib/exnholder.so.wasm"))
            holder_index = i;
    }
    waste_exec_engine *solo = solo_index != UINT32_MAX ?
        capsule->loaded_libraries[solo_index].engine : NULL;
    waste_exec_engine *holder = holder_index != UINT32_MAX ?
        capsule->loaded_libraries[holder_index].engine : NULL;
    uint32_t solo_capture = 0, holder_store = 0, holder_rethrow = 0;
    uint32_t solo_throw = 0, holder_indirect = 0, holder_catch = 0;
    wasm_value tagged = {0};
    check(solo && holder &&
          exec_find_export(solo, "throw", &solo_throw, &f->error) == EXEC_OK &&
          exec_find_export(holder, "capture_indirect", &holder_indirect, &f->error) == EXEC_OK &&
          exec_find_export(holder, "own_catch", &holder_catch, &f->error) == EXEC_OK,
          "find indirect throw and independent typed catch");
    f->engine->tables[0]->elements[1] = (exec_table_element){solo, solo_throw,
        WASM_VALTYPE_FUNCREF, WASM_VALTYPE_FUNCREF};
    check(exec_invoke(holder, holder_indirect, NULL, 0, &tagged, &out_count, &f->error) == EXEC_OK &&
          out_count == 1 && exception_owner_raw(&tagged) == holder,
          "catching a raw indirect throw allocates a receiver-owned exception");
    wasm_value captured = {0};
    int captured_count = 0;
    arg = i32_value(77);
    check(solo && holder &&
          exec_find_export(solo, "capture", &solo_capture, &f->error) == EXEC_OK &&
          exec_find_export(holder, "store", &holder_store, &f->error) == EXEC_OK &&
          exec_find_export(holder, "rethrow", &holder_rethrow, &f->error) == EXEC_OK &&
          exec_invoke(solo, solo_capture, &arg, 1, &captured, &captured_count, &f->error) == EXEC_OK &&
          captured_count == 1 &&
          exec_invoke(holder, holder_store, &captured, 1, NULL, NULL, &f->error) == EXEC_OK &&
          native_store_unload_library(&f->store, solo_index) == 0 &&
          !capsule->loaded_libraries[solo_index].engine,
          "unload producer DSO while holder retains its exnref");
    check(exec_invoke(holder, holder_rethrow, NULL, 0, &out, &out_count, &f->error) == EXEC_ERROR_TRAP &&
          strcmp(f->error.message, "invalid exception reference") == 0,
          "rethrowing an exnref whose producer DSO was unloaded traps safely without UAF");
    memset(&f->error, 0, sizeof(f->error));
    check(exec_invoke(holder, holder_catch, &tagged, 1, &out, &out_count, &f->error) == EXEC_OK &&
          out_count == 1 && out.i32 == 1,
          "receiver-owned exception survives retirement of its private tag provider");
    exec_exception_object *tagged_object = exception_object(holder, &tagged);
    check(tagged_object != NULL && tagged_object->tag_identity != holder->tags[0]->identity,
          "captured private tag retains a distinct nonrecycled identity");
    if (tagged_object) tagged_object->tag = holder->tags[0];
    check(exec_invoke(holder, holder_catch, &tagged, 1, &out, &out_count, &f->error) == EXEC_OK &&
          out_count == 1 && out.i32 == 1,
          "recycled tag address cannot match an unrelated typed catch");
    int orphan_child = 0;
    check(native_store_fork_process(&f->store, &orphan_child) == 0 &&
          native_store_clone_process_graph(&f->store, 1, orphan_child) == 0 &&
          native_store_set_active_process(&f->store, orphan_child) == 0,
          "fork after a receiver captured a retired provider's private tag");
    native_process_capsule *orphan_capsule = native_store_active_capsule(&f->store);
    waste_exec_engine *orphan_holder = orphan_capsule &&
        holder_index < orphan_capsule->loaded_library_count ?
        orphan_capsule->loaded_libraries[holder_index].engine : NULL;
    check(orphan_holder &&
          exec_invoke(orphan_holder, holder_catch, &tagged, 1, &out, &out_count, &f->error) == EXEC_OK &&
          out_count == 1 && out.i32 == 1,
          "fork preserves captured tag identity independently of retired producer storage");
    check(native_store_exit_process(&f->store, 0) == 0 &&
          native_store_set_active_process(&f->store, 1) == 0 &&
          native_store_wait_process(&f->store, orphan_child, 0, &reaped_status) == orphan_child,
          "reap child without retiring the parent's receiver-owned exception");
    memset(&f->error, 0, sizeof(f->error));
    check(native_store_load_library(&f->store, "/usr/lib/exnsolo.so.wasm", &f->error) == 0,
          "reload exception producer after retirement");
    solo = NULL;
    for (uint32_t i = 0; i < capsule->loaded_library_count; i++)
        if (!strcmp(capsule->loaded_libraries[i].path, "/usr/lib/exnsolo.so.wasm"))
            solo = capsule->loaded_libraries[i].engine;
    wasm_value fresh = {0};
    arg = i32_value(88);
    check(solo && exec_find_export(solo, "capture", &solo_capture, &f->error) == EXEC_OK &&
          exec_invoke(solo, solo_capture, &arg, 1, &fresh, &captured_count, &f->error) == EXEC_OK &&
          captured_count == 1 && fresh.ref != captured.ref,
          "fresh producer exception IDs cannot alias retired IDs");
    /* Model allocator address reuse deterministically in both allocators:
     * the old reference now names the replacement live engine address, but
     * must not resolve the replacement's first exception object. */
    wasm_value recycled = captured;
    set_exception_owner(&recycled, solo);
    check(exec_invoke(holder, holder_store, &recycled, 1, NULL, NULL, &f->error) == EXEC_OK &&
          exec_invoke(holder, holder_rethrow, NULL, 0, &out, &out_count, &f->error) == EXEC_ERROR_TRAP &&
          !strcmp(f->error.message, "invalid exception reference"),
          "recycled producer address cannot resurrect a stale exception");
    memset(&f->error, 0, sizeof(f->error));
    check(exec_invoke(holder, holder_store, &fresh, 1, NULL, NULL, &f->error) == EXEC_OK &&
          exec_invoke(holder, holder_rethrow, NULL, 0, &out, &out_count, &f->error) == EXEC_OK &&
          out_count == 1 && out.i32 == 1,
          "fresh exception remains usable after stale-address rejection");
    uint32_t cursor = f->store.execution_control.exception_reference_cursor;
    uint32_t objects = solo->exception_object_count;
    f->store.execution_control.exception_reference_cursor = UINT32_C(0x3ffffffe);
    fresh = i32_value(123);
    check(exec_invoke(solo, solo_capture, &arg, 1, &fresh, &captured_count, &f->error) == EXEC_ERROR_RESOURCE &&
          solo->exception_object_count == objects && fresh.type == WASM_VALTYPE_I32 && fresh.i32 == 123 &&
          f->store.execution_control.exception_reference_cursor == UINT32_C(0x3ffffffe),
          "exception ID exhaustion fails without wrapping or publishing an object/result");
    memset(&f->error, 0, sizeof(f->error));
    uint32_t libraries = capsule->loaded_library_count;
    check(native_store_load_library(&f->store, "/usr/lib/exn-tag-limit.so.wasm", &f->error) != 0 &&
          f->error.status == EXEC_ERROR_RESOURCE && capsule->loaded_library_count == libraries &&
          f->store.execution_control.exception_reference_cursor == UINT32_C(0x3ffffffe),
          "tag identity exhaustion rolls back loading without wrapping or publishing a library");
    f->store.execution_control.exception_reference_cursor = cursor;
    memset(&f->error, 0, sizeof(f->error));
    check(native_store_load_library(&f->store, "/usr/lib/exn-tag-limit.so.wasm", &f->error) == 0,
          "valid tag admission succeeds after an exhausted load was rejected");
    destroy(f);
}

int main(void) {
    test_message_queues();
    test_posix_message_queues();
    test_asynchronous_io();
    test_io_results();
    test_loader_fork_admission();
    test_late_library_tls_failures();
    test_late_library_tls_alias();
    test_late_library_tls_exec();
    test_late_library_tls();
    test_cross_module_exceptions();
    test_file_mapping_reclamation();
    test_file_mapping_faults();
    test_thread_info();
    test_memory_budget();
    test_checked_memory_read();
    test_spawn_ownership();
    test_thread_signal_queues();
    test_kernel_signal_wait();
    test_kernel_signal_metadata();
    test_process_signal_metadata();
    test_pselect_delivery_mask();
    test_scalar_ownership();
    test_once_barrier();
    test_library_teardown_failure();
    test_stopped_process_library_reclamation();
    test_library_dependency_lifetime();
    test_library_cycle_reclamation();
    test_library_cycle_guards();
    test_library_cycle_fork();
    test_library_cycle_teardown();
    test_library_cycle_capacity();
    test_library_cycle_parent();
    test_library_cycle_outside_release();
    test_library_cycle_abandoned();
    test_callback_home_dso();
    test_exit_callback_scope();
    test_constructor_ownership();
    test_resumable_library_destructor();
    test_library_group_validation();
    test_library_start_boundary();
    test_library_group_link_rollback();
    test_library_group_forward_bindings();
    test_resumable_dependency_destructor(0);
    test_resumable_dependency_destructor(1);
    test_cancelled_dependency_destructor(0, 0);
    test_cancelled_dependency_destructor(1, 0);
    test_cancelled_dependency_destructor(0, 1);
    test_resume_interrupted_close(0, RESUME_CLOSE);
    test_resume_interrupted_close(1, RESUME_CLOSE);
    test_resume_interrupted_close(0, RESUME_CLOSE_WITH_ACTIVE_CALL);
    test_resume_interrupted_close(1, CANCEL_RESUMED_CLOSE);
    test_resume_interrupted_close(1, CANCEL_AFTER_GROUP_RELEASE);
    test_abandoned_library_destructor();
    test_resumable_library_constructor();
    test_startup_global_group();
    test_resumable_dependency_constructor();
    test_overlapping_library_plans();
    test_competing_constructor_loads(2, 0, -1);
    test_competing_constructor_loads(3, 0, -1);
    test_competing_constructor_loads(2, 1, -1);
    test_competing_constructor_loads(3, 0, 2);
    test_competing_constructor_loads(3, 0, 1);
    test_competing_constructor_loads(2, 0, 0);
    test_abandoned_library_initializer();
    test_cancelled_library_initializer(0);
    test_cancelled_library_initializer(1);
    test_thread_finalizer_v2();
    test_finalizer_cancellation();
    test_thread_finalization();
    test_callback_pins();
    test_callback_unload();
    test_mutation_limits_and_process_fairness();
    test_mutation_scopes();
    test_live_join();
    test_exit_and_detach();
    test_worker_result_without_host_output();
    test_join_ownership();
    test_process_termination();
    test_process_thread_fairness();
    test_sched_yield();
    test_declared_library_cycle();
    test_weak_pic_imports();
    test_executable_legacy_alias();
    test_default_lookup();
    test_dylink_metadata();
    test_library_region_alignment();
    test_got_table_admission();
    test_group_table_admission();
    test_executable_got_start();
    test_startup_table_profile();
    test_relocation_export_validation();
    test_dependency_lookup_bounds();
    test_retired_provider();
    test_task_limits();
    test_mapping_replacement();
    test_thread_budget();
    test_exec_threads();
    test_exec_handler_threads();
    test_exec_namespace();
    test_pid_exhaustion();
    test_atomic_waits();
    test_atomic_signal_delivery();
    test_atomic_signal_jump();
    test_word_waits();
    test_memory_profiles();
    test_module_tls_contexts();
    test_compiled_tls_contexts();
    test_thread_checkpoint_boundary();
    test_owned_thread_storage();
    test_storage_transitions();
    test_storage_wait_identity();
    test_automatic_tls_creation();
    test_pending_tls_lifetime();
    test_automatic_tls_interruptions();
    test_automatic_tls_rejection();
    test_main_tls_startup();
    fprintf(stderr, "C-engine thread lifecycle: %d checks, %d failures\n", checks, failures);
    return failures != 0;
}
