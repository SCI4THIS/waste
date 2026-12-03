#include "store.h"
#include "runtime_internal.h"

#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

typedef struct {
    exec_memory *object;
    exec_memory_page **page_data;
    uint8_t *page_protection;
    exec_memory_mapping *mappings;
    uint64_t pages;
    uint64_t linear_pages;
    uint32_t mapping_count;
    uint64_t max_pages;
    uint64_t virtual_max_pages;
    uint8_t has_max;
    uint8_t is_64;
    uint8_t process_virtual_memory;
    uint8_t is_shared;
} memory_snapshot;

typedef struct {
    exec_table *object;
    exec_table_element *elements;
    uint64_t size;
    uint64_t max_size;
    uint8_t has_max;
    uint8_t is_64;
    wasm_valtype element_type;
    const waste_exec_engine *type_owner;
} table_snapshot;

typedef struct {
    exec_global *object;
    exec_global value;
} global_snapshot;

typedef struct {
    exec_gc_object object;
    wasm_value *values;
} gc_snapshot;

typedef struct {
    exec_memory_page *source;
    exec_memory_page *snapshot;
} checkpoint_page_alias;

typedef struct {
    waste_exec_engine *engine;
    exec_continuation evaluator;
    uint8_t evaluator_valid;
    uint8_t elem_dropped[WAST_MAX_ELEM_SEGS];
    uint8_t data_dropped[WAST_MAX_DATA_SEGS];
    uint32_t elem_count;
    uint32_t data_count;
    uint8_t instantiation_trapped;
    uint32_t next_opaque_ref;
    uint32_t gc_object_count;
    uint32_t gc_object_capacity;
    gc_snapshot *gc_objects;
    uint32_t exception_object_count;
    uint32_t exception_object_capacity;
    exec_exception_object *exception_objects;
    char instantiation_error[256];
} engine_snapshot;

typedef struct {
    native_process_file_mapping *file_mappings;
    uint32_t file_mapping_count;
    native_process_region *regions;
    uint32_t region_count;
    uint64_t virtual_page_limit;
} process_snapshot;

typedef struct {
    memory_snapshot *memories;
    size_t memory_count;
    table_snapshot *tables;
    size_t table_count;
    global_snapshot *globals;
    size_t global_count;
    engine_snapshot *engines;
    size_t engine_count;
    exec_memory *spectest_memory;
    exec_table *spectest_table;
    exec_global *spectest_globals[4];
    checkpoint_page_alias *page_aliases;
    size_t page_alias_count;
    native_store *store;
    posix_shm_namespace *shm_namespace;
    uint32_t process_uids[NATIVE_PROCESS_MAX];
    uint32_t process_gids[NATIVE_PROCESS_MAX];
    process_snapshot processes[NATIVE_PROCESS_MAX];
} checkpoint_impl;

static exec_status checkpoint_error(exec_error *error, const char *message) {
    if (error) {
        error->status = EXEC_ERROR_FORMAT;
        snprintf(error->message, sizeof(error->message), "%s", message);
    }
    return EXEC_ERROR_FORMAT;
}

static exec_status checkpoint_unsupported(exec_error *error, const char *message) {
    if (error) {
        error->status = EXEC_ERROR_UNSUPPORTED;
        snprintf(error->message, sizeof(error->message), "%s", message);
    }
    return EXEC_ERROR_UNSUPPORTED;
}

