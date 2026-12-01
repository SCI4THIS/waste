#include "../../engine/test/thread-fixture.h"
#include "allocation-faults.h"
#include "../../engine/test/java-runtime/scalar-fixture.h"
#include "../../engine/test/java-runtime/spawn-fixture.h"
#include "../../engine/test/memory-probe-fixture.h"
#include "../../engine/test/thread-info-fixture.h"
#include "../../engine/test/late-tls-fixture.h"
#include "../../engine/test/io-result-fixture.h"
#include "../../engine/test/message-queue-fixture.h"
#include "../../engine/test/aio-fixture.h"

static size_t aio_admission_failure(size_t fault, unsigned kind) {
    fixture *f = create("i32.const 0", "local.get $n");
    check(f != NULL, "create asynchronous request allocation fixture");
    if (!f) return 0;
    int fd = io_result_file(f);
    uint32_t operation = kind == 0 ? WASTE_AIO_READ : kind == 1 ? WASTE_AIO_WRITE : WASTE_AIO_FSYNC;
    check(fd >= 0 && aio_control(f, 64, fd, 1024, 4) &&
        exec_memory_write(f->engine->memory, 1024, "wxyz", 4, &f->error) == EXEC_OK,
        "prepare real AIO file and copied request metadata");
    int references = f->store.kernel->fds[fd].ofd->ref_count;
    fault_begin(fault);
    exec_status status = aio_call(f, operation, 64, kind == 2 ? WASTE_AIO_SYNC : 0, 0, 0);
    fault_end();
    size_t points = fault_index;
    if (fault != SIZE_MAX) {
        check(fault_injected && status == EXEC_OK && f->result.i32 == -POSIX_EAGAIN &&
            posix_kernel_aio_error(f->store.kernel, 64) == -POSIX_EINVAL &&
            f->store.kernel->fds[fd].ofd->ref_count == references,
            "every request/payload allocation refusal leaves no registry entry or description pin");
        uint8_t observed[4];
        check(posix_kernel_pread(f->store.kernel, fd, observed, 4, 0) == 4 && !memcmp(observed, "abcd", 4),
            "failed asynchronous admission performs no file operation");
        status = aio_call(f, operation, 64, kind == 2 ? WASTE_AIO_SYNC : 0, 0, 0);
    }
    check(status == EXEC_OK && !f->result.i32, "AIO admission retries without consuming a failed registry slot");
    guest_posix_aio_pump(f->store.kernel, f->engine->memory);
    check(posix_kernel_aio_error(f->store.kernel, 64) == 0 &&
        posix_kernel_aio_return(f->store.kernel, 64) == (kind == 2 ? 0 : 4) &&
        f->store.kernel->fds[fd].ofd->ref_count == references,
        "successful request publishes its result and releases transfer ownership before return collection");
    destroy(f);
    check(!fault_live, "AIO request teardown releases all tracked admission storage");
    return points;
}
static size_t aio_output_failure(size_t fault, int crossing) {
    fixture *f = create("i32.const 0", "local.get $n");
    check(f != NULL, "create asynchronous output allocation fixture");
    if (!f) return 0;
    int descriptors[2], child = 0;
    uint64_t base = UINT64_C(0x90000000), mapped = 0;
    uint32_t address = (uint32_t)(base + (crossing ? EXEC_PAGE_SIZE - 2 : 64));
    uint8_t sentinel[4] = {0xcc, 0xcc, 0xcc, 0xcc}, observed[4];
    native_process_capsule *parent = native_store_active_capsule(&f->store);
    check(!posix_kernel_pipe(f->store.kernel, descriptors) &&
        !native_process_capsule_mmap_range(parent, base, 2 * EXEC_PAGE_SIZE, 3, EXEC_MEMORY_MAPPING_FIXED_NOREPLACE, &mapped) &&
        exec_memory_write(f->engine->memory, address, sentinel, 4, &f->error) == EXEC_OK &&
        aio_control(f, 64, descriptors[0], address, 4) &&
        aio_call(f, WASTE_AIO_READ, 64, 0, 0, 0) == EXEC_OK && !f->result.i32 &&
        !native_store_fork_process(&f->store, &child) && posix_kernel_write(f->store.kernel, descriptors[1], "abcd", 4) == 4,
        "prepare a ready pipe request and fork-private AIO output pages");
    fault_begin(fault);
    guest_posix_aio_pump(f->store.kernel, f->engine->memory);
    fault_end();
    size_t points = fault_index;
    if (fault != SIZE_MAX) {
        check(fault_injected && posix_kernel_aio_error(f->store.kernel, 64) == POSIX_ENOMEM &&
            f->store.kernel->fds[descriptors[0]].ofd->pipe->length == 4 &&
            exec_memory_read(f->engine->memory, address, observed, 4, &f->error) == EXEC_OK && !memcmp(observed, sentinel, 4),
            "AIO output preparation refusal completes with ENOMEM without bytes or pipe consumption");
        check(posix_kernel_aio_return(f->store.kernel, 64) == -POSIX_ENOMEM &&
            aio_call(f, WASTE_AIO_READ, 64, 0, 0, 0) == EXEC_OK && !f->result.i32,
            "the failed result is collected once and its control block can submit a new request");
        guest_posix_aio_pump(f->store.kernel, f->engine->memory);
    }
    check(posix_kernel_aio_error(f->store.kernel, 64) == 0 && posix_kernel_aio_return(f->store.kernel, 64) == 4 &&
        io_result_word(f, address, 0, 4) == UINT32_C(0x64636261) && !f->store.kernel->fds[descriptors[0]].ofd->pipe->length,
        "AIO retry consumes the original pipe bytes once and publishes the complete output");
    native_process_capsule *peer = native_store_process_capsule(&f->store, child);
    check(peer && exec_memory_read(peer->engine->memory, address, observed, 4, &f->error) == EXEC_OK && !memcmp(observed, sentinel, 4),
        "a parent AIO completion preserves the child's output backing");
    destroy(f);
    check(!fault_live, "AIO output teardown releases every tracked COW allocation");
    return points;
}

static size_t mqueue_admission_failure(size_t fault, unsigned kind) {
    fixture *f = create("i32.const 0", "local.get $n");
    check(f != NULL, "create named-queue admission allocation fixture");
    if (!f) return 0;
    posix_mqueue_attr attr = {.maxmsg = 1, .msgsize = 8}, observed;
    int descriptor = kind ? posix_kernel_mq_open(f->store.kernel, "/fault", POSIX_O_CREAT | POSIX_O_RDWR, 0600, &attr) : 64;
    const uint8_t name[] = "/fault";
    uint8_t wire[WASTE_MQ_ATTR_BYTES] = {0}; wire[4] = 1; wire[8] = 8;
    check(exec_memory_write(f->engine->memory, 64, name, sizeof(name), &f->error) == EXEC_OK &&
        exec_memory_write(f->engine->memory, 128, wire, sizeof(wire), &f->error) == EXEC_OK,
        "prepare named-queue creation record and send payload");
    if (kind == 2) check(!posix_kernel_mq_send(f->store.kernel, descriptor, name, 1, 0, NULL),
        "fill named queue before pending-send allocation");
    fault_begin(fault);
    exec_status status = kind ? mqueue_call(f, WASTE_MQ_SEND, descriptor, 64, 1, 7, 0, 0) :
        mqueue_call(f, WASTE_MQ_OPEN, 64, 128, POSIX_O_CREAT | POSIX_O_RDWR, 0600, 0, 0);
    fault_end();
    size_t points = fault_index;
    if (fault != SIZE_MAX) {
        check(fault_injected && status == EXEC_OK && f->result.i32 == -POSIX_ENOMEM &&
            !posix_kernel_wait_active(f->store.kernel), "named queue allocation refusal publishes no wait");
        if (!kind) check(posix_kernel_mq_open(f->store.kernel, "/fault", POSIX_O_RDWR, 0, NULL) == -POSIX_ENOENT,
            "failed open publishes neither a name nor a description");
        else check(!posix_kernel_mq_getsetattr(f->store.kernel, descriptor, NULL, &observed) &&
            observed.curmsgs == (kind == 2), "failed send preserves the preexisting queue contents");
        status = kind ? mqueue_call(f, WASTE_MQ_SEND, descriptor, 64, 1, 7, 0, 0) :
            mqueue_call(f, WASTE_MQ_OPEN, 64, 128, POSIX_O_CREAT | POSIX_O_RDWR, 0600, 0, 0);
    }
    if (!kind) check(status == EXEC_OK && f->result.i32 == 0, "failed open retry reuses the unconsumed descriptor slot");
    else if (kind == 1) check(status == EXEC_OK && !f->result.i32 &&
        !posix_kernel_mq_getsetattr(f->store.kernel, descriptor, NULL, &observed) && observed.curmsgs == 1,
        "failed send retry publishes one complete message");
    else {
        check(status == EXEC_YIELD && posix_kernel_thread(f->store.kernel)->wait.mqueue_pending,
            "blocked send retry owns one copied payload");
        posix_kernel_cancel_wait(f->store.kernel);
        check(!fault_live, "canceling the admitted send releases all tracked pending storage");
    }
    destroy(f);
    check(!fault_live, "named queue admission teardown releases every tracked allocation");
    return points;
}

static size_t mqueue_output_failure(size_t fault, int crossing) {
    fixture *f = create("i32.const 0", "local.get $n");
    check(f != NULL, "create named-queue receive allocation fixture");
    if (!f) return 0;
    posix_mqueue_attr attr = {.maxmsg = 1, .msgsize = 8};
    int descriptor = posix_kernel_mq_open(f->store.kernel, "/cow", POSIX_O_CREAT | POSIX_O_RDWR, 0600, &attr), child = 0;
    uint64_t base = UINT64_C(0x90000000), mapped = 0;
    uint32_t address = (uint32_t)(base + (crossing ? EXEC_PAGE_SIZE - 2 : 64));
    uint32_t priority = (uint32_t)(base + 2 * EXEC_PAGE_SIZE + 64);
    uint8_t sentinel[4] = {0xcc, 0xcc, 0xcc, 0xcc}, observed[4];
    native_process_capsule *parent = native_store_active_capsule(&f->store);
    check(descriptor >= 0 && !posix_kernel_mq_send(f->store.kernel, descriptor, (const uint8_t *)"abcd", 4, 7, NULL) &&
        !native_process_capsule_mmap_range(parent, base, 3 * EXEC_PAGE_SIZE, 3, EXEC_MEMORY_MAPPING_FIXED_NOREPLACE, &mapped) &&
        exec_memory_write(f->engine->memory, address, sentinel, 4, &f->error) == EXEC_OK &&
        exec_memory_write(f->engine->memory, priority, sentinel, 4, &f->error) == EXEC_OK &&
        !native_store_fork_process(&f->store, &child), "prepare payload/priority COW output on independent fork pages");
    fault_begin(fault);
    exec_status status = mqueue_call(f, WASTE_MQ_RECEIVE, descriptor, address, 8, 0, priority, 0);
    fault_end();
    size_t points = fault_index;
    if (fault != SIZE_MAX) {
        check(fault_injected && status == EXEC_OK && f->result.i32 == -POSIX_ENOMEM &&
            exec_memory_read(f->engine->memory, address, observed, 4, &f->error) == EXEC_OK && !memcmp(observed, sentinel, 4) &&
            exec_memory_read(f->engine->memory, priority, observed, 4, &f->error) == EXEC_OK && !memcmp(observed, sentinel, 4) &&
            !posix_kernel_mq_getsetattr(f->store.kernel, descriptor, NULL, &attr) && attr.curmsgs == 1,
            "any payload/priority output allocation refusal leaves both spans and queue unchanged");
        status = mqueue_call(f, WASTE_MQ_RECEIVE, descriptor, address, 8, 0, priority, 0);
    }
    check(status == EXEC_OK && f->result.i32 == 4 &&
        io_result_word(f, address, 0, 4) == UINT32_C(0x64636261) && io_result_word(f, priority, 0, 4) == 7,
        "named receive retries with its original complete payload and priority");
    native_process_capsule *peer = native_store_process_capsule(&f->store, child);
    check(peer && exec_memory_read(peer->engine->memory, address, observed, 4, &f->error) == EXEC_OK && !memcmp(observed, sentinel, 4) &&
        exec_memory_read(peer->engine->memory, priority, observed, 4, &f->error) == EXEC_OK && !memcmp(observed, sentinel, 4),
        "named receive leaves the fork peer's two output spans unchanged");
    destroy(f);
    check(!fault_live, "named receive teardown frees all tracked COW backing");
    return points;
}

