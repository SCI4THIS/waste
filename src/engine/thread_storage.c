#include "store.h"
#include "../vfs/usr/include/waste/abi/thread.h"

#include <stdlib.h>
#include <string.h>

int native_store_get_thread_info(native_store *store, uint64_t tid, native_thread_info *out) {
    native_process_capsule *capsule = store ? native_store_active_capsule(store) : NULL;
    native_thread_execution *current = native_process_capsule_thread(capsule);
    if (!current || !out) return -POSIX_EINVAL;
    native_thread_execution *thread = tid ? native_process_capsule_find_thread(capsule, tid) : current;
    if (!thread || thread->state == NATIVE_PROCESS_EXITED) return -POSIX_ESRCH;
    const native_thread_storage *storage = thread->storage;
    if (!storage || storage->owner_tid != thread->tid)
        return -POSIX_ENOSYS;
    exec_global *stack = capsule->thread_stack_global;
    // Joining the final sibling drops graph enrollment, not the initial
    // thread's owned arena. Its explicit root stack export remains live.
    if (!stack && capsule->thread_count == 1 && capsule->engine)
        (void)exec_find_export_global(capsule->engine, "__stack_pointer", &stack, NULL);
    if (!stack || !stack->mutable_ || stack->value.type != WASM_VALTYPE_I32)
        return -POSIX_ENOSYS;
    uint32_t pointer = thread == current ? (uint32_t)stack->value.i32 : thread->stack_pointer;
    if (pointer < storage->stack_low || pointer > storage->stack_high || (pointer & 15))
        return -POSIX_EINVAL;
    *out = (native_thread_info){.tid = thread->tid,
        .flags = (thread == current ? WASTE_THREAD_INFO_CURRENT : 0) |
                 (thread == &capsule->initial_thread ? WASTE_THREAD_INFO_INITIAL : 0),
        .stack_low = storage->stack_low, .stack_high = storage->stack_high,
        .guard_low = (uint32_t)(storage->first_page * EXEC_PAGE_SIZE),
        .guard_bytes = storage->guard_pages * EXEC_PAGE_SIZE, .stack_pointer = pointer};
    return 0;
}

static native_thread_storage **storage_link(native_process_capsule *capsule,
        const native_thread_storage *storage) {
    native_thread_storage **link = &capsule->thread_storage;
    while (*link && *link != storage) link = &(*link)->next;
    return link;
}

/* Owned arenas cannot be unmapped by guest VM operations. Their mappings may
 * be split by mprotect, but every resulting fragment stays inside the arena.
 * Reaping therefore compacts metadata without allocating during teardown. */
static void release_storage(native_process_capsule *capsule, native_thread_storage *storage) {
    exec_memory *memory = capsule->engine ? capsule->engine->memory : NULL;
    if (capsule->engine && capsule->engine->execution_control)
        capsule->engine->execution_control->fast_stack_bounds_valid = 0;
    uint64_t first = storage->first_page, end = first + storage->page_count;
    if (memory) {
        if (memory->atomic_control && memory->atomic_control->atomic_memory_invalidated)
            memory->atomic_control->atomic_memory_invalidated(
                memory->atomic_control->atomic_context, memory,
                first * EXEC_PAGE_SIZE, storage->page_count * EXEC_PAGE_SIZE);
        if (memory->atomic_control && memory->atomic_control->scalar_result_invalidated)
            memory->atomic_control->scalar_result_invalidated(
                memory->atomic_control->atomic_context, memory,
                first * EXEC_PAGE_SIZE, storage->page_count * EXEC_PAGE_SIZE);
        for (uint64_t page = first; page < end; page++) {
            exec_memory_page_release(memory->page_data[page]);
            memory->page_data[page] = NULL;
            memory->page_protection[page] = 0;
        }
        exec_memory_invalidate_fast_cache(memory);
        uint32_t count = 0;
        for (uint32_t i = 0; i < memory->mapping_count; i++) {
            exec_memory_mapping old = memory->mappings[i];
            if (old.first_page < first || old.first_page >= end)
                memory->mappings[count++] = old;
        }
        memory->mapping_count = count;
    }
    uint32_t count = 0;
    for (uint32_t i = 0; i < capsule->region_count; i++) {
        native_process_region old = capsule->regions[i];
        if (old.kind != NATIVE_PROCESS_REGION_THREAD || old.first_page != first ||
            old.page_count != storage->page_count) capsule->regions[count++] = old;
    }
    capsule->region_count = count;
    *storage_link(capsule, storage) = storage->next;
    free(storage);
}

