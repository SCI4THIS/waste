#include "store.h"
#include "../vfs/usr/include/waste/abi/mman.h"
#include "../vfs/usr/include/waste/abi/wait.h"
#include "../vfs/usr/include/waste/abi/scalar-call.h"
#include "../vfs/usr/include/waste/abi/spawn.h"

#include <stdlib.h>
#include <stdio.h>
#include <string.h>

extern void native_process_image_release(native_process_image *image)
    __attribute__((weak));
extern void native_process_image_retain(native_process_image *image)
    __attribute__((weak));
extern void exec_continuation_destroy(exec_continuation *continuation)
    __attribute__((weak));
extern exec_status exec_clone_engine(const waste_exec_engine *source,
                                     waste_exec_engine **clone_out,
                                     exec_error *error)
    __attribute__((weak));
extern exec_status exec_clone_engine_bind(waste_exec_engine *clone,
                                          const exec_clone_binding *bindings,
                                          uint32_t binding_count,
                                          exec_error *error)
    __attribute__((weak));
extern void exec_free(waste_exec_engine *engine) __attribute__((weak));
extern void native_process_namespace_release(native_process_namespace *) __attribute__((weak));
extern native_process_namespace *native_store_clone_namespace(
    const native_process_capsule *) __attribute__((weak));
extern void native_store_checkpoint_destroy(native_store_checkpoint *checkpoint)
    __attribute__((weak));
extern void exec_evaluator_state_destroy(exec_evaluator_state *state)
    __attribute__((weak));
extern exec_status exec_evaluator_state_exchange(waste_exec_engine *engine,
    exec_evaluator_state *inactive, exec_error *error) __attribute__((weak));

static void release_image(native_process_image *image) {
    if (image && native_process_image_release)
        native_process_image_release(image);
}

void native_process_capsule_clear_handler(native_process_capsule *capsule) {
    if (!capsule) return;
    free(capsule->handler.source);
    if (capsule->handler.destroy_context && capsule->handler.context)
        capsule->handler.destroy_context(capsule->handler.context);
    memset(&capsule->handler, 0, sizeof(capsule->handler));
    capsule->handler.status = EXEC_OK;
}

static native_process *active_process(native_store *store);
static native_process *find_process(native_store *store, int pid);

static void native_file_page_release(void *backing) {
    exec_memory_page *page = backing;
    /* The inode may die while an independent memory still retains its page. */
    page->on_idle = NULL;
    page->idle_context = NULL;
    exec_memory_page_release(page);
}

static void native_file_page_idle(void *backing, void *context) {
    posix_file_object *file = context;
    for (posix_file_view *view = file->views; view; view = view->next) {
        if (view->backing != backing || view->release != native_file_page_release) continue;
        (void)posix_kernel_file_remove_view(file, view);
        return;
    }
}

int native_store_shared_file_page(native_store *store,
                                  posix_file_object *file_object,
                                  uint64_t file_offset,
                                  exec_memory_page **page_out) {
    if (!store || !file_object || !page_out ||
        file_object->metadata.kind != POSIX_NODE_REGULAR ||
        file_offset % EXEC_PAGE_SIZE != 0 ||
        file_offset > UINT64_MAX - EXEC_PAGE_SIZE)
        return -POSIX_EINVAL;
    posix_file_view *view = posix_kernel_file_find_view(
        file_object, file_offset, EXEC_PAGE_SIZE);
    exec_memory_page *page;
    if (view) {
        if (view->release != native_file_page_release) return -POSIX_EINVAL;
        page = (exec_memory_page *)view->backing;
        if (page->refs == UINT32_MAX) return -POSIX_EOVERFLOW;
    } else {
        page = exec_memory_page_allocate(store->execution_control.resources);
        if (!page) return -POSIX_ENOMEM;
        /* Native views are whole aligned pages. No existing view overlaps
         * this new page, so its inode bytes are current without flushing
         * unrelated dirty views during fallible mapping preparation. */
        if (file_offset < file_object->data_capacity) {
            size_t length = file_object->data_capacity - (size_t)file_offset;
            if (length > EXEC_PAGE_SIZE) length = EXEC_PAGE_SIZE;
            memcpy(page->bytes, file_object->data + file_offset, length);
        }
        int result = posix_kernel_file_add_view(file_object, file_offset,
            EXEC_PAGE_SIZE, page->bytes, page, native_file_page_release);
        if (result < 0) {
            exec_memory_page_release(page);
            return result;
        }
        page->shared = 1;
        page->on_idle = native_file_page_idle;
        page->idle_context = file_object;
    }
    /* Transfer a temporary external interest to the caller. Binding a memory
     * takes another reference; retiring the final external interest flushes
     * and removes the inode view without retaining a store-wide cache. */
    exec_memory_page_retain(page);
    *page_out = page;
    return 0;
}

static int native_process_validate_memory_access(
        const exec_memory *memory, uint64_t offset, size_t length,
        uint8_t access, void *context, void *error_pointer) {
    native_process_capsule *capsule = (native_process_capsule *)context;
    exec_error *error = (exec_error *)error_pointer;
    if (!capsule || !length) return 0;
    if (access & EXEC_MEMORY_PROT_WRITE) {
        native_thread_execution *selected = capsule->selected_tid ?
            native_process_capsule_thread(capsule) : &capsule->initial_thread;
        if (selected && selected->tls_initializing) {
            const native_thread_storage *storage = selected->storage;
            uint64_t end = storage ? (storage->first_page + storage->page_count) * EXEC_PAGE_SIZE : 0;
            if (!storage || memory != capsule->engine->memory || offset < storage->stack_low ||
                offset > end || length > end - offset)
                return exec_fail(error, EXEC_ERROR_UNSUPPORTED, "TLS initializer writes outside its arena");
        }
    }
    /* Ordinary accesses to writable/readable pages need no arena-list walk. */
    int check_guards = 0;
    if (capsule->thread_storage && memory && memory->page_protection) {
        uint64_t first = offset / EXEC_PAGE_SIZE;
        uint64_t last = (offset + length - 1) / EXEC_PAGE_SIZE;
        if (first == last) {
            if (first < memory->pages && !memory->page_protection[first])
                check_guards = 1;
        } else {
            for (uint64_t page = first; page <= last && page < memory->pages; page++)
                if (!memory->page_protection[page]) { check_guards = 1; break; }
        }
    }
    for (const native_thread_storage *storage = check_guards ? capsule->thread_storage : NULL;
         storage; storage = storage->next) {
        uint64_t low = storage->first_page * EXEC_PAGE_SIZE;
        if (!storage->guard_pages || offset >= storage->stack_low ||
            (offset <= UINT64_MAX - length && offset + length <= low)) continue;
        (void)exec_fail(error, EXEC_ERROR_TRAP, "thread C stack guard access");
        if (error) {
            error->signal = POSIX_SIGSEGV;
            error->memory_fault = EXEC_MEMORY_FAULT_STACK;
            error->memory_fault_address = offset;
            error->memory_fault_length = length;
            error->memory_fault_access = access;
        }
        return EXEC_ERROR_TRAP;
    }
    for (uint32_t i = 0; i < capsule->file_mapping_count; i++) {
        native_process_file_mapping *mapping = &capsule->file_mappings[i];
        uint64_t mapping_end = mapping->address + mapping->length;
        uint64_t access_end = offset > UINT64_MAX - length ?
            UINT64_MAX : offset + length;
        if (offset >= mapping_end || access_end <= mapping->address)
            continue;
        uint64_t file_size = mapping->file_object->data_capacity;
        uint64_t available = file_size > mapping->file_offset ?
            file_size - mapping->file_offset : 0;
        uint64_t valid_length = (available / EXEC_PAGE_SIZE +
            (available % EXEC_PAGE_SIZE != 0)) * EXEC_PAGE_SIZE;
        if (valid_length > mapping->length) valid_length = mapping->length;
        uint64_t overlap_end = access_end < mapping_end ? access_end : mapping_end;
        if (overlap_end > mapping->address + valid_length) {
            (void)exec_fail(error, EXEC_ERROR_TRAP,
                            "access past end of file mapping");
            if (error) {
                error->signal = POSIX_SIGBUS;
                error->memory_fault = EXEC_MEMORY_FAULT_FILE_TRUNCATED;
                error->memory_fault_address = offset;
                error->memory_fault_length = length;
                error->memory_fault_access = access;
            }
            return EXEC_ERROR_TRAP;
        }
    }
    return 0;
}

void native_process_sync_memory_access_flags(native_process_capsule *capsule) {
    if (!capsule || !capsule->engine || !capsule->engine->memory) return;
    exec_memory *memory = capsule->engine->memory;
    if (capsule->engine && capsule->engine->execution_control)
        capsule->engine->execution_control->fast_stack_bounds_valid = 0;
    if (memory->access_check != native_process_validate_memory_access) {
        memory->fast_access_mask = 0;
        memory->fast_exclude_first_page = 0;
        memory->fast_exclude_page_count = 0;
        exec_memory_invalidate_fast_cache(memory);
        return;
    }
    uint64_t first_page = UINT64_MAX;
    uint64_t end_page = 0;
    for (uint32_t i = 0; i < capsule->file_mapping_count; i++) {
        const native_process_file_mapping *mapping = &capsule->file_mappings[i];
        if (!mapping->length) continue;
        uint64_t start = mapping->address / EXEC_PAGE_SIZE;
        uint64_t end = mapping->address <= UINT64_MAX - mapping->length ?
            (mapping->address + mapping->length - 1u) / EXEC_PAGE_SIZE + 1u :
            memory->pages;
        if (start < first_page) first_page = start;
        if (end > end_page) end_page = end;
    }
    if (first_page < end_page) {
        memory->fast_exclude_first_page = first_page;
        memory->fast_exclude_page_count = end_page - first_page;
    } else {
        memory->fast_exclude_first_page = 0;
        memory->fast_exclude_page_count = 0;
    }
    uint8_t mask = EXEC_MEMORY_PROT_READ | EXEC_MEMORY_PROT_WRITE;
    for (const native_thread_execution *thread = &capsule->initial_thread;
         thread; thread = thread->next) {
        if (thread->tls_initializing) {
            mask = EXEC_MEMORY_PROT_READ;
            break;
        }
    }
    memory->fast_access_mask = mask;
    exec_memory_invalidate_fast_cache(memory);
}

int native_store_complete_process_handler(native_store *store,
                                          exec_status status, int exit_code) {
    native_process *process = active_process(store);
    native_process_capsule *capsule;
    if (!process || process->pid == 1 || process->zombie ||
        exit_code < 0 || exit_code > 255 ||
        process->capsule.initial_thread.pending_result_valid)
        return -POSIX_EINVAL;
    capsule = &process->capsule;
    if (capsule->handler.kind == NATIVE_PROCESS_HANDLER_NONE)
        return -POSIX_EINVAL;
    if (capsule->initial_thread.state != NATIVE_PROCESS_RUNNABLE)
        return -POSIX_EBUSY;
    capsule->handler.status = status;
    capsule->handler.exit_code = exit_code;
    capsule->initial_thread.pending_error = (int)status;
    capsule->initial_thread.pending_result = exit_code;
    capsule->initial_thread.pending_result_valid = 1;
    native_process_capsule_clear_handler(capsule);
    return native_store_exit_process(store, exit_code);
}

int native_store_complete_process_handler_default(native_store *store,
                                                  exec_status status) {
    native_process *process = active_process(store);
    if (!process || process->capsule.handler.kind == NATIVE_PROCESS_HANDLER_NONE)
        return -POSIX_EINVAL;
    return native_store_complete_process_handler(
        store, status,
        native_process_handler_default_exit_code(
            status, process->capsule.handler.exit_code));
}

int native_store_complete_process_handler_signal(native_store *store,
                                                 exec_status status,
                                                 int signal) {
    native_process *process = active_process(store);
    native_process_capsule *capsule;
    if (!process || process->pid == 1 || process->zombie ||
        signal <= 0 || signal > POSIX_SIGNAL_MAX ||
        process->capsule.initial_thread.pending_result_valid)
        return -POSIX_EINVAL;
    capsule = &process->capsule;
    if (capsule->handler.kind == NATIVE_PROCESS_HANDLER_NONE ||
        capsule->initial_thread.state != NATIVE_PROCESS_RUNNABLE)
        return -POSIX_EBUSY;
    capsule->handler.status = status;
    capsule->handler.exit_code = 128 + signal;
    capsule->initial_thread.pending_error = (int)status;
    capsule->initial_thread.pending_result = 128 + signal;
    capsule->initial_thread.pending_result_valid = 1;
    native_process_capsule_clear_handler(capsule);
    process->exit_status = signal & 0x7f;
    process->zombie = 1;
    capsule->initial_thread.state = NATIVE_PROCESS_EXITED;
    capsule->pending_transition = NATIVE_PROCESS_TRANSITION_EXIT;
    posix_kernel_close_all_fds(process->kernel);
    return 0;
}

int native_store_complete_process_handler_result_and_wake(
        native_store *store) {
    native_process *process = active_process(store);
    exec_status status;
    int exit_code;
    if (!process || process->capsule.handler.kind == NATIVE_PROCESS_HANDLER_NONE)
        return -POSIX_EINVAL;
    status = process->capsule.handler.status;
    exit_code = native_process_handler_default_exit_code(
        status, process->capsule.handler.exit_code);
    return native_store_complete_process_handler_and_wake(
        store, status, exit_code);
}

int native_store_complete_process_handler_and_wake(
        native_store *store, exec_status status, int exit_code) {
    native_process *child = active_process(store);
    native_process *parent;
    int child_pid;
    if (!child || child->pid == 1 || child->ppid <= 0)
        return -POSIX_EINVAL;
    parent = find_process(store, child->ppid);
    if (!parent || parent->zombie || parent->capsule.initial_thread.pending_result_valid ||
        parent->capsule.pending_transition != NATIVE_PROCESS_TRANSITION_NONE)
        return -POSIX_EBUSY;
    child_pid = child->pid;
    if (native_store_complete_process_handler(store, status, exit_code) != 0)
        return -POSIX_EINVAL;
    return native_store_wake_process(store, parent->pid, child_pid);
}

int native_store_complete_process_handler_and_wake_default(
        native_store *store, exec_status status) {
    native_process *process = active_process(store);
    if (!process || process->capsule.handler.kind == NATIVE_PROCESS_HANDLER_NONE)
        return -POSIX_EINVAL;
    return native_store_complete_process_handler_and_wake(
        store, status,
        native_process_handler_default_exit_code(
            status, process->capsule.handler.exit_code));
}

int native_process_handler_default_exit_code(exec_status status,
                                             int explicit_exit_code) {
    if (status == EXEC_OK) return 0;
    if (status == EXEC_ERROR_EXIT) return explicit_exit_code;
    if (status == EXEC_ERROR_FORMAT || status == EXEC_ERROR_UNSUPPORTED ||
        status == EXEC_ERROR_NOT_FOUND)
        return 126;
    return 127;
}

int native_process_capsule_install_handler(
        native_process_capsule *capsule, native_process_handler_kind kind,
        uint8_t *source, size_t source_size, void *context,
        native_process_handler_context_destroy destroy_context) {
    if (!capsule || kind != NATIVE_PROCESS_HANDLER_WAST || !source ||
        source_size == 0 || source_size > NATIVE_EXEC_BYTES_MAX ||
        capsule->handler.kind != NATIVE_PROCESS_HANDLER_NONE)
        return -POSIX_EINVAL;
    capsule->handler.kind = kind;
    capsule->handler.source = source;
    capsule->handler.source_size = source_size;
    capsule->handler.stream_offset = 0;
    capsule->handler.stream_line = 1;
    capsule->handler.context = context;
    capsule->handler.destroy_context = destroy_context;
    capsule->handler.status = EXEC_OK;
    capsule->handler.exit_code = 0;
    return 0;
}

int native_process_capsule_attach_handler_context(
        native_process_capsule *capsule, void *context,
        native_process_handler_context_destroy destroy_context) {
    if (!capsule || capsule->handler.kind == NATIVE_PROCESS_HANDLER_NONE ||
        !context || capsule->handler.context)
        return -POSIX_EINVAL;
    capsule->handler.context = context;
    capsule->handler.destroy_context = destroy_context;
    return 0;
}

int native_process_capsule_handler_cursor(
        const native_process_capsule *capsule, const uint8_t **source_out,
        size_t *size_out, size_t *offset_out, unsigned *line_out) {
    if (!capsule || capsule->handler.kind == NATIVE_PROCESS_HANDLER_NONE ||
        !source_out || !size_out || !offset_out || !line_out)
        return -POSIX_EINVAL;
    *source_out = capsule->handler.source;
    *size_out = capsule->handler.source_size;
    *offset_out = capsule->handler.stream_offset;
    *line_out = capsule->handler.stream_line;
    return 0;
}

int native_process_capsule_advance_handler(native_process_capsule *capsule,
                                           size_t offset, unsigned line) {
    if (!capsule || capsule->handler.kind == NATIVE_PROCESS_HANDLER_NONE ||
        offset < capsule->handler.stream_offset ||
        offset > capsule->handler.source_size || line == 0 ||
        line < capsule->handler.stream_line)
        return -POSIX_EINVAL;
    capsule->handler.stream_offset = offset;
    capsule->handler.stream_line = line;
    return 0;
}

int native_process_capsule_suspend_handler(native_process_capsule *capsule,
                                           native_process_run_state state) {
    if (!capsule || capsule->handler.kind == NATIVE_PROCESS_HANDLER_NONE ||
        capsule->initial_thread.state != NATIVE_PROCESS_RUNNABLE ||
        (state != NATIVE_PROCESS_BROWSER_BLOCKED &&
         state != NATIVE_PROCESS_WAIT_BLOCKED))
        return -POSIX_EINVAL;
    capsule->initial_thread.state = state;
    return 0;
}

int native_process_capsule_resume_handler(native_process_capsule *capsule) {
    if (!capsule || capsule->handler.kind == NATIVE_PROCESS_HANDLER_NONE ||
        ((capsule->initial_thread.state != NATIVE_PROCESS_BROWSER_BLOCKED &&
          capsule->initial_thread.state != NATIVE_PROCESS_WAIT_BLOCKED) &&
         capsule->handler.wait_reason == EXEC_YIELD_NONE))
        return -POSIX_EINVAL;
    capsule->initial_thread.state = NATIVE_PROCESS_RUNNABLE;
    return 0;
}

int native_process_capsule_set_handler_exit_code(native_process_capsule *capsule,
                                                 int exit_code) {
    if (!capsule || capsule->handler.kind == NATIVE_PROCESS_HANDLER_NONE ||
        exit_code < 0 || exit_code > 255)
        return -POSIX_EINVAL;
    capsule->handler.exit_code = exit_code;
    return 0;
}

exec_status native_process_capsule_run_handler_step(
        native_process_capsule *capsule, native_process_handler_step callback,
        void *context) {
    size_t next_offset;
    unsigned next_line;
    exec_status status;
    if (!capsule || capsule->handler.kind == NATIVE_PROCESS_HANDLER_NONE ||
        !callback || capsule->initial_thread.state != NATIVE_PROCESS_RUNNABLE)
        return EXEC_ERROR_FORMAT;
    next_offset = capsule->handler.stream_offset;
    next_line = capsule->handler.stream_line;
    status = callback(capsule->handler.source, capsule->handler.source_size,
                      capsule->handler.stream_offset,
                      capsule->handler.stream_line, &next_offset, &next_line,
                      context);
    if (status != EXEC_OK && status != EXEC_YIELD) {
        capsule->handler.status = status;
        return status;
    }
    if (native_process_capsule_advance_handler(
            capsule, next_offset, next_line) != 0) {
        capsule->handler.status = EXEC_ERROR_FORMAT;
        return EXEC_ERROR_FORMAT;
    }
    capsule->handler.status = status;
    return status;
}

exec_status native_process_capsule_run_attached_handler_step(
        native_process_capsule *capsule, native_process_handler_step callback) {
    if (!capsule || !capsule->handler.context)
        return EXEC_ERROR_FORMAT;
    return native_process_capsule_run_handler_step(
        capsule, callback, capsule->handler.context);
}

exec_status native_store_run_process_handler_step(
        native_store *store, native_process_handler_step callback) {
    native_process_capsule *capsule;
    if (!store) return EXEC_ERROR_FORMAT;
    capsule = native_store_active_capsule(store);
    if (!capsule) return EXEC_ERROR_FORMAT;
    return native_process_capsule_run_attached_handler_step(capsule, callback);
}

int native_store_process_handler_cursor(
        const native_store *store, const uint8_t **source_out,
        size_t *size_out, size_t *offset_out, unsigned *line_out) {
    const native_process_capsule *capsule;
    if (!store) return -POSIX_EINVAL;
    capsule = native_store_active_capsule((native_store *)store);
    if (!capsule) return -POSIX_EINVAL;
    return native_process_capsule_handler_cursor(
        capsule, source_out, size_out, offset_out, line_out);
}

int native_store_process_handler_context(const native_store *store,
                                         void **context_out) {
    const native_process_capsule *capsule;
    if (!store || !context_out) return -POSIX_EINVAL;
    capsule = native_store_active_capsule((native_store *)store);
    if (!capsule || capsule->handler.kind == NATIVE_PROCESS_HANDLER_NONE)
        return -POSIX_EINVAL;
    *context_out = capsule->handler.context;
    return 0;
}