static size_t message_admission_failure(size_t fault, unsigned kind) {
    fixture *f = create("i32.const 0", "local.get $n");
    check(f != NULL, "create queue admission allocation fixture");
    if (!f) return 0;
    int id = kind ? posix_kernel_msgget(f->store.kernel, 123, WASTE_IPC_CREAT | 0600) : 123;
    posix_message_info info = {0};
    uint8_t bytes[] = {4, 0, 0, 0, 'a', 'b', 'c', 'd'};
    check(exec_memory_write(f->engine->memory, 64, bytes, sizeof(bytes), &f->error) == EXEC_OK,
          "prepare queue admission payload");
    if (kind == 2) {
        check(!posix_kernel_msgctl(f->store.kernel, id, WASTE_IPC_STAT, &info), "query queue before blocked admission");
        info.capacity = 0;
        check(!posix_kernel_msgctl(f->store.kernel, id, WASTE_IPC_SET, &info), "force send enrollment without allocating a message first");
    }
    fault_begin(fault);
    exec_status status = message_call(f, kind ? WASTE_MESSAGE_SEND : WASTE_MESSAGE_GET, id,
        kind ? 64 : 0, kind ? 4 : 0, 0, kind ? 0 : WASTE_IPC_CREAT | 0600);
    fault_end();
    size_t points = fault_index;
    if (fault != SIZE_MAX) {
        check(fault_injected && status == EXEC_OK && f->result.i32 == -POSIX_ENOMEM &&
              !posix_kernel_wait_active(f->store.kernel) && !posix_kernel_thread(f->store.kernel)->wait.message_pending,
              "queue/payload allocation refusal leaves no wait or provisional payload");
        if (kind) check(!posix_kernel_msgctl(f->store.kernel, id, WASTE_IPC_STAT, &info) && !info.count,
                        "failed send cannot publish a partial message");
        status = message_call(f, kind ? WASTE_MESSAGE_SEND : WASTE_MESSAGE_GET, id,
            kind ? 64 : 0, kind ? 4 : 0, 0, kind ? 0 : WASTE_IPC_CREAT | 0600);
    }
    if (!kind) {
        check(status == EXEC_OK && f->result.i32 == 1 && posix_kernel_msgget(f->store.kernel, 123, 0) == 1,
              "queue creation retries without consuming an ID or namespace slot on refusal");
    } else if (kind == 1) {
        check(status == EXEC_OK && !f->result.i32 &&
              !posix_kernel_msgctl(f->store.kernel, id, WASTE_IPC_STAT, &info) && info.count == 1 && info.bytes == 4,
              "send retry publishes one complete owned message");
    } else {
        check(status == EXEC_YIELD && posix_kernel_thread(f->store.kernel)->wait.message_pending,
              "blocked send retry publishes exactly one copied pending payload");
        posix_kernel_cancel_wait(f->store.kernel);
        check(!posix_kernel_wait_active(f->store.kernel) && !fault_live,
              "cancelling a parked send frees all tracked provisional storage");
    }
    destroy(f);
    check(!fault_live, "queue admission teardown releases every tracked allocation");
    return points;
}

static size_t message_output_failure(size_t fault, int crossing) {
    fixture *f = create("i32.const 0", "local.get $n");
    check(f != NULL, "create queue receive COW allocation fixture");
    if (!f) return 0;
    int id = posix_kernel_msgget(f->store.kernel, 0, 0600), child = 0;
    uint64_t base = UINT64_C(0x90000000), mapped = 0;
    uint32_t address = (uint32_t)(base + (crossing ? EXEC_PAGE_SIZE - 2 : 64));
    uint8_t sentinel[8]; memset(sentinel, 0xcc, sizeof(sentinel));
    uint8_t observed[8];
    native_process_capsule *parent = native_store_active_capsule(&f->store);
    check(id > 0 && !posix_kernel_msgsnd(f->store.kernel, id, (const uint8_t *)"abcd", 4, 7, 0) &&
          !native_process_capsule_mmap_range(parent, base, 2 * EXEC_PAGE_SIZE, 3,
              EXEC_MEMORY_MAPPING_FIXED_NOREPLACE, &mapped) &&
          exec_memory_write(f->engine->memory, address, sentinel, sizeof(sentinel), &f->error) == EXEC_OK &&
          !native_store_fork_process(&f->store, &child), "prepare shared queue and fork-private receive pages");
    fault_begin(fault);
    exec_status status = message_call(f, WASTE_MESSAGE_RECEIVE, id, address, 4, 0, 0);
    fault_end();
    size_t points = fault_index;
    if (fault != SIZE_MAX) {
        posix_message_info info;
        check(fault_injected && status == EXEC_OK && f->result.i32 == -POSIX_ENOMEM &&
              exec_memory_read(f->engine->memory, address, observed, sizeof(observed), &f->error) == EXEC_OK &&
              !memcmp(observed, sentinel, sizeof(sentinel)) &&
              !posix_kernel_msgctl(f->store.kernel, id, WASTE_IPC_STAT, &info) && info.count == 1,
              "receive allocation refusal preserves guest output and the queued message");
        status = message_call(f, WASTE_MESSAGE_RECEIVE, id, address, 4, 0, 0);
    }
    check(status == EXEC_OK && f->result.i32 == 4 &&
          io_result_word(f, address, 0, 4) == 7 && io_result_word(f, address, 4, 4) == UINT32_C(0x64636261),
          "receive retry copies the original type and complete message after allocation refusal");
    native_process_capsule *peer = native_store_process_capsule(&f->store, child);
    check(peer && exec_memory_read(peer->engine->memory, address, observed, sizeof(observed), &f->error) == EXEC_OK &&
          !memcmp(observed, sentinel, sizeof(sentinel)), "receive preserves the fork peer's original output backing");
    destroy(f);
    check(!fault_live, "message receive teardown releases all tracked COW allocations");
    return points;
}

static size_t io_result_failure(size_t fault, uint32_t operation, int crossing) {
    fixture *f = create("i32.const 0", "local.get $n");
    check(f != NULL, "create I/O-result allocation fixture");
    if (!f) return 0;
    int fd = io_result_file(f);
    uint64_t base = UINT64_C(0x90000000), mapped = 0;
    uint32_t receipt = (uint32_t)(base + (crossing ? EXEC_PAGE_SIZE - 8 : 0));
    uint32_t buffer = (uint32_t)(base + 2 * EXEC_PAGE_SIZE + 64);
    uint8_t sentinel[4] = {0x93, 0x94, 0x95, 0x96}, zero[WASTE_IO_RESULT_BYTES] = {0};
    uint8_t observed_receipt[WASTE_IO_RESULT_BYTES], observed_buffer[4];
    native_process_capsule *parent = native_store_active_capsule(&f->store);
    check(fd >= 0 &&
          !native_process_capsule_mmap_range(parent, base, 3 * EXEC_PAGE_SIZE, 3,
              EXEC_MEMORY_MAPPING_FIXED_NOREPLACE, &mapped) &&
          io_result_zero(f, receipt) &&
          exec_memory_write(f->engine->memory, buffer, sentinel, sizeof(sentinel), &f->error) == EXEC_OK,
          "prepare descriptor and COW receipt/buffer pages for I/O-result failure");
    int child = 0;
    check(!native_store_fork_process(&f->store, &child), "fork I/O-result pages for COW preparation");
    uint32_t io_buffer = operation == WASTE_IO_SEEK ? 0 : buffer;
    uint32_t io_length = operation == WASTE_IO_SEEK ? 0 : 2;
    int64_t io_offset = operation == WASTE_IO_SEEK ? 2 : 0;
    fault_begin(fault);
    exec_status status = io_result_call(f, operation, fd, io_buffer, io_length, io_offset, 0, receipt);
    fault_end();
    size_t allocations = fault_index;
    int64_t position = -1;
    if (fault != SIZE_MAX) {
        check(fault_injected && status == EXEC_ERROR_RESOURCE &&
              exec_memory_read(f->engine->memory, receipt, observed_receipt, sizeof(observed_receipt), &f->error) == EXEC_OK &&
              !memcmp(observed_receipt, zero, sizeof(zero)) &&
              exec_memory_read(f->engine->memory, buffer, observed_buffer, sizeof(observed_buffer), &f->error) == EXEC_OK &&
              !memcmp(observed_buffer, sentinel, sizeof(sentinel)) &&
              !posix_kernel_seek(f->store.kernel, fd, 0, 1, INT64_MAX, &position) && position == 0,
              "failed I/O-result allocation preserves empty receipt, buffer bytes and descriptor cursor");
        status = io_result_call(f, operation, fd, io_buffer, io_length, io_offset, 0, receipt);
    }
    check(status == EXEC_OK && !f->result.i32 && io_result_word(f, receipt, 8, 4) == 1 &&
          io_result_word(f, receipt, 0, 8) == 2 &&
          !posix_kernel_seek(f->store.kernel, fd, 0, 1, INT64_MAX, &position) && position == 2,
          "I/O-result retries after allocation refusal and publishes completion");
    if (operation == WASTE_IO_READ)
        check(io_result_word(f, buffer, 0, 2) == UINT32_C(0x6261),
              "retried I/O-result read delivers intact descriptor bytes");
    native_process_capsule *peer = native_store_process_capsule(&f->store, child);
    check(peer &&
          exec_memory_read(peer->engine->memory, receipt, observed_receipt, sizeof(observed_receipt), &f->error) == EXEC_OK &&
          !memcmp(observed_receipt, zero, sizeof(zero)) &&
          exec_memory_read(peer->engine->memory, buffer, observed_buffer, sizeof(observed_buffer), &f->error) == EXEC_OK &&
          !memcmp(observed_buffer, sentinel, sizeof(sentinel)),
          "I/O-result receipt and buffer writes preserve the fork peer's original pages");
    destroy(f);
    check(!fault_live, "I/O-result teardown releases all tracked COW and temporary allocations");
    return allocations;
}

static size_t late_tls_admission_failure(size_t fault) {
    fixture *f = create_late_tls_fixture(LATE_TLS_INITIALIZER);
    check(f != NULL, "prepare live original TLS contexts before loader allocation injection");
    if (!f) return 0;
    native_process_capsule *capsule = native_store_active_capsule(&f->store);
    uint32_t modules = capsule->initial_thread.module_count, regions = capsule->region_count;
    uint32_t mappings = f->engine->memory->mapping_count;
    uint64_t pages = f->engine->memory->pages;
    native_thread_storage *storage = capsule->thread_storage;
    uint32_t original_stack = (uint32_t)capsule->thread_stack_global->value.i32;
    uint32_t original_tls = capsule->initial_thread.modules[0].tls_base;
    fault_begin(fault);
    int status = native_store_load_library(&f->store, late_tls_path, &f->error);
    fault_end();
    size_t allocations = fault_index;
    if (fault != SIZE_MAX) check(fault_injected, "visit every measured late TLS loader allocation");
    check(capsule->selected_tid == 1 && capsule->initial_thread.storage &&
          (uint32_t)capsule->thread_stack_global->value.i32 == original_stack &&
          capsule->initial_thread.modules[0].tls_base == original_tls,
          "allocation refusal restores selected caller stack and original TLS context");
    if (!status) {
        check(capsule->loaded_library_count == 1 && capsule->loaded_libraries[0].initialized &&
              !capsule->loader_error.status,
              "a successful late TLS allocation commits a complete initialized library");
    } else if (capsule->loader_error.status) {
        check(capsule->loaded_library_count == 1 && capsule->loaded_libraries[0].engine &&
              capsule->loaded_libraries[0].failed && capsule->thread_storage != storage,
              "post-hook resource refusal retains its failed library and owned TLS arenas");
    } else {
        check(!capsule->loaded_library_count && capsule->initial_thread.module_count == modules &&
              capsule->initial_thread.next->module_count == modules &&
              capsule->region_count == regions && f->engine->memory->mapping_count == mappings &&
              f->engine->memory->pages == pages && capsule->thread_storage == storage,
              "pre-hook allocation refusal restores every module, region, mapping and TLS arena");
        memset(&f->error, 0, sizeof(f->error));
        check(!native_store_load_library(&f->store, late_tls_path, &f->error),
              "a pre-hook late TLS admission failure permits a complete retry");
    }
    destroy(f);
    check(!fault_live, "late TLS library disposal releases every tracked partial and committed allocation");
    return allocations;
}

static size_t thread_info_failure(size_t fault, int crossing) {
    fixture *f = create_thread_info_fixture();
    check(f != NULL, "create real stack metadata output allocation fixture");
    if (!f) return 0;
    uint64_t base = UINT64_C(0x90000000), mapped = 0;
    uint32_t output = (uint32_t)(base + (crossing ? EXEC_PAGE_SIZE - 20 : 0));
    uint8_t sentinel[40], observed[40];
    memset(sentinel, 0x93, sizeof(sentinel));
    native_process_capsule *parent = native_store_active_capsule(&f->store);
    check(!native_process_capsule_mmap_range(parent, base, 2 * EXEC_PAGE_SIZE, 3,
              EXEC_MEMORY_MAPPING_FIXED_NOREPLACE, &mapped) &&
          exec_memory_write(f->engine->memory, output, sentinel, 40, &f->error) == EXEC_OK,
          "prepare resident metadata output on the selected page boundary");
    int child = 0;
    check(!native_store_fork_process(&f->store, &child), "fork metadata destination for COW preparation");
    fault_begin(fault);
    int status = thread_info_import(f, 0, output, WASTE_THREAD_INFO_BYTES);
    fault_end();
    size_t allocations = fault_index;
    if (fault != SIZE_MAX) {
        check(fault_injected && status == -POSIX_ENOMEM &&
              exec_memory_read(f->engine->memory, output, observed, 40, &f->error) == EXEC_OK &&
              !memcmp(observed, sentinel, 40),
              "metadata output allocation failure preserves all forty destination bytes");
        status = thread_info_import(f, 0, output, WASTE_THREAD_INFO_BYTES);
    }
    check(!status && thread_info_word(f, output, 0) == WASTE_THREAD_INFO_VERSION &&
          thread_info_word(f, output, 2) == 1,
          "metadata output can retry after allocation failure");
    native_process_capsule *peer = native_store_process_capsule(&f->store, child);
    check(peer && exec_memory_read(peer->engine->memory, output, observed, 40, &f->error) == EXEC_OK &&
          !memcmp(observed, sentinel, 40), "metadata output preserves the fork peer's bytes");
    destroy(f);
    check(!fault_live, "metadata output teardown releases all tracked COW allocations");
    return allocations;
}