static exec_status reject_live_process_handlers(const native_store *store,
                                                exec_error *error) {
    if (!store) return checkpoint_error(error, "null store argument");
    for (int i = 0; i < NATIVE_PROCESS_MAX; i++) {
        const native_process *process = &store->processes[i];
        if (process->used && process->capsule.loader_error.status != EXEC_OK)
            return checkpoint_unsupported(error, "checkpointing failed loader initialization is unsupported");
        if (process->used)
            for (uint32_t j = 0; j < process->capsule.loaded_library_count; j++) {
                const native_loaded_library *lib = &process->capsule.loaded_libraries[j];
                if (lib->initializing || lib->staged)
                    return checkpoint_unsupported(error, "checkpointing loader initialization is unsupported");
                if (lib->unloading || lib->unload_abandoned)
                    return checkpoint_unsupported(error, "checkpointing loader teardown is unsupported");
            }
        if (process->used && process->capsule.thread_finalizer_owner)
            return checkpoint_unsupported(error,
                "checkpointing a registered thread finalizer is unsupported");
        if (process->used)
            for (uint32_t j = 0; j < process->capsule.callback_pin_count; j++)
                if (process->capsule.callback_pins[j].id)
                    return checkpoint_unsupported(error,
                        "checkpointing retained callbacks is unsupported");
        if (process->used &&
            process->capsule.handler.kind != NATIVE_PROCESS_HANDLER_NONE)
            return checkpoint_unsupported(
                error,
                "checkpointing a live process handler is unsupported");
        if (process->used)
            for (const native_thread_execution *thread = &process->capsule.initial_thread;
                 thread; thread = thread->next) {
                if (thread->finalizing)
                    return checkpoint_unsupported(error, "checkpointing thread finalization is unsupported");
                if (thread->scalar_calls)
                    return checkpoint_unsupported(error, "checkpointing scalar calls is unsupported");
                if (thread->spawn)
                    return checkpoint_unsupported(error, "checkpointing pending spawn is unsupported");
                if (thread->mutation_depth)
                    return checkpoint_unsupported(error, "checkpointing libc mutation is unsupported");
                if (process->capsule.once_active || thread->once_depth || thread->once_wait_kind)
                    return checkpoint_unsupported(error, "checkpointing once initialization is unsupported");
                if (thread->atomic_state != NATIVE_ATOMIC_IDLE)
                    return checkpoint_unsupported(error,
                        "checkpointing an active atomic wait is unsupported");
            }
        /* Process snapshots retain the selected evaluator and mapping state,
         * not dormant evaluators, per-thread TLS or join/lifecycle records. */
        if (process->used && process->capsule.thread_count > 1)
            return checkpoint_unsupported(error,
                "checkpointing multiple thread contexts is unsupported");
        if (process->used && process->capsule.thread_storage)
            return checkpoint_unsupported(error,
                "checkpointing thread storage is unsupported");
    }
    return EXEC_OK;
}

static int grow_array(void **array, size_t *capacity, size_t count,
                      size_t element_size) {
    if (count <= *capacity) return 1;
    size_t next = *capacity ? *capacity : 8;
    while (next < count) {
        if (next > SIZE_MAX / 2) return 0;
        next *= 2;
    }
    if (element_size && next > SIZE_MAX / element_size) return 0;
    void *grown = realloc(*array, next * element_size);
    if (!grown) return 0;
    *array = grown;
    *capacity = next;
    return 1;
}

static int add_memory(checkpoint_impl *impl, exec_memory *memory) {
    if (!memory) return 1;
    for (size_t i = 0; i < impl->memory_count; i++)
        if (impl->memories[i].object == memory) return 1;
    size_t capacity = impl->memory_count;
    if (!grow_array((void **)&impl->memories, &capacity,
                    impl->memory_count + 1, sizeof(*impl->memories))) return 0;
    memory_snapshot *snapshot = &impl->memories[impl->memory_count++];
    memset(snapshot, 0, sizeof(*snapshot));
    snapshot->object = memory;
    return 1;
}

static int add_table(checkpoint_impl *impl, exec_table *table) {
    if (!table) return 1;
    for (size_t i = 0; i < impl->table_count; i++)
        if (impl->tables[i].object == table) return 1;
    size_t capacity = impl->table_count;
    if (!grow_array((void **)&impl->tables, &capacity,
                    impl->table_count + 1, sizeof(*impl->tables))) return 0;
    table_snapshot *snapshot = &impl->tables[impl->table_count++];
    memset(snapshot, 0, sizeof(*snapshot));
    snapshot->object = table;
    return 1;
}

static int add_global(checkpoint_impl *impl, exec_global *global) {
    if (!global) return 1;
    for (size_t i = 0; i < impl->global_count; i++)
        if (impl->globals[i].object == global) return 1;
    size_t capacity = impl->global_count;
    if (!grow_array((void **)&impl->globals, &capacity,
                    impl->global_count + 1, sizeof(*impl->globals))) return 0;
    global_snapshot *snapshot = &impl->globals[impl->global_count++];
    memset(snapshot, 0, sizeof(*snapshot));
    snapshot->object = global;
    return 1;
}