int native_store_process_handler_result(const native_store *store,
                                        exec_status *status_out,
                                        int *exit_code_out) {
    const native_process_capsule *capsule;
    if (!store || !status_out || !exit_code_out) return -POSIX_EINVAL;
    capsule = native_store_active_capsule((native_store *)store);
    if (!capsule || capsule->handler.kind == NATIVE_PROCESS_HANDLER_NONE)
        return -POSIX_EINVAL;
    *status_out = capsule->handler.status;
    *exit_code_out = capsule->handler.exit_code;
    return 0;
}

int native_store_advance_process_handler(native_store *store,
                                          size_t offset, unsigned line) {
    native_process_capsule *capsule;
    if (!store) return -POSIX_EINVAL;
    capsule = native_store_active_capsule(store);
    if (!capsule) return -POSIX_EINVAL;
    return native_process_capsule_advance_handler(capsule, offset, line);
}

int native_store_suspend_process_handler(native_store *store,
                                         native_process_run_state state) {
    native_process_capsule *capsule;
    int result;
    if (!store) return -POSIX_EINVAL;
    capsule = native_store_active_capsule(store);
    if (!capsule) return -POSIX_EINVAL;
    result = native_process_capsule_suspend_handler(capsule, state);
    if (result == 0) capsule->handler.wait_reason = EXEC_YIELD_NONE;
    return result;
}

int native_store_suspend_process_handler_for_yield(
        native_store *store, exec_yield_reason reason) {
    native_process_capsule *capsule;
    if (reason != EXEC_YIELD_READ && reason != EXEC_YIELD_SELECT
            && reason != EXEC_YIELD_HOST_IO && reason != EXEC_YIELD_PUMP
            && reason != EXEC_YIELD_ATOMIC_WAIT)
        return -POSIX_EINVAL;
    if (native_store_suspend_process_handler(
            store, NATIVE_PROCESS_BROWSER_BLOCKED) != 0)
        return -POSIX_EINVAL;
    capsule = native_store_active_capsule(store);
    capsule->handler.wait_reason = reason;
    if (reason == EXEC_YIELD_ATOMIC_WAIT)
        capsule->initial_thread.wait_reason = reason;
    return 0;
}

int native_store_process_handler_wait_reason(
        const native_store *store, exec_yield_reason *reason_out) {
    const native_process_capsule *capsule;
    if (!store || !reason_out) return -POSIX_EINVAL;
    capsule = native_store_active_capsule((native_store *)store);
    if (!capsule || capsule->handler.kind == NATIVE_PROCESS_HANDLER_NONE)
        return -POSIX_EINVAL;
    *reason_out = capsule->handler.wait_reason;
    return 0;
}

int native_store_resume_process_handler(native_store *store) {
    native_process_capsule *capsule;
    if (!store) return -POSIX_EINVAL;
    capsule = native_store_active_capsule(store);
    if (!capsule) return -POSIX_EINVAL;
    if (native_process_capsule_resume_handler(capsule) != 0)
        return -POSIX_EINVAL;
    capsule->handler.wait_reason = EXEC_YIELD_NONE;
    return 0;
}

static native_process *find_process(native_store *store, int pid) {
    if (!store || pid <= 0) return NULL;
    for (int i = 0; i < NATIVE_PROCESS_MAX; i++)
        if (store->processes[i].used && store->processes[i].pid == pid)
            return &store->processes[i];
    return NULL;
}

static const native_process *find_process_const(const native_store *store, int pid) {
    return find_process((native_store *)store, pid);
}

static native_process *active_process(native_store *store) {
    return find_process(store, store ? store->active_pid : 0);
}

/* Process limits use live guest tasks, unlike retained-record session budgets.
 * Scan current credentials so UID changes require no separate charge transfer.
 * Admission and publication do not yield, so simultaneous creators cannot
 * consume the same remaining slot. Exec candidates are not published tasks. */
int native_store_task_admission(native_store *store) {
    native_process *caller = active_process(store);
    if (!caller || caller->zombie || !caller->kernel) return -POSIX_EINVAL;
    const posix_kernel *kernel = caller->kernel;
    if (!kernel->real_uid || kernel->nproc_cur == UINT64_MAX) return 0;
    uint64_t count = 0;
    if (!kernel->nproc_cur) return -POSIX_EAGAIN;
    for (int i = 0; i < NATIVE_PROCESS_MAX; i++) {
        const native_process *process = &store->processes[i];
        if (!process->used || process->zombie || !process->kernel ||
            process->kernel->real_uid != kernel->real_uid) continue;
        for (const native_thread_execution *thread = &process->capsule.initial_thread;
             thread; thread = thread->next)
            if (thread->state != NATIVE_PROCESS_EXITED && ++count >= kernel->nproc_cur)
                return -POSIX_EAGAIN;
    }
    return 0;
}

void native_thread_execution_init(native_thread_execution *thread, uint64_t tid) {
    if (!thread) return;
    memset(thread, 0, sizeof(*thread));
    thread->tid = tid;
    thread->state = NATIVE_PROCESS_RUNNABLE;
    thread->cancel_enabled = 1;
}

void native_thread_execution_destroy(native_thread_execution *thread) {
    if (!thread) return;
    native_spawn_request_destroy(thread->spawn);
    thread->spawn = NULL;
    while (thread->scalar_calls) {
        native_scalar_call *next = thread->scalar_calls->next;
        free(thread->scalar_calls);
        thread->scalar_calls = next;
    }
    if (thread->continuation) {
        if (exec_continuation_destroy)
            exec_continuation_destroy(thread->continuation);
        free(thread->continuation);
    }
    if (thread->continuations) {
        for (uint32_t i = 0; i < thread->continuation_count; i++)
            if (exec_continuation_destroy)
                exec_continuation_destroy(&thread->continuations[i]);
    }
    free(thread->continuations);
    free(thread->continuation_engines);
    for (uint32_t i = 0; i < thread->module_count; i++)
        if (exec_evaluator_state_destroy)
            exec_evaluator_state_destroy(&thread->modules[i].evaluator);
    free(thread->modules);
    free(thread->tls_initializers);
    waste_resource_release(thread->resources, WASTE_RESOURCE_THREADS, 1);
    memset(thread, 0, sizeof(*thread));
}

void native_process_capsule_init(native_process_capsule *capsule) {
    if (!capsule) return;
    memset(capsule, 0, sizeof(*capsule));
    native_thread_execution_init(&capsule->initial_thread, 1);
    capsule->selected_tid = 1;
    capsule->thread_count = 1;
}

native_thread_execution *native_process_capsule_thread(
        native_process_capsule *capsule) {
    if (!capsule) return NULL;
    for (native_thread_execution *thread = &capsule->initial_thread;
         thread; thread = thread->next)
        if (!capsule->selected_tid || thread->tid == capsule->selected_tid)
            return thread;
    return NULL;
}

native_thread_execution *native_process_capsule_find_thread(
        native_process_capsule *capsule, uint64_t tid) {
    if (!capsule || !tid) return NULL;
    for (native_thread_execution *thread = &capsule->initial_thread;
         thread; thread = thread->next)
        if (thread->tid == tid) return thread;
    return NULL;
}

/* Enroll a module at an image/provider growth boundary. Allocate every slot
 * before publishing any of them, so allocation failure leaves thread states
 * and the selected evaluator graph untouched. Shared ABI aliases are checked
 * by object identity; two private C stack pointers would overlap on callbacks. */
static int register_thread_engine(
        native_process_capsule *capsule, waste_exec_engine *engine, int late) {
    if (!capsule || !engine) return -POSIX_EINVAL;
    native_thread_execution *initial = &capsule->initial_thread;
    for (uint32_t i = 0; i < initial->module_count; i++)
        if (initial->modules[i].engine == engine) return 0;
    exec_global *stack = capsule->thread_stack_global;
    exec_global *tls = NULL;
    for (uint32_t i = 0; i < engine->global_count; i++) {
        uint8_t kind = engine->abi_global_kinds[i];
        if (!kind) continue;
        exec_global *global = engine->globals[i];
        if (!global || !global->mutable_ || global->value.type != WASM_VALTYPE_I32 ||
            (kind != EXEC_ABI_GLOBAL_STACK && kind != EXEC_ABI_GLOBAL_TLS))
            return -POSIX_EINVAL;
        exec_global **slot = kind == EXEC_ABI_GLOBAL_STACK ? &stack : &tls;
        if (*slot && *slot != global) return -POSIX_ENOSYS;
        if (kind == EXEC_ABI_GLOBAL_STACK && capsule->thread_count > 1 && !*slot)
            return -POSIX_ENOSYS;
        *slot = global;
    }
    if (stack && stack == tls) return -POSIX_EINVAL;
    uint32_t count = initial->module_count;
    uint32_t alias = count;
    for (uint32_t i = 0; i < count; i++) {
        if (stack && initial->modules[i].tls_global == stack) return -POSIX_EINVAL;
        if (tls && initial->modules[i].tls_global == tls) alias = i;
    }
    /* A new module-local template needs prepared storage for every thread.
     * Aliases of an already initialized base can enroll without new storage. */
    int pending = tls && alias == count && late;
    if (tls && alias == count && capsule->thread_count > 1 && !pending) return -POSIX_ENOSYS;
    if (count == UINT32_MAX) return -POSIX_ENOMEM;
    native_thread_module *prepared[POSIX_KERNEL_THREAD_MAX] = {0};
    uint32_t n = 0;
    for (native_thread_execution *thread = initial; thread; thread = thread->next) {
        if (n == POSIX_KERNEL_THREAD_MAX || thread->module_count != count)
            goto invalid;
        prepared[n] = calloc((size_t)count + 1, sizeof(*prepared[n]));
        if (!prepared[n]) goto allocation_failure;
        if (count) memcpy(prepared[n], thread->modules,
                          (size_t)count * sizeof(*prepared[n]));
        prepared[n][count].engine = engine;
        prepared[n][count].evaluator.owner = engine;
        prepared[n][count].tls_global = tls;
        prepared[n][count].tls_pending = pending;
        if (tls)
            prepared[n][count].tls_base = thread->tid == capsule->selected_tid || alias == count ?
                (uint32_t)tls->value.i32 : thread->modules[alias].tls_base;
        n++;
    }
    if (n != capsule->thread_count) goto invalid;
    n = 0;
    for (native_thread_execution *thread = initial; thread; thread = thread->next) {
        free(thread->modules); /* State ownership moved with the slot array. */
        thread->modules = prepared[n++];
        thread->module_count = count + 1;
    }
    capsule->thread_stack_global = stack;
    return 0;
invalid:
    for (uint32_t i = 0; i < POSIX_KERNEL_THREAD_MAX; i++) free(prepared[i]);
    return -POSIX_EINVAL;
allocation_failure:
    for (uint32_t i = 0; i < POSIX_KERNEL_THREAD_MAX; i++) free(prepared[i]);
    return -POSIX_ENOMEM;
}

int native_process_capsule_register_thread_engine(native_process_capsule *capsule,
        waste_exec_engine *engine) {
    return register_thread_engine(capsule, engine, 0);
}

int native_process_capsule_register_library_engine(native_process_capsule *capsule,
        waste_exec_engine *engine) {
    return register_thread_engine(capsule, engine,
        capsule && (capsule->initial_thread.storage || capsule->thread_count > 1));
}

static int native_process_thread_graph_idle(native_process_capsule *capsule) {
    native_thread_execution *current = native_process_capsule_thread(capsule);
    if (!current || !exec_evaluator_state_exchange) return 0;
    for (uint32_t i = 0; i < current->module_count; i++) {
        waste_exec_engine *engine = current->modules[i].engine;
        if (!engine || engine->evaluator.active_call_depth ||
            (engine->evaluator.owner && engine->evaluator.owner != engine)) return 0;
    }
    return 1;
}

void native_process_capsule_discard_thread_graph(native_process_capsule *capsule) {
    if (capsule->thread_count != 1) return;
    native_thread_execution *thread = &capsule->initial_thread;
    for (uint32_t i = 0; i < thread->module_count; i++)
        if (exec_evaluator_state_destroy)
            exec_evaluator_state_destroy(&thread->modules[i].evaluator);
    free(thread->modules);
    thread->modules = NULL;
    thread->module_count = 0;
    capsule->thread_stack_global = NULL;
}

int native_process_capsule_thread_engine_busy(native_process_capsule *capsule,
        waste_exec_engine *engine) {
    if (!capsule || !engine) return 0;
    if (engine->evaluator.active_call_depth) return 1;
    for (uint32_t d = 0; d < EXEC_MAX_CALL_DEPTH; d++)
        if (engine->evaluator.yield_frames[d].valid) return 1;
    for (native_thread_execution *thread = &capsule->initial_thread;
         thread; thread = thread->next) {
        native_process_prune_scalar_calls(capsule, thread);
        for (native_scalar_call *call = thread->scalar_calls; call; call = call->next)
            if (call->caller == engine || call->target == engine) return 1;
        if (thread->state != NATIVE_PROCESS_EXITED && thread->routine_owner == engine) return 1;
        if (thread->tls_initializing)
            for (uint32_t i = 0; i < thread->tls_initializer_count; i++)
                if (thread->tls_initializers[i].engine == engine) return 1;
        for (uint32_t i = 0; i < thread->module_count; i++) {
            if (thread->modules[i].engine != engine) continue;
            const exec_evaluator_state *state = &thread->modules[i].evaluator;
            if (state->active_call_depth) return 1;
            for (uint32_t d = 0; d < EXEC_MAX_CALL_DEPTH; d++)
                if (state->yield_frames[d].valid) return 1;
        }
    }
    return 0;
}

/* Call only after rejecting live module activations, or when the whole
 * process is exiting. Inactive frames are owned by their thread, not exec_free. */
void native_process_capsule_forget_thread_engine(native_process_capsule *capsule,
        waste_exec_engine *engine) {
    if (!capsule || !engine) return;
    native_thread_storage_forget_module(capsule, engine);
    for (native_thread_execution *thread = &capsule->initial_thread;
         thread; thread = thread->next) {
        for (uint32_t i = 0; i < thread->module_count; i++) {
            if (thread->modules[i].engine != engine) continue;
            if (exec_evaluator_state_destroy)
                exec_evaluator_state_destroy(&thread->modules[i].evaluator);
            if (i + 1 < thread->module_count)
                memmove(&thread->modules[i], &thread->modules[i + 1],
                    (size_t)(thread->module_count - i - 1) * sizeof(*thread->modules));
            thread->module_count--;
            memset(&thread->modules[thread->module_count], 0, sizeof(*thread->modules));
            break;
        }
    }
    capsule->thread_stack_global = NULL;
    for (uint32_t i = 0; i < capsule->initial_thread.module_count; i++) {
        waste_exec_engine *remaining = capsule->initial_thread.modules[i].engine;
        for (uint32_t j = 0; j < remaining->global_count; j++) {
            if (remaining->abi_global_kinds[j] == EXEC_ABI_GLOBAL_STACK)
                capsule->thread_stack_global = remaining->globals[j];
        }
    }
}

int native_store_attach_thread_resources(native_store *store) {
    if (!store) return -POSIX_EINVAL;
    waste_resource_budget *resources = store->execution_control.resources;
    if (!resources) return 0;
    uint64_t count = 0;
    for (int i = 0; i < NATIVE_PROCESS_MAX; i++) {
        native_process *process = &store->processes[i];
        if (!process->used) continue;
        for (native_thread_execution *thread = &process->capsule.initial_thread;
             thread; thread = thread->next) {
            if (thread->resources && thread->resources != resources) return -POSIX_EINVAL;
            if (!thread->resources) count++;
        }
    }
    if (!waste_resource_reserve(resources, WASTE_RESOURCE_THREADS, count)) return -POSIX_EAGAIN;
    for (int i = 0; i < NATIVE_PROCESS_MAX; i++) {
        native_process *process = &store->processes[i];
        if (!process->used) continue;
        for (native_thread_execution *thread = &process->capsule.initial_thread;
             thread; thread = thread->next)
            thread->resources = resources;
    }
    return 0;
}

static exec_global *native_thread_binding_global(const native_process_capsule *capsule,
        const waste_exec_engine *engine) {
    const native_thread_execution *initial = &capsule->initial_thread;
    for (uint32_t i = 0; i < initial->module_count; i++)
        if (initial->modules[i].engine == engine) return initial->modules[i].tls_global;
    return NULL;
}

int native_store_enroll_thread_graph(native_store *store) {
    native_process *process = active_process(store);
    if (!process || !process->capsule.engine) return -POSIX_EINVAL;
    native_process_capsule *capsule = &process->capsule;
    int status = native_process_capsule_register_thread_engine(capsule, capsule->engine);
    if (status) return status;
    for (int pass = 0; pass < 2; pass++) {
        int total = pass ? native_store_registry(store)->orphan_count : native_store_registry(store)->module_count;
        for (int i = 0; i < total; i++) {
            if (!pass && native_store_registry(store)->modules[i].owner_pid &&
                native_store_registry(store)->modules[i].owner_pid != process->pid) continue;
            waste_exec_engine *engine = native_store_process_engine(store,
                pass ? native_store_registry(store)->orphan_engines[i] : native_store_registry(store)->modules[i].engine);
            if (!engine) continue;
            status = native_process_capsule_register_thread_engine(capsule, engine);
            if (status) return status;
        }
    }
    for (uint32_t i = 0; i < capsule->linked_engine_count; i++) {
        if (!capsule->linked_engines[i]) continue;
        status = native_process_capsule_register_thread_engine(capsule, capsule->linked_engines[i]);
        if (status) return status;
    }
    return 0;
}

static int native_store_create_thread_context(native_store *store, uint32_t function,
        const wasm_value *args, int count, uint32_t stack_pointer,
        uint32_t tls_base, const native_thread_tls_binding *tls,
        uint32_t tls_count, int explicit_tls, uint64_t *tid_out) {
    native_process *process = active_process(store);
    if (!process || process->zombie || !process->kernel || !tid_out || count < 0 ||
        count > WAST_MAX_ARGS || (count && !args) || (tls_count && !tls))
        return -POSIX_EINVAL;
    native_process_capsule *capsule = &process->capsule;
    if (!capsule->engine || (uint64_t)function >=
            (uint64_t)capsule->engine->import_func_count + capsule->engine->func_count ||
        capsule->handler.kind != NATIVE_PROCESS_HANDLER_NONE ||
        capsule->pending_transition != NATIVE_PROCESS_TRANSITION_NONE)
        return -POSIX_EINVAL;
    uint32_t type_index = function < capsule->engine->import_func_count ?
        capsule->engine->function_imports[function].type_index :
        capsule->engine->funcs[function - capsule->engine->import_func_count].type_index;
    if (type_index >= capsule->engine->type_count) return -POSIX_EINVAL;
    const exec_func_type *type = &capsule->engine->types[type_index];
    if (type->param_count != count || type->result_count > 1) return -POSIX_EINVAL;
    for (int i = 0; i < count; i++)
        if (args[i].type != type->params[i]) return -POSIX_EINVAL;
    if (capsule->thread_count >= POSIX_KERNEL_THREAD_MAX) return -POSIX_EAGAIN;
    native_thread_execution *current = native_process_capsule_thread(capsule);
    if (!current || current->state == NATIVE_PROCESS_EXITED || current->exit_pending)
        return -POSIX_EINVAL;
    if (current->mutation_depth) return -POSIX_EBUSY;
    if (!exec_evaluator_state_exchange) return -POSIX_ENOSYS;
    int status = native_store_task_admission(store);
    if (status) return status;
    status = native_store_attach_thread_resources(store);
    if (status) return status;
    waste_resource_budget *resources = store->execution_control.resources;
    if (!waste_resource_reserve(resources, WASTE_RESOURCE_THREADS, 1)) return -POSIX_EAGAIN;
    int discard_graph = capsule->thread_count == 1 && !capsule->initial_thread.module_count;
    status = native_store_enroll_thread_graph(store);
    if (status) goto failed;
    if (capsule->thread_stack_global && (!stack_pointer || stack_pointer % 16)) {
        status = -POSIX_EINVAL;
        goto failed;
    }
    uint32_t modules = capsule->initial_thread.module_count;
    if (tls_count > modules) { status = -POSIX_EINVAL; goto failed; }
    exec_global *legacy_tls = NULL;
    uint32_t distinct = 0;
    for (uint32_t i = 0; i < modules; i++) {
        exec_global *global = capsule->initial_thread.modules[i].tls_global;
        if (!global) continue;
        if (!explicit_tls && legacy_tls && legacy_tls != global) {
            status = -POSIX_ENOSYS;
            goto failed;
        }
        legacy_tls = global;
        int prior = 0;
        for (uint32_t j = 0; j < i; j++)
            if (capsule->initial_thread.modules[j].tls_global == global) prior = 1;
        if (prior) continue;
        distinct++;
    }
    if (explicit_tls && distinct != tls_count) { status = -POSIX_EINVAL; goto failed; }
    for (uint32_t i = 0; i < tls_count; i++) {
        exec_global *global = native_thread_binding_global(capsule, tls[i].engine);
        if (!global) { status = -POSIX_EINVAL; goto failed; }
        for (uint32_t j = 0; j < i; j++)
            if (native_thread_binding_global(capsule, tls[j].engine) == global) {
                status = -POSIX_EINVAL;
                goto failed;
            }
    }
    native_thread_execution *thread = calloc(1, sizeof(*thread));
    if (!thread) { status = -POSIX_ENOMEM; goto failed; }
    native_thread_execution_init(thread, 0);
    thread->modules = calloc(modules, sizeof(*thread->modules));
    if (!thread->modules) { free(thread); status = -POSIX_ENOMEM; goto failed; }
    thread->module_count = modules;
    for (uint32_t i = 0; i < modules; i++) {
        thread->modules[i].engine = capsule->initial_thread.modules[i].engine;
        thread->modules[i].evaluator.owner = thread->modules[i].engine;
        exec_global *global = capsule->initial_thread.modules[i].tls_global;
        thread->modules[i].tls_global = global;
        if (!global) continue;
        thread->modules[i].tls_base = tls_base;
    }
    for (uint32_t i = 0; i < tls_count; i++) {
        exec_global *global = native_thread_binding_global(capsule, tls[i].engine);
        for (uint32_t j = 0; j < modules; j++)
            if (thread->modules[j].tls_global == global) thread->modules[j].tls_base = tls[i].base;
    }
    status = posix_kernel_thread_create(process->kernel, &thread->tid);
    if (status) {
        native_thread_execution_destroy(thread);
        free(thread);
        goto failed;
    }
    thread->root_func_idx = function;
    thread->resources = resources;
    thread->root_arg_count = count;
    if (count) memcpy(thread->root_args, args, (size_t)count * sizeof(*args));
    thread->stack_pointer = stack_pointer;
    thread->next = capsule->initial_thread.next;
    capsule->initial_thread.next = thread;
    capsule->thread_count++;
    *tid_out = thread->tid;
    return 0;
failed:
    if (discard_graph) native_process_capsule_discard_thread_graph(capsule);
    waste_resource_release(resources, WASTE_RESOURCE_THREADS, 1);
    return status;
}