static size_t memory_probe_failure(size_t fault, int crossing) {
    fixture *f = create("i32.const 0", "local.get $n");
    check(f != NULL, "create checked-read COW allocation fixture");
    if (!f) return 0;
    uint8_t source[] = {1, 2, 3, 4}, before[] = {99, 98, 97, 96};
    uint64_t base = UINT64_C(0x90000000), mapped = 0;
    native_process_capsule *parent = native_store_active_capsule(&f->store);
    uint32_t output = (uint32_t)(base + (crossing ? EXEC_PAGE_SIZE - 2 : 0));
    check(!native_process_capsule_mmap_range(parent, base, EXEC_PAGE_SIZE * 2, 3,
              EXEC_MEMORY_MAPPING_FIXED_NOREPLACE, &mapped) &&
          exec_memory_write(f->engine->memory, 64, source, 4, &f->error) == EXEC_OK &&
          exec_memory_write(f->engine->memory, output, before, 4, &f->error) == EXEC_OK,
          "prepare resident destination bytes across the requested COW boundary");
    int child = 0;
    check(!native_store_fork_process(&f->store, &child), "retain the destination pages in a fork peer");
    fault_begin(fault);
    int result = memory_probe(f, 64, output);
    fault_end();
    size_t allocations = fault_index;
    if (fault != SIZE_MAX) {
        check(fault_injected && result == -POSIX_ENOMEM,
              "checked-read output COW allocation failure returns ordinary ENOMEM");
        probe_bytes(f, output, before, 4);
        result = memory_probe(f, 64, output);
    }
    check(!result, "checked read can retry after destination preparation allocation failure");
    probe_bytes(f, output, source, 4);
    native_process_capsule *peer = native_store_process_capsule(&f->store, child);
    uint8_t bytes[4] = {0};
    check(peer && exec_memory_read(peer->engine->memory, output, bytes, sizeof(bytes), &f->error) == EXEC_OK &&
          !memcmp(bytes, before, 4), "successful and failed checked reads preserve the fork peer's original bytes");
    destroy(f);
    check(!fault_live, "checked-read teardown releases every tracked COW allocation");
    return allocations;
}

static size_t spawn_decode_failure(size_t fault) {
    fixture *f = create_spawn_fixture();
    check(f != NULL, "load spawn decoder allocation fixture");
    if (!f) return 0;
    native_process_capsule *parent = native_store_active_capsule(&f->store);
    int result = 0;
    fault_begin(fault);
    exec_status status = spawn_import(f, 80, 512, &result);
    fault_end();
    size_t allocations = fault_index;
    if (fault != SIZE_MAX) {
        check(fault_injected && status == EXEC_OK && result == -POSIX_ENOMEM &&
              !parent->initial_thread.spawn && spawn_output(f) == 999 && !fault_live,
              "failed spawn copy releases every partial vector/action and preserves output");
        status = spawn_import(f, 80, 512, &result);
    }
    check(status == EXEC_YIELD && parent->initial_thread.spawn &&
          spawn_output(f) == 999, "the same process can admit spawn after a failed input copy");
    destroy(f);
    check(!fault_live, "spawn request teardown releases all tracked copied input allocations");
    return allocations;
}

static size_t spawn_begin_failure(size_t fault) {
    fixture *f = create_spawn_fixture();
    check(f != NULL, "load spawn kernel allocation fixture");
    if (!f) return 0;
    posix_kernel *kernel = f->store.kernel;
    int child = 999, next = f->store.next_pid;
    fault_begin(fault);
    int result = native_store_begin_spawn(&f->store, &child);
    fault_end();
    size_t allocations = fault_index;
    if (fault != SIZE_MAX) {
        check(fault_injected && result == -POSIX_ENOMEM && child == 999 &&
              f->store.active_pid == 1 && f->store.kernel == kernel &&
              f->store.next_pid == next && f->store.process_count == 1,
              "failed child kernel preparation preserves parent selection and unpublished PID");
        result = native_store_begin_spawn(&f->store, &child);
    }
    check(!result && child == next && f->store.active_pid == child &&
          f->store.process_count == 1, "spawn kernel preparation retries after allocation failure");
    if (!result) native_store_abort_spawn(&f->store, 1, child);
    destroy(f);
    check(!fault_live, "spawn candidate teardown releases all tracked kernel allocations");
    return allocations;
}

static void scalar_admission_failure(void) {
    fixture *f=create_scalar_fixture();
    check(f!=NULL,"load scalar admission allocation fixture");
    if(!f)return;
    /* Warm all wire/output spans. Only the owned request allocation remains;
     * direct context setup isolates this private admission boundary. */
    f->engine->evaluator.active_call_depth=1;
    f->engine->evaluator.host_call_tokens[0]=1;
    wasm_value result={0};int count=0;
    fault_begin(0);
    exec_status status=native_store_call_scalar(&f->store,f->engine,1,64,&result,&count,&f->error);
    fault_end();
    native_process_capsule *capsule=native_store_active_capsule(&f->store);
    check(status==EXEC_OK && count==1 && result.i32==-POSIX_ENOMEM && fault_injected &&
          fault_index==1 && !fault_live && !capsule->scalar_call_count && !capsule->initial_thread.scalar_calls,
          "failed scalar allocation publishes no request or code interest");
    f->engine->evaluator.active_call_depth=0;
    f->engine->evaluator.host_call_tokens[0]=0;
    check(drive(f)==EXEC_YIELD && capsule->scalar_call_count==1,
          "the same process admits a scalar call after allocation failure");
    destroy(f);check(!fault_live,"scalar teardown releases all tracked failure allocations");
}

static void scalar_warm_admission(void) {
    fixture *f=create_scalar_fixture();
    check(f!=NULL,"load warm scalar-call allocation fixture");
    if(!f)return;
    native_process_capsule *capsule=native_store_active_capsule(&f->store);
    f->engine->evaluator.active_call_depth=2;
    f->engine->evaluator.host_call_tokens[1]=1;
    wasm_value result={0};int count=0;
    check(native_store_call_scalar(&f->store,f->engine,1,64,&result,&count,&f->error)==EXEC_YIELD,
          "warm the real target's evaluator and first request storage");
    f->now=1000;
    check(native_store_call_scalar(&f->store,f->engine,1,64,&result,&count,&f->error)==EXEC_OK &&
          !result.i32 && !capsule->scalar_call_count && capsule->scalar_call_storage==1 &&
          capsule->scalar_spares && !capsule->scalar_spares->caller && !capsule->scalar_spares->target,
          "completion caches storage after retiring all code interests");
    f->engine->evaluator.host_call_tokens[1]=2;
    exec_global *deadline=NULL;
    check(exec_find_export_global(f->engine,"deadline",&deadline,&f->error)==EXEC_OK,
          "find the warm target deadline without advancing the host clock backward");
    if(!deadline){f->engine->evaluator.active_call_depth=0;destroy(f);return;}
    deadline->value.i64=2000;
    fault_begin(0);
    exec_status status=native_store_call_scalar(&f->store,f->engine,1,64,&result,&count,&f->error);
    fault_end();
    check(status==EXEC_YIELD && !fault_index && !fault_injected && capsule->scalar_call_count==1,
          "a warmed scalar call reaches its real wait without allocating");
    f->engine->evaluator.active_call_depth=0;
    destroy(f);check(!fault_live,"cached and pending scalar storage is destroyed with its process");
}

static size_t scalar_fork(size_t fault) {
    fixture *f=create_scalar_fixture();
    check(f!=NULL,"load scalar fork allocation fixture");
    if(!f)return 0;
    check(drive(f)==EXEC_YIELD,"retain a scalar request before fork allocation injection");
    native_process_capsule *parent=native_store_active_capsule(&f->store);
    native_scalar_call *original=parent->initial_thread.scalar_calls;
    int child=999,next=f->store.next_pid;
    fault_begin(fault);
    int status=native_store_fork_process(&f->store,&child);
    fault_end();
    size_t allocations=fault_index;
    if(fault!=SIZE_MAX){
        check(fault_injected && status==-POSIX_ENOMEM && child==999 &&
              f->store.process_count==1 && f->store.next_pid==next && !fault_live &&
              parent->scalar_call_count==1 && parent->initial_thread.scalar_calls==original,
              "failed scalar fork retires partial copies and preserves parent call identity");
        status=native_store_fork_process(&f->store,&child);
    }
    check(!status && child==next && native_store_clone_process_graph(&f->store,1,child)==0,
          "the same process retries fork and remaps the copied scalar call");
    destroy(f);check(!fault_live,"fork teardown releases all tracked scalar and graph storage");
    return allocations;
}

static size_t desired_fault;
static void before_create(fixture *f) { (void)f; fault_begin(desired_fault); }
static void after_create(fixture *f, int status) { (void)f; (void)status; fault_end(); }

static size_t admission(size_t fault) {
    fixture *f = create("i32.const 41 call $spawn drop i32.const 77", "local.get $n");
    check(f != NULL, "create thread-admission failure fixture");
    if (!f) return 0;
    waste_resource_budget budget = {.thread_limit = 2, .process_limit = NATIVE_PROCESS_MAX};
    f->store.execution_control.resources = &budget;
    check(native_store_attach_thread_resources(&f->store) == 0 && budget.thread_records == 1,
          "attach the caller's thread charge before fault injection");
    f->before_create = before_create;
    f->after_create = after_create;
    f->tolerate_create_failure = 1;
    desired_fault = fault;
    check(drive(f) == EXEC_OK && f->result.i32 == 77,
          "allocation failure returns to the existing live guest activation");
    size_t allocations = fault_index;
    native_process_capsule *capsule = native_store_active_capsule(&f->store);
    if (fault != SIZE_MAX) {
        check(fault_injected && f->last_spawn_error == -POSIX_ENOMEM && !f->spawns &&
              capsule->thread_count == 1 && f->store.kernel->thread_count == 1 &&
              !capsule->initial_thread.module_count && !capsule->thread_stack_global &&
              capsule->selected_tid == 1 && !fault_live && budget.thread_records == 1 &&
              budget.exhausted == WASTE_RESOURCE_NONE,
              "failed admission releases partial graph/kernel records and preserves caller identity");
        f->before_create = NULL;
        f->after_create = NULL;
        uint64_t tid = 0;
        wasm_value arg = {.type = WASM_VALTYPE_I32, .i32 = 41};
        check(native_store_create_thread(&f->store, f->worker, &arg, 1, 8192, 256, &tid) == 0 &&
              tid == 2 && native_store_remove_thread(&f->store, tid) == 0,
              "failed allocation consumes no handle and the same store admits a later thread");
    } else {
        check(!fault_injected && f->spawns == 1 && capsule->thread_count == 2 && fault_live &&
              budget.thread_records == 2,
              "measure every allocation on the successful live-admission path");
    }
    destroy(f);
    check(!fault_live && !budget.thread_records,
          "thread teardown releases every tracked admission allocation and quota charge");
    return allocations;
}

static size_t growth(size_t fault) {
    fixture *f = create("i32.const 41 call $spawn call $join global.get $shared i32.add",
        "i64.const 1000 call $sleep local.get $n");
    check(f != NULL, "create provider-growth failure fixture");
    if (!f) return 0;
    check(drive(f) == EXEC_YIELD, "suspend two real evaluator contexts before provider growth");
    waste_resource_budget budget = {.thread_limit = 2, .process_limit = NATIVE_PROCESS_MAX};
    f->store.execution_control.resources = &budget;
    check(native_store_attach_thread_resources(&f->store) == 0 && budget.thread_records == 2,
          "charge both existing contexts once before provider enrollment");
    waste_exec_engine *engine = late_engine();
    check(engine != NULL, "prepare a new provider outside the allocation injection boundary");
    if (!engine) { destroy(f); return 0; }
    native_process_capsule *capsule = native_store_active_capsule(&f->store);
    fault_begin(fault);
    int added = native_store_add(&f->store, engine, NULL, NULL);
    fault_end();
    size_t allocations = fault_index;
    if (fault != SIZE_MAX) {
        check(fault_injected && !added && !fault_live &&
              capsule->initial_thread.module_count == 1 &&
              capsule->initial_thread.next->module_count == 1 && native_store_registry(&f->store)->module_count == 1 &&
              budget.thread_records == 2,
              "growth failure publishes no partial thread graph and frees only temporary slot storage");
        exec_free(engine);
    } else check(added && capsule->initial_thread.module_count == 2 && fault_live &&
                 budget.thread_records == 2,
                 "measure provider enrollment allocations across both suspended contexts");
    f->now = 1000;
    check(drive(f) == EXEC_OK && f->result.i32 == 42 && f->starts == 1,
          "original nested guest continuations still complete after provider-growth failure or success");
    destroy(f);
    check(!fault_live && !budget.thread_records,
          "provider teardown releases graph allocations and every retained thread charge");
    return allocations;
}

