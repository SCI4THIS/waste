#include "guest_posix.h"
#include "runtime_internal.h"
#include "lib/include/kernel.h"
#include "lib/include/select.h"
#include "lib/include/path.h"
#include "lib/include/sys/mman.h"
#include "../vfs/usr/include/waste/abi/resource.h"
#include "../vfs/usr/include/waste/abi/thread.h"
#include "../vfs/usr/include/waste/abi/spawn.h"
#include "../vfs/usr/include/waste/abi/memory.h"
#include "../vfs/usr/include/waste/abi/io.h"
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include <stdio.h>

_Static_assert(WASTE_THREAD_MAX == POSIX_KERNEL_THREAD_MAX, "shared-v1 thread bound");

static void guest_platform_trace(native_store *store, const char *event) {
    if (store && store->guest_platform && store->guest_platform->trace)
        store->guest_platform->trace(store->guest_platform_data, event);
}
static int32_t guest_platform_open(native_store *store, const char *path, size_t length, int32_t flags, int32_t mode) {
    return store && store->guest_platform && store->guest_platform->open ?
        store->guest_platform->open(store->guest_platform_data, path, length, flags, mode) : -POSIX_ENOSYS;
}
static int32_t guest_platform_close(native_store *store, int32_t fd) {
    return store && store->guest_platform && store->guest_platform->close ?
        store->guest_platform->close(store->guest_platform_data, fd) : -POSIX_ENOSYS;
}
static int32_t guest_platform_read(native_store *store, int32_t fd, void *bytes, uint32_t length) {
    return store && store->guest_platform && store->guest_platform->read ?
        store->guest_platform->read(store->guest_platform_data, fd, bytes, length) : -POSIX_ENOSYS;
}
static int32_t guest_platform_write(native_store *store, int32_t fd, const void *bytes, uint32_t length) {
    return store && store->guest_platform && store->guest_platform->write ?
        store->guest_platform->write(store->guest_platform_data, fd, bytes, length) : -POSIX_ENOSYS;
}

static int guest_posix_cancellation_wait_pending(native_store *store) {
    if (!store || !store->kernel) return 0;
    native_process_capsule *capsule = native_store_active_capsule(store);
    native_thread_execution *thread = capsule ? native_process_capsule_thread(capsule) : NULL;
    return native_thread_cancellation_pending(thread) && thread->cancel_waiting;
}

static void guest_posix_le32(uint8_t *bytes, uint32_t value) {
    bytes[0] = (uint8_t)value;
    bytes[1] = (uint8_t)(value >> 8);
    bytes[2] = (uint8_t)(value >> 16);
    bytes[3] = (uint8_t)(value >> 24);
}

static void guest_posix_le64(uint8_t *bytes, uint64_t value) {
    guest_posix_le32(bytes, (uint32_t)value);
    guest_posix_le32(bytes + 4, (uint32_t)(value >> 32));
}

/* ---- POSIX stub helpers ---- */

exec_status guest_posix_memory(const waste_exec_engine *caller,
                                       exec_memory **memory_out,
                                       exec_error *error) {
    if (caller->memory) {
        *memory_out = caller->memory;
        return EXEC_OK;
    }
    error->status = EXEC_ERROR_NOT_FOUND;
    snprintf(error->message, sizeof(error->message),
             "POSIX host call: caller has no memory");
    return error->status;
}

int guest_posix_read_guest(exec_memory *memory, uint32_t offset,
                                   void *destination, size_t length) {
    exec_error error = {0};
    return memory && exec_memory_read(memory, offset, destination, length,
                                      &error) == EXEC_OK;
}

static int guest_posix_write_guest(exec_memory *memory, uint32_t offset,
                                    const void *source, size_t length) {
    exec_error error = {0};
    return memory && exec_memory_write(memory, offset, source, length,
                                       &error) == EXEC_OK;
}

exec_status guest_posix_result(int32_t value, wasm_value *results,
                                       int *result_count) {
    results[0].type = WASM_VALTYPE_I32;
    results[0].i32 = value;
    *result_count = 1;
    return EXEC_OK;
}

static void guest_posix_set_errno(native_store *store,
                                   const waste_exec_engine *caller, int value);

static int guest_posix_sync_file_range(native_store *store,
        native_process_capsule *capsule, uint64_t address, uint64_t length,
        int require_file_coverage, exec_error *error);

typedef struct {
    native_store *store;
    native_process_capsule *capsule;
    uint64_t address, length;
    int status;
} guest_mapping_commit;

static exec_status guest_posix_mapping_commit(void *context, exec_error *error) {
    guest_mapping_commit *commit = context;
    commit->status = guest_posix_sync_file_range(commit->store, commit->capsule,
        commit->address, commit->length, 0, error);
    if (commit->status < 0)
        return exec_fail(error, EXEC_ERROR_UNSUPPORTED, "file mapping writeback failed");
    return EXEC_OK;
}

static exec_status guest_posix_mmap(void *data, const wasm_value *args,
                                     int arg_count, wasm_value *results,
                                     int *result_count, exec_error *error,
                                     const waste_exec_engine *caller) {
    (void)error;
    native_store *store = (native_store *)data;
    native_process_capsule *capsule;
    uint64_t address;
    uint64_t mapped_address = 0;
    uint8_t flags;
    uint8_t requested_protection;
    uint64_t file_size = 0;
    posix_file_object *file_object = NULL;
    uint64_t requested_length;
    exec_memory_page **backing = NULL;
    uint64_t pages = 0;
    int file_writable = 0;
    int status;
    if (!store || arg_count != 6 || !args[1].i32 || args[5].i64 < 0 ||
        (args[5].i64 % EXEC_PAGE_SIZE) != 0 ||
        (args[2].i32 & ~(PROT_READ | PROT_WRITE | PROT_EXEC)) ||
        !!(args[3].i32 & MAP_SHARED) == !!(args[3].i32 & MAP_PRIVATE) ||
        args[3].i32 & ~(MAP_SHARED | MAP_PRIVATE | MAP_ANONYMOUS |
                        MAP_FIXED_NOREPLACE | MAP_FIXED | MAP_NORESERVE) ||
        ((args[3].i32 & MAP_FIXED) && (args[3].i32 & MAP_FIXED_NOREPLACE)) ||
        ((args[3].i32 & (MAP_FIXED | MAP_FIXED_NOREPLACE)) && !args[0].i32)) {
        guest_posix_set_errno(store, caller, POSIX_EINVAL);
        return guest_posix_result(-1, results, result_count);
    }
    if ((args[3].i32 & MAP_ANONYMOUS) != 0 && args[4].i32 != -1) {
        guest_posix_set_errno(store, caller, POSIX_EINVAL);
        return guest_posix_result(-1, results, result_count);
    }
    if ((args[3].i32 & MAP_ANONYMOUS) == 0 && args[4].i32 < 0) {
        guest_posix_set_errno(store, caller, POSIX_EBADF);
        return guest_posix_result(-1, results, result_count);
    }
    requested_length = (uint32_t)args[1].i32;
    pages = (requested_length + EXEC_PAGE_SIZE - 1) / EXEC_PAGE_SIZE;
    address = (uint32_t)args[0].i32;
    flags = (args[3].i32 & MAP_SHARED) ? EXEC_MEMORY_MAPPING_SHARED : 0;
    if (args[3].i32 & MAP_FIXED_NOREPLACE) flags |= EXEC_MEMORY_MAPPING_FIXED_NOREPLACE;
    if (args[3].i32 & MAP_FIXED) flags |= EXEC_MEMORY_MAPPING_REPLACE;
    if (args[3].i32 & MAP_NORESERVE) flags |= EXEC_MEMORY_MAPPING_NORESERVE;
    requested_protection = (uint8_t)args[2].i32;
    capsule = native_store_active_capsule(store);
    status = native_process_capsule_mmap_location(capsule, address, requested_length,
        requested_protection, flags, &mapped_address);
    if (status || mapped_address > UINT32_MAX) {
        if (!status) status = -POSIX_ENOMEM;
        goto failed;
    }
    if (!(args[3].i32 & MAP_ANONYMOUS)) {
        status = posix_kernel_file_retain(store->kernel, args[4].i32, &file_object, &file_writable);
        if (status) goto failed;
        file_size = file_object->data_capacity;
        if ((flags & EXEC_MEMORY_MAPPING_SHARED) &&
            (requested_protection & EXEC_MEMORY_PROT_WRITE) && !file_writable) {
            status = -POSIX_EACCES;
            goto failed;
        }
    }
    {
        const exec_memory *memory = capsule && capsule->engine ? capsule->engine->memory : NULL;
        uint64_t first_page = mapped_address / EXEC_PAGE_SIZE;
        uint64_t added_virtual = pages;
        uint64_t added_resident = (file_object || (flags & EXEC_MEMORY_MAPPING_SHARED)) ? pages : 0;
        if (memory && (flags & EXEC_MEMORY_MAPPING_REPLACE)) {
            added_virtual = 0;
            for (uint64_t p = first_page; p < first_page + pages; p++)
                if (!exec_memory_page_is_mapped(memory, p)) added_virtual++;
            if (added_resident) {
                added_resident = 0;
                for (uint64_t p = first_page; p < first_page + pages; p++)
                    if (p >= memory->pages || !memory->page_data || !memory->page_data[p])
                        added_resident++;
            }
        }
        if (exec_memory_check_resource_limits(memory, 0, added_virtual, added_resident) != 0) {
            status = -POSIX_ENOMEM;
            goto failed;
        }
    }
    if (file_object || (flags & EXEC_MEMORY_MAPPING_SHARED)) {
        if (pages > SIZE_MAX / sizeof(*backing)) { status = -POSIX_ENOMEM; goto failed; }
        backing = calloc((size_t)pages, sizeof(*backing));
        if (!backing) { status = -POSIX_ENOMEM; goto failed; }
        for (uint64_t page = 0; page < pages; page++) {
            uint64_t file_offset = (uint64_t)args[5].i64 + page * EXEC_PAGE_SIZE;
            if (file_object && (flags & EXEC_MEMORY_MAPPING_SHARED)) {
                status = native_store_shared_file_page(store, file_object, file_offset, &backing[page]);
                if (status) goto failed;
            } else {
                backing[page] = exec_memory_page_allocate(store->execution_control.resources);
                if (!backing[page]) { status = -POSIX_ENOMEM; goto failed; }
                backing[page]->shared = !!(flags & EXEC_MEMORY_MAPPING_SHARED);
                if (file_object && file_offset < file_size) {
                    size_t count = file_size - file_offset < EXEC_PAGE_SIZE ?
                        (size_t)(file_size - file_offset) : EXEC_PAGE_SIZE;
                    status = posix_kernel_file_read_at(store->kernel, args[4].i32,
                        file_offset, backing[page]->bytes, count);
                    if (status != (int)count) { if (status >= 0) status = -POSIX_EIO; goto failed; }
                }
            }
        }
    }
    guest_mapping_commit commit = {store, capsule, mapped_address, pages * EXEC_PAGE_SIZE, 0};
    status = native_process_capsule_mmap_backing_range(capsule, address, requested_length,
        requested_protection, flags, backing, file_object, (uint64_t)args[5].i64,
        file_writable, (flags & EXEC_MEMORY_MAPPING_REPLACE) ? guest_posix_mapping_commit : NULL,
        &commit, &mapped_address);
    if (status) {
        if (commit.status < 0) status = commit.status;
        goto failed;
    }
    if (file_object && (flags & EXEC_MEMORY_MAPPING_SHARED))
        posix_kernel_file_zero_view_tails(file_object, (uint64_t)args[5].i64, pages * EXEC_PAGE_SIZE);
    /* Commit consumed every incoming page and the retained inode reference. */
    free(backing);
    return guest_posix_result((int32_t)mapped_address, results, result_count);
failed:
    if (backing) for (uint64_t page = 0; page < pages; page++) exec_memory_page_release(backing[page]);
    free(backing);
    posix_kernel_file_release(file_object);
    guest_posix_set_errno(store, caller, status < 0 ? -status : POSIX_EINVAL);
    return guest_posix_result(-1, results, result_count);
}

static int guest_posix_sync_file_range(native_store *store,
                                        native_process_capsule *capsule,
                                        uint64_t address, uint64_t length,
                                        int require_file_coverage,
                                        exec_error *error) {
    exec_memory *memory = capsule && capsule->engine ?
        capsule->engine->memory : NULL;
    uint64_t end;
    uint8_t page[EXEC_PAGE_SIZE];
    if (!store || !memory || !length || address > UINT64_MAX - length)
        return -POSIX_EFAULT;
    end = address + length;
    if (require_file_coverage) {
        uint64_t cursor = address;
        while (cursor < end) {
            native_process_file_mapping *covering = NULL;
            for (uint32_t i = 0; i < capsule->file_mapping_count; i++) {
                native_process_file_mapping *candidate =
                    &capsule->file_mappings[i];
                if (candidate->address <= cursor &&
                    cursor < candidate->address + candidate->length) {
                    covering = candidate;
                    break;
                }
            }
            if (!covering) return -POSIX_ENOMEM;
            cursor = covering->address + covering->length < end ?
                covering->address + covering->length : end;
        }
    }
    for (uint32_t i = 0; i < capsule->file_mapping_count; i++) {
        native_process_file_mapping *mapping = &capsule->file_mappings[i];
        uint64_t file_size = mapping->file_object ?
            (uint64_t)mapping->file_object->data_capacity : 0;
        uint64_t mapping_end = mapping->address + mapping->length;
        uint64_t cursor = mapping->address > address ?
            mapping->address : address;
        uint64_t overlap_end = mapping_end < end ? mapping_end : end;
        if (!mapping->shared || cursor >= overlap_end) continue;
        /* A mapping may extend beyond EOF, including after truncation. Its
         * partial page is accessible, but non-file bytes never grow the inode
         * through writeback. Wholly absent pages need no flush or read. */
        if (mapping->file_offset >= file_size) continue;
        uint64_t file_length = file_size - mapping->file_offset;
        if (file_length < mapping->length &&
            overlap_end > mapping->address + file_length)
            overlap_end = mapping->address + file_length;
        while (cursor < overlap_end) {
            uint64_t page_index = cursor / EXEC_PAGE_SIZE;
            size_t in_page = (size_t)(cursor % EXEC_PAGE_SIZE);
            size_t chunk = EXEC_PAGE_SIZE - in_page;
            int status;
            if ((uint64_t)chunk > overlap_end - cursor)
                chunk = (size_t)(overlap_end - cursor);
            if (!exec_memory_page_is_dirty(memory, page_index)) {
                cursor += chunk;
                continue;
            }
            if (exec_memory_read_backing(memory, cursor, page, chunk, error) !=
                EXEC_OK)
                return -POSIX_EFAULT;
            /* Access permissions were checked when writable shared access was
             * admitted by mmap/mprotect. This view may itself be read-only:
             * a writable alias can dirty the same inode backing page. */
            status = posix_kernel_file_write_object(
                store->kernel, mapping->file_object,
                mapping->file_offset + cursor - mapping->address,
                page, chunk);
            if (status != (int)chunk)
                return status < 0 ? status : -POSIX_EINVAL;
            if (in_page == 0 && chunk == EXEC_PAGE_SIZE &&
                exec_memory_clear_dirty_pages(
                    memory, page_index, 1, error) != EXEC_OK)
                return -POSIX_EFAULT;
            cursor += chunk;
        }
    }
    return 0;
}

static exec_status guest_posix_munmap(void *data, const wasm_value *args,
                                       int arg_count, wasm_value *results,
                                       int *result_count, exec_error *error,
                                       const waste_exec_engine *caller) {
    native_store *store = (native_store *)data;
    native_process_capsule *capsule;
    uint64_t length;
    int status;
    if (!store || arg_count != 2 || !args[1].i32 ||
        ((uint32_t)args[0].i32 % EXEC_PAGE_SIZE) != 0) {
        guest_posix_set_errno(store, caller, POSIX_EINVAL);
        return guest_posix_result(-1, results, result_count);
    }
    length = ((uint64_t)(uint32_t)args[1].i32 + EXEC_PAGE_SIZE - 1) /
             EXEC_PAGE_SIZE * EXEC_PAGE_SIZE;
    capsule = native_store_active_capsule(store);
    status = guest_posix_sync_file_range(
        store, capsule, (uint32_t)args[0].i32, length, 0, error);
    if (status < 0) {
        guest_posix_set_errno(store, caller, -status);
        return guest_posix_result(-1, results, result_count);
    }
    status = native_process_capsule_munmap_range(
        capsule, (uint32_t)args[0].i32, length);
    if (status < 0) guest_posix_set_errno(store, caller, -status);
    return guest_posix_result(status < 0 ? -1 : 0, results, result_count);
}

static exec_status guest_posix_msync(void *data, const wasm_value *args,
                                      int arg_count, wasm_value *results,
                                      int *result_count, exec_error *error,
                                      const waste_exec_engine *caller) {
    native_store *store = (native_store *)data;
    native_process_capsule *capsule;
    int status;
    if (!store || arg_count != 3 || !args[1].i32 ||
        ((uint32_t)args[0].i32 % EXEC_PAGE_SIZE) != 0 ||
        args[2].i32 != MS_SYNC) {
        guest_posix_set_errno(store, caller, POSIX_EINVAL);
        return guest_posix_result(-1, results, result_count);
    }
    capsule = native_store_active_capsule(store);
    status = guest_posix_sync_file_range(
        store, capsule, (uint32_t)args[0].i32,
        ((uint64_t)(uint32_t)args[1].i32 + EXEC_PAGE_SIZE - 1) /
            EXEC_PAGE_SIZE * EXEC_PAGE_SIZE, 1, error);
    if (status < 0) {
        guest_posix_set_errno(store, caller, -status);
        return guest_posix_result(-1, results, result_count);
    }
    return guest_posix_result(0, results, result_count);
}

static exec_status guest_posix_mprotect(void *data, const wasm_value *args,
                                         int arg_count, wasm_value *results,
                                         int *result_count, exec_error *error,
                                         const waste_exec_engine *caller) {
    native_store *store = (native_store *)data;
    (void)error;
    if (!store || arg_count != 3 || !args[1].i32 ||
        (args[2].i32 & ~(PROT_READ | PROT_WRITE | PROT_EXEC))) {
        guest_posix_set_errno(store, caller, POSIX_EINVAL);
        return guest_posix_result(-1, results, result_count);
    }
    if ((args[2].i32 & PROT_WRITE) != 0) {
        native_process_capsule *capsule = native_store_active_capsule(store);
        uint64_t address = (uint32_t)args[0].i32;
        uint64_t end = address + (uint32_t)args[1].i32;
        for (uint32_t i = 0; capsule && i < capsule->file_mapping_count; i++) {
            native_process_file_mapping *mapping =
                &capsule->file_mappings[i];
            uint64_t mapping_end = mapping->address + mapping->length;
            if (mapping->shared && !mapping->writable &&
                mapping->address < end && address < mapping_end) {
                guest_posix_set_errno(store, caller, POSIX_EACCES);
                return guest_posix_result(-1, results, result_count);
            }
        }
    }
    int status = native_process_capsule_mprotect_range(
        native_store_active_capsule(store), (uint32_t)args[0].i32,
        (uint32_t)args[1].i32, (uint8_t)args[2].i32);
    if (status < 0) guest_posix_set_errno(store, caller, -status);
    return guest_posix_result(status < 0 ? -1 : 0, results, result_count);
}

static exec_status guest_posix_posix_madvise(void *data, const wasm_value *args,
                                            int arg_count, wasm_value *results,
                                            int *result_count, exec_error *error,
                                            const waste_exec_engine *caller) {
    native_store *store = (native_store *)data;
    (void)error;
    (void)caller;
    if (!store || arg_count != 3)
        return guest_posix_result(POSIX_EINVAL, results, result_count);
    int status = native_process_capsule_advise_range(
        native_store_active_capsule(store), (uint32_t)args[0].i32,
        (uint32_t)args[1].i32, args[2].i32);
    /* POSIX returns the error number directly and leaves errno unchanged. */
    return guest_posix_result(-status, results, result_count);
}

static exec_status guest_posix_getpid(void *data, const wasm_value *args,
                                       int arg_count, wasm_value *results,
                                       int *result_count, exec_error *error,
                                       const waste_exec_engine *caller) {
    (void)args; (void)caller; (void)error;
    if (arg_count != 0) return guest_posix_result(-POSIX_EINVAL, results, result_count);
    return guest_posix_result(native_store_getpid((native_store *)data),
                               results, result_count);
}

static exec_status guest_posix_getppid(void *data, const wasm_value *args,
                                        int arg_count, wasm_value *results,
                                        int *result_count, exec_error *error,
                                        const waste_exec_engine *caller) {
    (void)args; (void)caller; (void)error;
    if (arg_count != 0) return guest_posix_result(-POSIX_EINVAL, results, result_count);
    return guest_posix_result(native_store_getppid((native_store *)data),
                               results, result_count);
}

/* Internal helper invocations from host POSIX adapters run synchronously
 * inside an active guest syscall and must never yield to the JS pump. */
static exec_status guest_posix_invoke_sync(exec_execution_control *control,
        waste_exec_engine *target, uint32_t function,
        const wasm_value *args, int arg_count, wasm_value *results,
        int *result_count, exec_error *error) {
    uint64_t quantum = control ? control->pump_quantum_ns : 0;
    if (control) {
        control->pump_quantum_ns = 0;
        control->synchronous_callbacks++;
    }
    exec_status status = exec_invoke(
        target, function, args, arg_count, results, result_count, error);
    if (control) {
        control->synchronous_callbacks--;
        control->pump_quantum_ns = quantum;
    }
    return status;
}

/* Resolve the caller's guest errno slot through its normal libc export. This
 * keeps errno in the instance's linear memory and avoids a host-global slot. */
static void guest_posix_set_errno(native_store *store,
                                   const waste_exec_engine *caller, int value) {
    exec_error ignored = {0};
    uint32_t index;
    wasm_value result;
    int result_count = 0;
    waste_exec_engine *errno_engine = (waste_exec_engine *)caller;
    if (!store || !caller || !caller->memory) return;
    if (exec_find_export(errno_engine, "__errno_location", &index, &ignored) != EXEC_OK) {
        /* Source-built executables import errno from the process-local DSO.
         * They do not need a WAST registration alias for libc. */
        native_loaded_library *libc = native_store_find_library(store, "libc");
        errno_engine = libc ? native_store_process_engine(store, libc->engine) : NULL;
        if (!errno_engine || errno_engine->memory != caller->memory ||
            exec_find_export(errno_engine, "__errno_location", &index, &ignored) != EXEC_OK) {
            native_linked_module *env = native_registered_module(store, "env");
            errno_engine = env ? native_store_process_engine(store, env->engine) : NULL;
            if (!errno_engine || errno_engine->memory != caller->memory ||
                exec_find_export(errno_engine, "__errno_location", &index, &ignored) != EXEC_OK)
                return;
        }
    }
    if (guest_posix_invoke_sync(errno_engine->execution_control, errno_engine,
                                index, NULL, 0, &result, &result_count,
                                &ignored) != EXEC_OK ||
        result_count != 1 || result.type != WASM_VALTYPE_I32)
        return;
    exec_memory *memory = caller->memory;
    if (memory) {
        uint8_t bytes[4] = {(uint8_t)value, (uint8_t)(value >> 8),
                            (uint8_t)(value >> 16), (uint8_t)(value >> 24)};
        exec_memory_write(memory, (uint32_t)result.i32, bytes, sizeof(bytes),
                          &ignored);
    }
}

static int guest_posix_copy_guest_string_bounded(exec_memory *memory, uint32_t offset,
                                          size_t capacity, char **copy_out) {
    size_t length = 0;
    uint64_t size;
    exec_error error = {0};
    if (!memory || !copy_out) return POSIX_EFAULT;
    size = memory->pages * UINT64_C(65536);
    if ((uint64_t)offset >= size) return POSIX_EFAULT;
    while ((uint64_t)offset + length < size &&
           length < capacity) {
        uint8_t byte;
        if (exec_memory_read(memory, (uint64_t)offset + length, &byte, 1,
                             &error) != EXEC_OK)
            return POSIX_EFAULT;
        if (!byte) break;
        length++;
    }
    if ((uint64_t)offset + length >= size) return POSIX_EFAULT;
    if (length == capacity) return POSIX_E2BIG;
    *copy_out = (char *)malloc(length + 1);
    if (!*copy_out) return POSIX_ENOMEM;
    if (exec_memory_read(memory, offset, *copy_out, length, &error) != EXEC_OK) {
        free(*copy_out);
        *copy_out = NULL;
        return POSIX_EFAULT;
    }
    (*copy_out)[length] = '\0';
    return 0;
}

static int guest_posix_copy_guest_string(exec_memory *memory, uint32_t offset,
                                         char **copy_out) {
    return guest_posix_copy_guest_string_bounded(memory, offset,
                                                NATIVE_EXEC_PATH_MAX, copy_out);
}

static int guest_posix_guest_path(const waste_exec_engine *caller,
                                   uint32_t offset, char **path,
                                   size_t *length, int *error_number) {
    int status;
    if (!caller || !path || !length || !error_number) return 0;
    status = guest_posix_copy_guest_string(caller->memory, offset, path);
    if (status != 0) {
        *error_number = status;
        return 0;
    }
    *length = strlen(*path);
    if (*length == 0 || *length >= POSIX_PATH_MAX) {
        free(*path);
        *path = NULL;
        *error_number = *length >= POSIX_PATH_MAX ? POSIX_EINVAL : POSIX_EFAULT;
        return 0;
    }
    return 1;
}

static int guest_posix_copy_guest_vector(exec_memory *memory, uint32_t vector,
                                          char **items, uint32_t capacity,
                                          uint32_t *count_out,
                                          int allow_null, size_t *remaining) {
    uint64_t size;
    uint32_t count = 0;
    if (!count_out || !items) return POSIX_EFAULT;
    *count_out = 0;
    if (vector == 0 && allow_null) return 0;
    if (!memory || vector == 0) return POSIX_EFAULT;
    size = memory->pages * UINT64_C(65536);
    for (;;) {
        uint64_t slot = (uint64_t)vector + (uint64_t)count * 4u;
        uint32_t pointer;
        char *copy = NULL;
        int status;
        if (count >= capacity) return POSIX_E2BIG;
        if (slot + 4u > size) return POSIX_EFAULT;
        uint8_t pointer_bytes[4];
        exec_error error = {0};
        if (exec_memory_read(memory, slot, pointer_bytes,
                             sizeof(pointer_bytes), &error) != EXEC_OK)
            return POSIX_EFAULT;
        pointer = (uint32_t)pointer_bytes[0] |
                  ((uint32_t)pointer_bytes[1] << 8) |
                  ((uint32_t)pointer_bytes[2] << 16) |
                  ((uint32_t)pointer_bytes[3] << 24);
        if (pointer == 0) break;
        if (count == capacity - 1u || !*remaining) return POSIX_E2BIG;
        status = guest_posix_copy_guest_string_bounded(memory, pointer, *remaining, &copy);
        if (status != 0) return status;
        items[count++] = copy;
        *remaining -= strlen(copy) + 1;
        /* Partial copies must remain owned if a later slot fails. */
        *count_out = count;
    }
    *count_out = count;
    return 0;
}

static void guest_posix_metadata_stat(const posix_path_metadata *metadata,
                                       posix_guest_stat *stat, uint32_t links) {
    uint32_t type_mode = metadata->kind == POSIX_NODE_REGULAR ? 0100000u :
                         metadata->kind == POSIX_NODE_DIRECTORY ? 0040000u :
                         metadata->kind == POSIX_NODE_NULL ? 0020000u :
                         metadata->kind == POSIX_NODE_SYMLINK ? 0120000u : 0;
    memset(stat, 0, sizeof(*stat));
    stat->st_ino = metadata->inode;
    stat->st_mode = metadata->mode | type_mode;
    stat->st_nlink = links;
    stat->st_uid = metadata->uid;
    stat->st_gid = metadata->gid;
    stat->st_size = metadata->size;
    stat->st_blksize = 4096;
    stat->st_blocks = (metadata->size + 511) / 512;
    /* Until access/change timestamps gain distinct mutation rules, expose the
       preserved modification time consistently in all three stat fields. */
    stat->st_atime_sec = metadata->mtime_sec;
    stat->st_atime_nsec = metadata->mtime_nsec;
    stat->st_mtime_sec = metadata->mtime_sec;
    stat->st_mtime_nsec = metadata->mtime_nsec;
    stat->st_ctime_sec = metadata->mtime_sec;
    stat->st_ctime_nsec = metadata->mtime_nsec;
}

/* ---- POSIX stub implementations ---- */

static exec_status guest_posix_open(void *data, const wasm_value *args,
                                     int arg_count, wasm_value *results,
                                     int *result_count, exec_error *error,
                                     const waste_exec_engine *caller) {
    native_store *store = (native_store *)data;
    exec_memory *memory = (void *)0;
    char *path = NULL;
    uint32_t offset;
    if (arg_count != 3 || guest_posix_memory(caller, &memory, error) != EXEC_OK)
        return error->status;
    offset = (uint32_t)args[0].i32;
    int path_status = guest_posix_copy_guest_string(memory, offset, &path);
    if (path_status != 0) {
        error->status = EXEC_ERROR_TRAP;
        snprintf(error->message, sizeof(error->message),
                 "invalid POSIX open path (%d)", path_status);
        return error->status;
    }
    size_t length = strlen(path);
    int32_t result;
    if (store && store->kernel)
        result = posix_kernel_open(store->kernel, (uint8_t *)path, length,
                                   args[1].i32, args[2].i32);
    else
        result = guest_platform_open(store, path, length, args[1].i32, args[2].i32);
    if (result < 0) {
        guest_posix_set_errno(store, caller, -result);
        result = -1;
    }
    free(path);
    return guest_posix_result(result, results, result_count);
}

static exec_status guest_posix_shm_open_impl(void *data, const wasm_value *args,
                                         int arg_count, wasm_value *results,
                                         int *result_count, exec_error *error,
                                         const waste_exec_engine *caller, int versioned) {
    native_store *store = (native_store *)data;
    char *name = NULL;
    size_t length = 0;
    int errno_value = 0;
    int result;
    (void)error;
    if (arg_count != 3 || !guest_posix_guest_path(
            caller, (uint32_t)args[0].i32, &name, &length, &errno_value)) {
        if (versioned) return guest_posix_result(
            -(errno_value ? errno_value : POSIX_EINVAL), results, result_count);
        guest_posix_set_errno(store, caller,
                               errno_value ? errno_value : POSIX_EINVAL);
        return guest_posix_result(-1, results, result_count);
    }
    result = store && store->kernel ? posix_kernel_shm_open(
        store->kernel, (const uint8_t *)name, length, args[1].i32,
        args[2].i32) : -POSIX_ENOSYS;
    if (!versioned && result < 0) guest_posix_set_errno(store, caller, -result);
    free(name);
    return guest_posix_result(result, results, result_count);
}

static exec_status guest_posix_shm_open(void *data, const wasm_value *args,
        int count, wasm_value *results, int *result_count, exec_error *error,
        const waste_exec_engine *caller) {
    return guest_posix_shm_open_impl(data,args,count,results,result_count,error,caller,0);
}
static exec_status guest_posix_shm_open_v1(void *data, const wasm_value *args,
        int count, wasm_value *results, int *result_count, exec_error *error,
        const waste_exec_engine *caller) {
    return guest_posix_shm_open_impl(data,args,count,results,result_count,error,caller,1);
}

static exec_status guest_posix_shm_unlink(void *data, const wasm_value *args,
                                           int arg_count, wasm_value *results,
                                           int *result_count, exec_error *error,
                                           const waste_exec_engine *caller) {
    native_store *store = (native_store *)data;
    char *name = NULL;
    size_t length = 0;
    int errno_value = 0;
    int result;
    (void)error;
    if (arg_count != 1 || !guest_posix_guest_path(
            caller, (uint32_t)args[0].i32, &name, &length, &errno_value)) {
        guest_posix_set_errno(store, caller,
                               errno_value ? errno_value : POSIX_EINVAL);
        return guest_posix_result(-1, results, result_count);
    }
    result = store && store->kernel ? posix_kernel_shm_unlink(
        store->kernel, (const uint8_t *)name, length) : -POSIX_ENOSYS;
    if (result < 0) guest_posix_set_errno(store, caller, -result);
    free(name);
    return guest_posix_result(result < 0 ? -1 : 0, results, result_count);
}

static exec_status guest_posix_close(void *data, const wasm_value *args,
                                      int arg_count, wasm_value *results,
                                      int *result_count, exec_error *error,
                                      const waste_exec_engine *caller) {
    native_store *store = (native_store *)data;
    int result;
    if (arg_count != 1) {
        error->status = EXEC_ERROR_FORMAT;
        snprintf(error->message, sizeof(error->message),
                 "POSIX close argument count mismatch");
        return error->status;
    }
    result = store && store->kernel ?
        posix_kernel_close(store->kernel, args[0].i32) :
        guest_platform_close(store, args[0].i32);
    if (result < 0) {
        guest_posix_set_errno(store, caller, -result);
        result = -1;
    }
    return guest_posix_result(result, results, result_count);
}

static exec_status guest_posix_dup(void *data, const wasm_value *args,
                                    int arg_count, wasm_value *results,
                                    int *result_count, exec_error *error,
                                    const waste_exec_engine *caller) {
    native_store *store = (native_store *)data;
    int result;
    (void)error;
    if (!store || !store->kernel || arg_count != 1) {
        guest_posix_set_errno(store, caller, POSIX_EINVAL);
        return guest_posix_result(-1, results, result_count);
    }
    result = posix_kernel_dup(store->kernel, args[0].i32);
    if (result < 0) {
        guest_posix_set_errno(store, caller, -result);
        result = -1;
    }
    return guest_posix_result(result, results, result_count);
}

static exec_status guest_posix_umask(void *data, const wasm_value *args,
                                      int arg_count, wasm_value *results,
                                      int *result_count, exec_error *error,
                                      const waste_exec_engine *caller) {
    native_store *store = (native_store *)data;
    int result = store && store->kernel && arg_count == 1 ?
        posix_kernel_umask(store->kernel, args[0].i32) : -POSIX_EINVAL;
    (void)error;
    (void)caller;
    return guest_posix_result(result, results, result_count);
}

static int guest_posix_pipe_create(native_store *store,
                                    const waste_exec_engine *caller,
                                    uint32_t descriptor_pointer) {
    exec_memory *memory = caller ? caller->memory : NULL;
    int descriptors[2];
    uint8_t encoded[8];
    int status;
    if (!store || !store->kernel || !memory) return -POSIX_EINVAL;
    status = posix_kernel_pipe(store->kernel, descriptors);
    if (status < 0) return status;
    for (int at = 0; at < 2; at++) {
        uint32_t value = (uint32_t)descriptors[at];
        encoded[at * 4 + 0] = (uint8_t)value;
        encoded[at * 4 + 1] = (uint8_t)(value >> 8);
        encoded[at * 4 + 2] = (uint8_t)(value >> 16);
        encoded[at * 4 + 3] = (uint8_t)(value >> 24);
    }
    if (!guest_posix_write_guest(memory, descriptor_pointer,
                                  encoded, sizeof(encoded))) {
        (void)posix_kernel_close(store->kernel, descriptors[0]);
        (void)posix_kernel_close(store->kernel, descriptors[1]);
        return -POSIX_EFAULT;
    }
    return 0;
}

static exec_status guest_posix_pipe_v1(void *data, const wasm_value *args,
                                        int arg_count, wasm_value *results,
                                        int *result_count, exec_error *error,
                                        const waste_exec_engine *caller) {
    int result = arg_count == 1 ? guest_posix_pipe_create(
        (native_store *)data, caller, (uint32_t)args[0].i32) : -POSIX_EINVAL;
    (void)error;
    return guest_posix_result(result, results, result_count);
}

static exec_status guest_posix_pipe(void *data, const wasm_value *args,
                                     int arg_count, wasm_value *results,
                                     int *result_count, exec_error *error,
                                     const waste_exec_engine *caller) {
    native_store *store = (native_store *)data;
    int result = arg_count == 1 ? guest_posix_pipe_create(
        store, caller, (uint32_t)args[0].i32) : -POSIX_EINVAL;
    if (result < 0) {
        guest_posix_set_errno(store, caller, -result);
        result = -1;
    }
    (void)error;
    return guest_posix_result(result, results, result_count);
}

static exec_status guest_posix_dup2(void *data, const wasm_value *args,
                                     int arg_count, wasm_value *results,
                                     int *result_count, exec_error *error,
                                     const waste_exec_engine *caller) {
    native_store *store = (native_store *)data;
    int result;
    (void)error;
    if (!store || !store->kernel || arg_count != 2) {
        guest_posix_set_errno(store, caller, POSIX_EINVAL);
        return guest_posix_result(-1, results, result_count);
    }
    result = posix_kernel_dup2(store->kernel, args[0].i32, args[1].i32);
    if (result < 0) {
        guest_posix_set_errno(store, caller, -result);
        result = -1;
    }
    return guest_posix_result(result, results, result_count);
}

static exec_status guest_posix_fsync(void *data, const wasm_value *args,
                                      int arg_count, wasm_value *results,
                                      int *result_count, exec_error *error,
                                      const waste_exec_engine *caller) {
    native_store *store = data;
    (void)error;
    int status = store && arg_count == 1 ?
        posix_kernel_fsync(store->kernel, args[0].i32) : -POSIX_EINVAL;
    if (status < 0) guest_posix_set_errno(store, caller, -status);
    return guest_posix_result(status < 0 ? -1 : 0, results, result_count);
}