static int add_engine(checkpoint_impl *impl, waste_exec_engine *engine) {
    if (!engine) return 1;
    for (size_t i = 0; i < impl->engine_count; i++)
        if (impl->engines[i].engine == engine) return 1;
    size_t capacity = impl->engine_count;
    if (!grow_array((void **)&impl->engines, &capacity,
                    impl->engine_count + 1, sizeof(*impl->engines))) return 0;
    engine_snapshot *snapshot = &impl->engines[impl->engine_count++];
    memset(snapshot, 0, sizeof(*snapshot));
    snapshot->engine = engine;
    return 1;
}

static int collect_engine(checkpoint_impl *impl, waste_exec_engine *engine) {
    if (!engine) return 1;
    for (uint32_t i = 0; i < engine->memory_count; i++)
        if (!add_memory(impl, engine->memories[i])) return 0;
    for (uint32_t i = 0; i < engine->table_count; i++)
        if (!add_table(impl, engine->tables[i])) return 0;
    for (uint32_t i = 0; i < engine->global_count; i++)
        if (!add_global(impl, engine->globals[i])) return 0;
    return 1;
}

static void release_memory_snapshot(memory_snapshot *snapshot) {
    if (!snapshot) return;
    if (snapshot->page_data) {
        for (uint64_t i = 0; i < snapshot->pages; i++)
            if (snapshot->page_data[i]) {
                exec_memory_page_release(snapshot->page_data[i]);
            }
    }
    free(snapshot->page_data);
    free(snapshot->page_protection);
    free(snapshot->mappings);
    snapshot->page_data = NULL;
    snapshot->page_protection = NULL;
    snapshot->mappings = NULL;
}

static void free_impl(checkpoint_impl *impl) {
    if (!impl) return;
    posix_shm_namespace_release(impl->shm_namespace);
    for (int i = 0; i < NATIVE_PROCESS_MAX; i++) {
        process_snapshot *snapshot = &impl->processes[i];
        for (uint32_t j = 0; j < snapshot->file_mapping_count; j++)
            posix_kernel_file_release(snapshot->file_mappings[j].file_object);
        free(snapshot->file_mappings);
        free(snapshot->regions);
    }
    for (size_t i = 0; i < impl->memory_count; i++)
        release_memory_snapshot(&impl->memories[i]);
    for (size_t i = 0; i < impl->table_count; i++) free(impl->tables[i].elements);
    for (size_t i = 0; i < impl->engine_count; i++) {
        engine_snapshot *snapshot = &impl->engines[i];
        if (snapshot->evaluator_valid)
            exec_continuation_destroy(&snapshot->evaluator);
        for (uint32_t j = 0; j < snapshot->gc_object_count; j++)
            free(snapshot->gc_objects[j].values);
        free(snapshot->gc_objects);
        free(snapshot->exception_objects);
    }
    free(impl->memories);
    free(impl->tables);
    free(impl->globals);
    free(impl->engines);
    free(impl->page_aliases);
    free(impl);
}

static int copy_process_snapshot(process_snapshot *snapshot,
                                 const native_process *process) {
    const native_process_capsule *capsule;
    if (!snapshot || !process) return 0;
    memset(snapshot, 0, sizeof(*snapshot));
    capsule = &process->capsule;
    snapshot->virtual_page_limit = capsule->virtual_page_limit;
    snapshot->file_mapping_count = capsule->file_mapping_count;
    snapshot->region_count = capsule->region_count;
    if (snapshot->file_mapping_count) {
        if (!capsule->file_mappings) return 0;
        snapshot->file_mappings = malloc(
            (size_t)snapshot->file_mapping_count *
            sizeof(*snapshot->file_mappings));
        if (!snapshot->file_mappings) return 0;
        memcpy(snapshot->file_mappings, capsule->file_mappings,
               (size_t)snapshot->file_mapping_count *
               sizeof(*snapshot->file_mappings));
        for (uint32_t i = 0; i < snapshot->file_mapping_count; i++) {
            if (!snapshot->file_mappings[i].file_object) return 0;
            posix_file_object_retain(snapshot->file_mappings[i].file_object);
        }
    }
    if (snapshot->region_count) {
        if (!capsule->regions) return 0;
        snapshot->regions = malloc((size_t)snapshot->region_count *
                                    sizeof(*snapshot->regions));
        if (!snapshot->regions) return 0;
        memcpy(snapshot->regions, capsule->regions,
               (size_t)snapshot->region_count * sizeof(*snapshot->regions));
    }
    return 1;
}