static size_t tls_admission(size_t fault) {
    fixture *f = create("i32.const 41 call $spawn drop i32.const 77", "local.get $n");
    check(f != NULL, "create multi-module TLS admission failure fixture");
    if (!f) return 0;
    waste_exec_engine *provider = thread_tls_engine(f, 0);
    check(provider != NULL, "prepare distinct module TLS before allocation injection");
    if (!provider) { destroy(f); return 0; }
    native_thread_tls_binding bindings[] = {{f->engine, 256}, {provider, 1536}};
    waste_resource_budget budget = {.thread_limit = 2, .process_limit = NATIVE_PROCESS_MAX};
    f->store.execution_control.resources = &budget;
    f->explicit_tls = f->tolerate_create_failure = 1;
    f->tls_bindings = bindings;
    f->tls_binding_count = 2;
    f->before_create = before_create;
    f->after_create = after_create;
    desired_fault = fault;
    check(drive(f) == EXEC_OK && f->result.i32 == 77,
          "prepared TLS admission returns through its live guest caller after allocation failure");
    size_t allocations = fault_index;
    native_process_capsule *capsule = native_store_active_capsule(&f->store);
    if (fault != SIZE_MAX) {
        check(fault_injected && f->last_spawn_error == -POSIX_ENOMEM && !f->spawns &&
              !capsule->initial_thread.module_count && capsule->thread_count == 1 &&
              f->store.kernel->next_tid == 2 && !fault_live && budget.thread_records == 1 &&
              f->engine->globals[1]->value.i32 == 128 && provider->globals[1]->value.i32 == 1024,
              "every partial TLS enrollment rolls back its records, ID, quota and caller globals");
        uint64_t tid = 0;
        wasm_value arg = {.type = WASM_VALTYPE_I32, .i32 = 41};
        check(native_store_create_thread_with_tls(&f->store, f->worker, &arg, 1, 8192,
                  bindings, 2, &tid) == 0 && tid == 2 &&
              native_store_select_thread(&f->store, tid) == 0 &&
              f->engine->globals[1]->value.i32 == 256 && provider->globals[1]->value.i32 == 1536 &&
              native_store_select_thread(&f->store, 1) == 0 &&
              native_store_remove_thread(&f->store, tid) == 0,
              "the same multi-module graph is reusable after every failed admission allocation");
    } else check(!fault_injected && f->spawns == 1 && capsule->thread_count == 2 && fault_live,
                 "measure allocations for complete prepared TLS context admission");
    destroy(f);
    check(!fault_live && !budget.thread_records,
          "multi-module TLS context teardown releases every tracked allocation and charge");
    return allocations;
}

static size_t automatic_tls(size_t fault, int phase) {
    int evaluation = phase == 1, cold = phase == 2;
    fixture *f = create_tls_memory("i32.const 0", "local.get $n", 1,
        "local.get $base global.set $tls local.get $base i32.const 17 i32.store", 4);
    check(f != NULL, "create automatic TLS allocation-failure fixture");
    if (!f) return 0;
    waste_resource_budget budget = {.memory_limit = 16, .thread_limit = 3,
        .process_limit = NATIVE_PROCESS_MAX};
    f->store.execution_control.resources = &budget;
    uint32_t initializer = 0;
    check(native_store_attach_thread_resources(&f->store) == 0 && budget.thread_records == 1,
          "charge the existing creator before automatic admission fault injection");
    check(exec_find_export(f->engine, "__wasm_init_tls", &initializer, &f->error) == EXEC_OK &&
          (cold || exec_materialize_function(f->engine, initializer - f->engine->import_func_count, &f->error) == EXEC_OK),
          "identify linker code and separate warm-storage from cold-materialization failure boundaries");
    native_process_capsule *capsule = native_store_active_capsule(&f->store);
    wasm_value arg = {.type = WASM_VALTYPE_I32, .i32 = 41};
    uint64_t output = 999, candidate = 0;
    int status = 0;
    exec_status initialized = EXEC_OK;
    if (evaluation) {
        check(native_store_create_thread_auto(&f->store, f->worker, &arg, 1,
                  EXEC_PAGE_SIZE, EXEC_PAGE_SIZE, &output) == NATIVE_THREAD_CREATE_PENDING && output == 999,
              "admit a hidden candidate before injecting initializer evaluator failures");
        candidate = capsule->initial_thread.creating_tid;
        check(native_store_select_thread(&f->store, candidate) == 0,
              "select the initializer's private context at an ordinary return boundary");
    }
    fault_begin(fault);
    if (evaluation) initialized = native_store_step_thread_tls(&f->store, &f->error);
    else status = native_store_create_thread_auto(&f->store, f->worker, &arg, 1,
        EXEC_PAGE_SIZE, EXEC_PAGE_SIZE, &output);
    fault_end();
    size_t allocations = fault_index;
    if (!evaluation && status != NATIVE_THREAD_CREATE_PENDING) {
        check(fault_injected && status == -POSIX_ENOMEM && output == 999 &&
              capsule->thread_count == 1 && f->store.kernel->thread_count == 1 &&
              f->store.kernel->next_tid == 2 && !capsule->initial_thread.create_pending &&
              !capsule->initial_thread.module_count && !capsule->thread_storage &&
              !budget.memory_pages && budget.thread_records == 1 &&
              f->engine->globals[0]->value.i32 == 4096 && f->engine->globals[1]->value.i32 == 128,
              "automatic admission allocation failure publishes no handle, pending state, arena or thread charge");
        check(native_store_create_thread_auto(&f->store, f->worker, &arg, 1,
                  EXEC_PAGE_SIZE, EXEC_PAGE_SIZE, &output) == NATIVE_THREAD_CREATE_PENDING && output == 999,
              "the same store can retry every failed automatic admission");
    }
    if (!evaluation) {
        candidate = capsule->initial_thread.creating_tid;
        check(native_store_select_thread(&f->store, candidate) == 0,
              "select an automatically admitted candidate after allocation measurement");
        initialized = native_store_step_thread_tls(&f->store, &f->error);
    }
    check(initialized == EXEC_OK || (evaluation && fault_injected && initialized == EXEC_ERROR_RESOURCE),
          "initializer allocation failures are structured resource errors");
    check(native_store_finish_thread_tls(&f->store, initialized) == 1 &&
          native_store_select_thread(&f->store, 1) == 0,
          "finish initialization and restore the creator before publishing its result");
    status = native_store_create_thread_auto(&f->store, f->worker, &arg, 1,
        EXEC_PAGE_SIZE, EXEC_PAGE_SIZE, &output);
    if (initialized == EXEC_OK) {
        check(!status && output == candidate && !capsule->initial_thread.create_pending &&
              native_store_remove_thread(&f->store, candidate) == 0,
              "successful initialization publishes exactly one handle, then retires its complete owned arena");
    } else {
        native_store_reap_detached_threads(&f->store);
        check(status == -POSIX_ENOMEM && output == 999 && !capsule->initial_thread.create_pending,
              "failed initializer evaluation returns ENOMEM through the creator without exposing its private ID");
    }
    check(capsule->thread_count == 1 && !capsule->thread_storage && !budget.memory_pages &&
          budget.thread_records == 1 && f->engine->globals[0]->value.i32 == 4096 &&
          f->engine->globals[1]->value.i32 == 128,
          "automatic creation teardown preserves the creator ABI and releases candidate storage and charge");
    destroy(f);
    check(!fault_live && !budget.memory_pages && !budget.thread_records,
          "automatic creation teardown releases all tracked allocations, including retained VM capacity");
    return allocations;
}

static size_t main_tls_prepare(size_t fault) {
    fixture *f = create("i32.const 0", "local.get $n");
    check(f && mount_main_tls_images(f,
              "local.get $base global.set $tls local.get $base i32.const 17 i32.store"),
          "prepare main TLS allocation-failure graph");
    if (!f) return 0;
    waste_resource_budget budget = {.memory_limit = 128, .thread_limit = 4,
        .process_limit = NATIVE_PROCESS_MAX};
    f->store.execution_control.resources = &budget;
    native_process_image *image = NULL;
    check(prepare_namespace(f, &image) == EXEC_OK && image &&
          native_store_commit_process_image(&f->store, image) == 0,
          "commit a private replacement before measuring main TLS preparation");
    if (!image) { destroy(f); return 0; }
    native_process_capsule *capsule = native_store_active_capsule(&f->store);
    uint64_t pages = budget.memory_pages;
    fault_begin(fault);
    int status = native_store_prepare_main_tls(&f->store);
    fault_end();
    size_t allocations = fault_index;
    if (status) {
        check(fault_injected && status == -POSIX_ENOMEM && !capsule->initial_thread.storage &&
              !capsule->initial_thread.module_count && !capsule->initial_thread.tls_initializing &&
              !capsule->thread_storage && budget.memory_pages == pages && !f->ctors,
              "main TLS allocation failure preserves an uninitialized image and releases every partial arena/enrollment");
        check(native_store_prepare_main_tls(&f->store) == 0,
              "the same committed image can retry each failed main TLS preparation");
    }
    check(native_store_step_thread_tls(&f->store, &f->error) == EXEC_OK && !f->ctors &&
          capsule->initial_thread.storage && capsule->initial_thread.storage->tls_count == 2,
          "complete both main-thread templates after successful preparation or allocation rollback");
    native_store_finish_main_tls(&f->store);
    destroy(f);
    check(!fault_live && !budget.memory_pages && !budget.thread_records,
          "main TLS teardown releases code caches, transferred metadata, backing and thread charges");
    return allocations;
}

static size_t exec_commit(size_t fault) {
    fixture *f = create("i32.const 41 call $spawn call $join global.get $shared i32.add",
        "i64.const 1000 call $sleep local.get $n");
    check(f && register_replacement(f), "prepare exec allocation-failure fixture");
    if (!f) return 0;
    waste_resource_budget budget = {.thread_limit = 2, .process_limit = NATIVE_PROCESS_MAX,
        .memory_limit = 32, .file_limit = 1048576};
    f->store.execution_control.resources = &budget;
    check(drive(f) == EXEC_YIELD && budget.thread_records == 2,
          "retain two suspended threads at the exec allocation boundary");
    native_process_capsule *capsule = native_store_active_capsule(&f->store);
    check(native_process_capsule_reserve_region(capsule, 20, 3,
              NATIVE_PROCESS_REGION_MAPPING) == 0,
          "retain old address-space metadata for rollback checks");
    native_process_image *image = prepare_replacement(f);
    check(image != NULL, "instantiate the replacement outside commit fault injection");
    if (!image) { destroy(f); return 0; }
    capsule->loaded_libraries = calloc(6, sizeof(*capsule->loaded_libraries));
    check(capsule->loaded_libraries != NULL,
          "prepare enough retained DSO ranges to grow the replacement layout twice");
    if (!capsule->loaded_libraries) {
        native_process_image_release(image);
        destroy(f);
        return 0;
    }
    capsule->loaded_library_count = capsule->loaded_library_capacity = 6;
    for (unsigned i = 0; i < 6; i++) {
        capsule->loaded_libraries[i].memory_base = (32 + i) * EXEC_PAGE_SIZE;
        capsule->loaded_libraries[i].memory_size = EXEC_PAGE_SIZE;
    }
    native_process_region *regions = capsule->regions;
    uint64_t next_tid = f->store.kernel->next_tid;
    fault_begin(fault);
    int committed = native_store_commit_process_image(&f->store, image);
    fault_end();
    size_t allocations = fault_index;
    if (fault != SIZE_MAX) {
        check(fault_injected && committed == -POSIX_ENOMEM && !fault_live &&
              capsule->engine == f->engine && capsule->regions == regions &&
              capsule->region_count == 1 && capsule->thread_count == 2 &&
              capsule->selected_tid == 2 && capsule->initial_thread.join_target == 2 &&
              f->store.kernel->thread_count == 2 && f->store.kernel->next_tid == next_tid &&
              posix_kernel_wait_active(f->store.kernel) && budget.thread_records == 2 &&
              !image->engine->memory->process_virtual_memory,
              "exec allocation failure preserves both evaluator/kernel contexts, quota and old memory layout");
        native_process_image_release(image);
        native_store_abort_process_exec(&f->store);
        f->now = 1000;
        check(drive(f) == EXEC_OK && f->result.i32 == 42 && f->starts == 1,
              "the same store resumes and joins its original threads after failed exec commit");
    } else check(!committed && fault_live && capsule->thread_count == 1 &&
                 capsule->selected_tid == 2 && budget.thread_records == 1,
                 "measure allocations before exec commits its surviving caller");
    destroy(f);
    check(!fault_live && !budget.thread_records,
          "exec teardown releases every replacement allocation and retained thread charge");
    return allocations;
}