static exec_status guest_posix_ftruncate(void *data, const wasm_value *args,
                                          int arg_count, wasm_value *results,
                                          int *result_count, exec_error *error,
                                          const waste_exec_engine *caller) {
    native_store *store = (native_store *)data;
    int status;
    (void)error;
    if (!store || arg_count != 2 || args[1].i64 < 0) {
        guest_posix_set_errno(store, caller, POSIX_EINVAL);
        return guest_posix_result(-1, results, result_count);
    }
    status = posix_kernel_ftruncate(store->kernel, args[0].i32,
                                    (uint64_t)args[1].i64);
    if (status < 0) guest_posix_set_errno(store, caller, -status);
    return guest_posix_result(status, results, result_count);
}

/* C function pointers address the shared table. Table-free legacy WAT probes
 * retain their local function-index ABI; a bad table slot never falls back. */
static exec_status guest_posix_handle_signal(native_store *store,
    const waste_exec_engine *caller, int signal, const posix_sigset *entry_mask,
    int *restart, exec_error *error) {
    posix_signal_disposition disposition;
    uint32_t handler;
    *restart = 0;
    if (signal <= 0 || posix_kernel_signal_get_disposition(store->kernel,
            signal, &disposition))
        return EXEC_OK;
    if (disposition != POSIX_SIGNAL_HANDLER) {
        native_process_capsule *capsule = native_store_active_capsule(store);
        if (disposition == POSIX_SIGNAL_DEFAULT && capsule && capsule->is_application &&
            signal != 17 && signal != 18 && signal != 23 && signal != POSIX_SIGWINCH) {
            exec_fail(error, EXEC_ERROR_EXIT, "process terminated by signal");
            error->signal = signal;
            error->exit_code = 128 + signal;
            return EXEC_ERROR_EXIT;
        }
        /* Default SIGWINCH is an ignored notification, not an interrupted
         * application read. In particular, initial dimensions precede setup. */
        *restart = disposition == POSIX_SIGNAL_DEFAULT && signal == POSIX_SIGWINCH;
        return EXEC_OK;
    }
    if (posix_kernel_signal_get_handler(store->kernel, signal, &handler))
        return exec_fail(error, EXEC_ERROR_TRAP, "invalid signal handler");
    *restart = (store->kernel->signal_action_flags[signal] & POSIX_SA_RESTART) != 0;
    waste_exec_engine *target = (waste_exec_engine *)caller;
    uint32_t function = handler;
    if (caller->table_count) {
        exec_table *table = caller->tables[0];
        if (!table || handler >= table->size || !table->elements[handler].owner)
            return exec_fail(error, EXEC_ERROR_TRAP, "invalid signal handler table slot");
        exec_table_element slot = table->elements[handler];
        target = native_store_process_engine(store, exec_clone_resolve(caller, slot.owner));
        function = slot.func_idx;
    }
    if (!target || function >= target->import_func_count + target->func_count)
        return exec_fail(error, EXEC_ERROR_TRAP, "invalid signal handler function");
    uint32_t type_index = function < target->import_func_count ?
        target->function_imports[function].type_index :
        target->funcs[function - target->import_func_count].type_index;
    const exec_func_type *type = &target->types[type_index];
    if (type->param_count != 1 || type->params[0] != WASM_VALTYPE_I32 || type->result_count)
        return exec_fail(error, EXEC_ERROR_TRAP, "signal handler must have type (i32) -> ()");
    exec_execution_control *control = target->execution_control;
    if (control != &store->execution_control)
        return exec_fail(error, EXEC_ERROR_TRAP, "signal handler has no process execution control");
    posix_sigset saved_mask;
    if (posix_kernel_signal_enter_handler(store->kernel, signal, entry_mask, &saved_mask))
        return exec_fail(error, EXEC_ERROR_TRAP, "cannot mask signal handler");
    wasm_value argument = i32_value((uint32_t)signal);
    int count = 0;
    exec_status status = guest_posix_invoke_sync(
        control, target, function, &argument, 1, NULL, &count, error);
    posix_kernel_signal_leave_handler(store->kernel, &saved_mask);
    if (status != EXEC_OK) posix_kernel_cancel_wait(store->kernel);
    return status;
}

static exec_status guest_posix_deliver_signal(native_store *store,
    const waste_exec_engine *caller, int *restart, exec_error *error) {
    posix_sigset entry_mask = {{0}};
    int signal = posix_kernel_signal_take_delivery(store->kernel, &entry_mask);
    *restart = 1;
    do {
        int action_restart = 0;
        exec_status status = guest_posix_handle_signal(store, caller, signal, &entry_mask,
                                                       &action_restart, error);
        *restart &= action_restart;
        if (status != EXEC_OK) return status;
        /* A handler may queue its own blocked signal. Restoring its mask must
         * deliver that signal before application code continues, including a
         * default disposition restored by LLVM's terminating info handler.
         * Iterate rather than accumulating host recursion. Legacy raw probes
         * retain their one-notification-per-boundary convention. */
        native_process_capsule *capsule = native_store_active_capsule(store);
        if (!capsule || !capsule->is_application ||
            !posix_kernel_signal_interrupt(store->kernel)) break;
        signal = posix_kernel_signal_take_delivery(store->kernel, &entry_mask);
    } while (signal > 0);
    return EXEC_OK;
}

exec_status guest_posix_poll_signal(void *data, const waste_exec_engine *caller,
                                    exec_error *error) {
    native_store *store = data;
    native_process_capsule *capsule = native_store_active_capsule(store);
    native_thread_execution *thread = capsule ? native_process_capsule_thread(capsule) : NULL;
    /* A resumed blocking import owns EINTR/restart semantics. Do not consume
     * its signal while rebuilding the saved call chain above that import. */
    if (!thread || !capsule->is_application || thread->tls_initializing || thread->create_pending ||
        posix_kernel_thread(store->kernel)->wait.active ||
        (thread->atomic_kind == NATIVE_WORD_WAIT_LIBC && thread->atomic_state != NATIVE_ATOMIC_IDLE) ||
        (caller->evaluator.active_call_depth < EXEC_MAX_CALL_DEPTH &&
         caller->evaluator.yield_frames[caller->evaluator.active_call_depth].valid) ||
        !posix_kernel_signal_interrupt(store->kernel)) return EXEC_OK;
    int restart;
    exec_status status = guest_posix_deliver_signal(store, caller, &restart, error);
    if (status != EXEC_OK && thread->atomic_kind == NATIVE_WORD_WAIT_WASM) {
        /* Delivery may occur at the opcode checkpoint before the resumed wait
         * hook runs. A jump/trap must retire the abandoned instruction's word. */
        thread->atomic_state = NATIVE_ATOMIC_IDLE;
        thread->atomic_memory = NULL;
    }
    return status;
}

static exec_status guest_posix_wait_word_v1(void *data, const wasm_value *args,
        int argc, wasm_value *results, int *count, exec_error *error,
        const waste_exec_engine *caller) {
    if (argc != 4 || args[0].type != WASM_VALTYPE_I32 || args[1].type != WASM_VALTYPE_I32 ||
        args[2].type != WASM_VALTYPE_I32 || args[3].type != WASM_VALTYPE_I64)
        return guest_posix_result(-POSIX_EINVAL, results, count);
    int32_t result;
    exec_status status = native_store_wait_word(data, caller, caller ? caller->memory : NULL,
        (uint32_t)args[0].i32, (uint32_t)args[1].i32, args[2].i32, (uint64_t)args[3].i64,
        &result, error);
    if (status != EXEC_OK) return status;
    if (result == -POSIX_EINTR) {
        int restart;
        status = guest_posix_deliver_signal(data, caller, &restart, error);
        if (status != EXEC_OK) return status;
        /* This primitive never restarts. Its libc caller owns predicate
         * retries against the original absolute deadline. */
    }
    return guest_posix_result(result, results, count);
}

static exec_status guest_posix_wake_word_v1(void *data, const wasm_value *args,
        int argc, wasm_value *results, int *count, exec_error *error,
        const waste_exec_engine *caller) {
    if (argc != 2 || args[0].type != WASM_VALTYPE_I32 || args[1].type != WASM_VALTYPE_I32)
        return guest_posix_result(-POSIX_EINVAL, results, count);
    int32_t result;
    exec_status status = native_store_wake_word(data, caller ? caller->memory : NULL,
        (uint32_t)args[0].i32, (uint32_t)args[1].i32, &result, error);
    return status == EXEC_OK ? guest_posix_result(result, results, count) : status;
}

static void guest_posix_echo(void *context, int fd, const uint8_t *bytes, int length) {
    native_store *store = context;
    posix_ofd *input = store->kernel->fds[fd].ofd;
    for (int out = 0; out < POSIX_KERNEL_FD_MAX; out++) {
        posix_ofd *ofd = store->kernel->fds[out].ofd;
        if (ofd && ofd->kind == POSIX_OFD_TERMINAL &&
            (!ofd->stream_mode || ofd->output_handle >= 0) &&
            (ofd == input || out == 1 || out == 2)) {
            (void)guest_posix_write_bytes(store, out, bytes, (uint32_t)length);
            return;
        }
    }
}

int guest_posix_enqueue_input(native_store *store, int fd, const uint8_t *bytes, int length) {
    return posix_kernel_terminal_enqueue_echo(store->kernel, fd, bytes, length,
                                              guest_posix_echo, store);
}

static exec_status guest_posix_io_prepare(exec_memory *memory, uint32_t receipt,
        uint32_t buffer, uint32_t length, int writing_buffer, exec_error *error) {
    exec_status status = exec_memory_prepare_write(memory, receipt, WASTE_IO_RESULT_BYTES, error);
    if (status == EXEC_OK && writing_buffer)
        status = exec_memory_prepare_write(memory, buffer, length, error);
    return status;
}

static exec_status guest_posix_read_common(void *data, const wasm_value *args,
                                     int arg_count, wasm_value *results,
                                     int *result_count, exec_error *error,
                                     const waste_exec_engine *caller, uint32_t receipt) {
    native_store *store = (native_store *)data;
    exec_memory *memory = (void *)0;
    uint8_t *buffer = NULL;
    uint8_t empty_buffer = 0;
    uint32_t count;
    if (arg_count != 3 || guest_posix_memory(caller, &memory, error) != EXEC_OK)
        return error->status;
    if (guest_posix_cancellation_wait_pending(store)) {
        posix_kernel_cancel_wait(store->kernel);
        return guest_posix_result(-POSIX_ECANCELED, results, result_count);
    }
    count = (uint32_t)args[2].i32;
retry_read:
    if (receipt && guest_posix_io_prepare(memory, receipt, (uint32_t)args[1].i32,
            count, 1, error) != EXEC_OK) return error->status;
    buffer = NULL;
    if (count && !(buffer = (uint8_t *)malloc(count)))
        return exec_fail(error, EXEC_ERROR_RESOURCE, "POSIX read buffer allocation failed");
    if (exec_memory_read(memory, (uint32_t)args[1].i32, buffer, count, error) != EXEC_OK) {
        free(buffer);
        return error->status;
    }
    /* Keep the kernel's non-NULL buffer contract for zero-count I/O without
     * allocating. The guest range above is still validated, and descriptor
     * validation remains in the kernel. Only buffer owns allocated storage. */
    uint8_t *io_buffer = count ? buffer : &empty_buffer;
    int32_t read_result;
    if (store->kernel_terminal) {
        read_result = posix_kernel_read(store->kernel, args[0].i32,
                                        io_buffer, (int)count);
        if (read_result == -POSIX_EAGAIN && posix_kernel_thread(store->kernel)->wait.active) {
            free(buffer);
            guest_platform_trace(store, "read-eagain");
            error->yield_reason = EXEC_YIELD_READ;
            return EXEC_YIELD;
        }
        if (read_result >= 0)
            guest_platform_trace(store, "read-data");
        else
            guest_platform_trace(store, "read-error");
    } else if (store->kernel) {
        read_result = posix_kernel_read(store->kernel, args[0].i32,
                                        io_buffer, (int)count);
        if (read_result == -POSIX_EAGAIN && posix_kernel_thread(store->kernel)->wait.active) {
            free(buffer);
            error->status = EXEC_YIELD;
            error->yield_reason = EXEC_YIELD_READ;
            return EXEC_YIELD;
        }
    } else {
        /* Noninteractive WAST sandboxes retain the narrow host capability. */
        read_result = guest_platform_read(store, args[0].i32, io_buffer, count);
        if (read_result == -2) {
            free(buffer);
            error->yield_reason = EXEC_YIELD_READ;
            return EXEC_YIELD;
        }
    }
    if (read_result == -POSIX_EINTR) {
        free(buffer);
        int restart = 0;
        exec_status status = guest_posix_deliver_signal(store, caller, &restart, error);
        if (status != EXEC_OK) return status;
        if (restart) goto retry_read;
        return guest_posix_result(-POSIX_EINTR, results, result_count);
    }
    if (read_result > 0 && exec_memory_write(
            memory, (uint32_t)args[1].i32, buffer, (size_t)read_result,
            error) != EXEC_OK) {
        free(buffer);
        return error->status;
    }
    free(buffer);
    return guest_posix_result(read_result, results, result_count);
}

static exec_status guest_posix_read(void *data, const wasm_value *args,
        int argc, wasm_value *results, int *count, exec_error *error,
        const waste_exec_engine *caller) {
    return guest_posix_read_common(data, args, argc, results, count, error, caller, 0);
}

/* Kernel-owned reports use the same descriptors and terminal processing as
 * guest write(), so shell redirection and terminal aliases remain faithful. */
int32_t guest_posix_write_bytes(native_store *store, int32_t fd,
                                const uint8_t *bytes, uint32_t count) {
    if (count > INT32_MAX || (!bytes && count)) return -POSIX_EINVAL;
    if (store && store->kernel && fd >= 0 && fd < POSIX_KERNEL_FD_MAX) {
        const posix_ofd *ofd = store->kernel->fds[fd].ofd;
        if (ofd && ofd->kind == POSIX_OFD_STREAM) {
            if (ofd->output_handle < 0) return -POSIX_EBADF;
            return guest_platform_write(store, fd, bytes, count);
        }
    }
    if (store && store->kernel_terminal && posix_kernel_isatty(store->kernel, fd)) {
        uint8_t translated[512];
        uint32_t offset = 0;
        while (offset < count) {
            uint32_t chunk = count - offset;
            if (chunk > 256) chunk = 256;
            int length = posix_kernel_terminal_process_output(
                store->kernel, fd, bytes + offset, (int)chunk,
                translated, (int)sizeof(translated));
            if (length < 0) return length;
            int32_t written = guest_platform_write(store, fd, translated, (uint32_t)length);
            char event[32];
            snprintf(event, sizeof(event), "term-write-n%d", length);
            guest_platform_trace(store, event);
            if (written < 0) return written;
            if (written != length) return (int32_t)offset;
            offset += chunk;
        }
        return (int32_t)count;
    }
    return store && store->kernel ? posix_kernel_write(store->kernel, fd, bytes, (int)count) :
                                   guest_platform_write(store, fd, bytes, count);
}

static exec_status guest_posix_write(void *data, const wasm_value *args,
                                      int arg_count, wasm_value *results,
                                      int *result_count, exec_error *error,
                                      const waste_exec_engine *caller) {
    native_store *store = (native_store *)data;
    exec_memory *memory = (void *)0;
    uint8_t *buffer = NULL;
    uint8_t empty_buffer = 0;
    uint32_t count;
    if (arg_count != 3 || guest_posix_memory(caller, &memory, error) != EXEC_OK)
        return error->status;
    if (guest_posix_cancellation_wait_pending(store)) {
        posix_kernel_cancel_wait(store->kernel);
        return guest_posix_result(-POSIX_ECANCELED, results, result_count);
    }
    count = (uint32_t)args[2].i32;
    if (count && !(buffer = (uint8_t *)malloc(count)))
        return exec_fail(error, EXEC_ERROR_RESOURCE, "POSIX write buffer allocation failed");
    if (exec_memory_read(memory, (uint32_t)args[1].i32, buffer, count, error) != EXEC_OK) {
        free(buffer);
        return error->status;
    }
    int32_t written = guest_posix_write_bytes(store, args[0].i32,
                                             count ? buffer : &empty_buffer, count);
    free(buffer);
    if (written == -POSIX_EAGAIN && store->kernel && posix_kernel_thread(store->kernel)->wait.active) {
        error->status = EXEC_YIELD;
        error->yield_reason = EXEC_YIELD_SELECT;
        return EXEC_YIELD;
    }
    return guest_posix_result(written, results, result_count);
}

static exec_status guest_posix_io_result_v1(void *data, const wasm_value *args,
        int argc, wasm_value *results, int *count, exec_error *error,
        const waste_exec_engine *caller) {
    native_store *store = data;
    if (argc != 7 || !caller || !caller->memory || !store || !store->kernel)
        return guest_posix_result(-POSIX_EINVAL, results, count);
    for (int i = 0; i < 7; i++)
        if (args[i].type != (i == 4 ? WASM_VALTYPE_I64 : WASM_VALTYPE_I32))
            return guest_posix_result(-POSIX_EINVAL, results, count);
    uint32_t op = (uint32_t)args[0].i32, buffer = (uint32_t)args[2].i32;
    uint32_t length = (uint32_t)args[3].i32, receipt = (uint32_t)args[6].i32;
    if (!receipt || (receipt & 7) || op < WASTE_IO_READ || op > WASTE_IO_SEEK ||
        (op == WASTE_IO_SEEK ? buffer || length : args[4].i64 || args[5].i32 || length > INT32_MAX) ||
        (length && (uint64_t)buffer < (uint64_t)receipt + WASTE_IO_RESULT_BYTES &&
                   (uint64_t)receipt < (uint64_t)buffer + length))
        return guest_posix_result(-POSIX_EINVAL, results, count);
    uint8_t bytes[WASTE_IO_RESULT_BYTES];
    exec_memory *memory = caller->memory;
    if (exec_memory_read(memory, receipt, bytes, sizeof(bytes), error) != EXEC_OK) return error->status;
    for (unsigned i = 0; i < sizeof(bytes); i++)
        if (bytes[i]) return guest_posix_result(-POSIX_EINVAL, results, count);
    if (guest_posix_io_prepare(memory, receipt, buffer, length, op == WASTE_IO_READ, error) != EXEC_OK)
        return error->status;
    int64_t value = 0;
    if (args[1].i32 < 0 || args[1].i32 >= POSIX_KERNEL_FD_MAX || !store->kernel->fds[args[1].i32].ofd) {
        value = -POSIX_EBADF;
    } else if (op == WASTE_IO_SEEK) {
        int status = posix_kernel_seek(store->kernel, args[1].i32, args[4].i64,
                                       args[5].i32, INT64_MAX, &value);
        if (status < 0) value = status;
    } else {
        if (guest_posix_cancellation_wait_pending(store)) {
            posix_kernel_cancel_wait(store->kernel);
            return guest_posix_result(-POSIX_ECANCELED, results, count);
        }
        wasm_value io_args[3] = {args[1], args[2], args[3]}, result;
        int result_count = 0;
        exec_status status = op == WASTE_IO_READ ?
            guest_posix_read_common(data, io_args, 3, &result, &result_count, error, caller, receipt) :
            guest_posix_write(data, io_args, 3, &result, &result_count, error, caller);
        if (status != EXEC_OK) return status;
        if (result_count != 1 || result.type != WASM_VALTYPE_I32)
            return exec_fail(error, EXEC_ERROR_TRAP, "invalid I/O completion result");
        value = result.i32;
        if (value > (int64_t)length)
            return exec_fail(error, EXEC_ERROR_TRAP, "I/O completion exceeds requested bytes");
    }
    /* All fallible output backing is prepared before the descriptor effect.
     * No guest scheduling or borrowed pointer spans this completion write. */
    guest_posix_le64(bytes, (uint64_t)value);
    guest_posix_le32(bytes + 8, 1);
    guest_posix_le32(bytes + 12, 0);
    if (exec_memory_write(memory, receipt, bytes, sizeof(bytes), error) != EXEC_OK) return error->status;
    return guest_posix_result(0, results, count);
}


static exec_status guest_posix_i32_zero(void *data, const wasm_value *args,
                                         int arg_count, wasm_value *results,
                                         int *result_count,
                                         exec_error *error,
                                         const waste_exec_engine *caller) {
    (void)data; (void)args; (void)arg_count; (void)error; (void)caller;
    return guest_posix_result(0, results, result_count);
}

static exec_status guest_posix_credentials_v1(void *data, const wasm_value *args,
        int count, wasm_value *results, int *result_count, exec_error *error,
        const waste_exec_engine *caller) {
    native_store *store = data;
    (void)error; (void)caller;
    results[0] = (wasm_value){.type = WASM_VALTYPE_I64, .i64 = count == 2 && store ?
        posix_kernel_credentials(store->kernel, (uint32_t)args[0].i32, (uint32_t)args[1].i32) : -POSIX_EINVAL};
    *result_count = 1;
    return EXEC_OK;
}

static exec_status guest_posix_groups_get_v1(void *data, const wasm_value *args,
        int count, wasm_value *results, int *result_count, exec_error *error,
        const waste_exec_engine *caller) {
    native_store *store = data;
    (void)error;
    int status = -POSIX_EINVAL;
    if (count == 2 && store && store->kernel && args[0].i32 >= 0) {
        posix_kernel *kernel = store->kernel;
        uint32_t size = kernel->supplementary_count;
        status = (int)size;
        if (args[0].i32) {
            if ((uint32_t)args[0].i32 < size) status = -POSIX_EINVAL;
            else if (size) {
                uint8_t bytes[WASTE_SUPPLEMENTARY_GROUP_MAX * 4];
                for (uint32_t i = 0; i < size; i++) guest_posix_le32(bytes + 4 * i, kernel->supplementary_groups[i]);
                exec_error memory_error = {0};
                if (!caller || !caller->memory || !args[1].i32) status = -POSIX_EFAULT;
                else if (exec_memory_prepare_write(caller->memory, (uint32_t)args[1].i32,
                             size * 4, &memory_error) != EXEC_OK)
                    status = memory_error.memory_fault ? -POSIX_EFAULT : -POSIX_ENOMEM;
                else if (!guest_posix_write_guest(caller->memory, (uint32_t)args[1].i32,
                             bytes, size * 4)) status = -POSIX_EFAULT;
            }
        }
    }
    return guest_posix_result(status, results, result_count);
}

static exec_status guest_posix_groups_set_v1(void *data, const wasm_value *args,
        int count, wasm_value *results, int *result_count, exec_error *error,
        const waste_exec_engine *caller) {
    native_store *store = data;
    (void)error;
    int status = -POSIX_EINVAL;
    if (count == 2 && store && store->kernel) {
        uint32_t size = (uint32_t)args[0].i32;
        if (store->kernel->uid) status = -POSIX_EPERM;
        else if (size <= WASTE_SUPPLEMENTARY_GROUP_MAX) {
            uint32_t groups[WASTE_SUPPLEMENTARY_GROUP_MAX];
            uint8_t bytes[WASTE_SUPPLEMENTARY_GROUP_MAX * 4];
            if (size && (!caller || !args[1].i32 || !guest_posix_read_guest(caller->memory,
                    (uint32_t)args[1].i32, bytes, size * 4))) status = -POSIX_EFAULT;
            else {
                for (uint32_t i = 0; i < size; i++) groups[i] =
                    (uint32_t)bytes[4*i] | (uint32_t)bytes[4*i+1]<<8 |
                    (uint32_t)bytes[4*i+2]<<16 | (uint32_t)bytes[4*i+3]<<24;
                status = posix_kernel_set_groups(store->kernel, size, groups);
            }
        }
    }
    return guest_posix_result(status, results, result_count);
}

static exec_status guest_posix_rlimit_v1(void *data, const wasm_value *args,
        int count, wasm_value *results, int *result_count, exec_error *error,
        const waste_exec_engine *caller, int setting) {
    native_store *store = data;
    (void)error;
    int status = -POSIX_EINVAL;
    if (count == 2 && store && store->kernel) {
        uint64_t current, maximum;
        /* Reject unavailable/unknown classes without touching caller memory. */
        status = posix_kernel_getrlimit(store->kernel,args[0].i32,&current,&maximum);
        if (!status) {
            uint8_t bytes[WASTE_RLIMIT_BYTES];
            if (!caller || !caller->memory || !args[1].i32) status = -POSIX_EFAULT;
            else if (setting) {
                if (!guest_posix_read_guest(caller->memory,(uint32_t)args[1].i32,bytes,sizeof(bytes)))
                    status = -POSIX_EFAULT;
                else {
                    current = maximum = 0;
                    for (unsigned at=0; at<8; at++) {
                        current |= (uint64_t)bytes[WASTE_RLIMIT_CUR_OFFSET+at] << (at*8);
                        maximum |= (uint64_t)bytes[WASTE_RLIMIT_MAX_OFFSET+at] << (at*8);
                    }
                    status = posix_kernel_setrlimit(store->kernel,args[0].i32,current,maximum);
                }
            } else {
                exec_error memory_error = {0};
                guest_posix_le64(bytes+WASTE_RLIMIT_CUR_OFFSET,current);
                guest_posix_le64(bytes+WASTE_RLIMIT_MAX_OFFSET,maximum);
                if (exec_memory_prepare_write(caller->memory,(uint32_t)args[1].i32,
                        sizeof(bytes),&memory_error) != EXEC_OK)
                    status = memory_error.memory_fault ? -POSIX_EFAULT : -POSIX_ENOMEM;
                else if (!guest_posix_write_guest(caller->memory,(uint32_t)args[1].i32,bytes,sizeof(bytes)))
                    status = -POSIX_EFAULT;
            }
        }
    }
    return guest_posix_result(status,results,result_count);
}
static exec_status guest_posix_getrlimit_v1(void *data, const wasm_value *args,
        int count, wasm_value *results, int *result_count, exec_error *error,
        const waste_exec_engine *caller) {
    return guest_posix_rlimit_v1(data,args,count,results,result_count,error,caller,0);
}
static exec_status guest_posix_setrlimit_v1(void *data, const wasm_value *args,
        int count, wasm_value *results, int *result_count, exec_error *error,
        const waste_exec_engine *caller) {
    return guest_posix_rlimit_v1(data,args,count,results,result_count,error,caller,1);
}
static exec_status guest_posix_setdtablesize_v1(void *data, const wasm_value *args,
        int count, wasm_value *results, int *result_count, exec_error *error,
        const waste_exec_engine *caller) {
    native_store *store = data;
    (void)error; (void)caller;
    int status = -POSIX_EINVAL;
    if (count == 1 && store && store->kernel) {
        status = posix_kernel_setrlimit(store->kernel,WASTE_RLIMIT_NOFILE,
                    (uint64_t)args[0].i64,store->kernel->nofile_max);
        if (!status) status = (int)args[0].i64;
    }
    return guest_posix_result(status,results,result_count);
}

/* Bounded transfers keep guest pointers out of platform adapters. */
static exec_status guest_posix_getrandom_v1(
        void *data, const wasm_value *args, int arg_count,
        wasm_value *results, int *result_count, exec_error *error,
        const waste_exec_engine *caller) {
    native_store *store = data;
    uint8_t bytes[256];
    uint32_t count, at = 0;
    (void)error;
    if (arg_count != 3 || ((uint32_t)args[2].i32 & ~3u))
        return guest_posix_result(-POSIX_EINVAL, results, result_count);
    count = (uint32_t)args[1].i32;
    if (count > INT32_MAX) count = INT32_MAX;
    if (!count) return guest_posix_result(0, results, result_count);
    if (!caller || !caller->memory || !args[0].i32)
        return guest_posix_result(-POSIX_EFAULT, results, result_count);
    exec_error memory_error = {0};
    if (exec_memory_prepare_write(caller->memory, (uint32_t)args[0].i32,
                                  count, &memory_error) != EXEC_OK)
        return guest_posix_result(memory_error.memory_fault ? -POSIX_EFAULT : -POSIX_ENOMEM,
                                  results, result_count);
    if (!store || !store->guest_platform || !store->guest_platform->random)
        return guest_posix_result(-POSIX_ENOSYS, results, result_count);
    while (at < count) {
        uint32_t n = count - at;
        if (n > sizeof(bytes)) n = sizeof(bytes);
        int32_t result = store->guest_platform->random(store->guest_platform_data, bytes, n);
        if (result <= 0 || (uint32_t)result > n)
            return guest_posix_result(at ? (int32_t)at : result < 0 ? result : -POSIX_EIO,
                                      results, result_count);
        if (!guest_posix_write_guest(caller->memory, (uint64_t)(uint32_t)args[0].i32 + at,
                                     bytes, (uint32_t)result))
            return guest_posix_result(at ? (int32_t)at : -POSIX_EFAULT, results, result_count);
        at += (uint32_t)result;
    }
    return guest_posix_result((int32_t)at, results, result_count);
}

static exec_status guest_posix_realtime_v1(
        void *data, const wasm_value *args, int arg_count,
        wasm_value *results, int *result_count, exec_error *error,
        const waste_exec_engine *caller) {
    native_store *store = (native_store *)data;
    uint8_t seconds[8], nanoseconds[4];
    if (!store || !store->kernel || !caller->memory || arg_count != 2 ||
        args[0].i32 == 0 || args[1].i32 == 0)
        return guest_posix_result(-POSIX_EFAULT, results, result_count);
    uint64_t now = posix_kernel_realtime_now(store->kernel);
    guest_posix_le64(seconds, now / UINT64_C(1000000000));
    guest_posix_le32(nanoseconds,
                      (uint32_t)(now % UINT64_C(1000000000)));
    if (!guest_posix_write_guest(caller->memory, (uint32_t)args[0].i32,
                                  seconds, sizeof(seconds)) ||
        !guest_posix_write_guest(caller->memory, (uint32_t)args[1].i32,
                                  nanoseconds, sizeof(nanoseconds))) {
        (void)error;
        return guest_posix_result(-POSIX_EFAULT, results, result_count);
    }
    return guest_posix_result(0, results, result_count);
}

static exec_status guest_posix_clock_gettime_v1(
        void *data, const wasm_value *args, int arg_count,
        wasm_value *results, int *result_count, exec_error *error,
        const waste_exec_engine *caller) {
    native_store *store = (native_store *)data;
    uint8_t encoded[16] = {0};
    uint64_t now;
    int status;
    (void)error;
    if (arg_count != 2)
        return guest_posix_result(-POSIX_EINVAL, results, result_count);
    status = posix_kernel_clock_now(store ? store->kernel : NULL,
                                    args[0].i32, &now);
    if (status != 0)
        return guest_posix_result(status, results, result_count);
    if (!caller || !caller->memory || args[1].i32 == 0)
        return guest_posix_result(-POSIX_EFAULT, results, result_count);
    /* Wasm32 timespec: signed seconds at 0, nanoseconds at 8, zero pad at 12.
     * One bounded write validates the entire range/permissions before stores. */
    guest_posix_le64(encoded, now / UINT64_C(1000000000));
    guest_posix_le32(encoded + 8, (uint32_t)(now % UINT64_C(1000000000)));
    if (!guest_posix_write_guest(caller->memory, (uint32_t)args[1].i32,
                                 encoded, sizeof(encoded)))
        return guest_posix_result(-POSIX_EFAULT, results, result_count);
    return guest_posix_result(0, results, result_count);
}

static exec_status guest_posix_alarm_v1(void *data, const wasm_value *args,
        int arg_count, wasm_value *results, int *result_count,
        exec_error *error, const waste_exec_engine *caller) {
    native_store *store = data;
    (void)error; (void)caller;
    int64_t result = arg_count == 1 ?
        posix_kernel_alarm(store ? store->kernel : NULL, (uint32_t)args[0].i32) :
        -POSIX_EINVAL;
    results[0] = i64_value((uint64_t)result);
    *result_count = 1;
    return EXEC_OK;
}

static exec_status guest_posix_alarm(void *data, const wasm_value *args,
        int arg_count, wasm_value *results, int *result_count,
        exec_error *error, const waste_exec_engine *caller) {
    native_store *store = data;
    (void)error;
    int64_t result = arg_count == 1 ?
        posix_kernel_alarm(store ? store->kernel : NULL, (uint32_t)args[0].i32) :
        -POSIX_EINVAL;
    if (result < 0) { guest_posix_set_errno(store, caller, (int)-result); result = 0; }
    return guest_posix_result((int32_t)(uint32_t)result, results, result_count);
}

static exec_status guest_posix_time(void *data, const wasm_value *args,
                                     int arg_count, wasm_value *results,
                                     int *result_count, exec_error *error,
                                     const waste_exec_engine *caller) {
    native_store *store = (native_store *)data;
    uint64_t seconds = store && store->kernel ?
        posix_kernel_realtime_now(store->kernel) / UINT64_C(1000000000) : 0;
    if (arg_count != 1) return EXEC_ERROR_TRAP;
    if (args[0].i32 != 0) {
        uint8_t encoded[8];
        guest_posix_le64(encoded, seconds);
        if (!caller->memory || !guest_posix_write_guest(
                caller->memory, (uint32_t)args[0].i32,
                encoded, sizeof(encoded))) return EXEC_ERROR_TRAP;
    }
    (void)error;
    results[0].type = WASM_VALTYPE_I64;
    results[0].i64 = (int64_t)seconds;
    *result_count = 1;
    return EXEC_OK;
}

static exec_status guest_posix_gettimeofday(
        void *data, const wasm_value *args, int arg_count,
        wasm_value *results, int *result_count, exec_error *error,
        const waste_exec_engine *caller) {
    native_store *store = (native_store *)data;
    uint8_t timeval[16] = {0};
    if (!store || !store->kernel || !caller->memory || arg_count != 2 ||
        args[0].i32 == 0)
        return guest_posix_result(-1, results, result_count);
    uint64_t now = posix_kernel_realtime_now(store->kernel);
    guest_posix_le64(timeval, now / UINT64_C(1000000000));
    guest_posix_le32(timeval + 8,
                      (uint32_t)((now % UINT64_C(1000000000)) / 1000u));
    if (!guest_posix_write_guest(caller->memory, (uint32_t)args[0].i32,
                                  timeval, sizeof(timeval))) {
        guest_posix_set_errno(store, caller, POSIX_EFAULT);
        return guest_posix_result(-1, results, result_count);
    }
    (void)error;
    return guest_posix_result(0, results, result_count);
}

static exec_status guest_posix_getpgrp(void *data, const wasm_value *args,
                                        int arg_count, wasm_value *results,
                                        int *result_count, exec_error *error,
                                        const waste_exec_engine *caller) {
    native_store *store = (native_store *)data;
    (void)caller; (void)error; (void)args;
    if (!store || arg_count != 0)
        return guest_posix_result(-POSIX_EINVAL, results, result_count);
    return guest_posix_result(posix_kernel_getpgid(store->kernel), results,
                               result_count);
}

static exec_status guest_posix_setpgid(void *data, const wasm_value *args,
                                        int arg_count, wasm_value *results,
                                        int *result_count, exec_error *error,
                                        const waste_exec_engine *caller) {
    native_store *store = (native_store *)data;
    int target_pid;
    (void)caller; (void)error;
    if (!store || arg_count != 2 || args[0].i32 < 0 || args[1].i32 <= 0)
        return guest_posix_result(-POSIX_EINVAL, results, result_count);
    target_pid = args[0].i32 == 0 ? native_store_getpid(store) : args[0].i32;
    for (int i = 0; i < NATIVE_PROCESS_MAX; i++) {
        if (store->processes[i].used && store->processes[i].pid == target_pid) {
            if (store->processes[i].kernel->session_id != store->kernel->session_id)
                return guest_posix_result(-POSIX_EPERM, results, result_count);
            for (int j = 0; j < NATIVE_PROCESS_MAX; j++) {
                const native_process *member = &store->processes[j];
                if (member->used && member->kernel &&
                    posix_kernel_getpgid(member->kernel) == args[1].i32 &&
                    member->kernel->session_id != store->kernel->session_id)
                    return guest_posix_result(-POSIX_EPERM, results, result_count);
            }
            return guest_posix_result(posix_kernel_setpgid(
                                           store->processes[i].kernel,
                                           args[1].i32), results, result_count);
        }
    }
    return guest_posix_result(-POSIX_EINVAL, results, result_count);
}

static exec_status guest_posix_tcgetpgrp(void *data, const wasm_value *args,
                                          int arg_count, wasm_value *results,
                                          int *result_count, exec_error *error,
                                          const waste_exec_engine *caller) {
    native_store *store = (native_store *)data;
    (void)caller; (void)error;
    if (!store || arg_count != 1)
        return guest_posix_result(-POSIX_EINVAL, results, result_count);
    return guest_posix_result(posix_kernel_terminal_get_foreground_pgid(
                                   store->kernel, args[0].i32),
                               results, result_count);
}

static exec_status guest_posix_tcsetpgrp(void *data, const wasm_value *args,
                                          int arg_count, wasm_value *results,
                                          int *result_count, exec_error *error,
                                          const waste_exec_engine *caller) {
    native_store *store = (native_store *)data;
    (void)caller; (void)error;
    if (!store || arg_count != 2)
        return guest_posix_result(-POSIX_EINVAL, results, result_count);
    return guest_posix_result(posix_kernel_terminal_set_foreground_pgid(
                                   store->kernel, args[0].i32, args[1].i32),
                               results, result_count);
}