int native_store_create_thread(native_store *store, uint32_t function,
        const wasm_value *args, int count, uint32_t stack_pointer,
        uint32_t tls_base, uint64_t *tid_out) {
    return native_store_create_thread_context(store, function, args, count,
        stack_pointer, tls_base, NULL, 0, 0, tid_out);
}

int native_store_create_thread_with_tls(native_store *store, uint32_t function,
        const wasm_value *args, int count, uint32_t stack_pointer,
        const native_thread_tls_binding *tls, uint32_t tls_count, uint64_t *tid_out) {
    return native_store_create_thread_context(store, function, args, count,
        stack_pointer, 0, tls, tls_count, 1, tid_out);
}

int native_store_mutation_active(void *opaque) {
    native_process_capsule *capsule = native_store_active_capsule(opaque);
    native_thread_execution *thread = native_process_capsule_thread(capsule);
    return thread && thread->mutation_depth;
}

int native_store_select_thread(native_store *store, uint64_t tid) {
    native_process *process = active_process(store);
    if (!process || process->zombie || !process->kernel || !tid) return -POSIX_EINVAL;
    native_process_capsule *capsule = &process->capsule;
    native_thread_execution *current = native_process_capsule_thread(capsule);
    native_thread_execution *target = &capsule->initial_thread;
    while (target && target->tid != tid) target = target->next;
    if (!current || !target) return -POSIX_ESRCH;
    if (!native_process_thread_graph_idle(capsule)) return -POSIX_EBUSY;
    if (target->state == NATIVE_PROCESS_EXITED) return -POSIX_ESRCH;
    if (current == target) return 0;
    if (current->mutation_depth) return -POSIX_EBUSY;
    if (current->module_count != target->module_count) return -POSIX_EINVAL;
    for (uint32_t i = 0; i < target->module_count; i++) {
        native_thread_module *slot = &target->modules[i];
        if (slot->engine != current->modules[i].engine ||
            slot->tls_global != current->modules[i].tls_global ||
            slot->evaluator.active_call_depth ||
            (slot->evaluator.owner && slot->evaluator.owner != slot->engine))
            return -POSIX_EINVAL;
    }
    int status = posix_kernel_thread_select(process->kernel, tid);
    if (status) return status;
    if (capsule->thread_stack_global)
        current->stack_pointer = (uint32_t)capsule->thread_stack_global->value.i32;
    /* Capture every alias before restoring any target value. TLS bases are
     * module-local; ordinary mutable globals keep their process identity. */
    for (uint32_t i = 0; i < current->module_count; i++)
        if (current->modules[i].tls_global)
            current->modules[i].tls_base = (uint32_t)current->modules[i].tls_global->value.i32;
    for (uint32_t i = 0; i < current->module_count; i++) {
        waste_exec_engine *engine = current->modules[i].engine;
        /* Preflight above makes both exchanges infallible. Empty active slots
         * are kept as reusable transfer storage; switching never allocates. */
        exec_error ignored = {0};
        (void)exec_evaluator_state_exchange(engine, &current->modules[i].evaluator, &ignored);
        (void)exec_evaluator_state_exchange(engine, &target->modules[i].evaluator, &ignored);
    }
    if (capsule->thread_stack_global)
        capsule->thread_stack_global->value.i32 = (int32_t)target->stack_pointer;
    for (uint32_t i = 0; i < target->module_count; i++)
        if (target->modules[i].tls_global)
            target->modules[i].tls_global->value.i32 = (int32_t)target->modules[i].tls_base;
    capsule->selected_tid = tid;
    if (capsule->engine && capsule->engine->execution_control)
        capsule->engine->execution_control->fast_stack_bounds_valid = 0;
    return 0;
}

int native_store_remove_thread(native_store *store, uint64_t tid) {
    if (native_store_mutation_active(store)) return -POSIX_EBUSY;
    native_process *process = active_process(store);
    if (!process || !process->kernel || !tid) return -POSIX_EINVAL;
    native_process_capsule *capsule = &process->capsule;
    native_thread_execution **link = &capsule->initial_thread.next;
    if (tid == capsule->initial_thread.tid || tid == capsule->selected_tid)
        return -POSIX_EBUSY;
    while (*link && (*link)->tid != tid) link = &(*link)->next;
    if (!*link) return -POSIX_ESRCH;
    if ((*link)->joiner_tid && (*link)->joiner_tid != capsule->selected_tid)
        return -POSIX_EBUSY;
    int status = posix_kernel_thread_remove(process->kernel, tid);
    if (status) return status;
    native_store_retire_library_transactions(store, capsule, tid, 0);
    native_thread_execution *removed = *link;
    native_thread_execution *target = native_process_capsule_find_thread(
        capsule, removed->join_target);
    if (target && target->joiner_tid == removed->tid) target->joiner_tid = 0;
    *link = removed->next;
    native_store_cancel_thread_creation(store, removed);
    native_thread_storage *storage = removed->storage;
    native_thread_execution_destroy(removed);
    native_thread_storage_reap_tid(capsule, tid);
    native_thread_storage_reap(capsule, storage);
    free(removed);
    capsule->thread_count--;
    if (capsule->thread_count == 1) native_process_capsule_discard_thread_graph(capsule);
    native_process_sync_memory_access_flags(capsule);
    return 0;
}

static void native_process_cancel_thread_join(native_process_capsule *capsule,
        native_thread_execution *thread) {
    if (!thread) return;
    native_thread_execution *target = native_process_capsule_find_thread(
        capsule, thread->join_target);
    if (target && target->joiner_tid == thread->tid) target->joiner_tid = 0;
    thread->join_target = 0;
    if (thread->wait_reason == EXEC_YIELD_THREAD_JOIN)
        thread->wait_reason = EXEC_YIELD_NONE;
}

void native_store_cancel_thread_join(native_store *store) {
    native_process_capsule *capsule = native_store_active_capsule(store);
    native_process_cancel_thread_join(capsule, native_process_capsule_thread(capsule));
}

int native_store_join_thread(native_store *store, uint64_t tid, wasm_value *result) {
    if (native_store_mutation_active(store)) return -POSIX_EBUSY;
    native_process *process = active_process(store);
    if (!process || process->zombie || !process->kernel) return -POSIX_ESRCH;
    native_process_capsule *capsule = &process->capsule;
    native_thread_execution *thread = native_process_capsule_thread(capsule);
    native_thread_execution *target = native_process_capsule_find_thread(capsule, tid);
    if (!thread || !target || target->joined) return -POSIX_ESRCH;
    if (target->tls_initializing) return -POSIX_ESRCH;
    if (thread == target) return -POSIX_EDEADLK;
    if (thread->state == NATIVE_PROCESS_EXITED || target->detached ||
        (target->joiner_tid && target->joiner_tid != thread->tid)) return -POSIX_EINVAL;
    if ((thread->join_target && thread->join_target != tid) ||
        posix_kernel_wait_active(process->kernel)) return -POSIX_EBUSY;
    native_thread_execution *edge = target;
    for (uint32_t i = 0; edge && edge->join_target; i++) {
        if (edge->join_target == thread->tid || i == POSIX_KERNEL_THREAD_MAX)
            return -POSIX_EDEADLK;
        edge = native_process_capsule_find_thread(capsule, edge->join_target);
    }
    if (target->state != NATIVE_PROCESS_EXITED) {
        target->joiner_tid = thread->tid;
        thread->join_target = tid;
        return -POSIX_EAGAIN;
    }
    wasm_value value = target->return_value;
    native_process_cancel_thread_join(capsule, thread);
    target->joiner_tid = 0;
    int status = 0;
    if (target == &capsule->initial_thread) {
        target->joined = 1;
        native_thread_storage *storage = target->storage;
        native_thread_storage_reap_tid(capsule, target->tid);
        target->storage = NULL;
        native_thread_storage_reap(capsule, storage);
    }
    else status = native_store_remove_thread(store, tid);
    if (status) return status;
    if (result) *result = value;
    return 0;
}

int native_store_detach_thread(native_store *store, uint64_t tid) {
    if (native_store_mutation_active(store)) return -POSIX_EBUSY;
    native_process *process = active_process(store);
    if (!process || process->zombie) return -POSIX_ESRCH;
    native_process_capsule *capsule = &process->capsule;
    native_thread_execution *target = native_process_capsule_find_thread(capsule, tid);
    if (!target || target->joined || target->tls_initializing) return -POSIX_ESRCH;
    if (target->detached || target->joiner_tid) return -POSIX_EINVAL;
    target->detached = 1;
    if (target->state == NATIVE_PROCESS_EXITED) {
        if (target == &capsule->initial_thread) target->joined = 1;
        else if (target->tid != capsule->selected_tid)
            return native_store_remove_thread(store, tid);
    }
    return 0;
}

int native_store_request_thread_exit(native_store *store, const wasm_value *result) {
    if (native_store_mutation_active(store)) return -POSIX_EBUSY;
    native_process *process = active_process(store);
    native_thread_execution *thread = process ?
        native_process_capsule_thread(&process->capsule) : NULL;
    if (!thread || process->zombie || thread->state == NATIVE_PROCESS_EXITED)
        return -POSIX_ESRCH;
    if (thread->exit_pending || thread->finalizing) return -POSIX_EBUSY;
    thread->return_value = result ? *result : (wasm_value){.type = WASM_VALTYPE_I32};
    thread->exit_pending = 1;
    thread->cancel_enabled = 0;
    return 0;
}

/* A sole thread need not have enrolled scheduler slots yet. Its provider can
 * nevertheless hold the abandoned exit call, so include the whole selected
 * process graph when checking/clearing that uncached invocation. */
static int native_process_finalization_graph(native_store *store, int clear) {
    native_process_capsule *capsule = native_store_active_capsule(store);
    native_module_registry *registry = native_store_registry(store);
    for (int pass = 0; pass < 4; pass++) {
        uint32_t count = pass == 0 ? 1 : pass == 1 ? capsule->linked_engine_count :
            (uint32_t)(pass == 2 ? registry->module_count : registry->orphan_count);
        for (uint32_t i = 0; i < count; i++) {
            if (pass == 2 && registry->modules[i].owner_pid &&
                registry->modules[i].owner_pid != store->active_pid) continue;
            waste_exec_engine *engine = native_store_process_engine(store,
                pass == 0 ? capsule->engine : pass == 1 ? capsule->linked_engines[i] :
                pass == 2 ? registry->modules[i].engine : registry->orphan_engines[i]);
            if (!engine) continue;
            if (engine->evaluator.active_call_depth ||
                (engine->evaluator.owner && engine->evaluator.owner != engine)) return -POSIX_EBUSY;
            if (clear && exec_evaluator_state_destroy) {
                exec_evaluator_state_destroy(&engine->evaluator);
                engine->evaluator.owner = engine;
            }
        }
    }
    return 0;
}

int native_store_begin_thread_finalization(native_store *store, const wasm_value *result) {
    native_process *process = active_process(store);
    if (!process || process->zombie || !process->kernel) return -POSIX_ESRCH;
    native_process_capsule *capsule = &process->capsule;
    native_thread_execution *thread = native_process_capsule_thread(capsule);
    if (!thread || thread->state == NATIVE_PROCESS_EXITED) return -POSIX_ESRCH;
    if (thread->mutation_depth || thread->finalizing ||
        !native_process_thread_graph_idle(capsule) ||
        (capsule->engine && capsule->engine->evaluator.active_call_depth)) return -POSIX_EBUSY;
    if (!thread->module_count && native_process_finalization_graph(store, 0)) return -POSIX_EBUSY;
    uint32_t dispatcher_stack = thread->stack_pointer;
    if (capsule->thread_stack_global) {
        dispatcher_stack = (uint32_t)capsule->thread_stack_global->value.i32;
        if (thread->storage) {
            if (capsule->thread_finalizer_version == 2) {
                if (dispatcher_stack < thread->storage->stack_low ||
                    dispatcher_stack > thread->storage->stack_high || (dispatcher_stack & 15u))
                    return -POSIX_EINVAL;
            } else dispatcher_stack = thread->storage->stack_high;
        }
    }
    native_process_discard_scalar_calls(capsule, thread);
    native_store_cancel_thread_creation(store, thread);
    native_process_cancel_thread_join(capsule, thread);
    posix_kernel_cancel_wait(process->kernel);
    thread->return_value = result ? *result : (wasm_value){.type = WASM_VALTYPE_I32};
    /* An explicit exit leaves suspended caller frames. Abandon them only
     * after ordinary C returns; the dispatcher starts with a fresh evaluator
     * while retaining this thread's storage and compiler TLS context. */
    for (uint32_t i = 0; i < thread->module_count; i++) {
        waste_exec_engine *engine = thread->modules[i].engine;
        if (exec_evaluator_state_destroy) exec_evaluator_state_destroy(&engine->evaluator);
        engine->evaluator.owner = engine;
    }
    if (!thread->module_count) (void)native_process_finalization_graph(store, 1);
    if (capsule->thread_stack_global) {
        /* V2 starts below the suspended routine's live C stack data. Evaluator
         * frames are discarded, but cleanup arguments above this SP survive. */
        thread->stack_pointer = dispatcher_stack;
        capsule->thread_stack_global->value.i32 = (int32_t)dispatcher_stack;
    }
    thread->finalization_reason = thread->exit_pending ? 1 : 0;
    thread->exit_pending = 0;
    thread->cancel_pending = 0;
    thread->cancel_waiting = 0;
    thread->cancel_enabled = 0;
    thread->wait_reason = EXEC_YIELD_NONE;
    thread->state = NATIVE_PROCESS_RUNNABLE;
    thread->atomic_state = NATIVE_ATOMIC_IDLE;
    thread->atomic_memory = NULL;
    thread->finalizing = 1;
    return 0;
}

int native_store_finish_thread(native_store *store, const wasm_value *result) {
    native_process *process = active_process(store);
    if (!process || process->zombie || !process->kernel) return -POSIX_ESRCH;
    native_process_capsule *capsule = &process->capsule;
    native_thread_execution *thread = native_process_capsule_thread(capsule);
    if (!thread || thread->state == NATIVE_PROCESS_EXITED) return -POSIX_ESRCH;
    if (thread->mutation_depth || thread->once_depth) return -POSIX_EBUSY;
    if (!native_process_thread_graph_idle(capsule) ||
        (capsule->engine && capsule->engine->evaluator.active_call_depth))
        return -POSIX_EBUSY;
    int canceled = thread->cancellation_exit_pending;
    if (canceled)
        native_store_retire_library_transactions(store, capsule, thread->tid, 1);
    native_process_discard_scalar_calls(capsule, thread);
    native_store_cancel_thread_creation(store, thread);
    thread->return_value = result ? *result : (wasm_value){.type = WASM_VALTYPE_I32};
    native_process_cancel_thread_join(capsule, thread);
    posix_kernel_cancel_wait(process->kernel);
    for (uint32_t i = 0; i < thread->module_count; i++) {
        waste_exec_engine *engine = thread->modules[i].engine;
        if (exec_evaluator_state_destroy) exec_evaluator_state_destroy(&engine->evaluator);
        engine->evaluator.owner = engine;
    }
    thread->state = NATIVE_PROCESS_EXITED;
    thread->wait_reason = EXEC_YIELD_NONE;
    thread->exit_pending = 0;
    thread->finalizing = 0;
    thread->finalization_reason = 0;
    thread->cancellation_exit_pending = 0;
    thread->cancel_pending = 0;
    thread->cancel_waiting = 0;
    thread->once_wait_kind = NATIVE_ONCE_WAIT_NONE;
    thread->atomic_state = NATIVE_ATOMIC_IDLE;
    thread->atomic_memory = NULL;
    if (thread == &capsule->initial_thread && thread->detached) thread->joined = 1;
    if (canceled) native_store_reap_interrupted_unloads(store);
    int remaining = 0;
    for (native_thread_execution *peer = &capsule->initial_thread; peer; peer = peer->next)
        if (peer->state != NATIVE_PROCESS_EXITED) remaining++;
    return remaining;
}

void native_store_reap_detached_threads(native_store *store) {
    native_process_capsule *capsule = native_store_active_capsule(store);
    if (!capsule) return;
    native_thread_execution *thread = capsule->initial_thread.next;
    while (thread) {
        native_thread_execution *next = thread->next;
        if (thread->detached && thread->state == NATIVE_PROCESS_EXITED &&
            thread->tid != capsule->selected_tid)
            (void)native_store_remove_thread(store, thread->tid);
        thread = next;
    }
}

void native_process_discard_scalar_calls(native_process_capsule *capsule, native_thread_execution *thread) {
    native_scalar_call **cursor = &thread->scalar_calls;
    while (*cursor) {
        native_scalar_call *call = *cursor;
        if (call->entered) { call->abandoned = 1; cursor = &call->next; continue; }
        *cursor = call->next;
        if (capsule->scalar_call_count) capsule->scalar_call_count--;
        native_process_recycle_scalar_call(capsule, thread, call);
    }
}

void native_process_recycle_scalar_call(native_process_capsule *capsule, native_thread_execution *thread,
        native_scalar_call *call) {
    if (thread->state == NATIVE_PROCESS_EXITED) {
        free(call);
        if (capsule->scalar_call_storage) capsule->scalar_call_storage--;
    } else {
        memset(call, 0, offsetof(native_scalar_call, arguments));
        call->next = capsule->scalar_spares;
        capsule->scalar_spares = call;
    }
}

static void native_process_free_scalar_spares(native_process_capsule *capsule) {
    while (capsule->scalar_spares) {
        native_scalar_call *next = capsule->scalar_spares->next;
        free(capsule->scalar_spares);
        capsule->scalar_spares = next;
        if (capsule->scalar_call_storage) capsule->scalar_call_storage--;
    }
}

void native_process_prune_scalar_calls(native_process_capsule *capsule, native_thread_execution *thread) {
    native_scalar_call **cursor = &thread->scalar_calls;
    while (*cursor) {
        native_scalar_call *call = *cursor;
        const exec_evaluator_state *state = NULL;
        if (thread->tid == capsule->selected_tid) state = &call->caller->evaluator;
        else for (uint32_t i = 0; i < thread->module_count; i++)
            if (thread->modules[i].engine == call->caller) { state = &thread->modules[i].evaluator; break; }
        if (!call->entered && state && state->host_call_tokens[call->depth] != call->token) {
            *cursor = call->next;
            if (capsule->scalar_call_count) capsule->scalar_call_count--;
            native_process_recycle_scalar_call(capsule, thread, call);
        } else cursor = &call->next;
    }
}

int native_process_once_fork_waiters(const native_process_capsule *capsule) {
    if (!capsule) return 0;
    for (const native_thread_execution *thread = &capsule->initial_thread;
         thread; thread = thread->next)
        if (thread->state != NATIVE_PROCESS_EXITED && thread->once_wait_kind == NATIVE_ONCE_WAIT_FORK)
            return 1;
    return 0;
}