static void clear_process_file_mappings(native_process_capsule *capsule) {
    if (!capsule) return;
    for (uint32_t i = 0; i < capsule->file_mapping_count; i++)
        posix_kernel_file_release(capsule->file_mappings[i].file_object);
    free(capsule->file_mappings);
    capsule->file_mappings = NULL;
    capsule->file_mapping_count = 0;
    capsule->file_mapping_capacity = 0;
}

static exec_status restore_process_snapshot(const process_snapshot *snapshot,
                                            native_process *process,
                                            exec_error *error) {
    native_process_capsule *capsule;
    if (!snapshot || !process) return checkpoint_error(error,
                                                       "invalid process checkpoint");
    capsule = &process->capsule;
    clear_process_file_mappings(capsule);
    free(capsule->regions);
    capsule->regions = NULL;
    capsule->region_count = 0;
    capsule->region_capacity = 0;
    capsule->virtual_page_limit = snapshot->virtual_page_limit;
    if (snapshot->file_mapping_count) {
        capsule->file_mappings = malloc(
            (size_t)snapshot->file_mapping_count *
            sizeof(*capsule->file_mappings));
        if (!capsule->file_mappings)
            return checkpoint_error(error, "process mapping restore allocation failed");
        memcpy(capsule->file_mappings, snapshot->file_mappings,
               (size_t)snapshot->file_mapping_count *
               sizeof(*capsule->file_mappings));
        capsule->file_mapping_count = snapshot->file_mapping_count;
        capsule->file_mapping_capacity = snapshot->file_mapping_count;
        for (uint32_t i = 0; i < capsule->file_mapping_count; i++)
            posix_file_object_retain(capsule->file_mappings[i].file_object);
    }
    if (snapshot->region_count) {
        capsule->regions = malloc((size_t)snapshot->region_count *
                                  sizeof(*capsule->regions));
        if (!capsule->regions) {
            clear_process_file_mappings(capsule);
            return checkpoint_error(error, "process region restore allocation failed");
        }
        memcpy(capsule->regions, snapshot->regions,
               (size_t)snapshot->region_count * sizeof(*capsule->regions));
        capsule->region_count = snapshot->region_count;
        capsule->region_capacity = snapshot->region_count;
    }
    native_process_sync_memory_access_flags(capsule);
    return EXEC_OK;
}

void native_store_checkpoint_init(native_store_checkpoint *checkpoint) {
    if (checkpoint) checkpoint->impl = NULL;
}

void native_store_checkpoint_destroy(native_store_checkpoint *checkpoint) {
    if (!checkpoint) return;
    free_impl((checkpoint_impl *)checkpoint->impl);
    checkpoint->impl = NULL;
}

static exec_memory_page *copy_checkpoint_page(const exec_memory_page *source) {
    exec_memory_page *copy = exec_memory_page_allocate(source->resources);
    if (!copy) return NULL;
    memcpy(copy->bytes, source->bytes, EXEC_PAGE_SIZE);
    copy->refs = 1;
    copy->shared = source->shared;
    return copy;
}