static exec_status guest_posix_signal_result(native_store *store,
        const waste_exec_engine *caller, int value, wasm_value *results,
        int *result_count) {
    if (value < 0) {
        guest_posix_set_errno(store, caller, -value);
        value = -1;
    }
    return guest_posix_result(value, results, result_count);
}

/* Versioned libc boundaries return negative POSIX errno. Historical env
 * process-group probes retain their return convention independently. */
static exec_status guest_posix_getsid_v1(void *data, const wasm_value *args,
        int arg_count, wasm_value *results, int *result_count, exec_error *error,
        const waste_exec_engine *caller) {
    (void)error; (void)caller;
    return guest_posix_result(arg_count == 1 ?
        native_store_getsid(data, args[0].i32) : -POSIX_EINVAL, results, result_count);
}

static exec_status guest_posix_getpgid_v1(void *data, const wasm_value *args,
        int arg_count, wasm_value *results, int *result_count, exec_error *error,
        const waste_exec_engine *caller) {
    (void)error; (void)caller;
    return guest_posix_result(arg_count == 1 ?
        native_store_getpgid(data, args[0].i32) : -POSIX_EINVAL, results, result_count);
}

static exec_status guest_posix_setsid_v1(void *data, const wasm_value *args,
        int arg_count, wasm_value *results, int *result_count, exec_error *error,
        const waste_exec_engine *caller) {
    (void)error; (void)caller; (void)args;
    return guest_posix_result(arg_count == 0 ?
        native_store_setsid(data) : -POSIX_EINVAL, results, result_count);
}

static exec_status guest_posix_tcgetpgrp_v1(void *data, const wasm_value *args,
        int arg_count, wasm_value *results, int *result_count, exec_error *error,
        const waste_exec_engine *caller) {
    native_store *store = data;
    (void)error; (void)caller;
    int value = -POSIX_EINVAL;
    if (store && arg_count == 1) {
        value = posix_kernel_terminal_session(store->kernel, args[0].i32);
        if (value >= 0) value = posix_kernel_terminal_get_foreground_pgid(
            store->kernel, args[0].i32);
    }
    return guest_posix_result(value, results, result_count);
}

static exec_status guest_posix_sigset_init(void *data, const wasm_value *args,
        int arg_count, wasm_value *results, int *result_count,
        const waste_exec_engine *caller, int fill) {
    posix_sigset set;
    uint8_t bytes[POSIX_SIGSET_BYTES];
    int status = 0;
    if (arg_count != 1) status = -POSIX_EINVAL;
    else if (!args[0].i32 || !caller->memory) status = -POSIX_EFAULT;
    else {
        for (size_t i = 0; i < POSIX_SIGSET_BYTES / sizeof(uint32_t); i++)
            set.words[i] = fill ? UINT32_MAX : 0;
        posix_sigset_encode(bytes, &set);
        if (!guest_posix_write_guest(caller->memory, (uint32_t)args[0].i32,
                                      bytes, sizeof(bytes))) status = -POSIX_EFAULT;
    }
    return guest_posix_signal_result(data, caller, status, results, result_count);
}

/* operation: 0 membership, 1 add, 2 delete. Copy before changing guest bytes. */
static exec_status guest_posix_sigset_member(void *data, const wasm_value *args,
        int arg_count, wasm_value *results, int *result_count,
        const waste_exec_engine *caller, int operation) {
    uint8_t bytes[POSIX_SIGSET_BYTES];
    posix_sigset set;
    int status = 0;
    if (arg_count != 2 || args[1].i32 < 1 || args[1].i32 > POSIX_SIGNAL_MAX)
        status = -POSIX_EINVAL;
    else if (!args[0].i32 || !guest_posix_read_guest(caller->memory,
            (uint32_t)args[0].i32, bytes, sizeof(bytes))) status = -POSIX_EFAULT;
    else {
        uint32_t bit = (uint32_t)(args[1].i32 - 1);
        uint32_t mask = UINT32_C(1) << (bit % 32);
        posix_sigset_decode(&set, bytes);
        if (!operation) status = (set.words[bit / 32] & mask) != 0;
        else {
            if (operation == 1) set.words[bit / 32] |= mask;
            else set.words[bit / 32] &= ~mask;
            posix_sigset_encode(bytes, &set);
            if (!guest_posix_write_guest(caller->memory, (uint32_t)args[0].i32,
                                          bytes, sizeof(bytes))) status = -POSIX_EFAULT;
        }
    }
    return guest_posix_signal_result(data, caller, status, results, result_count);
}

static exec_status guest_posix_sigemptyset(void *data, const wasm_value *args,
        int arg_count, wasm_value *results, int *result_count, exec_error *error,
        const waste_exec_engine *caller) {
    (void)error;
    return guest_posix_sigset_init(data, args, arg_count, results, result_count, caller, 0);
}

static exec_status guest_posix_sigfillset(void *data, const wasm_value *args,
        int arg_count, wasm_value *results, int *result_count, exec_error *error,
        const waste_exec_engine *caller) {
    (void)error;
    return guest_posix_sigset_init(data, args, arg_count, results, result_count, caller, 1);
}

static exec_status guest_posix_sigaddset(void *data, const wasm_value *args,
        int arg_count, wasm_value *results, int *result_count, exec_error *error,
        const waste_exec_engine *caller) {
    (void)error;
    return guest_posix_sigset_member(data, args, arg_count, results, result_count, caller, 1);
}

static exec_status guest_posix_sigdelset(void *data, const wasm_value *args,
        int arg_count, wasm_value *results, int *result_count, exec_error *error,
        const waste_exec_engine *caller) {
    (void)error;
    return guest_posix_sigset_member(data, args, arg_count, results, result_count, caller, 2);
}

static exec_status guest_posix_sigismember(void *data, const wasm_value *args,
        int arg_count, wasm_value *results, int *result_count, exec_error *error,
        const waste_exec_engine *caller) {
    (void)error;
    return guest_posix_sigset_member(data, args, arg_count, results, result_count, caller, 0);
}

static exec_status guest_posix_self_signal(native_store *store,
        const waste_exec_engine *caller, exec_error *error);

static exec_status guest_posix_sigprocmask_impl(void *data, const wasm_value *args,
        int arg_count, wasm_value *results, int *result_count, exec_error *error,
        const waste_exec_engine *caller, int versioned) {
    native_store *store = data;
    posix_sigset current, requested, next;
    uint8_t bytes[POSIX_SIGSET_BYTES];
    int status = 0;
    (void)error;
    if (!store || !store->kernel || arg_count != 3)
        status = -POSIX_EINVAL;
    else if (args[1].i32 && (args[0].i32 < 0 || args[0].i32 > 2))
        status = -POSIX_EINVAL;
    else {
        posix_kernel_get_signal_mask(store->kernel, &current);
        next = current;
        /* Decode the input before writing oldset, including when they alias. */
        if (args[1].i32) {
            if (!guest_posix_read_guest(caller->memory, (uint32_t)args[1].i32,
                                        bytes, sizeof(bytes))) status = -POSIX_EFAULT;
            else {
                posix_sigset_decode(&requested, bytes);
                for (size_t i = 0; i < POSIX_SIGSET_BYTES / sizeof(uint32_t); i++) {
                    if (args[0].i32 == 0) next.words[i] |= requested.words[i];
                    else if (args[0].i32 == 1) next.words[i] &= ~requested.words[i];
                    else next.words[i] = requested.words[i];
                }
                next.words[0] &= ~((UINT32_C(1) << (POSIX_SIGKILL - 1)) |
                                  (UINT32_C(1) << (POSIX_SIGSTOP - 1)));
            }
        }
        if (!status && args[2].i32) {
            posix_sigset_encode(bytes, &current);
            if (!guest_posix_write_guest(caller->memory, (uint32_t)args[2].i32,
                                          bytes, sizeof(bytes))) status = -POSIX_EFAULT;
        }
        if (!status && args[1].i32) posix_kernel_set_signal_mask(store->kernel, &next);
    }
    if (!status && args[1].i32) {
        /* Newly unblocked pending signals must run before this call returns;
         * otherwise a later READ incorrectly consumes the old notification. */
        exec_status delivered = guest_posix_self_signal(store, caller, error);
        if (delivered != EXEC_OK) return delivered;
    }
    return versioned ? guest_posix_result(status, results, result_count) :
        guest_posix_signal_result(store, caller, status, results, result_count);
}

static exec_status guest_posix_sigprocmask(void *data, const wasm_value *args,
        int arg_count, wasm_value *results, int *result_count, exec_error *error,
        const waste_exec_engine *caller) {
    return guest_posix_sigprocmask_impl(data, args, arg_count, results, result_count, error, caller, 0);
}

static exec_status guest_posix_sigpending(void *data, const wasm_value *args,
        int arg_count, wasm_value *results, int *result_count, exec_error *error,
        const waste_exec_engine *caller) {
    native_store *store = data;
    posix_sigset blocked, pending = {{0, 0, 0, 0}};
    uint8_t bytes[POSIX_SIGSET_BYTES];
    int status = 0;
    (void)error;
    if (!store || !store->kernel || arg_count != 1) status = -POSIX_EINVAL;
    else if (!args[0].i32) status = -POSIX_EFAULT;
    else {
        posix_kernel_alarm_poll(store->kernel);
        posix_kernel_get_signal_mask(store->kernel, &blocked);
        for (int signal = 1; signal <= POSIX_SIGNAL_MAX; signal++) {
            uint32_t bit = (uint32_t)(signal - 1);
            uint32_t mask = UINT32_C(1) << (bit % 32);
            if ((blocked.words[bit / 32] & mask) &&
                posix_kernel_signal_pending(store->kernel, signal))
                pending.words[bit / 32] |= mask;
        }
        posix_sigset_encode(bytes, &pending);
        if (!guest_posix_write_guest(caller->memory, (uint32_t)args[0].i32,
                                      bytes, sizeof(bytes))) status = -POSIX_EFAULT;
    }
    return guest_posix_signal_result(store, caller, status, results, result_count);
}

/* Compiled C actions use handler + 128-bit mask + flags. Table-free legacy
 * WAT probes retain their 20-byte prefix. Decode before writing aliased output. */
static exec_status guest_posix_sigaction_impl(void *data, const wasm_value *args,
                                          int arg_count, wasm_value *results,
                                          int *result_count, exec_error *error,
                                          const waste_exec_engine *caller,
                                          int versioned) {
    native_store *store = data;
    if (!store || !store->kernel || arg_count != 3)
        return guest_posix_result(-POSIX_EINVAL, results, result_count);
    int signal = args[0].i32;
    uint32_t action_ptr = (uint32_t)args[1].i32, old_ptr = (uint32_t)args[2].i32;
    uint32_t old_handler;
    posix_sigset old_mask;
    if (posix_kernel_signal_get_handler(store->kernel, signal, &old_handler) ||
        posix_kernel_signal_get_action_mask(store->kernel, signal, &old_mask))
        return guest_posix_result(-POSIX_EINVAL, results, result_count);
    uint8_t action[24] = {0}, old[24] = {0};
    size_t size = versioned || caller->table_count ? sizeof(action) : 20;
    exec_memory *memory = NULL;
    (void)error;
    if (guest_posix_memory(caller, &memory, error) != EXEC_OK ||
        (action_ptr && !guest_posix_read_guest(memory, action_ptr, action, size)) ||
        (old_ptr && !guest_posix_read_guest(memory, old_ptr, old, size)))
        return guest_posix_result(-POSIX_EFAULT, results, result_count);
    uint32_t handler = 0, flags = 0;
    posix_sigset mask;
    posix_signal_disposition disposition = POSIX_SIGNAL_DEFAULT;
    if (action_ptr) {
        for (unsigned i = 0; i < 4; i++) {
            handler |= (uint32_t)action[i] << (8u * i);
            flags |= (uint32_t)action[20 + i] << (8u * i);
        }
        posix_sigset_decode(&mask, action + 4);
        /* The kernel implements ordinary handlers and restartable reads.
         * Reject unsupported flags before changing either output or state. */
        if (flags & ~POSIX_SA_RESTART)
            return guest_posix_result(-POSIX_EINVAL, results, result_count);
        if (versioned && handler == UINT32_MAX)
            return guest_posix_result(-POSIX_EINVAL, results, result_count);
        disposition = handler == POSIX_SIG_DFL ? POSIX_SIGNAL_DEFAULT :
            handler == POSIX_SIG_IGN || handler == 1 ? POSIX_SIGNAL_IGNORE : POSIX_SIGNAL_HANDLER;
        if ((signal == POSIX_SIGKILL || signal == POSIX_SIGSTOP) &&
            disposition != POSIX_SIGNAL_DEFAULT)
            return guest_posix_result(-POSIX_EINVAL, results, result_count);
    }
    if (old_ptr) {
        /* Legacy kernel/WAT SIG_IGN is -2; public C's sentinel is one. */
        if (versioned && old_handler == POSIX_SIG_IGN) old_handler = 1;
        guest_posix_le32(old, old_handler);
        posix_sigset_encode(old + 4, &old_mask);
        guest_posix_le32(old + 20, store->kernel->signal_action_flags[signal]);
        if (!guest_posix_write_guest(memory, old_ptr, old, size))
            return guest_posix_result(-POSIX_EFAULT, results, result_count);
    }
    if (action_ptr) {
        posix_kernel_signal_set_disposition(store->kernel, signal, disposition);
        posix_kernel_signal_set_handler(store->kernel, signal, handler);
        posix_kernel_signal_set_action_mask(store->kernel, signal, &mask);
        store->kernel->signal_action_flags[signal] = flags;
    }
    return guest_posix_result(0, results, result_count);
}

static exec_status guest_posix_sigaction(void *data, const wasm_value *args,
        int arg_count, wasm_value *results, int *result_count, exec_error *error,
        const waste_exec_engine *caller) {
    return guest_posix_sigaction_impl(data, args, arg_count, results,
                                      result_count, error, caller, 0);
}

/* Fixed 24-byte C ABI, also for actions whose module has no function table.
 * Like other versioned boundaries, failures are negative POSIX errno. */
static exec_status guest_posix_sigaction_v1(void *data, const wasm_value *args,
        int arg_count, wasm_value *results, int *result_count, exec_error *error,
        const waste_exec_engine *caller) {
    return guest_posix_sigaction_impl(data, args, arg_count, results,
                                      result_count, error, caller, 1);
}

static exec_status guest_posix_isatty(void *data, const wasm_value *args,
                                       int arg_count, wasm_value *results,
                                       int *result_count, exec_error *error,
                                       const waste_exec_engine *caller) {
    (void)error; (void)caller;
    if (arg_count != 1) return guest_posix_result(-POSIX_EINVAL, results, result_count);
    native_store *store = (native_store *)data;
    return guest_posix_result(store->kernel &&
        posix_kernel_isatty(store->kernel, args[0].i32) ? 1 : 0,
        results, result_count);
}

static exec_status guest_posix_tcgetattr(void *data, const wasm_value *args,
                                          int arg_count, wasm_value *results,
                                          int *result_count, exec_error *error,
                                          const waste_exec_engine *caller) {
    native_store *store = (native_store *)data;
    exec_memory *memory = NULL;
    uint8_t bytes[sizeof(posix_termios)];
    posix_termios termios;
    if (arg_count != 2 || !store->kernel ||
        guest_posix_memory(caller, &memory, error) != EXEC_OK ||
        posix_kernel_tcgetattr(store->kernel, args[0].i32, &termios) < 0)
        return guest_posix_result(-POSIX_EBADF, results, result_count);
    memcpy(bytes, &termios, sizeof(termios));
    if (!guest_posix_write_guest(memory, (uint32_t)args[1].i32,
                                  bytes, sizeof(bytes)))
        return guest_posix_result(-POSIX_EFAULT, results, result_count);
    return guest_posix_result(0, results, result_count);
}

static exec_status guest_posix_tcsetattr(void *data, const wasm_value *args,
                                          int arg_count, wasm_value *results,
                                          int *result_count, exec_error *error,
                                          const waste_exec_engine *caller) {
    native_store *store = (native_store *)data;
    exec_memory *memory = NULL;
    uint8_t bytes[sizeof(posix_termios)];
    posix_termios termios;
    if (arg_count != 3 || !store->kernel ||
        guest_posix_memory(caller, &memory, error) != EXEC_OK ||
        !guest_posix_read_guest(memory, (uint32_t)args[2].i32,
                                 bytes, sizeof(bytes)))
        return guest_posix_result(-POSIX_EFAULT, results, result_count);
    memcpy(&termios, bytes, sizeof(termios));
    return guest_posix_result(posix_kernel_tcsetattr(store->kernel, args[0].i32,
                                                       &termios),
                               results, result_count);
}

static exec_status guest_posix_ioctl(void *data, const wasm_value *args,
                                      int arg_count, wasm_value *results,
                                      int *result_count, exec_error *error,
                                      const waste_exec_engine *caller) {
    native_store *store = (native_store *)data;
    exec_memory *memory = NULL;
    if (arg_count != 3 || !store->kernel ||
        guest_posix_memory(caller, &memory, error) != EXEC_OK)
        return guest_posix_result(-POSIX_EFAULT, results, result_count);
    if (args[1].i32 == POSIX_TIOCGWINSZ) {
        posix_winsize winsize;
        if (posix_kernel_terminal_get_winsize(store->kernel, args[0].i32,
                                               &winsize) < 0)
            return guest_posix_result(-POSIX_EBADF, results, result_count);
        if (!guest_posix_write_guest(memory, (uint32_t)args[2].i32,
                                      &winsize, sizeof(winsize)))
            return guest_posix_result(-POSIX_EFAULT, results, result_count);
        return guest_posix_result(0, results, result_count);
    }
    if (args[1].i32 == POSIX_TIOCSWINSZ) {
        posix_winsize winsize;
        if (!guest_posix_read_guest(memory, (uint32_t)args[2].i32,
                                     &winsize, sizeof(winsize)))
            return guest_posix_result(-POSIX_EFAULT, results, result_count);
        return guest_posix_result(posix_kernel_terminal_set_winsize(
            store->kernel, args[0].i32, &winsize), results, result_count);
    }
    if (args[1].i32 == POSIX_FIONREAD) {
        int available = 0;
        int status = posix_kernel_fionread(store->kernel, args[0].i32,
                                            &available);
        if (status < 0)
            return guest_posix_result(status, results, result_count);
        if (!guest_posix_write_guest(memory, (uint32_t)args[2].i32,
                                      &available, sizeof(available)))
            return guest_posix_result(-POSIX_EFAULT, results, result_count);
        return guest_posix_result(0, results, result_count);
    }
    return guest_posix_result(-POSIX_EINVAL, results, result_count);
}

static exec_status guest_posix_tcflow(void *data, const wasm_value *args,
                                       int arg_count, wasm_value *results,
                                       int *result_count, exec_error *error,
                                       const waste_exec_engine *caller) {
    (void)error; (void)caller;
    native_store *store = (native_store *)data;
    if (arg_count != 2 || !store->kernel)
        return guest_posix_result(-POSIX_EFAULT, results, result_count);
    return guest_posix_result(posix_kernel_tcflow(store->kernel,
                                                   args[0].i32, args[1].i32),
                                results, result_count);
}

static exec_status guest_posix_getdtablesize(
        void *data, const wasm_value *args, int arg_count,
        wasm_value *results, int *result_count, exec_error *error,
        const waste_exec_engine *caller) {
    native_store *store = data;
    (void)args; (void)arg_count; (void)error; (void)caller;
    uint64_t current, maximum;
    int status = posix_kernel_getrlimit(store ? store->kernel : NULL,
                                       WASTE_RLIMIT_NOFILE,&current,&maximum);
    return guest_posix_result(status ? status : (int32_t)current, results, result_count);
}

static exec_status guest_posix_i32_negative(void *data,
                                             const wasm_value *args,
                                             int arg_count,
                                             wasm_value *results,
                                             int *result_count,
                                             exec_error *error,
                                             const waste_exec_engine *caller) {
    (void)data; (void)args; (void)arg_count; (void)error; (void)caller;
    return guest_posix_result(-1, results, result_count);
}

static exec_status guest_posix_void(void *data, const wasm_value *args,
                                     int arg_count, wasm_value *results,
                                     int *result_count, exec_error *error,
                                     const waste_exec_engine *caller) {
    (void)data; (void)args; (void)arg_count; (void)results; (void)error;
    (void)caller;
    *result_count = 0;
    return EXEC_OK;
}

static exec_status guest_posix_exit(void *data, const wasm_value *args,
                                     int arg_count, wasm_value *results,
                                     int *result_count, exec_error *error,
                                     const waste_exec_engine *caller) {
    (void)data; (void)results; (void)caller;
    if (arg_count != 1) return guest_posix_result(-POSIX_EINVAL, results,
                                                   result_count);
    if (error) {
        error->status = EXEC_ERROR_EXIT;
        error->exit_code = args[0].i32 & 0xff;
    }
    *result_count = 0;
    return EXEC_ERROR_EXIT;
}

static exec_status guest_posix_getrusage(void *data, const wasm_value *args,
        int arg_count, wasm_value *results, int *result_count, exec_error *error,
        const waste_exec_engine *caller) {
    native_store *store = data;
    (void)error;
    int valid = arg_count == 2 && (args[0].i32 == WASTE_RUSAGE_SELF ||
                                  args[0].i32 == WASTE_RUSAGE_CHILDREN);
    /* No guest CPU-accounting capability. Match libc's unsupported contract
     * without accessing the destination or reporting invented zero usage. */
    guest_posix_set_errno(store, caller, valid ? POSIX_ENOSYS : POSIX_EINVAL);
    return guest_posix_result(-1, results, result_count);
}

/* A self-directed unblocked signal must run before kill/raise returns. In
 * particular Readline restores the application's action only for that call. */
static exec_status guest_posix_self_signal(native_store *store,
        const waste_exec_engine *caller, exec_error *error) {
    native_process_capsule *capsule = native_store_active_capsule(store);
    /* Fork retains application semantics while its evaluator clone owns the
     * private image; the executable-image descriptor itself is not borrowed. */
    if (!capsule || !capsule->is_application ||
        !posix_kernel_signal_interrupt(store->kernel))
        return EXEC_OK;
    int restart = 0;
    return guest_posix_deliver_signal(store, caller, &restart, error);
}

/* abort must terminate even when SIGABRT is ignored, blocked, or a handler
 * returns. Invoke a caught handler once, then force the default disposition.
 * This terminates only the guest capsule; the runtime and parent stay alive. */
static exec_status guest_posix_abort(void *data, const wasm_value *args,
        int arg_count, wasm_value *results, int *result_count, exec_error *error,
        const waste_exec_engine *caller) {
    native_store *store = data;
    (void)args; (void)results;
    *result_count = 0;
    if (!store || !store->kernel || arg_count != 0)
        return exec_fail(error, EXEC_ERROR_TRAP, "invalid abort call");
    posix_kernel *kernel = store->kernel;
    posix_sigset mask;
    posix_kernel_get_signal_mask(kernel, &mask);
    mask.words[(POSIX_SIGABRT - 1) / 32] &=
        ~(UINT32_C(1) << ((POSIX_SIGABRT - 1) % 32));
    posix_kernel_set_signal_mask(kernel, &mask);
    posix_kernel_signal_clear(kernel, POSIX_SIGABRT);
    if (!posix_kernel_thread(kernel)->aborting) {
        posix_kernel_thread(kernel)->aborting = 1;
        int restart = 0;
        exec_status status = guest_posix_handle_signal(store, caller,
            POSIX_SIGABRT, NULL, &restart, error);
        if (status != EXEC_OK) {
            posix_kernel_thread(kernel)->aborting = 0;
            return status;
        }
    }
    posix_kernel_signal_set_disposition(kernel, POSIX_SIGABRT, POSIX_SIGNAL_DEFAULT);
    posix_kernel_signal_set_handler(kernel, POSIX_SIGABRT, 0);
    exec_fail(error, EXEC_ERROR_EXIT, "process aborted by SIGABRT");
    error->signal = POSIX_SIGABRT;
    error->exit_code = 128 + POSIX_SIGABRT;
    return EXEC_ERROR_EXIT;
}

static exec_status guest_posix_raise(void *data, const wasm_value *args,
        int arg_count, wasm_value *results, int *result_count, exec_error *error,
        const waste_exec_engine *caller) {
    native_store *store = data;
    if (!store || arg_count != 1 || args[0].i32 < 1 || args[0].i32 > POSIX_SIGNAL_MAX)
        return guest_posix_result(-POSIX_EINVAL, results, result_count);
    posix_signal_info info = {.code = POSIX_SI_TKILL, .pid = store->active_pid,
        .uid = store->kernel->real_uid};
    int value = posix_kernel_thread_signal_raise_info(store->kernel,
        posix_kernel_thread(store->kernel)->tid, args[0].i32, &info);
    if (!value) {
        exec_status status = guest_posix_self_signal(store, caller, error);
        if (status != EXEC_OK) return status;
    }
    return guest_posix_result(value, results, result_count);
}

static exec_status guest_posix_kill(void *data, const wasm_value *args,
        int arg_count, wasm_value *results, int *result_count, exec_error *error,
        const waste_exec_engine *caller) {
    native_store *store = data;
    if (!store || arg_count != 2)
        return guest_posix_result(-POSIX_EINVAL, results, result_count);
    if (args[0].i32 == INT32_MIN) {
        guest_posix_set_errno(store, caller, POSIX_EINVAL);
        return guest_posix_result(-1, results, result_count);
    }
    int pid = args[0].i32, signal = args[1].i32, value;
    if (pid <= 0) {
        int group = pid == 0 ? posix_kernel_getpgid(store->kernel) : -pid;
        value = native_store_signal_process_group(store, group, signal);
        value = value > 0 ? 0 : value < 0 ? value : -POSIX_ESRCH;
    } else value = native_store_signal_process(store, pid, signal);
    if (value < 0) {
        guest_posix_set_errno(store, caller, -value);
        return guest_posix_result(-1, results, result_count);
    }
    if (!value && signal != 0) {
        exec_status status = guest_posix_self_signal(store, caller, error);
        if (status != EXEC_OK) return status;
    }
    return guest_posix_result(value, results, result_count);
}

static exec_status guest_posix_killpg(void *data, const wasm_value *args,
        int arg_count, wasm_value *results, int *result_count, exec_error *error,
        const waste_exec_engine *caller) {
    if (arg_count != 2)
        return guest_posix_result(-POSIX_EINVAL, results, result_count);
    if (args[0].i32 < 0) {
        guest_posix_set_errno((native_store *)data, caller, POSIX_EINVAL);
        return guest_posix_result(-1, results, result_count);
    }
    wasm_value values[2] = {i32_value((uint32_t)-args[0].i32), args[1]};
    return guest_posix_kill(data, values, 2, results, result_count, error, caller);
}

static uint32_t guest_posix_flock_word(const uint8_t *bytes) {
    return (uint32_t)bytes[0] | ((uint32_t)bytes[1] << 8) |
           ((uint32_t)bytes[2] << 16) | ((uint32_t)bytes[3] << 24);
}

static uint64_t guest_posix_flock_qword(const uint8_t *bytes) {
    return guest_posix_flock_word(bytes) | ((uint64_t)guest_posix_flock_word(bytes + 4) << 32);
}

static exec_status guest_posix_fcntl_common(void *data, const wasm_value *args,
                                      int arg_count, wasm_value *results,
                                      int *result_count, exec_error *error,
                                      const waste_exec_engine *caller, int wide) {
    native_store *store = (native_store *)data;
    int fd, command, result = -POSIX_EINVAL;
    if (store && store->kernel && arg_count >= 2) {
        fd = args[0].i32;
        command = args[1].i32;
        if (command == POSIX_F_SETLKW && guest_posix_cancellation_wait_pending(store)) {
            posix_kernel_cancel_wait(store->kernel);
            guest_posix_set_errno(store, caller, POSIX_ECANCELED);
            return guest_posix_result(-1, results, result_count);
        }
        if ((command == POSIX_F_GETLK || command == POSIX_F_SETLK ||
             command == POSIX_F_SETLKW) && arg_count >= 3) {
            uint8_t bytes[WASTE_FLOCK64_BYTES];
            size_t size = wide ? WASTE_FLOCK64_BYTES : WASTE_FLOCK_BYTES;
            uint32_t pointer = (uint32_t)args[2].i32;
            if (!pointer || !caller || !guest_posix_read_guest(caller->memory,
                    pointer, bytes, size)) {
                if (command == POSIX_F_SETLKW) posix_kernel_cancel_wait(store->kernel);
                result = -POSIX_EFAULT;
            } else {
                posix_flock lock = {
                    (int16_t)((uint16_t)bytes[WASTE_FLOCK_TYPE_OFFSET] |
                        ((uint16_t)bytes[WASTE_FLOCK_TYPE_OFFSET + 1] << 8)),
                    (int16_t)((uint16_t)bytes[WASTE_FLOCK_WHENCE_OFFSET] |
                        ((uint16_t)bytes[WASTE_FLOCK_WHENCE_OFFSET + 1] << 8)),
                    (wide ? (int64_t)guest_posix_flock_qword(bytes + WASTE_FLOCK64_START_OFFSET) :
                     (int32_t)guest_posix_flock_word(bytes + WASTE_FLOCK_START_OFFSET)),
                    (wide ? (int64_t)guest_posix_flock_qword(bytes + WASTE_FLOCK64_LEN_OFFSET) :
                     (int32_t)guest_posix_flock_word(bytes + WASTE_FLOCK_LEN_OFFSET)),
                    (int32_t)guest_posix_flock_word(bytes + (wide ? WASTE_FLOCK64_PID_OFFSET : WASTE_FLOCK_PID_OFFSET))
                };
                do {
                    result = wide ? posix_kernel_record_lock64(store->kernel, fd, command, &lock) :
                                    posix_kernel_record_lock(store->kernel, fd, command, &lock);
                    if (result != -POSIX_EINTR) break;
                    int restart = 0;
                    exec_status status = guest_posix_deliver_signal(store, caller, &restart, error);
                    if (status != EXEC_OK) return status;
                    if (!restart) break;
                } while (1);
                if (result == -POSIX_EAGAIN && command == POSIX_F_SETLKW) {
                    error->status = EXEC_YIELD;
                    error->yield_reason = EXEC_YIELD_SELECT;
                    return EXEC_YIELD;
                }
                if (result >= 0 && command == POSIX_F_GETLK) {
                    bytes[WASTE_FLOCK_TYPE_OFFSET] = (uint8_t)lock.type;
                    bytes[WASTE_FLOCK_TYPE_OFFSET + 1] = (uint8_t)((unsigned)lock.type >> 8);
                    bytes[WASTE_FLOCK_WHENCE_OFFSET] = (uint8_t)lock.whence;
                    bytes[WASTE_FLOCK_WHENCE_OFFSET + 1] = (uint8_t)((unsigned)lock.whence >> 8);
                    if (wide) {
                        guest_posix_le64(bytes + WASTE_FLOCK64_START_OFFSET, (uint64_t)lock.start);
                        guest_posix_le64(bytes + WASTE_FLOCK64_LEN_OFFSET, (uint64_t)lock.length);
                    } else {
                        guest_posix_le32(bytes + WASTE_FLOCK_START_OFFSET, (uint32_t)lock.start);
                        guest_posix_le32(bytes + WASTE_FLOCK_LEN_OFFSET, (uint32_t)lock.length);
                    }
                    guest_posix_le32(bytes + (wide ? WASTE_FLOCK64_PID_OFFSET : WASTE_FLOCK_PID_OFFSET), (uint32_t)lock.pid);
                    if (!guest_posix_write_guest(caller->memory, pointer, bytes, size))
                        result = -POSIX_EFAULT;
                }
            }
        } else if ((command == POSIX_F_DUPFD ||
             command == POSIX_F_DUPFD_CLOEXEC) && arg_count >= 3) {
            result = posix_kernel_dupfd(store->kernel, fd, args[2].i32,
                command == POSIX_F_DUPFD_CLOEXEC);
        } else if (command == POSIX_F_GETFD) {
            result = posix_kernel_get_cloexec(store->kernel, fd);
        } else if (command == POSIX_F_SETFD && arg_count >= 3) {
            result = posix_kernel_set_cloexec(store->kernel, fd,
                                               args[2].i32);
        } else if (command == POSIX_F_GETFL) {
            result = posix_kernel_get_status_flags(store->kernel, fd);
        } else if (command == POSIX_F_SETFL && arg_count >= 3) {
            result = posix_kernel_set_status_flags(store->kernel, fd, args[2].i32);
        }
    }
    if (result < 0) {
        guest_posix_set_errno(store, caller, -result);
        result = -1;
    }
    return guest_posix_result(result, results, result_count);
}

/* C variadic arguments in guest images are passed in its Wasm stack area.
 * A direct fixed-width host import instead receives the argument value. Keep
 * those ABIs distinct so an F_DUPFD minimum is never mistaken for a pointer. */
static exec_status guest_posix_fcntl(void *data, const wasm_value *args,
        int argc, wasm_value *results, int *count, exec_error *error,
        const waste_exec_engine *caller) {
    return guest_posix_fcntl_common(data, args, argc, results, count, error, caller, 0);
}

static exec_status guest_posix_fcntl64_v1(void *data, const wasm_value *args,
        int argc, wasm_value *results, int *count, exec_error *error,
        const waste_exec_engine *caller) {
    return guest_posix_fcntl_common(data, args, argc, results, count, error, caller, 1);
}

static exec_status guest_posix_fcntl_varargs(
        void *data, const wasm_value *args, int arg_count,
        wasm_value *results, int *result_count, exec_error *error,
        const waste_exec_engine *caller) {
    wasm_value fixed_args[3];
    int32_t argument = 0;
    int command;
    if (arg_count != 3 || !caller || !caller->memory) {
        native_store *store = data;
        if (store && store->kernel && arg_count >= 2 &&
            args[1].i32 == POSIX_F_SETLKW) posix_kernel_cancel_wait(store->kernel);
        guest_posix_set_errno((native_store *)data, caller, POSIX_EFAULT);
        return guest_posix_result(-1, results, result_count);
    }
    command = args[1].i32;
    if (command == POSIX_F_DUPFD ||
        command == POSIX_F_DUPFD_CLOEXEC || command == POSIX_F_SETFD ||
        command == POSIX_F_SETFL ||
        command == POSIX_F_GETLK || command == POSIX_F_SETLK || command == POSIX_F_SETLKW) {
        uint8_t bytes[4];
        uint32_t pointer = (uint32_t)args[2].i32;
        if (!pointer ||
            !guest_posix_read_guest(caller->memory, pointer, bytes,
                                    sizeof(bytes))) {
            native_store *store = data;
            if (store && store->kernel && command == POSIX_F_SETLKW)
                posix_kernel_cancel_wait(store->kernel);
            guest_posix_set_errno((native_store *)data, caller, POSIX_EFAULT);
            return guest_posix_result(-1, results, result_count);
        }
        argument = (int32_t)((uint32_t)bytes[0] |
                   ((uint32_t)bytes[1] << 8) |
                   ((uint32_t)bytes[2] << 16) |
                   ((uint32_t)bytes[3] << 24));
    }
    fixed_args[0] = args[0];
    fixed_args[1] = args[1];
    fixed_args[2].type = WASM_VALTYPE_I32;
    fixed_args[2].i32 = argument;
    return guest_posix_fcntl(data, fixed_args, 3, results, result_count,
                             error, caller);
}

static exec_status guest_posix_getcwd(void *data, const wasm_value *args,
                                       int arg_count, wasm_value *results,
                                       int *result_count,
                                       exec_error *error,
                                       const waste_exec_engine *caller) {
    native_store *store = (native_store *)data;
    exec_memory *memory = (void *)0;
    uint8_t *buffer;
    uint32_t offset;
    uint32_t capacity;
    if (arg_count != 2 ||
        guest_posix_memory(caller, &memory, error) != EXEC_OK)
        return guest_posix_result(0, results, result_count);
    offset = (uint32_t)args[0].i32;
    capacity = (uint32_t)args[1].i32;
    if (offset == 0) {
        uint32_t malloc_index;
        wasm_value malloc_arg;
        wasm_value malloc_result;
        int malloc_result_count = 0;
        /* The returned pointer belongs to the calling image.  Allocating from
         * the registered env module produces an address in a different Wasm
         * linear memory, which makes getcwd(NULL, 0) unusable for exec'd
         * utilities such as pwd. */
        if (!caller || exec_find_export(caller, "malloc", &malloc_index,
                                        error) != EXEC_OK)
            return guest_posix_result(0, results, result_count);
        malloc_arg.type = WASM_VALTYPE_I32;
        /* POSIX getcwd(NULL, 0) asks libc to allocate a result large enough
         * for the current directory. The old two-byte placeholder forced the
         * guest fallback path and could recurse through gnulib's getcwd
         * implementation. Use the engine's bounded pathname limit. */
        malloc_arg.i32 = POSIX_PATH_MAX;
        if (guest_posix_invoke_sync(caller->execution_control,
                                    (waste_exec_engine *)caller, malloc_index,
                                    &malloc_arg, 1, &malloc_result,
                                    &malloc_result_count, error) != EXEC_OK ||
            malloc_result_count != 1)
            return guest_posix_result(0, results, result_count);
        offset = (uint32_t)malloc_result.i32;
        capacity = POSIX_PATH_MAX;
    }
    if (capacity < 2)
        return guest_posix_result(0, results, result_count);
    buffer = (uint8_t *)malloc(capacity);
    if (!buffer)
        return guest_posix_result(0, results, result_count);
    int cwd_status = store->kernel ? posix_kernel_getcwd(
        store->kernel, (char *)buffer, capacity) : -POSIX_EINVAL;
    if (cwd_status < 0) {
        free(buffer);
        return guest_posix_result(0, results, result_count);
    }
    size_t cwd_length = strlen((const char *)buffer) + 1;
    if (!guest_posix_write_guest(memory, offset, buffer, cwd_length)) {
        free(buffer);
        return guest_posix_result(0, results, result_count);
    }
    free(buffer);
    return guest_posix_result((int32_t)offset, results, result_count);
}