void native_process_capsule_stop_threads(native_process_capsule *capsule) {
    if (!capsule) return;
    capsule->once_active = 0;
    for (native_thread_execution *thread = &capsule->initial_thread;
         thread; thread = thread->next) {
        native_process_discard_scalar_calls(capsule, thread);
        thread->state = NATIVE_PROCESS_EXITED;
        thread->wait_reason = EXEC_YIELD_NONE;
        thread->join_target = thread->joiner_tid = 0;
        thread->exit_pending = 0;
        thread->finalizing = 0;
        thread->finalization_reason = 0;
        thread->mutation_depth = 0;
        thread->once_depth = 0;
        thread->once_wait_kind = NATIVE_ONCE_WAIT_NONE;
        thread->atomic_state = NATIVE_ATOMIC_IDLE;
        thread->atomic_memory = NULL;
    }
    native_process_free_scalar_spares(capsule);
}

static waste_exec_engine *native_process_capsule_resolve_engine(
        const native_process_capsule *capsule, waste_exec_engine *engine) {
    if (!capsule || !engine) return engine;
    if (capsule->engine_source == engine) return capsule->engine;
    for (uint32_t i = 0; i < capsule->linked_engine_count; i++)
        if (capsule->linked_engine_sources[i] == engine)
            return capsule->linked_engines[i];
    return engine;
}

waste_exec_engine *native_store_process_engine(native_store *store,
                                                waste_exec_engine *engine) {
    native_process *process = active_process(store);
    return native_process_capsule_resolve_engine(
        process ? &process->capsule : NULL, engine);
}

void native_process_capsule_clear_regions(native_process_capsule *capsule) {
    if (!capsule) return;
    free(capsule->regions);
    capsule->regions = NULL;
    capsule->region_count = 0;
    capsule->region_capacity = 0;
}

int native_process_capsule_region_is_reserved(
        const native_process_capsule *capsule, uint64_t first_page,
        uint64_t page_count, native_process_region_kind *kind_out) {
    uint64_t end;
    if (kind_out) *kind_out = 0;
    if (!capsule || !page_count || first_page > UINT64_MAX - page_count)
        return 0;
    end = first_page + page_count;
    for (uint32_t i = 0; i < capsule->region_count; i++) {
        const native_process_region *region = &capsule->regions[i];
        uint64_t region_end = region->first_page + region->page_count;
        if (first_page < region_end && region->first_page < end) {
            if (kind_out) *kind_out = region->kind;
            return 1;
        }
    }
    return 0;
}

int native_process_capsule_reserve_region(
        native_process_capsule *capsule, uint64_t first_page,
        uint64_t page_count, native_process_region_kind kind) {
    native_process_region *regions;
    uint32_t capacity;
    if (!capsule || !page_count || !kind ||
        first_page > UINT64_MAX - page_count ||
        native_process_capsule_region_is_reserved(
            capsule, first_page, page_count, NULL))
        return -POSIX_EINVAL;
    if (capsule->region_count == capsule->region_capacity) {
        capacity = capsule->region_capacity ? capsule->region_capacity * 2 : 8;
        if (capacity < capsule->region_count) return -POSIX_ENOMEM;
        regions = realloc(capsule->regions,
                          (size_t)capacity * sizeof(*regions));
        if (!regions) return -POSIX_ENOMEM;
        capsule->regions = regions;
        capsule->region_capacity = capacity;
    }
    capsule->regions[capsule->region_count++] = (native_process_region){
        first_page, page_count, kind};
    return 0;
}

int native_process_capsule_allocate_region(
        native_process_capsule *capsule, uint64_t page_count,
        native_process_region_kind kind, int top_down, uint64_t *first_page_out) {
    uint64_t limit;
    if (!capsule || !page_count || !kind || !first_page_out)
        return -POSIX_EINVAL;
    limit = capsule->virtual_page_limit;
    if (!limit) limit = EXEC_MEM32_MAX_PAGES;
    if (page_count > limit) return -POSIX_ENOMEM;
    if (top_down) {
        uint64_t candidate = limit - page_count;
        for (;;) {
            if (!native_process_capsule_region_is_reserved(
                    capsule, candidate, page_count, NULL)) {
                int result = native_process_capsule_reserve_region(
                    capsule, candidate, page_count, kind);
                if (result == 0) *first_page_out = candidate;
                return result;
            }
            if (candidate == 0) break;
            candidate--;
        }
    } else {
        for (uint64_t candidate = 0;
             candidate <= limit - page_count; candidate++) {
            if (!native_process_capsule_region_is_reserved(
                    capsule, candidate, page_count, NULL)) {
                int result = native_process_capsule_reserve_region(
                    capsule, candidate, page_count, kind);
                if (result == 0) *first_page_out = candidate;
                return result;
            }
        }
    }
    return -POSIX_ENOMEM;
}

int native_process_capsule_select_entry(native_process_capsule *capsule,
                                         waste_exec_engine *engine,
                                         uint32_t func_idx,
                                         const wasm_value *args,
                                         int arg_count) {
    if (!capsule || !engine || arg_count < 0 || arg_count > WAST_MAX_ARGS ||
        (arg_count > 0 && !args) ||
        capsule->handler.kind != NATIVE_PROCESS_HANDLER_NONE ||
        (uint64_t)func_idx >= (uint64_t)engine->import_func_count +
            (uint64_t)engine->func_count)
        return -POSIX_EINVAL;
    capsule->engine = engine;
    if (!capsule->engine_source) capsule->engine_source = engine;
    (void)native_process_capsule_bind_memory(capsule);
    native_process_capsule_thread(capsule)->root_func_idx = func_idx;
    native_process_capsule_thread(capsule)->root_arg_count = arg_count;
    memset(native_process_capsule_thread(capsule)->root_args, 0, sizeof(native_process_capsule_thread(capsule)->root_args));
    if (arg_count)
        memcpy(native_process_capsule_thread(capsule)->root_args, args,
               (size_t)arg_count * sizeof(native_process_capsule_thread(capsule)->root_args[0]));
    native_process_capsule_thread(capsule)->state = NATIVE_PROCESS_RUNNABLE;
    return 0;
}

int native_store_check_kernel_memory_limits(const posix_kernel *kernel,
                                            const exec_memory *memory,
                                            uint64_t guard_pages,
                                            uint64_t new_linear_pages,
                                            uint64_t added_virtual_pages,
                                            uint64_t added_resident_pages) {
    if (!kernel || !memory) return 0;
    if (new_linear_pages && kernel->data_cur != UINT64_MAX) {
        if (new_linear_pages > kernel->data_cur / EXEC_PAGE_SIZE)
            return -POSIX_ENOMEM;
    }
    if (added_virtual_pages && kernel->as_cur != UINT64_MAX) {
        uint64_t limit = kernel->as_cur / EXEC_PAGE_SIZE;
        uint64_t used = exec_memory_mapped_page_count(memory);
        if (used > UINT64_MAX - guard_pages) return -POSIX_ENOMEM;
        used += guard_pages;
        if (used > limit || added_virtual_pages > limit - used)
            return -POSIX_ENOMEM;
    }
    if (added_resident_pages && kernel->rss_cur != UINT64_MAX) {
        uint64_t limit = kernel->rss_cur / EXEC_PAGE_SIZE;
        uint64_t used = exec_memory_resident_page_count(memory);
        if (used > limit || added_resident_pages > limit - used)
            return -POSIX_ENOMEM;
    }
    return 0;
}

static uint64_t native_process_capsule_guard_pages(
        const native_process_capsule *capsule) {
    uint64_t total = 0;
    if (!capsule) return 0;
    for (uint32_t i = 0; i < capsule->region_count; i++)
        if (capsule->regions[i].kind == NATIVE_PROCESS_REGION_GUARD)
            total += capsule->regions[i].page_count;
    for (const native_thread_storage *storage = capsule->thread_storage;
         storage; storage = storage->next)
        total += storage->guard_pages;
    return total;
}

static int native_process_check_memory_limit(const exec_memory *memory,
                                             uint64_t new_linear_pages,
                                             uint64_t added_virtual_pages,
                                             uint64_t added_resident_pages,
                                             void *context) {
    const native_process_capsule *capsule =
        (const native_process_capsule *)context;
    const posix_kernel *kernel = capsule ? capsule->kernel : NULL;
    if (!kernel) return 0;
    uint64_t guard_pages = (added_virtual_pages && kernel->as_cur != UINT64_MAX) ?
        native_process_capsule_guard_pages(capsule) : 0;
    return native_store_check_kernel_memory_limits(
        kernel, memory, guard_pages, new_linear_pages,
        added_virtual_pages, added_resident_pages);
}

static int native_process_bind_engine_memory(
        native_process_capsule *capsule, waste_exec_engine *engine) {
    if (!capsule || !engine)
        return -POSIX_EINVAL;
    if (!engine->memory) return 0;
    /* Only mutate memories the engine actually owns.  Modules that import
     * a shared memory (spectest.memory in the core test suite, env.memory
     * from waste-runtime for executables) must not acquire process-virtual
     * semantics on that memory — doing so leaks state across every other
     * importer and breaks spec limit-matching assertions. */
    int owns_primary = 0;
    for (uint32_t i = 0; i < engine->memory_count; i++) {
        if (engine->memories[i] == engine->memory) {
            owns_primary = engine->owns_memories[i];
            break;
        }
    }
    if (!owns_primary) return 0;
    engine->memory->access_check =
        native_process_validate_memory_access;
    engine->memory->access_check_context = capsule;
    engine->memory->limit_check =
        native_process_check_memory_limit;
    engine->memory->limit_check_context = capsule;
    engine->memory->virtual_max_pages = engine->memory->is_64 ?
        EXEC_MEM64_MAX_PAGES : EXEC_MEM32_MAX_PAGES;
    engine->memory->process_virtual_memory = 1;
    native_process_sync_memory_access_flags(capsule);
    return 0;
}

int native_process_capsule_bind_memory(native_process_capsule *capsule) {
    if (!capsule) return -POSIX_EINVAL;
    return native_process_bind_engine_memory(capsule, capsule->engine);
}

exec_status native_process_prepare_runtime_stack(
        native_process_capsule *capsule, exec_error *error) {
    waste_exec_engine *engine = capsule ? capsule->engine : NULL;
    exec_memory *memory = engine ? engine->memory : NULL;
    if (!capsule || !engine || !memory || !engine->global_count ||
        !engine->globals[0])
        return exec_fail(error, EXEC_ERROR_TRAP,
                         "runtime stack requires process resources");
    uint64_t limit = memory->is_64 ? EXEC_MEM64_MAX_PAGES : EXEC_MEM32_MAX_PAGES;
    if (limit <= 17 || memory->linear_pages > limit - 17)
        return exec_fail(error, EXEC_ERROR_TRAP,
                         "runtime memory collides with stack");
    uint64_t stack_first = limit - 17;
    capsule->virtual_page_limit = limit;
    if (native_process_capsule_reserve_region(capsule, stack_first, 1,
            NATIVE_PROCESS_REGION_GUARD) ||
        native_process_capsule_reserve_region(capsule, stack_first + 1, 16,
            NATIVE_PROCESS_REGION_STACK))
        return exec_fail(error, EXEC_ERROR_TRAP,
                         "cannot reserve runtime stack region");
    if (exec_memory_reserve_virtual_pages(memory, limit, error) != EXEC_OK ||
        exec_memory_map_pages(memory, stack_first + 1, 16,
            EXEC_MEMORY_PROT_READ | EXEC_MEMORY_PROT_WRITE, 0, error) != EXEC_OK)
        return error && error->status != EXEC_OK ? error->status : EXEC_ERROR_TRAP;
    engine->globals[0]->value.i32 = (int32_t)(limit * EXEC_PAGE_SIZE - 16);
    return EXEC_OK;
}

int native_process_capsule_map_pages(native_process_capsule *capsule,
                                     uint64_t first_page, uint64_t page_count,
                                     uint8_t protection, uint8_t flags) {
    exec_error error;
    if (!capsule || !capsule->engine || !capsule->engine->memory)
        return -POSIX_EINVAL;
    memset(&error, 0, sizeof(error));
    return exec_memory_map_pages(capsule->engine->memory, first_page,
                                 page_count, protection, flags, &error) ==
                   EXEC_OK ? 0 : -POSIX_EINVAL;
}

int native_process_capsule_unmap_pages(native_process_capsule *capsule,
                                       uint64_t first_page,
                                       uint64_t page_count) {
    exec_error error;
    if (!capsule || !capsule->engine || !capsule->engine->memory)
        return -POSIX_EINVAL;
    memset(&error, 0, sizeof(error));
    return exec_memory_unmap_pages(capsule->engine->memory, first_page,
                                   page_count, &error) == EXEC_OK ?
               0 : -POSIX_EINVAL;
}

static int native_process_capsule_page_range(uint64_t length,
                                             uint64_t *page_count) {
    if (!length || length > UINT64_MAX - (EXEC_PAGE_SIZE - 1)) return 0;
    *page_count = (length + EXEC_PAGE_SIZE - 1) / EXEC_PAGE_SIZE;
    return 1;
}

static int native_process_capsule_build_mapping_release(
        const native_process_capsule *capsule, uint64_t first_page,
        uint64_t page_count, native_process_region *replacement,
        uint32_t *replacement_count_out) {
    uint32_t replacement_count = 0;
    uint64_t end = first_page + page_count;
    if (!capsule || !page_count || end < first_page || !replacement ||
        !replacement_count_out) return -POSIX_EINVAL;
    for (uint32_t i = 0; i < capsule->region_count; i++) {
        native_process_region old = capsule->regions[i];
        uint64_t old_end = old.first_page + old.page_count;
        uint64_t overlap_start = old.first_page > first_page ?
            old.first_page : first_page;
        uint64_t overlap_end = old_end < end ? old_end : end;
        if (old.kind != NATIVE_PROCESS_REGION_MAPPING ||
            overlap_start >= overlap_end) {
            replacement[replacement_count++] = old;
            continue;
        }
        if (old.first_page < overlap_start)
            replacement[replacement_count++] = (native_process_region){
                old.first_page, overlap_start - old.first_page, old.kind};
        if (overlap_end < old_end)
            replacement[replacement_count++] = (native_process_region){
                overlap_end, old_end - overlap_end, old.kind};
    }
    *replacement_count_out = replacement_count;
    return 0;
}

int native_process_capsule_mmap_location(const native_process_capsule *capsule,
    uint64_t address, uint64_t length, uint8_t protection, uint8_t flags,
    uint64_t *address_out) {
    uint64_t count, first = 0;
    if (!capsule || !capsule->engine || !capsule->engine->memory || !address_out ||
        !native_process_capsule_page_range(length, &count) ||
        (protection & ~(EXEC_MEMORY_PROT_READ | EXEC_MEMORY_PROT_WRITE | EXEC_MEMORY_PROT_EXEC)) ||
        (flags & ~(EXEC_MEMORY_MAPPING_SHARED | EXEC_MEMORY_MAPPING_FIXED_NOREPLACE |
                   EXEC_MEMORY_MAPPING_REPLACE | EXEC_MEMORY_MAPPING_NORESERVE)) ||
        ((flags & EXEC_MEMORY_MAPPING_REPLACE) && (flags & EXEC_MEMORY_MAPPING_FIXED_NOREPLACE)))
        return -POSIX_EINVAL;
    const exec_memory *memory = capsule->engine->memory;
    uint64_t limit = memory->virtual_max_pages ? memory->virtual_max_pages :
        (memory->has_max ? memory->max_pages :
         (memory->is_64 ? EXEC_MEM64_MAX_PAGES : EXEC_MEM32_MAX_PAGES));
    if (address) {
        if (address % EXEC_PAGE_SIZE || address / EXEC_PAGE_SIZE > limit)
            return -POSIX_EINVAL;
        first = address / EXEC_PAGE_SIZE;
        if (count > limit - first) return -POSIX_ENOMEM;
    }
    if (flags & EXEC_MEMORY_MAPPING_REPLACE) {
        if (!address) return -POSIX_EINVAL;
        uint64_t end = first + count;
        for (uint32_t i = 0; i < capsule->region_count; i++) {
            const native_process_region *region = &capsule->regions[i];
            if (region->kind != NATIVE_PROCESS_REGION_MAPPING &&
                first < region->first_page + region->page_count && region->first_page < end)
                return -POSIX_EINVAL;
        }
        for (uint64_t page = first; page < end && page < memory->linear_pages; page++)
            if (exec_memory_page_is_mapped(memory, page) &&
                !native_process_capsule_region_is_reserved(capsule, page, 1, NULL))
                return -POSIX_EINVAL;
    } else if (address) {
        if (native_process_capsule_region_is_reserved(capsule, first, count, NULL))
            return -POSIX_EEXIST;
        for (uint64_t page = first; page < first + count && page < memory->pages; page++)
            if (exec_memory_page_is_mapped(memory, page)) return -POSIX_EEXIST;
    } else {
        int found = 0;
        uint64_t low = memory->linear_pages < limit ? memory->linear_pages : limit;
        uint64_t high = ((uint64_t)INT32_MAX + 1) / EXEC_PAGE_SIZE;
        if (high > limit) high = limit;
        /* Preserve the existing explicit-hole/lower-half placement policy. */
        for (int pass = 0; pass < 2 && !found; pass++) {
            uint64_t bound = pass ? high : low;
            if (count > bound) continue;
            uint64_t candidate = pass ? bound - count : 0;
            for (;;) {
                if (pass && candidate < low) break;
                if (!native_process_capsule_region_is_reserved(capsule, candidate, count, NULL)) {
                    int free_range = 1;
                    uint64_t checked_end = candidate + count < memory->pages ? candidate + count : memory->pages;
                    for (uint64_t page = candidate; page < checked_end; page++)
                        if (exec_memory_page_is_mapped(memory, page)) { free_range = 0; break; }
                    if (free_range) { first = candidate; found = 1; break; }
                }
                if (pass) { if (!candidate) break; candidate--; }
                else { if (candidate == bound - count) break; candidate++; }
            }
        }
        if (!found) return -POSIX_ENOMEM;
    }
    *address_out = first * EXEC_PAGE_SIZE;
    return 0;
}

int native_process_capsule_mmap_range(native_process_capsule *capsule,
                                      uint64_t address, uint64_t length,
                                      uint8_t protection, uint8_t flags,
                                      uint64_t *address_out) {
    return native_process_capsule_mmap_backing_range(capsule, address, length,
        protection, flags, NULL, NULL, 0, 0, NULL, NULL, address_out);
}

static int native_process_capsule_build_file_mapping_release(
        const native_process_capsule *capsule, uint64_t address,
        uint64_t length, native_process_file_mapping *replacement,
        uint32_t *replacement_count_out) {
    uint32_t count = 0;
    uint64_t end;
    if (!capsule || !length || address % EXEC_PAGE_SIZE ||
        length % EXEC_PAGE_SIZE || address > UINT64_MAX - length ||
        (!replacement && capsule->file_mapping_count) ||
        !replacement_count_out)
        return -POSIX_EINVAL;
    end = address + length;
    for (uint32_t i = 0; i < capsule->file_mapping_count; i++) {
        native_process_file_mapping old = capsule->file_mappings[i];
        uint64_t old_end = old.address + old.length;
        uint64_t overlap_start = old.address > address ? old.address : address;
        uint64_t overlap_end = old_end < end ? old_end : end;
        if (overlap_start >= overlap_end) {
            replacement[count] = old;
            posix_file_object_retain(replacement[count].file_object);
            count++;
            continue;
        }
        if (old.address < overlap_start) {
            replacement[count] = old;
            replacement[count].length = overlap_start - old.address;
            posix_file_object_retain(replacement[count].file_object);
            count++;
        }
        if (overlap_end < old_end) {
            native_process_file_mapping right = old;
            right.address = overlap_end;
            right.length = old_end - overlap_end;
            right.file_offset += overlap_end - old.address;
            replacement[count++] = right;
            posix_file_object_retain(right.file_object);
        }
    }
    *replacement_count_out = count;
    return 0;
}

static void native_process_capsule_discard_file_mapping_release(
        native_process_file_mapping *replacement, uint32_t count) {
    if (!replacement) return;
    for (uint32_t i = 0; i < count; i++)
        posix_kernel_file_release(replacement[i].file_object);
    free(replacement);
}

static void native_process_capsule_commit_file_mapping_release(
        native_process_capsule *capsule,
        native_process_file_mapping *replacement, uint32_t count) {
    for (uint32_t i = 0; i < capsule->file_mapping_count; i++)
        posix_kernel_file_release(capsule->file_mappings[i].file_object);
    free(capsule->file_mappings);
    capsule->file_mappings = replacement;
    capsule->file_mapping_count = count;
    capsule->file_mapping_capacity = count;
    native_process_sync_memory_access_flags(capsule);
}