static int copy_memory(checkpoint_impl *impl, memory_snapshot *snapshot) {
    exec_memory *memory = snapshot->object;
    snapshot->pages = memory->pages;
    snapshot->linear_pages = memory->linear_pages;
    snapshot->mapping_count = memory->mapping_count;
    snapshot->max_pages = memory->max_pages;
    snapshot->virtual_max_pages = memory->virtual_max_pages;
    snapshot->has_max = memory->has_max;
    snapshot->is_64 = memory->is_64;
    snapshot->is_shared = memory->is_shared;
    snapshot->process_virtual_memory = memory->process_virtual_memory;
    if (memory->pages > SIZE_MAX / sizeof(*snapshot->page_data) ||
        memory->pages > SIZE_MAX / sizeof(*snapshot->page_protection))
        return 0;
    if (memory->pages) {
        snapshot->page_data = calloc((size_t)memory->pages,
                                     sizeof(*snapshot->page_data));
        snapshot->page_protection = malloc((size_t)memory->pages);
        if (!snapshot->page_data || !snapshot->page_protection) return 0;
        if (!memory->page_data || !memory->page_protection) return 0;
        memcpy(snapshot->page_protection, memory->page_protection,
               (size_t)memory->pages);
        for (uint64_t i = 0; i < memory->pages; i++) {
            exec_memory_page *source_page = memory->page_data[i];
            if (!source_page) continue;
            for (size_t j = 0; j < impl->page_alias_count; j++)
                if (impl->page_aliases[j].source == source_page) {
                    snapshot->page_data[i] = impl->page_aliases[j].snapshot;
                    exec_memory_page_retain(snapshot->page_data[i]);
                    source_page = NULL;
                    break;
                }
            if (!source_page) continue;
            exec_memory_page *snapshot_page = copy_checkpoint_page(source_page);
            if (!snapshot_page) return 0;
            checkpoint_page_alias *aliases = realloc(
                impl->page_aliases,
                (impl->page_alias_count + 1) * sizeof(*impl->page_aliases));
            if (!aliases) {
                exec_memory_page_release(snapshot_page);
                return 0;
            }
            impl->page_aliases = aliases;
            impl->page_aliases[impl->page_alias_count++] =
                (checkpoint_page_alias){source_page, snapshot_page};
            snapshot->page_data[i] = snapshot_page;
        }
    }
    if (memory->mapping_count) {
        if (!memory->mappings) return 0;
        snapshot->mappings = malloc((size_t)memory->mapping_count *
                                    sizeof(*snapshot->mappings));
        if (!snapshot->mappings) return 0;
        memcpy(snapshot->mappings, memory->mappings,
               (size_t)memory->mapping_count * sizeof(*snapshot->mappings));
    }
    return 1;
}

static int copy_table(table_snapshot *snapshot) {
    exec_table *table = snapshot->object;
    snapshot->size = table->size;
    snapshot->max_size = table->max_size;
    snapshot->has_max = table->has_max;
    snapshot->is_64 = table->is_64;
    snapshot->element_type = table->element_type;
    snapshot->type_owner = table->type_owner;
    if (!table->size) return 1;
    if (table->size > SIZE_MAX / sizeof(*table->elements)) return 0;
    snapshot->elements = malloc((size_t)table->size * sizeof(*table->elements));
    if (!snapshot->elements) return 0;
    if (table->elements)
        memcpy(snapshot->elements, table->elements,
               (size_t)table->size * sizeof(*table->elements));
    else
        memset(snapshot->elements, 0,
               (size_t)table->size * sizeof(*table->elements));
    return 1;
}

static int copy_engine(engine_snapshot *snapshot) {
    waste_exec_engine *engine = snapshot->engine;
    exec_continuation_init(&snapshot->evaluator);
    if (exec_continuation_capture(engine, &snapshot->evaluator, NULL) !=
        EXEC_OK)
        return 0;
    snapshot->evaluator_valid = 1;
    memcpy(snapshot->elem_dropped, engine->elem_dropped,
           sizeof(snapshot->elem_dropped));
    memcpy(snapshot->data_dropped, engine->data_dropped,
           sizeof(snapshot->data_dropped));
    snapshot->elem_count = engine->elem_count;
    snapshot->data_count = engine->data_count;
    snapshot->instantiation_trapped = engine->instantiation_trapped;
    snapshot->next_opaque_ref = engine->next_opaque_ref;
    snapshot->gc_object_count = engine->gc_object_count;
    snapshot->gc_object_capacity = engine->gc_object_capacity;
    snapshot->exception_object_count = engine->exception_object_count;
    snapshot->exception_object_capacity = engine->exception_object_capacity;
    memcpy(snapshot->instantiation_error, engine->instantiation_error,
           sizeof(snapshot->instantiation_error));
    if (snapshot->gc_object_count) {
        snapshot->gc_objects = calloc(snapshot->gc_object_count,
                                      sizeof(*snapshot->gc_objects));
        if (!snapshot->gc_objects) return 0;
        for (uint32_t i = 0; i < snapshot->gc_object_count; i++) {
            snapshot->gc_objects[i].object = engine->gc_objects[i];
            uint32_t length = engine->gc_objects[i].length;
            if (!length) continue;
            snapshot->gc_objects[i].values = malloc((size_t)length * sizeof(wasm_value));
            if (!snapshot->gc_objects[i].values) return 0;
            if (engine->gc_objects[i].values)
                memcpy(snapshot->gc_objects[i].values, engine->gc_objects[i].values,
                       (size_t)length * sizeof(wasm_value));
        }
    }
    if (snapshot->exception_object_count) {
        snapshot->exception_objects = malloc((size_t)snapshot->exception_object_count *
                                              sizeof(*snapshot->exception_objects));
        if (!snapshot->exception_objects) return 0;
        memcpy(snapshot->exception_objects, engine->exception_objects,
               (size_t)snapshot->exception_object_count *
               sizeof(*snapshot->exception_objects));
    }
    return 1;
}