/* libc's waste_kernel:getcwd import uses status-plus-errno semantics. Keep
 * that private ABI distinct from env:getcwd, which follows POSIX and returns
 * the caller's buffer pointer. */
static exec_status guest_posix_kernel_getcwd(void *data, const wasm_value *args,
        int arg_count, wasm_value *results, int *result_count,
        exec_error *error, const waste_exec_engine *caller) {
    exec_status status = guest_posix_getcwd(data, args, arg_count, results,
                                             result_count, error, caller);
    if (status != EXEC_OK) return status;
    if (!result_count || *result_count != 1)
        return exec_fail(error, EXEC_ERROR_TRAP, "getcwd import result count mismatch");
    results[0].i32 = results[0].i32 == 0 ? -POSIX_EIO : 0;
    return EXEC_OK;
}

static exec_status guest_posix_chdir(void *data, const wasm_value *args,
                                      int arg_count, wasm_value *results,
                                      int *result_count, exec_error *error,
                                      const waste_exec_engine *caller) {
    native_store *store = (native_store *)data;
    char *path = NULL;
    size_t length;
    int errno_value = 0;
    if (arg_count != 1 || !guest_posix_guest_path(caller, (uint32_t)args[0].i32,
                                                   &path, &length, &errno_value))
        return guest_posix_result(-1, results, result_count);
    int result = store->kernel ? posix_kernel_path_set_cwd(
        store->kernel, path) : -POSIX_ENOSYS;
    if (result < 0) guest_posix_set_errno(store, caller, -result);
    free(path);
    (void)error;
    return guest_posix_result(result < 0 ? -1 : 0, results, result_count);
}

static exec_status guest_posix_fchdir(void *data, const wasm_value *args,
                                       int arg_count, wasm_value *results,
                                       int *result_count, exec_error *error,
                                       const waste_exec_engine *caller) {
    native_store *store = (native_store *)data;
    if (arg_count < 1)
        return guest_posix_result(-1, results, result_count);
    int result = store->kernel ? posix_kernel_fchdir(store->kernel, args[0].i32)
                               : -POSIX_ENOSYS;
    if (result < 0) guest_posix_set_errno(store, caller, -result);
    (void)error;
    return guest_posix_result(result < 0 ? -1 : 0, results, result_count);
}

static exec_status guest_posix_mkdir(void *data, const wasm_value *args,
                                      int arg_count, wasm_value *results,
                                      int *result_count, exec_error *error,
                                      const waste_exec_engine *caller) {
    native_store *store = (native_store *)data;
    char *path = NULL; size_t length; int errno_value = 0;
    if (arg_count != 2 || !guest_posix_guest_path(caller, (uint32_t)args[0].i32,
                                                   &path, &length, &errno_value))
        return guest_posix_result(-1, results, result_count);
    int result = store->kernel ? posix_kernel_path_mkdir(
        store->kernel, (const uint8_t *)path, length, args[1].i32) : -POSIX_ENOSYS;
    if (result < 0) guest_posix_set_errno(store, caller, -result);
    free(path);
    (void)error;
    return guest_posix_result(result < 0 ? -1 : 0, results, result_count);
}

static exec_status guest_posix_chmod(void *data, const wasm_value *args,
                                      int arg_count, wasm_value *results,
                                      int *result_count, exec_error *error,
                                      const waste_exec_engine *caller) {
    native_store *store = (native_store *)data;
    char *path = NULL; size_t length; int errno_value = 0;
    if (arg_count != 2 || !guest_posix_guest_path(caller,
            (uint32_t)args[0].i32, &path, &length, &errno_value)) {
        guest_posix_set_errno(store, caller, errno_value);
        return guest_posix_result(-1, results, result_count);
    }
    int result = store->kernel ? posix_kernel_path_chmod(
        store->kernel, (const uint8_t *)path, length,
        (uint32_t)args[1].i32) : -POSIX_ENOSYS;
    if (result < 0) guest_posix_set_errno(store, caller, -result);
    free(path);
    (void)error;
    return guest_posix_result(result < 0 ? -1 : 0, results, result_count);
}

static exec_status guest_posix_unlink(void *data, const wasm_value *args,
                                       int arg_count, wasm_value *results,
                                       int *result_count, exec_error *error,
                                       const waste_exec_engine *caller) {
    native_store *store = (native_store *)data;
    char *path = NULL; size_t length; int errno_value = 0;
    if (arg_count != 1 || !guest_posix_guest_path(caller, (uint32_t)args[0].i32,
                                                   &path, &length, &errno_value))
        return guest_posix_result(-1, results, result_count);
    int result = store->kernel ? posix_kernel_path_unlink(
        store->kernel, (const uint8_t *)path, length, 0) : -POSIX_ENOSYS;
    if (result < 0) guest_posix_set_errno(store, caller, -result);
    free(path);
    (void)error;
    return guest_posix_result(result < 0 ? -1 : 0, results, result_count);
}

static exec_status guest_posix_rename(void *data, const wasm_value *args,
                                       int arg_count, wasm_value *results,
                                       int *result_count, exec_error *error,
                                       const waste_exec_engine *caller) {
    native_store *store = (native_store *)data;
    char *source = NULL, *destination = NULL;
    size_t source_length, destination_length;
    int errno_value = 0;
    if (arg_count != 2 || !guest_posix_guest_path(caller, (uint32_t)args[0].i32,
                                                   &source, &source_length, &errno_value) ||
        !guest_posix_guest_path(caller, (uint32_t)args[1].i32,
                                 &destination, &destination_length, &errno_value)) {
        free(source);
        free(destination);
        return guest_posix_result(-1, results, result_count);
    }
    int result = store->kernel ? posix_kernel_path_rename(
        store->kernel, (const uint8_t *)source, source_length,
        (const uint8_t *)destination, destination_length)
        : -POSIX_ENOSYS;
    if (result < 0) guest_posix_set_errno(store, caller, -result);
    free(source);
    free(destination);
    (void)error;
    return guest_posix_result(result < 0 ? -1 : 0, results, result_count);
}

static exec_status guest_posix_readdir(void *data, const wasm_value *args,
                                        int arg_count, wasm_value *results,
                                        int *result_count, exec_error *error,
                                        const waste_exec_engine *caller) {
    native_store *store = (native_store *)data;
    exec_memory *memory = (void *)0;
    uint8_t *name_buffer;
    uint8_t metadata_buffer[POSIX_PATH_METADATA_BYTES];
    posix_path_metadata metadata;
    if (arg_count != 4 || guest_posix_memory(caller, &memory, error) != EXEC_OK)
        return guest_posix_result(-POSIX_EFAULT, results, result_count);
    name_buffer = (uint8_t *)malloc((size_t)args[2].i32);
    if (!name_buffer || !guest_posix_read_guest(memory, (uint32_t)args[3].i32,
                                                 metadata_buffer,
                                                 sizeof(metadata_buffer))) {
        free(name_buffer);
        return guest_posix_result(-POSIX_EFAULT, results, result_count);
    }
    int result = store->kernel ? posix_kernel_readdir(
        store->kernel, args[0].i32, (char *)name_buffer, (size_t)args[2].i32,
        &metadata) : -POSIX_ENOSYS;
    if (result > 0) {
        posix_path_metadata_encode(metadata_buffer, &metadata);
        if (!guest_posix_write_guest(memory, (uint32_t)args[1].i32,
                                      name_buffer, (size_t)args[2].i32) ||
            !guest_posix_write_guest(memory, (uint32_t)args[3].i32,
                                      metadata_buffer, sizeof(metadata_buffer)))
            result = -POSIX_EFAULT;
    }
    free(name_buffer);
    if (result < 0) guest_posix_set_errno(store, caller, -result);
    return guest_posix_result(result, results, result_count);
}

/* Creation validates both strings before changing the namespace. Unlike the
 * executable argv copier, this boundary accepts bounded POSIX input paths. */
static int guest_posix_link_string(const waste_exec_engine *caller,
                                   uint32_t offset, char *out, size_t *length) {
    if (!caller || !caller->memory || !offset) return POSIX_EFAULT;
    exec_error ignored = {0};
    for (size_t i = 0; i < POSIX_PATH_MAX; i++) {
        if (exec_memory_read(caller->memory, (uint64_t)offset + i,
                             out + i, 1, &ignored) != EXEC_OK) return POSIX_EFAULT;
        if (!out[i]) { *length = i; return 0; }
    }
    return POSIX_ENAMETOOLONG;
}

static exec_status guest_posix_realpath_v1(void *data, const wasm_value *args,
                                          int arg_count, wasm_value *results,
                                          int *result_count, exec_error *error,
                                          const waste_exec_engine *caller) {
    native_store *store = (native_store *)data;
    char path[POSIX_PATH_MAX], resolved[POSIX_PATH_NODE_NAME_MAX];
    size_t length;
    (void)error;
    if (arg_count != 3)
        return guest_posix_result(-POSIX_EINVAL, results, result_count);
    if (!args[0].i32)
        return guest_posix_result(-POSIX_EINVAL, results, result_count);
    int status = guest_posix_link_string(caller, (uint32_t)args[0].i32,
                                         path, &length);
    if (status) return guest_posix_result(-status, results, result_count);
    if (!args[1].i32 || !caller || !caller->memory)
        return guest_posix_result(-POSIX_EFAULT, results, result_count);
    status = store && store->kernel ? posix_kernel_realpath(
        store->kernel, (const uint8_t *)path, length, resolved,
        (uint32_t)args[2].i32) : -POSIX_ENOSYS;
    if (status >= 0 && !guest_posix_write_guest(caller->memory,
            (uint32_t)args[1].i32, resolved, (size_t)status + 1))
        status = -POSIX_EFAULT;
    return guest_posix_result(status, results, result_count);
}

static exec_status guest_posix_symlinkat_v1(void *data, const wasm_value *args,
                                            int arg_count, wasm_value *results,
                                            int *result_count, exec_error *error,
                                            const waste_exec_engine *caller) {
    (void)error;
    if (arg_count != 3) return guest_posix_result(-POSIX_EINVAL, results, result_count);
    char target[POSIX_PATH_MAX], path[POSIX_PATH_MAX];
    size_t target_length, path_length;
    int status = guest_posix_link_string(caller, (uint32_t)args[0].i32,
                                         target, &target_length);
    if (!status) status = guest_posix_link_string(caller, (uint32_t)args[2].i32,
                                                 path, &path_length);
    if (status) return guest_posix_result(-status, results, result_count);
    native_store *store = (native_store *)data;
    int result = store && store->kernel ? posix_kernel_symlinkat(store->kernel,
        (const uint8_t *)target, target_length, args[1].i32,
        (const uint8_t *)path, path_length) : -POSIX_ENOSYS;
    return guest_posix_result(result, results, result_count);
}

static exec_status guest_posix_linkat_v1(void *data, const wasm_value *args,
                                         int arg_count, wasm_value *results,
                                         int *result_count, exec_error *error,
                                         const waste_exec_engine *caller) {
    (void)error;
    if (arg_count != 5) return guest_posix_result(-POSIX_EINVAL, results, result_count);
    char old_path[POSIX_PATH_MAX], new_path[POSIX_PATH_MAX];
    size_t old_length, new_length;
    int status = guest_posix_link_string(caller, (uint32_t)args[1].i32,
                                         old_path, &old_length);
    if (!status) status = guest_posix_link_string(caller, (uint32_t)args[3].i32,
                                                 new_path, &new_length);
    if (status) return guest_posix_result(-status, results, result_count);
    native_store *store = (native_store *)data;
    int result = store && store->kernel ? posix_kernel_linkat(store->kernel,
        args[0].i32, (const uint8_t *)old_path, old_length,
        args[2].i32, (const uint8_t *)new_path, new_length,
        args[4].i32) : -POSIX_ENOSYS;
    return guest_posix_result(result, results, result_count);
}

static exec_status guest_posix_readlink(void *data, const wasm_value *args,
                                         int arg_count, wasm_value *results,
                                         int *result_count, exec_error *error,
                                         const waste_exec_engine *caller) {
    native_store *store = (native_store *)data;
    exec_memory *memory = (void *)0;
    char *path = NULL; size_t path_length; uint8_t *buffer;
    int errno_value = 0;
    if (arg_count != 3 || guest_posix_memory(caller, &memory, error) != EXEC_OK ||
        !guest_posix_guest_path(caller, (uint32_t)args[0].i32, &path,
                                 &path_length, &errno_value))
        return guest_posix_result(-POSIX_EFAULT, results, result_count);
    buffer = (uint8_t *)malloc((size_t)args[2].i32);
    if (!buffer) {
        free(path);
        return guest_posix_result(-POSIX_ENOMEM, results, result_count);
    }
    int result = store->kernel ? posix_kernel_path_readlink(
        store->kernel, (const uint8_t *)path, path_length,
        (char *)buffer, (size_t)args[2].i32)
        : -POSIX_ENOSYS;
    if (result > 0 && !guest_posix_write_guest(memory, (uint32_t)args[1].i32,
                                                buffer, (size_t)result))
        result = -POSIX_EFAULT;
    if (result < 0) guest_posix_set_errno(store, caller, -result);
    free(buffer);
    free(path);
    return guest_posix_result(result, results, result_count);
}

static exec_status guest_posix_rmdir(void *data, const wasm_value *args,
                                      int arg_count, wasm_value *results,
                                      int *result_count, exec_error *error,
                                      const waste_exec_engine *caller) {
    native_store *store = (native_store *)data;
    char *path = NULL; size_t length; int errno_value = 0;
    if (arg_count != 1 || !guest_posix_guest_path(caller, (uint32_t)args[0].i32,
                                                   &path, &length, &errno_value))
        return guest_posix_result(-1, results, result_count);
    int result = store->kernel ? posix_kernel_path_unlink(
        store->kernel, (const uint8_t *)path, length, 1) : -POSIX_ENOSYS;
    if (result < 0) guest_posix_set_errno(store, caller, -result);
    free(path);
    (void)error;
    return guest_posix_result(result < 0 ? -1 : 0, results, result_count);
}

static exec_status guest_posix_seek_v1(void *data, const wasm_value *args,
        int argc, wasm_value *results, int *count, exec_error *error,
        const waste_exec_engine *caller) {
    native_store *store = data;
    int64_t position = 0;
    int status = -POSIX_EINVAL;
    (void)error; (void)caller;
    if (store && argc == 4 && (args[3].i64 == INT32_MAX || args[3].i64 == INT64_MAX))
        status = posix_kernel_seek(store->kernel, args[0].i32, args[1].i64,
                                   args[2].i32, args[3].i64, &position);
    results[0] = i64_value((uint64_t)(status < 0 ? status : position));
    *count = 1;
    return EXEC_OK;
}

static exec_status guest_posix_fallocate_v1(void *data, const wasm_value *args,
        int argc, wasm_value *results, int *count, exec_error *error,
        const waste_exec_engine *caller) {
    native_store *store = data;
    (void)caller; (void)error;
    int status = store && argc == 3 ? posix_kernel_fallocate(store->kernel,
        args[0].i32, args[1].i64, args[2].i64) : -POSIX_EINVAL;
    return guest_posix_result(status, results, count);
}

static exec_status guest_posix_fadvise_v1(void *data, const wasm_value *args,
        int argc, wasm_value *results, int *count, exec_error *error,
        const waste_exec_engine *caller) {
    native_store *store = data;
    (void)caller; (void)error;
    int status = store && argc == 4 ? posix_kernel_fadvise(store->kernel,
        args[0].i32, args[1].i64, args[2].i64, args[3].i32) : -POSIX_EINVAL;
    return guest_posix_result(status, results, count);
}

static exec_status guest_posix_positional(void *data, const wasm_value *args,
        int argc, wasm_value *results, int *count, exec_error *error,
        const waste_exec_engine *caller, int writing) {
    native_store *store = data;
    uint8_t buffer[4096];
    (void)error;
    if (!store || !caller || !caller->memory || argc != 4 || args[2].i32 < 0)
        return guest_posix_result(-POSIX_EINVAL, results, count);
    int fd = args[0].i32;
    int64_t offset = args[3].i64;
    uint64_t address = (uint32_t)args[1].i32;
    size_t length = (uint32_t)args[2].i32;
    int status = writing ? posix_kernel_pwrite(store->kernel, fd, NULL, 0, offset) :
                           posix_kernel_pread(store->kernel, fd, NULL, 0, offset);
    if (status < 0 || !length) return guest_posix_result(status, results, count);
    exec_error access = {0};
    if (writing) {
        if ((uint64_t)offset > WASTE_FILE_MAX_BYTES || length > WASTE_FILE_MAX_BYTES - (uint64_t)offset)
            return guest_posix_result(-POSIX_EFBIG, results, count);
        /* Validate the entire input before publishing size or contents. Keep
         * scratch bounded; evaluator execution cannot interleave these passes. */
        for (size_t done = 0; done < length;) {
            size_t chunk = length - done;
            if (chunk > sizeof(buffer)) chunk = sizeof(buffer);
            if (!address || exec_memory_read(caller->memory, address + done, buffer, chunk, &access) != EXEC_OK)
                return guest_posix_result(access.status == EXEC_ERROR_RESOURCE ? -POSIX_ENOMEM : -POSIX_EFAULT,
                                           results, count);
            done += chunk;
        }
        /* Reserve all backing once, avoiding repeated realloc/copy on long
         * writes. Existing larger files, bytes and the OFD cursor are retained. */
        status = posix_kernel_fallocate(store->kernel, fd, offset, (int64_t)length);
        if (status < 0) return guest_posix_result(status, results, count);
    } else {
        uint64_t size = 0;
        status = posix_kernel_file_size(store->kernel, fd, &size);
        if (status < 0) return guest_posix_result(status, results, count);
        if ((uint64_t)offset >= size) return guest_posix_result(0, results, count);
        if (length > size - (uint64_t)offset) length = (size_t)(size - (uint64_t)offset);
        if (!address || exec_memory_prepare_write(caller->memory, address, length, &access) != EXEC_OK)
            return guest_posix_result(access.status == EXEC_ERROR_RESOURCE ? -POSIX_ENOMEM : -POSIX_EFAULT,
                                       results, count);
    }
    size_t done = 0;
    while (done < length) {
        size_t chunk = length - done;
        if (chunk > sizeof(buffer)) chunk = sizeof(buffer);
        if (writing) {
            if (exec_memory_read(caller->memory, address + done, buffer, chunk, &access) != EXEC_OK)
                status = access.status == EXEC_ERROR_RESOURCE ? -POSIX_ENOMEM : -POSIX_EFAULT;
            else status = posix_kernel_pwrite(store->kernel, fd, buffer, chunk, offset + (int64_t)done);
        } else {
            status = posix_kernel_pread(store->kernel, fd, buffer, chunk, offset + (int64_t)done);
            if (status > 0 && exec_memory_write(caller->memory, address + done, buffer,
                                                (size_t)status, &access) != EXEC_OK)
                status = access.status == EXEC_ERROR_RESOURCE ? -POSIX_ENOMEM : -POSIX_EFAULT;
        }
        if (status <= 0) return guest_posix_result(done ? (int32_t)done : status, results, count);
        done += (size_t)status;
    }
    return guest_posix_result((int32_t)done, results, count);
}

static exec_status guest_posix_pread_v1(void *data, const wasm_value *args,
        int argc, wasm_value *results, int *count, exec_error *error,
        const waste_exec_engine *caller) {
    return guest_posix_positional(data, args, argc, results, count, error, caller, 0);
}

static exec_status guest_posix_pwrite_v1(void *data, const wasm_value *args,
        int argc, wasm_value *results, int *count, exec_error *error,
        const waste_exec_engine *caller) {
    return guest_posix_positional(data, args, argc, results, count, error, caller, 1);
}

static exec_status guest_posix_lseek(void *data, const wasm_value *args,
                                      int arg_count, wasm_value *results,
                                      int *result_count, exec_error *error,
                                      const waste_exec_engine *caller) {
    native_store *store = (native_store *)data;
    int64_t result_value = -1;
    int result = arg_count == 3 && store->kernel ? posix_kernel_lseek(
        store->kernel, args[0].i32, args[1].i64, args[2].i32, &result_value)
        : -POSIX_EINVAL;
    if (result < 0) {
        guest_posix_set_errno(store, caller, -result);
        result_value = -1;
    }
    results[0].type = WASM_VALTYPE_I64;
    results[0].i64 = result_value;
    *result_count = 1;
    (void)error;
    return EXEC_OK;
}

static exec_status guest_posix_stat_common(void *data, const wasm_value *args,
                                            int arg_count, wasm_value *results,
                                            int *result_count, exec_error *error,
                                            int follow,
                                            const waste_exec_engine *caller) {
    native_store *store = (native_store *)data;
    exec_memory *memory = (void *)0;
    char *path = NULL;
    size_t path_length;
    uint8_t status[POSIX_GUEST_STAT_BYTES];
    posix_path_metadata metadata;
    posix_guest_stat guest_stat;
    uint32_t links;
    int errno_value = POSIX_ENOSYS;
    if (arg_count != 2 || guest_posix_memory(caller, &memory, error) != EXEC_OK)
        return guest_posix_result(-1, results, result_count);
    if (!guest_posix_guest_path(caller, (uint32_t)args[0].i32, &path,
                                 &path_length, &errno_value) ||
        !guest_posix_read_guest(memory, (uint32_t)args[1].i32,
                                 status, sizeof(status))) {
        guest_posix_set_errno(store, caller, errno_value ? errno_value : POSIX_EFAULT);
        return guest_posix_result(-1, results, result_count);
    }
    int result = store->kernel ? posix_kernel_fstatat_nlink(
        store->kernel, POSIX_AT_FDCWD, (const uint8_t *)path, path_length,
        follow ? 0 : POSIX_AT_SYMLINK_NOFOLLOW, &metadata, &links) : -POSIX_ENOSYS;
    if (result < 0) {
        guest_posix_set_errno(store, caller, -result);
        free(path);
        return guest_posix_result(-1, results, result_count);
    }
    guest_posix_metadata_stat(&metadata, &guest_stat, links);
    posix_guest_stat_encode(status, &guest_stat);
    if (!guest_posix_write_guest(memory, (uint32_t)args[1].i32,
                                  status, sizeof(status))) {
        free(path);
        guest_posix_set_errno(store, caller, POSIX_EFAULT);
        return guest_posix_result(-1, results, result_count);
    }
    free(path);
    return guest_posix_result(0, results, result_count);
}

static exec_status guest_posix_stat(void *data, const wasm_value *args,
                                     int arg_count, wasm_value *results,
                                     int *result_count, exec_error *error,
                                     const waste_exec_engine *caller) {
    return guest_posix_stat_common(data, args, arg_count, results,
                                    result_count, error, 1, caller);
}

static exec_status guest_posix_lstat(void *data, const wasm_value *args,
                                      int arg_count, wasm_value *results,
                                      int *result_count, exec_error *error,
                                      const waste_exec_engine *caller) {
    return guest_posix_stat_common(data, args, arg_count, results,
                                    result_count, error, 0, caller);
}

static exec_status guest_posix_access(void *data, const wasm_value *args,
                                       int arg_count, wasm_value *results,
                                       int *result_count, exec_error *error,
                                       const waste_exec_engine *caller) {
    native_store *store = (native_store *)data;
    char *path = NULL;
    size_t path_length;
    int errno_value = 0;
    if (arg_count != 2 || !guest_posix_guest_path(
            caller, (uint32_t)args[0].i32, &path, &path_length, &errno_value)) {
        guest_posix_set_errno(store, caller, errno_value ? errno_value : POSIX_EFAULT);
        return guest_posix_result(-1, results, result_count);
    }
    int result = store->kernel ? posix_kernel_path_access(
        store->kernel, (const uint8_t *)path, path_length,
        args[1].i32, 0) : -POSIX_ENOSYS;
    if (result < 0) guest_posix_set_errno(store, caller, -result);
    free(path);
    (void)error;
    return guest_posix_result(result < 0 ? -1 : 0, results, result_count);
}

static exec_status guest_posix_faccessat(void *data, const wasm_value *args,
                                          int arg_count, wasm_value *results,
                                          int *result_count, exec_error *error,
                                          const waste_exec_engine *caller) {
    if (arg_count != 4) return guest_posix_result(-1, results, result_count);
    /* The initial namespace has no dirfd-relative escape; AT_FDCWD is the
     * only accepted base and is represented by -100. */
    if (args[0].i32 != -100) {
        guest_posix_set_errno((native_store *)data, caller, POSIX_EBADF);
        return guest_posix_result(-1, results, result_count);
    }
    wasm_value access_args[2] = { args[1], args[2] };
    return guest_posix_access(data, access_args, 2, results, result_count,
                               error, caller);
}

static exec_status guest_posix_fstat(void *data, const wasm_value *args,
                                      int arg_count, wasm_value *results,
                                      int *result_count, exec_error *error,
                                      const waste_exec_engine *caller) {
    native_store *store = (native_store *)data;
    exec_memory *memory = (void *)0;
    uint8_t status[POSIX_GUEST_STAT_BYTES];
    posix_guest_stat guest_stat;
    if (arg_count != 2 || guest_posix_memory(caller, &memory, error) != EXEC_OK ||
        !guest_posix_read_guest(memory, (uint32_t)args[1].i32,
                                 status, sizeof(status))) {
        guest_posix_set_errno(store, caller, POSIX_EFAULT);
        return guest_posix_result(-1, results, result_count);
    }
    if (!store->kernel || args[0].i32 < 0 || args[0].i32 >= POSIX_KERNEL_FD_MAX ||
        !store->kernel->fds[args[0].i32].ofd) {
        guest_posix_set_errno(store, caller, POSIX_EBADF);
        return guest_posix_result(-1, results, result_count);
    }
    posix_ofd *ofd = store->kernel->fds[args[0].i32].ofd;
    posix_path_metadata metadata = {
        POSIX_NODE_REGULAR, 0666, 0, 0, 0,
        (uint64_t)(args[0].i32 + 1), 0, 0
    };
    uint32_t links = 1;
    if (ofd->kind == POSIX_OFD_REGULAR) {
        metadata = ofd->regular.file->metadata;
        links = posix_kernel_file_link_count(store->kernel, ofd->regular.file);
        metadata.inode = ofd->regular.file->inode;
        metadata.size = (int64_t)ofd->regular.file->data_capacity;
    } else if (ofd->kind == POSIX_OFD_NULL) {
        metadata = ofd->null_device.file->metadata;
        links = posix_kernel_file_link_count(store->kernel, ofd->null_device.file);
    } else if (ofd->kind == POSIX_OFD_DIRECTORY && ofd->directory.node) {
        metadata = ofd->directory.node->metadata;
        links = 2;
    }
    guest_posix_metadata_stat(&metadata, &guest_stat, links);
    if (ofd->kind == POSIX_OFD_PIPE_READ || ofd->kind == POSIX_OFD_PIPE_WRITE)
        guest_stat.st_mode = 0010000u | 0600u;
    else if (ofd->stream_mode) guest_stat.st_mode = ofd->stream_mode;
    posix_guest_stat_encode(status, &guest_stat);
    if (!guest_posix_write_guest(memory, (uint32_t)args[1].i32,
                                  status, sizeof(status))) {
        guest_posix_set_errno(store, caller, POSIX_EFAULT);
        return guest_posix_result(-1, results, result_count);
    }
    return guest_posix_result(0, results, result_count);
}

static exec_status guest_posix_fork(void *data, const wasm_value *args,
                                     int arg_count, wasm_value *results,
                                     int *result_count, exec_error *error,
                                     const waste_exec_engine *caller) {
    (void)args; (void)arg_count; (void)caller;
    native_store *store = (native_store *)data;
    native_process_capsule *capsule = native_store_active_capsule(store);
    if (capsule && native_process_capsule_thread(capsule)->pending_result_valid) {
        int result = 0;
        if (native_store_take_process_wake(store, &result) == 0)
            return guest_posix_result(result, results, result_count);
    }
    if (store->fork_child_resume) {
        store->fork_child_resume = 0;
        return guest_posix_result(0, results, result_count);
    }
    if (store->fork_parent_resume) {
        int pid = store->fork_child_pid;
        store->fork_parent_resume = 0;
        return guest_posix_result(pid, results, result_count);
    }
    /* libc holds callback admission while entering fork. Waiting for a loader
     * hook here could wait on that same admission lock. Refuse before any
     * barrier or evaluator capture; the caller can retry after the hook ends. */
    int admission = native_store_library_fork_admission(store);
    if (admission) {
        guest_posix_set_errno(store, caller, -admission);
        return guest_posix_result(-1, results, result_count);
    }
    if (capsule) {
        native_thread_execution *thread = native_process_capsule_thread(capsule);
        /* Keep the admission gate closed while a resumed caught handler runs.
         * No evaluator/guest address is retained by this barrier. */
        if (thread->once_wait_kind == NATIVE_ONCE_WAIT_FORK && posix_kernel_signal_interrupt(store->kernel)) {
            int restart = 0;
            exec_status delivered = guest_posix_deliver_signal(store, caller, &restart, error);
            if (delivered != EXEC_OK) return delivered;
        }
        if (thread->once_depth) {
            guest_posix_set_errno(store, caller, POSIX_EDEADLK);
            return guest_posix_result(-1, results, result_count);
        }
        if (capsule->once_active) {
            thread->once_wait_kind = NATIVE_ONCE_WAIT_FORK;
            if (error) {
                memset(error, 0, sizeof(*error));
                error->status = EXEC_YIELD;
                error->yield_reason = EXEC_YIELD_ONCE;
            }
            return EXEC_YIELD;
        }
        /* The driver snapshots immediately after this import yields FORK. */
        thread->once_wait_kind = NATIVE_ONCE_WAIT_NONE;
    }
    /* Return an ordinary fork error before the driver captures the evaluator.
     * No other guest task runs between this check and driver admission. */
    admission = native_store_task_admission(store);
    if (admission) {
        guest_posix_set_errno(store, caller, -admission);
        return guest_posix_result(-1, results, result_count);
    }
    if (error) {
        memset(error, 0, sizeof(*error));
        error->status = EXEC_YIELD;
        error->yield_reason = EXEC_YIELD_FORK;
    }
    return EXEC_YIELD;
}

static exec_status guest_posix_wait_result(native_store *store,
        const waste_exec_engine *caller, int timed, int result,
        wasm_value *results, int *result_count) {
    if (timed) posix_kernel_cancel_wait(store->kernel);
    if (result < 0 && !timed) {
        guest_posix_set_errno(store, caller, -result);
        result = -1;
    }
    return guest_posix_result(result, results, result_count);
}

static exec_status guest_posix_waitpid_common(void *data, const wasm_value *args,
                                        int arg_count, wasm_value *results,
                                        int *result_count, exec_error *error,
                                        const waste_exec_engine *caller, int timed) {
    native_store *store = (native_store *)data;
    exec_memory *memory = NULL;
    uint8_t status_bytes[4];
    if (arg_count != (timed ? 4 : 3) || !caller ||
        guest_posix_memory(caller, &memory, error) != EXEC_OK) {
        return guest_posix_wait_result(store, caller, timed, -POSIX_EFAULT,
                                       results, result_count);
    }
    if (timed && (args[2].i32 & ~POSIX_WNOHANG)) {
        return guest_posix_wait_result(store, caller, timed, -POSIX_EINVAL,
                                       results, result_count);
    }
    if (timed && !(args[2].i32 & POSIX_WNOHANG) && !store->kernel->clock_now) {
        return guest_posix_wait_result(store, caller, timed, -POSIX_ENOSYS,
                                       results, result_count);
    }
    if (!timed && guest_posix_cancellation_wait_pending(store)) {
        native_process_capsule *capsule = native_store_active_capsule(store);
        if (capsule) native_process_capsule_thread(capsule)->wait_pid = 0;
        return guest_posix_wait_result(store, caller, timed, -POSIX_ECANCELED,
                                       results, result_count);
    }
    /* Reaping consumes status and tears down the child. Prepare the complete
     * destination first, including permissions and copy-on-write allocation.
     * No guest address is retained across WAITPID; retries validate again. */
    if (args[1].i32) {
        exec_error output_error = {0};
        if (exec_memory_prepare_write(memory, (uint32_t)args[1].i32,
                                       sizeof(status_bytes), &output_error) != EXEC_OK) {
            return guest_posix_wait_result(store, caller, timed,
                output_error.memory_fault ? -POSIX_EFAULT : -POSIX_ENOMEM,
                results, result_count);
        }
    }
    int status = 0;
    int waited = native_store_wait_process(store, args[0].i32, args[2].i32,
                                           &status);
    if (waited == -POSIX_EAGAIN && !(args[2].i32 & POSIX_WNOHANG)) {
        if (posix_kernel_signal_interrupt(store->kernel)) {
            if (timed) posix_kernel_cancel_wait(store->kernel);
            int restart = 0;
            exec_status delivered = guest_posix_deliver_signal(store, caller, &restart, error);
            if (delivered != EXEC_OK) return delivered;
            if (!restart) {
                return guest_posix_wait_result(store, caller, timed, -POSIX_EINTR,
                                               results, result_count);
            }
        }
        if (timed) {
            int deadline = posix_kernel_wait_until(store->kernel,
                                                   (uint64_t)args[3].i64);
            if (deadline != -POSIX_EAGAIN)
                return guest_posix_wait_result(store, caller, timed, deadline,
                                               results, result_count);
        }
        native_process_capsule *capsule = native_store_active_capsule(store);
        native_process_capsule_thread(capsule)->wait_pid = args[0].i32;
        error->status = EXEC_YIELD;
        error->yield_reason = EXEC_YIELD_WAITPID;
        return EXEC_YIELD;
    }
    if (waited == 0) return guest_posix_wait_result(store, caller, timed, 0,
                                                  results, result_count);
    if (waited < 0) {
        if (!timed && waited == -POSIX_ECHILD && args[0].i32 == 0 &&
            store->last_wait_pid > 0) {
            status = store->last_wait_status;
            status_bytes[0] = (uint8_t)status;
            status_bytes[1] = (uint8_t)(status >> 8);
            status_bytes[2] = (uint8_t)(status >> 16);
            status_bytes[3] = (uint8_t)(status >> 24);
            if (args[1].i32 && !guest_posix_write_guest(memory,
                    (uint32_t)args[1].i32, status_bytes, sizeof(status_bytes))) {
                guest_posix_set_errno(store, caller, POSIX_EFAULT);
                return guest_posix_result(-1, results, result_count);
            }
            return guest_posix_result(store->last_wait_pid, results, result_count);
        }
        return guest_posix_wait_result(store, caller, timed, waited,
                                       results, result_count);
    }
    status_bytes[0] = (uint8_t)status;
    status_bytes[1] = (uint8_t)(status >> 8);
    status_bytes[2] = (uint8_t)(status >> 16);
    status_bytes[3] = (uint8_t)(status >> 24);
    if (args[1].i32 && !guest_posix_write_guest(memory, (uint32_t)args[1].i32,
                                  status_bytes, sizeof(status_bytes))) {
        return guest_posix_wait_result(store, caller, timed, -POSIX_EFAULT,
                                       results, result_count);
    }
    return guest_posix_wait_result(store, caller, timed, waited,
                                   results, result_count);
}

static exec_status guest_posix_waitpid(void *data, const wasm_value *args,
        int arg_count, wasm_value *results, int *result_count, exec_error *error,
        const waste_exec_engine *caller) {
    return guest_posix_waitpid_common(data, args, arg_count, results,
                                      result_count, error, caller, 0);
}

static exec_status guest_posix_waitpid_until_v1(void *data, const wasm_value *args,
        int arg_count, wasm_value *results, int *result_count, exec_error *error,
        const waste_exec_engine *caller) {
    return guest_posix_waitpid_common(data, args, arg_count, results,
                                      result_count, error, caller, 1);
}