static size_t exec_prepare(size_t fault) {
    fixture *f = create("i32.const 41 call $spawn call $join global.get $shared i32.add",
        "i64.const 1000 call $sleep local.get $n");
    check(f && mount_namespace_images(f, 0), "mount isolated dependency preparation fault fixture");
    if (!f) return 0;
    check(drive(f) == EXEC_YIELD, "suspend both contexts before isolated preparation injection");
    native_module_registry *registry = native_store_registry(&f->store);
    posix_kernel *kernel = f->store.kernel;
    native_process_capsule *capsule = native_store_active_capsule(&f->store);
    native_process_image *image = NULL;
    fault_begin(fault);
    exec_status status = prepare_namespace(f, &image);
    fault_end();
    size_t allocations = fault_index;
    if (fault != SIZE_MAX && status != EXEC_OK) {
        check(fault_injected && status != EXEC_OK && !image && !fault_live && !f->ctors &&
              native_store_registry(&f->store) == registry && f->store.kernel == kernel &&
              capsule->engine == f->engine && capsule->thread_count == 2 &&
              capsule->initial_thread.join_target == 2 && posix_kernel_wait_active(kernel) &&
              !f->store.exec_preparing,
              "every failed preparation discards its private graph and restores the caller's suspended namespace");
    } else {
        check(status == EXEC_OK && image && image->preparation && fault_live && !f->ctors &&
              image->preparation->capsule.loaded_library_count == 1 &&
              native_store_registry(&f->store) == registry && f->store.kernel == kernel,
              "successful preparation, including optional allocation fallback, retains a complete private dependency graph");
        native_process_image_release(image);
        check(!fault_live, "discarding a successful uncommitted image releases its complete private namespace");
    }
    native_store_abort_process_exec(&f->store);
    f->now = 1000;
    check(drive(f) == EXEC_OK && f->result.i32 == 42 && f->starts == 1 && !f->ctors,
          "original threads resume and join after preparation failure or explicit candidate disposal");
    destroy(f);
    check(!fault_live, "preparation injection retains no tracked allocations after teardown");
    return allocations;
}

static size_t namespace_fork(size_t fault) {
    fixture *f = create("i32.const 0", "local.get $n");
    check(f && mount_namespace_images(f, 0), "prepare a private namespace before fork allocation injection");
    if (!f) return 0;
    native_process_image *image = NULL;
    check(prepare_namespace(f, &image) == EXEC_OK && image &&
          native_store_commit_process_image(&f->store, image) == 0,
          "commit a process-owned namespace for fork rollback checks");
    if (!image) { destroy(f); return 0; }
    waste_resource_budget budget = {.thread_limit = 2, .process_limit = NATIVE_PROCESS_MAX,
        .memory_limit = 128, .file_limit = 1048576};
    f->store.execution_control.resources = &budget;
    check(native_store_attach_thread_resources(&f->store) == 0 && budget.thread_records == 1,
          "charge the caller before measuring fork's namespace snapshot allocations");
    native_process_namespace *namespace = native_store_active_capsule(&f->store)->namespace;
    uint32_t references = image->engine->instance_references ? image->engine->instance_references : 1;
    int child = 999, next_pid = f->store.next_pid;
    fault_begin(fault);
    int status = native_store_fork_process(&f->store, &child);
    fault_end();
    size_t allocations = fault_index;
    if (fault != SIZE_MAX) {
        check(fault_injected && status == -POSIX_ENOMEM && child == 999 &&
              f->store.next_pid == next_pid && f->store.process_count == 1 &&
              namespace->references == 1 &&
              (image->engine->instance_references ? image->engine->instance_references : 1) == references &&
              budget.thread_records == 1 && !fault_live,
              "failed fork snapshot restores canonical references, process/thread reservations and the unpublished PID");
        check(native_store_fork_process(&f->store, &child) == 0 && child == next_pid &&
              budget.thread_records == 2,
              "the same namespace can fork successfully after allocation rollback");
    } else check(!status && child == next_pid && namespace->references == 2 && fault_live &&
                 budget.thread_records == 2,
                 "measure complete namespace snapshot and calling-thread clone admission");
    destroy(f);
    check(!fault_live && !budget.thread_records,
          "fork teardown releases every snapshot allocation, provider retain and thread charge");
    return allocations;
}

static size_t storage_prepare(size_t fault) {
    fixture *f = create("i32.const 0", "local.get $n");
    check(f != NULL, "create transactional arena allocation failure fixture");
    if (!f) return 0;
    waste_resource_budget budget = {.memory_limit = 16, .thread_limit = 2, .process_limit = NATIVE_PROCESS_MAX};
    f->store.execution_control.resources = &budget;
    native_process_capsule *capsule = native_store_active_capsule(&f->store);
    exec_memory *memory = f->engine->memory;
    exec_memory_page **old_pages = memory->page_data;
    uint8_t *old_protection = memory->page_protection;
    exec_memory_mapping *old_mappings = memory->mappings;
    uint64_t old_count = memory->pages, linear = memory->linear_pages;
    native_thread_tls_layout layout = {4, 64};
    native_thread_storage *storage = (void *)(uintptr_t)1;
    fault_begin(fault);
    int status = native_store_prepare_thread_storage(&f->store, 16384, EXEC_PAGE_SIZE, &layout, 1, &storage);
    fault_end();
    size_t allocations = fault_index;
    if (fault != SIZE_MAX) {
        check(fault_injected && status == -POSIX_ENOMEM && !fault_live && !budget.memory_pages &&
              storage == (void *)(uintptr_t)1 && !capsule->thread_storage && !capsule->region_count &&
              memory->page_data == old_pages && memory->page_protection == old_protection &&
              memory->mappings == old_mappings && memory->pages == old_count && memory->linear_pages == linear,
              "each failed metadata/backing allocation preserves the original VM identity, size, regions and charges");
        storage = NULL;
        check(native_store_prepare_thread_storage(&f->store, 16384, EXEC_PAGE_SIZE, &layout, 1, &storage) == 0 && storage,
              "the same store prepares an arena after allocation rollback");
    } else check(!status && storage && fault_live && budget.memory_pages == 2,
                 "measure every metadata and committed-page allocation on arena preparation");
    if (storage && storage != (void *)(uintptr_t)1)
        check(native_store_release_thread_storage(&f->store, storage) == 0 && !budget.memory_pages,
              "arena cancellation releases its backing without another allocation");
    destroy(f);
    check(!fault_live && !budget.memory_pages, "arena teardown releases transferred metadata and all tracked backing");
    return allocations;
}

static size_t storage_fork(size_t fault) {
    fixture *f = create("i32.const 0", "local.get $n");
    check(f != NULL, "create owned-storage fork failure fixture");
    if (!f) return 0;
    waste_resource_budget budget = {.memory_limit = 16, .thread_limit = 4, .process_limit = NATIVE_PROCESS_MAX};
    f->store.execution_control.resources = &budget;
    native_thread_tls_layout layout = {4, 4};
    native_thread_storage *storage = NULL;
    check(native_store_prepare_thread_storage(&f->store, 16384, EXEC_PAGE_SIZE, &layout, 1, &storage) == 0 && storage,
          "prepare an owned arena outside the fork injection boundary");
    if (!storage) { destroy(f); return 0; }
    native_thread_tls_binding binding = {f->engine, storage->tls[0].base};
    wasm_value arg = {.type = WASM_VALTYPE_I32, .i32 = 41};
    uint64_t tid = 0;
    check(native_store_create_thread_with_storage(&f->store, f->worker, &arg, 1, storage, &binding, 1, &tid) == 0 &&
          native_store_select_thread(&f->store, tid) == 0, "select an owned-stack fork caller");
    int child = 999, next = f->store.next_pid;
    exec_memory_page *page = f->engine->memory->page_data[storage->stack_low / EXEC_PAGE_SIZE];
    fault_begin(fault);
    int status = native_store_fork_process(&f->store, &child);
    fault_end();
    size_t allocations = fault_index;
    if (fault != SIZE_MAX) {
        check(fault_injected && status == -POSIX_ENOMEM && child == 999 && f->store.next_pid == next &&
              !fault_live && page->refs == 1 && storage->owner_tid == tid &&
              budget.memory_pages == 2 && budget.thread_records == 2,
              "failed arena/kernel/image fork allocation preserves parent page ownership, metadata and all charges");
        check(native_store_fork_process(&f->store, &child) == 0 && child == next,
              "the same owned-stack caller can fork after every rollback");
    } else check(!status && child == next && fault_live && page->refs == 2,
                 "measure arena metadata and backing retention in a successful fork snapshot");
    destroy(f);
    check(!fault_live && !budget.memory_pages && !budget.thread_records,
          "owned-storage fork teardown releases every tracked retain, metadata allocation and budget charge");
    return allocations;
}

static size_t callback_admission(size_t fault, int grow) {
    fixture *f = create_callback_fixture();
    check(f != NULL, "create callback lease allocation-failure fixture");
    if (!f) return 0;
    native_process_capsule *capsule = native_store_active_capsule(&f->store);
    if (grow) for (unsigned i = 0; i < 16; i++)
        check(native_store_retain_callback(&f->store, f->engine, 1) > 0,
              "fill the first callback lease allocation before growth injection");
    native_callback_pin *old = capsule->callback_pins;
    uint32_t count = capsule->callback_pin_count;
    uint32_t serial = f->store.processes[0].last_callback_pin;
    fault_begin(fault);
    int id = native_store_retain_callback(&f->store, f->engine, 1);
    fault_end();
    size_t allocations = fault_index;
    if (fault != SIZE_MAX) {
        check(fault_injected && id == -POSIX_ENOMEM && !fault_live &&
              capsule->callback_pins == old && capsule->callback_pin_count == count &&
              f->store.processes[0].last_callback_pin == serial,
              "failed callback record allocation preserves every lease and consumes no ID");
        id = native_store_retain_callback(&f->store, f->engine, 1);
        check(id == (int)(serial + 1), "retry callback admission in the unchanged process");
    } else check(id == (int)(serial + 1) && fault_live == 1,
                 "measure the one retained allocation in callback admission/growth");
    check(native_store_release_callback(&f->store, (uint32_t)id) == 0,
          "release the admitted callback without allocating");
    if (grow) for (unsigned i = 1; i <= 16; i++)
        check(native_store_release_callback(&f->store, i) == 0,
              "every older lease survives callback pool growth or its failed allocation");
    destroy(f);
    check(!fault_live, "callback lease teardown releases all tracked allocation ownership");
    return allocations;
}

static size_t callback_fork(size_t fault) {
    fixture *f = create_callback_fixture();
    check(f != NULL, "create callback fork allocation-failure fixture");
    if (!f) return 0;
    int id = native_store_retain_callback(&f->store, f->engine, 1);
    check(id == 1, "retain a callback before copying process-owned lease records");
    int child = 999, next = f->store.next_pid;
    fault_begin(fault);
    int status = native_store_fork_process(&f->store, &child);
    fault_end();
    size_t allocations = fault_index;
    if (fault != SIZE_MAX) {
        check(fault_injected && status == -POSIX_ENOMEM && child == 999 &&
              f->store.process_count == 1 && f->store.next_pid == next && !fault_live &&
              f->store.processes[0].last_callback_pin == 1 &&
              native_store_active_capsule(&f->store)->callback_pins[0].id == 1,
              "failed callback fork releases partial copies without altering parent identities");
        status = native_store_fork_process(&f->store, &child);
    }
    check(!status && child == next &&
          native_store_clone_process_graph(&f->store, 1, child) == 0 &&
          native_store_set_active_process(&f->store, child) == 0 &&
          native_store_release_callback(&f->store, (uint32_t)id) == 0 &&
          native_store_set_active_process(&f->store, 1) == 0 &&
          native_store_release_callback(&f->store, (uint32_t)id) == 0,
          "a completed/retried fork owns independent callback lease copies");
    destroy(f);
    check(!fault_live, "callback fork teardown releases every tracked allocation");
    return allocations;
}

static size_t finalizer_dispatch(size_t fault, unsigned version) {
    fixture *f = create_callback_fixture();
    check(f != NULL, "create finalizer dispatch allocation fixture");
    if (!f) return 0;
    native_process_capsule *capsule = native_store_active_capsule(&f->store);
    uint32_t function = 0;
    check(exec_find_export(f->engine, version==2 ? "reason-finalizer" : "finalizer", &function, &f->error) == EXEC_OK,
          "find a guest-defined void dispatcher");
    exec_table_element saved = f->engine->tables[0]->elements[1];
    f->engine->tables[0]->elements[1].func_idx = function;
    fault_begin(0);
    int bound = version==2 ? native_store_bind_thread_finalizer_v2(&f->store, f->engine, 1) :
        native_store_bind_thread_finalizer(&f->store, f->engine, 1);
    fault_end();
    check(bound == 0 && !fault_index && !fault_injected,
          "dispatcher binding allocates nothing");
    f->engine->tables[0]->elements[1] = saved;
    wasm_value value = {.type = WASM_VALTYPE_I32, .i32 = 73};
    if (version==2) check(native_store_request_thread_exit(&f->store,&value)==0, "prepare an explicit v2 cleanup reason");
    check(native_store_begin_thread_finalization(&f->store, &value) == 0,
          "prepare the dispatcher outside its evaluator allocation boundary");
    fault_begin(fault);
    exec_status status = drive(f);
    fault_end();
    size_t allocations = fault_index;
    if (fault != SIZE_MAX) {
        check(fault_injected,"visit each measured dispatcher allocation");
        if (status == EXEC_ERROR_EXIT) {
            check(!f->error.exit_code && !capsule->initial_thread.finalizing &&
                  capsule->initial_thread.state == NATIVE_PROCESS_EXITED &&
                  capsule->initial_thread.return_value.i32 == 73 && capsule->thread_finalizer_version == version,
                  "optional decoded-code shrink failure preserves a complete dispatcher result");
        } else {
            check(status == EXEC_ERROR_RESOURCE && capsule->initial_thread.finalizing &&
                  capsule->initial_thread.state != NATIVE_PROCESS_EXITED &&
                  capsule->initial_thread.return_value.i32 == 73 && capsule->thread_finalizer_owner == f->engine &&
                  capsule->thread_finalizer_version == version && capsule->initial_thread.finalization_reason == (version==2),
                  "failed dispatcher evaluation retains phase, reason, result and module ownership");
            check(drive(f) == EXEC_ERROR_EXIT && !f->error.exit_code &&
                  capsule->initial_thread.return_value.i32 == 73 && !capsule->initial_thread.finalizing,
                  "the same store completes finalization after an evaluator allocation retry");
        }
    } else check(status == EXEC_ERROR_EXIT && !f->error.exit_code && !fault_injected,
                 "measure every first-dispatch evaluator allocation");
    destroy(f);
    check(!fault_live, "dispatcher teardown releases all tracked evaluator allocations");
    return allocations;
}