exec_status native_store_checkpoint_capture(native_store *store,
                                            native_store_checkpoint *checkpoint,
                                            exec_error *error) {
    if (!store || !checkpoint) return checkpoint_error(error, "null checkpoint argument");
    exec_status handler_status = reject_live_process_handlers(store, error);
    if (handler_status != EXEC_OK) return handler_status;
    native_store_checkpoint_destroy(checkpoint);
    checkpoint_impl *impl = calloc(1, sizeof(*impl));
    if (!impl) return checkpoint_error(error, "checkpoint allocation failed");
    impl->store = store;
    impl->shm_namespace = posix_shm_namespace_clone(store->shm_namespace);
    if (store->shm_namespace && !impl->shm_namespace) {
        free_impl(impl);
        return checkpoint_error(error, "shared-memory checkpoint allocation failed");
    }
    for (int i = 0; i < NATIVE_PROCESS_MAX; i++) {
        if (!store->processes[i].used || !store->processes[i].kernel) continue;
        impl->process_uids[i] = store->processes[i].kernel->uid;
        impl->process_gids[i] = store->processes[i].kernel->gid;
        if (!copy_process_snapshot(&impl->processes[i],
                                   &store->processes[i]))
            goto alloc_fail;
    }
    if (!add_memory(impl, &store->spectest_memory) ||
        !add_table(impl, &store->spectest_table) ||
        !add_table(impl, &store->spectest_table64) ||
        !add_global(impl, &store->spectest_i32) ||
        !add_global(impl, &store->spectest_i64) ||
        !add_global(impl, &store->spectest_f32) ||
        !add_global(impl, &store->spectest_f64)) {
        free_impl(impl); return checkpoint_error(error, "checkpoint allocation failed");
    }
    for (int p = -1; p < NATIVE_PROCESS_MAX; p++) {
        native_process_capsule *capsule = p < 0 ? NULL : &store->processes[p].capsule;
        if (p >= 0 && !store->processes[p].used) continue;
        native_module_registry *registry = capsule && capsule->namespace ?
            &capsule->namespace->registry : &store->registry;
        for (int i = 0; i < registry->module_count; i++)
            if (!add_engine(impl, registry->modules[i].engine)) goto alloc_fail;
        for (int i = 0; i < registry->orphan_count; i++)
            if (!add_engine(impl, registry->orphan_engines[i])) goto alloc_fail;
        if (!capsule) continue;
        if (capsule->engine && !add_engine(impl, capsule->engine)) goto alloc_fail;
        for (uint32_t i = 0; i < capsule->linked_engine_count; i++)
            if (capsule->linked_engines[i] && !add_engine(impl, capsule->linked_engines[i]))
                goto alloc_fail;
    }
    for (size_t i = 0; i < impl->engine_count; i++)
        if (!collect_engine(impl, impl->engines[i].engine)) goto alloc_fail;
    for (size_t i = 0; i < impl->memory_count; i++)
        if (!copy_memory(impl, &impl->memories[i])) goto alloc_fail;
    for (size_t i = 0; i < impl->table_count; i++)
        if (!copy_table(&impl->tables[i])) goto alloc_fail;
    for (size_t i = 0; i < impl->global_count; i++)
        impl->globals[i].value = *impl->globals[i].object;
    for (size_t i = 0; i < impl->engine_count; i++)
        if (!copy_engine(&impl->engines[i])) goto alloc_fail;
    checkpoint->impl = impl;
    return EXEC_OK;
alloc_fail:
    free_impl(impl);
    return checkpoint_error(error, "checkpoint allocation failed");
}