static exec_status guest_posix_waitid_v1(void *data, const wasm_value *args,
        int arg_count, wasm_value *results, int *result_count, exec_error *error,
        const waste_exec_engine *caller) {
    native_store *store = (native_store *)data;
    exec_memory *memory = NULL;
    uint8_t bytes[128] = {0};
    if (arg_count != 4 || !caller ||
        guest_posix_memory(caller, &memory, error) != EXEC_OK)
        return guest_posix_wait_result(store, caller, 0, -POSIX_EFAULT,
                                       results, result_count);
    int idtype = args[0].i32;
    int pid = args[1].i32;
    uint32_t address = (uint32_t)args[2].i32;
    int options = args[3].i32;
    if (idtype != 1 || pid <= 0 || !address ||
        !(options & POSIX_WEXITED) || !(options & POSIX_WNOWAIT) ||
        (options & ~(POSIX_WNOHANG | POSIX_WEXITED | POSIX_WNOWAIT)))
        return guest_posix_wait_result(store, caller, 0, -POSIX_EINVAL,
                                       results, result_count);
    if (guest_posix_cancellation_wait_pending(store)) {
        native_process_capsule *capsule = native_store_active_capsule(store);
        if (capsule) native_process_capsule_thread(capsule)->wait_pid = 0;
        return guest_posix_wait_result(store, caller, 0, -POSIX_ECANCELED,
                                       results, result_count);
    }
    exec_error output_error = {0};
    if (exec_memory_prepare_write(memory, address, sizeof(bytes),
                                  &output_error) != EXEC_OK)
        return guest_posix_wait_result(store, caller, 0,
            output_error.memory_fault ? -POSIX_EFAULT : -POSIX_ENOMEM,
            results, result_count);
    int status = 0;
    int waited = native_store_wait_process_info(store, pid,
        (options & POSIX_WNOHANG) ? POSIX_WNOHANG : 0, &status);
    if (waited == -POSIX_EAGAIN) {
        if (posix_kernel_signal_unmasked_pending(store->kernel)) {
            int restart = 0;
            exec_status delivered = guest_posix_deliver_signal(store, caller,
                                                                &restart, error);
            if (delivered != EXEC_OK) return delivered;
            if (!restart)
                return guest_posix_wait_result(store, caller, 0, -POSIX_EINTR,
                                               results, result_count);
        }
        native_process_capsule *capsule = native_store_active_capsule(store);
        native_process_capsule_thread(capsule)->wait_pid = pid;
        error->status = EXEC_YIELD;
        error->yield_reason = EXEC_YIELD_WAITPID;
        return EXEC_YIELD;
    }
    if (waited < 0)
        return guest_posix_wait_result(store, caller, 0, waited, results, result_count);
    if (waited > 0) {
        int code = (status & 0x7f) == 0 ? 1 : 2;
        int value = code == 1 ? ((status >> 8) & 0xff) : (status & 0x7f);
        bytes[0] = 17; /* SIGCHLD */
        bytes[8] = (uint8_t)code;
        bytes[12] = (uint8_t)pid;
        bytes[13] = (uint8_t)(pid >> 8);
        bytes[14] = (uint8_t)(pid >> 16);
        bytes[15] = (uint8_t)(pid >> 24);
        bytes[20] = (uint8_t)value;
        bytes[21] = (uint8_t)(value >> 8);
        bytes[22] = (uint8_t)(value >> 16);
        bytes[23] = (uint8_t)(value >> 24);
    }
    if (!guest_posix_write_guest(memory, address, bytes, sizeof(bytes)))
        return guest_posix_wait_result(store, caller, 0, -POSIX_EFAULT,
                                       results, result_count);
    return guest_posix_wait_result(store, caller, 0, 0, results, result_count);
}

static exec_status guest_posix_probe_read32_v1(void *data, const wasm_value *args,
        int argc, wasm_value *results, int *count, exec_error *error,
        const waste_exec_engine *caller) {
    (void)data; (void)error;
    if (argc != 2) return guest_posix_result(-POSIX_EINVAL, results, count);
    if (!caller || !caller->memory || !args[1].i32)
        return guest_posix_result(-POSIX_EFAULT, results, count);
    uint8_t bytes[4];
    exec_error access = {0};
    exec_status status = exec_memory_read(caller->memory, (uint32_t)args[0].i32,
        bytes, sizeof(bytes), &access);
    /* Read into private storage before touching output: overlap is valid and
     * failed reads never trigger COW or alter any destination bytes. */
    if (status == EXEC_OK) status = exec_memory_prepare_write(caller->memory,
        (uint32_t)args[1].i32, sizeof(bytes), &access);
    if (status == EXEC_OK) status = exec_memory_write(caller->memory,
        (uint32_t)args[1].i32, bytes, sizeof(bytes), &access);
    return guest_posix_result(status == EXEC_OK ? 0 :
        access.status == EXEC_ERROR_RESOURCE ? -POSIX_ENOMEM : -POSIX_EFAULT, results, count);
}

static exec_status guest_posix_memory_budget_v1(void *data, const wasm_value *args,
        int argc, wasm_value *results, int *count, exec_error *error,
        const waste_exec_engine *caller) {
    native_store *store = data;
    (void)error;
    if (argc != 2 || (uint32_t)args[1].i32 != WASTE_MEMORY_BUDGET_BYTES)
        return guest_posix_result(-POSIX_EINVAL, results, count);
    if (!store || !caller || !caller->memory ||
        caller->execution_control != &store->execution_control)
        return guest_posix_result(-POSIX_ENOSYS, results, count);
    exec_error output = {0};
    if (!args[0].i32 || exec_memory_prepare_write(caller->memory, (uint32_t)args[0].i32,
            WASTE_MEMORY_BUDGET_BYTES, &output) != EXEC_OK)
        return guest_posix_result(output.status == EXEC_ERROR_RESOURCE ? -POSIX_ENOMEM : -POSIX_EFAULT,
            results, count);
    /* Prepare output before sampling: a fresh or COW destination can itself
     * consume a resident page. Nothing can schedule a peer in this import. */
    const waste_resource_budget *budget = store->execution_control.resources;
    uint8_t bytes[WASTE_MEMORY_BUDGET_BYTES] = {0};
    guest_posix_le32(bytes, WASTE_MEMORY_BUDGET_VERSION);
    if (budget) {
        guest_posix_le32(bytes + 4, WASTE_MEMORY_BUDGET_ACCOUNTED);
        guest_posix_le64(bytes + 8, budget->memory_limit);
        guest_posix_le64(bytes + 16, budget->memory_pages);
        guest_posix_le64(bytes + 24, budget->memory_peak);
    }
    if (exec_memory_write(caller->memory, (uint32_t)args[0].i32, bytes, sizeof(bytes), &output) != EXEC_OK)
        return guest_posix_result(output.status == EXEC_ERROR_RESOURCE ? -POSIX_ENOMEM : -POSIX_EFAULT,
            results, count);
    return guest_posix_result(0, results, count);
}

static exec_status guest_posix_spawn_v1(void *data, const wasm_value *args,
        int argc, wasm_value *results, int *count, exec_error *error,
        const waste_exec_engine *caller) {
    native_store *store = data;
    native_process_capsule *capsule = store ? native_store_active_capsule(store) : NULL;
    native_thread_execution *thread = native_process_capsule_thread(capsule);
    if (!store || !thread || !caller || !caller->memory || argc != 3)
        return guest_posix_result(-POSIX_EINVAL, results, count);
    if (store->exec_preparing || store->execution_control.synchronous_callbacks || !capsule->is_application)
        return guest_posix_result(-POSIX_ENOSYS, results, count);
    if (thread->spawn) {
        if (!thread->spawn->completed) {
            if (error) { error->status = EXEC_YIELD; error->yield_reason = EXEC_YIELD_SPAWN; }
            return EXEC_YIELD;
        }
        int result = thread->spawn->result;
        native_spawn_request_destroy(thread->spawn); thread->spawn = NULL;
        return guest_posix_result(result, results, count);
    }
    if (thread->mutation_depth) return guest_posix_result(-POSIX_EBUSY, results, count);
    if ((uint32_t)args[1].i32 != WASTE_SPAWN_BYTES) return guest_posix_result(-POSIX_EINVAL, results, count);
    uint8_t bytes[WASTE_SPAWN_BYTES]; uint32_t words[WASTE_SPAWN_BYTES / 4];
    if (!args[0].i32 || !guest_posix_read_guest(caller->memory, (uint32_t)args[0].i32, bytes, sizeof(bytes)))
        return guest_posix_result(-POSIX_EFAULT, results, count);
    for (unsigned i = 0; i < WASTE_SPAWN_BYTES / 4; i++)
        words[i] = (uint32_t)bytes[4*i] | (uint32_t)bytes[4*i+1]<<8 |
            (uint32_t)bytes[4*i+2]<<16 | (uint32_t)bytes[4*i+3]<<24;
    if (words[0] != WASTE_SPAWN_VERSION || (words[1] & ~WASTE_SPAWN_KNOWN_FLAGS) ||
        words[16] || words[17] || words[18] || words[19] ||
        words[6] > WASTE_SPAWN_ACTION_MAX ||
        ((words[1] & WASTE_SPAWN_SETPGROUP) && (int32_t)words[7] < 0))
        return guest_posix_result(-POSIX_EINVAL, results, count);
    if (words[1] & ~WASTE_SPAWN_SUPPORTED_FLAGS) return guest_posix_result(-POSIX_ENOSYS, results, count);
    exec_error access = {0};
    if (!args[2].i32 || exec_memory_prepare_write(caller->memory, (uint32_t)args[2].i32, 4, &access) != EXEC_OK)
        return guest_posix_result(access.status == EXEC_ERROR_RESOURCE ? -POSIX_ENOMEM : -POSIX_EFAULT, results, count);
    native_spawn_request *request = calloc(1, sizeof(*request));
    if (!request) return guest_posix_result(-POSIX_ENOMEM, results, count);
    request->flags = words[1]; request->pgroup = (int32_t)words[7];
    request->memory = caller->memory; request->output = (uint32_t)args[2].i32;
    for (unsigned i = 0; i < 4; i++) { request->defaults.words[i] = words[8+i]; request->mask.words[i] = words[12+i]; }
    char *path = NULL;
    int status = words[2] ? guest_posix_copy_guest_string(caller->memory, words[2], &path) : POSIX_EFAULT;
    if (!status && !path[0]) status = POSIX_ENOENT;
    if (!status) memcpy(request->image.path, path, strlen(path) + 1);
    free(path);
    size_t remaining = PROCESS_EXEC_MAX_BYTES;
    if (!status) status = guest_posix_copy_guest_vector(caller->memory, words[3], request->image.argv,
        NATIVE_EXEC_ARG_MAX, &request->image.argc, 0, &remaining);
    if (!status) status = guest_posix_copy_guest_vector(caller->memory, words[4], request->image.envp,
        NATIVE_EXEC_ENV_MAX, &request->image.envc, 1, &remaining);
    if (!status && words[6]) {
        if (!words[5]) status = POSIX_EFAULT;
        else {
            request->actions = calloc(words[6], sizeof(*request->actions));
            if (!request->actions) status = POSIX_ENOMEM;
        }
    }
    for (uint32_t i = 0; !status && i < words[6]; i++) {
        uint8_t action_bytes[WASTE_SPAWN_ACTION_BYTES]; uint32_t action[6];
        uint64_t address = (uint64_t)words[5] + (uint64_t)i * WASTE_SPAWN_ACTION_BYTES;
        if (address > UINT32_MAX || !guest_posix_read_guest(caller->memory, (uint32_t)address, action_bytes, sizeof(action_bytes))) {
            status = POSIX_EFAULT; break;
        }
        for (unsigned j = 0; j < 6; j++) action[j] = (uint32_t)action_bytes[j*4] |
            (uint32_t)action_bytes[j*4+1]<<8 | (uint32_t)action_bytes[j*4+2]<<16 | (uint32_t)action_bytes[j*4+3]<<24;
        native_spawn_action *entry = &request->actions[i];
        entry->operation = action[0]; entry->fd = (int32_t)action[1]; entry->source = (int32_t)action[2];
        entry->flags = (int32_t)action[3]; entry->mode = action[4]; request->action_count++;
        if (entry->fd < 0 || entry->fd >= POSIX_KERNEL_FD_MAX) { status = POSIX_EBADF; break; }
        if (entry->operation == WASTE_SPAWN_OPEN) {
            if (action[2]) status = POSIX_EINVAL;
            else status = action[5] ? guest_posix_copy_guest_string(caller->memory, action[5], &entry->path) : POSIX_EFAULT;
            if (!status && !entry->path[0]) status = POSIX_ENOENT;
        } else if (entry->operation == WASTE_SPAWN_CLOSE || entry->operation == WASTE_SPAWN_DUP2) {
            if (action[3] || action[4] || action[5] ||
                (entry->operation == WASTE_SPAWN_CLOSE && action[2])) status = POSIX_EINVAL;
            else if (entry->operation == WASTE_SPAWN_DUP2 && (entry->source < 0 || entry->source >= POSIX_KERNEL_FD_MAX))
                status = POSIX_EBADF;
        } else status = POSIX_EINVAL;
    }
    if (status) { native_spawn_request_destroy(request); return guest_posix_result(-status, results, count); }
    request->image.active = 1;
    thread->spawn = request;
    if (error) { memset(error, 0, sizeof(*error)); error->status = EXEC_YIELD; error->yield_reason = EXEC_YIELD_SPAWN; }
    return EXEC_YIELD;
}

static exec_status guest_posix_execve(void *data, const wasm_value *args,
                                       int arg_count, wasm_value *results,
                                       int *result_count, exec_error *error,
                                       const waste_exec_engine *caller) {
    native_store *store = (native_store *)data;
    exec_memory *memory = NULL;
    char *path = NULL;
    size_t path_length = 0;
    int path_error = POSIX_EFAULT;
    int status;
    if (store->exec_preparing) {
        guest_posix_set_errno(store, caller, POSIX_EBUSY);
        return guest_posix_result(-1, results, result_count);
    }
    if (store->exec_request.active &&
        store->exec_request.pid == native_store_getpid(store) &&
        store->exec_request.failure_errno != 0) {
        int failure = store->exec_request.failure_errno;
        native_exec_request_destroy(&store->exec_request);
        guest_posix_set_errno(store, caller, failure);
        return guest_posix_result(-1, results, result_count);
    }
    if (arg_count != 3 || !args[0].i32 ||
        guest_posix_memory(caller, &memory, error) != EXEC_OK ||
        !guest_posix_guest_path(caller, (uint32_t)args[0].i32, &path,
                                 &path_length, &path_error)) {
        guest_posix_set_errno(store, caller, path_error);
        return guest_posix_result(-1, results, result_count);
    }
    if (path_length >= NATIVE_EXEC_PATH_MAX) {
        guest_posix_set_errno(store, caller, POSIX_E2BIG);
        free(path);
        return guest_posix_result(-1, results, result_count);
    }
    if (store->kernel) {
        int access = posix_kernel_path_access(
            store->kernel, (const uint8_t *)path, path_length,
            POSIX_X_OK, 0);
        if (access != 0 &&
            !(access == -POSIX_ENOENT &&
              native_store_find_executable(store, (const char *)path))) {
            guest_posix_set_errno(store, caller, -access);
            free(path);
            return guest_posix_result(-1, results, result_count);
        }
    } else if (!native_store_find_executable(store, (const char *)path)) {
        guest_posix_set_errno(store, caller, POSIX_ENOENT);
        free(path);
        return guest_posix_result(-1, results, result_count);
    }
    if (store->exec_request.active) {
        guest_posix_set_errno(store, caller, POSIX_EBUSY);
        free(path);
        return guest_posix_result(-1, results, result_count);
    }
    native_exec_request_destroy(&store->exec_request);
    memcpy(store->exec_request.path, path, path_length);
    store->exec_request.path[path_length] = '\0';
    size_t remaining = PROCESS_EXEC_MAX_BYTES;
    status = guest_posix_copy_guest_vector(
        memory, (uint32_t)args[1].i32, store->exec_request.argv,
        NATIVE_EXEC_ARG_MAX, &store->exec_request.argc, 0, &remaining);
    if (status == 0)
        status = guest_posix_copy_guest_vector(
            memory, (uint32_t)args[2].i32, store->exec_request.envp,
            NATIVE_EXEC_ENV_MAX, &store->exec_request.envc, 1, &remaining);
    if (status != 0) {
        native_exec_request_destroy(&store->exec_request);
        guest_posix_set_errno(store, caller, status);
        free(path);
        return guest_posix_result(-1, results, result_count);
    }
    free(path);
    store->exec_request.pid = native_store_getpid(store);
    store->exec_request.active = 1;
    if (error) {
        memset(error, 0, sizeof(*error));
        error->status = EXEC_YIELD;
        error->yield_reason = EXEC_YIELD_EXEC;
    }
    return EXEC_YIELD;
}

static exec_status guest_posix_openat_v1(
        void *data, const wasm_value *args, int arg_count,
        wasm_value *results, int *result_count, exec_error *error,
        const waste_exec_engine *caller) {
    if (arg_count != 5) return guest_posix_result(-POSIX_EINVAL, results, result_count);
    uint32_t length = (uint32_t)args[2].i32;
    uint8_t path[POSIX_PATH_MAX];
    if (length >= sizeof(path))
        return guest_posix_result(-POSIX_EINVAL, results, result_count);
    if (!caller || !caller->memory || exec_memory_read(
            caller->memory, (uint32_t)args[1].i32, path, length, error) != EXEC_OK)
        return guest_posix_result(-POSIX_EFAULT, results, result_count);
    native_store *store = (native_store *)data;
    int result = store->kernel ? posix_kernel_openat(
        store->kernel, args[0].i32, path, length, args[3].i32,
        args[4].i32) : -POSIX_ENOSYS;
    return guest_posix_result(result, results, result_count);
}

static exec_status guest_posix_fchmodat_v1(
        void *data, const wasm_value *args, int arg_count,
        wasm_value *results, int *result_count, exec_error *error,
        const waste_exec_engine *caller) {
    if (arg_count != 5) return guest_posix_result(-POSIX_EINVAL, results, result_count);
    uint32_t length = (uint32_t)args[2].i32;
    uint8_t path[POSIX_PATH_MAX];
    if (length >= sizeof(path))
        return guest_posix_result(-POSIX_EINVAL, results, result_count);
    if (!caller || !caller->memory || exec_memory_read(
            caller->memory, (uint32_t)args[1].i32, path, length, error) != EXEC_OK)
        return guest_posix_result(-POSIX_EFAULT, results, result_count);
    native_store *store = (native_store *)data;
    int result = store->kernel ? posix_kernel_fchmodat(
        store->kernel, args[0].i32, path, length, (uint32_t)args[3].i32,
        args[4].i32) : -POSIX_ENOSYS;
    return guest_posix_result(result, results, result_count);
}

static exec_status guest_posix_path_access_v1(
        void *data, const wasm_value *args, int arg_count,
        wasm_value *results, int *result_count, exec_error *error,
        const waste_exec_engine *caller) {
    (void)error;
    if (arg_count != 4) return guest_posix_result(-POSIX_EINVAL, results, result_count);
    exec_memory *memory = caller->memory;
    uint32_t length = (uint32_t)args[1].i32;
    uint8_t *path = length ? (uint8_t *)malloc(length) : NULL;
    if (!memory || (length && !path) || exec_memory_read(
            memory, (uint32_t)args[0].i32, path, length, error) != EXEC_OK) {
        free(path);
        return guest_posix_result(-POSIX_EFAULT, results, result_count);
    }
    int result = ((native_store *)data)->kernel ? posix_kernel_path_access(
        ((native_store *)data)->kernel, path, length,
        args[2].i32, args[3].i32) : -POSIX_ENOSYS;
    free(path);
    return guest_posix_result(result, results, result_count);
}

static exec_status guest_posix_path_stat_v1(
        void *data, const wasm_value *args, int arg_count,
        wasm_value *results, int *result_count, exec_error *error,
        const waste_exec_engine *caller) {
    (void)error;
    if (arg_count != 4) return guest_posix_result(-POSIX_EINVAL, results, result_count);
    exec_memory *memory = caller->memory;
    uint32_t length = (uint32_t)args[1].i32;
    uint8_t *path = length ? (uint8_t *)malloc(length) : NULL;
    uint8_t metadata_bytes[POSIX_PATH_METADATA_BYTES];
    if (!memory || (length && !path) || exec_memory_read(
            memory, (uint32_t)args[0].i32, path, length, error) != EXEC_OK ||
        exec_memory_read(memory, (uint32_t)args[3].i32, metadata_bytes,
                         sizeof(metadata_bytes), error) != EXEC_OK) {
        free(path);
        return guest_posix_result(-POSIX_EFAULT, results, result_count);
    }
    posix_path_metadata metadata;
    int result = ((native_store *)data)->kernel ? posix_kernel_path_stat(
        ((native_store *)data)->kernel,
        path, length,
        args[2].i32, &metadata) : -POSIX_ENOSYS;
    if (result == 0) {
        posix_path_metadata_encode(metadata_bytes, &metadata);
        if (exec_memory_write(memory, (uint32_t)args[3].i32,
                              metadata_bytes, sizeof(metadata_bytes), error) != EXEC_OK)
            result = -POSIX_EFAULT;
    }
    free(path);
    return guest_posix_result(result, results, result_count);
}

static exec_status guest_posix_fstatat_v1(
        void *data, const wasm_value *args, int arg_count,
        wasm_value *results, int *result_count, exec_error *error,
        const waste_exec_engine *caller) {
    if (arg_count != 5) return guest_posix_result(-POSIX_EINVAL, results, result_count);
    uint32_t length = (uint32_t)args[2].i32;
    uint8_t path[POSIX_PATH_MAX], bytes[POSIX_PATH_METADATA_BYTES];
    if (length >= sizeof(path))
        return guest_posix_result(-POSIX_EINVAL, results, result_count);
    if (!caller || !caller->memory || exec_memory_read(
            caller->memory, (uint32_t)args[1].i32, path, length, error) != EXEC_OK ||
        exec_memory_read(caller->memory, (uint32_t)args[4].i32,
                         bytes, sizeof(bytes), error) != EXEC_OK)
        return guest_posix_result(-POSIX_EFAULT, results, result_count);
    native_store *store = (native_store *)data;
    posix_path_metadata metadata;
    int result = store->kernel ? posix_kernel_fstatat(
        store->kernel, args[0].i32, path, length, args[3].i32,
        &metadata) : -POSIX_ENOSYS;
    if (!result) {
        posix_path_metadata_encode(bytes, &metadata);
        if (exec_memory_write(caller->memory, (uint32_t)args[4].i32,
                              bytes, sizeof(bytes), error) != EXEC_OK)
            result = -POSIX_EFAULT;
    }
    return guest_posix_result(result, results, result_count);
}

/* v1 retains its 48-byte metadata wire format. v2 returns the existing
 * 128-byte guest stat layout, including a namespace link count. */
static exec_status guest_posix_fstatat_v2(
        void *data, const wasm_value *args, int arg_count,
        wasm_value *results, int *result_count, exec_error *error,
        const waste_exec_engine *caller) {
    (void)error;
    if (arg_count != 5) return guest_posix_result(-POSIX_EINVAL, results, result_count);
    uint32_t length = (uint32_t)args[2].i32;
    uint8_t path[POSIX_PATH_MAX], bytes[POSIX_GUEST_STAT_BYTES];
    if (length >= sizeof(path))
        return guest_posix_result(-POSIX_EINVAL, results, result_count);
    if (!caller || !caller->memory || !args[1].i32 || !args[4].i32 ||
        !guest_posix_read_guest(caller->memory, (uint32_t)args[1].i32, path, length) ||
        !guest_posix_read_guest(caller->memory, (uint32_t)args[4].i32, bytes, sizeof(bytes)))
        return guest_posix_result(-POSIX_EFAULT, results, result_count);
    native_store *store = (native_store *)data;
    posix_path_metadata metadata;
    uint32_t links;
    int result = store && store->kernel ? posix_kernel_fstatat_nlink(
        store->kernel, args[0].i32, path, length, args[3].i32,
        &metadata, &links) : -POSIX_ENOSYS;
    if (!result) {
        posix_guest_stat stat;
        guest_posix_metadata_stat(&metadata, &stat, links);
        posix_guest_stat_encode(bytes, &stat);
        if (!guest_posix_write_guest(caller->memory, (uint32_t)args[4].i32,
                                     bytes, sizeof(bytes))) result = -POSIX_EFAULT;
    }
    return guest_posix_result(result, results, result_count);
}

/* ---- Kernel select/pselect host imports ---- */

static exec_status guest_posix_select(void *data, const wasm_value *args,
                                       int arg_count, wasm_value *results,
                                       int *result_count, exec_error *error,
                                       const waste_exec_engine *caller) {
    native_store *store = (native_store *)data;
    exec_memory *memory = (void *)0;
    if (arg_count != 5 ||
        guest_posix_memory(caller, &memory, error) != EXEC_OK)
        return error->status;
    if (!store->kernel)
        return guest_posix_result(-POSIX_EINVAL, results, result_count);

    if (guest_posix_cancellation_wait_pending(store)) {
        posix_kernel_cancel_wait(store->kernel);
        return guest_posix_result(-POSIX_ECANCELED, results, result_count);
    }

    int32_t nfds = args[0].i32;
    uint32_t read_ptr = (uint32_t)args[1].i32;
    uint32_t write_ptr = (uint32_t)args[2].i32;
    uint32_t except_ptr = (uint32_t)args[3].i32;
    uint32_t timeout_ptr = (uint32_t)args[4].i32;
    /* Validate and decode fd_sets. */
    posix_fd_set rds, wrs, exs;
    uint8_t rds_bytes[POSIX_FD_SET_BYTES];
    uint8_t wrs_bytes[POSIX_FD_SET_BYTES];
    uint8_t exs_bytes[POSIX_FD_SET_BYTES];
    uint8_t timeout_bytes[POSIX_TIMEVAL_BYTES];
    posix_fd_set *rp = (void *)0, *wp = (void *)0, *ep = (void *)0;
    if (read_ptr) {
        if (!guest_posix_read_guest(memory, read_ptr, rds_bytes,
                                     sizeof(rds_bytes)))
            return guest_posix_result(-POSIX_EINVAL, results, result_count);
        posix_fd_set_decode(&rds, rds_bytes);
        rp = &rds;
    }
    if (write_ptr) {
        if (!guest_posix_read_guest(memory, write_ptr, wrs_bytes,
                                     sizeof(wrs_bytes)))
            return guest_posix_result(-POSIX_EINVAL, results, result_count);
        posix_fd_set_decode(&wrs, wrs_bytes);
        wp = &wrs;
    }
    if (except_ptr) {
        if (!guest_posix_read_guest(memory, except_ptr, exs_bytes,
                                     sizeof(exs_bytes)))
            return guest_posix_result(-POSIX_EINVAL, results, result_count);
        posix_fd_set_decode(&exs, exs_bytes);
        ep = &exs;
    }

    /* Decode timeout. */
    const posix_timeval *tvp = (void *)0;
    posix_timeval tv;
    if (timeout_ptr) {
        if (!guest_posix_read_guest(memory, timeout_ptr, timeout_bytes,
                                     sizeof(timeout_bytes)))
            return guest_posix_result(-POSIX_EINVAL, results, result_count);
        posix_timeval_decode(&tv, timeout_bytes);
        tvp = &tv;
    }

    int32_t ret = posix_kernel_select(store->kernel, nfds, rp, wp, ep, tvp);

    if (ret == -POSIX_EINTR) {
        int restart = 0;
        exec_status status = guest_posix_deliver_signal(store, caller, &restart, error);
        if (status != EXEC_OK) return status;
    }

    if (ret == -POSIX_EAGAIN) {
        error->yield_reason = EXEC_YIELD_SELECT;
        return EXEC_YIELD;
    }

    /* Encode output sets back to guest memory on success. */
    if (ret >= 0) {
        if (rp) {
            posix_fd_set_encode(rds_bytes, rp);
            if (!guest_posix_write_guest(memory, read_ptr, rds_bytes,
                                          sizeof(rds_bytes))) ret = -POSIX_EFAULT;
        }
        if (wp) {
            posix_fd_set_encode(wrs_bytes, wp);
            if (!guest_posix_write_guest(memory, write_ptr, wrs_bytes,
                                          sizeof(wrs_bytes))) ret = -POSIX_EFAULT;
        }
        if (ep) {
            posix_fd_set_encode(exs_bytes, ep);
            if (!guest_posix_write_guest(memory, except_ptr, exs_bytes,
                                          sizeof(exs_bytes))) ret = -POSIX_EFAULT;
        }
    }

    return guest_posix_result(ret, results, result_count);
}

static exec_status guest_posix_pselect(void *data, const wasm_value *args,
                                        int arg_count, wasm_value *results,
                                        int *result_count, exec_error *error,
                                        const waste_exec_engine *caller) {
    native_store *store = (native_store *)data;
    exec_memory *memory = (void *)0;
    if (arg_count != 6 ||
        guest_posix_memory(caller, &memory, error) != EXEC_OK)
        return error->status;
    if (!store->kernel)
        return guest_posix_result(-POSIX_EINVAL, results, result_count);

    if (guest_posix_cancellation_wait_pending(store)) {
        posix_kernel_cancel_wait(store->kernel);
        return guest_posix_result(-POSIX_ECANCELED, results, result_count);
    }

    int32_t nfds = args[0].i32;
    uint32_t read_ptr = (uint32_t)args[1].i32;
    uint32_t write_ptr = (uint32_t)args[2].i32;
    uint32_t except_ptr = (uint32_t)args[3].i32;
    uint32_t timeout_ptr = (uint32_t)args[4].i32;
    uint32_t sigmask_ptr = (uint32_t)args[5].i32;
    /* Validate and decode fd_sets. */
    posix_fd_set rds, wrs, exs;
    uint8_t rds_bytes[POSIX_FD_SET_BYTES];
    uint8_t wrs_bytes[POSIX_FD_SET_BYTES];
    uint8_t exs_bytes[POSIX_FD_SET_BYTES];
    uint8_t timeout_bytes[POSIX_TIMESPEC_BYTES];
    uint8_t sigmask_bytes[POSIX_SIGSET_BYTES];
    posix_fd_set *rp = (void *)0, *wp = (void *)0, *ep = (void *)0;
    if (read_ptr) {
        if (!guest_posix_read_guest(memory, read_ptr, rds_bytes,
                                     sizeof(rds_bytes)))
            return guest_posix_result(-POSIX_EINVAL, results, result_count);
        posix_fd_set_decode(&rds, rds_bytes);
        rp = &rds;
    }
    if (write_ptr) {
        if (!guest_posix_read_guest(memory, write_ptr, wrs_bytes,
                                     sizeof(wrs_bytes)))
            return guest_posix_result(-POSIX_EINVAL, results, result_count);
        posix_fd_set_decode(&wrs, wrs_bytes);
        wp = &wrs;
    }
    if (except_ptr) {
        if (!guest_posix_read_guest(memory, except_ptr, exs_bytes,
                                     sizeof(exs_bytes)))
            return guest_posix_result(-POSIX_EINVAL, results, result_count);
        posix_fd_set_decode(&exs, exs_bytes);
        ep = &exs;
    }

    /* Decode timeout. */
    const posix_timespec *tsp = (void *)0;
    posix_timespec ts;
    if (timeout_ptr) {
        if (!guest_posix_read_guest(memory, timeout_ptr, timeout_bytes,
                                     sizeof(timeout_bytes)))
            return guest_posix_result(-POSIX_EINVAL, results, result_count);
        posix_timespec_decode(&ts, timeout_bytes);
        tsp = &ts;
    }

    /* Decode and validate the optional temporary signal mask. */
    posix_sigset mask;
    const posix_sigset *mask_ptr = (void *)0;
    if (sigmask_ptr) {
        if (!guest_posix_read_guest(memory, sigmask_ptr, sigmask_bytes,
                                     sizeof(sigmask_bytes)))
            return guest_posix_result(-POSIX_EINVAL, results, result_count);
        posix_sigset_decode(&mask, sigmask_bytes);
        mask_ptr = &mask;
    }

    int32_t ret = posix_kernel_pselect(store->kernel, nfds, rp, wp, ep,
                                       tsp, mask_ptr);

    if (ret == -POSIX_EINTR) {
        int restart = 0;
        exec_status status = guest_posix_deliver_signal(store, caller, &restart, error);
        if (status != EXEC_OK) return status;
        /* SELECT/pselect always return EINTR; SA_RESTART applies to READ. */
    }

    if (ret == -POSIX_EAGAIN) {
        error->yield_reason = EXEC_YIELD_SELECT;
        return EXEC_YIELD;
    }

    /* Encode output sets back to guest memory on success. */
    if (ret >= 0) {
        if (rp) {
            posix_fd_set_encode(rds_bytes, rp);
            if (!guest_posix_write_guest(memory, read_ptr, rds_bytes,
                                          sizeof(rds_bytes))) ret = -POSIX_EFAULT;
        }
        if (wp) {
            posix_fd_set_encode(wrs_bytes, wp);
            if (!guest_posix_write_guest(memory, write_ptr, wrs_bytes,
                                          sizeof(wrs_bytes))) ret = -POSIX_EFAULT;
        }
        if (ep) {
            posix_fd_set_encode(exs_bytes, ep);
            if (!guest_posix_write_guest(memory, except_ptr, exs_bytes,
                                          sizeof(exs_bytes))) ret = -POSIX_EFAULT;
        }
    }

    return guest_posix_result(ret, results, result_count);
}

/* Thread imports return negative errno without modifying guest errno. The
 * guest CRT owns the ordinary call_indirect start trampoline. */
static native_process_capsule *guest_thread_capsule(native_store *store, const waste_exec_engine *caller) {
    native_process_capsule *capsule = native_store_active_capsule(store);
    return capsule && capsule->is_application && capsule->engine && capsule->engine->memory &&
        capsule->engine->memory->is_shared && caller && caller->memory == capsule->engine->memory &&
        caller->execution_control == &store->execution_control ? capsule : NULL;
}

static uint32_t guest_thread_u32(const uint8_t *bytes) {
    return (uint32_t)bytes[0] | (uint32_t)bytes[1] << 8 | (uint32_t)bytes[2] << 16 | (uint32_t)bytes[3] << 24;
}

static void guest_message_encode(uint8_t *out, uint64_t value, unsigned width) {
    for (unsigned i = 0; i < width; i++) out[i] = (uint8_t)(value >> (i * 8));
}
static exec_status guest_posix_message_v1(void *data, const wasm_value *args, int count,
        wasm_value *results, int *result_count, exec_error *error, const waste_exec_engine *caller) {
    native_store *store = data;
    if (!store || !store->kernel || !caller || !caller->memory || count != 6)
        return guest_posix_result(-POSIX_EINVAL, results, result_count);
    if (store->execution_control.synchronous_callbacks)
        return guest_posix_result(-POSIX_ENOSYS, results, result_count);
    uint32_t operation = (uint32_t)args[0].i32, address = (uint32_t)args[2].i32;
    uint32_t length = (uint32_t)args[3].i32;
    int id = args[1].i32, flags = args[5].i32, status = -POSIX_EINVAL;
    if (operation == WASTE_MESSAGE_GET) {
        if (!address && !length && !args[4].i64) status = posix_kernel_msgget(store->kernel, id, flags);
    } else if (operation == WASTE_MESSAGE_CONTROL) {
        if (args[4].i64 || (flags != WASTE_IPC_SET && flags != WASTE_IPC_STAT && flags != WASTE_IPC_RMID))
            return guest_posix_result(-POSIX_EINVAL, results, result_count);
        if (flags == WASTE_IPC_RMID) {
            status = length ? -POSIX_EINVAL : posix_kernel_msgctl(store->kernel, id, flags, NULL);
        } else {
            uint8_t wire[WASTE_MESSAGE_INFO_BYTES] = {0};
            posix_message_info info = {0};
            if (length != sizeof(wire)) return guest_posix_result(-POSIX_EINVAL, results, result_count);
            if (!address) return guest_posix_result(-POSIX_EFAULT, results, result_count);
            if (flags == WASTE_IPC_SET) {
                if (!guest_posix_read_guest(caller->memory, address, wire, sizeof(wire)))
                    return guest_posix_result(-POSIX_EFAULT, results, result_count);
                info.uid = guest_thread_u32(wire + 4); info.gid = guest_thread_u32(wire + 8);
                info.mode = guest_thread_u32(wire + 20); info.capacity = guest_thread_u32(wire + 60);
            } else {
                exec_error local = {0};
                exec_status prepared = exec_memory_prepare_write(caller->memory, address, sizeof(wire), &local);
                if (prepared != EXEC_OK) return guest_posix_result(
                    prepared == EXEC_ERROR_RESOURCE && !local.memory_fault ? -POSIX_ENOMEM : -POSIX_EFAULT,
                    results, result_count);
            }
            status = posix_kernel_msgctl(store->kernel, id, flags, &info);
            if (!status && flags == WASTE_IPC_STAT) {
                uint32_t words[] = {(uint32_t)info.key, info.uid, info.gid, info.cuid, info.cgid, info.mode};
                for (unsigned i = 0; i < 6; i++) guest_message_encode(wire + i * 4, words[i], 4);
                guest_message_encode(wire + 32, info.sent_at, 8);
                guest_message_encode(wire + 40, info.received_at, 8);
                guest_message_encode(wire + 48, info.changed_at, 8);
                guest_message_encode(wire + 56, info.count, 4);
                guest_message_encode(wire + 60, info.capacity, 4);
                guest_message_encode(wire + 64, (uint32_t)info.lspid, 4);
                guest_message_encode(wire + 68, (uint32_t)info.lrpid, 4);
                guest_message_encode(wire + 72, info.bytes, 8);
                if (!guest_posix_write_guest(caller->memory, address, wire, sizeof(wire))) status = -POSIX_EFAULT;
            }
        }
    } else if (operation == WASTE_MESSAGE_SEND || operation == WASTE_MESSAGE_RECEIVE) {
        if (guest_posix_cancellation_wait_pending(store)) {
            posix_kernel_cancel_wait(store->kernel);
            return guest_posix_result(-POSIX_ECANCELED, results, result_count);
        }
        uint8_t bytes[WASTE_MESSAGE_MAX_BYTES + 4];
        posix_wait_record *wait = &posix_kernel_thread(store->kernel)->wait;
        if (operation == WASTE_MESSAGE_SEND) {
            if (args[4].i64 || length > WASTE_MESSAGE_MAX_BYTES) return guest_posix_result(-POSIX_EINVAL, results, result_count);
            if (wait->active && wait->message_operation == WASTE_MESSAGE_SEND) {
                /* The registered request owns the original copied type/data;
                 * no guest buffer access is needed on continuation retry. */
                status = posix_kernel_msgsnd(store->kernel, id, NULL, 0, 1, flags);
            } else if (!address || !guest_posix_read_guest(caller->memory, address, bytes, (size_t)length + 4)) {
                return guest_posix_result(-POSIX_EFAULT, results, result_count);
            } else {
                status = posix_kernel_msgsnd(store->kernel, id, bytes + 4, length, (int32_t)guest_thread_u32(bytes), flags);
            }
        } else {
            if (args[4].i64 < INT32_MIN || args[4].i64 > INT32_MAX)
                return guest_posix_result(-POSIX_EINVAL, results, result_count);
            int32_t selector = (int32_t)args[4].i64;
            status = posix_kernel_msgrcv_peek(store->kernel, id, length, selector, flags);
            if (status >= 0) {
                uint32_t amount = (uint32_t)status + 4;
                exec_error local = {0};
                exec_status prepared = !address ? EXEC_ERROR_TRAP :
                    exec_memory_prepare_write(caller->memory, address, amount, &local);
                if (prepared != EXEC_OK) {
                    posix_kernel_cancel_wait(store->kernel);
                    return guest_posix_result(prepared == EXEC_ERROR_RESOURCE && !local.memory_fault ?
                        -POSIX_ENOMEM : -POSIX_EFAULT, results, result_count);
                }
                int32_t type = 0;
                status = posix_kernel_msgrcv(store->kernel, id, bytes + 4, length, selector, flags, &type);
                if (status >= 0) {
                    guest_message_encode(bytes, (uint32_t)type, 4);
                    if (!guest_posix_write_guest(caller->memory, address, bytes, (size_t)status + 4)) status = -POSIX_EFAULT;
                }
            }
        }
        if (status == -POSIX_EINTR) {
            int restart = 0;
            exec_status delivered = guest_posix_deliver_signal(store, caller, &restart, error);
            if (delivered != EXEC_OK) return delivered;
            /* System V message waits never restart after a caught handler. */
        }
        if (status == -POSIX_EAGAIN && posix_kernel_wait_active(store->kernel)) {
            error->status = EXEC_YIELD; error->yield_reason = EXEC_YIELD_SELECT;
            return EXEC_YIELD;
        }
    }
    return guest_posix_result(status, results, result_count);
}