int native_store_prepare_thread_storage(native_store *store, uint32_t stack_bytes,
        uint32_t guard_bytes, const native_thread_tls_layout *tls, uint32_t tls_count,
        native_thread_storage **out) {
    native_process_capsule *capsule = native_store_active_capsule(store);
    if (!capsule || !capsule->engine || !capsule->engine->memory || !out ||
        (!stack_bytes && (!tls_count || guard_bytes)) ||
        tls_count > NATIVE_THREAD_TLS_MAX || (tls_count && !tls) ||
        capsule->pending_transition != NATIVE_PROCESS_TRANSITION_NONE)
        return -POSIX_EINVAL;
    if (stack_bytes && store->kernel) {
        uint64_t stack_limit, stack_maximum;
        int limit_status = posix_kernel_getrlimit(store->kernel, WASTE_RLIMIT_STACK,
                                                  &stack_limit, &stack_maximum);
        if (limit_status) return limit_status;
        (void)stack_maximum;
        if ((uint64_t)stack_bytes > stack_limit) return -POSIX_EAGAIN;
    }
    exec_memory *memory = capsule->engine->memory;
    native_thread_execution *caller = native_process_capsule_thread(capsule);
    if (!caller || caller->state == NATIVE_PROCESS_EXITED || caller->exit_pending)
        return -POSIX_EINVAL;
    if (memory->is_64 || !memory->process_virtual_memory) return -POSIX_ENOSYS;
    if (memory->pages > EXEC_MEM32_MAX_PAGES ||
        (memory->pages && (!memory->page_data || !memory->page_protection))) return -POSIX_EINVAL;
    uint64_t stack_pages = ((uint64_t)stack_bytes + EXEC_PAGE_SIZE - 1) / EXEC_PAGE_SIZE;
    uint64_t guard_pages = ((uint64_t)guard_bytes + EXEC_PAGE_SIZE - 1) / EXEC_PAGE_SIZE;
    uint64_t tls_bytes = 0;
    for (uint32_t i = 0; i < tls_count; i++) {
        if (!tls[i].size || !tls[i].alignment ||
            (tls[i].alignment & (tls[i].alignment - 1))) return -POSIX_EINVAL;
        tls_bytes += (uint64_t)tls[i].size + tls[i].alignment - 1;
    }
    uint64_t tls_pages = (tls_bytes + EXEC_PAGE_SIZE - 1) / EXEC_PAGE_SIZE;
    uint64_t count = guard_pages + stack_pages + tls_pages;
    uint64_t limit = memory->virtual_max_pages ? memory->virtual_max_pages : EXEC_MEM32_MAX_PAGES;
    if (capsule->virtual_page_limit && capsule->virtual_page_limit < limit)
        limit = capsule->virtual_page_limit;
    /* Keep all wasm32 stack/TLS addresses representable, including the top. */
    if (limit > UINT32_MAX / EXEC_PAGE_SIZE) limit = UINT32_MAX / EXEC_PAGE_SIZE;
    if (count > limit || memory->mapping_count > UINT32_MAX - 2 ||
        capsule->region_count == UINT32_MAX) return -POSIX_ENOMEM;
    if (exec_memory_check_resource_limits(memory, 0, count,
                                          count - guard_pages) != 0)
        return -POSIX_ENOMEM;
    waste_resource_budget *budget = store->execution_control.resources;
    if (budget && (budget->memory_pages > budget->memory_limit ||
            count - guard_pages > budget->memory_limit - budget->memory_pages)) {
        (void)waste_resource_reserve(budget, WASTE_RESOURCE_MEMORY, count - guard_pages);
        return -POSIX_ENOMEM;
    }
    uint64_t first = limit - count;
    for (;;) {
        int available = !native_process_capsule_region_is_reserved(capsule, first, count, NULL);
        uint64_t checked_end = first + count < memory->pages ? first + count : memory->pages;
        for (uint64_t page = first; available && page < checked_end; page++)
            if (memory->page_data[page] || exec_memory_page_is_mapped(memory, page)) available = 0;
        if (available) break;
        if (!first) return -POSIX_ENOMEM;
        first--;
    }
    native_thread_storage *storage = calloc(1, sizeof(*storage) + (size_t)tls_count * sizeof(*storage->tls));
    if (!storage) return -POSIX_ENOMEM;
    storage->first_page = first;
    storage->page_count = count;
    storage->guard_pages = (uint32_t)guard_pages;
    storage->stack_low = (uint32_t)((first + guard_pages) * EXEC_PAGE_SIZE);
    storage->stack_high = (uint32_t)((first + guard_pages + stack_pages) * EXEC_PAGE_SIZE);
    storage->tls_count = tls_count;
    uint64_t at = storage->stack_high;
    for (uint32_t i = 0; i < tls_count; i++) {
        uint64_t alignment = tls[i].alignment;
        at = (at + alignment - 1) & ~(alignment - 1);
        storage->tls[i] = (native_thread_tls_allocation){(uint32_t)at, tls[i].size, tls[i].alignment};
        at += tls[i].size;
    }
    uint64_t pages = first + count > memory->pages ? first + count : memory->pages;
    exec_memory_page **page_data = calloc((size_t)pages, sizeof(*page_data));
    uint8_t *protection = calloc((size_t)pages, sizeof(*protection));
    exec_memory_mapping *mappings = calloc((size_t)memory->mapping_count + 2, sizeof(*mappings));
    native_process_region *regions = calloc((size_t)capsule->region_count + 1, sizeof(*regions));
    if (!page_data || !protection || !mappings || !regions) goto failed;
    if (memory->pages) {
        memcpy(page_data, memory->page_data, (size_t)memory->pages * sizeof(*page_data));
        memcpy(protection, memory->page_protection, (size_t)memory->pages);
    }
    if (capsule->region_count)
        memcpy(regions, capsule->regions, (size_t)capsule->region_count * sizeof(*regions));
    for (uint64_t page = first + guard_pages; page < first + count; page++) {
        page_data[page] = exec_memory_page_allocate(store->execution_control.resources);
        if (!page_data[page]) goto failed;
        protection[page] = EXEC_MEMORY_PROT_READ | EXEC_MEMORY_PROT_WRITE;
    }
    uint32_t insertion = 0;
    while (insertion < memory->mapping_count && memory->mappings[insertion].first_page < first)
        insertion++;
    if (insertion) memcpy(mappings, memory->mappings, (size_t)insertion * sizeof(*mappings));
    uint32_t mapping_count = insertion;
    if (guard_pages) mappings[mapping_count++] = (exec_memory_mapping){first, guard_pages, 0, 0};
    mappings[mapping_count++] = (exec_memory_mapping){first + guard_pages, count - guard_pages,
        EXEC_MEMORY_PROT_READ | EXEC_MEMORY_PROT_WRITE, 0};
    if (memory->mapping_count > insertion)
        memcpy(mappings + mapping_count, memory->mappings + insertion,
            (size_t)(memory->mapping_count - insertion) * sizeof(*mappings));
    mapping_count += memory->mapping_count - insertion;
    regions[capsule->region_count] = (native_process_region){first, count, NATIVE_PROCESS_REGION_THREAD};
    /* Only metadata and new pages were prepared. Existing backing ownership
     * transfers unchanged, so no COW reference or unrelated wait is disturbed. */
    free(memory->page_data);
    free(memory->page_protection);
    free(memory->mappings);
    memory->page_data = page_data;
    memory->page_protection = protection;
    memory->mappings = mappings;
    memory->pages = pages;
    memory->mapping_count = mapping_count;
    memory->mapping_capacity = mapping_count;
    exec_memory_invalidate_fast_cache(memory);
    free(capsule->regions);
    capsule->regions = regions;
    capsule->region_count++;
    capsule->region_capacity = capsule->region_count;
    storage->next = capsule->thread_storage;
    capsule->thread_storage = storage;
    *out = storage;
    return 0;
failed:
    if (page_data)
        for (uint64_t page = first + guard_pages; page < first + count; page++)
            exec_memory_page_release(page_data[page]);
    free(page_data);
    free(protection);
    free(mappings);
    free(regions);
    free(storage);
    return -POSIX_ENOMEM;
}