static exec_status restore_memory(memory_snapshot *snapshot, exec_error *error) {
    exec_memory *memory = snapshot->object;
    exec_memory replacement = {0};
    replacement.resources = memory->resources;
    replacement.atomic_control = memory->atomic_control;
    if (snapshot->pages > SIZE_MAX / sizeof(*replacement.page_data) ||
        snapshot->pages > SIZE_MAX / sizeof(*replacement.page_protection))
        return checkpoint_error(error, "memory checkpoint is too large");
    replacement.pages = snapshot->pages;
    replacement.linear_pages = snapshot->linear_pages;
    replacement.mapping_count = snapshot->mapping_count;
    replacement.mapping_capacity = snapshot->mapping_count;
    if (snapshot->pages) {
        replacement.page_data = calloc((size_t)snapshot->pages,
                                       sizeof(*replacement.page_data));
        replacement.page_protection = malloc((size_t)snapshot->pages);
        if (!replacement.page_data || !replacement.page_protection) {
            exec_memory_release(&replacement);
            return checkpoint_error(error, "memory restore allocation failed");
        }
        if (!snapshot->page_data || !snapshot->page_protection) {
            exec_memory_release(&replacement);
            return checkpoint_error(error, "invalid memory checkpoint");
        }
        memcpy(replacement.page_protection, snapshot->page_protection,
               (size_t)snapshot->pages);
        for (uint64_t i = 0; i < snapshot->pages; i++) {
            replacement.page_data[i] = snapshot->page_data[i];
            if (replacement.page_data[i])
                exec_memory_page_retain(replacement.page_data[i]);
        }
    }
    if (snapshot->mapping_count) {
        if (!snapshot->mappings) {
            exec_memory_release(&replacement);
            return checkpoint_error(error, "invalid memory checkpoint");
        }
        replacement.mappings = malloc((size_t)snapshot->mapping_count *
                                      sizeof(*replacement.mappings));
        if (!replacement.mappings) {
            exec_memory_release(&replacement);
            return checkpoint_error(error, "memory restore allocation failed");
        }
        memcpy(replacement.mappings, snapshot->mappings,
               (size_t)snapshot->mapping_count * sizeof(*replacement.mappings));
    }
    uint64_t next_epoch = memory->fast_cache_epoch + 1u;
    if (!next_epoch) next_epoch = 1u;
    exec_memory_release(memory);
    replacement.max_pages = snapshot->max_pages;
    replacement.virtual_max_pages = snapshot->virtual_max_pages;
    replacement.has_max = snapshot->has_max;
    replacement.is_64 = snapshot->is_64;
    replacement.is_shared = snapshot->is_shared;
    replacement.process_virtual_memory = snapshot->process_virtual_memory;
    replacement.fast_byte_limit = 0;
    replacement.fast_cache_epoch = next_epoch;
    *memory = replacement;
    return EXEC_OK;
}

static exec_status restore_table(table_snapshot *snapshot, exec_error *error) {
    exec_table *table = snapshot->object;
    if (snapshot->size > SIZE_MAX / sizeof(*table->elements))
        return checkpoint_error(error, "table checkpoint is too large");
    size_t bytes = (size_t)snapshot->size * sizeof(*table->elements);
    exec_table_element *elements = bytes ? realloc(table->elements, bytes) : NULL;
    if (bytes && !elements) return checkpoint_error(error, "table restore allocation failed");
    if (bytes) memcpy(elements, snapshot->elements, bytes);
    else free(table->elements);
    table->elements = elements;
    table->size = snapshot->size;
    table->max_size = snapshot->max_size;
    table->has_max = snapshot->has_max;
    table->is_64 = snapshot->is_64;
    table->element_type = snapshot->element_type;
    table->type_owner = snapshot->type_owner;
    return EXEC_OK;
}