static int guest_mqueue_prepare(exec_memory *memory, uint32_t address, uint32_t length) {
    exec_error error = {0};
    if (!address) return -POSIX_EFAULT;
    exec_status status = exec_memory_prepare_write(memory, address, length, &error);
    return status == EXEC_OK ? 0 : status == EXEC_ERROR_RESOURCE && !error.memory_fault ? -POSIX_ENOMEM : -POSIX_EFAULT;
}
static int guest_mqueue_attributes(exec_memory *memory, uint32_t address, posix_mqueue_attr *attributes) {
    uint8_t wire[WASTE_MQ_ATTR_BYTES];
    if (!address || !guest_posix_read_guest(memory, address, wire, sizeof(wire))) return -POSIX_EFAULT;
    *attributes = (posix_mqueue_attr){guest_thread_u32(wire), guest_thread_u32(wire + 4),
        guest_thread_u32(wire + 8), guest_thread_u32(wire + 12)};
    return 0;
}
static int guest_mqueue_write_attributes(exec_memory *memory, uint32_t address, const posix_mqueue_attr *attributes) {
    uint8_t wire[WASTE_MQ_ATTR_BYTES] = {0};
    const uint32_t words[] = {attributes->flags, attributes->maxmsg, attributes->msgsize, attributes->curmsgs};
    for (unsigned i = 0; i < 4; i++) guest_message_encode(wire + i * 4, words[i], 4);
    return guest_posix_write_guest(memory, address, wire, sizeof(wire)) ? 0 : -POSIX_EFAULT;
}
static exec_status guest_posix_mqueue_v1(void *data, const wasm_value *args, int count,
        wasm_value *results, int *result_count, exec_error *error, const waste_exec_engine *caller) {
    native_store *store = data;
    if (!store || !store->kernel || !caller || !caller->memory || count != 7)
        return guest_posix_result(-POSIX_EINVAL, results, result_count);
    if (store->execution_control.synchronous_callbacks)
        return guest_posix_result(-POSIX_ENOSYS, results, result_count);
    posix_kernel *kernel = store->kernel;
    exec_memory *memory = caller->memory;
    uint32_t operation = (uint32_t)args[0].i32, address = (uint32_t)args[2].i32;
    uint32_t length = (uint32_t)args[3].i32, priority = (uint32_t)args[4].i32;
    uint32_t extra = (uint32_t)args[5].i32, timeout = (uint32_t)args[6].i32;
    int descriptor = args[1].i32, status = -POSIX_EINVAL;
    if (operation == WASTE_MQ_OPEN || operation == WASTE_MQ_UNLINK) {
        if (extra || timeout || (operation == WASTE_MQ_UNLINK && (address || length || priority)))
            return guest_posix_result(-POSIX_EINVAL, results, result_count);
        char name[WASTE_MQ_NAME_MAX + 1];
        uint32_t pointer = (uint32_t)args[1].i32;
        if (!pointer) return guest_posix_result(-POSIX_EFAULT, results, result_count);
        unsigned n;
        for (n = 0; n < sizeof(name); n++) {
            if ((uint64_t)pointer + n > UINT32_MAX ||
                !guest_posix_read_guest(memory, pointer + n, name + n, 1))
                return guest_posix_result(-POSIX_EFAULT, results, result_count);
            if (!name[n]) break;
        }
        if (n == sizeof(name)) return guest_posix_result(-POSIX_ENAMETOOLONG, results, result_count);
        if (operation == WASTE_MQ_UNLINK) status = posix_kernel_mq_unlink(kernel, name);
        else {
            posix_mqueue_attr attributes;
            int needs_attributes = address && (length & POSIX_O_CREAT) && !posix_kernel_mq_named(kernel, name);
            if (needs_attributes) {
                status = guest_mqueue_attributes(memory, address, &attributes);
                if (status) return guest_posix_result(status, results, result_count);
            }
            status = posix_kernel_mq_open(kernel, name, (int)length, priority,
                needs_attributes ? &attributes : NULL);
        }
    } else if (operation == WASTE_MQ_CLOSE) {
        if (!address && !length && !priority && !extra && !timeout) status = posix_kernel_mq_close(kernel, descriptor);
    } else if (operation == WASTE_MQ_GETATTR || operation == WASTE_MQ_SETATTR) {
        if (length || priority || timeout || (operation == WASTE_MQ_GETATTR && extra))
            return guest_posix_result(-POSIX_EINVAL, results, result_count);
        posix_mqueue_attr attributes = {0}, old = {0};
        uint32_t output = operation == WASTE_MQ_GETATTR ? address : extra;
        if (operation == WASTE_MQ_SETATTR && (status = guest_mqueue_attributes(memory, address, &attributes)))
            return guest_posix_result(status, results, result_count);
        if ((output || operation == WASTE_MQ_GETATTR) && (status = guest_mqueue_prepare(memory, output, WASTE_MQ_ATTR_BYTES)))
            return guest_posix_result(status, results, result_count);
        status = posix_kernel_mq_getsetattr(kernel, descriptor, operation == WASTE_MQ_SETATTR ? &attributes : NULL, &old);
        if (!status && output) status = guest_mqueue_write_attributes(memory, output, &old);
    } else if (operation == WASTE_MQ_SEND || operation == WASTE_MQ_RECEIVE) {
        if ((operation == WASTE_MQ_SEND && extra) || (operation == WASTE_MQ_RECEIVE && priority))
            return guest_posix_result(-POSIX_EINVAL, results, result_count);
        if (guest_posix_cancellation_wait_pending(store)) {
            posix_kernel_cancel_wait(kernel);
            return guest_posix_result(-POSIX_ECANCELED, results, result_count);
        }
        posix_wait_record *wait = &posix_kernel_thread(kernel)->wait;
        uint64_t deadline = 0;
        const uint64_t *deadline_pointer = NULL;
        if (wait->active && wait->mqueue_description) {
            deadline_pointer = wait->has_deadline ? &wait->deadline_ns : NULL;
        } else if (timeout) {
            uint8_t wire[POSIX_TIMESPEC_BYTES];
            posix_timespec value;
            if (!guest_posix_read_guest(memory, timeout, wire, sizeof(wire)))
                return guest_posix_result(-POSIX_EFAULT, results, result_count);
            posix_timespec_decode(&value, wire);
            if (posix_timespec_validate(&value)) return guest_posix_result(-POSIX_EINVAL, results, result_count);
            if (!kernel->clock_now || !kernel->realtime_now) return guest_posix_result(-POSIX_ENOSYS, results, result_count);
            uint64_t seconds = (uint64_t)value.tv_sec;
            uint64_t absolute = seconds > (UINT64_MAX - (uint32_t)value.tv_nsec) / UINT64_C(1000000000) ?
                UINT64_MAX : seconds * UINT64_C(1000000000) + (uint32_t)value.tv_nsec;
            uint64_t real_now = posix_kernel_realtime_now(kernel), mono_now = kernel->clock_now(kernel->clock_data);
            uint64_t remaining = absolute > real_now ? absolute - real_now : 0;
            deadline = remaining > UINT64_MAX - mono_now ? UINT64_MAX : mono_now + remaining;
            deadline_pointer = &deadline;
        }
        uint8_t bytes[WASTE_MQ_MSGSIZE_MAX];
        if (operation == WASTE_MQ_SEND) {
            if (wait->active && wait->mqueue_pending)
                status = posix_kernel_mq_send(kernel, descriptor, NULL, 0, 0, deadline_pointer);
            else if (length > sizeof(bytes)) status = -POSIX_EMSGSIZE;
            else if (length && (!address || !guest_posix_read_guest(memory, address, bytes, length))) status = -POSIX_EFAULT;
            else status = posix_kernel_mq_send(kernel, descriptor, bytes, length, priority, deadline_pointer);
        } else {
            status = posix_kernel_mq_receive_peek(kernel, descriptor, length, deadline_pointer);
            if (status >= 0) {
                uint32_t amount = (uint32_t)status;
                int prepared = amount ? guest_mqueue_prepare(memory, address, amount) : 0;
                if (!prepared && extra) prepared = guest_mqueue_prepare(memory, extra, 4);
                if (prepared) { posix_kernel_cancel_wait(kernel); return guest_posix_result(prepared, results, result_count); }
                status = posix_kernel_mq_receive(kernel, descriptor, bytes, length, &priority, deadline_pointer);
                if (status >= 0) {
                    if (amount && !guest_posix_write_guest(memory, address, bytes, amount)) status = -POSIX_EFAULT;
                    uint8_t encoded[4]; guest_message_encode(encoded, priority, 4);
                    if (extra && !guest_posix_write_guest(memory, extra, encoded, 4)) status = -POSIX_EFAULT;
                }
            }
        }
        if (status == -POSIX_EINTR) {
            int restart = 0;
            exec_status delivered = guest_posix_deliver_signal(store, caller, &restart, error);
            if (delivered != EXEC_OK) return delivered;
        }
        if (status == -POSIX_EAGAIN && posix_kernel_wait_active(kernel)) {
            error->status = EXEC_YIELD; error->yield_reason = EXEC_YIELD_SELECT;
            return EXEC_YIELD;
        }
    }
    return guest_posix_result(status, results, result_count);
}

void guest_posix_aio_pump(posix_kernel *kernel, exec_memory *memory) {
    if (!kernel || !memory) return;
    uint64_t cursor = 0;
    posix_aio_request *request;
    while ((request = posix_kernel_aio_next(kernel, &cursor)) != NULL) {
        int ready = posix_kernel_aio_ready(kernel, request);
        if (ready == -POSIX_EINPROGRESS) continue;
        if (ready < 0) { posix_kernel_aio_complete(request, ready); continue; }
        if (request->operation == WASTE_AIO_READ && ready) {
            int prepared = guest_mqueue_prepare(memory, request->buffer, (uint32_t)ready);
            if (prepared) { posix_kernel_aio_complete(request, prepared); continue; }
        }
        int result = posix_kernel_aio_transfer(kernel, request);
        if (result == -POSIX_EINPROGRESS) continue;
        if (result > 0 && request->operation == WASTE_AIO_READ &&
            !guest_posix_write_guest(memory, request->buffer, request->bytes, (size_t)result)) result = -POSIX_EFAULT;
        posix_kernel_aio_complete(request, result);
    }
}

static int guest_aio_submit(posix_kernel *kernel, exec_memory *memory, uint32_t key,
        int operation, int sync, int list_entry, int offset64) {
    uint8_t wire[WASTE_AIO_CB_BYTES];
    if (!key || !guest_posix_read_guest(memory, key, wire, sizeof(wire))) return -POSIX_EFAULT;
    if (key & 7u) return -POSIX_EINVAL;
    if (list_entry) {
        int opcode = (int32_t)guest_thread_u32(wire + 24);
        if (opcode == WASTE_LIO_NOP) return 1;
        if (opcode != WASTE_LIO_READ && opcode != WASTE_LIO_WRITE) return -POSIX_EINVAL;
        operation = opcode == WASTE_LIO_READ ? WASTE_AIO_READ : WASTE_AIO_WRITE;
    } else if (guest_thread_u32(wire + 40) != 1u) return -POSIX_EOPNOTSUPP; /* SIGEV_NONE */
    if (guest_thread_u32(wire + 4) || guest_thread_u32(wire + 28)) return -POSIX_EINVAL;
    if (operation == WASTE_AIO_FSYNC && sync != WASTE_AIO_SYNC && sync != WASTE_AIO_DSYNC) return -POSIX_EINVAL;
    uint32_t buffer = guest_thread_u32(wire + 8), count = guest_thread_u32(wire + 12);
    int64_t offset = offset64 ? (int64_t)((uint64_t)guest_thread_u32(wire + 16) |
        (uint64_t)guest_thread_u32(wire + 20) << 32) : (int32_t)guest_thread_u32(wire + 16);
    if (operation == WASTE_AIO_FSYNC) { buffer = count = 0; offset = 0; }
    if (count > WASTE_AIO_MAX_BYTES) return -POSIX_EINVAL;
    uint8_t *bytes = NULL;
    if (count && operation == WASTE_AIO_WRITE) {
        bytes = malloc(count);
        if (!bytes) return -POSIX_EAGAIN;
        if (!buffer || !guest_posix_read_guest(memory, buffer, bytes, count)) { free(bytes); return -POSIX_EFAULT; }
    }
    int result = posix_kernel_aio_submit(kernel, key, operation, (int32_t)guest_thread_u32(wire), buffer, count, offset, bytes);
    free(bytes);
    return result;
}
static int guest_aio_keys(exec_memory *memory, uint32_t address, uint32_t count, uint32_t *keys) {
    if (count > WASTE_AIO_MAX) return -POSIX_EINVAL;
    uint8_t wire[WASTE_AIO_MAX * 4];
    if (count && (!address || !guest_posix_read_guest(memory, address, wire, count * 4))) return -POSIX_EFAULT;
    for (uint32_t i = 0; i < count; i++) keys[i] = guest_thread_u32(wire + i * 4);
    return 0;
}
static exec_status guest_posix_aio_v1(void *data, const wasm_value *args, int count,
        wasm_value *results, int *result_count, exec_error *error, const waste_exec_engine *caller) {
    native_store *store = data;
    native_process_capsule *capsule = store ? native_store_active_capsule(store) : NULL;
    if (!capsule || !capsule->engine || !caller || !caller->memory ||
        caller->memory != capsule->engine->memory || caller->execution_control != &store->execution_control ||
        !store->kernel || store->execution_control.synchronous_callbacks)
        return guest_posix_result(-POSIX_ENOSYS, results, result_count);
    native_thread_execution *thread = native_process_capsule_thread(capsule);
    if (!thread || thread->mutation_depth) return guest_posix_result(-POSIX_EBUSY, results, result_count);
    if (count != 5) return guest_posix_result(-POSIX_EINVAL, results, result_count);
    uint32_t flags = (uint32_t)args[0].i32 & ~255u;
    uint32_t operation = (uint32_t)args[0].i32 & 255u, a = (uint32_t)args[1].i32;
    uint32_t b = (uint32_t)args[2].i32, c = (uint32_t)args[3].i32, d = (uint32_t)args[4].i32;
    posix_kernel *kernel = store->kernel;
    exec_memory *memory = caller->memory;
    int status = -POSIX_EINVAL;
    if ((flags & ~WASTE_AIO_OFFSET64) || (flags && operation != WASTE_AIO_READ &&
        operation != WASTE_AIO_WRITE && operation != WASTE_AIO_LISTIO))
        return guest_posix_result(-POSIX_EINVAL, results, result_count);
    if (operation >= WASTE_AIO_READ && operation <= WASTE_AIO_FSYNC) {
        if (!c && !d && (operation == WASTE_AIO_FSYNC || !b))
            status = guest_aio_submit(kernel, memory, a, (int)operation, (int)b, 0, flags != 0);
    } else if (operation == WASTE_AIO_ERROR || operation == WASTE_AIO_RETURN) {
        if (!b && !c && !d) {
            guest_posix_aio_pump(kernel, memory);
            status = operation == WASTE_AIO_ERROR ? posix_kernel_aio_error(kernel, a) : posix_kernel_aio_return(kernel, a);
        }
    } else if (operation == WASTE_AIO_CANCEL) {
        if (!c && !d) status = posix_kernel_aio_cancel(kernel, (int32_t)a, b);
    } else if (operation == WASTE_AIO_SUSPEND || operation == WASTE_AIO_LISTIO) {
        int all = operation == WASTE_AIO_LISTIO;
        if ((!all && d) || (all && c != WASTE_LIO_WAIT && c != WASTE_LIO_NOWAIT))
            return guest_posix_result(-POSIX_EINVAL, results, result_count);
        if ((!all || c == WASTE_LIO_WAIT) && guest_posix_cancellation_wait_pending(store)) {
            posix_kernel_cancel_wait(kernel);
            return guest_posix_result(-POSIX_ECANCELED, results, result_count);
        }
        posix_wait_record *wait = &posix_kernel_thread(kernel)->wait;
        uint32_t keys[WASTE_AIO_MAX], used = 0;
        uint64_t deadline = 0;
        const uint64_t *deadline_pointer = NULL;
        if (!wait->active) {
            status = guest_aio_keys(memory, a, b, keys);
            if (status) return guest_posix_result(status, results, result_count);
            used = b;
            if (all) {
                if (d) {
                    uint8_t event[32];
                    if (!guest_posix_read_guest(memory, d, event, sizeof(event)))
                        return guest_posix_result(-POSIX_EFAULT, results, result_count);
                    if (guest_thread_u32(event + 8) != 1u)
                        return guest_posix_result(-POSIX_EOPNOTSUPP, results, result_count);
                }
                for (uint32_t i = 0; i < used; i++) {
                    if (!keys[i]) continue;
                    int submitted = guest_aio_submit(kernel, memory, keys[i], 0, 0, 1, flags != 0);
                    if (submitted < 0) return guest_posix_result(-POSIX_EIO, results, result_count);
                    if (submitted == 1) keys[i] = 0;
                }
                if (c == WASTE_LIO_NOWAIT) return guest_posix_result(0, results, result_count);
            } else if (c) {
                uint8_t wire[POSIX_TIMESPEC_BYTES];
                posix_timespec value;
                if (!guest_posix_read_guest(memory, c, wire, sizeof(wire)))
                    return guest_posix_result(-POSIX_EFAULT, results, result_count);
                posix_timespec_decode(&value, wire);
                if (posix_timespec_validate(&value)) return guest_posix_result(-POSIX_EINVAL, results, result_count);
                if (!kernel->clock_now) return guest_posix_result(-POSIX_ENOSYS, results, result_count);
                uint64_t seconds = (uint64_t)value.tv_sec;
                uint64_t duration = seconds > (UINT64_MAX - (uint32_t)value.tv_nsec) / UINT64_C(1000000000) ?
                    UINT64_MAX : seconds * UINT64_C(1000000000) + (uint32_t)value.tv_nsec;
                uint64_t now = kernel->clock_now(kernel->clock_data);
                deadline = duration > UINT64_MAX - now ? UINT64_MAX : now + duration;
                deadline_pointer = &deadline;
            }
        }
        guest_posix_aio_pump(kernel, memory);
        status = posix_kernel_aio_suspend(kernel, keys, used, deadline_pointer, all);
        if (status == -POSIX_EINTR) {
            int restart = 0;
            exec_status delivered = guest_posix_deliver_signal(store, caller, &restart, error);
            if (delivered != EXEC_OK) return delivered;
        }
        if (status == -POSIX_EINPROGRESS && posix_kernel_wait_active(kernel)) {
            error->status = EXEC_YIELD; error->yield_reason = EXEC_YIELD_SELECT;
            return EXEC_YIELD;
        }
    }
    return guest_posix_result(status, results, result_count);
}

static exec_status guest_posix_thread_info_v1(void *data, const wasm_value *args, int count,
        wasm_value *results, int *result_count, exec_error *error, const waste_exec_engine *caller) {
    (void)error;
    if (!guest_thread_capsule(data, caller)) return guest_posix_result(-POSIX_ENOSYS, results, result_count);
    if (count != 3 || (uint32_t)args[2].i32 != WASTE_THREAD_INFO_BYTES)
        return guest_posix_result(-POSIX_EINVAL, results, result_count);
    native_thread_info info;
    int status = native_store_get_thread_info(data, (uint64_t)args[0].i64, &info);
    if (status) return guest_posix_result(status, results, result_count);
    uint32_t words[10] = {WASTE_THREAD_INFO_VERSION, info.flags, (uint32_t)info.tid,
        (uint32_t)(info.tid >> 32), info.stack_low, info.stack_high, info.guard_low,
        info.guard_bytes, info.stack_pointer, 0};
    uint8_t bytes[WASTE_THREAD_INFO_BYTES];
    for (unsigned i = 0; i < 10; i++)
        for (unsigned j = 0; j < 4; j++) bytes[i * 4 + j] = words[i] >> (j * 8);
    exec_error output = {0};
    if (!args[1].i32 || exec_memory_prepare_write(caller->memory, (uint32_t)args[1].i32,
            sizeof(bytes), &output) != EXEC_OK ||
        exec_memory_write(caller->memory, (uint32_t)args[1].i32, bytes, sizeof(bytes), &output) != EXEC_OK)
        return guest_posix_result(output.status == EXEC_ERROR_RESOURCE ? -POSIX_ENOMEM : -POSIX_EFAULT,
            results, result_count);
    return guest_posix_result(0, results, result_count);
}

/* Zero's interpreted Java frames consume the shared Wasm evaluator stack.
 * Report remaining frames so Zero can raise StackOverflowError before the
 * engine's bounded evaluator reaches its terminal trap. */
static exec_status guest_posix_call_depth_remaining_v1(void *data, const wasm_value *args, int count,
        wasm_value *results, int *result_count, exec_error *error, const waste_exec_engine *caller) {
    (void)data;
    (void)args;
    (void)error;
    if (count || !caller) return guest_posix_result(-POSIX_EINVAL, results, result_count);
    uint32_t depth = caller->evaluator.active_call_depth;
    uint32_t remaining = depth < EXEC_MAX_CALL_DEPTH ? EXEC_MAX_CALL_DEPTH - depth : 0;
    return guest_posix_result((int32_t)remaining, results, result_count);
}

static exec_status guest_posix_callback_retain_v1(void *data, const wasm_value *args, int count,
        wasm_value *results, int *result_count, exec_error *error, const waste_exec_engine *caller) {
    (void)error;
    int status = !guest_thread_capsule(data, caller) ? -POSIX_ENOSYS : count != 1 ? -POSIX_EINVAL :
        native_store_retain_callback(data, caller, (uint32_t)args[0].i32);
    return guest_posix_result(status, results, result_count);
}
static exec_status guest_posix_call_scalar_v1(void *data, const wasm_value *args, int count,
        wasm_value *results, int *result_count, exec_error *error, const waste_exec_engine *caller) {
    if (count != 2) return guest_posix_result(-POSIX_EINVAL, results, result_count);
    return native_store_call_scalar(data, caller, (uint32_t)args[0].i32, (uint32_t)args[1].i32,
                                    results, result_count, error);
}
static exec_status guest_posix_callback_retain_dso_v1(void *data, const wasm_value *args, int count,
        wasm_value *results, int *result_count, exec_error *error, const waste_exec_engine *caller) {
    (void)error;
    int status = !guest_thread_capsule(data, caller) ? -POSIX_ENOSYS : count != 2 ? -POSIX_EINVAL :
        native_store_retain_callback_dso(data, caller, (uint32_t)args[0].i32, (uint32_t)args[1].i32);
    return guest_posix_result(status, results, result_count);
}
static exec_status guest_posix_callback_release_v1(void *data, const wasm_value *args, int count,
        wasm_value *results, int *result_count, exec_error *error, const waste_exec_engine *caller) {
    (void)error;
    int status = !guest_thread_capsule(data, caller) ? -POSIX_ENOSYS : count != 1 ? -POSIX_EINVAL :
        native_store_release_callback(data, (uint32_t)args[0].i32);
    return guest_posix_result(status, results, result_count);
}

static exec_status guest_posix_callback_retain_exit_v1(void *data, const wasm_value *args, int count,
        wasm_value *results, int *result_count, exec_error *error, const waste_exec_engine *caller) {
    (void)error;
    int status = !guest_thread_capsule(data, caller) ? -POSIX_ENOSYS : count != 3 ? -POSIX_EINVAL :
        native_store_retain_exit_callback(data, caller, (uint32_t)args[0].i32,
            (uint32_t)args[1].i32, (uint32_t)args[2].i32);
    return guest_posix_result(status, results, result_count);
}

static exec_status guest_posix_callback_publish_exit_v1(void *data, const wasm_value *args, int count,
        wasm_value *results, int *result_count, exec_error *error, const waste_exec_engine *caller) {
    (void)error;
    int status = !guest_thread_capsule(data, caller) ? -POSIX_ENOSYS : count != 1 ? -POSIX_EINVAL :
        native_store_publish_exit_callback(data, (uint32_t)args[0].i32);
    return guest_posix_result(status, results, result_count);
}

static exec_status guest_posix_callback_claim_exit_v1(void *data, const wasm_value *args, int count,
        wasm_value *results, int *result_count, exec_error *error, const waste_exec_engine *caller) {
    (void)error;
    int status = !guest_thread_capsule(data, caller) ? -POSIX_ENOSYS : count != 1 ? -POSIX_EINVAL :
        native_store_claim_exit_callback(data, (uint32_t)args[0].i32);
    return guest_posix_result(status, results, result_count);
}
static exec_status guest_posix_thread_set_finalizer_v1(void *data, const wasm_value *args, int count,
        wasm_value *results, int *result_count, exec_error *error, const waste_exec_engine *caller) {
    (void)error;
    int status = !guest_thread_capsule(data, caller) ? -POSIX_ENOSYS : count != 1 ? -POSIX_EINVAL :
        native_store_bind_thread_finalizer(data, caller, (uint32_t)args[0].i32);
    return guest_posix_result(status, results, result_count);
}

static exec_status guest_posix_thread_set_finalizer_v2(void *data, const wasm_value *args, int count,
        wasm_value *results, int *result_count, exec_error *error, const waste_exec_engine *caller) {
    (void)error;
    int status = !guest_thread_capsule(data, caller) ? -POSIX_ENOSYS : count != 1 ? -POSIX_EINVAL :
        native_store_bind_thread_finalizer_v2(data, caller, (uint32_t)args[0].i32);
    return guest_posix_result(status, results, result_count);
}

static exec_status guest_posix_mutation_enter_v1(void *data, const wasm_value *args, int count,
        wasm_value *results, int *result_count, exec_error *error, const waste_exec_engine *caller) {
    (void)args; (void)error;
    native_process_capsule *capsule = guest_thread_capsule(data, caller);
    if (!capsule) return guest_posix_result(-POSIX_ENOSYS, results, result_count);
    native_thread_execution *thread = native_process_capsule_thread(capsule);
    if (count || !thread) return guest_posix_result(-POSIX_EINVAL, results, result_count);
    if (thread->mutation_depth == 64) return guest_posix_result(-POSIX_EOVERFLOW, results, result_count);
    thread->mutation_depth++;
    return guest_posix_result(0, results, result_count);
}

static exec_status guest_posix_mutation_leave_v1(void *data, const wasm_value *args, int count,
        wasm_value *results, int *result_count, exec_error *error, const waste_exec_engine *caller) {
    (void)args; (void)error;
    native_process_capsule *capsule = guest_thread_capsule(data, caller);
    if (!capsule) return guest_posix_result(-POSIX_ENOSYS, results, result_count);
    native_thread_execution *thread = native_process_capsule_thread(capsule);
    if (count || !thread || !thread->mutation_depth)
        return guest_posix_result(-POSIX_EINVAL, results, result_count);
    thread->mutation_depth--;
    return guest_posix_result(0, results, result_count);
}

static exec_status guest_posix_once_owned_v1(void *data, const wasm_value *args, int count,
        wasm_value *results, int *result_count, exec_error *error, const waste_exec_engine *caller) {
    /* Synchronous callback publication inside this initializer is already
     * ahead of a fork snapshot. A peer's active count cannot grant that right. */
    (void)args; (void)error;
    native_process_capsule *capsule = guest_thread_capsule(data, caller);
    if (!capsule) return guest_posix_result(-POSIX_ENOSYS, results, result_count);
    native_thread_execution *thread = native_process_capsule_thread(capsule);
    return guest_posix_result(count || !thread ? -POSIX_EINVAL : thread->once_depth != 0,
                              results, result_count);
}

static exec_status guest_posix_once_begin_v1(void *data, const wasm_value *args, int count,
        wasm_value *results, int *result_count, exec_error *error, const waste_exec_engine *caller) {
    (void)args; (void)error;
    native_process_capsule *capsule = guest_thread_capsule(data, caller);
    if (!capsule) return guest_posix_result(-POSIX_ENOSYS, results, result_count);
    native_thread_execution *thread = native_process_capsule_thread(capsule);
    int status = 0;
    if (count || !thread || !thread->mutation_depth) status = -POSIX_EINVAL;
    else if (!thread->once_depth && native_process_once_fork_waiters(capsule)) status = -POSIX_EAGAIN;
    else if (thread->once_depth == UINT32_MAX || capsule->once_active == UINT32_MAX) status = -POSIX_EOVERFLOW;
    else { thread->once_depth++; capsule->once_active++; }
    return guest_posix_result(status, results, result_count);
}

static exec_status guest_posix_once_end_v1(void *data, const wasm_value *args, int count,
        wasm_value *results, int *result_count, exec_error *error, const waste_exec_engine *caller) {
    (void)args; (void)error;
    native_process_capsule *capsule = guest_thread_capsule(data, caller);
    if (!capsule) return guest_posix_result(-POSIX_ENOSYS, results, result_count);
    native_thread_execution *thread = native_process_capsule_thread(capsule);
    if (count || !thread || !thread->mutation_depth || !thread->once_depth || !capsule->once_active)
        return guest_posix_result(-POSIX_EINVAL, results, result_count);
    thread->once_depth--; capsule->once_active--;
    return guest_posix_result(0, results, result_count);
}

static exec_status guest_posix_once_wait_v1(void *data, const wasm_value *args, int count,
        wasm_value *results, int *result_count, exec_error *error, const waste_exec_engine *caller) {
    (void)args;
    native_process_capsule *capsule = guest_thread_capsule(data, caller);
    if (!capsule) return guest_posix_result(-POSIX_ENOSYS, results, result_count);
    native_thread_execution *thread = native_process_capsule_thread(capsule);
    if (count || !thread || thread->mutation_depth)
        return guest_posix_result(-POSIX_EINVAL, results, result_count);
    if (posix_kernel_signal_interrupt(((native_store *)data)->kernel)) {
        int restart = 0;
        exec_status delivered = guest_posix_deliver_signal(data, caller, &restart, error);
        if (delivered != EXEC_OK) return delivered;
    }
    if (thread->once_depth || !native_process_once_fork_waiters(capsule)) {
        thread->once_wait_kind = NATIVE_ONCE_WAIT_NONE;
        return guest_posix_result(0, results, result_count);
    }
    thread->once_wait_kind = NATIVE_ONCE_WAIT_ADMISSION;
    if (error) {
        memset(error, 0, sizeof(*error));
        error->status = EXEC_YIELD;
        error->yield_reason = EXEC_YIELD_ONCE;
    }
    return EXEC_YIELD;
}

static int guest_thread_type(waste_exec_engine *engine, uint32_t function, int parameters) {
    uint32_t index;
    exec_error ignored = {0};
    if (!engine || exec_get_func_type_index(engine, function, &index, &ignored) != EXEC_OK ||
        index >= engine->type_count) return 0;
    const exec_func_type *type = &engine->types[index];
    if (type->param_count != parameters || type->result_count != 1 || type->results[0] != WASM_VALTYPE_I32) return 0;
    for (int i = 0; i < parameters; i++) if (type->params[i] != WASM_VALTYPE_I32) return 0;
    return 1;
}

static void guest_thread_abandon_create(native_store *store, native_process_capsule *capsule) {
    native_thread_execution *creator = native_process_capsule_thread(capsule);
    if (creator->create_pending && creator->create_done && !creator->create_result)
        (void)native_store_detach_thread(store, creator->creating_tid);
    native_store_cancel_thread_creation(store, creator);
}

static exec_status guest_posix_thread_sigmask_v1(void *data, const wasm_value *args, int count,
        wasm_value *results, int *result_count, exec_error *error, const waste_exec_engine *caller) {
    if (!guest_thread_capsule(data, caller)) return guest_posix_result(-POSIX_ENOSYS, results, result_count);
    return guest_posix_sigprocmask_impl(data, args, count, results, result_count, error, caller, 1);
}

static exec_status guest_posix_thread_kill_v1(void *data, const wasm_value *args, int count,
        wasm_value *results, int *result_count, exec_error *error, const waste_exec_engine *caller) {
    native_store *store = data;
    if (!guest_thread_capsule(store, caller)) return guest_posix_result(-POSIX_ENOSYS, results, result_count);
    if (count != 2 || args[0].type != WASM_VALTYPE_I64 || args[1].type != WASM_VALTYPE_I32)
        return guest_posix_result(-POSIX_EINVAL, results, result_count);
    int status = native_store_signal_thread(store, (uint64_t)args[0].i64, args[1].i32);
    if (!status && args[1].i32) {
        exec_status delivered = guest_posix_self_signal(store, caller, error);
        if (delivered != EXEC_OK) return delivered;
    }
    return guest_posix_result(status, results, result_count);
}

static exec_status guest_posix_thread_cancel_v1(void *data, const wasm_value *args, int count,
        wasm_value *results, int *result_count, exec_error *error, const waste_exec_engine *caller) {
    native_process_capsule *capsule = guest_thread_capsule(data, caller);
    (void)error;
    if (!capsule || count != 1 || args[0].type != WASM_VALTYPE_I64)
        return guest_posix_result(-POSIX_ENOSYS, results, result_count);
    native_thread_execution *target = native_process_capsule_find_thread(capsule, (uint64_t)args[0].i64);
    if (!target || target->state == NATIVE_PROCESS_EXITED || target->tls_initializing)
        return guest_posix_result(-POSIX_ESRCH, results, result_count);
    if (!native_thread_termination_started(target)) target->cancel_pending = 1;
    return guest_posix_result(0, results, result_count);
}

static exec_status guest_posix_thread_cancel_state_v1(void *data, const wasm_value *args, int count,
        wasm_value *results, int *result_count, exec_error *error, const waste_exec_engine *caller) {
    native_process_capsule *capsule = guest_thread_capsule(data, caller);
    (void)error;
    if (!capsule || count != 1 || args[0].type != WASM_VALTYPE_I32 ||
        (args[0].i32 != 0 && args[0].i32 != 1))
        return guest_posix_result(-POSIX_EINVAL, results, result_count);
    native_thread_execution *thread = native_process_capsule_thread(capsule);
    results[0] = (wasm_value){.type = WASM_VALTYPE_I32, .i32 = thread->cancel_enabled};
    *result_count = 1;
    thread->cancel_enabled = (uint8_t)args[0].i32;
    return EXEC_OK;
}

static exec_status guest_posix_thread_cancel_wait_v1(void *data, const wasm_value *args, int count,
        wasm_value *results, int *result_count, exec_error *error, const waste_exec_engine *caller) {
    native_process_capsule *capsule = guest_thread_capsule(data, caller);
    (void)error;
    if (!capsule || count != 1 || args[0].type != WASM_VALTYPE_I32 ||
        (args[0].i32 != 0 && args[0].i32 != 1))
        return guest_posix_result(-POSIX_EINVAL, results, result_count);
    native_process_capsule_thread(capsule)->cancel_waiting = (uint8_t)args[0].i32;
    return guest_posix_result(0, results, result_count);
}