int native_process_capsule_mmap_backing_range(native_process_capsule *capsule,
    uint64_t address, uint64_t length, uint8_t protection, uint8_t flags,
    exec_memory_page **backing, posix_file_object *file_object,
    uint64_t file_offset, int file_writable, exec_memory_map_commit_hook hook,
    void *hook_context, uint64_t *address_out) {
    uint64_t selected = 0, pages = 0;
    if (!address_out) return -POSIX_EINVAL;
    int status = native_process_capsule_mmap_location(capsule, address, length,
        protection, flags, &selected);
    if (status) return status;
    (void)native_process_capsule_page_range(length, &pages);
    uint64_t rounded = pages * EXEC_PAGE_SIZE;
    if (file_object && (file_object->metadata.kind != POSIX_NODE_REGULAR ||
        file_offset % EXEC_PAGE_SIZE || file_offset > UINT64_MAX - rounded)) return -POSIX_EINVAL;
    if (file_object && (flags & EXEC_MEMORY_MAPPING_SHARED) &&
        (protection & EXEC_MEMORY_PROT_WRITE) && !file_writable) return -POSIX_EACCES;
    {
        uint64_t added_virtual = pages;
        if (flags & EXEC_MEMORY_MAPPING_REPLACE) {
            uint64_t first = selected / EXEC_PAGE_SIZE;
            added_virtual = 0;
            for (uint64_t p = first; p < first + pages; p++)
                if (!exec_memory_page_is_mapped(capsule->engine->memory, p))
                    added_virtual++;
        }
        if (exec_memory_check_resource_limits(capsule->engine->memory, 0,
                                              added_virtual, 0) != 0)
            return -POSIX_ENOMEM;
    }
    uint64_t region_capacity = (uint64_t)capsule->region_count * 2 + 2;
    uint64_t file_capacity = (uint64_t)capsule->file_mapping_count * 2 + (file_object != NULL);
    if (region_capacity > UINT32_MAX || region_capacity > SIZE_MAX / sizeof(native_process_region) ||
        file_capacity > UINT32_MAX || file_capacity > SIZE_MAX / sizeof(native_process_file_mapping))
        return -POSIX_ENOMEM;
    native_process_region *regions = calloc((size_t)region_capacity, sizeof(*regions));
    native_process_file_mapping *files = file_capacity ? calloc((size_t)file_capacity, sizeof(*files)) : NULL;
    uint32_t region_count = 0, file_count = 0;
    if (!regions || (file_capacity && !files)) { free(regions); free(files); return -POSIX_ENOMEM; }
    if (native_process_capsule_build_mapping_release(capsule, selected / EXEC_PAGE_SIZE,
            pages, regions, &region_count) ||
        native_process_capsule_build_file_mapping_release(capsule, selected, rounded, files, &file_count)) {
        free(regions); free(files); return -POSIX_EINVAL;
    }
    regions[region_count++] = (native_process_region){selected / EXEC_PAGE_SIZE, pages, NATIVE_PROCESS_REGION_MAPPING};
    if (file_object)
        files[file_count] = (native_process_file_mapping){selected, rounded, file_offset,
            file_object, !!(flags & EXEC_MEMORY_MAPPING_SHARED), !!file_writable};
    exec_error error = {0};
    if (exec_memory_map_backing_pages(capsule->engine->memory, selected / EXEC_PAGE_SIZE,
            pages, protection, flags, backing, hook, hook_context, &error) != EXEC_OK) {
        free(regions);
        native_process_capsule_discard_file_mapping_release(files, file_count);
        return error.status == EXEC_ERROR_RESOURCE ? -POSIX_ENOMEM : -POSIX_EINVAL;
    }
    /* Backing, table growth and all metadata are prepared. The incoming inode
     * interest transfers only here; failure discarded only prepared old fragments. */
    if (file_object) file_count++;
    free(capsule->regions);
    capsule->regions = regions;
    capsule->region_count = region_count;
    capsule->region_capacity = region_count;
    native_process_capsule_commit_file_mapping_release(capsule, files, file_count);
    *address_out = selected;
    return 0;
}

int native_process_capsule_munmap_range(native_process_capsule *capsule,
                                        uint64_t address, uint64_t length) {
    uint64_t page_count;
    uint64_t first_page;
    uint64_t unmap_length;
    native_process_region_kind region_kind;
    if (!capsule || address % EXEC_PAGE_SIZE ||
        !native_process_capsule_page_range(length, &page_count))
        return -POSIX_EINVAL;
    first_page = address / EXEC_PAGE_SIZE;
    unmap_length = page_count * EXEC_PAGE_SIZE;
    for (uint32_t i = 0; i < capsule->region_count; i++) {
        const native_process_region *region = &capsule->regions[i];
        if (region->kind == NATIVE_PROCESS_REGION_THREAD &&
            first_page < region->first_page + region->page_count &&
            region->first_page < first_page + page_count) return -POSIX_EINVAL;
    }
    if (native_process_capsule_region_is_reserved(
            capsule, first_page, page_count, &region_kind) &&
        region_kind == NATIVE_PROCESS_REGION_STARTUP)
        return -POSIX_EINVAL;
    if (capsule->image && capsule->image->startup_size) {
        uint64_t end = address + length;
        uint64_t startup_end = (uint64_t)capsule->image->startup_ptr +
                               capsule->image->startup_size;
        if (end < address || startup_end < capsule->image->startup_ptr)
            return -POSIX_EINVAL;
        if (address < startup_end && capsule->image->startup_ptr < end)
            return -POSIX_EINVAL;
    }
    native_process_region *replacement = calloc(
        (size_t)capsule->region_count * 2 + 1, sizeof(*replacement));
    uint32_t replacement_count = 0;
    native_process_file_mapping *file_replacement =
        capsule->file_mapping_count ? calloc(
            (size_t)capsule->file_mapping_count * 2,
            sizeof(*file_replacement)) : NULL;
    uint32_t file_replacement_count = 0;
    if (!replacement) return -POSIX_ENOMEM;
    if (native_process_capsule_build_mapping_release(
            capsule, first_page, page_count, replacement,
            &replacement_count) != 0) {
        free(replacement);
        return -POSIX_EINVAL;
    }
    if (capsule->file_mapping_count && !file_replacement) {
        free(replacement);
        return -POSIX_ENOMEM;
    }
    if (native_process_capsule_build_file_mapping_release(
            capsule, address, unmap_length, file_replacement,
            &file_replacement_count) != 0) {
        free(replacement);
        free(file_replacement);
        return -POSIX_EINVAL;
    }
    if (native_process_capsule_unmap_pages(capsule, first_page, page_count) != 0)
    {
        free(replacement);
        native_process_capsule_discard_file_mapping_release(
            file_replacement, file_replacement_count);
        return -POSIX_EINVAL;
    }
    free(capsule->regions);
    capsule->regions = replacement;
    capsule->region_count = replacement_count;
    capsule->region_capacity = replacement_count;
    native_process_capsule_commit_file_mapping_release(
        capsule, file_replacement, file_replacement_count);
    return 0;
}

int native_process_capsule_mprotect_range(native_process_capsule *capsule,
                                          uint64_t address, uint64_t length,
                                          uint8_t protection) {
    exec_memory *memory;
    uint64_t page_count;
    uint64_t first_page;
    if (!capsule || !capsule->engine || !capsule->engine->memory ||
        address % EXEC_PAGE_SIZE ||
        !native_process_capsule_page_range(length, &page_count))
        return -POSIX_EINVAL;
    memory = capsule->engine->memory;
    first_page = address / EXEC_PAGE_SIZE;
    if (first_page > memory->pages || page_count > memory->pages - first_page)
        return -POSIX_EINVAL;
    if (protection)
        for (const native_thread_storage *storage = capsule->thread_storage; storage; storage = storage->next)
            if (first_page < storage->first_page + storage->guard_pages &&
                storage->first_page < first_page + page_count) return -POSIX_EINVAL;
    for (uint64_t page = first_page; page < first_page + page_count; page++)
        if (!exec_memory_page_is_mapped(memory, page))
            return -POSIX_EINVAL;
    return exec_memory_set_protection(memory, first_page, page_count,
                                      protection, NULL) == EXEC_OK ?
               0 : -POSIX_EINVAL;
}

int native_process_capsule_advise_range(const native_process_capsule *capsule,
                                       uint64_t address, uint64_t length,
                                       int advice) {
    const exec_memory *memory;
    uint64_t page_count, first_page;
    switch (advice) {
    case POSIX_MADV_NORMAL:
    case POSIX_MADV_RANDOM:
    case POSIX_MADV_SEQUENTIAL:
    case POSIX_MADV_WILLNEED:
    case POSIX_MADV_DONTNEED:
        break;
    default:
        return -POSIX_EINVAL;
    }
    if (!capsule || !capsule->engine || !capsule->engine->memory ||
        address % EXEC_PAGE_SIZE ||
        !native_process_capsule_page_range(length, &page_count))
        return -POSIX_EINVAL;
    memory = capsule->engine->memory;
    first_page = address / EXEC_PAGE_SIZE;
    if (first_page >= memory->pages || page_count > memory->pages - first_page)
        return -POSIX_ENOMEM;
    for (uint64_t page = first_page; page < first_page + page_count; page++)
        if (!exec_memory_page_is_mapped(memory, page))
            return -POSIX_ENOMEM;
    /* Pages are resident or demand-zero. Advisory optimization is optional;
     * preserve bytes, dirty state, shared backing and permissions. PROT_NONE
     * remains mapped, so validation must not read the advised memory. */
    return 0;
}

int native_process_capsule_record_file_mapping(
    native_process_capsule *capsule, uint64_t address, uint64_t length,
    posix_file_object *file_object, uint64_t file_offset, int shared,
    int writable) {
    native_process_file_mapping *grown;
    if (!capsule || !length || length > UINT64_MAX - (EXEC_PAGE_SIZE - 1) ||
        address % EXEC_PAGE_SIZE || file_offset % EXEC_PAGE_SIZE || !file_object)
        return -POSIX_EINVAL;
    length = (length + EXEC_PAGE_SIZE - 1) / EXEC_PAGE_SIZE * EXEC_PAGE_SIZE;
    if (address > UINT64_MAX - length || file_offset > UINT64_MAX - length)
        return -POSIX_EINVAL;
    if (capsule->file_mapping_count == capsule->file_mapping_capacity) {
        uint32_t capacity = capsule->file_mapping_capacity ?
            capsule->file_mapping_capacity * 2 : 4;
        if (capacity < capsule->file_mapping_count) return -POSIX_ENOMEM;
        grown = realloc(capsule->file_mappings,
                        (size_t)capacity * sizeof(*grown));
        if (!grown) return -POSIX_ENOMEM;
        capsule->file_mappings = grown;
        capsule->file_mapping_capacity = capacity;
    }
    capsule->file_mappings[capsule->file_mapping_count++] =
        (native_process_file_mapping){address, length, file_offset,
                                      file_object, (uint8_t)(shared != 0),
                                      (uint8_t)(writable != 0)};
    native_process_sync_memory_access_flags(capsule);
    /* The caller transfers its retained object reference to this record. */
    return 0;
}

int native_process_capsule_forget_file_mapping(
        native_process_capsule *capsule, uint64_t address, uint64_t length) {
    native_process_file_mapping *replacement;
    uint32_t count = 0;
    if (!capsule || !length || address % EXEC_PAGE_SIZE ||
        length % EXEC_PAGE_SIZE || address > UINT64_MAX - length)
        return -POSIX_EINVAL;
    replacement = capsule->file_mapping_count ?
        calloc((size_t)capsule->file_mapping_count * 2,
               sizeof(*replacement)) : NULL;
    if (capsule->file_mapping_count && !replacement) return -POSIX_ENOMEM;
    if (native_process_capsule_build_file_mapping_release(
            capsule, address, length, replacement, &count) != 0) {
        free(replacement);
        return -POSIX_EINVAL;
    }
    native_process_capsule_commit_file_mapping_release(
        capsule, replacement, count);
    return 0;
}

int native_process_capsule_clone(native_process_capsule *destination,
                                 const native_process_capsule *source) {
    exec_error error;
    if (!destination || !source) return 0;
    native_process_capsule_init(destination);
    const native_thread_execution *calling_thread =
        native_process_capsule_thread((native_process_capsule *)source);
    if (!calling_thread) return 0;
    destination->initial_thread.tid = calling_thread->tid;
    destination->selected_tid = calling_thread->tid;
    destination->initial_thread.stack_pointer = calling_thread->stack_pointer;
    destination->initial_thread.finalizing = calling_thread->finalizing;
    destination->initial_thread.finalization_reason = calling_thread->finalization_reason;
    destination->initial_thread.return_value = calling_thread->return_value;
    /* The surviving continuation keeps its logical cancellation/exit context.
     * New kernel wait records still start empty; no peer's interest is copied. */
    destination->initial_thread.cancel_pending = calling_thread->cancel_pending;
    destination->initial_thread.cancel_enabled = calling_thread->cancel_enabled;
    destination->initial_thread.cancel_waiting = calling_thread->cancel_waiting;
    destination->initial_thread.cancellation_exit_pending = calling_thread->cancellation_exit_pending;
    destination->initial_thread.exit_pending = calling_thread->exit_pending;
    native_scalar_call **scalar_tail = &destination->initial_thread.scalar_calls;
    for (const native_scalar_call *call = calling_thread->scalar_calls; call; call = call->next) {
        size_t bytes = sizeof(*call);
        native_scalar_call *copy = malloc(bytes);
        if (!copy) { native_process_capsule_destroy(destination); return 0; }
        memcpy(copy, call, bytes);
        copy->next = NULL;
        *scalar_tail = copy;
        scalar_tail = &copy->next;
        destination->scalar_call_count++;
        destination->scalar_call_storage++;
    }
    destination->loader_error = source->loader_error;
    destination->thread_finalizer_owner = source->thread_finalizer_owner;
    destination->thread_finalizer_func = source->thread_finalizer_func;
    destination->thread_finalizer_version = source->thread_finalizer_version;
    if (!native_thread_storage_clone(destination, source)) {
        native_process_capsule_destroy(destination);
        return 0;
    }
    if (source->namespace) {
        destination->namespace = native_store_clone_namespace ?
            native_store_clone_namespace(source) : NULL;
        if (!destination->namespace) {
            native_process_capsule_destroy(destination);
            return 0;
        }
    }
    destination->engine = source->engine;
    destination->engine_source = source->engine_source ?
        source->engine_source : source->engine;
    if (source->engine) {
        if (!exec_clone_engine) {
            native_process_capsule_destroy(destination);
            return 0;
        }
        memset(&error, 0, sizeof(error));
        if (exec_clone_engine(source->engine, &destination->engine, &error) !=
            EXEC_OK) {
            if (destination->engine != source->engine && exec_free)
                exec_free(destination->engine);
            destination->engine = NULL;
            native_process_capsule_destroy(destination);
            return 0;
        }
        destination->owned_fork_engine = destination->engine;
        /* Imported memory is still borrowed from the parent until the graph
         * rebinding pass. Do not install child access checks on that object. */
        if (destination->engine->memory &&
            !destination->engine->import_memory_count) {
            destination->engine->memory->access_check =
                native_process_validate_memory_access;
            destination->engine->memory->access_check_context = destination;
            destination->engine->memory->limit_check =
                native_process_check_memory_limit;
            destination->engine->memory->limit_check_context = destination;
            exec_memory_invalidate_fast_cache(destination->engine->memory);
        }
    }
    destination->initial_thread.root_func_idx = calling_thread->root_func_idx;
    destination->is_application = source->is_application;
    destination->initial_thread.root_arg_count = calling_thread->root_arg_count;
    for (int i = 0; i < calling_thread->root_arg_count && i < WAST_MAX_ARGS; i++)
        destination->initial_thread.root_args[i] = calling_thread->root_args[i];
    destination->generation = source->generation;
    memcpy(destination->executable_path, source->executable_path,
           sizeof(destination->executable_path));
    destination->virtual_page_limit = source->virtual_page_limit;
    destination->initial_thread.state = NATIVE_PROCESS_RUNNABLE;
    destination->initial_thread.pending_result = calling_thread->pending_result;
    destination->initial_thread.pending_error = calling_thread->pending_error;
    destination->initial_thread.pending_result_valid = calling_thread->pending_result_valid;
    if (source->file_mapping_count) {
        destination->file_mappings = malloc(
            (size_t)source->file_mapping_count * sizeof(*destination->file_mappings));
        if (!destination->file_mappings) {
            native_process_capsule_destroy(destination);
            return 0;
        }
        memcpy(destination->file_mappings, source->file_mappings,
               (size_t)source->file_mapping_count *
                   sizeof(*destination->file_mappings));
        for (uint32_t i = 0; i < source->file_mapping_count; i++)
            posix_file_object_retain(destination->file_mappings[i].file_object);
        destination->file_mapping_count = source->file_mapping_count;
        destination->file_mapping_capacity = source->file_mapping_count;
    }
    native_process_sync_memory_access_flags(destination);
    if (source->region_count) {
        destination->regions = malloc((size_t)source->region_count *
                                      sizeof(*destination->regions));
        if (!destination->regions) {
            native_process_capsule_destroy(destination);
            return 0;
        }
        memcpy(destination->regions, source->regions,
               (size_t)source->region_count * sizeof(*destination->regions));
        destination->region_count = source->region_count;
        destination->region_capacity = source->region_count;
    }
    if (source->handler.kind != NATIVE_PROCESS_HANDLER_NONE) {
        if (source->handler.context || !source->handler.source ||
            source->handler.source_size == 0) {
            native_process_capsule_destroy(destination);
            return 0;
        }
        destination->handler.source = malloc(source->handler.source_size);
        if (!destination->handler.source) {
            native_process_capsule_destroy(destination);
            return 0;
        }
        memcpy(destination->handler.source, source->handler.source,
               source->handler.source_size);
        destination->handler.kind = source->handler.kind;
        destination->handler.source_size = source->handler.source_size;
        destination->handler.stream_offset = source->handler.stream_offset;
        destination->handler.stream_line = source->handler.stream_line;
        destination->handler.status = source->handler.status;
        destination->handler.exit_code = source->handler.exit_code;
        destination->handler.verbose = source->handler.verbose;
        /* A forked child starts runnable; never carry the parent's external
         * wait marker into that fresh scheduling state. */
        destination->handler.wait_reason = EXEC_YIELD_NONE;
    }
    /* Copy loaded library metadata.  Engine pointers still reference the
     * parent's engines; clone_process_graph remaps them to cloned copies. */
    destination->main_library_refs = source->main_library_refs;
    if (source->loaded_library_count) {
        destination->loaded_libraries = malloc(
            (size_t)source->loaded_library_count *
                sizeof(*destination->loaded_libraries));
        if (!destination->loaded_libraries) {
            native_process_capsule_destroy(destination);
            return 0;
        }
        memcpy(destination->loaded_libraries, source->loaded_libraries,
               (size_t)source->loaded_library_count *
                   sizeof(*destination->loaded_libraries));
        destination->loaded_library_count = source->loaded_library_count;
        destination->loaded_library_capacity = source->loaded_library_count;
    }
    if (source->callback_pin_count) {
        destination->callback_pins = malloc((size_t)source->callback_pin_count *
                                            sizeof(*destination->callback_pins));
        if (!destination->callback_pins) {
            native_process_capsule_destroy(destination);
            return 0;
        }
        memcpy(destination->callback_pins, source->callback_pins,
               (size_t)source->callback_pin_count * sizeof(*destination->callback_pins));
        destination->callback_pin_count = source->callback_pin_count;
        destination->callback_pin_capacity = source->callback_pin_count;
    }
    /* An image is immutable and may be retained by both capsules until the
     * later execution-capsule stage gives each process a private image. */
    /* A cloned engine is the child image for this bounded fork model; do not
     * alias the parent's image descriptor. External executable-image cloning
     * is completed by the exec transition stage. */
    destination->image = NULL;
    return 1;
}

void native_process_capsule_destroy(native_process_capsule *capsule) {
    if (!capsule) return;
    native_process_free_scalar_spares(capsule);
    native_process_capsule_clear_handler(capsule);
    /* Continuations borrow image/provider identity. Release their retained
     * evaluator state before destroying those process-owned providers. */
    native_thread_execution *thread = capsule->initial_thread.next;
    while (thread) {
        native_thread_execution *next = thread->next;
        native_thread_execution_destroy(thread);
        free(thread);
        thread = next;
    }
    native_thread_execution_destroy(&capsule->initial_thread);
    native_thread_storage_clear(capsule, 0);
    if (capsule->checkpoint) {
        if (native_store_checkpoint_destroy)
            native_store_checkpoint_destroy(capsule->checkpoint);
        free(capsule->checkpoint);
    }
    release_image(capsule->image);
    for (uint32_t i = 0; i < capsule->linked_engine_count; i++)
        if (capsule->linked_engines[i] && exec_free)
            exec_free(capsule->linked_engines[i]);
    free(capsule->linked_engines);
    free(capsule->linked_engine_sources);
    if (capsule->owned_fork_engine && exec_free)
        exec_free(capsule->owned_fork_engine);
    if (capsule->file_mappings)
        for (uint32_t i = 0; i < capsule->file_mapping_count; i++)
            posix_kernel_file_release(capsule->file_mappings[i].file_object);
    free(capsule->file_mappings);
    /* Free the loaded library metadata.  Engine pointers within are either
     * store-owned (parent process) or linked_engines-owned (forked child);
     * both are freed through their respective owners, not here. */
    free(capsule->loaded_libraries);
    free(capsule->callback_pins);
    native_process_capsule_clear_regions(capsule);
    if (native_process_namespace_release)
        native_process_namespace_release(capsule->namespace);
    memset(capsule, 0, sizeof(*capsule));
}