int native_store_release_thread_storage(native_store *store, native_thread_storage *storage) {
    native_process_capsule *capsule = native_store_active_capsule(store);
    if (!capsule || !storage || !*storage_link(capsule, storage)) return -POSIX_EINVAL;
    if (storage->owner_tid) return -POSIX_EBUSY;
    release_storage(capsule, storage);
    return 0;
}

int native_store_create_thread_with_storage(native_store *store, uint32_t function,
        const wasm_value *args, int count, native_thread_storage *storage,
        const native_thread_tls_binding *tls, uint32_t tls_count, uint64_t *tid_out) {
    native_process_capsule *capsule = native_store_active_capsule(store);
    if (!capsule || !storage || !*storage_link(capsule, storage) || storage->owner_tid ||
        tls_count != storage->tls_count || (tls_count && !tls) || !tid_out)
        return -POSIX_EINVAL;
    for (uint32_t i = 0; i < tls_count; i++) {
        uint32_t matches = 0;
        for (uint32_t j = 0; j < tls_count; j++)
            if (storage->tls[i].base == tls[j].base) matches++;
        if (matches != 1) return -POSIX_EINVAL;
    }
    uint64_t tid = 0;
    int status = native_store_create_thread_with_tls(store, function, args, count,
        storage->stack_high, tls, tls_count, &tid);
    if (status) return status;
    native_thread_execution *thread = native_process_capsule_find_thread(capsule, tid);
    thread->storage = storage;
    storage->owner_tid = tid;
    store->execution_control.fast_stack_bounds_valid = 0;
    *tid_out = tid;
    return 0;
}