static exec_status guest_posix_thread_testcancel_v1(void *data, const wasm_value *args, int count,
        wasm_value *results, int *result_count, exec_error *error, const waste_exec_engine *caller) {
    native_process_capsule *capsule = guest_thread_capsule(data, caller);
    (void)args; (void)error;
    if (!capsule || count) return guest_posix_result(-POSIX_ENOSYS, results, result_count);
    native_thread_execution *thread = native_process_capsule_thread(capsule);
    results[0] = (wasm_value){.type = WASM_VALTYPE_I32,
        .i32 = native_thread_cancellation_pending(thread)};
    *result_count = 1;
    if (native_thread_cancellation_pending(thread)) {
        thread->cancel_pending = 0;
        thread->cancellation_exit_pending = 1;
        thread->cancel_enabled = 0;
    }
    return EXEC_OK;
}

static exec_status guest_posix_thread_sigwait_v1(void *data, const wasm_value *args, int count,
        wasm_value *results, int *result_count, exec_error *error, const waste_exec_engine *caller) {
    native_store *store = data;
    if (!guest_thread_capsule(store, caller) || store->execution_control.synchronous_callbacks)
        return guest_posix_result(-POSIX_ENOSYS, results, result_count);
    if (count != 2 || !args[0].i32 || !args[1].i32)
        return guest_posix_result(count == 2 ? -POSIX_EFAULT : -POSIX_EINVAL, results, result_count);
    posix_wait_record *wait = &posix_kernel_thread(store->kernel)->wait;
    posix_sigset set;
    uint8_t bytes[POSIX_SIGSET_BYTES];
    if (wait->active && wait->signal_wait) set = wait->signal_wait_set;
    else {
        if (!guest_posix_read_guest(caller->memory, (uint32_t)args[0].i32, bytes, sizeof(bytes)))
            return guest_posix_result(-POSIX_EFAULT, results, result_count);
        posix_sigset_decode(&set, bytes);
    }
    for (;;) {
        if (guest_posix_cancellation_wait_pending(store)) {
            posix_kernel_cancel_wait(store->kernel);
            return guest_posix_result(-POSIX_ECANCELED, results, result_count);
        }
        exec_error local = {0};
        exec_status prepared = exec_memory_prepare_write(caller->memory, (uint32_t)args[1].i32, 4, &local);
        if (prepared != EXEC_OK) {
            posix_kernel_cancel_wait(store->kernel);
            return guest_posix_result(prepared == EXEC_ERROR_RESOURCE && !local.memory_fault ?
                -POSIX_ENOMEM : -POSIX_EFAULT, results, result_count);
        }
        int status = posix_kernel_signal_wait(store->kernel, &set);
        if (status == -POSIX_EINTR) {
            int restart = 0;
            exec_status delivered = guest_posix_deliver_signal(store, caller, &restart, error);
            if (delivered != EXEC_OK) return delivered;
            /* sigwait does not expose EINTR. Keep the copied selection when
             * a caught unrelated signal completes, irrespective of SA_RESTART. */
            continue;
        }
        if (status == -POSIX_EAGAIN) {
            error->status = EXEC_YIELD;
            error->yield_reason = EXEC_YIELD_SELECT;
            return EXEC_YIELD;
        }
        if (status < 0) return guest_posix_result(status, results, result_count);
        uint8_t result[4];
        for (unsigned i = 0; i < 4; i++) result[i] = (uint8_t)((uint32_t)status >> (i * 8));
        if (!guest_posix_write_guest(caller->memory, (uint32_t)args[1].i32, result, sizeof(result)))
            return guest_posix_result(-POSIX_EFAULT, results, result_count);
        return guest_posix_result(0, results, result_count);
    }
}

static exec_status guest_posix_thread_sigwaitinfo_v1(void *data, const wasm_value *args, int count,
        wasm_value *results, int *result_count, exec_error *error, const waste_exec_engine *caller) {
    native_store *store = data;
    if (!guest_thread_capsule(store, caller) || store->execution_control.synchronous_callbacks)
        return guest_posix_result(-POSIX_ENOSYS, results, result_count);
    if (count != 3 || !args[0].i32)
        return guest_posix_result(count == 3 ? -POSIX_EFAULT : -POSIX_EINVAL, results, result_count);
    posix_wait_record *wait = &posix_kernel_thread(store->kernel)->wait;
    posix_sigset set;
    uint64_t deadline = 0;
    int timed = 0;
    if (wait->active && wait->signal_wait) {
        set = wait->signal_wait_set;
        timed = wait->has_deadline;
        deadline = wait->deadline_ns;
    } else {
        uint8_t selection[POSIX_SIGSET_BYTES];
        if (!guest_posix_read_guest(caller->memory, (uint32_t)args[0].i32, selection, sizeof(selection)))
            return guest_posix_result(-POSIX_EFAULT, results, result_count);
        posix_sigset_decode(&set, selection);
        if (args[2].i32) {
            uint8_t bytes[POSIX_TIMESPEC_BYTES];
            posix_timespec timeout;
            if (!guest_posix_read_guest(caller->memory, (uint32_t)args[2].i32, bytes, sizeof(bytes)))
                return guest_posix_result(-POSIX_EFAULT, results, result_count);
            posix_timespec_decode(&timeout, bytes);
            if (posix_timespec_validate(&timeout))
                return guest_posix_result(-POSIX_EINVAL, results, result_count);
            if (!store->kernel->clock_now)
                return guest_posix_result(-POSIX_ENOSYS, results, result_count);
            uint64_t seconds = (uint64_t)timeout.tv_sec;
            uint64_t duration = seconds > (UINT64_MAX - (uint32_t)timeout.tv_nsec) / UINT64_C(1000000000) ?
                UINT64_MAX : seconds * UINT64_C(1000000000) + (uint32_t)timeout.tv_nsec;
            uint64_t now = store->kernel->clock_now(store->kernel->clock_data);
            deadline = duration > UINT64_MAX - now ? UINT64_MAX : now + duration;
            timed = 1;
        }
    }
    if (guest_posix_cancellation_wait_pending(store)) {
        posix_kernel_cancel_wait(store->kernel);
        return guest_posix_result(-POSIX_ECANCELED, results, result_count);
    }
    if (args[1].i32) {
        exec_error local = {0};
        exec_status prepared = exec_memory_prepare_write(caller->memory, (uint32_t)args[1].i32, 128, &local);
        if (prepared != EXEC_OK) {
            posix_kernel_cancel_wait(store->kernel);
            return guest_posix_result(prepared == EXEC_ERROR_RESOURCE && !local.memory_fault ?
                -POSIX_ENOMEM : -POSIX_EFAULT, results, result_count);
        }
    }
    posix_signal_info info = {0};
    int status = posix_kernel_signal_wait_info(store->kernel, &set, timed ? &deadline : NULL, &info);
    if (status == -POSIX_EINTR) {
        int restart = 0;
        exec_status delivered = guest_posix_deliver_signal(store, caller, &restart, error);
        if (delivered != EXEC_OK) return delivered;
    }
    if (status == -POSIX_EAGAIN && posix_kernel_wait_active(store->kernel)) {
        error->status = EXEC_YIELD;
        error->yield_reason = EXEC_YIELD_SELECT;
        return EXEC_YIELD;
    }
    if (status > 0 && args[1].i32) {
        uint8_t bytes[128] = {0};
        uint32_t words[] = {(uint32_t)status, 0, (uint32_t)info.code,
            (uint32_t)info.pid, info.uid, (uint32_t)info.status};
        for (unsigned i = 0; i < sizeof(words) / sizeof(words[0]); i++)
            for (unsigned j = 0; j < 4; j++) bytes[i * 4 + j] = (uint8_t)(words[i] >> (j * 8));
        if (!guest_posix_write_guest(caller->memory, (uint32_t)args[1].i32, bytes, sizeof(bytes)))
            return guest_posix_result(-POSIX_EFAULT, results, result_count);
    }
    return guest_posix_result(status, results, result_count);
}

static exec_status guest_posix_thread_create_v1(void *data, const wasm_value *args, int count,
        wasm_value *results, int *result_count, exec_error *error, const waste_exec_engine *caller) {
    native_store *store = data;
    native_process_capsule *capsule = guest_thread_capsule(store, caller);
    if (!capsule) return guest_posix_result(-POSIX_ENOSYS, results, result_count);
    if (store->execution_control.synchronous_callbacks)
        return guest_posix_result(-POSIX_ENOSYS, results, result_count);
    uint8_t wire[WASTE_THREAD_CREATE_BYTES];
    int failure = -POSIX_EINVAL;
    if (count != 3 || (uint32_t)args[1].i32 != sizeof(wire)) goto rejected;
    if (!args[0].i32 || !guest_posix_read_guest(caller->memory, (uint32_t)args[0].i32, wire, sizeof(wire))) {
        failure = -POSIX_EFAULT; goto rejected;
    }
    uint32_t version = guest_thread_u32(wire), routine = guest_thread_u32(wire + 4);
    uint32_t stack = guest_thread_u32(wire + 12), guard = guest_thread_u32(wire + 16);
    uint32_t flags = guest_thread_u32(wire + 20), entry;
    if (version != WASTE_THREAD_ABI_VERSION || !routine || stack < WASTE_THREAD_STACK_MIN ||
        flags > WASTE_THREAD_CREATE_DETACHED || guest_thread_u32(wire + 24) || guest_thread_u32(wire + 28)) goto rejected;
    exec_error ignored = {0};
    if (exec_find_export(capsule->engine, "__waste_thread_start_v1", &entry, &ignored) != EXEC_OK ||
        !guest_thread_type(capsule->engine, entry, 2)) { failure = -POSIX_ENOSYS; goto rejected; }
    exec_table *table = capsule->engine->table_count ? capsule->engine->tables[0] : NULL;
    if (!table || routine >= table->size || !table->elements[routine].owner) goto rejected;
    exec_table_element slot = table->elements[routine];
    waste_exec_engine *owner = native_store_process_engine(store, exec_clone_resolve(caller, slot.owner));
    if (!guest_thread_type(owner, slot.func_idx, 1) || owner->memory != caller->memory ||
        owner->execution_control != &store->execution_control) goto rejected;
    if (!args[2].i32 || exec_memory_prepare_write(caller->memory, (uint32_t)args[2].i32, 8, &ignored) != EXEC_OK) {
        failure = ignored.status == EXEC_ERROR_RESOURCE ? -POSIX_ENOMEM : -POSIX_EFAULT;
        goto rejected;
    }
    wasm_value arguments[2] = {{.type = WASM_VALTYPE_I32, .i32 = (int32_t)routine},
        {.type = WASM_VALTYPE_I32, .i32 = (int32_t)guest_thread_u32(wire + 8)}};
    uint64_t tid = 0;
    int status = native_store_create_thread_auto(store, entry, arguments, 2, stack, guard, &tid);
    if (status == NATIVE_THREAD_CREATE_PENDING) {
        native_thread_execution *creator = native_process_capsule_thread(capsule);
        native_thread_execution *candidate = native_process_capsule_find_thread(capsule, creator->creating_tid);
        candidate->routine_owner = owner;
        candidate->detached = (uint8_t)flags;
        error->status = EXEC_YIELD;
        error->yield_reason = EXEC_YIELD_THREAD_CREATE;
        return EXEC_YIELD;
    }
    if (status) return guest_posix_result(status, results, result_count);
    uint8_t encoded[8];
    guest_posix_le64(encoded, tid);
    if (!guest_posix_write_guest(caller->memory, (uint32_t)args[2].i32, encoded, sizeof(encoded))) {
        (void)native_store_detach_thread(store, tid);
        return guest_posix_result(-POSIX_EFAULT, results, result_count);
    }
    return guest_posix_result(0, results, result_count);
rejected:
    guest_thread_abandon_create(store, capsule);
    return guest_posix_result(failure, results, result_count);
}

static exec_status guest_posix_sched_yield_v1(void *data, const wasm_value *args, int count,
        wasm_value *results, int *result_count, exec_error *error, const waste_exec_engine *caller) {
    native_store *store = data;
    native_process_capsule *capsule = store ? native_store_active_capsule(store) : NULL;
    (void)args; (void)error;
    if (count) return guest_posix_result(-POSIX_EINVAL, results, result_count);
    if (!capsule || !capsule->is_application || !capsule->engine || !caller ||
        caller->memory != capsule->engine->memory ||
        caller->execution_control != &store->execution_control ||
        store->execution_control.synchronous_callbacks)
        return guest_posix_result(-POSIX_ENOSYS, results, result_count);
    /* EXEC_HOST_CONTROL_YIELD owns the resumable handoff. No descriptor,
     * deadline, process wait or public pthread object is created here. */
    return guest_posix_result(0, results, result_count);
}

static exec_status guest_posix_thread_join_v1(void *data, const wasm_value *args, int count,
        wasm_value *results, int *result_count, exec_error *error, const waste_exec_engine *caller) {
    native_store *store = data;
    if (!guest_thread_capsule(store, caller)) return guest_posix_result(-POSIX_ENOSYS, results, result_count);
    if (store->execution_control.synchronous_callbacks)
        return guest_posix_result(-POSIX_ENOSYS, results, result_count);
    if (count != 2) return guest_posix_result(-POSIX_EINVAL, results, result_count);
    native_thread_execution *current = native_process_capsule_thread(guest_thread_capsule(store, caller));
    if (native_thread_cancellation_pending(current)) {
        native_store_cancel_thread_join(store);
        return guest_posix_result(-POSIX_ECANCELED, results, result_count);
    }
    exec_error ignored = {0};
    if (args[1].i32 && exec_memory_prepare_write(caller->memory, (uint32_t)args[1].i32, 4, &ignored) != EXEC_OK) {
        native_store_cancel_thread_join(store);
        return guest_posix_result(ignored.status == EXEC_ERROR_RESOURCE ? -POSIX_ENOMEM : -POSIX_EFAULT,
            results, result_count);
    }
    wasm_value value = {.type = WASM_VALTYPE_I32};
    int status = native_store_join_thread(store, (uint64_t)args[0].i64, &value);
    if (status == -POSIX_EAGAIN) {
        error->status = EXEC_YIELD;
        error->yield_reason = EXEC_YIELD_THREAD_JOIN;
        return EXEC_YIELD;
    }
    if (status) return guest_posix_result(status, results, result_count);
    if (args[1].i32) {
        uint8_t bytes[4];
        guest_posix_le32(bytes, (uint32_t)value.i32);
        if (!guest_posix_write_guest(caller->memory, (uint32_t)args[1].i32, bytes, sizeof(bytes)))
            return guest_posix_result(-POSIX_EFAULT, results, result_count);
    }
    return guest_posix_result(0, results, result_count);
}

static exec_status guest_posix_thread_detach_v1(void *data, const wasm_value *args, int count,
        wasm_value *results, int *result_count, exec_error *error, const waste_exec_engine *caller) {
    native_store *store = data;
    (void)error;
    if (!guest_thread_capsule(store, caller)) return guest_posix_result(-POSIX_ENOSYS, results, result_count);
    return guest_posix_result(count == 1 ? native_store_detach_thread(store, (uint64_t)args[0].i64) : -POSIX_EINVAL,
        results, result_count);
}

static exec_status guest_posix_thread_self_v1(void *data, const wasm_value *args, int count,
        wasm_value *results, int *result_count, exec_error *error, const waste_exec_engine *caller) {
    native_process_capsule *capsule = guest_thread_capsule(data, caller);
    (void)args;
    if (!capsule || count) return exec_fail(error, EXEC_ERROR_UNSUPPORTED, "thread identity requires a shared-v1 application");
    results[0] = (wasm_value){.type = WASM_VALTYPE_I64, .i64 = (int64_t)capsule->selected_tid};
    *result_count = 1;
    return EXEC_OK;
}

static exec_status guest_posix_thread_exit_v1(void *data, const wasm_value *args, int count,
        wasm_value *results, int *result_count, exec_error *error, const waste_exec_engine *caller) {
    native_store *store = data;
    (void)results;
    if (!guest_thread_capsule(store, caller) || count != 1 || store->execution_control.synchronous_callbacks ||
        native_store_request_thread_exit(store, args))
        return exec_fail(error, EXEC_ERROR_UNSUPPORTED, "thread exit requires a live shared-v1 thread");
    *result_count = 0;
    error->status = EXEC_YIELD;
    error->yield_reason = EXEC_YIELD_THREAD_EXIT;
    return EXEC_YIELD;
}

/* Return the active image's fixed-width startup block pointer.  This is the
 * only guest-facing way to discover argv/envp storage; the block itself stays
 * in the process image and never crosses the host boundary as a pointer. */
static exec_status guest_posix_startup_v1(void *data, const wasm_value *args,
                                           int arg_count, wasm_value *results,
                                           int *result_count, exec_error *error,
                                           const waste_exec_engine *caller) {
    native_store *store = (native_store *)data;
    native_process_capsule *capsule;
    (void)caller; (void)error; (void)args;
    if (!store || arg_count != 0)
        return guest_posix_result(-POSIX_EINVAL, results, result_count);
    capsule = native_store_active_capsule(store);
    if (!capsule || !capsule->image || capsule->image->startup_ptr == 0)
        return guest_posix_result(-POSIX_ENOENT, results, result_count);
    return guest_posix_result((int32_t)capsule->image->startup_ptr, results,
                               result_count);
}

/* Copy from the active process image, not argv[0], cwd or a provider's image.
 * All failure paths precede the bounded write; no guest pointer is retained. */
static exec_status guest_posix_exec_limits_v1(void *data,
        const wasm_value *args, int arg_count, wasm_value *results,
        int *result_count, exec_error *error, const waste_exec_engine *caller) {
    uint8_t encoded[3 * sizeof(uint32_t)];
    (void)data; (void)error;
    if (arg_count != 2 || (uint32_t)args[1].i32 != sizeof(encoded))
        return guest_posix_result(-POSIX_EINVAL, results, result_count);
    if (!caller || !caller->memory || !args[0].i32)
        return guest_posix_result(-POSIX_EFAULT, results, result_count);
    guest_posix_le32(encoded, PROCESS_EXEC_MAX_ARGS);
    guest_posix_le32(encoded + 4, PROCESS_EXEC_MAX_ENV);
    guest_posix_le32(encoded + 8, PROCESS_EXEC_MAX_BYTES);
    if (!guest_posix_write_guest(caller->memory, (uint32_t)args[0].i32,
                                 encoded, sizeof(encoded)))
        return guest_posix_result(-POSIX_EFAULT, results, result_count);
    return guest_posix_result(0, results, result_count);
}

static exec_status guest_posix_executable_path_v1(void *data,
                                                  const wasm_value *args,
                                                  int arg_count,
                                                  wasm_value *results,
                                                  int *result_count,
                                                  exec_error *error,
                                                  const waste_exec_engine *caller) {
    native_store *store = (native_store *)data;
    native_process_capsule *capsule;
    exec_memory *memory = NULL;
    (void)error;
    if (!store || arg_count != 2)
        return guest_posix_result(-POSIX_EINVAL, results, result_count);
    capsule = native_store_active_capsule(store);
    if (!capsule || !capsule->executable_path[0])
        return guest_posix_result(-POSIX_ENOENT, results, result_count);
    uint32_t offset = (uint32_t)args[0].i32;
    uint32_t capacity = (uint32_t)args[1].i32;
    if (!offset || !caller || !caller->memory)
        return guest_posix_result(-POSIX_EFAULT, results, result_count);
    memory = caller->memory;
    size_t length = strlen(capsule->executable_path);
    if (capacity <= length)
        return guest_posix_result(-POSIX_ERANGE, results, result_count);
    if (!guest_posix_write_guest(memory, offset, capsule->executable_path, length + 1))
        return guest_posix_result(-POSIX_EFAULT, results, result_count);
    return guest_posix_result((int32_t)length, results, result_count);
}

/* ---- dynamic loading host functions ---- */

/* Resolve each parked thread's current blocker from its dependency path.
 * Notification ends a wait edge even before the thread gets scheduled. */
static int guest_posix_loader_wait_cycle(native_store *store, native_process_capsule *capsule,
        uint64_t waiter, uint64_t owner) {
    for (uint32_t step = 0; owner && step < capsule->thread_count; step++) {
        if (owner == waiter) return 1;
        const native_thread_execution *peer = native_process_capsule_find_thread(capsule, owner);
        if (!peer || peer->state == NATIVE_PROCESS_EXITED || !peer->library_waiting ||
            peer->atomic_kind != NATIVE_WORD_WAIT_LOADER || peer->atomic_state != NATIVE_ATOMIC_WAITING)
            return 0;
        owner = native_store_library_wait_owner(store, peer->tid, peer->library_wait_dependency);
    }
    return owner != 0;
}

/* dlopen_v1(path_ptr, path_len, flags) -> handle
 * Handle is 1-based library index; 0 means failure. */
static exec_status guest_posix_dlopen_v1(void *data, const wasm_value *args,
                                           int arg_count, wasm_value *results,
                                           int *result_count,
                                           exec_error *error,
                                           const waste_exec_engine *caller) {
    native_store *store = (native_store *)data;
    exec_memory *memory = (void *)0;
    native_process_capsule *capsule;
    char resolved[NATIVE_EXEC_PATH_MAX];
    int status;
    if (!store || arg_count < 3)
        return guest_posix_result(0, results, result_count);
    if (guest_posix_memory(caller, &memory, error) != EXEC_OK)
        return error->status;
    capsule = native_store_active_capsule(store);
    if (!capsule) return guest_posix_result(0, results, result_count);
    uint32_t path_ptr = (uint32_t)args[0].i32;
    uint32_t path_len = (uint32_t)args[1].i32;
    int flags = args[2].i32;
    int binding = flags & 3;
    if ((flags & ~0x103) || (binding != 1 && binding != 2))
        return guest_posix_result(0, results, result_count);
    if (!path_ptr && !path_len) {
        int handle = native_store_open_main_library(store);
        return guest_posix_result(handle > 0 ? handle : 0, results, result_count);
    }
    if (path_len == 0 || path_len >= NATIVE_EXEC_PATH_MAX)
        return guest_posix_result(0, results, result_count);
    char path[NATIVE_EXEC_PATH_MAX];
    if (!guest_posix_read_guest(memory, path_ptr, path, path_len))
        return guest_posix_result(0, results, result_count);
    path[path_len] = '\0';
    /* If the path is absolute and exists, use it directly; otherwise
     * resolve as a library name through the search path. */
    const char *load_path = path;
    if (path[0] != '/') {
        status = native_store_resolve_library(store, path, resolved,
                                              sizeof(resolved));
        if (status != 0) return guest_posix_result(0, results, result_count);
        load_path = resolved;
    }
    native_thread_execution *thread = native_process_capsule_thread(capsule);
    uint32_t depth = caller && caller->evaluator.active_call_depth ?
        caller->evaluator.active_call_depth - 1 : UINT32_MAX;
    uint64_t token = depth < EXEC_MAX_CALL_DEPTH ?
        caller->evaluator.host_call_tokens[depth] : 0;
    if (thread && thread->library_waiting) {
        int same_wait = thread->library_wait_caller == caller &&
            thread->library_wait_depth == depth &&
            thread->library_wait_token == token &&
            strcmp(thread->library_wait_path, load_path) == 0;
        if (same_wait && thread->atomic_kind == NATIVE_WORD_WAIT_LOADER) {
            if (thread->atomic_state == NATIVE_ATOMIC_WAITING) {
                if (error) {
                    error->status = EXEC_YIELD;
                    error->yield_reason = EXEC_YIELD_ATOMIC_WAIT;
                }
                return EXEC_YIELD;
            }
            thread->library_waiting = 0;
            thread->library_wait_caller = NULL;
            thread->library_wait_path[0] = '\0';
            thread->library_wait_dependency[0] = '\0';
            thread->library_wait_token = 0;
            thread->atomic_state = NATIVE_ATOMIC_IDLE;
            thread->atomic_kind = NATIVE_WORD_WAIT_WASM;
            thread->atomic_memory = NULL;
        } else if (thread->atomic_kind == NATIVE_WORD_WAIT_LOADER &&
                   thread->atomic_state == NATIVE_ATOMIC_WAITING) {
            return guest_posix_result(0, results, result_count);
        }
    }
    char wait_dependency[NATIVE_EXEC_PATH_MAX];
    uint64_t owner = thread ? native_store_library_wait_owner(store, thread->tid, load_path) : 0;
    if (owner) {
        snprintf(wait_dependency, sizeof(wait_dependency), "%s", load_path);
        goto park_library;
    }
    native_library_load_activation previous_activation = store->library_load_activation;
    store->library_load_activation = (native_library_load_activation){
        .caller = (waste_exec_engine *)caller,
        .depth = depth,
        .dlopen_flags = (uint32_t)flags,
        .tid = thread ? thread->tid : 0,
        .token = token,
        .active = 1
    };
    status = native_store_load_library_with_flags(store, load_path,
                                                   (flags & 0x100) != 0,
                                                   error);
    if (status == -POSIX_EBUSY)
        snprintf(wait_dependency, sizeof(wait_dependency), "%s", store->library_load_activation.blocked_path);
    store->library_load_activation = previous_activation;
    if (status == EXEC_YIELD) return EXEC_YIELD;
    if (capsule->loader_error.status != EXEC_OK) {
        *error = capsule->loader_error;
        return error->status;
    }
    if (status == -POSIX_EBUSY && thread && wait_dependency[0]) {
        owner = native_store_library_wait_owner(store, thread->tid, wait_dependency);
        if (owner) goto park_library;
    }
    if (status != 0) return guest_posix_result(0, results, result_count);
    /* A constructor can append another library. Resolve the requested path,
     * rather than returning the final slot of a reentrant load. */
    for (uint32_t i = 0; i < capsule->loaded_library_count; i++)
        if (capsule->loaded_libraries[i].engine && !capsule->loaded_libraries[i].failed &&
            strcmp(capsule->loaded_libraries[i].path, load_path) == 0)
            return guest_posix_result((int32_t)(i + 1), results, result_count);
    return exec_fail(error, EXEC_ERROR_TRAP, "loaded library lost its published handle");

park_library:
    {
        if (thread->atomic_state != NATIVE_ATOMIC_IDLE ||
            guest_posix_loader_wait_cycle(store, capsule, thread->tid, owner))
            return guest_posix_result(0, results, result_count);
        thread->library_wait_caller = (waste_exec_engine *)caller;
        thread->library_wait_depth = depth;
        thread->library_wait_token = token;
        snprintf(thread->library_wait_path, sizeof(thread->library_wait_path),
                 "%s", load_path);
        snprintf(thread->library_wait_dependency, sizeof(thread->library_wait_dependency),
                 "%s", wait_dependency);
        thread->library_waiting = 1;
        thread->atomic_memory = NULL;
        thread->atomic_width = 0;
        thread->atomic_has_deadline = 0;
        thread->atomic_kind = NATIVE_WORD_WAIT_LOADER;
        thread->atomic_state = NATIVE_ATOMIC_WAITING;
        if (error) {
            error->status = EXEC_YIELD;
            error->yield_reason = EXEC_YIELD_ATOMIC_WAIT;
        }
        return EXEC_YIELD;
    }
}

/* dlsym_v1(handle, name_ptr, name_len) -> address
 * For function exports: installs a trampoline in the shared table and
 * returns the table index (usable as a wasm function pointer).
 * For global exports: returns the global's i32 value (typically a
 * relocated memory address).  Returns 0 on failure. */
static exec_status guest_posix_dlsym_v1(void *data, const wasm_value *args,
        int argc, wasm_value *results, int *count, exec_error *error,
        const waste_exec_engine *caller) {
    native_store *store = data;
    (void)error;
    if (argc != 3 || !caller || !caller->memory || !args[0].i32 ||
        args[2].i32 <= 0 || (uint32_t)args[2].i32 >= WAST_MAX_EXPORT_NAME)
        return guest_posix_result(0, results, count);
    char name[WAST_MAX_EXPORT_NAME];
    uint32_t address = 0;
    if (!guest_posix_read_guest(caller->memory, (uint32_t)args[1].i32, name, (uint32_t)args[2].i32) ||
        native_store_lookup_symbol(store, (uint32_t)args[0].i32, name, (uint32_t)args[2].i32, &address))
        return guest_posix_result(0, results, count);
    return guest_posix_result((int32_t)address, results, count);
}

static exec_status guest_posix_dlsym_v2(void *data, const wasm_value *args,
        int argc, wasm_value *results, int *count, exec_error *error,
        const waste_exec_engine *caller) {
    (void)error;
    if (argc != 4 || !caller || !caller->memory || args[2].i32 <= 0 ||
        (uint32_t)args[2].i32 >= WAST_MAX_EXPORT_NAME)
        return guest_posix_result(-POSIX_EINVAL, results, count);
    char name[WAST_MAX_EXPORT_NAME];
    uint32_t length = (uint32_t)args[2].i32, output = (uint32_t)args[3].i32;
    if (!args[1].i32 || !guest_posix_read_guest(caller->memory, (uint32_t)args[1].i32, name, length))
        return guest_posix_result(-POSIX_EFAULT, results, count);
    exec_error access = {0};
    if (!output || exec_memory_prepare_write(caller->memory, output, 4, &access) != EXEC_OK)
        return guest_posix_result(access.status == EXEC_ERROR_RESOURCE ? -POSIX_ENOMEM : -POSIX_EFAULT,
                                   results, count);
    uint32_t address = 0;
    int status = native_store_lookup_symbol(data, (uint32_t)args[0].i32, name, length, &address);
    if (status) return guest_posix_result(status, results, count);
    uint8_t bytes[4]; guest_posix_le32(bytes, address);
    if (!guest_posix_write_guest(caller->memory, output, bytes, sizeof(bytes)))
        return guest_posix_result(-POSIX_EFAULT, results, count);
    return guest_posix_result(0, results, count);
}

/* dlclose_v1(handle) -> status (0 success, negative errno on failure) */
static exec_status guest_posix_dlclose_v1(void *data, const wasm_value *args,
                                            int arg_count, wasm_value *results,
                                            int *result_count,
                                            exec_error *error,
                                            const waste_exec_engine *caller) {
    native_store *store = (native_store *)data;
    native_process_capsule *capsule;
    if (!store || arg_count < 1)
        return guest_posix_result(-POSIX_EINVAL, results, result_count);
    capsule = native_store_active_capsule(store);
    if (!capsule) return guest_posix_result(-POSIX_EINVAL, results,
                                              result_count);
    uint32_t handle = (uint32_t)args[0].i32;
    if (handle == NATIVE_DL_MAIN_HANDLE)
        return guest_posix_result(native_store_close_main_library(store), results, result_count);
    if (handle == 0 || handle > capsule->loaded_library_count)
        return guest_posix_result(-POSIX_EINVAL, results, result_count);
    native_thread_execution *thread = native_process_capsule_thread(capsule);
    uint32_t depth = caller && caller->evaluator.active_call_depth ?
        caller->evaluator.active_call_depth - 1 : UINT32_MAX;
    uint64_t token = depth < EXEC_MAX_CALL_DEPTH ?
        caller->evaluator.host_call_tokens[depth] : 0;
    native_library_load_activation previous_activation = store->library_load_activation;
    store->library_load_activation = (native_library_load_activation){
        .caller = (waste_exec_engine *)caller,
        .depth = depth,
        .tid = thread ? thread->tid : 0,
        .token = token,
        .active = token != 0
    };
    int status = native_store_unload_library_with_error(store, handle - 1,
                                                         error);
    store->library_load_activation = previous_activation;
    if (status == EXEC_YIELD) return EXEC_YIELD;
    if (capsule->loader_error.status != EXEC_OK) {
        *error = capsule->loader_error;
        return error->status;
    }
    return guest_posix_result(status, results, result_count);
}

/* ---- Host upload/download yields ---- */

/* test_suite_v1(request, length, reply, capacity) -> reply length / -1.
 * Wire version 1: u32 version followed by bounded NUL-terminated argv strings.
 * The runtime owns isolated batch execution. Resume copies a bounded response
 * to the original guest; that guest writes through its own descriptors. */
/* Validate the entire future reply without allocating/dirtying guest pages.
 * Virtual process memory also requires the capsule's region access check. */
static int guest_posix_suite_reply_range(exec_memory *memory, uint32_t offset,
                                         uint32_t length) {
    uint64_t pages = memory->process_virtual_memory ? memory->pages : memory->linear_pages;
    if (!length || pages > UINT64_MAX / 65536u || !memory->page_protection ||
        (uint64_t)offset + length > pages * 65536u) return 0;
    exec_error ignored = {0};
    if (memory->access_check && memory->access_check(memory, offset, length,
            EXEC_MEMORY_PROT_WRITE, memory->access_check_context, &ignored) != EXEC_OK) return 0;
    uint64_t last = ((uint64_t)offset + length - 1) / 65536u;
    for (uint64_t page = offset / 65536u; page <= last; page++)
        if (!(memory->page_protection[page] & EXEC_MEMORY_PROT_WRITE)) return 0;
    return 1;
}

/* render_test_v1(reply, capacity) -> response length, or -1 if unavailable.
 * (0, 0) queries the configured capacity. The response is a little-endian
 * u32 pass flag followed by JSON bytes. The guest owns file creation. */
static exec_status guest_posix_render_test_v1(
        void *data, const wasm_value *args, int arg_count,
        wasm_value *results, int *result_count, exec_error *error,
        const waste_exec_engine *caller) {
    native_store *store = data;
    exec_memory *memory = NULL;
    if (!store || !store->render_test_enabled || arg_count != 2)
        return guest_posix_result(-1, results, result_count);
    uint32_t offset = (uint32_t)args[0].i32, capacity = (uint32_t)args[1].i32;
    if (!offset && !capacity)
        return guest_posix_result(RENDER_TEST_REPLY_MAX_BYTES, results, result_count);
    if (guest_posix_memory(caller, &memory, error) != EXEC_OK ||
        capacity < 4 || capacity > RENDER_TEST_REPLY_MAX_BYTES ||
        !guest_posix_suite_reply_range(memory, offset, capacity))
        return guest_posix_result(-1, results, result_count);
    native_host_io_state *io = &store->host_io;
    if (io->kind == NATIVE_HOST_IO_RENDER_TEST && io->result) {
        int32_t length = -1;
        if (io->result == 1 && io->data_len >= 4 && io->data_len <= capacity &&
            guest_posix_write_guest(memory, offset, io->data, io->data_len))
            length = (int32_t)io->data_len;
        free(io->data);
        memset(io, 0, sizeof(*io));
        return guest_posix_result(length, results, result_count);
    }
    if (io->kind != NATIVE_HOST_IO_NONE)
        return guest_posix_result(-1, results, result_count);
    io->kind = NATIVE_HOST_IO_RENDER_TEST;
    error->yield_reason = EXEC_YIELD_HOST_IO;
    return EXEC_YIELD;
}

static exec_status guest_posix_test_suite_v1(
        void *data, const wasm_value *args, int arg_count,
        wasm_value *results, int *result_count, exec_error *error,
        const waste_exec_engine *caller) {
    native_store *store = data;
    exec_memory *memory = NULL;
    if (!store || !store->test_suite_enabled || arg_count != 4 ||
        guest_posix_memory(caller, &memory, error) != EXEC_OK)
        return guest_posix_result(-1, results, result_count);
    native_host_io_state *io = &store->host_io;
    if (io->kind == NATIVE_HOST_IO_TEST_SUITE && io->result) {
        int32_t length = -1;
        if (io->result == 1 && io->data_len <= (uint32_t)args[3].i32 &&
            io->data_len <= SUITE_GUEST_REPLY_MAX_BYTES &&
            guest_posix_write_guest(memory, (uint32_t)args[2].i32, io->data, io->data_len))
            length = (int32_t)io->data_len;
        free(io->data);
        memset(io, 0, sizeof(*io));
        return guest_posix_result(length, results, result_count);
    }
    uint32_t length = (uint32_t)args[1].i32;
    uint32_t capacity = (uint32_t)args[3].i32;
    if (io->kind != NATIVE_HOST_IO_NONE || length < 4 || length > SUITE_GUEST_REQUEST_MAX_BYTES ||
        capacity < 16 || capacity > SUITE_GUEST_REPLY_MAX_BYTES ||
        !guest_posix_suite_reply_range(memory, (uint32_t)args[2].i32, capacity))
        return guest_posix_result(-1, results, result_count);
    uint8_t *request = malloc(length);
    if (!request) return guest_posix_result(-1, results, result_count);
    int valid = guest_posix_read_guest(memory, (uint32_t)args[0].i32, request, length) &&
        request[0] == 1 && !request[1] && !request[2] && !request[3];
    unsigned count = 0;
    for (size_t i = 4; valid && i < length;) {
        size_t start = i;
        while (i < length && request[i]) i++;
        if (i == length || i == start || ++count > SUITE_GUEST_MAX_ARGS) { valid = 0; break; }
        const char *arg = (const char *)request + start;
        if (arg[0] == '-' && strcmp(arg, "--list") && strcmp(arg, "--help") &&
            strcmp(arg, "--json") && strncmp(arg, "--group=", 8) &&
            strncmp(arg, "--exclude=", 10) && strncmp(arg, "--exclude-group=", 16) &&
            strncmp(arg, "--jobs=", 7) && strncmp(arg, "--timeout-ms=", 13) &&
            strncmp(arg, "--timeout-group=", 16)) valid = 0;
        if (!strncmp(arg, "--jobs=", 7)) {
            unsigned jobs = 0;
            const char *number = arg + 7;
            if (!*number) valid = 0;
            for (; valid && *number; number++) {
                if (*number < '0' || *number > '9' ||
                    jobs > SUITE_BROWSER_MAX_JOBS / 10u) { valid = 0; break; }
                jobs = jobs * 10u + (unsigned)(*number - '0');
                if (jobs > SUITE_BROWSER_MAX_JOBS) valid = 0;
            }
            if (!jobs) valid = 0;
        }
        i++;
    }
    if (!valid) { free(request); return guest_posix_result(-1, results, result_count); }
    io->data = request;
    io->data_len = length;
    io->kind = NATIVE_HOST_IO_TEST_SUITE;
    error->yield_reason = EXEC_YIELD_HOST_IO;
    return EXEC_YIELD;
}