static size_t constructor_admission(size_t fault) {
    fixture *f = create_constructor_fixture();
    check(f != NULL, "mount constructor admission allocation fixture");
    if (!f) return 0;
    native_process_capsule *capsule = native_store_active_capsule(&f->store);
    exec_memory *memory = f->engine->memory;
    exec_table *table = f->engine->tables[0];
    uint64_t pages = memory->pages, slots = table->size;
    uint32_t regions = capsule->region_count, mappings = memory->mapping_count;
    exec_table_element original = table->elements[1];
    native_call_block *calls = native_store_registry(&f->store)->call_blocks;
    fault_begin(fault);
    int status = native_store_load_library(&f->store, "/usr/lib/constructor.so.wasm", &f->error);
    fault_end();
    size_t allocations = fault_index;
    if (fault != SIZE_MAX) {
        check(fault_injected, "visit each measured loader allocation failure");
        if (!status) {
            check(f->ctors == 1 && f->ctor_pin > 0 && capsule->loaded_library_count == 1 &&
                  capsule->loaded_libraries[0].initialized && !capsule->loader_error.status,
                  "an optional allocation failure can succeed only with a complete initialized owner");
        } else if (capsule->loader_error.status != EXEC_OK) {
            check(f->ctors <= 1 && capsule->loaded_library_count == 1 &&
                  capsule->loaded_libraries[0].engine && capsule->loaded_libraries[0].failed,
                  "failure after hook entry retains its bounded published module");
        } else {
            int valid = !f->ctors && !capsule->loaded_library_count &&
                  table->size == slots && table->elements[1].owner == original.owner &&
                  table->elements[1].func_idx == original.func_idx &&
                  memory->pages == pages && memory->mapping_count == mappings &&
                  capsule->region_count == regions &&
                  native_store_registry(&f->store)->call_blocks == calls;
            if (!valid) fprintf(stderr, "constructor fault %zu: status=%d ctors=%u libraries=%u stale-table=%d\n",
                fault, status, f->ctors, capsule->loaded_library_count,
                f->engine->tables[0]->elements[1].owner && f->engine->tables[0]->elements[1].owner != f->engine);
            check(valid,
                  "failure before hook entry restores mappings, table slots and call bindings");
        }
    } else check(!status && f->ctor_pin > 0 && f->ctors == 1,
                 "measure successful constructor publication and callback admission");
    check(!f->store.library_group_plan,
          "loader clears the borrowed source-plan selection after every return");
    for (unsigned i = 0; i < NATIVE_LOADED_LIBRARY_MAX; i++)
        check(!f->store.library_load_transactions[i].plan,
              "terminal loader return releases every transaction source-plan reference");
    if (status && !capsule->loaded_library_count && !capsule->loader_error.status) {
        memset(&f->error, 0, sizeof(f->error));
        check(!native_store_load_library(&f->store, "/usr/lib/constructor.so.wasm", &f->error) &&
              f->ctors == 1, "source preparation failure permits a fresh successful load");
    }
    destroy(f);
    check(!fault_live, "constructor failure/teardown releases all tracked loader and callback allocations");
    return allocations;
}

static size_t group_admission(size_t fault, int cyclic) {
    fixture *f = create_constructor_fixture();
    check(f != NULL, "mount tracked group staging fixture");
    if (!f) return 0;
    f->ctor_pin_slot = 0;
    native_process_capsule *capsule = native_store_active_capsule(&f->store);
    exec_memory *memory = f->engine->memory;
    exec_table *table = f->engine->tables[0];
    static const char path[] = "/usr/lib/stage-fits.so.wasm";
    int ready = (!cyclic || append_needed_dependency(f,
        "/usr/lib/waste/shared-v1/stageleaf.so.wasm", path)) &&
        !native_store_load_library_with_flags(&f->store,
                    "/usr/lib/waste/shared-v1/leafdep.so.wasm", 0, &f->error) &&
        exec_memory_write(memory, 200, "old", 3, &f->error) == EXEC_OK;
    check(ready, "retain a warm provider before tracking the new group");
    if (!ready) { destroy(f); return 0; }
    uint32_t regions = capsule->region_count, mappings = memory->mapping_count;
    uint64_t pages = memory->pages, slots = table->size;
    exec_table_element element = table->elements[1];
    native_call_block *calls = native_store_registry(&f->store)->call_blocks;
    fault_begin(fault);
    int status = native_store_load_library_with_flags(&f->store, path, 0, &f->error);
    fault_end();
    size_t allocations = fault_index;
    if (fault != SIZE_MAX) check(fault_injected, "visit each group allocation point");
    if (!status) {
        check(capsule->loaded_library_count == 3 && capsule->loaded_libraries[2].initialized &&
              capsule->loaded_libraries[0].ref_count == 2 && f->ctors == 1 && f->yield_ctor_calls == 1,
              "successful staging commits all new instances and one warm interest");
    } else if (capsule->loader_error.status != EXEC_OK) {
        check(fault != SIZE_MAX && capsule->loaded_library_count == 3 &&
              capsule->loaded_libraries[2].failed && capsule->loaded_libraries[2].engine &&
              capsule->loaded_libraries[0].ref_count == 2,
              "failure after hook entry retains the failed group and its warm provider");
    } else {
        char bytes[4] = {0};
        check(fault != SIZE_MAX && capsule->loaded_library_count == 1 &&
              capsule->loaded_libraries[0].ref_count == 1 && !f->ctors && !f->yield_ctor_calls &&
              capsule->region_count == regions && memory->mapping_count == mappings &&
              memory->pages == pages && table->size == slots &&
              table->elements[1].owner == element.owner && table->elements[1].func_idx == element.func_idx &&
              native_store_registry(&f->store)->call_blocks == calls &&
              exec_memory_read(memory, 200, bytes, 3, NULL) == EXEC_OK && !strcmp(bytes, "old"),
              "group allocation refusal restores live segments, handles and bindings");
        memset(&f->error, 0, sizeof(f->error));
        check(!native_store_load_library_with_flags(&f->store, path, 0, &f->error),
              "the same group retries successfully after pre-hook allocation refusal");
    }
    destroy(f);
    check(!fault_live, "staged group and rollback storage are released on teardown");
    return allocations;
}

static void yielded_source_plan_reclamation(unsigned mode) {
    fixture *f = create_constructor_fixture();
    check(f != NULL, "create tracked yielding source-plan fixture");
    if (!f) return;
    uint32_t load = 0;
    int ready = exec_find_export(f->engine, "load_dependent_library", &load, &f->error) == EXEC_OK;
    check(ready, "find tracked nested source-plan entry point");
    if (!ready) { destroy(f); return; }
    f->yield_ctor_wait = 1;
    fault_begin(SIZE_MAX);
    exec_status status = exec_invoke(f->engine, load, NULL, 0,
        &f->result, &f->result_count, &f->error);
    fault_end();
    unsigned plans = 0;
    for (unsigned i = 0; i < NATIVE_LOADED_LIBRARY_MAX; i++)
        plans += f->store.library_load_transactions[i].plan != NULL;
    check(status == EXEC_YIELD && plans == 1 && !f->store.library_group_plan && fault_live > 0,
          "a yielded group retains its tracked source snapshots without a selected C-call plan");
    if (!mode) {
        f->yield_ctor_released = 1;
        memset(&f->error, 0, sizeof(f->error));
        check(exec_invoke(f->engine, load, NULL, 0, &f->result, &f->result_count, &f->error) == EXEC_OK,
              "tracked nested source plan resumes successfully");
    } else if (mode == 1) {
        native_store_retire_library_transactions(&f->store,
            native_store_active_capsule(&f->store), 1, 0);
        plans = 0;
        for (unsigned i = 0; i < NATIVE_LOADED_LIBRARY_MAX; i++)
            plans += f->store.library_load_transactions[i].plan != NULL;
        check(!plans, "initializer retirement drops every transaction snapshot interest");
    }
    destroy(f);
    check(!fault_live, "resume, initializer retirement and direct teardown free all tracked source-plan allocations");
}

static size_t mapping_replacement(size_t fault) {
    fixture *f = create("i32.const 0", "local.get $n");
    check(f != NULL, "create fixed replacement allocation fixture");
    if (!f) return 0;
    native_process_capsule *capsule = native_store_active_capsule(&f->store);
    exec_memory *memory = f->engine->memory;
    uint64_t base = UINT64_C(0x90000000), middle = base + EXEC_PAGE_SIZE, address = 77;
    int fd = posix_kernel_open(f->store.kernel, (const uint8_t *)"/tmp/replace-file", 17,
        POSIX_O_CREAT | POSIX_O_RDWR, 0600);
    posix_file_object *file = NULL; int writable = 0;
    uint8_t value = 99, copied = 0;
    int ready = fd >= 0 && !posix_kernel_ftruncate(f->store.kernel, fd, EXEC_PAGE_SIZE * 3) &&
        !native_process_capsule_mmap_range(capsule, base, EXEC_PAGE_SIZE * 3, 3,
            EXEC_MEMORY_MAPPING_FIXED_NOREPLACE, &address) &&
        exec_memory_write(memory, middle, &value, 1, &f->error) == EXEC_OK &&
        !posix_kernel_file_retain(f->store.kernel, fd, &file, &writable);
    check(ready, "prepare retained file and resident backing before failure injection");
    if (!ready) { posix_kernel_file_release(file); destroy(f); return 0; }
    if (native_process_capsule_record_file_mapping(capsule, base, EXEC_PAGE_SIZE * 3, file, 0, 0, writable)) {
        check(0, "publish the original file mapping"); posix_kernel_file_release(file); destroy(f); return 0;
    }
    native_process_region *regions = capsule->regions;
    exec_memory_mapping *mappings = memory->mappings;
    exec_memory_page *page = memory->page_data[middle / EXEC_PAGE_SIZE];
    uint32_t refs = file->refs, region_count = capsule->region_count, mapping_count = memory->mapping_count;
    address = 77;
    fault_begin(fault);
    int status = native_process_capsule_mmap_range(capsule, middle, EXEC_PAGE_SIZE, 0,
        EXEC_MEMORY_MAPPING_REPLACE | EXEC_MEMORY_MAPPING_NORESERVE, &address);
    fault_end();
    size_t allocations = fault_index;
    if (fault != SIZE_MAX) {
        check(fault_injected && status == -POSIX_ENOMEM && address == 77 && !fault_live &&
              capsule->regions == regions && capsule->region_count == region_count &&
              memory->mappings == mappings && memory->mapping_count == mapping_count &&
              memory->page_data[middle / EXEC_PAGE_SIZE] == page && page->refs == 1 && file->refs == refs &&
              capsule->file_mapping_count == 1 && capsule->file_mappings[0].length == EXEC_PAGE_SIZE * 3 &&
              exec_memory_read(memory, middle, &copied, 1, &f->error) == EXEC_OK && copied == 99,
              "failed fixed replacement preserves backing, bytes, permissions and both ownership graphs");
        status = native_process_capsule_mmap_range(capsule, middle, EXEC_PAGE_SIZE, 0,
            EXEC_MEMORY_MAPPING_REPLACE | EXEC_MEMORY_MAPPING_NORESERVE, &address);
    }
    check(!status && address == middle && !memory->page_data[middle / EXEC_PAGE_SIZE] &&
          !memory->page_protection[middle / EXEC_PAGE_SIZE] && capsule->file_mapping_count == 2 &&
          capsule->file_mappings[0].length == EXEC_PAGE_SIZE &&
          capsule->file_mappings[1].file_offset == EXEC_PAGE_SIZE * 2 && file->refs == refs + 1,
          "successful retry publishes a zero reservation and retains only unaffected file fragments");
    destroy(f);
    check(!fault_live, "mapping replacement teardown releases all tracked metadata allocations");
    return allocations;
}

static exec_status file_view_map(fixture *f, int fd, uint32_t address,
                                  wasm_value *result, int *count) {
    native_host_binding binding = {0};
    if (!guest_posix_host_resolver("env", "mmap", &f->store, &binding)) return EXEC_ERROR_TRAP;
    wasm_value args[6] = {{.type=WASM_VALTYPE_I32,.i32=(int32_t)address},
        {.type=WASM_VALTYPE_I32,.i32=1}, {.type=WASM_VALTYPE_I32,.i32=3},
        {.type=WASM_VALTYPE_I32,.i32=1}, {.type=WASM_VALTYPE_I32,.i32=fd},
        {.type=WASM_VALTYPE_I64,.i64=0}};
    return binding.function(&f->store,args,6,result,count,&f->error,f->engine);
}