exec_status native_store_checkpoint_restore(native_store_checkpoint *checkpoint,
                                            exec_error *error) {
    if (!checkpoint || !checkpoint->impl)
        return checkpoint_error(error, "empty checkpoint");
    checkpoint_impl *impl = checkpoint->impl;
    if (impl->store) {
        exec_status status = reject_live_process_handlers(impl->store, error);
        if (status != EXEC_OK) return status;
    }
    if (impl->store && impl->shm_namespace) {
        posix_shm_namespace *old = impl->store->shm_namespace;
        posix_shm_namespace_retain(impl->shm_namespace);
        for (int i = 0; i < NATIVE_PROCESS_MAX; i++) {
            if (!impl->store->processes[i].used ||
                !impl->store->processes[i].kernel) continue;
            if (posix_kernel_set_shm_namespace(
                    impl->store->processes[i].kernel,
                    impl->shm_namespace) != 0)
                return checkpoint_error(error,
                                        "shared-memory namespace restore failed");
            (void)posix_kernel_set_credentials(
                impl->store->processes[i].kernel,
                impl->process_uids[i], impl->process_gids[i]);
        }
        impl->store->shm_namespace = impl->shm_namespace;
        posix_shm_namespace_release(old);
    }
    if (impl->store) {
        for (int i = 0; i < NATIVE_PROCESS_MAX; i++) {
            if (!impl->store->processes[i].used) continue;
            exec_status process_status = restore_process_snapshot(
                &impl->processes[i], &impl->store->processes[i], error);
            if (process_status != EXEC_OK) return process_status;
        }
    }
    for (size_t i = 0; i < impl->memory_count; i++) {
        exec_status status = restore_memory(&impl->memories[i], error);
        if (status != EXEC_OK) return status;
    }
    for (size_t i = 0; i < impl->table_count; i++) {
        exec_status status = restore_table(&impl->tables[i], error);
        if (status != EXEC_OK) return status;
    }
    for (size_t i = 0; i < impl->global_count; i++)
        *impl->globals[i].object = impl->globals[i].value;
    for (size_t i = 0; i < impl->engine_count; i++) {
        engine_snapshot *snapshot = &impl->engines[i];
        waste_exec_engine *engine = snapshot->engine;
        if (snapshot->evaluator_valid) {
            exec_status evaluator_status = exec_continuation_restore(
                &snapshot->evaluator, error);
            if (evaluator_status != EXEC_OK) return evaluator_status;
        }
        memcpy(engine->elem_dropped, snapshot->elem_dropped, sizeof(engine->elem_dropped));
        memcpy(engine->data_dropped, snapshot->data_dropped, sizeof(engine->data_dropped));
        engine->elem_count = snapshot->elem_count;
        engine->data_count = snapshot->data_count;
        engine->instantiation_trapped = snapshot->instantiation_trapped;
        engine->next_opaque_ref = snapshot->next_opaque_ref;
        memcpy(engine->instantiation_error, snapshot->instantiation_error,
               sizeof(engine->instantiation_error));
        for (uint32_t j = 0; j < engine->gc_object_count; j++) free(engine->gc_objects[j].values);
        free(engine->gc_objects);
        engine->gc_objects = NULL;
        engine->gc_object_count = 0;
        engine->gc_object_capacity = snapshot->gc_object_capacity;
        if (snapshot->gc_object_count) {
            engine->gc_objects = calloc(snapshot->gc_object_count, sizeof(*engine->gc_objects));
            if (!engine->gc_objects) return checkpoint_error(error, "GC restore allocation failed");
            for (uint32_t j = 0; j < snapshot->gc_object_count; j++) {
                engine->gc_objects[j] = snapshot->gc_objects[j].object;
                uint32_t length = engine->gc_objects[j].length;
                if (length) {
                    engine->gc_objects[j].values = malloc((size_t)length * sizeof(wasm_value));
                    if (!engine->gc_objects[j].values)
                        return checkpoint_error(error, "GC restore allocation failed");
                    memcpy(engine->gc_objects[j].values, snapshot->gc_objects[j].values,
                           (size_t)length * sizeof(wasm_value));
                }
            }
            engine->gc_object_count = snapshot->gc_object_count;
        }
        free(engine->exception_objects);
        engine->exception_objects = NULL;
        engine->exception_object_count = 0;
        engine->exception_object_capacity = snapshot->exception_object_capacity;
        if (snapshot->exception_object_count) {
            engine->exception_objects = malloc((size_t)snapshot->exception_object_count *
                                                sizeof(*engine->exception_objects));
            if (!engine->exception_objects)
                return checkpoint_error(error, "exception restore allocation failed");
            memcpy(engine->exception_objects, snapshot->exception_objects,
                   (size_t)snapshot->exception_object_count *
                   sizeof(*engine->exception_objects));
            engine->exception_object_count = snapshot->exception_object_count;
        }
    }
    return EXEC_OK;
}