/* host_upload_v1(path_ptr, path_len, flags) -> written_bytes or -1.
 * First call records the destination path and yields EXEC_YIELD_HOST_IO so
 * the host can offer a file picker.  The host writes bytes through the shared
 * waste_wast_host_io_provide_upload export (browser) or scripted CLI reply,
 * then resumes.  Resume commits the bytes to the kernel VFS and returns the
 * written count.  Cancellation returns -1 with no file created. */
static exec_status guest_posix_host_upload_v1(
        void *data, const wasm_value *args, int arg_count,
        wasm_value *results, int *result_count, exec_error *error,
        const waste_exec_engine *caller) {
    native_store *store = (native_store *)data;
    exec_memory *memory = NULL;
    (void)caller;
    if (!store || arg_count < 3)
        return guest_posix_result(-1, results, result_count);
    native_host_io_state *host_io = &store->host_io;
    int flags = (int)args[2].i32;
    int vb = flags & 1;

    if (vb) guest_platform_trace(store, "host-upload-entry");

    if (host_io->kind == NATIVE_HOST_IO_UPLOAD && host_io->result != 0) {
        if (vb) guest_platform_trace(store, "host-upload-resume");
        int32_t ret = -1;
        if (host_io->result == 1 && host_io->data && store->kernel) {
            posix_path_metadata metadata = {
                POSIX_NODE_REGULAR, 0644u, 0, 0,
                (int64_t)host_io->data_len, 0, 0, 0
            };
            int status = posix_kernel_path_add_data(
                store->kernel, host_io->path, &metadata,
                host_io->data, host_io->data_len);
            ret = status == 0 ? (int32_t)host_io->data_len : -1;
        }
        free(host_io->data);
        host_io->data = NULL;
        host_io->data_len = 0;
        host_io->kind = NATIVE_HOST_IO_NONE;
        host_io->result = 0;
        return guest_posix_result(ret, results, result_count);
    }

    if (guest_posix_memory(caller, &memory, error) != EXEC_OK)
        return guest_posix_result(-1, results, result_count);

    uint32_t path_ptr = (uint32_t)args[0].i32;
    uint32_t path_len = (uint32_t)args[1].i32;
    if (path_len == 0 || path_len >= POSIX_PATH_NODE_NAME_MAX)
        return guest_posix_result(-1, results, result_count);
    if (!guest_posix_read_guest(memory, path_ptr, host_io->path, path_len))
        return guest_posix_result(-1, results, result_count);
    host_io->path[path_len] = '\0';
    host_io->path_len = (int)path_len;
    host_io->kind = NATIVE_HOST_IO_UPLOAD;
    host_io->result = 0;
    host_io->verbose = vb;
    free(host_io->data);
    host_io->data = NULL;
    host_io->data_len = 0;
    if (vb) guest_platform_trace(store, "host-upload-yield");
    error->yield_reason = EXEC_YIELD_HOST_IO;
    return EXEC_YIELD;
}

/* host_download_v1(name_ptr, name_len, data_ptr, data_len, flags) -> 0/-1.
 * First call copies the filename and payload out of guest memory and yields;
 * the host offers a save dialog and completes/cancels.  Resume returns 0 on
 * success and -1 on cancellation. */
static exec_status guest_posix_host_download_v1(
        void *data, const wasm_value *args, int arg_count,
        wasm_value *results, int *result_count, exec_error *error,
        const waste_exec_engine *caller) {
    native_store *store = (native_store *)data;
    exec_memory *memory = NULL;
    (void)caller;
    if (!store || arg_count < 5)
        return guest_posix_result(-1, results, result_count);
    native_host_io_state *host_io = &store->host_io;
    int flags = (int)args[4].i32;
    int vb = flags & 1;

    if (vb) guest_platform_trace(store, "host-download-entry");

    if (host_io->kind == NATIVE_HOST_IO_DOWNLOAD && host_io->result != 0) {
        if (vb) guest_platform_trace(store, "host-download-resume");
        int32_t ret = host_io->result == -1 ? -1 : 0;
        free(host_io->data);
        host_io->data = NULL;
        host_io->data_len = 0;
        host_io->kind = NATIVE_HOST_IO_NONE;
        host_io->result = 0;
        return guest_posix_result(ret, results, result_count);
    }

    if (guest_posix_memory(caller, &memory, error) != EXEC_OK)
        return guest_posix_result(-1, results, result_count);

    uint32_t name_ptr = (uint32_t)args[0].i32;
    uint32_t name_len = (uint32_t)args[1].i32;
    uint32_t data_ptr = (uint32_t)args[2].i32;
    uint32_t data_len = (uint32_t)args[3].i32;
    if (name_len == 0 || name_len >= POSIX_PATH_NODE_NAME_MAX)
        return guest_posix_result(-1, results, result_count);
    if (!guest_posix_read_guest(memory, name_ptr, host_io->path, name_len))
        return guest_posix_result(-1, results, result_count);
    host_io->path[name_len] = '\0';
    host_io->path_len = (int)name_len;

    uint8_t *copy = NULL;
    if (data_len > 0) {
        copy = (uint8_t *)malloc(data_len);
        if (!copy)
            return guest_posix_result(-1, results, result_count);
        if (!guest_posix_read_guest(memory, data_ptr, copy, data_len)) {
            free(copy);
            return guest_posix_result(-1, results, result_count);
        }
    }
    free(host_io->data);
    host_io->data = copy;
    host_io->data_len = data_len;
    host_io->kind = NATIVE_HOST_IO_DOWNLOAD;
    host_io->result = 0;
    host_io->verbose = vb;
    if (vb) guest_platform_trace(store, "host-download-yield");
    error->yield_reason = EXEC_YIELD_HOST_IO;
    return EXEC_YIELD;
}

/* Clipboard text is owned across the same explicit host-I/O yield as download.
 * The platform must acknowledge the actual copy (or cancellation) before resume.
 * flags is reserved and must be zero; encoding belongs to the guest command. */
static exec_status guest_posix_host_clipboard_copy_v1(
        void *data, const wasm_value *args, int arg_count,
        wasm_value *results, int *result_count, exec_error *error,
        const waste_exec_engine *caller) {
    native_store *store = data;
    exec_memory *memory = NULL;
    if (!store || arg_count != 3)
        return guest_posix_result(-1, results, result_count);
    native_host_io_state *io = &store->host_io;
    if (io->kind == NATIVE_HOST_IO_CLIPBOARD && io->result) {
        int result = io->result == 1 ? 0 : -1;
        free(io->data);
        memset(io, 0, sizeof(*io));
        return guest_posix_result(result, results, result_count);
    }
    uint32_t length = (uint32_t)args[1].i32;
    if (io->kind != NATIVE_HOST_IO_NONE || args[2].i32 ||
        length > CLIPBOARD_MAX_BYTES ||
        guest_posix_memory(caller, &memory, error) != EXEC_OK)
        return guest_posix_result(-1, results, result_count);
    uint8_t *copy = malloc(length ? length : 1);
    if (!copy) return guest_posix_result(-1, results, result_count);
    if (!guest_posix_read_guest(memory, (uint32_t)args[0].i32, copy, length)) {
        free(copy);
        return guest_posix_result(-1, results, result_count);
    }
    free(io->data);
    memset(io, 0, sizeof(*io));
    io->data = copy;
    io->data_len = length;
    io->kind = NATIVE_HOST_IO_CLIPBOARD;
    error->yield_reason = EXEC_YIELD_HOST_IO;
    return EXEC_YIELD;
}

/* ---- POSIX function dispatch tables ---- */

static exec_host_func guest_posix_function(const char *module,
                                             const char *name) {
    if (strcmp(module, "waste_kernel") == 0) {
        if (strcmp(name, "call_depth_remaining_v1") == 0) return guest_posix_call_depth_remaining_v1;
        if (strcmp(name, "thread_info_v1") == 0) return guest_posix_thread_info_v1;
        if (strcmp(name, "probe_read32_v1") == 0) return guest_posix_probe_read32_v1;
        if (strcmp(name, "memory_budget_v1") == 0) return guest_posix_memory_budget_v1;
        if (strcmp(name, "spawn_v1") == 0) return guest_posix_spawn_v1;
        if (strcmp(name, "callback_retain_v1") == 0) return guest_posix_callback_retain_v1;
        if (strcmp(name, "callback_retain_exit_v1") == 0) return guest_posix_callback_retain_exit_v1;
        if (strcmp(name, "callback_publish_exit_v1") == 0) return guest_posix_callback_publish_exit_v1;
        if (strcmp(name, "callback_claim_exit_v1") == 0) return guest_posix_callback_claim_exit_v1;
        if (strcmp(name, "call_scalar_v1") == 0) return guest_posix_call_scalar_v1;
        if (strcmp(name, "callback_retain_dso_v1") == 0) return guest_posix_callback_retain_dso_v1;
        if (strcmp(name, "callback_release_v1") == 0) return guest_posix_callback_release_v1;
        if (strcmp(name, "thread_set_finalizer_v1") == 0) return guest_posix_thread_set_finalizer_v1;
        if (strcmp(name, "thread_set_finalizer_v2") == 0) return guest_posix_thread_set_finalizer_v2;
        if (strcmp(name, "thread_create_v1") == 0) return guest_posix_thread_create_v1;
        if (strcmp(name, "thread_sigmask_v1") == 0) return guest_posix_thread_sigmask_v1;
        if (strcmp(name, "thread_kill_v1") == 0) return guest_posix_thread_kill_v1;
        if (strcmp(name, "thread_cancel_v1") == 0) return guest_posix_thread_cancel_v1;
        if (strcmp(name, "thread_cancel_state_v1") == 0) return guest_posix_thread_cancel_state_v1;
        if (strcmp(name, "thread_cancel_wait_v1") == 0) return guest_posix_thread_cancel_wait_v1;
        if (strcmp(name, "thread_testcancel_v1") == 0) return guest_posix_thread_testcancel_v1;
        if (strcmp(name, "thread_sigwait_v1") == 0) return guest_posix_thread_sigwait_v1;
        if (strcmp(name, "thread_sigwaitinfo_v1") == 0) return guest_posix_thread_sigwaitinfo_v1;
        if (strcmp(name, "thread_join_v1") == 0) return guest_posix_thread_join_v1;
        if (strcmp(name, "sched_yield_v1") == 0) return guest_posix_sched_yield_v1;
        if (strcmp(name, "pread_v1") == 0) return guest_posix_pread_v1;
        if (strcmp(name, "pwrite_v1") == 0) return guest_posix_pwrite_v1;
        if (strcmp(name, "seek_v1") == 0) return guest_posix_seek_v1;
        if (strcmp(name, "fcntl64_v1") == 0) return guest_posix_fcntl64_v1;
        if (strcmp(name, "fallocate_v1") == 0) return guest_posix_fallocate_v1;
        if (strcmp(name, "fadvise_v1") == 0) return guest_posix_fadvise_v1;
        if (strcmp(name, "thread_detach_v1") == 0) return guest_posix_thread_detach_v1;
        if (strcmp(name, "thread_self_v1") == 0) return guest_posix_thread_self_v1;
        if (strcmp(name, "mutation_enter_v1") == 0) return guest_posix_mutation_enter_v1;
        if (strcmp(name, "once_begin_v1") == 0) return guest_posix_once_begin_v1;
        if (strcmp(name, "once_owned_v1") == 0) return guest_posix_once_owned_v1;
        if (strcmp(name, "once_end_v1") == 0) return guest_posix_once_end_v1;
        if (strcmp(name, "once_wait_v1") == 0) return guest_posix_once_wait_v1;
        if (strcmp(name, "mutation_leave_v1") == 0) return guest_posix_mutation_leave_v1;
        if (strcmp(name, "thread_exit_v1") == 0) return guest_posix_thread_exit_v1;
        if (strcmp(name, "wait_word_v1") == 0) return guest_posix_wait_word_v1;
        if (strcmp(name, "wake_word_v1") == 0) return guest_posix_wake_word_v1;
        if (strcmp(name, "abort_v1") == 0) return guest_posix_abort;
        if (strcmp(name, "sigaction_v1") == 0) return guest_posix_sigaction_v1;
        if (strcmp(name, "alarm_v1") == 0) return guest_posix_alarm_v1;
        if (strcmp(name, "waitpid_until_v1") == 0) return guest_posix_waitpid_until_v1;
        if (strcmp(name, "waitid_v1") == 0) return guest_posix_waitid_v1;
        if (strcmp(name, "posix_madvise_v1") == 0) return guest_posix_posix_madvise;
        if (strcmp(name, "startup_v1") == 0) return guest_posix_startup_v1;
        if (strcmp(name, "executable_path_v1") == 0) return guest_posix_executable_path_v1;
        if (strcmp(name, "exec_limits_v1") == 0) return guest_posix_exec_limits_v1;
        if (strcmp(name, "getsid_v1") == 0) return guest_posix_getsid_v1;
        if (strcmp(name, "getpgid_v1") == 0) return guest_posix_getpgid_v1;
        if (strcmp(name, "setsid_v1") == 0) return guest_posix_setsid_v1;
        if (strcmp(name, "tcgetpgrp_v1") == 0) return guest_posix_tcgetpgrp_v1;
        if (strcmp(name, "open_v1") == 0) return guest_posix_open;
        if (strcmp(name, "io_result_v1") == 0) return guest_posix_io_result_v1;
        if (strcmp(name, "message_v1") == 0) return guest_posix_message_v1;
        if (strcmp(name, "mqueue_v1") == 0) return guest_posix_mqueue_v1;
        if (strcmp(name, "aio_v1") == 0) return guest_posix_aio_v1;
        if (strcmp(name, "fsync_v1") == 0) return guest_posix_fsync;
        if (strcmp(name, "ftruncate_v1") == 0) return guest_posix_ftruncate;
        if (strcmp(name, "openat_v1") == 0) return guest_posix_openat_v1;
        if (strcmp(name, "fstatat_v1") == 0) return guest_posix_fstatat_v1;
        if (strcmp(name, "fstatat_v2") == 0) return guest_posix_fstatat_v2;
        if (strcmp(name, "getrandom_v1") == 0) return guest_posix_getrandom_v1;
        if (strcmp(name, "credentials_v1") == 0) return guest_posix_credentials_v1;
        if (strcmp(name, "getrlimit_v1") == 0) return guest_posix_getrlimit_v1;
        if (strcmp(name, "setrlimit_v1") == 0) return guest_posix_setrlimit_v1;
        if (strcmp(name, "setdtablesize_v1") == 0) return guest_posix_setdtablesize_v1;
        if (strcmp(name, "groups_get_v1") == 0) return guest_posix_groups_get_v1;
        if (strcmp(name, "groups_set_v1") == 0) return guest_posix_groups_set_v1;
        if (strcmp(name, "shm_open_v1") == 0) return guest_posix_shm_open_v1;
        if (strcmp(name, "realtime_v1") == 0) return guest_posix_realtime_v1;
        if (strcmp(name, "clock_gettime_v1") == 0) return guest_posix_clock_gettime_v1;
        if (strcmp(name, "select_v1") == 0) return guest_posix_select;
        if (strcmp(name, "pselect_v1") == 0) return guest_posix_pselect;
        if (strcmp(name, POSIX_KERNEL_PATH_ACCESS_V1) == 0)
            return guest_posix_path_access_v1;
        if (strcmp(name, POSIX_KERNEL_PATH_STAT_V1) == 0)
            return guest_posix_path_stat_v1;
        if (strcmp(name, "isatty_v1") == 0) return guest_posix_isatty;
        if (strcmp(name, "tcgetattr_v1") == 0) return guest_posix_tcgetattr;
        if (strcmp(name, "tcsetattr_v1") == 0) return guest_posix_tcsetattr;
        if (strcmp(name, "tcflow_v1") == 0) return guest_posix_tcflow;
        if (strcmp(name, "ioctl_v1") == 0) return guest_posix_ioctl;
        if (strcmp(name, "getcwd") == 0) return guest_posix_kernel_getcwd;
        if (strcmp(name, "chdir") == 0) return guest_posix_chdir;
        if (strcmp(name, "lseek") == 0) return guest_posix_lseek;
        if (strcmp(name, "readlink_v1") == 0) return guest_posix_readlink;
        if (strcmp(name, "symlinkat_v1") == 0) return guest_posix_symlinkat_v1;
        if (strcmp(name, "realpath_v1") == 0) return guest_posix_realpath_v1;
        if (strcmp(name, "linkat_v1") == 0) return guest_posix_linkat_v1;
        if (strcmp(name, "fchdir_v1") == 0) return guest_posix_fchdir;
        if (strcmp(name, "fchmodat_v1") == 0) return guest_posix_fchmodat_v1;
        if (strcmp(name, "fcntl_v1") == 0) return guest_posix_fcntl;
        if (strcmp(name, "fcntl_varargs_v1") == 0)
            return guest_posix_fcntl_varargs;
        if (strcmp(name, "pipe_v1") == 0) return guest_posix_pipe_v1;
        if (strcmp(name, "dlopen_v1") == 0) return guest_posix_dlopen_v1;
        if (strcmp(name, "dlsym_v1") == 0) return guest_posix_dlsym_v1;
        if (strcmp(name, "dlsym_v2") == 0) return guest_posix_dlsym_v2;
        if (strcmp(name, "dlclose_v1") == 0) return guest_posix_dlclose_v1;
        if (strcmp(name, "test_suite_v1") == 0) return guest_posix_test_suite_v1;
        if (strcmp(name, "render_test_v1") == 0) return guest_posix_render_test_v1;
        if (strcmp(name, "host_upload_v1") == 0) return guest_posix_host_upload_v1;
        if (strcmp(name, "host_download_v1") == 0) return guest_posix_host_download_v1;
        if (strcmp(name, "host_clipboard_copy_v1") == 0) return guest_posix_host_clipboard_copy_v1;
        return (void *)0;
    }
    if (strcmp(module, "env") != 0) return (void *)0;
    if (strcmp(name, "open") == 0) return guest_posix_open;
    if (strcmp(name, "shm_open") == 0) return guest_posix_shm_open;
    if (strcmp(name, "shm_unlink") == 0) return guest_posix_shm_unlink;
    if (strcmp(name, "close") == 0) return guest_posix_close;
    if (strcmp(name, "fsync") == 0) return guest_posix_fsync;
    if (strcmp(name, "read") == 0) return guest_posix_read;
    if (strcmp(name, "write") == 0) return guest_posix_write;
    if (strcmp(name, "getcwd") == 0) return guest_posix_getcwd;
    if (strcmp(name, "chdir") == 0) return guest_posix_chdir;
    if (strcmp(name, "lseek") == 0) return guest_posix_lseek;
    if (strcmp(name, "readdir_v1") == 0) return guest_posix_readdir;
    if (strcmp(name, "getpgrp") == 0) return guest_posix_getpgrp;
    if (strcmp(name, "tcgetpgrp") == 0) return guest_posix_tcgetpgrp;
    if (strcmp(name, "isatty") == 0) return guest_posix_isatty;
    if (strcmp(name, "tcflow") == 0) return guest_posix_tcflow;
    if (strcmp(name, "time") == 0) return guest_posix_time;
    if (strcmp(name, "exit") == 0 || strcmp(name, "_exit") == 0 ||
        strcmp(name, "_Exit") == 0)
        return guest_posix_exit;
    if (strcmp(name, "raise") == 0) return guest_posix_raise;
    if (strcmp(name, "kill") == 0) return guest_posix_kill;
    if (strcmp(name, "killpg") == 0) return guest_posix_killpg;
    if (strcmp(name, "sigemptyset") == 0) return guest_posix_sigemptyset;
    if (strcmp(name, "sigfillset") == 0) return guest_posix_sigfillset;
    if (strcmp(name, "sigaddset") == 0) return guest_posix_sigaddset;
    if (strcmp(name, "sigdelset") == 0) return guest_posix_sigdelset;
    if (strcmp(name, "sigismember") == 0) return guest_posix_sigismember;
    if (strcmp(name, "sigprocmask") == 0) return guest_posix_sigprocmask;
    if (strcmp(name, "sigpending") == 0) return guest_posix_sigpending;
    if (strcmp(name, "abort") == 0) return guest_posix_abort;
    if (strcmp(name, "siglongjmp") == 0 || strcmp(name, "longjmp") == 0)
        return guest_posix_void;
    if (strcmp(name, "alarm") == 0) return guest_posix_alarm;
    if (strcmp(name, "sigsetjmp") == 0 ||
        strcmp(name, "setitimer") == 0 || strcmp(name, "sleep") == 0)
        return guest_posix_i32_zero;
    if (strcmp(name, "getrusage") == 0) return guest_posix_getrusage;
    if (strcmp(name, "gettimeofday") == 0) return guest_posix_gettimeofday;
    if (strcmp(name, "umask") == 0) return guest_posix_umask;
    if (strcmp(name, "dup") == 0) return guest_posix_dup;
    if (strcmp(name, "dup2") == 0) return guest_posix_dup2;
    if (strcmp(name, "fcntl") == 0) return guest_posix_fcntl;
    if (strcmp(name, "setpgid") == 0) return guest_posix_setpgid;
    if (strcmp(name, "tcsetpgrp") == 0) return guest_posix_tcsetpgrp;
    if (strcmp(name, "tcgetattr") == 0) return guest_posix_tcgetattr;
    if (strcmp(name, "tcsetattr") == 0) return guest_posix_tcsetattr;
    if (strcmp(name, "ioctl") == 0) return guest_posix_ioctl;
    /* Direct POSIX probes import the libc
     * names directly.  Route them through the same engine-owned readiness
     * implementation as the versioned waste_kernel ABI. */
    if (strcmp(name, "select") == 0) return guest_posix_select;
    if (strcmp(name, "pselect") == 0) return guest_posix_pselect;
    if (strcmp(name, "sigaction") == 0) return guest_posix_sigaction;
    if (strcmp(name, "getpid") == 0) return guest_posix_getpid;
    if (strcmp(name, "getppid") == 0) return guest_posix_getppid;
    if (strcmp(name, "access") == 0 || strcmp(name, "eaccess") == 0)
        return guest_posix_access;
    if (strcmp(name, "faccessat") == 0) return guest_posix_faccessat;
    if (strcmp(name, "stat") == 0) return guest_posix_stat;
    if (strcmp(name, "lstat") == 0) return guest_posix_lstat;
    if (strcmp(name, "fstat") == 0) return guest_posix_fstat;
    if (strcmp(name, "chmod") == 0) return guest_posix_chmod;
    if (strcmp(name, "mkdir") == 0) return guest_posix_mkdir;
    if (strcmp(name, "unlink") == 0) return guest_posix_unlink;
    if (strcmp(name, "rename") == 0) return guest_posix_rename;
    if (strcmp(name, "rmdir") == 0) return guest_posix_rmdir;
    if (strcmp(name, "readlink") == 0) return guest_posix_readlink;
    if (strcmp(name, "lseek") == 0) return guest_posix_lseek;
    if (strcmp(name, "ftruncate") == 0) return guest_posix_ftruncate;
    if (strcmp(name, "mmap") == 0) return guest_posix_mmap;
    if (strcmp(name, "munmap") == 0) return guest_posix_munmap;
    if (strcmp(name, "msync") == 0) return guest_posix_msync;
    if (strcmp(name, "mprotect") == 0) return guest_posix_mprotect;
    if (strcmp(name, "posix_madvise") == 0) return guest_posix_posix_madvise;
    if (strcmp(name, "fork") == 0) return guest_posix_fork;
    if (strcmp(name, "pipe") == 0) return guest_posix_pipe;
    if (strcmp(name, "getgroups") == 0 ||
        strcmp(name, "confstr") == 0 || strcmp(name, "fchmod") == 0 ||
        strcmp(name, "rmdir") == 0)
        return guest_posix_i32_negative;
    if (strcmp(name, "waitpid") == 0) return guest_posix_waitpid;
    if (strcmp(name, "execve") == 0) return guest_posix_execve;
    if (strcmp(name, "getdtablesize") == 0)
        return guest_posix_getdtablesize;
    return (void *)0;
}

static exec_host_control guest_posix_control(const char *module,
                                              const char *name) {
    if (!strcmp(module, "waste_kernel") && !strcmp(name, "sched_yield_v1"))
        return EXEC_HOST_CONTROL_YIELD;
    /* Loader calls can outlive one host callback invocation when a guest
     * constructor or destructor reaches a wait. Keep activation tokens so
     * dlopen/dlclose can resume their engine-owned transactions on reentry. */
    if (!strcmp(module, "waste_kernel") && !strcmp(name, "dlopen_v1"))
        return EXEC_HOST_CONTROL_STATEFUL_CALL;
    if (!strcmp(module, "waste_kernel") && !strcmp(name, "dlclose_v1"))
        return EXEC_HOST_CONTROL_STATEFUL_CALL;
    if (!strcmp(module, "waste_kernel") && !strcmp(name, "call_scalar_v1"))
        return EXEC_HOST_CONTROL_STATEFUL_CALL;
    if (strcmp(module, "waste_kernel") == 0 &&
        (!strcmp(name, "call_depth_remaining_v1") || !strcmp(name, "probe_read32_v1") || !strcmp(name, "memory_budget_v1") || !strcmp(name, "mutation_enter_v1") || !strcmp(name, "mutation_leave_v1") ||
         !strcmp(name, "thread_self_v1") || !strcmp(name, "thread_info_v1") || !strcmp(name, "wake_word_v1") ||
         !strcmp(name, "callback_release_v1") || !strcmp(name, "callback_publish_exit_v1") || !strcmp(name, "callback_claim_exit_v1") || !strcmp(name, "thread_set_finalizer_v1") ||
         !strcmp(name, "thread_set_finalizer_v2") ||
         !strcmp(name, "once_begin_v1") || !strcmp(name, "once_end_v1") || !strcmp(name, "once_owned_v1")))
        return EXEC_HOST_CONTROL_MUTATION_SAFE;
    if (strcmp(module, "env") != 0) return EXEC_HOST_CONTROL_NONE;
    if (strcmp(name, "getpid") == 0) return EXEC_HOST_CONTROL_MUTATION_SAFE;
    if (strcmp(name, "sigsetjmp") == 0)
        return EXEC_HOST_CONTROL_SIGSETJMP;
    if (strcmp(name, "siglongjmp") == 0 || strcmp(name, "longjmp") == 0)
        return EXEC_HOST_CONTROL_SIGLONGJMP;
    if (strcmp(name, "exit") == 0)
        return EXEC_HOST_CONTROL_EXIT;
    return EXEC_HOST_CONTROL_NONE;
}

/* ---- Host resolver wrapping POSIX stubs for the shared linker ---- */

int guest_posix_host_resolver(const char *module, const char *name,
                           void *context, native_host_binding *out) {
    static const wasm_valtype wait_params[] = {
        WASM_VALTYPE_I32, WASM_VALTYPE_I32, WASM_VALTYPE_I32, WASM_VALTYPE_I64};
    static const wasm_valtype wake_params[] = {WASM_VALTYPE_I32, WASM_VALTYPE_I32};
    static const wasm_valtype word_result[] = {WASM_VALTYPE_I32};
    static const exec_scalar_signature wait_signature = {wait_params, word_result, 4, 1};
    static const exec_scalar_signature wake_signature = {wake_params, word_result, 2, 1};
    static const wasm_valtype credential_result[] = {WASM_VALTYPE_I64};
    static const exec_scalar_signature credential_signature = {wake_params, credential_result, 2, 1};
    static const wasm_valtype seek_params[] = {WASM_VALTYPE_I32, WASM_VALTYPE_I64,
                                               WASM_VALTYPE_I32, WASM_VALTYPE_I64};
    static const wasm_valtype io_params[] = {WASM_VALTYPE_I32, WASM_VALTYPE_I32,
        WASM_VALTYPE_I32, WASM_VALTYPE_I32, WASM_VALTYPE_I64, WASM_VALTYPE_I32, WASM_VALTYPE_I32};
    static const exec_scalar_signature io_signature = {io_params, word_result, 7, 1};
    static const wasm_valtype message_params[] = {WASM_VALTYPE_I32, WASM_VALTYPE_I32,
        WASM_VALTYPE_I32, WASM_VALTYPE_I32, WASM_VALTYPE_I64, WASM_VALTYPE_I32};
    static const exec_scalar_signature message_signature = {message_params, word_result, 6, 1};
    static const wasm_valtype mqueue_params[] = {WASM_VALTYPE_I32, WASM_VALTYPE_I32,
        WASM_VALTYPE_I32, WASM_VALTYPE_I32, WASM_VALTYPE_I32, WASM_VALTYPE_I32, WASM_VALTYPE_I32};
    static const exec_scalar_signature mqueue_signature = {mqueue_params, word_result, 7, 1};
    static const wasm_valtype aio_params[] = {WASM_VALTYPE_I32, WASM_VALTYPE_I32,
        WASM_VALTYPE_I32, WASM_VALTYPE_I32, WASM_VALTYPE_I32};
    static const exec_scalar_signature aio_signature = {aio_params, word_result, 5, 1};
    static const wasm_valtype lookup_params[] = {WASM_VALTYPE_I32, WASM_VALTYPE_I32, WASM_VALTYPE_I32, WASM_VALTYPE_I32};
    static const exec_scalar_signature lookup_signature = {lookup_params, word_result, 4, 1};
    static const exec_scalar_signature seek_signature = {seek_params, credential_result, 4, 1};
    static const wasm_valtype allocate_params[] = {WASM_VALTYPE_I32, WASM_VALTYPE_I64, WASM_VALTYPE_I64};
    static const wasm_valtype advise_params[] = {WASM_VALTYPE_I32, WASM_VALTYPE_I64, WASM_VALTYPE_I64, WASM_VALTYPE_I32};
    static const exec_scalar_signature allocate_signature = {allocate_params, word_result, 3, 1};
    static const exec_scalar_signature advise_signature = {advise_params, word_result, 4, 1};
    static const wasm_valtype create_params[] = {WASM_VALTYPE_I32, WASM_VALTYPE_I32, WASM_VALTYPE_I32};
    static const wasm_valtype state_param[] = {WASM_VALTYPE_I32};
    static const wasm_valtype join_params[] = {WASM_VALTYPE_I64, WASM_VALTYPE_I32};
    static const wasm_valtype info_params[] = {WASM_VALTYPE_I64, WASM_VALTYPE_I32, WASM_VALTYPE_I32};
    static const wasm_valtype tid_param[] = {WASM_VALTYPE_I64}, pointer_param[] = {WASM_VALTYPE_I32};
    static const exec_scalar_signature create_signature = {create_params, word_result, 3, 1};
    static const exec_scalar_signature join_signature = {join_params, word_result, 2, 1};
    static const exec_scalar_signature info_signature = {info_params, word_result, 3, 1};
    static const exec_scalar_signature detach_signature = {tid_param, word_result, 1, 1};
    static const exec_scalar_signature self_signature = {NULL, tid_param, 0, 1};
    static const exec_scalar_signature mutation_signature = {NULL, word_result, 0, 1};
    static const exec_scalar_signature state_signature = {state_param, word_result, 1, 1};
    static const exec_scalar_signature testcancel_signature = {NULL, word_result, 0, 1};
    static const exec_scalar_signature exit_signature = {pointer_param, NULL, 1, 0};
    static const exec_scalar_signature callback_dso_signature = {create_params, word_result, 2, 1};
    static const exec_scalar_signature callback_signature = {pointer_param, word_result, 1, 1};
    exec_host_func func = guest_posix_function(module, name);
    if (!func) return 0;
    out->function = func;
    out->host_data = context;
    out->control = guest_posix_control(module, name);
    if (strcmp(module, "waste_kernel") == 0) {
        if (strcmp(name, "io_result_v1") == 0) out->scalar_signature = &io_signature;
        if (strcmp(name, "message_v1") == 0) out->scalar_signature = &message_signature;
        if (strcmp(name, "mqueue_v1") == 0) out->scalar_signature = &mqueue_signature;
        if (strcmp(name, "aio_v1") == 0) out->scalar_signature = &aio_signature;
        if (strcmp(name, "call_depth_remaining_v1") == 0) out->scalar_signature = &mutation_signature;
        if (strcmp(name, "thread_info_v1") == 0) out->scalar_signature = &info_signature;
        if (strcmp(name, "probe_read32_v1") == 0) out->scalar_signature = &wake_signature;
        if (strcmp(name, "memory_budget_v1") == 0) out->scalar_signature = &wake_signature;
        if (!strcmp(name, "callback_retain_v1") || !strcmp(name, "callback_release_v1") || !strcmp(name, "callback_publish_exit_v1") || !strcmp(name, "callback_claim_exit_v1") ||
            !strcmp(name, "thread_set_finalizer_v1") || !strcmp(name, "thread_set_finalizer_v2"))
            out->scalar_signature = &callback_signature;
        if (strcmp(name, "callback_retain_dso_v1") == 0) out->scalar_signature = &callback_dso_signature;
        if (strcmp(name, "callback_retain_exit_v1") == 0) out->scalar_signature = &create_signature;
        if (strcmp(name, "call_scalar_v1") == 0) out->scalar_signature = &wake_signature;
        if (strcmp(name, "thread_create_v1") == 0) out->scalar_signature = &create_signature;
        if (strcmp(name, "spawn_v1") == 0) out->scalar_signature = &create_signature;
        if (strcmp(name, "thread_sigmask_v1") == 0) out->scalar_signature = &create_signature;
        if (strcmp(name, "thread_kill_v1") == 0) out->scalar_signature = &join_signature;
        if (strcmp(name, "thread_cancel_v1") == 0) out->scalar_signature = &detach_signature;
        if (strcmp(name, "thread_cancel_state_v1") == 0) out->scalar_signature = &state_signature;
        if (strcmp(name, "thread_cancel_wait_v1") == 0) out->scalar_signature = &state_signature;
        if (strcmp(name, "thread_testcancel_v1") == 0) out->scalar_signature = &testcancel_signature;
        if (strcmp(name, "thread_sigwait_v1") == 0) out->scalar_signature = &wake_signature;
        if (strcmp(name, "thread_sigwaitinfo_v1") == 0) out->scalar_signature = &create_signature;
        if (strcmp(name, "shm_open_v1") == 0) out->scalar_signature = &create_signature;
        if (strcmp(name, "thread_join_v1") == 0) out->scalar_signature = &join_signature;
        if (strcmp(name, "thread_detach_v1") == 0) out->scalar_signature = &detach_signature;
        if (strcmp(name, "thread_self_v1") == 0) out->scalar_signature = &self_signature;
        if (strcmp(name, "sched_yield_v1") == 0) out->scalar_signature = &mutation_signature;
        if (!strcmp(name, "pread_v1") || !strcmp(name, "pwrite_v1")) out->scalar_signature = &wait_signature;
        if (!strcmp(name, "seek_v1")) out->scalar_signature = &seek_signature;
        if (!strcmp(name, "dlsym_v2")) out->scalar_signature = &lookup_signature;
        if (!strcmp(name, "fcntl64_v1")) out->scalar_signature = &create_signature;
        if (!strcmp(name, "fallocate_v1")) out->scalar_signature = &allocate_signature;
        if (!strcmp(name, "fadvise_v1")) out->scalar_signature = &advise_signature;
        if (!strcmp(name, "mutation_enter_v1") || !strcmp(name, "mutation_leave_v1") ||
            !strcmp(name, "once_begin_v1") || !strcmp(name, "once_end_v1") || !strcmp(name, "once_wait_v1") || !strcmp(name, "once_owned_v1"))
            out->scalar_signature = &mutation_signature;
        if (strcmp(name, "thread_exit_v1") == 0) out->scalar_signature = &exit_signature;
        if (strcmp(name, "wait_word_v1") == 0) out->scalar_signature = &wait_signature;
        if (strcmp(name, "wake_word_v1") == 0) out->scalar_signature = &wake_signature;
        if (strcmp(name, "credentials_v1") == 0) out->scalar_signature = &credential_signature;
        if (!strcmp(name, "getrlimit_v1") || !strcmp(name, "setrlimit_v1")) out->scalar_signature = &wake_signature;
        if (!strcmp(name, "setdtablesize_v1")) out->scalar_signature = &detach_signature;
        if (!strcmp(name, "groups_get_v1") || !strcmp(name, "groups_set_v1")) out->scalar_signature = &wake_signature;
    }
    /* Legacy fixed-width env.fcntl probes use the kernel ABI rather than
     * libc's C varargs entrypoint. */
    out->prefer_over_module = strcmp(module, "env") == 0 &&
        strcmp(name, "fcntl") == 0;
    return 1;
}