static size_t file_view_alias_failure(size_t fault) {
    fixture *f=create("i32.const 0","local.get $n");
    check(f!=NULL,"create shared alias admission failure fixture");
    if (!f) return 0;
    waste_resource_budget budget={.memory_limit=1};
    f->store.execution_control.resources=&budget;
    const uint8_t path[]="/tmp/file-alias-failure";
    int fd=posix_kernel_open(f->store.kernel,path,sizeof(path)-1,POSIX_O_CREAT|POSIX_O_RDWR,0600);
    wasm_value result={0}; int count=0;
    uint32_t first=UINT32_C(0x90000000), second=first+2*EXEC_PAGE_SIZE;
    int ready=fd>=0 && !posix_kernel_ftruncate(f->store.kernel,fd,17) &&
        file_view_map(f,fd,first,&result,&count)==EXEC_OK && count==1 && (uint32_t)result.i32==first;
    check(ready,"prepare first alias and partial EOF page");
    if (!ready) { destroy(f); return 0; }
    uint8_t prefix=77, tail=99;
    check(exec_memory_write(f->engine->memory,first,&prefix,1,&f->error)==EXEC_OK &&
          exec_memory_write(f->engine->memory,first+17,&tail,1,&f->error)==EXEC_OK,
          "dirty valid file bytes and the non-file tail before alias admission");
    native_process_capsule *capsule=native_store_active_capsule(&f->store);
    capsule->file_mapping_capacity=capsule->file_mapping_count;
    uint32_t regions=capsule->region_count;
    posix_file_object *file=f->store.kernel->fds[fd].ofd->regular.file;
    uint32_t refs=file->refs;
    exec_memory_page *page=f->engine->memory->page_data[first/EXEC_PAGE_SIZE];
    fault_begin(fault);
    exec_status status=file_view_map(f,fd,second,&result,&count);
    fault_end();
    size_t allocations=fault_index;
    if (fault!=SIZE_MAX) {
        check(fault_injected && status==EXEC_OK && count==1 && result.i32==-1 &&
              page->bytes[0]==77 && page->bytes[17]==99 && page->dirty && file->refs==refs &&
              budget.memory_pages==1 && capsule->file_mapping_count==1 &&
              capsule->region_count==regions &&
              !exec_memory_page_is_mapped(f->engine->memory,second/EXEC_PAGE_SIZE),
              "failed alias admission preserves old bytes, dirty state, inode interests and topology");
        status=file_view_map(f,fd,second,&result,&count);
    }
    check(status==EXEC_OK && count==1 && (uint32_t)result.i32==second &&
          page->bytes[0]==77 && !page->bytes[17] && page->dirty && file->refs==refs+1 &&
          budget.memory_pages==1 && capsule->file_mapping_count==2,
          "successful alias commit resets only the non-file tail and preserves dirty file bytes");
    destroy(f);
    check(!fault_live && !budget.memory_pages,"alias rollback/retry teardown releases every allocation and backing charge");
    return allocations;
}

static exec_status fixed_map_import(fixture *f, uint32_t address, uint32_t length,
        int flags, int fd, uint64_t offset, wasm_value *result, int *count) {
    native_host_binding binding={0};
    if (!guest_posix_host_resolver("env","mmap",&f->store,&binding)) return EXEC_ERROR_TRAP;
    wasm_value args[6]={{.type=WASM_VALTYPE_I32,.i32=(int32_t)address},
        {.type=WASM_VALTYPE_I32,.i32=(int32_t)length},{.type=WASM_VALTYPE_I32,.i32=3},
        {.type=WASM_VALTYPE_I32,.i32=flags},{.type=WASM_VALTYPE_I32,.i32=fd},
        {.type=WASM_VALTYPE_I64,.i64=(int64_t)offset}};
    return binding.function(&f->store,args,6,result,count,&f->error,f->engine);
}

/* private file, shared file, same-inode shared page, shared anonymous,
 * extending hole, and an ordinary backing-budget refusal followed by retry. */
static size_t fixed_backing_failure(size_t fault, int mode) {
    fixture *f=create("i32.const 0","local.get $n");
    check(f!=NULL,"create fixed backing transaction fixture");
    if (!f) return 0;
    waste_resource_budget budget={.memory_limit=16,.file_limit=16*EXEC_PAGE_SIZE};
    f->store.execution_control.resources=&budget;
    f->store.kernel->resources=&budget;
    const uint8_t a_path[]="/tmp/fixed-old", b_path[]="/tmp/fixed-new";
    int a=posix_kernel_open(f->store.kernel,a_path,sizeof(a_path)-1,POSIX_O_CREAT|POSIX_O_RDWR,0600);
    int b=posix_kernel_open(f->store.kernel,b_path,sizeof(b_path)-1,POSIX_O_CREAT|POSIX_O_RDWR,0600);
    uint32_t base=UINT32_C(0x90000000), middle=base+EXEC_PAGE_SIZE;
    uint32_t target=mode==4 ? base+5*EXEC_PAGE_SIZE : middle;
    uint32_t length=mode==3 ? 2*EXEC_PAGE_SIZE : EXEC_PAGE_SIZE;
    wasm_value result={0}; int count=0;
    uint8_t old_value=65,new_value=122,dirty=99;
    int ready=a>=0 && b>=0 && !posix_kernel_ftruncate(f->store.kernel,a,3*EXEC_PAGE_SIZE) &&
        !posix_kernel_ftruncate(f->store.kernel,b,3*EXEC_PAGE_SIZE) &&
        posix_kernel_pwrite(f->store.kernel,a,&old_value,1,EXEC_PAGE_SIZE)==1 &&
        posix_kernel_pwrite(f->store.kernel,b,&new_value,1,EXEC_PAGE_SIZE)==1 &&
        fixed_map_import(f,base,3*EXEC_PAGE_SIZE,0x100000|(mode==2||mode==6?1:2),a,0,&result,&count)==EXEC_OK &&
        count==1 && (uint32_t)result.i32==base;
    check(ready,"prepare retained old file mapping and independent incoming inode");
    if (!ready) { destroy(f); return 0; }
    native_process_capsule *capsule=native_store_active_capsule(&f->store);
    exec_memory *memory=f->engine->memory;
    check(exec_memory_write(memory,middle,&dirty,1,&f->error)==EXEC_OK &&
          !native_process_capsule_mprotect_range(capsule,middle,EXEC_PAGE_SIZE,1),
          "dirty the old page and preserve a distinct old readonly protection");
    int child=0;
    if (mode<2) {
        f->store.execution_control.resources=NULL;
        int fork_status=native_store_fork_process(&f->store,&child);
        f->store.execution_control.resources=&budget;
        check(!fork_status,"fork an old-backing peer before replacement allocation");
    }
    native_process_capsule *peer=child ? native_store_process_capsule(&f->store,child) : NULL;
    posix_file_object *old_file=f->store.kernel->fds[a].ofd->regular.file;
    posix_file_object *new_file=f->store.kernel->fds[b].ofd->regular.file;
    uint32_t old_refs=old_file->refs,new_refs=new_file->refs;
    exec_memory_page *page=memory->page_data[middle/EXEC_PAGE_SIZE];
    uint32_t page_refs=page->refs,regions=capsule->region_count,mappings=memory->mapping_count;
    native_process_region *region_table=capsule->regions;
    native_process_file_mapping *file_table=capsule->file_mappings;
    exec_memory_mapping *mapping_table=memory->mappings;
    exec_memory_page **page_table=memory->page_data;
    uint8_t *protection_table=memory->page_protection;
    uint64_t pages=memory->pages,linear=memory->linear_pages,resident=budget.memory_pages;
    int flags=0x10|(mode==1||mode==2||mode==3||mode==6?1:2)|(mode==3?0x20:0);
    int source=mode==3 ? -1 : mode==2||mode==6 ? a : b;
    uint64_t offset=mode==3 ? 0 : mode==6 ? 3*EXEC_PAGE_SIZE : EXEC_PAGE_SIZE;
    if (mode==5) {
        budget.memory_limit=resident;
        check(fixed_map_import(f,target,length,flags,source,offset,&result,&count)==EXEC_OK &&
              count==1 && result.i32==-1 && budget.exhausted==WASTE_RESOURCE_MEMORY &&
              budget.memory_pages==resident && memory->page_data[middle/EXEC_PAGE_SIZE]==page &&
              page->bytes[0]==99 && page->dirty && memory->page_protection[middle/EXEC_PAGE_SIZE]==1,
              "ordinary backing-budget refusal preserves the old mapping before retry");
        budget.memory_limit=16;
    }
    fault_begin(fault);
    exec_status status=fixed_map_import(f,target,length,flags,source,offset,&result,&count);
    fault_end();
    size_t allocations=fault_index;
    if (fault!=SIZE_MAX) {
        check(fault_injected && status==EXEC_OK && count==1 && result.i32==-1 &&
              memory->pages==pages && memory->linear_pages==linear && memory->page_data==page_table &&
              memory->page_protection==protection_table && memory->mappings==mapping_table &&
              memory->mapping_count==mappings && capsule->regions==region_table && capsule->region_count==regions &&
              capsule->file_mappings==file_table && capsule->file_mapping_count==1 &&
              memory->page_data[middle/EXEC_PAGE_SIZE]==page && page->refs==page_refs &&
              page->bytes[0]==99 && page->dirty && protection_table[middle/EXEC_PAGE_SIZE]==1 &&
              old_file->data[EXEC_PAGE_SIZE]==65 && old_file->refs==old_refs && new_file->refs==new_refs &&
              !new_file->views && budget.memory_pages==resident,
              "failed fixed transaction preserves bytes, dirty flags, interests, tables, extents and permissions");
        status=fixed_map_import(f,target,length,flags,source,offset,&result,&count);
    }
    uint8_t observed=0;
    uint32_t wanted_records=mode==3?1:mode==4?2:3;
    if (mode==6) {
        check(status==EXEC_OK && count==1 && (uint32_t)result.i32==target &&
              exec_memory_read(memory,target,&observed,1,&f->error)==EXEC_ERROR_TRAP &&
              f->error.signal==POSIX_SIGBUS && !posix_kernel_ftruncate(f->store.kernel,a,4*EXEC_PAGE_SIZE),
              "same-inode absent-page replacement faults until the backing file grows");
    }
    check(status==EXEC_OK && count==1 && (uint32_t)result.i32==target &&
          exec_memory_read(memory,target,&observed,1,&f->error)==EXEC_OK &&
          observed==(mode==3||mode==6?0:mode==2?99:122) && memory->linear_pages==linear &&
          memory->page_protection[target/EXEC_PAGE_SIZE]==3 && capsule->file_mapping_count==wanted_records,
          "fixed retry publishes prepared backing and complete mapping ownership together");
    if (mode==2) check(memory->page_data[target/EXEC_PAGE_SIZE]==page && page->refs==page_refs &&
          old_file->data[EXEC_PAGE_SIZE]==99,"same-inode replacement retains page identity through writeback and commit");
    if (mode==4) check(memory->pages==target/EXEC_PAGE_SIZE+1 &&
          !exec_memory_page_is_mapped(memory,base/EXEC_PAGE_SIZE+3) &&
          !exec_memory_page_is_mapped(memory,base/EXEC_PAGE_SIZE+4) &&
          memory->page_data[middle/EXEC_PAGE_SIZE]==page && page->bytes[0]==99,
          "successful table growth preserves the old range and unmapped intervening holes");
    if (peer) check(peer->engine->memory->page_data[middle/EXEC_PAGE_SIZE]==page &&
          exec_memory_read(peer->engine->memory,middle,&observed,1,NULL)==EXEC_OK && observed==99,
          "replacement leaves the fork peer's old private file bytes intact");
    destroy(f);
    check(!fault_live && !budget.memory_pages && !budget.file_bytes,
          "fixed transaction failure/retry teardown releases every prepared allocation and inode payload");
    return allocations;
}

static size_t shared_file_view_failure(size_t fault) {
    fixture *f = create("i32.const 0", "local.get $n");
    check(f != NULL, "create inode backing allocation fixture");
    if (!f) return 0;
    waste_resource_budget budget = {.memory_limit = 1};
    f->store.execution_control.resources = &budget;
    const uint8_t path[] = "/tmp/shared-view-failure";
    int fd = posix_kernel_open(f->store.kernel, path, sizeof(path) - 1,
        POSIX_O_CREAT | POSIX_O_RDWR, 0600);
    int ready = fd >= 0 && !posix_kernel_ftruncate(f->store.kernel, fd, 4);
    check(ready, "prepare inode before backing allocation injection");
    if (!ready) { destroy(f); return 0; }
    posix_file_object *file = f->store.kernel->fds[fd].ofd->regular.file;
    uint32_t refs = file->refs;
    exec_memory_page *page = (exec_memory_page *)(uintptr_t)1;
    fault_begin(fault);
    int status = native_store_shared_file_page(&f->store, file, 0, &page);
    fault_end();
    size_t allocations = fault_index;
    if (fault != SIZE_MAX) {
        check(fault_injected && status == -POSIX_ENOMEM &&
              page == (exec_memory_page *)(uintptr_t)1 && file->refs == refs &&
              !file->views && !budget.memory_pages,
              "failed backing admission publishes no inode view, page charge or output");
        status = native_store_shared_file_page(&f->store, file, 0, &page);
    }
    check(!status && page && page->refs == 2 && file->refs == refs &&
          budget.memory_pages == 1 && file->views && file->views->backing == page,
          "backing admission retries with one inode and one owned caller interest");
    if (!status) {
        page->bytes[0] = 77;
        exec_memory_page_release(page);
    }
    uint8_t byte = 0;
    check(!file->views && !budget.memory_pages &&
          posix_kernel_pread(f->store.kernel, fd, &byte, 1, 0) == 1 && byte == 77,
          "last caller release flushes bytes and returns its page charge before store teardown");
    destroy(f);
    check(!fault_live && !budget.memory_pages,
          "backing admission teardown releases every partial and committed allocation");
    return allocations;
}