void native_thread_storage_reap(native_process_capsule *capsule, native_thread_storage *storage) {
    if (storage) release_storage(capsule, storage);
}

void native_thread_storage_reap_tid(native_process_capsule *capsule, uint64_t tid) {
    native_thread_storage *storage = capsule->thread_storage;
    while (storage) {
        native_thread_storage *next = storage->next;
        if (storage->tls_owner && storage->owner_tid == tid) release_storage(capsule, storage);
        storage = next;
    }
}

void native_thread_storage_forget_module(native_process_capsule *capsule, waste_exec_engine *engine) {
    native_thread_storage *storage = capsule->thread_storage;
    while (storage) {
        native_thread_storage *next = storage->next;
        if (storage->tls_owner == engine) release_storage(capsule, storage);
        storage = next;
    }
}

void native_thread_storage_clear(native_process_capsule *capsule, int unmap) {
    while (capsule->thread_storage) {
        native_thread_storage *storage = capsule->thread_storage;
        if (unmap) release_storage(capsule, storage);
        else { capsule->thread_storage = storage->next; free(storage); }
    }
}

int native_thread_storage_clone(native_process_capsule *destination, const native_process_capsule *source) {
    const native_thread_execution *caller = native_process_capsule_thread((native_process_capsule *)source);
    for (const native_thread_storage *storage = source->thread_storage; storage; storage = storage->next) {
        size_t size = sizeof(*storage) + (size_t)storage->tls_count * sizeof(*storage->tls);
        native_thread_storage *copy = malloc(size);
        if (!copy) return 0;
        memcpy(copy, storage, size);
        copy->next = destination->thread_storage;
        destination->thread_storage = copy;
        if (caller && caller->storage == storage) destination->initial_thread.storage = copy;
        else if (!caller || storage->owner_tid != caller->tid) copy->owner_tid = 0;
    }
    return 1;
}

exec_status native_store_check_stack(void *context, const waste_exec_engine *engine,
        uint32_t value, exec_error *error) {
    native_store *store = context;
    native_process_capsule *capsule = native_store_active_capsule(store);
    native_thread_execution *thread = native_process_capsule_thread(capsule);
    (void)engine;
    if (!thread || !thread->storage) return EXEC_OK;
    if (value >= thread->storage->stack_low && value <= thread->storage->stack_high && !(value & 15)) {
        if (store->execution_control.stack_context == store) {
            store->execution_control.fast_stack_low = thread->storage->stack_low;
            store->execution_control.fast_stack_high = thread->storage->stack_high;
            store->execution_control.fast_stack_bounds_valid = 1;
        }
        return EXEC_OK;
    }
    exec_status status = exec_fail(error, EXEC_ERROR_TRAP, "thread C stack bounds exceeded");
    if (error) {
        error->signal = POSIX_SIGSEGV;
        error->memory_fault = EXEC_MEMORY_FAULT_STACK;
        error->memory_fault_address = value;
        error->memory_fault_length = 0;
        error->memory_fault_access = EXEC_MEMORY_PROT_WRITE;
    }
    return status;
}