native_process_capsule *native_store_active_capsule(native_store *store) {
    native_process *process = active_process(store);
    return process ? &process->capsule : NULL;
}

native_process_capsule *native_store_process_capsule(native_store *store,
                                                     int pid) {
    native_process *process = find_process(store, pid);
    return process ? &process->capsule : NULL;
}

int native_store_getpid(const native_store *store) {
    const native_process *process = store ? find_process_const(store, store->active_pid) : NULL;
    return process ? process->pid : -POSIX_EINVAL;
}

int native_store_getppid(const native_store *store) {
    const native_process *process = store ? find_process_const(store, store->active_pid) : NULL;
    return process ? process->ppid : -POSIX_EINVAL;
}

int native_store_getsid(const native_store *store, int pid) {
    if (!store) return -POSIX_EINVAL;
    const native_process *process = find_process_const(
        store, pid == 0 ? store->active_pid : pid);
    return process && process->kernel ? process->kernel->session_id : -POSIX_ESRCH;
}

int native_store_getpgid(const native_store *store, int pid) {
    if (!store) return -POSIX_EINVAL;
    const native_process *process = find_process_const(
        store, pid == 0 ? store->active_pid : pid);
    return process ? posix_kernel_getpgid(process->kernel) : -POSIX_ESRCH;
}

int native_store_setsid(native_store *store) {
    native_process *process = active_process(store);
    if (!process || !process->kernel) return -POSIX_ESRCH;
    if (process->kernel->session_id == process->pid) return -POSIX_EPERM;
    /* A group with this ID must not exist, including another allocated
     * process's group. Validate everything before changing the active kernel. */
    for (int i = 0; i < NATIVE_PROCESS_MAX; i++) {
        const native_process *member = &store->processes[i];
        if (member->used && posix_kernel_getpgid(member->kernel) == process->pid)
            return -POSIX_EPERM;
    }
    return posix_kernel_create_session(process->kernel, process->pid);
}

int native_store_set_active_process(native_store *store, int pid) {
    native_process *process = find_process(store, pid);
    if (!process || process->zombie) return -POSIX_ECHILD;
    store->active_pid = pid;
    store->kernel = process->kernel;
    store->execution_control.fast_stack_bounds_valid = 0;
    /* A closed/replaced fd 0 does not revoke inherited stream aliases.
     * Adapter availability follows OFD identity across the whole table. */
    store->kernel_terminal = 0;
    if (process->kernel) {
        for (int fd = 0; fd < POSIX_KERNEL_FD_MAX; fd++) {
            const posix_ofd *ofd = process->kernel->fds[fd].ofd;
            if (ofd && (ofd->kind == POSIX_OFD_TERMINAL || ofd->kind == POSIX_OFD_STREAM)) {
                store->kernel_terminal = 1;
                break;
            }
        }
    }
    return 0;
}

int native_store_exec_threads_ready(native_store *store) {
    native_process *process = active_process(store);
    if (!process || process->zombie || !process->kernel) return -POSIX_EINVAL;
    native_process_capsule *capsule = &process->capsule;
    native_thread_execution *thread = native_process_capsule_thread(capsule);
    posix_thread_context *context = posix_kernel_thread(process->kernel);
    if (thread && thread->mutation_depth) return -POSIX_EBUSY;
    if (!thread || !context || context->tid != thread->tid ||
        thread->state == NATIVE_PROCESS_EXITED || thread->exit_pending)
        return -POSIX_EINVAL;
    for (uint32_t i = 0; i < NATIVE_LOADED_LIBRARY_MAX; i++)
        if (store->library_load_transactions[i].active &&
            store->library_load_transactions[i].capsule == capsule)
            return -POSIX_EBUSY;
    if (capsule->engine && capsule->engine->evaluator.active_call_depth)
        return -POSIX_EBUSY;
    for (uint32_t i = 0; i < thread->module_count; i++)
        if (thread->modules[i].engine->evaluator.active_call_depth)
            return -POSIX_EBUSY;
    return 0;
}

void native_store_commit_exec_threads(native_store *store) {
    native_process_capsule *capsule = native_store_active_capsule(store);
    native_thread_execution *caller = native_process_capsule_thread(capsule);
    uint64_t tid = caller->tid;
    waste_resource_budget *resources = caller->resources;
    /* A replacement reuses the caller's existing reservation, including when
     * the embedded initial record has exited and a heap record calls exec. */
    caller->resources = NULL;
    for (uint32_t i = 0; i < caller->module_count; i++)
        if (exec_evaluator_state_destroy)
            exec_evaluator_state_destroy(&caller->modules[i].engine->evaluator);
    native_thread_execution *thread = capsule->initial_thread.next;
    while (thread) {
        native_thread_execution *next = thread->next;
        native_thread_execution_destroy(thread);
        free(thread);
        thread = next;
    }
    native_thread_execution_destroy(&capsule->initial_thread);
    native_thread_execution_init(&capsule->initial_thread, tid);
    capsule->initial_thread.resources = resources;
    capsule->selected_tid = tid;
    capsule->thread_count = 1;
    capsule->once_active = 0;
    capsule->scalar_call_count = 0;
    native_process_free_scalar_spares(capsule);
    capsule->scalar_call_storage = 0;
    capsule->thread_stack_global = NULL;
    store->execution_control.fast_stack_bounds_valid = 0;
    native_thread_storage_clear(capsule, 1);
    posix_kernel_thread_exec(store->kernel);
}

int native_store_exec_preparation_ready(native_store *store,
        const native_exec_preparation *prepared) {
    int result = native_store_exec_threads_ready(store);
    if (result || !prepared) return result;
    native_process *process = active_process(store);
    if (prepared->pid != process->pid || !prepared->kernel ||
        prepared->source_tid != process->capsule.selected_tid ||
        prepared->source_generation != process->capsule.generation ||
        prepared->source_engine != process->capsule.engine)
        return -POSIX_EINVAL;
    return 0;
}

void native_store_commit_exec_preparation(native_store *store,
        native_exec_preparation *prepared) {
    native_process *process = active_process(store);
    native_store_commit_exec_threads(store);
    if (!prepared) {
        /* Compatibility image/handler commits keep their namespace, but old
         * callback registrations still belong to the abandoned image. */
        free(process->capsule.callback_pins);
        process->capsule.callback_pins = NULL;
        process->capsule.callback_pin_count = 0;
        process->capsule.callback_pin_capacity = 0;
        process->capsule.thread_finalizer_owner = NULL;
        process->capsule.thread_finalizer_func = 0;
        process->capsule.thread_finalizer_version = 0;
        process->capsule.loader_error = (exec_error){0};
    }
    if (prepared) {
        native_thread_execution survivor = process->capsule.initial_thread;
        process->capsule.initial_thread.resources = NULL;
        native_process_capsule old = process->capsule;
        posix_kernel *old_kernel = process->kernel;
        posix_thread_context *old_thread = old_kernel->current_thread;
        /* Preflight uses a fork-style kernel copy, whose pending signals and
         * alarm are deliberately empty. Exec preserves current process state
         * and only its calling thread's directed queue. Copy at commit after
         * canceling temporary wait masks, before retiring the old kernel. */
        prepared->kernel->pending_signals = old_kernel->pending_signals;
        prepared->kernel->initial_thread.pending_signals = old_thread->pending_signals;
        memcpy(prepared->kernel->pending_signal_info, old_kernel->pending_signal_info,
               sizeof(prepared->kernel->pending_signal_info));
        memcpy(prepared->kernel->initial_thread.pending_signal_info,
               old_thread->pending_signal_info,
               sizeof(prepared->kernel->initial_thread.pending_signal_info));
        prepared->kernel->initial_thread.signal_mask = old_thread->signal_mask;
        prepared->kernel->alarm_active = old_kernel->alarm_active;
        prepared->kernel->alarm_deadline_ns = old_kernel->alarm_deadline_ns;
        process->capsule = prepared->capsule;
        memset(&prepared->capsule, 0, sizeof(prepared->capsule));
        process->capsule.initial_thread = survivor;
        process->capsule.selected_tid = survivor.tid;
        store->execution_control.fast_stack_bounds_valid = 0;
        process->capsule.generation = old.generation;
        process->capsule.kernel = prepared->kernel;
        process->kernel = store->kernel = prepared->kernel;
        prepared->kernel = NULL;
        /* No remaining fallible step: dispose the abandoned address space,
         * mappings, graph clones and namespace without running guest dtors. */
        native_process_capsule_destroy(&old);
        posix_kernel_destroy(old_kernel);
        free(prepared);
        native_module_registry *registry = native_store_registry(store);
        for (int i = 0; i < registry->module_count; i++)
            (void)native_process_bind_engine_memory(&process->capsule, registry->modules[i].engine);
    }
}

/* Prepare the replacement's region array without modifying the old layout
 * or its memory access callback. Only the caller publishes this on success. */
static int native_process_prepare_image_regions(
        native_process_capsule *layout, const native_process_capsule *capsule,
        const native_process_image *image) {
    layout->virtual_page_limit = image->engine->memory &&
        image->engine->memory->is_64 ? EXEC_MEM64_MAX_PAGES : EXEC_MEM32_MAX_PAGES;
    if (!image->engine->memory || !image->engine->memory->linear_pages) return 0;
    uint64_t module_pages = image->engine->memory->linear_pages;
    uint64_t startup_first = module_pages, startup_last = module_pages;
    uint64_t stack_first = layout->virtual_page_limit - 17;
    if (image->startup_size) {
        uint64_t startup_end = (uint64_t)image->startup_ptr + image->startup_size;
        startup_first = image->startup_ptr / EXEC_PAGE_SIZE;
        startup_last = (startup_end + EXEC_PAGE_SIZE - 1) / EXEC_PAGE_SIZE;
    }
    if (startup_first > module_pages || startup_last < startup_first ||
        startup_last > module_pages || startup_last >= stack_first)
        return -POSIX_EINVAL;
    int result = 0;
    if (startup_first)
        result = native_process_capsule_reserve_region(layout, 0, startup_first,
            NATIVE_PROCESS_REGION_MODULE);
    if (!result && startup_last > startup_first)
        result = native_process_capsule_reserve_region(layout, startup_first,
            startup_last - startup_first, NATIVE_PROCESS_REGION_STARTUP);
    if (!result) result = native_process_capsule_reserve_region(layout, startup_last, 1,
        NATIVE_PROCESS_REGION_BRK);
    if (!result) result = native_process_capsule_reserve_region(layout, stack_first, 1,
        NATIVE_PROCESS_REGION_GUARD);
    if (!result) result = native_process_capsule_reserve_region(layout, stack_first + 1, 16,
        NATIVE_PROCESS_REGION_STACK);
    /* Resident DSO ranges remain addressable until namespace replacement is
     * implemented; they are validated before any thread or old layout dies. */
    for (uint32_t i = 0; !result && i < capsule->loaded_library_count; i++) {
        const native_loaded_library *library = &capsule->loaded_libraries[i];
        if (!library->memory_size) continue;
        uint64_t first = library->memory_base / EXEC_PAGE_SIZE;
        uint64_t last = ((uint64_t)library->memory_base + library->memory_size +
                         EXEC_PAGE_SIZE - 1) / EXEC_PAGE_SIZE;
        result = native_process_capsule_reserve_region(layout, first, last - first,
            NATIVE_PROCESS_REGION_LIBRARY);
    }
    return result;
}

int native_store_commit_process_image(native_store *store,
                                      native_process_image *image) {
    native_process *process = active_process(store);
    if (!process || !image || !image->engine ||
        (uint64_t)image->entry_func >=
            (uint64_t)image->engine->import_func_count +
            (uint64_t)image->engine->func_count ||
        process->capsule.handler.kind != NATIVE_PROCESS_HANDLER_NONE ||
        native_process_capsule_thread(&process->capsule)->pending_result_valid ||
        process->capsule.pending_transition != NATIVE_PROCESS_TRANSITION_EXEC)
        return -POSIX_EINVAL;
    native_exec_preparation *prepared = image->preparation;
    int result = native_store_exec_preparation_ready(store, prepared);
    if (result) return result;
    native_process_capsule layout = {0};
    result = native_process_prepare_image_regions(&layout,
        prepared ? &prepared->capsule : &process->capsule, image);
    if (result) {
        native_process_capsule_clear_regions(&layout);
        return result;
    }
    /* Both arguments are validated; this binding cannot allocate or fail. */
    (void)native_process_bind_engine_memory(&process->capsule, image->engine);
    image->preparation = NULL;
    native_store_commit_exec_preparation(store, prepared);
    native_process_capsule_clear_regions(&process->capsule);
    process->capsule.regions = layout.regions;
    process->capsule.region_count = layout.region_count;
    process->capsule.region_capacity = layout.region_capacity;
    process->capsule.virtual_page_limit = layout.virtual_page_limit;
    posix_kernel_close_on_exec(process->kernel);
    posix_kernel_signal_exec(process->kernel);
    release_image(process->capsule.image);
    process->capsule.image = image;
    memcpy(process->capsule.executable_path, image->path,
           sizeof(process->capsule.executable_path));
    process->capsule.is_application = 1;
    process->capsule.engine = image->engine;
    process->capsule.engine_source = NULL;
    native_process_capsule_thread(&process->capsule)->root_func_idx = image->entry_func;
    process->capsule.generation++;
    native_process_capsule_thread(&process->capsule)->state = NATIVE_PROCESS_RUNNABLE;
    process->capsule.pending_transition = NATIVE_PROCESS_TRANSITION_NONE;
    return 0;
}

int native_store_prepare_process_exec(native_store *store,
                                      const native_exec_request *request) {
    native_process *process = active_process(store);
    if (!process || !request || !request->active || process->zombie)
        return -POSIX_EINVAL;
    if (request->pid > 0 && request->pid != process->pid)
        return -POSIX_EINVAL;
    if (native_process_capsule_thread(&process->capsule)->pending_result_valid ||
        process->capsule.pending_transition != NATIVE_PROCESS_TRANSITION_NONE)
        return -POSIX_EBUSY;
    process->capsule.pending_transition = NATIVE_PROCESS_TRANSITION_EXEC;
    return 0;
}

void native_store_abort_process_exec(native_store *store) {
    native_process *process = active_process(store);
    if (!process) return;
    if (process->capsule.pending_transition == NATIVE_PROCESS_TRANSITION_EXEC)
        process->capsule.pending_transition = NATIVE_PROCESS_TRANSITION_NONE;
}

int native_store_wake_process(native_store *store, int pid, int result) {
    native_process *process = find_process(store, pid);
    if (!process || process->zombie) return -POSIX_ECHILD;
    if (process->capsule.pending_transition == NATIVE_PROCESS_TRANSITION_WAKE)
        return -POSIX_EBUSY;
    if (native_store_set_active_process(store, pid) != 0)
        return -POSIX_ECHILD;
    native_process_capsule_thread(&process->capsule)->pending_result = result;
    native_process_capsule_thread(&process->capsule)->pending_result_valid = 1;
    process->capsule.pending_transition = NATIVE_PROCESS_TRANSITION_WAKE;
    native_process_capsule_thread(&process->capsule)->state = NATIVE_PROCESS_RUNNABLE;
    return 0;
}

void native_store_complete_process_wake(native_store *store) {
    native_process *process = active_process(store);
    if (!process) return;
    if (process->capsule.pending_transition == NATIVE_PROCESS_TRANSITION_WAKE)
        process->capsule.pending_transition = NATIVE_PROCESS_TRANSITION_NONE;
}

int native_store_take_process_wake(native_store *store, int *result_out) {
    native_process *process = active_process(store);
    if (!process || !result_out || !native_process_capsule_thread(&process->capsule)->pending_result_valid)
        return -POSIX_EINVAL;
    *result_out = native_process_capsule_thread(&process->capsule)->pending_result;
    native_process_capsule_thread(&process->capsule)->pending_result_valid = 0;
    if (process->capsule.pending_transition == NATIVE_PROCESS_TRANSITION_WAKE)
        process->capsule.pending_transition = NATIVE_PROCESS_TRANSITION_NONE;
    return 0;
}

void native_spawn_request_destroy(native_spawn_request *request) {
    if (!request) return;
    /* Spawn owns the same bounded vectors, but never an exec preparation.
     * Keep this destructor usable by lightweight process-only probes. */
    for (uint32_t i = 0; i < request->image.argc; i++) free(request->image.argv[i]);
    for (uint32_t i = 0; i < request->image.envc; i++) free(request->image.envp[i]);
    free(request->image.handler_bytes);
    for (uint32_t i = 0; i < request->action_count; i++) free(request->actions[i].path);
    free(request->actions);
    free(request);
}

int native_store_begin_spawn(native_store *store, int *pid_out) {
    native_process *parent = active_process(store);
    if (!parent || parent->zombie || !parent->kernel || !pid_out) return -POSIX_EINVAL;
    if (native_store_mutation_active(store) || store->exec_preparing ||
        parent->capsule.pending_transition != NATIVE_PROCESS_TRANSITION_NONE) return -POSIX_EBUSY;
    int result = native_store_task_admission(store);
    if (result) return result;
    if (store->next_pid < 2) return -POSIX_EAGAIN;
    waste_resource_budget *resources = store->execution_control.resources;
    if (resources && (uint32_t)store->process_count >= resources->process_limit) {
        if (!resources->exhausted) resources->exhausted = WASTE_RESOURCE_PROCESSES;
        return -POSIX_EAGAIN;
    }
    int slot = -1;
    for (int i = 0; i < NATIVE_PROCESS_MAX; i++) if (!store->processes[i].used) { slot = i; break; }
    if (slot < 0) return -POSIX_EAGAIN;
    result = native_store_attach_thread_resources(store);
    if (result) return result;
    if (!waste_resource_reserve(resources, WASTE_RESOURCE_THREADS, 1)) return -POSIX_EAGAIN;
    posix_kernel *kernel = posix_kernel_clone(parent->kernel);
    int pid = store->next_pid;
    if (!kernel || posix_kernel_set_lock_pid(kernel, pid)) {
        posix_kernel_destroy(kernel);
        waste_resource_release(resources, WASTE_RESOURCE_THREADS, 1);
        return -POSIX_ENOMEM;
    }
    kernel->alarm_active = 0;
    native_process *child = &store->processes[slot];
    memset(child, 0, sizeof(*child));
    child->used = 1; child->pid = pid; child->ppid = parent->pid; child->kernel = kernel;
    native_process_capsule_init(&child->capsule);
    child->capsule.kernel = kernel;
    child->capsule.selected_tid = child->capsule.initial_thread.tid = kernel->initial_thread.tid;
    child->capsule.initial_thread.resources = resources;
    /* A candidate can run module starts during preflight. Retire its ID even
     * on later failure so no observed candidate identity can be recycled. */
    store->next_pid = pid == INT32_MAX ? -1 : pid + 1;
    (void)native_store_set_active_process(store, pid);
    *pid_out = pid;
    return 0;
}

void native_store_abort_spawn(native_store *store, int parent_pid, int child_pid) {
    native_process *child = find_process(store, child_pid);
    if (child) {
        native_process_capsule_stop_threads(&child->capsule);
        posix_kernel_cancel_all_waits(child->kernel);
        native_store_release_process_libraries(store, &child->capsule);
        native_process_capsule_destroy(&child->capsule);
        posix_kernel_destroy(child->kernel);
        memset(child, 0, sizeof(*child));
    }
    (void)native_store_set_active_process(store, parent_pid);
}

void native_store_commit_spawn(native_store *store, int parent_pid, int child_pid) {
    (void)child_pid; /* The driver has validated/committed this selected child. */
    store->process_count++;
    waste_resource_budget *resources = store->execution_control.resources;
    if (resources && (uint32_t)store->process_count > resources->process_peak)
        resources->process_peak = (uint32_t)store->process_count;
    (void)native_store_set_active_process(store, parent_pid);
}