int main(void) {
    for (unsigned kind = 0; kind < 3; kind++) {
        size_t points = aio_admission_failure(SIZE_MAX, kind);
        check(points > 0 && points < 8, "bound asynchronous request allocation sweep");
        for (size_t i = 0; i < points; i++) (void)aio_admission_failure(i, kind);
        fprintf(stderr, "AIO admission mode %u allocation failures: %zu points\n", kind, points);
    }
    for (int crossing = 0; crossing < 2; crossing++) {
        size_t points = aio_output_failure(SIZE_MAX, crossing);
        check(points > 0 && points < 8, "bound asynchronous output allocation sweep");
        for (size_t i = 0; i < points; i++) (void)aio_output_failure(i, crossing);
        fprintf(stderr, "AIO output allocation failures: %zu points (%s-page output)\n", points, crossing ? "cross" : "single");
    }
    for (unsigned kind = 0; kind < 3; kind++) {
        size_t points = message_admission_failure(SIZE_MAX, kind);
        check(points > 0 && points < 8, "bound queue/payload admission allocation sweep");
        for (size_t i = 0; i < points; i++) (void)message_admission_failure(i, kind);
        fprintf(stderr, "Message queue admission %u allocation failures: %zu points\n", kind, points);
    }
    for (int crossing = 0; crossing <= 1; crossing++) {
        size_t points = message_output_failure(SIZE_MAX, crossing);
        check(points > 0 && points < 8, "bound queue receive COW allocation sweep");
        for (size_t i = 0; i < points; i++) (void)message_output_failure(i, crossing);
        fprintf(stderr, "Message queue receive allocation failures: %zu points (%s-page output)\n", points, crossing ? "cross" : "single");
    }
    for (unsigned kind = 0; kind < 3; kind++) {
        size_t points = mqueue_admission_failure(SIZE_MAX, kind);
        check(points > 0 && points < 8, "bound named-queue admission allocation sweep");
        for (size_t i = 0; i < points; i++) (void)mqueue_admission_failure(i, kind);
        fprintf(stderr, "Named queue admission mode %u allocation failures: %zu points\n", kind, points);
    }
    for (int crossing = 0; crossing < 2; crossing++) {
        size_t points = mqueue_output_failure(SIZE_MAX, crossing);
        check(points > 0 && points < 8, "bound named-queue payload and priority COW allocation sweep");
        for (size_t i = 0; i < points; i++) (void)mqueue_output_failure(i, crossing);
        fprintf(stderr, "Named queue receive allocation failures: %zu points (%s-page payload)\n", points, crossing ? "cross" : "single");
    }
    const uint32_t io_ops[3] = {WASTE_IO_READ, WASTE_IO_WRITE, WASTE_IO_SEEK};
    for (unsigned op = 0; op < 3; op++) {
        size_t single_io_points = 0;
        for (int crossing = 0; crossing <= 1; crossing++) {
            size_t points = io_result_failure(SIZE_MAX, io_ops[op], crossing);
            check(points > 0 && points < 32 && (!crossing || points > single_io_points),
                  "measure bounded I/O-result COW and buffer allocations");
            if (!crossing) single_io_points = points;
            for (size_t i = 0; i < points; i++) (void)io_result_failure(i, io_ops[op], crossing);
            fprintf(stderr, "I/O-result op %u allocation failures: %zu points (%s-page receipt)\n",
                    io_ops[op], points, crossing ? "cross" : "single");
        }
    }
    size_t late_tls = late_tls_admission_failure(SIZE_MAX);
    check(late_tls > 0 && late_tls < 2048, "bound late TLS loader allocation failure injection");
    for (size_t i = 0; i < late_tls; i++) (void)late_tls_admission_failure(i);
    fprintf(stderr, "Late TLS loader allocation failures: %zu points\n", late_tls);
    for (int mode=0;mode<7;mode++) {
        if (mode==5) continue;
        size_t points=fixed_backing_failure(SIZE_MAX,mode);
        check(points>0 && points<64,"bound each prepared fixed backing allocation sweep");
        for (size_t i=0;i<points;i++) (void)fixed_backing_failure(i,mode);
        fprintf(stderr,"Fixed backing mode %d allocation failures: %zu points\n",mode,points);
    }
    (void)fixed_backing_failure(SIZE_MAX,5);
    size_t alias_points=file_view_alias_failure(SIZE_MAX);
    check(alias_points>0 && alias_points<32,"bound shared alias admission allocation sweep");
    for (size_t i=0;i<alias_points;i++) (void)file_view_alias_failure(i);
    fprintf(stderr,"Shared file alias admission allocation failures: %zu points\n",alias_points);
    size_t file_view_points = shared_file_view_failure(SIZE_MAX);
    check(file_view_points > 0 && file_view_points < 16, "bound inode backing allocation sweep");
    for (size_t i = 0; i < file_view_points; i++) (void)shared_file_view_failure(i);
    fprintf(stderr, "Shared file backing allocation failures: %zu points\n", file_view_points);
    size_t single_info_points = 0;
    for (int crossing = 0; crossing <= 1; crossing++) {
        size_t points = thread_info_failure(SIZE_MAX, crossing);
        check(points > 0 && points < 16 && (!crossing || points > single_info_points),
              "measure bounded metadata COW allocations on each destination page");
        if (!crossing) single_info_points = points;
        for (size_t i = 0; i < points; i++) (void)thread_info_failure(i, crossing);
        fprintf(stderr, "Thread metadata allocation failures: %zu points (%s-page output)\n",
            points, crossing ? "cross" : "single");
    }
    size_t single_probe_points = 0;
    for (int crossing = 0; crossing <= 1; crossing++) {
        size_t probes = memory_probe_failure(SIZE_MAX, crossing);
        check(probes > 0 && probes < 16 && (!crossing || probes > single_probe_points),
              "measure bounded checked-read COW allocation points for every destination page");
        if (!crossing) single_probe_points = probes;
        for (size_t i = 0; i < probes; i++) (void)memory_probe_failure(i, crossing);
        fprintf(stderr, "Checked-read allocation failures: %zu points (%s-page output)\n",
            probes, crossing ? "cross" : "single");
    }
    size_t spawn_copies = spawn_decode_failure(SIZE_MAX), spawn_kernels = spawn_begin_failure(SIZE_MAX);
    check(spawn_copies > 0 && spawn_copies < 64 && spawn_kernels > 0 && spawn_kernels < 256,
          "bound spawn request and child-kernel allocation sweeps");
    for (size_t i = 0; i < spawn_copies; i++) (void)spawn_decode_failure(i);
    for (size_t i = 0; i < spawn_kernels; i++) (void)spawn_begin_failure(i);
    fprintf(stderr, "Spawn allocation failures: %zu input-copy/%zu kernel points\n", spawn_copies, spawn_kernels);
    size_t mapping_allocations = mapping_replacement(SIZE_MAX);
    check(mapping_allocations > 0 && mapping_allocations < 16, "bound fixed mapping allocation sweep");
    for (size_t i = 0; i < mapping_allocations; i++) (void)mapping_replacement(i);
    fprintf(stderr, "Mapping replacement allocation failures: %zu points\n", mapping_allocations);
    scalar_admission_failure();
    scalar_warm_admission();
    size_t scalar_forks=scalar_fork(SIZE_MAX);
    check(scalar_forks>0 && scalar_forks<128,"bound scalar fork allocation failure injection");
    for(size_t i=0;i<scalar_forks;i++)(void)scalar_fork(i);
    fprintf(stderr,"Scalar fork allocation failures: %zu points\n",scalar_forks);
    size_t constructor_allocations = constructor_admission(SIZE_MAX);
    check(constructor_allocations > 0 && constructor_allocations < 2048,
          "bound constructor admission allocation injection");
    for (size_t i = 0; i < constructor_allocations; i++) (void)constructor_admission(i);
    fprintf(stderr, "Constructor admission allocation failures: %zu points\n", constructor_allocations);
    for (int cyclic = 0; cyclic <= 1; cyclic++) {
        size_t group_allocations = group_admission(SIZE_MAX, cyclic);
        check(group_allocations > 0 && group_allocations < 2048, "bound whole-group allocation injection");
        for (size_t i = 0; i < group_allocations; i++) (void)group_admission(i, cyclic);
        fprintf(stderr, "%s staging allocation failures: %zu points\n",
                cyclic ? "Declared cycle" : "Group", group_allocations);
    }
    for (unsigned mode = 0; mode < 3; mode++) yielded_source_plan_reclamation(mode);
    for (unsigned version=1;version<=2;version++) {
        size_t finalizer_allocations = finalizer_dispatch(SIZE_MAX,version);
        check(finalizer_allocations > 0 && finalizer_allocations < 64,
              "bound first-dispatch allocation injection");
        for (size_t i = 0; i < finalizer_allocations; i++) (void)finalizer_dispatch(i,version);
        fprintf(stderr, "Finalizer v%u dispatch allocation failures: %zu points\n",version,finalizer_allocations);
    }
    size_t callback_cold = callback_admission(SIZE_MAX, 0);
    size_t callback_grow = callback_admission(SIZE_MAX, 1);
    size_t callback_forks = callback_fork(SIZE_MAX);
    check(callback_cold == 1 && callback_grow == 1 && callback_forks > 0 && callback_forks < 128,
          "measure bounded callback admission, growth and fork allocation paths");
    for (size_t i = 0; i < callback_cold; i++) (void)callback_admission(i, 0);
    for (size_t i = 0; i < callback_grow; i++) (void)callback_admission(i, 1);
    for (size_t i = 0; i < callback_forks; i++) (void)callback_fork(i);
    fprintf(stderr, "Callback allocation failures: %zu admission/%zu growth/%zu fork points\n",
            callback_cold, callback_grow, callback_forks);
    size_t creation = admission(SIZE_MAX), providers = growth(SIZE_MAX);
    size_t tls = tls_admission(SIZE_MAX);
    size_t automatic = automatic_tls(SIZE_MAX, 0), initialization = automatic_tls(SIZE_MAX, 1);
    size_t cold = automatic_tls(SIZE_MAX, 2);
    size_t main_tls = main_tls_prepare(SIZE_MAX);
    size_t storage = storage_prepare(SIZE_MAX);
    size_t arena_forks = storage_fork(SIZE_MAX);
    size_t commits = exec_commit(SIZE_MAX);
    size_t preparations = exec_prepare(SIZE_MAX);
    size_t forks = namespace_fork(SIZE_MAX);
    check(creation > 0 && creation < 128 && providers > 0 && providers < 128,
          "allocation probe measured bounded nonempty success paths");
    for (size_t i = 0; i < creation; i++) (void)admission(i);
    for (size_t i = 0; i < providers; i++) (void)growth(i);
    check(tls > 0 && tls < 128, "measure bounded prepared TLS admission allocations");
    for (size_t i = 0; i < tls; i++) (void)tls_admission(i);
    check(automatic > 0 && automatic < 128 && initialization > 0 && initialization < 128 &&
          cold > automatic && cold < 128,
          "measure bounded automatic admission and initializer evaluator allocation paths");
    for (size_t i = 0; i < automatic; i++) (void)automatic_tls(i, 0);
    for (size_t i = 0; i < initialization; i++) (void)automatic_tls(i, 1);
    for (size_t i = 0; i < cold; i++) (void)automatic_tls(i, 2);
    check(main_tls > 0 && main_tls < 256, "measure bounded main TLS metadata/code/arena preparation allocations");
    for (size_t i = 0; i < main_tls; i++) (void)main_tls_prepare(i);
    check(storage > 0 && storage < 128, "measure bounded arena preparation allocations");
    for (size_t i = 0; i < storage; i++) (void)storage_prepare(i);
    check(arena_forks > 0 && arena_forks < 2048, "measure bounded owned-storage fork allocations");
    for (size_t i = 0; i < arena_forks; i++) (void)storage_fork(i);
    check(commits > 0 && commits < 128, "measure bounded nonempty exec commit allocations");
    for (size_t i = 0; i < commits; i++) (void)exec_commit(i);
    check(preparations > 0 && preparations < 2048, "measure bounded nonempty namespace preparation allocations");
    for (size_t i = 0; i < preparations; i++) (void)exec_prepare(i);
    check(forks > 0 && forks < 2048, "measure bounded nonempty namespace fork allocations");
    for (size_t i = 0; i < forks; i++) (void)namespace_fork(i);
    fprintf(stderr, "Thread allocation failures: %zu admission/%zu TLS/%zu automatic/%zu initialization/%zu cold/%zu main-TLS/%zu storage/%zu arena-fork/%zu growth/%zu exec/%zu preparation/%zu fork points, %d checks, %d failures\n",
            creation, tls, automatic, initialization, cold, main_tls, storage, arena_forks, providers, commits, preparations, forks, checks, failures);
    return failures != 0;
}