int native_store_spawn_attributes(native_store *store, const native_spawn_request *request) {
    native_process *child = active_process(store);
    if (!child || !child->kernel || !request ||
        (request->flags & ~WASTE_SPAWN_KNOWN_FLAGS)) return -POSIX_EINVAL;
    if (request->flags & ~WASTE_SPAWN_SUPPORTED_FLAGS) return -POSIX_ENOSYS;
    posix_kernel *kernel = child->kernel;
    if (request->flags & WASTE_SPAWN_RESETIDS) {
        kernel->uid = kernel->real_uid; kernel->gid = kernel->real_gid;
    }
    posix_kernel_signal_exec(kernel); /* Caught callbacks never enter the fresh image. */
    if (request->flags & WASTE_SPAWN_SETSIGDEF)
        for (unsigned signal = 1; signal <= POSIX_SIGSET_BYTES * 8; signal++)
            if ((request->defaults.words[(signal - 1) / 32] >> ((signal - 1) % 32)) & 1) {
                (void)posix_kernel_signal_set_disposition(kernel, signal, POSIX_SIGNAL_DEFAULT);
                (void)posix_kernel_signal_set_handler(kernel, signal, POSIX_SIG_DFL);
                posix_sigset empty = {{0}};
                (void)posix_kernel_signal_set_action_mask(kernel, signal, &empty);
                if (signal <= POSIX_SIGNAL_MAX) kernel->signal_action_flags[signal] = 0;
            }
    if (request->flags & WASTE_SPAWN_SETSIGMASK) posix_kernel_set_signal_mask(kernel, &request->mask);
    if (request->flags & WASTE_SPAWN_SETPGROUP) {
        int group = request->pgroup ? request->pgroup : child->pid, found = group == child->pid;
        if (group < 0) return -POSIX_EINVAL;
        for (int i = 0; i < NATIVE_PROCESS_MAX; i++)
            if (store->processes[i].used && store->processes[i].kernel &&
                store->processes[i].kernel->session_id == kernel->session_id &&
                posix_kernel_getpgid(store->processes[i].kernel) == group) found = 1;
        if (!found) return -POSIX_EPERM;
        int result = posix_kernel_setpgid(kernel, group);
        if (result < 0) return result;
    }
    for (uint32_t i = 0; i < request->action_count; i++) {
        const native_spawn_action *action = &request->actions[i];
        int result;
        if (action->operation == WASTE_SPAWN_CLOSE) {
            result = posix_kernel_close(kernel, action->fd);
            /* An already-closed descriptor in the valid range is harmless. */
            if (result == -POSIX_EBADF && action->fd >= 0 &&
                (uint64_t)action->fd < kernel->nofile_cur) result = 0;
        }
        else if (action->operation == WASTE_SPAWN_DUP2) {
            result = posix_kernel_dup2(kernel, action->source, action->fd);
            if (result >= 0) result = posix_kernel_set_cloexec(kernel, action->fd, 0);
        } else if (action->operation == WASTE_SPAWN_OPEN) {
            if (action->fd < 0 || (uint64_t)action->fd >= kernel->nofile_cur) return -POSIX_EBADF;
            if (kernel->fds[action->fd].ofd) (void)posix_kernel_close(kernel, action->fd);
            result = posix_kernel_open(kernel, (const uint8_t *)action->path, strlen(action->path), action->flags, action->mode);
            if (result >= 0 && result != action->fd) {
                int opened = result;
                result = posix_kernel_dup2(kernel, opened, action->fd);
                (void)posix_kernel_close(kernel, opened);
            }
        } else return -POSIX_EINVAL;
        if (result < 0) return result;
    }
    return 0;
}

int native_store_library_fork_admission(native_store *store) {
    native_process_capsule *capsule = native_store_active_capsule(store);
    if (!capsule) return -POSIX_EFAULT;
    native_thread_execution *thread = native_process_capsule_thread(capsule);
    uint64_t tid = thread ? thread->tid : 0;
    int busy = store->exec_preparing || capsule->loader_error.status != EXEC_OK;
    /* A captured group may own resources before it publishes a library slot.
     * Filter by capsule: a different process's load cannot bar this fork. */
    for (uint32_t i = 0; i < NATIVE_LOADED_LIBRARY_MAX; i++) {
        native_library_load_transaction *transaction = &store->library_load_transactions[i];
        if (!transaction->active || transaction->capsule != capsule) continue;
        if (tid && transaction->tid == tid) return -POSIX_EDEADLK;
        busy = 1;
    }
    for (uint32_t i = 0; i < capsule->loaded_library_count; i++) {
        native_loaded_library *library = &capsule->loaded_libraries[i];
        if (!(library->initializing || library->staged || library->unloading ||
              library->unload_abandoned)) continue;
        if (tid && (((library->initializing || library->staged) && !library->unloading &&
                     !library->unload_abandoned && library->initializer_tid == tid) ||
                    (library->unloading && library->unloader_tid == tid)))
            return -POSIX_EDEADLK;
        busy = 1;
    }
    return busy ? -POSIX_EAGAIN : 0;
}

int native_store_fork_process(native_store *store, int *pid_out) {
    if (native_store_mutation_active(store)) return -POSIX_EBUSY;
    native_process *parent = active_process(store);
    if (!parent || !pid_out) return -POSIX_EFAULT;
    if (native_process_capsule_thread(&parent->capsule)->once_depth) return -POSIX_EDEADLK;
    if (parent->capsule.once_active) return -POSIX_EBUSY;
    if (native_store_library_fork_admission(store)) return -POSIX_EBUSY;
    if (store->next_pid < 2) return -POSIX_EAGAIN;
    int admission = native_store_task_admission(store);
    if (admission) return admission;
    waste_resource_budget *resources = store->execution_control.resources;
    if (resources && (uint32_t)store->process_count >= resources->process_limit) {
        if (!resources->exhausted) resources->exhausted = WASTE_RESOURCE_PROCESSES;
        return -POSIX_ENOMEM;
    }
    int slot = -1;
    for (int i = 0; i < NATIVE_PROCESS_MAX; i++)
        if (!store->processes[i].used) { slot = i; break; }
    if (slot < 0) return -POSIX_ENOMEM;
    int attached = native_store_attach_thread_resources(store);
    if (attached) return attached;
    if (!waste_resource_reserve(resources, WASTE_RESOURCE_THREADS, 1)) return -POSIX_EAGAIN;
    posix_kernel *kernel = posix_kernel_clone(parent->kernel);
    if (!kernel) {
        waste_resource_release(resources, WASTE_RESOURCE_THREADS, 1);
        return -POSIX_ENOMEM;
    }
    /* Generic clones also stage exec transactions, which retain this timer.
     * Only fork cancels the child's alarm; the parent's deadline is untouched. */
    kernel->alarm_active = 0;
    int pid = store->next_pid;
    if (posix_kernel_set_lock_pid(kernel, pid) < 0) {
        posix_kernel_destroy(kernel);
        waste_resource_release(resources, WASTE_RESOURCE_THREADS, 1);
        return -POSIX_ENOMEM;
    }
    native_process *child = &store->processes[slot];
    memset(child, 0, sizeof(*child));
    child->used = 1;
    child->pid = pid;
    child->ppid = parent->pid;
    child->kernel = kernel;
    child->last_callback_pin = parent->last_callback_pin;
    if (!native_process_capsule_clone(&child->capsule, &parent->capsule)) {
        posix_kernel_destroy(kernel);
        waste_resource_release(resources, WASTE_RESOURCE_THREADS, 1);
        memset(child, 0, sizeof(*child));
        return -POSIX_ENOMEM;
    }
    child->capsule.kernel = kernel;
    child->capsule.initial_thread.resources = resources;
    if (store->next_pid == INT32_MAX) store->next_pid = -1;
    else store->next_pid++;
    store->process_count++;
    if (resources && (uint32_t)store->process_count > resources->process_peak)
        resources->process_peak = (uint32_t)store->process_count;
    *pid_out = pid;
    return 0;
}

static waste_exec_engine *mapped_engine(const exec_clone_binding *bindings,
                                        uint32_t count,
                                        const waste_exec_engine *source) {
    for (uint32_t i = 0; i < count; i++)
        if (bindings[i].source == source) return bindings[i].clone;
    return NULL;
}

static void rebind_exnref_value(wasm_value *value,
                                const exec_clone_binding *bindings,
                                uint32_t count) {
    if (!value || value->ref == UINT32_MAX ||
        (value->ref & UINT32_C(0xc0000000)) != UINT32_C(0x40000000))
        return;
    uint32_t encoded = 0;
    memcpy(&encoded, value->nan_mode, sizeof(encoded));
    wasm_valtype dynamic = encoded ? (wasm_valtype)(encoded - 1u) : value->type;
    if (value->type != WASM_VALTYPE_EXNREF &&
        value->type != WASM_VALTYPE_EXNREF_NONNULL &&
        dynamic != WASM_VALTYPE_EXNREF &&
        dynamic != WASM_VALTYPE_EXNREF_NONNULL)
        return;
    waste_exec_engine *owner = NULL;
    memcpy(&owner, &value->nan_mode[8], sizeof(owner));
    waste_exec_engine *cloned = mapped_engine(bindings, count, owner);
    if (cloned) memcpy(&value->nan_mode[8], &cloned, sizeof(cloned));
}

static void rebind_imports(waste_exec_engine *clone,
                           const waste_exec_engine *source,
                           const exec_clone_binding *bindings,
                           uint32_t count) {
    for (uint32_t i = 0; i < clone->import_memory_count; i++) {
        for (uint32_t j = 0; j < count; j++) {
            const waste_exec_engine *provider = bindings[j].source;
            /* An importer aliases the canonical object until this pass binds
             * it. Only the defining provider owns the cloned replacement. */
            for (uint32_t k = provider->import_memory_count;
                 k < provider->memory_count; k++)
                if (source->memories[i] == provider->memories[k]) {
                    clone->memories[i] = bindings[j].clone->memories[k];
                    j = count;
                    break;
                }
        }
    }
    for (uint32_t i = 0; i < clone->import_table_count; i++) {
        for (uint32_t j = 0; j < count; j++) {
            const waste_exec_engine *provider = bindings[j].source;
            for (uint32_t k = provider->import_table_count;
                 k < provider->table_count; k++)
                if (source->tables[i] == provider->tables[k]) {
                    clone->tables[i] = bindings[j].clone->tables[k];
                    j = count;
                    break;
                }
        }
    }
    for (uint32_t i = 0; i < clone->import_global_count; i++) {
        for (uint32_t j = 0; j < count; j++) {
            const waste_exec_engine *provider = bindings[j].source;
            for (uint32_t k = provider->import_global_count;
                 k < provider->global_count; k++)
                if (source->globals[i] == provider->globals[k]) {
                    clone->globals[i] = bindings[j].clone->globals[k];
                    j = count;
                    break;
                }
        }
    }
    for (uint32_t i = 0; i < clone->import_tag_count; i++) {
        for (uint32_t j = 0; j < count; j++) {
            const waste_exec_engine *provider = bindings[j].source;
            for (uint32_t k = provider->import_tag_count;
                 k < provider->tag_count; k++)
                if (source->tags[i] == provider->tags[k]) {
                    clone->tags[i] = bindings[j].clone->tags[k];
                    j = count;
                    break;
                }
        }
    }
    for (uint32_t i = clone->import_global_count; i < clone->global_count; i++)
        rebind_exnref_value(&clone->owned_globals[i].value, bindings, count);
    for (uint32_t i = clone->import_table_count; i < clone->table_count; i++) {
        exec_table *table = clone->tables[i];
        if (!table || !table->elements) continue;
        for (uint64_t element = 0; element < table->size; element++) {
            waste_exec_engine *cloned = mapped_engine(
                bindings, count, table->elements[element].owner);
            if (cloned) table->elements[element].owner = cloned;
        }
    }
    for (uint32_t i = 0; i < clone->elem_count; i++) {
        if (!clone->elem_values[i]) continue;
        for (uint32_t element = 0; element < clone->elem_lengths[i]; element++) {
            waste_exec_engine *cloned = mapped_engine(
                bindings, count, clone->elem_values[i][element].owner);
            if (cloned) clone->elem_values[i][element].owner = cloned;
        }
    }
    for (uint32_t i = 0; i < clone->gc_object_count; i++) {
        for (uint32_t j = 0; j < clone->gc_objects[i].length; j++)
            rebind_exnref_value(&clone->gc_objects[i].values[j], bindings, count);
    }
    for (uint32_t i = 0; i < clone->exception_object_count; i++) {
        const exec_tag *tag = clone->exception_objects[i].tag;
        for (uint32_t j = 0; tag && j < count; j++) {
            const waste_exec_engine *provider = bindings[j].source;
            for (uint32_t k = provider->import_tag_count;
                 k < provider->tag_count; k++)
                if (tag == provider->tags[k]) {
                    clone->exception_objects[i].tag = bindings[j].clone->tags[k];
                    j = count;
                    break;
                }
        }
        for (int p = 0; p < clone->exception_objects[i].payload_count; p++)
            rebind_exnref_value(&clone->exception_objects[i].payload[p],
                                bindings, count);
    }
    for (uint32_t d = 0; d < EXEC_MAX_CALL_DEPTH; d++) {
        if (clone->evaluator.local_frames[d]) {
            for (uint32_t l = 0; l < clone->evaluator.local_frame_capacities[d]; l++)
                rebind_exnref_value(&clone->evaluator.local_frames[d][l],
                                    bindings, count);
        }
        if (clone->evaluator.operand_frames[d]) {
            for (int s = 0; s < clone->evaluator.operand_frames[d]->top; s++)
                rebind_exnref_value(&clone->evaluator.operand_frames[d]->vals[s],
                                    bindings, count);
        }
    }
    /* The default-memory fast path must follow the rebound import too. */
    clone->memory = clone->memory_count ? clone->memories[0] : NULL;
}

int native_store_clone_process_graph(native_store *store, int parent_pid,
                                     int child_pid) {
    native_process *parent = find_process(store, parent_pid);
    native_process *child = find_process(store, child_pid);
    if (!parent || !child || !parent->capsule.engine || !child->capsule.engine)
        return -POSIX_EINVAL;
    native_module_registry *registry = native_store_process_registry(store, parent_pid);
    uint32_t count = (uint32_t)registry->module_count + (uint32_t)registry->orphan_count + 1;
    exec_clone_binding *bindings = calloc(count, sizeof(*bindings));
    waste_exec_engine **owned = calloc(count, sizeof(*owned));
    waste_exec_engine **owned_sources = calloc(count, sizeof(*owned_sources));
    uint32_t owned_count = 0;
    if (!bindings || !owned || !owned_sources) {
        free(bindings);
        free(owned);
        free(owned_sources);
        return -POSIX_ENOMEM;
    }
    bindings[0].source = parent->capsule.engine;
    bindings[0].clone = child->capsule.engine;
    uint32_t used = 1;
    for (uint32_t i = 0; i + 1 < count; i++) {
        int module = i < (uint32_t)registry->module_count;
        if (module && registry->modules[i].owner_pid &&
            registry->modules[i].owner_pid != parent_pid) continue;
        waste_exec_engine *canonical = module ? registry->modules[i].engine :
            registry->orphan_engines[i - (uint32_t)registry->module_count];
        waste_exec_engine *source = native_process_capsule_resolve_engine(
            &parent->capsule, canonical);
        if (!source || mapped_engine(bindings, used, source)) continue;
        waste_exec_engine *clone = NULL;
        exec_error error;
        memset(&error, 0, sizeof(error));
        if (!exec_clone_engine || exec_clone_engine(source, &clone, &error) != EXEC_OK) {
            for (uint32_t j = 0; j < owned_count; j++)
                if (exec_free) exec_free(owned[j]);
            free(owned);
            free(owned_sources);
            free(bindings);
            return -POSIX_ENOMEM;
        }
        bindings[used++] = (exec_clone_binding){source, clone};
        owned[owned_count] = clone;
        owned_sources[owned_count++] = canonical;
    }
    for (uint32_t i = 0; i < used; i++) {
        exec_error error;
        memset(&error, 0, sizeof(error));
        if (!exec_clone_engine_bind ||
            exec_clone_engine_bind(bindings[i].clone, bindings, used, &error) != EXEC_OK) {
            for (uint32_t j = 0; j < owned_count; j++)
                if (exec_free) exec_free(owned[j]);
            free(owned);
            free(owned_sources);
            free(bindings);
            return -POSIX_ENOMEM;
        }
        rebind_imports(bindings[i].clone, bindings[i].source, bindings, used);
        if (bindings[i].clone->memory &&
            native_process_bind_engine_memory(&child->capsule,
                                              bindings[i].clone) != 0) {
            for (uint32_t j = 0; j < owned_count; j++)
                if (exec_free) exec_free(owned[j]);
            free(owned);
            free(owned_sources);
            free(bindings);
            child->capsule.linked_engines = NULL;
            child->capsule.linked_engine_sources = NULL;
            child->capsule.linked_engine_count = 0;
            return -POSIX_EINVAL;
        }
    }
    child->capsule.linked_engines = owned;
    child->capsule.linked_engine_sources = owned_sources;
    child->capsule.linked_engine_count = owned_count;
    for (native_thread_storage *storage = child->capsule.thread_storage; storage; storage = storage->next)
        if (storage->tls_owner)
            storage->tls_owner = mapped_engine(bindings, used, storage->tls_owner);
    /* Remap the child's loaded library engines to their cloned copies. */
    for (uint32_t i = 0; i < child->capsule.loaded_library_count; i++) {
        waste_exec_engine *cloned = mapped_engine(
            bindings, used, child->capsule.loaded_libraries[i].engine);
        if (cloned)
            child->capsule.loaded_libraries[i].engine = cloned;
    }
    for (native_scalar_call *call = child->capsule.initial_thread.scalar_calls; call; call = call->next) {
        call->caller = mapped_engine(bindings, used, call->caller);
        call->target = mapped_engine(bindings, used, call->target);
        if (!call->caller || !call->target) { free(bindings); return -POSIX_EINVAL; }
    }
    free(bindings);
    return 0;
}

static void native_process_notify_exit(native_store *store, native_process *process) {
    native_process *parent = find_process(store, process->ppid);
    if (parent && !parent->zombie) {
        int signal = process->exit_status & 0x7f;
        posix_signal_info info = {.code = signal ? POSIX_CLD_KILLED : POSIX_CLD_EXITED, .pid = process->pid,
            .uid = process->kernel ? process->kernel->real_uid : 0,
            .status = signal ? signal : (process->exit_status >> 8) & 0xff};
        (void)posix_kernel_signal_raise_info(parent->kernel, 17, &info); /* SIGCHLD */
    }
}

int native_store_exit_process(native_store *store, int status) {
    native_process *process = active_process(store);
    if (!process) return -POSIX_EINVAL;
    if (process->pid == 1) return -POSIX_EINVAL;
    if (process->zombie) return 0;
    process->exit_status = (status & 0xff) << 8;
    process->zombie = 1;
    native_process_capsule_stop_threads(&process->capsule);
    process->capsule.pending_transition = NATIVE_PROCESS_TRANSITION_EXIT;
    /* Release file descriptors immediately so that pipe endpoints are freed
     * and readers can observe EOF.  The kernel stays alive for path-node
     * merging at waitpid time; only FDs are closed. */
    posix_kernel_close_all_fds(process->kernel);
    native_process_notify_exit(store, process);
    return 0;
}

int native_store_signal_thread(native_store *store, uint64_t tid, int signal) {
    native_process *process = active_process(store);
    if (!process || signal < 0 || signal > POSIX_SIGNAL_MAX) return -POSIX_EINVAL;
    native_thread_execution *thread = native_process_capsule_find_thread(&process->capsule, tid);
    if (!thread || thread->state == NATIVE_PROCESS_EXITED) return -POSIX_ESRCH;
    /* SIGKILL's action terminates the whole process, even if another thread
     * currently owns a non-preemptible libc mutation scope. */
    posix_signal_info info = {.code = POSIX_SI_TKILL, .pid = process->pid, .uid = process->kernel->real_uid};
    return posix_kernel_thread_signal_raise_info(process->kernel, tid, signal, &info);
}

int native_store_signal_process(native_store *store, int pid, int signal) {
    if (!store || signal < 0 || signal > POSIX_SIGNAL_MAX)
        return -POSIX_EINVAL;
    native_process *process = find_process(store, pid);
    posix_signal_disposition disposition;
    if (!process) return -POSIX_ESRCH;
    /* A null signal queries the allocated PID without changing pending signals,
     * descriptors, waits or lifecycle state. Zombies still exist until reaped. */
    if (signal == 0) return 0;
    if (process->zombie) return -POSIX_ESRCH;
    native_process *sender = active_process(store);
    posix_signal_info info = {.code = POSIX_SI_USER, .pid = sender ? sender->pid : 0,
        .uid = sender && sender->kernel ? sender->kernel->real_uid : 0};
    int raised = posix_kernel_signal_raise_info(process->kernel, signal, &info);
    if (raised) return raised;
    if (posix_kernel_signal_get_disposition(process->kernel, signal,
                                             &disposition) != 0 ||
        disposition != POSIX_SIGNAL_DEFAULT ||
        posix_kernel_signal_default_pending(process->kernel) != signal ||
        (pid == store->active_pid && process->capsule.is_application))
        return 0;
    process->exit_status = signal & 0x7f;
    process->zombie = 1;
    native_process_capsule_stop_threads(&process->capsule);
    process->capsule.pending_transition = NATIVE_PROCESS_TRANSITION_EXIT;
    posix_kernel_close_all_fds(process->kernel);
    native_process_notify_exit(store, process);
    return 0;
}

int native_store_default_signal(void *opaque) {
    native_store *store = opaque;
    native_process *process = active_process(store);
    /* Language-only WAST sandboxes retain their raw syscall probe semantics. */
    return process && process->capsule.is_application ?
        posix_kernel_signal_default_pending(process->kernel) : 0;
}

int native_store_terminate_process(native_store *store, int signal) {
    native_process *process = active_process(store);
    if (!process || signal <= 0 || signal > POSIX_SIGNAL_MAX) return -POSIX_EINVAL;
    process->exit_status = signal & 0x7f;
    process->zombie = 1;
    native_process_capsule_stop_threads(&process->capsule);
    process->capsule.pending_transition = NATIVE_PROCESS_TRANSITION_EXIT;
    posix_kernel_cancel_wait(process->kernel);
    posix_kernel_signal_clear(process->kernel, signal);
    posix_kernel_close_all_fds(process->kernel);
    native_process_notify_exit(store, process);
    return 0;
}

int native_store_signal_foreground(native_store *store, int signal) {
    if (!store || !store->kernel) return -POSIX_EINVAL;
    /* An active detached child may redirect/close every terminal alias. The
     * sandbox's controlling device still belongs to another process kernel. */
    for (int view = -1; view < NATIVE_PROCESS_MAX; view++) {
        const native_process *owner = view >= 0 ? &store->processes[view] : NULL;
        const posix_kernel *kernel = view < 0 ? store->kernel :
            owner->used && !owner->zombie ? owner->kernel : NULL;
        if (!kernel || (view >= 0 && kernel == store->kernel)) continue;
        for (int fd = 0; fd < POSIX_KERNEL_FD_MAX; fd++) {
            posix_ofd *ofd = kernel->fds[fd].ofd;
            if (ofd && ofd->kind == POSIX_OFD_TERMINAL) {
                if (signal < 0 || signal > POSIX_SIGNAL_MAX) return -POSIX_EINVAL;
                /* Delivery can terminate the owner and free its last device
                 * alias. Retain only integer identity across that transition. */
                const int sid = ofd->terminal.controlling_session_id;
                const int pgid = ofd->terminal.foreground_pgid;
                int delivered = 0;
                for (int i = 0; i < NATIVE_PROCESS_MAX; i++) {
                    native_process *process = &store->processes[i];
                    if (!process->used || !process->kernel ||
                        (process->zombie && signal != 0) ||
                        process->kernel->session_id != sid ||
                        posix_kernel_getpgid(process->kernel) != pgid)
                        continue;
                    if (native_store_signal_process(store, process->pid, signal) == 0)
                        delivered++;
                }
                return delivered;
            }
        }
    }
    return native_store_signal_process(store, store->active_pid, signal);
}

int native_store_signal_process_group(native_store *store, int pgid, int signal) {
    int delivered = 0;
    if (!store || pgid <= 0 || signal < 0 || signal > POSIX_SIGNAL_MAX)
        return -POSIX_EINVAL;
    for (int i = 0; i < NATIVE_PROCESS_MAX; i++) {
        native_process *process = &store->processes[i];
        if (!process->used || (process->zombie && signal != 0)) continue;
        if (posix_kernel_getpgid(process->kernel) != pgid) continue;
        /* Signal every live group member even if one member's disposition
         * forces an immediate exit; the exit zombies that process without
         * blocking later members from receiving the same signal. */
        if (native_store_signal_process(store, process->pid, signal) == 0)
            delivered++;
    }
    return delivered;
}

int native_store_wait_process(native_store *store, int pid, int options,
                              int *status_out) {
    native_process *parent = active_process(store);
    if (!parent || !status_out) return -POSIX_EFAULT;
    /* This process model reports exited children. WNOHANG selects a query;
     * recognized stop/continue lifecycle bits do not add those states. */
    if (pid < -1) return -POSIX_EINVAL;
    if (pid == 0) pid = -1; /* single process group in the browser sandbox */
    native_process *candidate = NULL;
    for (int i = 0; i < NATIVE_PROCESS_MAX; i++) {
        native_process *child = &store->processes[i];
        if (!child->used || child->ppid != parent->pid) continue;
        if (pid > 0 && child->pid != pid) continue;
        candidate = child;
        if (child->zombie) break;
    }
    if (!candidate) return -POSIX_ECHILD;
    if (!candidate->zombie) return (options & POSIX_WNOHANG) ? 0 : -POSIX_EAGAIN;
    {
        int merge_status = posix_kernel_merge_paths(parent->kernel,
                                                     candidate->kernel);
        if (merge_status != 0) return merge_status;
    }
    int child_pid = candidate->pid;
    *status_out = candidate->exit_status;
    store->last_wait_pid = child_pid;
    store->last_wait_status = candidate->exit_status;
    native_store_release_process_libraries(store, &candidate->capsule);
    native_process_capsule_destroy(&candidate->capsule);
    posix_kernel_destroy(candidate->kernel);
    memset(candidate, 0, sizeof(*candidate));
    if (store->process_count > 0) store->process_count--;
    return child_pid;
}

int native_store_wait_process_info(native_store *store, int pid, int options,
                                   int *status_out) {
    native_process *parent = active_process(store);
    if (!parent || !status_out) return -POSIX_EFAULT;
    if (pid <= 0) return -POSIX_EINVAL;
    native_process *candidate = NULL;
    for (int i = 0; i < NATIVE_PROCESS_MAX; i++) {
        native_process *child = &store->processes[i];
        if (!child->used || child->ppid != parent->pid || child->pid != pid)
            continue;
        candidate = child;
        break;
    }
    if (!candidate) return -POSIX_ECHILD;
    if (!candidate->zombie) return (options & POSIX_WNOHANG) ? 0 : -POSIX_EAGAIN;
    *status_out = candidate->exit_status;
    return candidate->pid;
}

int native_thread_atomic_remaining(const native_thread_execution *thread,
        const posix_kernel *kernel, uint64_t *remaining) {
    if (thread->atomic_state != NATIVE_ATOMIC_WAITING || !thread->atomic_has_deadline) return 0;
    uint64_t now;
    int clock = thread->atomic_clock == WASTE_WAIT_CLOCK_REALTIME ?
        POSIX_CLOCK_REALTIME : POSIX_CLOCK_MONOTONIC;
    if (posix_kernel_clock_now(kernel, clock, &now)) return 0;
    *remaining = thread->atomic_deadline > now ? thread->atomic_deadline - now : 0;
    return 1;
}

int native_thread_atomic_ready(native_thread_execution *thread, const posix_kernel *kernel) {
    if (thread->atomic_state != NATIVE_ATOMIC_WAITING) return 1;
    if (thread->atomic_kind == NATIVE_WORD_WAIT_LOADER) return 0;
    uint8_t bytes[8];
    exec_error error = {0};
    if (!thread->atomic_memory || exec_memory_read(thread->atomic_memory,
            thread->atomic_address, bytes, thread->atomic_width, &error) != EXEC_OK) {
        thread->atomic_state = NATIVE_ATOMIC_INVALID;
        thread->atomic_memory = NULL;
        return 1;
    }
    if (thread->atomic_has_deadline) {
        uint64_t remaining;
        if (!native_thread_atomic_remaining(thread, kernel, &remaining)) {
            thread->atomic_state = NATIVE_ATOMIC_CLOCK_FAILED;
            return 1;
        }
        if (!remaining) {
            thread->atomic_state = NATIVE_ATOMIC_TIMED_OUT;
            return 1;
        }
    }
    return 0;
}

exec_status native_store_atomic_wait(void *opaque, const waste_exec_engine *caller,
        exec_memory *memory, uint64_t address, uint64_t expected, uint32_t width,
        int64_t timeout, uint32_t *result, exec_error *error) {
    native_store *store = opaque;
    native_process *process = active_process(store);
    native_thread_execution *thread = process ? native_process_capsule_thread(&process->capsule) : NULL;
    if (!thread || !caller || !memory || (width != 4 && width != 8) ||
        caller->execution_control != &store->execution_control ||
        (memory->atomic_control && memory->atomic_control != &store->execution_control))
        return exec_fail(error, EXEC_ERROR_UNSUPPORTED, "atomic wait scheduler mismatch");
    if (thread->mutation_depth)
        return exec_fail(error, EXEC_ERROR_TRAP, "atomic wait during libc mutation");
    memory->atomic_control = &store->execution_control;
    /* A signal callback is a new invocation, even when it names the suspended
     * thread's word. It must not consume or replace that invocation's wait. */
    if (store->execution_control.synchronous_callbacks) {
        uint8_t bytes[8];
        exec_status status = exec_memory_read(memory, address, bytes, width, error);
        if (status != EXEC_OK) return status;
        if (load_le(bytes, 0, width) != expected) { *result = 1; return EXEC_OK; }
        if (!timeout) { *result = 2; return EXEC_OK; }
        return exec_fail(error, EXEC_ERROR_UNSUPPORTED, "atomic wait in synchronous callback");
    }
    if (thread->atomic_state != NATIVE_ATOMIC_IDLE && thread->atomic_kind != NATIVE_WORD_WAIT_WASM)
        return exec_fail(error, EXEC_ERROR_TRAP, "stale atomic wait kind");
    if (thread->atomic_state == NATIVE_ATOMIC_CLOCK_FAILED)
        return exec_fail(error, EXEC_ERROR_UNSUPPORTED, "atomic wait monotonic clock unavailable");
    if (thread->atomic_state == NATIVE_ATOMIC_INVALID)
        return exec_fail(error, EXEC_ERROR_TRAP, "atomic wait mapping invalidated");
    if (thread->atomic_state != NATIVE_ATOMIC_IDLE) {
        if (thread->atomic_memory != memory || thread->atomic_address != address ||
            thread->atomic_width != width)
            return exec_fail(error, EXEC_ERROR_TRAP, "stale atomic wait continuation");
        (void)native_thread_atomic_ready(thread, process->kernel);
        if (thread->atomic_state == NATIVE_ATOMIC_NOTIFIED || thread->atomic_state == NATIVE_ATOMIC_TIMED_OUT) {
            *result = thread->atomic_state == NATIVE_ATOMIC_NOTIFIED ? 0 : 2;
            thread->atomic_state = NATIVE_ATOMIC_IDLE;
            thread->atomic_memory = NULL;
            return EXEC_OK;
        }
    } else {
        uint8_t bytes[8];
        exec_status status = exec_memory_read(memory, address, bytes, width, error);
        if (status != EXEC_OK) return status;
        if (load_le(bytes, 0, width) != expected) { *result = 1; return EXEC_OK; }
        if (!timeout) { *result = 2; return EXEC_OK; }
        if (timeout > 0 && !process->kernel->clock_now)
            return exec_fail(error, EXEC_ERROR_UNSUPPORTED, "atomic wait monotonic clock unavailable");
        thread->atomic_memory = memory;
        thread->atomic_address = address;
        thread->atomic_expected = expected;
        thread->atomic_width = (uint8_t)width;
        thread->atomic_kind = NATIVE_WORD_WAIT_WASM;
        thread->atomic_clock = WASTE_WAIT_CLOCK_MONOTONIC;
        thread->atomic_has_deadline = timeout > 0;
        uint64_t now = timeout > 0 ? process->kernel->clock_now(process->kernel->clock_data) : 0;
        thread->atomic_deadline = timeout > 0 && (uint64_t)timeout <= UINT64_MAX - now ?
            now + (uint64_t)timeout : UINT64_MAX;
        thread->atomic_state = NATIVE_ATOMIC_WAITING;
    }
    if (thread->atomic_state == NATIVE_ATOMIC_INVALID)
        return exec_fail(error, EXEC_ERROR_TRAP, "atomic wait mapping invalidated");
    /* Caught handlers may run on a parked application thread without completing
     * the language-level wait. Its only successful results remain notification,
     * mismatch and timeout. Nonlocal exit abandons this activation's interest. */
    if (process->capsule.is_application && store->execution_control.signal_deliver &&
        posix_kernel_signal_unmasked_pending(process->kernel)) {
        exec_status delivered = store->execution_control.signal_deliver(
            store->execution_control.signal_context, caller, error);
        if (delivered != EXEC_OK) {
            thread->atomic_state = NATIVE_ATOMIC_IDLE;
            thread->atomic_memory = NULL;
            return delivered;
        }
    }
    error->status = EXEC_YIELD;
    error->yield_reason = EXEC_YIELD_ATOMIC_WAIT;
    return EXEC_YIELD;
}

static exec_status word_wait_result(native_thread_execution *thread,
        int32_t value, int32_t *result) {
    thread->atomic_state = NATIVE_ATOMIC_IDLE;
    thread->atomic_memory = NULL;
    *result = value;
    return EXEC_OK;
}

exec_status native_store_wait_word(native_store *store, const waste_exec_engine *caller,
        exec_memory *memory, uint32_t address, uint32_t expected, int clock,
        uint64_t deadline, int32_t *result, exec_error *error) {
    native_process *process = store ? active_process(store) : NULL;
    native_thread_execution *thread = process ? native_process_capsule_thread(&process->capsule) : NULL;
    *result = -POSIX_ENOSYS;
    if (!caller || !memory) { *result = -POSIX_EFAULT; return EXEC_OK; }
    if (!thread || caller->execution_control != &store->execution_control ||
        (memory->atomic_control && memory->atomic_control != &store->execution_control)) return EXEC_OK;
    if (native_thread_cancellation_pending(thread) && thread->cancel_waiting) {
        if (thread->atomic_state != NATIVE_ATOMIC_IDLE && thread->atomic_kind == NATIVE_WORD_WAIT_LIBC)
            return word_wait_result(thread, -POSIX_ECANCELED, result);
        *result = -POSIX_ECANCELED;
        return EXEC_OK;
    }
    if (thread->mutation_depth)
        return exec_fail(error, EXEC_ERROR_TRAP, "word wait during libc mutation");
    if ((address & 3u) || clock < WASTE_WAIT_CLOCK_NONE || clock > WASTE_WAIT_CLOCK_REALTIME ||
        (clock == WASTE_WAIT_CLOCK_NONE && deadline)) {
        *result = -POSIX_EINVAL;
        return EXEC_OK;
    }
    int synchronous = store->execution_control.synchronous_callbacks != 0;
    if (!synchronous && thread->atomic_state != NATIVE_ATOMIC_IDLE) {
        if (thread->atomic_kind != NATIVE_WORD_WAIT_LIBC) { *result = -POSIX_EBUSY; return EXEC_OK; }
        if (thread->atomic_state == NATIVE_ATOMIC_INVALID)
            return word_wait_result(thread, -POSIX_EFAULT, result);
        if (thread->atomic_memory != memory || thread->atomic_address != address ||
            thread->atomic_expected != expected || thread->atomic_clock != clock ||
            thread->atomic_deadline != deadline) { *result = -POSIX_EBUSY; return EXEC_OK; }
        (void)native_thread_atomic_ready(thread, process->kernel);
        if (thread->atomic_state == NATIVE_ATOMIC_INVALID)
            return word_wait_result(thread, -POSIX_EFAULT, result);
        if (thread->atomic_state == NATIVE_ATOMIC_CLOCK_FAILED)
            return word_wait_result(thread, -POSIX_ENOSYS, result);
        if (thread->atomic_state == NATIVE_ATOMIC_NOTIFIED)
            return word_wait_result(thread, 0, result);
        if (thread->atomic_state == NATIVE_ATOMIC_TIMED_OUT)
            return word_wait_result(thread, -POSIX_ETIMEDOUT, result);
    } else {
        uint8_t bytes[4];
        exec_error access_error = {0};
        exec_status status = exec_memory_read(memory, address, bytes, sizeof(bytes), &access_error);
        if (status != EXEC_OK) {
            if (status != EXEC_ERROR_TRAP) { if (error) *error = access_error; return status; }
            *result = -POSIX_EFAULT;
            return EXEC_OK;
        }
        if ((uint32_t)load_le(bytes, 0, 4) != expected) { *result = -POSIX_EAGAIN; return EXEC_OK; }
        if (clock != WASTE_WAIT_CLOCK_NONE) {
            uint64_t now;
            int status = posix_kernel_clock_now(process->kernel,
                clock == WASTE_WAIT_CLOCK_REALTIME ? POSIX_CLOCK_REALTIME : POSIX_CLOCK_MONOTONIC, &now);
            if (status) { *result = status; return EXEC_OK; }
            if (now >= deadline) { *result = -POSIX_ETIMEDOUT; return EXEC_OK; }
        }
        if (synchronous) { *result = -POSIX_ENOSYS; return EXEC_OK; }
        memory->atomic_control = &store->execution_control;
        thread->atomic_memory = memory;
        thread->atomic_address = address;
        thread->atomic_expected = expected;
        thread->atomic_width = 4;
        thread->atomic_kind = NATIVE_WORD_WAIT_LIBC;
        thread->atomic_clock = (uint8_t)clock;
        thread->atomic_has_deadline = clock != WASTE_WAIT_CLOCK_NONE;
        thread->atomic_deadline = deadline;
        thread->atomic_state = NATIVE_ATOMIC_WAITING;
    }
    /* Claim interruption only when this import runs. Readiness checks never
     * consume a process signal on behalf of an evaluator not yet selected.
     * A notification/timeout already committed above wins this race. */
    if (posix_kernel_signal_interrupt(process->kernel))
        return word_wait_result(thread, -POSIX_EINTR, result);
    error->status = EXEC_YIELD;
    error->yield_reason = EXEC_YIELD_ATOMIC_WAIT;
    return EXEC_YIELD;
}

exec_status native_store_wake_word(native_store *store, exec_memory *memory,
        uint32_t address, uint32_t count, int32_t *result, exec_error *error) {
    if (!memory) { *result = -POSIX_EFAULT; return EXEC_OK; }
    if (!store) { *result = -POSIX_ENOSYS; return EXEC_OK; }
    if (address & 3u) { *result = -POSIX_EINVAL; return EXEC_OK; }
    uint8_t bytes[4];
    exec_error access_error = {0};
    exec_status status = exec_memory_read(memory, address, bytes, sizeof(bytes), &access_error);
    if (status != EXEC_OK) {
        if (status != EXEC_ERROR_TRAP) { if (error) *error = access_error; return status; }
        *result = -POSIX_EFAULT;
        return EXEC_OK;
    }
    uint32_t notified;
    status = native_store_atomic_notify(store, memory, address, count, &notified, error);
    if (status == EXEC_ERROR_UNSUPPORTED) { *result = -POSIX_ENOSYS; return EXEC_OK; }
    if (status != EXEC_OK) return status;
    *result = (int32_t)notified;
    return EXEC_OK;
}

exec_status native_store_atomic_notify(void *opaque, exec_memory *memory,
        uint64_t address, uint32_t count, uint32_t *result, exec_error *error) {
    native_store *store = opaque;
    *result = 0;
    if (memory->atomic_control && memory->atomic_control != &store->execution_control)
        return exec_fail(error, EXEC_ERROR_UNSUPPORTED, "atomic notify scheduler mismatch");
    exec_memory_page *page = memory->page_data[address / EXEC_PAGE_SIZE];
    for (int i = 0; i < NATIVE_PROCESS_MAX && *result < count; i++) {
        native_process *process = &store->processes[i];
        if (!process->used || process->zombie) continue;
        for (native_thread_execution *thread = &process->capsule.initial_thread;
             thread && *result < count; thread = thread->next) {
            if (thread->state == NATIVE_PROCESS_EXITED || thread->atomic_state != NATIVE_ATOMIC_WAITING)
                continue;
            if (thread->atomic_kind == NATIVE_WORD_WAIT_LOADER) continue;
            (void)native_thread_atomic_ready(thread, process->kernel);
            if (thread->atomic_state != NATIVE_ATOMIC_WAITING) continue;
            exec_memory *other = thread->atomic_memory;
            int same = other == memory && thread->atomic_address == address;
            if (!same && page && page->shared && address % EXEC_PAGE_SIZE == thread->atomic_address % EXEC_PAGE_SIZE)
                same = other->page_data[thread->atomic_address / EXEC_PAGE_SIZE] == page;
            if (!same) continue;
            thread->atomic_state = NATIVE_ATOMIC_NOTIFIED;
            (*result)++;
        }
    }
    return EXEC_OK;
}

void native_store_atomic_invalidate(void *opaque, exec_memory *memory,
        uint64_t address, uint64_t length) {
    native_store *store = opaque;
    for (int i = 0; i < NATIVE_PROCESS_MAX; i++) {
        native_process *process = &store->processes[i];
        if (!process->used) continue;
        for (native_thread_execution *thread = &process->capsule.initial_thread; thread; thread = thread->next) {
            if (thread->atomic_state == NATIVE_ATOMIC_IDLE || thread->atomic_memory != memory) continue;
            uint64_t at = thread->atomic_address;
            if (at >= address && at - address < length) {
                thread->atomic_state = NATIVE_ATOMIC_INVALID;
                thread->atomic_memory = NULL;
            }
        }
    }
}

/* Borrowed result storage must never write into a new mapping at the same
 * address. Permission changes are revalidated at completion; only mapping
 * replacement/removal retires this captured identity. */
void native_store_scalar_invalidate(void *opaque, exec_memory *memory,
        uint64_t address, uint64_t length) {
    native_store *store = opaque;
    if (!store || !memory || !length) return;
    for (int i = 0; i < NATIVE_PROCESS_MAX; i++) {
        native_process_capsule *capsule = &store->processes[i].capsule;
        if (!store->processes[i].used || !capsule->scalar_call_count) continue;
        for (native_thread_execution *thread = &capsule->initial_thread;
             thread; thread = thread->next) {
            for (native_scalar_call *call = thread->scalar_calls; call; call = call->next) {
                if (!call->caller || !call->result_type || call->caller->memory != memory) continue;
                uint64_t at = call->result;
                unsigned width = call->result_type == WASTE_SCALAR_I64 ||
                                 call->result_type == WASTE_SCALAR_F64 ? 8 : 4;
                if (at >= address ? at - address < length : address - at < width)
                    call->result_invalid = 1;
            }
        }
    }
}
