#include "store.h"
#include "wasm/reader.h"
#include "runtime_internal.h"
#include "wasm/encode.h"
#include "wast/runner.h"
#include "source.h"
#include "wasm/decode.h"
#include "instantiate.h"
#include "op/validate.h"
#include "../config.h"
#include "lib/include/kernel.h"
#include "../vfs/usr/include/waste/abi/scalar-call.h"

#include <stdlib.h>
#include <string.h>
#include <stdio.h>

static void native_store_clear_library_references(native_store *, waste_exec_engine *);
static int native_store_resume_interrupted_close(native_store *, const char *, exec_error *);
static void native_store_wake_library_waiters(native_process_capsule *, const char *);
static int native_store_library_index_by_path(native_process_capsule *, const char *);
static int native_store_library_dependency_path(native_store *, const char *,
        const wasm_import *, char *, size_t);
static int native_read_dylink(const uint8_t *, size_t, native_dylink_info *);

typedef struct {
    uint32_t providers;
    uint32_t new_refs;
    uint8_t pic;
} native_executable_link;

static exec_status native_store_link_executable(native_store *, const uint8_t *,
        size_t, const char *, const char *, waste_exec_engine **, uint32_t *, exec_error *);

typedef struct native_link_memory {
    exec_memory *target, saved;
    struct native_link_memory *next;
} native_link_memory;

typedef struct native_link_table {
    exec_table *target, saved;
    struct native_link_table *next;
} native_link_table;

typedef struct native_link_shared_page {
    exec_memory_page *target;
    struct native_link_shared_page *next;
    uint8_t dirty, bytes[EXEC_PAGE_SIZE];
} native_link_shared_page;

/* Used only in synchronous preparation, before entering guest code. Keep
 * extern object addresses fixed because already linked instances borrow them. */
typedef struct {
    native_link_memory *memories;
    native_link_table *tables;
    native_link_shared_page *shared_pages;
} native_link_journal;

static void *native_link_copy(const void *source, uint64_t count, size_t unit) {
    if (!count || !source || count > SIZE_MAX / unit) return NULL;
    size_t size = (size_t)count * unit;
    void *copy = malloc(size);
    if (copy) memcpy(copy, source, size);
    return copy;
}

static exec_status native_link_save_memory(native_link_journal *journal,
        exec_memory *memory, exec_error *error) {
    for (native_link_memory *entry = journal->memories; entry; entry = entry->next)
        if (entry->target == memory) return EXEC_OK;
    native_link_memory *entry = malloc(sizeof(*entry));
    if (entry) {
        entry->target = memory;
        entry->saved = *memory;
        entry->saved.page_data = native_link_copy(memory->page_data, memory->pages,
                                                sizeof(*memory->page_data));
        entry->saved.page_protection = native_link_copy(memory->page_protection, memory->pages,
                                                      sizeof(*memory->page_protection));
        entry->saved.mappings = native_link_copy(memory->mappings, memory->mapping_count,
                                               sizeof(*memory->mappings));
        entry->saved.mapping_capacity = memory->mapping_count;
        if ((!memory->pages || (entry->saved.page_data && entry->saved.page_protection)) &&
            (!memory->mapping_count || entry->saved.mappings)) {
            uint64_t i = 0;
            for (; i < memory->pages; i++) {
                exec_memory_page *page = entry->saved.page_data[i];
                if (page && page->refs == UINT32_MAX) break;
                exec_memory_page_retain(page);
            }
            if (i == memory->pages) {
                entry->next = journal->memories;
                journal->memories = entry;
                return EXEC_OK;
            }
            while (i) exec_memory_page_release(entry->saved.page_data[--i]);
        }
        free(entry->saved.page_data);
        free(entry->saved.page_protection);
        free(entry->saved.mappings);
        free(entry);
    }
    return exec_fail(error, EXEC_ERROR_RESOURCE, "cannot record library memory rollback");
}

static exec_status native_link_before_data(void *context, exec_memory *memory,
        uint64_t offset, size_t length, exec_error *error) {
    native_link_journal *journal = context;
    exec_status status = native_link_save_memory(journal, memory, error);
    if (status != EXEC_OK) return status;
    /* Private pages use copy on write. Shared backing preserves its identity
     * across writes, so keep its original bytes and dirty flag separately. */
    uint64_t first = offset / EXEC_PAGE_SIZE;
    uint64_t last = (offset + length - 1) / EXEC_PAGE_SIZE;
    for (uint64_t i = first; i <= last; i++) {
        exec_memory_page *page = memory->page_data[i];
        if (!page || !page->shared) continue;
        native_link_shared_page *entry = journal->shared_pages;
        while (entry && entry->target != page) entry = entry->next;
        if (entry) continue;
        entry = malloc(sizeof(*entry));
        if (!entry)
            return exec_fail(error, EXEC_ERROR_RESOURCE, "cannot record shared library data rollback");
        entry->target = page;
        entry->dirty = page->dirty;
        memcpy(entry->bytes, page->bytes, EXEC_PAGE_SIZE);
        entry->next = journal->shared_pages;
        journal->shared_pages = entry;
    }
    return EXEC_OK;
}

static exec_status native_link_save_table(void *context, exec_table *table, exec_error *error) {
    native_link_journal *journal = context;
    for (native_link_table *entry = journal->tables; entry; entry = entry->next)
        if (entry->target == table) return EXEC_OK;
    native_link_table *entry = malloc(sizeof(*entry));
    if (entry) {
        entry->target = table;
        entry->saved = *table;
        entry->saved.elements = native_link_copy(table->elements, table->size, sizeof(*table->elements));
        if (!table->size || entry->saved.elements) {
            entry->next = journal->tables;
            journal->tables = entry;
            return EXEC_OK;
        }
        free(entry);
    }
    return exec_fail(error, EXEC_ERROR_RESOURCE, "cannot record library table rollback");
}

static void native_link_finish(native_link_journal *journal, int rollback) {
    while (journal->shared_pages) {
        native_link_shared_page *entry = journal->shared_pages;
        journal->shared_pages = entry->next;
        if (rollback) {
            memcpy(entry->target->bytes, entry->bytes, EXEC_PAGE_SIZE);
            entry->target->dirty = entry->dirty;
        }
        free(entry);
    }
    while (journal->memories) {
        native_link_memory *entry = journal->memories;
        journal->memories = entry->next;
        exec_memory discarded = entry->saved;
        if (rollback) {
            uint64_t prev_epoch = entry->target->fast_cache_epoch;
            discarded = *entry->target;
            *entry->target = entry->saved;
            uint64_t next_epoch = prev_epoch + 1u;
            if (next_epoch <= entry->saved.fast_cache_epoch)
                next_epoch = entry->saved.fast_cache_epoch + 1u;
            if (!next_epoch) next_epoch = 1u;
            entry->target->fast_byte_limit = 0;
            entry->target->fast_cache_epoch = next_epoch;
        }
        /* No address was unmapped from the live process. Releasing scratch
         * vectors must not notify waiters or invalidate scalar results. */
        discarded.atomic_control = NULL;
        exec_memory_release(&discarded);
        free(entry);
    }
    while (journal->tables) {
        native_link_table *entry = journal->tables;
        journal->tables = entry->next;
        exec_table_element *discarded = entry->saved.elements;
        if (rollback) {
            discarded = entry->target->elements;
            *entry->target = entry->saved;
        }
        free(discarded);
        free(entry);
    }
}

typedef struct native_pic_import {
    struct native_pic_import *next;
    native_linked_func *binding;
    native_host_binding fallback;
    uint32_t function;
    uint8_t weak;
} native_pic_import;

typedef struct {
    char path[NATIVE_EXEC_PATH_MAX];
    uint8_t *bytes;
    size_t size;
    uint8_t dependencies[NATIVE_LOADED_LIBRARY_MAX], dependency_count, loaded;
    uint32_t named_dependencies;
    uint32_t table_size, table_alignment;
    uint64_t table_minimum;
    uint32_t handle;
    native_pic_import *pic_imports;
    uint8_t has_got;
} native_library_group_source;

typedef struct {
    native_library_group_source source;
    native_executable_link link;
    const uint8_t *bytes;
    size_t size;
    const char *entry;
    waste_exec_engine *engine;
    uint32_t entry_func;
    uint32_t handles[NATIVE_LOADED_LIBRARY_MAX];
} native_executable_startup;

_Static_assert(NATIVE_LOADED_LIBRARY_MAX <= 32,
               "library graph masks must cover every stable slot");

struct native_library_group_plan {
    native_process_capsule *capsule; /* borrowed while its transactions live */
    native_executable_startup *startup; /* borrowed only during synchronous exec */
    uint32_t references, count, new_count;
    uint8_t order[NATIVE_LOADED_LIBRARY_MAX], order_count, hook_cursor, hook_phase;
    native_library_group_source sources[NATIVE_LOADED_LIBRARY_MAX];
};

static int native_store_library_plan_index(const native_library_group_plan *plan, const char *path) {
    if (plan)
        for (uint32_t i = 0; i < plan->count; i++)
            if (!strcmp(plan->sources[i].path, path)) return (int)i;
    return -1;
}

static int native_store_library_bindable(native_store *store, const native_loaded_library *lib) {
    if (!lib || !lib->engine || lib->failed) return 0;
    if (!lib->staged) return 1;
    native_library_group_plan *plan = store->library_group_plan;
    int source = native_store_library_plan_index(plan, lib->path);
    return source >= 0 && !plan->sources[source].loaded;
}

static int native_store_library_plan_retain(native_library_group_plan *plan) {
    if (!plan || plan->references == UINT32_MAX) return 0;
    plan->references++;
    return 1;
}

static void native_store_release_pic_imports(native_library_group_source *source) {
    while (source->pic_imports) {
        native_pic_import *pending = source->pic_imports;
        source->pic_imports = pending->next;
        free(pending);
    }
}

static void native_store_library_plan_release(native_library_group_plan *plan) {
    if (!plan || --plan->references) return;
    for (uint32_t i = 0; i < plan->count; i++) {
        native_store_wake_library_waiters(plan->capsule, plan->sources[i].path);
        free(plan->sources[i].bytes);
        native_store_release_pic_imports(&plan->sources[i]);
    }
    free(plan);
}

uint64_t native_store_library_wait_owner(native_store *store, uint64_t tid, const char *path) {
    native_process_capsule *capsule = store ? native_store_active_capsule(store) : NULL;
    if (!capsule || !path || capsule->loader_error.status != EXEC_OK) return 0;
    for (uint32_t i = 0; i < NATIVE_LOADED_LIBRARY_MAX; i++) {
        const native_library_load_transaction *transaction = &store->library_load_transactions[i];
        if (!transaction->active || transaction->capsule != capsule || transaction->tid == tid) continue;
        if (!strcmp(transaction->path, path)) return transaction->tid;
        int index = native_store_library_plan_index(transaction->plan, path);
        if (index >= 0 && !transaction->plan->sources[index].loaded) return transaction->tid;
    }
    int index = native_store_library_index_by_path(capsule, path);
    if (index < 0) return 0;
    const native_loaded_library *lib = &capsule->loaded_libraries[index];
    uint64_t owner = lib->unloading ? lib->unloader_tid : lib->initializing ? lib->initializer_tid : 0;
    return owner == tid ? 0 : owner;
}

static int native_store_library_blocked(native_store *store, uint64_t tid, const char *path) {
    if (!native_store_library_wait_owner(store, tid, path)) return 0;
    snprintf(store->library_load_activation.blocked_path,
             sizeof(store->library_load_activation.blocked_path), "%s", path);
    return 1;
}

static void native_registry_destroy(native_module_registry *registry) {
    for (int i = registry->module_count; i > 0; i--)
        exec_free(registry->modules[i - 1].engine);
    for (int i = registry->orphan_count; i > 0; i--)
        exec_free(registry->orphan_engines[i - 1]);
    native_call_block *block = registry->call_blocks;
    while (block) {
        native_call_block *next = block->next;
        free(block->calls);
        free(block->got_globals);
        free(block);
        block = next;
    }
    free(registry->modules);
    free(registry->orphan_engines);
    memset(registry, 0, sizeof(*registry));
}

void native_process_namespace_release(native_process_namespace *namespace) {
    if (!namespace || --namespace->references) return;
    native_registry_destroy(&namespace->registry);
    exec_free(namespace->source_root);
    native_process_namespace_release(namespace->parent);
    free(namespace);
}

void native_exec_preparation_destroy(native_exec_preparation *preparation) {
    if (!preparation) return;
    native_process_capsule_destroy(&preparation->capsule);
    posix_kernel_destroy(preparation->kernel);
    free(preparation);
}

native_process_namespace *native_store_clone_namespace(const native_process_capsule *source) {
    native_process_namespace *parent = source->namespace;
    if (!parent || parent->references == UINT32_MAX) return NULL;
    native_process_namespace *namespace = calloc(1, sizeof(*namespace));
    if (!namespace) return NULL;
    namespace->references = 1;
    namespace->parent = parent;
    parent->references++;
    const native_module_registry *from = &parent->registry;
    native_module_registry *to = &namespace->registry;
    if (from->module_count) {
        to->modules = calloc((size_t)from->module_count, sizeof(*to->modules));
        if (!to->modules) goto failed;
        to->module_capacity = from->module_count;
        for (int i = 0; i < from->module_count; i++) {
            if (!exec_retain(from->modules[i].engine)) goto failed;
            to->modules[to->module_count] = from->modules[i];
            to->modules[to->module_count++].owner_pid = 0;
        }
    }
    if (from->orphan_count) {
        to->orphan_engines = calloc((size_t)from->orphan_count, sizeof(*to->orphan_engines));
        if (!to->orphan_engines) goto failed;
        to->orphan_capacity = from->orphan_count;
        for (int i = 0; i < from->orphan_count; i++) {
            if (!exec_retain(from->orphan_engines[i])) goto failed;
            to->orphan_engines[to->orphan_count++] = from->orphan_engines[i];
        }
    }
    waste_exec_engine *root = source->engine_source ? source->engine_source : source->engine;
    if (root && !exec_retain(root)) goto failed;
    namespace->source_root = root;
    return namespace;
failed:
    native_process_namespace_release(namespace);
    return NULL;
}

/* The selected registry owns this resource provider; executable/DSO imports
 * borrow its memory, table and stack global. Fork clones it with the ordinary
 * provider graph, without a guest-code or platform-specific bootstrap. */
waste_exec_engine *native_store_create_resources(uint32_t pages, uint32_t table_entries,
    waste_resource_budget *budget, exec_error *error) {
    waste_exec_engine *engine = calloc(1, sizeof(*engine));
    if (!engine) {
        exec_fail(error, EXEC_ERROR_RESOURCE, "cannot allocate initial process resources");
        return NULL;
    }
    engine->static_ref_count = malloc(sizeof(*engine->static_ref_count));
    if (engine->static_ref_count) *engine->static_ref_count = 1;
    engine->exports = calloc(4, sizeof(*engine->exports));
    if (!engine->static_ref_count || !engine->exports) goto failed;
    engine->memory_count = 1;
    engine->memory = engine->memories[0] = &engine->owned_memories[0];
    engine->owns_memories[0] = 1;
    if (wasm_instance_allocate_memory(engine->memory,
            pages, EXEC_MEM32_MAX_PAGES, 0, error) != EXEC_OK)
        goto failed;
    engine->memory->resources = budget;
    engine->table_count = 1;
    engine->tables[0] = &engine->owned_tables[0];
    if (wasm_instance_allocate_table(engine->tables[0], engine, WASM_VALTYPE_FUNCREF,
            table_entries, UINT32_MAX, 0, error) != EXEC_OK)
        goto failed;
    engine->global_count = 1;
    engine->globals[0] = &engine->owned_globals[0];
    wasm_value stack = {.type = WASM_VALTYPE_I32,
        .i32 = (int32_t)(pages * EXEC_PAGE_SIZE)};
    wasm_instance_initialize_global(engine->globals[0], engine,
                                    WASM_VALTYPE_I32, 1, &stack);
    const char *names[] = {"memory", "__indirect_function_table", "table", "__stack_pointer"};
    const uint8_t kinds[] = {2, 1, 1, 3};
    engine->export_count = 4;
    for (unsigned i = 0; i < 4; i++) {
        snprintf(engine->exports[i].name, sizeof(engine->exports[i].name), "%s", names[i]);
        engine->exports[i].kind = kinds[i];
    }
    return engine;
failed:
    exec_free(engine);
    if (!error->message[0]) exec_fail(error, EXEC_ERROR_RESOURCE, "cannot allocate process resources");
    return NULL;
}

void native_exec_request_init(native_exec_request *request) {
    if (request) memset(request, 0, sizeof(*request));
}

void native_exec_request_destroy(native_exec_request *request) {
    if (!request) return;
    for (uint32_t i = 0; i < request->argc; i++) free(request->argv[i]);
    for (uint32_t i = 0; i < request->envc; i++) free(request->envp[i]);
    free(request->handler_bytes);
    native_exec_preparation_destroy(request->preparation);
    memset(request, 0, sizeof(*request));
}

/* Also validate requests from initial launch and interpreter expansion. Guest
 * copies are bounded earlier, before allocating or yielding an exec request. */
int native_exec_request_check_limits(const native_exec_request *request) {
    size_t remaining = PROCESS_EXEC_MAX_BYTES;
    if (!request) return POSIX_EFAULT;
    if (request->argc > PROCESS_EXEC_MAX_ARGS ||
        request->envc > PROCESS_EXEC_MAX_ENV) return POSIX_E2BIG;
    for (unsigned vector = 0; vector < 2; vector++) {
        uint32_t count = vector ? request->envc : request->argc;
        char *const *items = vector ? request->envp : request->argv;
        for (uint32_t i = 0; i < count; i++) {
            size_t length = 0;
            if (!items[i]) return POSIX_EFAULT;
            while (length < remaining && items[i][length]) length++;
            if (length == remaining) return POSIX_E2BIG;
            remaining -= length + 1;
        }
    }
    return 0;
}

int native_exec_request_take_handler(native_exec_request *request,
                                     native_exec_handler_kind kind,
                                     uint8_t **bytes_out, size_t *size_out) {
    if (!request || !bytes_out || !size_out || request->handler_kind != kind ||
        request->handler_size == 0 ||
        request->handler_size > NATIVE_EXEC_BYTES_MAX)
        return -POSIX_EINVAL;
    *bytes_out = request->handler_bytes;
    *size_out = request->handler_size;
    request->handler_bytes = NULL;
    request->handler_size = 0;
    request->handler_kind = NATIVE_EXEC_HANDLER_NONE;
    return 0;
}

int native_store_commit_process_handler_with_context(
        native_store *store, native_exec_request *request,
        native_process_handler_kind kind, void *context,
        native_process_handler_context_destroy destroy_context) {
    native_process_capsule *capsule = native_store_active_capsule(store);
    native_process_image *old_image;
    uint8_t *source = NULL;
    size_t source_size = 0;
    if (!store || !capsule || !request || !request->active ||
        capsule->pending_transition != NATIVE_PROCESS_TRANSITION_EXEC ||
        kind != NATIVE_PROCESS_HANDLER_WAST ||
        request->handler_kind != NATIVE_EXEC_HANDLER_WAST ||
        !request->handler_bytes || request->handler_size == 0 ||
        request->handler_size > NATIVE_EXEC_BYTES_MAX ||
        capsule->handler.kind != NATIVE_PROCESS_HANDLER_NONE ||
        native_process_capsule_thread(capsule)->pending_result_valid)
        return -POSIX_EINVAL;
    int ready = native_store_exec_preparation_ready(store, request->preparation);
    if (ready) return ready;
    if (native_exec_request_take_handler(
            request, NATIVE_EXEC_HANDLER_WAST, &source, &source_size) != 0)
        return -POSIX_EINVAL;
    native_process_capsule *target = request->preparation ? &request->preparation->capsule : capsule;
    if (native_process_capsule_install_handler(
            target, kind, source, source_size, context, destroy_context) != 0) {
        free(source);
        return -POSIX_EBUSY;
    }
    target->handler.verbose = request->handler_verbose;
    native_exec_preparation *prepared = request->preparation;
    request->preparation = NULL;
    native_store_commit_exec_preparation(store, prepared);
    capsule = native_store_active_capsule(store);
    posix_kernel_close_on_exec(store->kernel);
    posix_kernel_signal_exec(store->kernel);
    old_image = capsule->image;
    native_process_image_release(old_image);
    capsule->image = NULL;
    capsule->is_application = 0;
    capsule->initial_thread.wait_reason = EXEC_YIELD_NONE;
    capsule->engine = NULL;
    capsule->initial_thread.root_func_idx = 0;
    capsule->initial_thread.root_arg_count = 0;
    memset(capsule->initial_thread.root_args, 0, sizeof(capsule->initial_thread.root_args));
    capsule->generation++;
    capsule->initial_thread.state = NATIVE_PROCESS_RUNNABLE;
    capsule->pending_transition = NATIVE_PROCESS_TRANSITION_NONE;
    return 0;
}

int native_store_commit_process_handler(native_store *store,
                                        native_exec_request *request,
                                        native_process_handler_kind kind) {
    return native_store_commit_process_handler_with_context(
        store, request, kind, NULL, NULL);
}

void native_process_image_init(native_process_image *image) {
    if (image) memset(image, 0, sizeof(*image));
}

static void native_process_image_dispose_startup(native_process_image *image) {
    if (!image) return;
    for (uint32_t i = 0; i < image->argc; i++) free(image->argv[i]);
    for (uint32_t i = 0; i < image->envc; i++) free(image->envp[i]);
    image->argc = 0;
    image->envc = 0;
}

static char *native_process_image_strdup(const char *value) {
    size_t length;
    char *copy;
    if (!value) return NULL;
    length = strlen(value) + 1;
    copy = (char *)malloc(length);
    if (copy) memcpy(copy, value, length);
    return copy;
}

static exec_status native_store_u32(exec_memory *memory, uint32_t offset,
                                    uint32_t value, exec_error *error) {
    uint8_t bytes[4] = {
        (uint8_t)value, (uint8_t)(value >> 8),
        (uint8_t)(value >> 16), (uint8_t)(value >> 24)
    };
    return exec_memory_write(memory, offset, bytes, sizeof(bytes), error);
}

static exec_status native_store_bytes(exec_memory *memory, uint32_t offset,
                                      const void *bytes, size_t length,
                                      exec_error *error) {
    return exec_memory_write(memory, offset, bytes, length, error);
}

static char *native_store_strdup(const char *value) {
    size_t length;
    char *copy;
    if (!value) return NULL;
    length = strlen(value) + 1u;
    copy = (char *)malloc(length);
    if (copy) memcpy(copy, value, length);
    return copy;
}

static int native_path_has_suffix(const char *path, const char *suffix) {
    size_t path_length;
    size_t suffix_length;
    if (!path || !suffix) return 0;
    path_length = strlen(path);
    suffix_length = strlen(suffix);
    return path_length >= suffix_length &&
           strcmp(path + path_length - suffix_length, suffix) == 0;
}

/* Materialize the optional __waste_startup(i32) block at the top of the
 * process image's visible linear memory. The process capsule records the
 * occupied top pages as a startup region, leaving the lower module region
 * available for the future brk/stack layout without host pointers. */
exec_status native_process_image_startup_block(
        native_process_image *image, const native_exec_request *request,
        native_store *store, exec_error *error) {
    uint32_t hook;
    uint32_t type_index;
    exec_memory *memory = image->engine ? image->engine->memory : NULL;
    size_t vector_bytes, string_bytes, total;
    uint32_t base, argv_ptr, envp_ptr, cursor;
    exec_func_type *type;
    wasm_value argument;
    int result_count = 0;
    exec_error hook_error;
    int has_hook = exec_find_export(image->engine, "__waste_startup", &hook,
                                    error) == EXEC_OK;
    /* A freestanding () -> () entry may have no linear memory. Retain its
     * host-owned argv/env metadata, but materialize no inaccessible ABI block. */
    if (!memory && !has_hook) return EXEC_OK;
    if (!memory || memory->pages == 0)
        return exec_fail(error, EXEC_ERROR_FORMAT,
                         "startup hook requires linear memory");
    if (has_hook && (exec_get_func_type_index(image->engine, hook, &type_index, error) != EXEC_OK ||
        type_index >= image->engine->type_count))
        return EXEC_ERROR_FORMAT;
    if (has_hook) {
        type = &image->engine->types[type_index];
        if (type->param_count != 1 || type->params[0] != WASM_VALTYPE_I32 ||
            type->result_count != 0)
            return exec_fail(error, EXEC_ERROR_FORMAT,
                             "__waste_startup must have type (i32) -> ()");
    }
    vector_bytes = ((size_t)request->argc + 1u +
                    (size_t)request->envc + 1u) * sizeof(uint32_t);
    string_bytes = strlen(image->cwd) + 1u;
    for (uint32_t i = 0; i < request->argc; i++) string_bytes += strlen(request->argv[i]) + 1u;
    for (uint32_t i = 0; i < request->envc; i++) string_bytes += strlen(request->envp[i]) + 1u;
    total = 44u + vector_bytes + string_bytes;
    if (total > memory->linear_pages * (size_t)EXEC_PAGE_SIZE ||
        total > UINT32_MAX)
        return exec_fail(error, EXEC_ERROR_TRAP, "startup block exceeds memory");
    base = (uint32_t)(memory->linear_pages * (size_t)EXEC_PAGE_SIZE - total);
    argv_ptr = base + 44u;
    envp_ptr = argv_ptr + (request->argc + 1u) * 4u;
    cursor = envp_ptr + (request->envc + 1u) * 4u;
    if (native_store_u32(memory, base + 0, request->argc, error) != EXEC_OK ||
        native_store_u32(memory, base + 4, argv_ptr, error) != EXEC_OK ||
        native_store_u32(memory, base + 8, request->envc, error) != EXEC_OK ||
        native_store_u32(memory, base + 12, envp_ptr, error) != EXEC_OK ||
        native_store_u32(memory, base + 16, (uint32_t)image->pid, error) != EXEC_OK)
        return error->status;
    for (uint32_t i = 0; i < request->argc; i++) {
        if (native_store_u32(memory, argv_ptr + i * 4u, cursor, error) != EXEC_OK)
            return error->status;
        size_t length = strlen(request->argv[i]) + 1u;
        if (native_store_bytes(memory, cursor, request->argv[i], length,
                               error) != EXEC_OK)
            return error->status;
        cursor += (uint32_t)length;
    }
    if (native_store_u32(memory, argv_ptr + request->argc * 4u, 0, error) != EXEC_OK)
        return error->status;
    for (uint32_t i = 0; i < request->envc; i++) {
        if (native_store_u32(memory, envp_ptr + i * 4u, cursor, error) != EXEC_OK)
            return error->status;
        size_t length = strlen(request->envp[i]) + 1u;
        if (native_store_bytes(memory, cursor, request->envp[i], length,
                               error) != EXEC_OK)
            return error->status;
        cursor += (uint32_t)length;
    }
    if (native_store_u32(memory, envp_ptr + request->envc * 4u, 0, error) != EXEC_OK ||
        native_store_u32(memory, base + 20, cursor, error) != EXEC_OK ||
        native_store_bytes(memory, cursor, image->cwd,
                           strlen(image->cwd) + 1u, error) != EXEC_OK)
        return error->status;
    image->startup_ptr = base;
    image->startup_size = (uint32_t)total;
    image->startup_deferred = has_hook && native_store_graph_has_tls(store, image->engine);
    if (has_hook && !image->startup_deferred) {
        argument.type = WASM_VALTYPE_I32;
        argument.i32 = (int32_t)base;
        memset(&hook_error, 0, sizeof(hook_error));
        if (exec_invoke(image->engine, hook, &argument, 1, NULL, &result_count,
                        &hook_error) != EXEC_OK)
            return exec_fail(error, EXEC_ERROR_TRAP, "startup hook failed");
    }
    (void)store;
    return EXEC_OK;
}

void native_process_image_retain(native_process_image *image) {
    if (image) image->references++;
}

void native_process_image_pin(native_process_image *image) {
    if (image) image->checkpoint_pins++;
}

void native_process_image_unpin(native_process_image *image) {
    if (!image || image->checkpoint_pins == 0) return;
    image->checkpoint_pins--;
    if (image->checkpoint_pins == 0 && image->references == 0) {
        native_process_image_dispose_startup(image);
        exec_free(image->engine);
        native_exec_preparation_destroy(image->preparation);
        free(image);
    }
}

void native_process_image_release(native_process_image *image) {
    if (!image || image->references == 0) return;
    image->references--;
    if (image->references == 0 && image->checkpoint_pins == 0) {
        native_process_image_dispose_startup(image);
        exec_free(image->engine);
        native_exec_preparation_destroy(image->preparation);
        free(image);
    }
}

static int native_executable_path_valid(const char *path) {
    size_t length;
    if (!path || path[0] != '/') return 0;
    length = strlen(path);
    if (length == 0 || length >= NATIVE_EXEC_PATH_MAX) return 0;
    if (strcmp(path, "/") == 0) return 0;
    for (size_t i = 1; path[i]; i++)
        if (path[i] == '/' && path[i - 1] == '/') return 0;
    return 1;
}

static int native_executable_import_allowed(const wasm_import *import) {
    if (!import) return 0;
    /* The first external-image ABI deliberately has one tiny escape hatch for
     * the probe. Production libc/kernel images use versioned waste_kernel
     * imports and are expanded only when their ABI entries are implemented. */
    if (strcmp(import->module, "env") == 0 &&
        (strcmp(import->name, "write") == 0 ||
         strcmp(import->name, "exit") == 0 ||
         strcmp(import->name, "fcntl") == 0 ||
         strcmp(import->name, "memory") == 0))
        return 1;
    if (strcmp(import->module, "waste_kernel") == 0) return 1;
    return 0;
}

static int native_executable_has_asyncify_name(const char *name) {
    const char *needle = "asyncify";
    if (!name) return 0;
    for (size_t i = 0; name[i]; i++) {
        size_t j = 0;
        while (needle[j] && name[i + j] == needle[j]) j++;
        if (!needle[j]) return 1;
    }
    return 0;
}

static int native_executable_runtime_module(const char *name) {
    return name &&
        (strcmp(name, "env") == 0 ||
         strcmp(name, "waste_kernel") == 0 ||
         strcmp(name, "waste-runtime") == 0 ||
         strcmp(name, "spectest") == 0 ||
         strcmp(name, "GOT.mem") == 0 ||
         strcmp(name, "GOT.func") == 0);
}

static exec_status native_store_grow_table(exec_table *table,
                                           uint64_t minimum,
                                           exec_error *error);

static exec_table *native_store_process_table(native_store *store) {
    native_process_capsule *capsule = native_store_active_capsule(store);
    if (capsule && capsule->engine && capsule->engine->table_count)
        return capsule->engine->tables[0];
    native_linked_module *runtime = native_registered_module(store, "waste-runtime");
    waste_exec_engine *engine = runtime ? native_store_process_engine(store, runtime->engine) : NULL;
    exec_table *table = NULL;
    exec_error ignored = {0};
    if (engine) (void)exec_find_export_table(engine, "table", &table, &ignored);
    return table;
}

/* A C executable selects its process memory ABI through the actual runtime
 * memory import. Only an unpublished synthetic resource provider may change
 * type; loaded modules and DSOs must already match the selected graph. */
static exec_status native_store_memory_profile(native_store *store,
        const wasm_module *module, int select, exec_error *error) {
    native_process_capsule *capsule = native_store_active_capsule(store);
    exec_memory *memory = capsule && capsule->engine ? capsule->engine->memory : NULL;
    int selected = -1, bounded = 0;
    uint64_t maximum = EXEC_MEM32_MAX_PAGES;
    for (uint32_t i = 0; i < module->import_count; i++) {
        const wasm_import *import = &module->imports[i];
        if (import->kind != WASM_IMPORT_MEMORY || strcmp(import->name, "memory") ||
            (strcmp(import->module, "env") && strcmp(import->module, "waste-runtime"))) continue;
        const wasm_import_limits *limits = &import->descriptor.memory.limits;
        int shared = (limits->flags & 2u) != 0;
        if ((limits->flags & ~3u) || (shared && !(limits->flags & 1u)) ||
            limits->minimum > EXEC_MEM32_MAX_PAGES ||
            ((limits->flags & 1u) && (limits->maximum < limits->minimum ||
                                      limits->maximum > EXEC_MEM32_MAX_PAGES)))
            return exec_fail(error, EXEC_ERROR_FORMAT, "invalid wasm32 process memory profile");
        if (selected >= 0 && selected != shared)
            return exec_fail(error, EXEC_ERROR_FORMAT, "conflicting process memory profiles");
        selected = shared;
        if (limits->flags & 1u) {
            bounded = 1;
            if (limits->maximum < maximum) maximum = limits->maximum;
        }
    }
    if (selected < 0 || !memory) return EXEC_OK;
    native_linked_module *runtime = native_registered_module(store, "waste-runtime");
    int fresh = select && runtime && runtime->engine == capsule->engine &&
        native_store_registry(store)->module_count == 1 && !capsule->loaded_library_count &&
        capsule->thread_count == 1 && !capsule->engine->func_count && !capsule->engine->import_func_count;
    if (fresh) {
        if (bounded && memory->linear_pages > maximum)
            return exec_fail(error, EXEC_ERROR_FORMAT, "process memory profile maximum is too small");
        memory->is_shared = (uint8_t)selected;
        memory->has_max = (uint8_t)bounded;
        memory->max_pages = maximum;
    } else if (memory->is_64 || memory->is_shared != selected ||
               (bounded && (!memory->has_max || memory->max_pages > maximum))) {
        return exec_fail(error, EXEC_ERROR_FORMAT, "process memory profile mismatch");
    }
    return EXEC_OK;
}

/* Only a fresh synthetic startup provider may select a table type. Growth
 * after selection changes its current size, never its declared maximum. */
static exec_status native_store_table_profile(native_store *store,
        const wasm_module *module, int select, exec_error *error) {
    native_process_capsule *capsule = native_store_active_capsule(store);
    exec_table *table = native_store_process_table(store);
    uint64_t maximum = UINT32_MAX;
    int seen = 0, bounded = 0;
    for (uint32_t i = 0; i < module->import_count; i++) {
        const wasm_import *import = &module->imports[i];
        if (import->kind != WASM_IMPORT_TABLE || strcmp(import->name, "__indirect_function_table") ||
            (strcmp(import->module, "env") && strcmp(import->module, "waste-runtime"))) continue;
        const wasm_import_limits *limits = &import->descriptor.table.limits;
        if (import->descriptor.table.element_type != WASM_VALTYPE_FUNCREF ||
            (limits->flags & ~1u) || limits->minimum > UINT32_MAX ||
            ((limits->flags & 1u) && (limits->maximum < limits->minimum || limits->maximum > UINT32_MAX)))
            return exec_fail(error, EXEC_ERROR_FORMAT, "invalid wasm32 process function-table profile");
        seen = 1;
        if (limits->flags & 1u) {
            bounded = 1;
            if (limits->maximum < maximum) maximum = limits->maximum;
        }
    }
    if (!seen || !table) return EXEC_OK;
    native_linked_module *runtime = native_registered_module(store, "waste-runtime");
    int fresh = select && runtime && runtime->engine == capsule->engine &&
        native_store_registry(store)->module_count == 1 && !capsule->loaded_library_count &&
        capsule->thread_count == 1 && !capsule->engine->func_count && !capsule->engine->import_func_count;
    if (fresh) {
        if (table->size > maximum)
            return exec_fail(error, EXEC_ERROR_FORMAT, "process table profile maximum is too small");
        table->has_max = (uint8_t)bounded;
        table->max_size = maximum;
    } else if (table->is_64 || table->element_type != WASM_VALTYPE_FUNCREF ||
               (bounded && (!table->has_max || table->max_size > maximum))) {
        return exec_fail(error, EXEC_ERROR_FORMAT, "process function-table profile mismatch");
    }
    return EXEC_OK;
}

/* Reserve the executable's statically linked table range before loading any
 * declared dependencies. The startup journal restores this profile on rejection. */
static exec_status native_store_executable_profile(native_store *store,
        const wasm_module *decoded, native_link_journal *journal, exec_error *error) {
    exec_memory *memory = native_store_active_capsule(store)->engine ?
        native_store_active_capsule(store)->engine->memory : NULL;
    exec_table *table = native_store_process_table(store);
    exec_status status = memory ? native_link_save_memory(journal, memory, error) : EXEC_OK;
    if (status == EXEC_OK && table) status = native_link_save_table(journal, table, error);
    if (status == EXEC_OK) status = native_store_memory_profile(store, decoded, 1, error);
    if (status == EXEC_OK) status = native_store_table_profile(store, decoded, 1, error);
    for (uint32_t i = 0; status == EXEC_OK && table && i < decoded->import_count; i++) {
        const wasm_import *request = &decoded->imports[i];
        if (request->kind == WASM_IMPORT_TABLE &&
            !strcmp(request->module, "env") &&
            !strcmp(request->name, "__indirect_function_table") &&
            table->size < request->descriptor.table.limits.minimum)
            status = native_store_grow_table(table, request->descriptor.table.limits.minimum, error);
    }
    return status;
}

const native_executable *native_store_find_executable(
        const native_store *store, const char *path) {
    if (!store || !native_executable_path_valid(path)) return NULL;
    for (uint32_t i = 0; i < store->executable_count; i++)
        if (strcmp(store->executables[i].path, path) == 0)
            return &store->executables[i];
    return NULL;
}

int native_store_bind_executable_paths(native_store *store) {
    if (!store || !store->kernel) return -POSIX_EINVAL;
    for (uint32_t i = 0; i < store->executable_count; i++) {
        const native_executable *executable = &store->executables[i];
        posix_path_metadata metadata = {
            POSIX_NODE_REGULAR, executable->mode, 0, 0,
            (int64_t)executable->size, (uint64_t)(3u + i), 0, 0
        };
        int status = posix_kernel_path_add_data(
            store->kernel, executable->path, &metadata, executable->bytes,
            executable->size);
        if (status != 0) return status;
    }
    return 0;
}

int native_store_bind_interpreter_paths(native_store *store) {
    if (!store || !store->kernel) return -POSIX_EINVAL;
    const posix_path_metadata metadata = {
        POSIX_NODE_REGULAR, 0755u, 0, 0, 0, 0, 0, 0
    };
    int status = posix_kernel_path_add_data(
        store->kernel, "/bin/wat", &metadata, NULL, 0);
    if (status != 0) return status;
    status = posix_kernel_path_add_data(
        store->kernel, "/bin/wasm", &metadata, NULL, 0);
    if (status != 0) return status;
    return posix_kernel_path_add_data(
        store->kernel, "/bin/wast", &metadata, NULL, 0);
}

int native_store_register_executable(native_store *store, const char *path,
                                     const uint8_t *bytes, size_t size,
                                     uint32_t mode, uint32_t abi_version,
                                     const char *entry) {
    native_executable *next;
    int bind_status;
    size_t path_length, entry_length;
    wasm_module decoded;
    wasm_decode_error decode_error;
    if (!store || !native_executable_path_valid(path) || !bytes || size == 0 ||
        size > NATIVE_EXEC_BYTES_MAX || !(mode & 0111u) || !entry ||
        strcmp(entry, "_start") != 0 || abi_version != 1)
        return -POSIX_EINVAL;
    wasm_module_init(&decoded);
    if (wasm_decode_module(bytes, size, &decoded, &decode_error) != WASM_DECODE_OK) {
        wasm_module_dispose(&decoded);
        return -POSIX_ENOEXEC;
    }
    for (uint32_t i = 0; i < decoded.section_count; i++) {
        if (decoded.sections[i].id == 8) {
            wasm_module_dispose(&decoded);
            return -POSIX_EINVAL;
        }
    }
    for (uint32_t i = 0; i < decoded.import_count; i++) {
        if (native_executable_has_asyncify_name(decoded.imports[i].module) ||
            native_executable_has_asyncify_name(decoded.imports[i].name) ||
            !native_executable_import_allowed(&decoded.imports[i])) {
            wasm_module_dispose(&decoded);
            return -POSIX_ENOSYS;
        }
    }
    wasm_module_dispose(&decoded);
    if (native_store_find_executable(store, path)) return -POSIX_EEXIST;
    path_length = strlen(path);
    entry_length = strlen(entry);
    if (entry_length >= WAST_MAX_EXPORT_NAME) return -POSIX_EINVAL;
    if (store->executable_count == store->executable_capacity) {
        uint32_t capacity = store->executable_capacity ?
                            store->executable_capacity * 2u : 8u;
        next = realloc(store->executables,
                       (size_t)capacity * sizeof(*next));
        if (!next) return -POSIX_ENOMEM;
        store->executables = next;
        store->executable_capacity = capacity;
    }
    native_executable *executable =
        &store->executables[store->executable_count];
    memset(executable, 0, sizeof(*executable));
    executable->bytes = malloc(size);
    if (!executable->bytes) return -POSIX_ENOMEM;
    memcpy(executable->bytes, bytes, size);
    memcpy(executable->path, path, path_length + 1);
    memcpy(executable->entry, entry, entry_length + 1);
    executable->size = size;
    executable->mode = mode;
    executable->abi_version = abi_version;
    executable->validated = 1;
    store->executable_count++;
    bind_status = store->kernel ? native_store_bind_executable_paths(store) : 0;
    if (bind_status != 0) {
        store->executable_count--;
        free(executable->bytes);
        memset(executable, 0, sizeof(*executable));
        return bind_status;
    }
    return 0;
}

static exec_status native_store_instantiate_executable_sync(
        native_store *store, native_exec_request *request,
        native_process_image **image_out, exec_error *error) {
    const native_executable *executable;
    native_executable vfs_executable;
    posix_path_metadata vfs_metadata;
    uint8_t *vfs_bytes = NULL;
    size_t vfs_size = 0;
    int vfs_status = -POSIX_ENOENT;
    native_process_image *image;
    waste_exec_engine *engine = NULL;
    uint32_t entry_func = 0;
    exec_status status;
    const uint8_t *image_bytes = NULL;
    size_t image_size = 0;
    uint8_t *compiled_bytes = NULL;
    waste_source_view source_view;
    waste_source_result source_result;
#ifndef WASTE_BINARY_COMMAND
    char text_error[256] = {0};
#endif
    native_exec_request effective_request;
    int effective_request_owned = 0;
    uint32_t effective_owned_count = 0;
    const char *load_path = request ? request->path : NULL;
    int wasm_handler = request && request->format == NATIVE_EXEC_FORMAT_AUTO &&
        strcmp(request->path, "/bin/wasm") == 0;
    int wat_handler = request && request->format == NATIVE_EXEC_FORMAT_AUTO &&
        strcmp(request->path, "/bin/wat") == 0;
    int wast_handler = request && request->format == NATIVE_EXEC_FORMAT_AUTO &&
        strcmp(request->path, "/bin/wast") == 0;
    if (!store || !request || !image_out || !request->active) {
        if (error) {
            error->status = EXEC_ERROR_FORMAT;
            snprintf(error->message, sizeof(error->message),
                     "invalid executable request");
        }
        return EXEC_ERROR_FORMAT;
    }
    *image_out = NULL;
    int limits_error = native_exec_request_check_limits(request);
    if (limits_error) {
        request->failure_errno = limits_error;
        return exec_fail(error, EXEC_ERROR_FORMAT, "executable argument limits exceeded");
    }
    if (wasm_handler || wat_handler || wast_handler) {
        uint32_t source_arg = 1;
        if (wast_handler && source_arg < request->argc &&
            !strcmp(request->argv[source_arg], "--verbose")) {
            request->handler_verbose = 1;
            source_arg++;
        }
        if (wast_handler && source_arg < request->argc &&
            !strcmp(request->argv[source_arg], "--")) source_arg++;
        if (source_arg >= request->argc || !request->argv[source_arg] ||
            strlen(request->argv[source_arg]) >= NATIVE_EXEC_PATH_MAX ||
            (wast_handler && request->argc != source_arg + 1u))
            return exec_fail(error, EXEC_ERROR_FORMAT,
                             "usage: /bin/wasm FILE [ARG...] (or /bin/wat FILE, /bin/wast [--verbose] [--] FILE)");
        load_path = request->argv[source_arg];
    }
    memset(&vfs_executable, 0, sizeof(vfs_executable));
    if (store->kernel) {
        /* An explicit interpreter reads its input; only direct exec requires
         * the input file itself to have executable permission. Installed WAST
         * corpus snapshots deliberately have mode 0644. */
        vfs_status = posix_kernel_path_image_snapshot(
            store->kernel, (const uint8_t *)load_path,
            strlen(load_path), NATIVE_EXEC_BYTES_MAX,
            !(wasm_handler || wat_handler || wast_handler || request->readable_input),
            &vfs_bytes, &vfs_size, &vfs_metadata, vfs_executable.path,
            sizeof(vfs_executable.path));
    }
    if (vfs_status == 0) {
        vfs_executable.bytes = vfs_bytes;
        vfs_executable.size = vfs_size;
        vfs_executable.mode = vfs_metadata.mode;
        vfs_executable.abi_version = 1;
        snprintf(vfs_executable.entry, sizeof(vfs_executable.entry), "%s",
                 "_start");
        vfs_executable.validated = 1;
        executable = &vfs_executable;
    } else if (vfs_status == -POSIX_ENOENT) {
        /* Compatibility path for focused lifecycle fixtures that register an
         * image without constructing a VFS namespace. Production browser
         * images are always loaded from the VFS snapshot above. */
        executable = (wasm_handler || wat_handler || wast_handler) ? NULL :
            native_store_find_executable(store, request->path);
    } else if (vfs_status == -POSIX_EISDIR ||
               vfs_status == -POSIX_EACCES ||
               vfs_status == -POSIX_ELOOP ||
               vfs_status == -POSIX_ENOTDIR) {
        request->failure_errno = vfs_status == -POSIX_EISDIR ? POSIX_EACCES : -vfs_status;
        return exec_fail(error, EXEC_ERROR_NOT_FOUND,
                         "VFS path is not an executable image");
    } else {
        request->failure_errno = -vfs_status;
        return exec_fail(error, vfs_status == -POSIX_ENOMEM ? EXEC_ERROR_RESOURCE : EXEC_ERROR_FORMAT,
                         "VFS executable snapshot failed");
    }
    if (!executable || !executable->validated) {
        request->failure_errno = POSIX_ENOENT;
        return exec_fail(error, EXEC_ERROR_NOT_FOUND,
                         "executable is not present in the VFS");
    }

    image_bytes = executable->bytes;
    image_size = executable->size;
    if (wasm_handler &&
        (image_size < 4 || memcmp(image_bytes, "\0asm", 4))) {
        free(vfs_bytes);
        return exec_fail(error, EXEC_ERROR_FORMAT, "expected Wasm binary input");
    }
    source_result = waste_source_view_init((const char *)image_bytes,
                                           image_size, &source_view);
    int is_wat = !wasm_handler &&
        (wat_handler || native_path_has_suffix(load_path, ".wat"));
    int is_wast = !wasm_handler &&
        (wast_handler || native_path_has_suffix(load_path, ".wast"));
    if (source_result == WASTE_SOURCE_OK && !wat_handler && !wast_handler) {
        is_wat = strcmp(source_view.interpreter, "/bin/wat") == 0;
        is_wast = strcmp(source_view.interpreter, "/bin/wast") == 0;
    }
    if (request->format != NATIVE_EXEC_FORMAT_AUTO) {
        is_wat = request->format == NATIVE_EXEC_FORMAT_WAT;
        is_wast = 0;
        if ((is_wat && image_size >= 4 && !memcmp(image_bytes, "\0asm", 4)) ||
            (!is_wat && (image_size < 4 || memcmp(image_bytes, "\0asm", 4)))) {
            free(vfs_bytes);
            return exec_fail(error, EXEC_ERROR_FORMAT,
                             is_wat ? "expected WAT input" : "expected Wasm binary input");
        }
    }
    if (source_result == WASTE_SOURCE_INVALID_SHEBANG ||
        source_result == WASTE_SOURCE_SHEBANG_TOO_LONG) {
        free(vfs_bytes);
        return exec_fail(error, EXEC_ERROR_FORMAT,
                         source_result == WASTE_SOURCE_SHEBANG_TOO_LONG ?
                         "shebang line exceeds loader limit" :
                         "invalid shebang line");
    }
    if (request->format == NATIVE_EXEC_FORMAT_AUTO && source_result == WASTE_SOURCE_OK &&
        !wasm_handler && !wat_handler && !wast_handler &&
        strcmp(source_view.interpreter, "/bin/wat") &&
        strcmp(source_view.interpreter, "/bin/wast")) {
        /* Resolve ordinary interpreter scripts through the same transactional
         * loader as binaries. Never reinterpret arbitrary text as shell code. */
        uint32_t prefix = 2u + (source_view.argument[0] ? 1u : 0u);
        uint32_t tail = request->argc ? request->argc - 1u : 0u;
        if (request->interpreter_depth >= NATIVE_EXEC_INTERPRETER_MAX ||
            prefix + tail > NATIVE_EXEC_ARG_MAX) {
            free(vfs_bytes);
            request->failure_errno = request->interpreter_depth >= NATIVE_EXEC_INTERPRETER_MAX ?
                POSIX_ELOOP : POSIX_E2BIG;
            return exec_fail(error, EXEC_ERROR_FORMAT, "interpreter nesting or argument limit exceeded");
        }
        native_exec_request interpreted = *request;
        snprintf(interpreted.path, sizeof(interpreted.path), "%s", source_view.interpreter);
        interpreted.entry[0] = '\0';
        interpreted.readable_input = 0;
        interpreted.interpreter_depth++;
        interpreted.argc = prefix + tail;
        interpreted.handler_bytes = NULL; interpreted.handler_size = 0;
        interpreted.handler_kind = NATIVE_EXEC_HANDLER_NONE;
        interpreted.preparation = NULL;
        memset(interpreted.argv, 0, sizeof(interpreted.argv));
        interpreted.argv[0] = native_store_strdup(source_view.interpreter);
        if (prefix == 3) interpreted.argv[1] = native_store_strdup(source_view.argument);
        interpreted.argv[prefix - 1] = native_store_strdup(request->path);
        free(vfs_bytes);
        if (!interpreted.argv[0] || !interpreted.argv[prefix - 1] ||
            (prefix == 3 && !interpreted.argv[1])) {
            for (uint32_t i = 0; i < prefix; i++) free(interpreted.argv[i]);
            return exec_fail(error, EXEC_ERROR_RESOURCE, "interpreter argv allocation failed");
        }
        for (uint32_t i = 0; i < tail; i++) interpreted.argv[prefix + i] = request->argv[i + 1];
        status = native_store_instantiate_executable_sync(store, &interpreted, image_out, error);
        for (uint32_t i = 0; i < prefix; i++) free(interpreted.argv[i]);
        request->failure_errno = interpreted.failure_errno;
        if (interpreted.handler_kind != NATIVE_EXEC_HANDLER_NONE) {
            free(request->handler_bytes);
            request->handler_bytes = interpreted.handler_bytes;
            request->handler_size = interpreted.handler_size;
            request->handler_kind = interpreted.handler_kind;
            request->handler_verbose = interpreted.handler_verbose;
        }
        return status;
    }
    if (request->format == NATIVE_EXEC_FORMAT_AUTO && source_result == WASTE_SOURCE_OK &&
        strcmp(source_view.interpreter, "/bin/wat") == 0) {
        if (request->interpreter_depth >= NATIVE_EXEC_INTERPRETER_MAX) {
            free(vfs_bytes);
            return exec_fail(error, EXEC_ERROR_FORMAT,
                             "interpreter recursion limit exceeded");
        }
        if (store->kernel && posix_kernel_path_access(
                store->kernel, (const uint8_t *)"/bin/wat", 8,
                POSIX_X_OK, 0) != 0) {
            free(vfs_bytes);
            return exec_fail(error, EXEC_ERROR_NOT_FOUND,
                             "WAT interpreter is not executable");
        }
    }
#ifdef WASTE_BINARY_COMMAND
    if ((is_wat || is_wast) && (image_size < 4 || memcmp(image_bytes, "\0asm", 4) != 0)) {
        free(vfs_bytes);
        return exec_fail(error, EXEC_ERROR_UNSUPPORTED,
                         "text interpreters are unavailable in the binary command profile");
    }
#else
    if (is_wast && (image_size < 4 || memcmp(image_bytes, "\0asm", 4) != 0)) {
        wast_script script;
        int parse_status = wast_parse_bytes((const char *)image_bytes,
                                             image_size, &script);
        if (parse_status != 0) {
            snprintf(text_error, sizeof(text_error), "%s",
                     script.error[0] ? script.error : "WAST parse failed");
            wast_script_free(&script);
            free(vfs_bytes);
            return exec_fail(error, EXEC_ERROR_FORMAT, text_error);
        }
        wast_script_free(&script);
        free(request->handler_bytes);
        request->handler_bytes = vfs_bytes;
        request->handler_size = vfs_size;
        request->handler_kind = NATIVE_EXEC_HANDLER_WAST;
        vfs_bytes = NULL;
        return exec_fail(error, EXEC_ERROR_UNSUPPORTED,
                         "WAST process handler is not installed");
    }
    if (is_wat && (image_size < 4 || memcmp(image_bytes, "\0asm", 4) != 0)) {
        if (waste_wat_compile((const char *)image_bytes, image_size,
                              &compiled_bytes, &image_size, text_error,
                              sizeof(text_error)) != 0) {
            free(vfs_bytes);
            return exec_fail(error, EXEC_ERROR_FORMAT,
                             text_error[0] ? text_error : "WAT compilation failed");
        }
        image_bytes = compiled_bytes;
    } else
#endif
    if (image_size < 4 || memcmp(image_bytes, "\0asm", 4) != 0) {
        free(vfs_bytes);
        return exec_fail(error, EXEC_ERROR_FORMAT,
                         "executable is neither Wasm nor WAT");
    }
    status = native_store_link_executable(store, image_bytes, image_size, load_path,
        request->entry[0] ? request->entry : executable->entry, &engine, &entry_func, error);
    free(compiled_bytes);
    free(vfs_bytes);
    vfs_bytes = NULL;
    if (status != EXEC_OK) {
        native_store_clear_library_references(store, engine);
        exec_free(engine);
        return status;
    }

    native_exec_request_init(&effective_request);
    effective_request = *request;
    if (wasm_handler) {
        effective_request.argv[0] = native_store_strdup(load_path);
        if (!effective_request.argv[0]) {
            exec_free(engine);
            return exec_fail(error, EXEC_ERROR_FORMAT,
                             "Wasm interpreter argv allocation failed");
        }
        for (uint32_t i = 1; i + 1 < request->argc; i++)
            effective_request.argv[i] = request->argv[i + 1];
        effective_request.argc = request->argc - 1;
        effective_owned_count = 1;
        effective_request_owned = 1;
    } else if (request->format == NATIVE_EXEC_FORMAT_AUTO && source_result == WASTE_SOURCE_OK &&
        strcmp(source_view.interpreter, "/bin/wat") == 0) {
        uint32_t argument_count = request->argc;
        uint32_t shebang_argument = source_view.argument[0] ? 1u : 0u;
        uint32_t effective_count = wat_handler ?
            (argument_count > 1u ? argument_count - 1u : 1u) :
            (argument_count ? argument_count + 1u + shebang_argument :
                              2u + shebang_argument);
        if (effective_count > PROCESS_EXEC_MAX_ARGS) {
            request->failure_errno = POSIX_E2BIG;
            exec_free(engine);
            return exec_fail(error, EXEC_ERROR_FORMAT,
                             "WAT interpreter argument vector is too large");
        }
        if (wat_handler) {
            effective_request.argv[0] = native_store_strdup(load_path);
            if (!effective_request.argv[0]) {
                exec_free(engine);
                return exec_fail(error, EXEC_ERROR_RESOURCE,
                                 "WAT interpreter argv allocation failed");
            }
            for (uint32_t i = 2; i < argument_count; i++)
                effective_request.argv[i - 1u] = request->argv[i];
            effective_request.argc = argument_count > 1u ? argument_count - 1u : 1u;
            effective_owned_count = 1;
        } else {
            effective_request.argv[0] = native_store_strdup("/bin/wat");
            if (shebang_argument)
                effective_request.argv[1] =
                    native_store_strdup(source_view.argument);
            effective_request.argv[1u + shebang_argument] =
                native_store_strdup(request->path);
            if (!effective_request.argv[0] ||
                !effective_request.argv[1u + shebang_argument] ||
                (shebang_argument && !effective_request.argv[1])) {
                free(effective_request.argv[0]);
                free(effective_request.argv[1]);
                if (shebang_argument) free(effective_request.argv[2]);
                exec_free(engine);
                return exec_fail(error, EXEC_ERROR_RESOURCE,
                                 "WAT interpreter argv allocation failed");
            }
            for (uint32_t i = 1; i < argument_count; i++)
                effective_request.argv[i + 1u + shebang_argument] =
                    request->argv[i];
            effective_request.argc = argument_count ?
                argument_count + 1u + shebang_argument :
                2u + shebang_argument;
            effective_owned_count = 2u + shebang_argument;
        }
        effective_request.interpreter_depth = request->interpreter_depth + 1u;
        effective_request_owned = 1;
    }
    const native_exec_request *startup_request =
        effective_request_owned ? &effective_request : request;
    limits_error = native_exec_request_check_limits(startup_request);
    if (limits_error) {
        if (effective_request_owned) {
            for (uint32_t i = 0; i < effective_owned_count; i++)
                free(effective_request.argv[i]);
        }
        exec_free(engine);
        request->failure_errno = limits_error;
        return exec_fail(error, EXEC_ERROR_FORMAT, "interpreter argument limits exceeded");
    }
    image = (native_process_image *)calloc(1, sizeof(*image));
    if (!image) {
        if (effective_request_owned) {
            for (uint32_t i = 0; i < effective_owned_count; i++)
                free(effective_request.argv[i]);
        }
        exec_free(engine);
        return exec_fail(error, EXEC_ERROR_RESOURCE,
                         "executable image allocation failed");
    }
    image->engine = engine;
    image->entry_func = entry_func;
    image->references = 1;
    snprintf(image->path, sizeof(image->path), "%s", executable->path);
    image->pid = startup_request->pid;
    if (store->kernel) {
        posix_path_metadata cwd_metadata;
        if (posix_kernel_path_stat(store->kernel,
                                   (const uint8_t *)store->kernel->cwd,
                                   strlen(store->kernel->cwd), 1,
                                   &cwd_metadata) != 0 ||
            cwd_metadata.kind != POSIX_NODE_DIRECTORY)
            (void)posix_kernel_path_set_cwd(store->kernel, "/");
        snprintf(image->cwd, sizeof(image->cwd), "%s", store->kernel->cwd);
    }
    for (uint32_t i = 0; i < startup_request->argc; i++) {
        image->argv[i] = native_process_image_strdup(startup_request->argv[i]);
        if (!image->argv[i]) {
            if (effective_request_owned) {
                for (uint32_t j = 0; j < effective_owned_count; j++)
                    free(effective_request.argv[j]);
            }
            native_process_image_dispose_startup(image);
            exec_free(image->engine);
            free(image);
            return exec_fail(error, EXEC_ERROR_RESOURCE,
                             "executable argv allocation failed");
        }
        image->argc++;
    }
    for (uint32_t i = 0; i < startup_request->envc; i++) {
        image->envp[i] = native_process_image_strdup(startup_request->envp[i]);
        if (!image->envp[i]) {
            if (effective_request_owned) {
                for (uint32_t j = 0; j < effective_owned_count; j++)
                    free(effective_request.argv[j]);
            }
            native_process_image_dispose_startup(image);
            exec_free(image->engine);
            free(image);
            return exec_fail(error, EXEC_ERROR_RESOURCE,
                             "executable environment allocation failed");
        }
        image->envc++;
    }
    status = native_process_image_startup_block(image, startup_request, store, error);
    if (effective_request_owned) {
        for (uint32_t i = 0; i < effective_owned_count; i++)
            free(effective_request.argv[i]);
    }
    if (status != EXEC_OK) {
        native_process_image_dispose_startup(image);
        exec_free(image->engine);
        free(image);
        return status;
    }
    *image_out = image;
    return EXEC_OK;
}

exec_status native_store_instantiate_executable(
        native_store *store, native_exec_request *request,
        native_process_image **image_out, exec_error *error) {
    if (!store)
        return native_store_instantiate_executable_sync(
            store, request, image_out, error);
    /* Module starts and legacy startup hooks remain synchronous loader calls.
     * TLS startup hooks are deferred to the driver until templates are ready.
     * Keep timeout/cancellation polling active across this preparation. */
    uint64_t quantum = store->execution_control.pump_quantum_ns;
    store->execution_control.pump_quantum_ns = 0;
    exec_status status = native_store_instantiate_executable_sync(
        store, request, image_out, error);
    store->execution_control.pump_quantum_ns = quantum;
    return status;
}

exec_status native_store_instantiate_replacement(native_store *store,
        native_exec_request *request, native_process_image **image_out,
        exec_error *error) {
    native_process *process = NULL;
    if (!store || !request || !image_out || request->preparation) return exec_fail(error, EXEC_ERROR_FORMAT,
        "invalid exec preparation request");
    *image_out = NULL;
    for (int i = 0; i < NATIVE_PROCESS_MAX; i++)
        if (store->processes[i].used && store->processes[i].pid == store->active_pid)
            process = &store->processes[i];
    if (!process || native_store_exec_threads_ready(store) ||
        process->capsule.pending_transition != NATIVE_PROCESS_TRANSITION_EXEC || store->exec_preparing)
        return exec_fail(error, EXEC_ERROR_TRAP, "exec preparation requires a suspended caller");
    native_exec_preparation *prepared = calloc(1, sizeof(*prepared));
    if (!prepared) return exec_fail(error, EXEC_ERROR_RESOURCE, "exec preparation allocation failed");
    native_process_namespace *namespace = calloc(1, sizeof(*namespace));
    prepared->kernel = posix_kernel_clone(process->kernel);
    if (!namespace || !prepared->kernel) {
        free(namespace);
        native_exec_preparation_destroy(prepared);
        return exec_fail(error, EXEC_ERROR_RESOURCE, "exec namespace allocation failed");
    }
    /* Only the candidate changes. Rejected preparation retains the caller's
     * saved IDs; successful exec adopts the current effective IDs as saved. */
    posix_kernel_exec_credentials(prepared->kernel);
    namespace->references = 1;
    native_process saved = *process;
    native_library_load_context load_context = store->library_load_ctx;
    prepared->pid = process->pid;
    prepared->source_tid = native_process_capsule_thread(&saved.capsule)->tid;
    prepared->source_generation = saved.capsule.generation;
    prepared->source_engine = saved.capsule.engine;
    native_process_capsule_init(&process->capsule);
    process->capsule.namespace = namespace;
    process->capsule.selected_tid = process->capsule.initial_thread.tid = prepared->source_tid;
    process->capsule.pending_transition = NATIVE_PROCESS_TRANSITION_EXEC;
    store->kernel = process->kernel = process->capsule.kernel = prepared->kernel;
    memset(&store->library_load_ctx, 0, sizeof(store->library_load_ctx));
    store->exec_preparing = 1;
    waste_exec_engine *resources = native_store_create_resources(PROCESS_INITIAL_MEMORY_PAGES,
        PROCESS_INITIAL_TABLE_ENTRIES, store->execution_control.resources, error);
    exec_status status = resources ? EXEC_OK : error->status;
    if (resources && !native_store_add(store, resources, NULL, NULL)) {
        exec_free(resources);
        resources = NULL;
        status = exec_fail(error, EXEC_ERROR_RESOURCE, "exec resource registry allocation failed");
    }
    if (resources) {
        snprintf(namespace->registry.modules[0].registered,
            sizeof(namespace->registry.modules[0].registered), "%s", "waste-runtime");
        process->capsule.engine = resources;
        (void)native_process_capsule_bind_memory(&process->capsule);
    }
    if (status == EXEC_OK)
        status = native_store_instantiate_executable(store, request, image_out, error);
    if (status == EXEC_ERROR_UNSUPPORTED && request->handler_kind == NATIVE_EXEC_HANDLER_WAST) {
        char library_path[POSIX_PATH_NODE_NAME_MAX];
        exec_status bootstrap = native_process_prepare_runtime_stack(
            &process->capsule, error);
        if (bootstrap == EXEC_OK &&
            (native_store_resolve_library(store, "libc", library_path, sizeof(library_path)) ||
             native_store_load_runtime_library(store, library_path, error)))
            bootstrap = error->status == EXEC_OK ? EXEC_ERROR_FORMAT : error->status;
        /* A WAST handler needs the same fresh allocator/environment/stdio
         * initialization as an executable. This temporary image retains the
         * provider only until the driver initializes the committed namespace. */
        native_process_image *runtime = bootstrap == EXEC_OK ? calloc(1, sizeof(*runtime)) : NULL;
        if (bootstrap == EXEC_OK && (!runtime || !exec_retain(resources))) {
            free(runtime);
            runtime = NULL;
            bootstrap = exec_fail(error, EXEC_ERROR_RESOURCE, "WAST runtime image allocation failed");
        }
        if (runtime) {
            runtime->engine = resources;
            runtime->references = 1;
            runtime->pid = process->pid;
            runtime->argc = request->argc;
            runtime->envc = request->envc;
            snprintf(runtime->cwd, sizeof(runtime->cwd), "%s", store->kernel->cwd);
            bootstrap = native_process_image_startup_block(runtime, request, store, error);
            if (bootstrap == EXEC_OK) *image_out = runtime;
            else native_process_image_release(runtime);
        }
        if (bootstrap != EXEC_OK) status = bootstrap;
    }
    prepared->capsule = process->capsule;
    *process = saved;
    store->kernel = saved.kernel;
    store->library_load_ctx = load_context;
    store->exec_preparing = 0;
    (void)native_process_capsule_bind_memory(&prepared->capsule);
    if (status == EXEC_OK) {
        (*image_out)->preparation = prepared;
    } else if (status == EXEC_ERROR_UNSUPPORTED &&
               request->handler_kind == NATIVE_EXEC_HANDLER_WAST) {
        request->preparation = prepared;
    } else {
        native_process_image_release(*image_out);
        *image_out = NULL;
        native_exec_preparation_destroy(prepared);
    }
    return status;
}

/* ---- cross-module call trampoline ---- */

static exec_status native_unbound_pic_call(void *data, const wasm_value *args,
        int arg_count, wasm_value *results, int *result_count, exec_error *error,
        const waste_exec_engine *caller) {
    (void)data; (void)args; (void)arg_count; (void)results;
    (void)result_count; (void)caller;
    return exec_fail(error, EXEC_ERROR_TRAP, "unbound PIC import");
}

static exec_status native_missing_weak_call(void *data, const wasm_value *args,
        int arg_count, wasm_value *results, int *result_count, exec_error *error,
        const waste_exec_engine *caller) {
    (void)data; (void)args; (void)arg_count; (void)results;
    (void)result_count; (void)caller;
    return exec_fail(error, EXEC_ERROR_TRAP, "called an unresolved weak function");
}

static exec_status native_linked_call(void *data, const wasm_value *args,
                                       int arg_count, wasm_value *results,
                                       int *result_count, exec_error *error,
                                       const waste_exec_engine *caller) {
    native_linked_func *function = (native_linked_func *)data;
    /* Fork clones share immutable import bindings, not provider state. Calling
     * the canonical engine directly lets child libc mutate the parent's heap. */
    waste_exec_engine *provider = exec_clone_resolve(caller, function->engine);
    exec_status status = exec_invoke(
        provider, function->func_idx, args, arg_count,
        results, result_count, error);
    if (status != EXEC_OK && status != EXEC_YIELD &&
        status != EXEC_ERROR_EXIT && error) {
        char detail[sizeof(error->message)];
        snprintf(detail, sizeof(detail), "%.110s%s%.48s.%.80s",
                 error->message[0] ? error->message : "linked call failed",
                 " via ",
                 function->module, function->name);
        snprintf(error->message, sizeof(error->message), "%s", detail);
    }
    return status;
}

/* ---- spectest helpers ---- */

static exec_status native_spectest_noop(void *data, const wasm_value *args,
                                         int arg_count, wasm_value *results,
                                         int *result_count, exec_error *error,
                                         const waste_exec_engine *caller) {
    (void)data; (void)args; (void)arg_count; (void)results; (void)error;
    (void)caller;
    *result_count = 0;
    return EXEC_OK;
}

static int native_spectest_has_function(const char *name) {
    return strcmp(name, "print") == 0 ||
           strcmp(name, "print_i32") == 0 ||
           strcmp(name, "print_i64") == 0 ||
           strcmp(name, "print_f32") == 0 ||
           strcmp(name, "print_f64") == 0 ||
           strcmp(name, "print_i32_f32") == 0 ||
           strcmp(name, "print_f64_f64") == 0;
}

static exec_global *native_spectest_global(native_store *store,
                                            const char *name) {
    if (strcmp(name, "global_i32") == 0) return &store->spectest_i32;
    if (strcmp(name, "global_i64") == 0) return &store->spectest_i64;
    if (strcmp(name, "global_f32") == 0) return &store->spectest_f32;
    if (strcmp(name, "global_f64") == 0) return &store->spectest_f64;
    return NULL;
}

/* ---- store management ---- */

static int native_store_jump_mask_get(void *context, posix_sigset *mask) {
    native_store *store = context;
    if (!store || !store->kernel || !mask) return -1;
    posix_kernel_get_signal_mask(store->kernel, mask);
    return 0;
}

static int native_store_jump_mask_set(void *context, const posix_sigset *mask) {
    native_store *store = context;
    if (!store || !store->kernel || !mask) return -1;
    /* A jump abandons any syscall interest, including pselect's temporary
     * mask. Restore the checkpoint only after releasing that interest. */
    posix_kernel_cancel_wait(store->kernel);
    posix_kernel_set_signal_mask(store->kernel, mask);
    return 0;
}

static int native_store_engine_valid(void *context,
                                     const waste_exec_engine *caller,
                                     const waste_exec_engine *engine) {
    native_store *store = context;
    (void)caller;
    if (!store || !engine) return 0;
    native_process_capsule *capsule = native_store_active_capsule(store);
    if (capsule) {
        if (capsule->engine == engine) return 1;
        for (uint32_t i = 0; i < capsule->linked_engine_count; i++)
            if (capsule->linked_engines[i] == engine) return 1;
        for (uint32_t i = 0; i < capsule->loaded_library_count; i++)
            if (capsule->loaded_libraries[i].engine == engine) return 1;
    }
    native_module_registry *registry = native_store_registry(store);
    if (registry) {
        for (int i = 0; i < registry->module_count; i++) {
            if (registry->modules[i].owner_pid &&
                registry->modules[i].owner_pid != store->active_pid)
                continue;
            if (native_store_process_engine(store, registry->modules[i].engine) == engine)
                return 1;
        }
        for (int i = 0; i < registry->orphan_count; i++) {
            if (native_store_process_engine(store, registry->orphan_engines[i]) == engine)
                return 1;
        }
    }
    return 0;
}

void native_store_init(native_store *store) {
    memset(store, 0, sizeof(*store));
    store->execution_control.signal_poll = native_store_default_signal;
    store->execution_control.signal_mask_get = native_store_jump_mask_get;
    store->execution_control.signal_mask_set = native_store_jump_mask_set;
    store->execution_control.signal_context = store;
    store->execution_control.atomic_wait = native_store_atomic_wait;
    store->execution_control.atomic_notify = native_store_atomic_notify;
    store->execution_control.atomic_memory_invalidated = native_store_atomic_invalidate;
    store->execution_control.scalar_result_invalidated = native_store_scalar_invalidate;
    store->execution_control.atomic_context = store;
    store->execution_control.stack_check = native_store_check_stack;
    store->execution_control.stack_context = store;
    store->execution_control.mutation_active = native_store_mutation_active;
    store->execution_control.mutation_context = store;
    store->execution_control.engine_valid = native_store_engine_valid;
    store->execution_control.engine_context = store;
    native_exec_request_init(&store->exec_request);
    store->spectest_memory.pages = 1;
    /* Imported memories use the same engine-owned linear-memory bound as
     * module-owned memories.  Keep the initial page visible to bounds checks
     * and memory.grow; leaving this at zero makes the shared spectest memory
     * appear unmapped to the executor. */
    store->spectest_memory.linear_pages = 1;
    store->spectest_memory.max_pages = 2;
    store->spectest_memory.has_max = 1;
    store->spectest_memory.page_data = calloc(1,
                                               sizeof(*store->spectest_memory.page_data));
    store->spectest_memory.page_protection = malloc(1);
    store->spectest_memory.mappings = calloc(1,
                                               sizeof(*store->spectest_memory.mappings));
    if (store->spectest_memory.page_protection)
        store->spectest_memory.page_protection[0] = EXEC_MEMORY_PROT_READ |
                                                    EXEC_MEMORY_PROT_WRITE;
    if (store->spectest_memory.mappings) {
        store->spectest_memory.mappings[0].page_count = 1;
        store->spectest_memory.mappings[0].protection =
            EXEC_MEMORY_PROT_READ | EXEC_MEMORY_PROT_WRITE;
        store->spectest_memory.mapping_count = 1;
        store->spectest_memory.mapping_capacity = 1;
    }
    if (store->spectest_memory.page_data) {
        uint8_t zero = 0;
        exec_error memory_error = {0};
        (void)exec_memory_write(&store->spectest_memory, 0, &zero, 1,
                                &memory_error);
    }
    store->spectest_table.size = 10;
    store->spectest_table.max_size = 20;
    store->spectest_table.has_max = 1;
    store->spectest_table.element_type = WASM_VALTYPE_FUNCREF;
    store->spectest_table.elements = calloc(10, sizeof(exec_table_element));
    store->spectest_table64.size = 10;
    store->spectest_table64.max_size = 20;
    store->spectest_table64.has_max = 1;
    store->spectest_table64.is_64 = 1;
    store->spectest_table64.element_type = WASM_VALTYPE_FUNCREF;
    store->spectest_table64.elements = calloc(10, sizeof(exec_table_element));
    store->spectest_i32.value.type = WASM_VALTYPE_I32;
    store->spectest_i32.value.i32 = 666;
    store->spectest_i64.value.type = WASM_VALTYPE_I64;
    store->spectest_i64.value.i64 = 666;
    store->spectest_f32.value.type = WASM_VALTYPE_F32;
    store->spectest_f32.value.f32 = 666.6f;
    store->spectest_f64.value.type = WASM_VALTYPE_F64;
    store->spectest_f64.value.f64 = 666.6;
    store->kernel = posix_kernel_create(0); /* noninteractive by default */
    if (store->kernel) {
        store->shm_namespace = posix_shm_namespace_create();
        if (!store->shm_namespace || posix_kernel_set_shm_namespace(
                store->kernel, store->shm_namespace) != 0) {
            posix_shm_namespace_release(store->shm_namespace);
            store->shm_namespace = NULL;
            posix_kernel_destroy(store->kernel);
            store->kernel = NULL;
        }
    }
    if (store->kernel) {
        (void)native_store_bind_interpreter_paths(store);
        store->processes[0].used = 1;
        store->processes[0].pid = 1;
        store->processes[0].ppid = 0;
        store->processes[0].kernel = store->kernel;
        native_process_capsule_init(&store->processes[0].capsule);
        store->processes[0].capsule.kernel = store->kernel;
        store->process_count = 1;
        store->active_pid = 1;
        store->next_pid = 2;
    }
}

void native_store_free(native_store *store) {
    native_exec_request_destroy(&store->exec_request);
    for (uint32_t i = 0; i < store->executable_count; i++)
        free(store->executables[i].bytes);
    free(store->executables);
    /* Raw host teardown bypasses guest transaction retirement. Drop source
     * snapshots while their borrowed capsules and wait queues are still live. */
    for (uint32_t i = 0; i < NATIVE_LOADED_LIBRARY_MAX; i++) {
        native_store_library_plan_release(store->library_load_transactions[i].plan);
        memset(&store->library_load_transactions[i], 0,
               sizeof(store->library_load_transactions[i]));
    }
    native_registry_destroy(&store->registry);
    exec_memory_release(&store->spectest_memory);
    free(store->spectest_table.elements);
    free(store->spectest_table64.elements);
    for (int i = 0; i < NATIVE_PROCESS_MAX; i++)
        if (store->processes[i].used) {
            native_process_capsule_destroy(&store->processes[i].capsule);
            posix_kernel_destroy(store->processes[i].kernel);
            store->processes[i].kernel = NULL;
        }
    posix_shm_namespace_release(store->shm_namespace);
    store->shm_namespace = NULL;
    store->kernel = NULL;
    free(store->host_io.data);
    memset(store, 0, sizeof(*store));
}

void native_store_enable_terminal(native_store *store) {
    if (!store) return;
    if (store->kernel) posix_kernel_destroy(store->kernel);
    store->kernel = posix_kernel_create(1);
    store->kernel_terminal = store->kernel != NULL;
    if (store->kernel) {
        if (store->shm_namespace)
            (void)posix_kernel_set_shm_namespace(store->kernel,
                                                 store->shm_namespace);
        posix_termios termios;
        if (posix_kernel_tcgetattr(store->kernel, 0, &termios) == 0) {
            termios.iflag |= POSIX_TERMIOS_IFLAG_ICRNL;
            termios.oflag |= POSIX_TERMIOS_OFLAG_OPOST |
                             POSIX_TERMIOS_OFLAG_ONLCR;
            termios.lflag |= POSIX_TERMIOS_LFLAG_ISIG |
                             POSIX_TERMIOS_LFLAG_ICANON |
                             POSIX_TERMIOS_LFLAG_ECHO |
                             POSIX_TERMIOS_LFLAG_IEXTEN;
            (void)posix_kernel_tcsetattr(store->kernel, 0, &termios);
        }
        (void)native_store_bind_executable_paths(store);
        (void)native_store_bind_interpreter_paths(store);
    }
    for (int i = 0; i < NATIVE_PROCESS_MAX; i++)
        if (store->processes[i].used && store->processes[i].pid == store->active_pid)
            store->processes[i].kernel = store->processes[i].capsule.kernel = store->kernel;
}

int native_store_keep_orphan(native_store *store,
                              waste_exec_engine *engine) {
    if (native_store_registry(store)->orphan_count == native_store_registry(store)->orphan_capacity) {
        int capacity = native_store_registry(store)->orphan_capacity ?
                       native_store_registry(store)->orphan_capacity * 2 : 16;
        waste_exec_engine **engines = realloc(
            native_store_registry(store)->orphan_engines, (size_t)capacity * sizeof(*engines));
        if (!engines) return 0;
        native_store_registry(store)->orphan_engines = engines;
        native_store_registry(store)->orphan_capacity = capacity;
    }
    native_process_capsule *capsule = native_store_active_capsule(store);
    if (capsule && capsule->initial_thread.module_count &&
        native_process_capsule_register_thread_engine(capsule, engine)) return 0;
    native_store_registry(store)->orphan_engines[native_store_registry(store)->orphan_count++] = engine;
    return 1;
}

static int native_module_visible(native_store *store, native_linked_module *module) {
    /* A shared canonical registration can outlive this child's unloaded
     * clone. Its null fork binding excludes it from discovery in this process
     * without removing or freeing the parent's still-live registration. */
    if (module->owner_pid && module->owner_pid != store->active_pid) return 0;
    waste_exec_engine *engine = native_store_process_engine(store, module->engine);
    if (!engine) return 0;
    native_process_capsule *capsule = native_store_active_capsule(store);
    for (uint32_t i = 0; capsule && i < capsule->loaded_library_count; i++)
        if (capsule->loaded_libraries[i].engine == engine)
            return native_store_library_bindable(store, &capsule->loaded_libraries[i]);
    return 1;
}

native_linked_module *native_registered_module(native_store *store, const char *name) {
    for (int i = native_store_registry(store)->module_count; i > 0; i--)
        if (native_module_visible(store, &native_store_registry(store)->modules[i - 1]) &&
            strcmp(native_store_registry(store)->modules[i - 1].registered, name) == 0)
            return &native_store_registry(store)->modules[i - 1];
    return NULL;
}

native_linked_module *native_selected_module(native_store *store, const char *id) {
    for (int i = native_store_registry(store)->module_count; i > 0; i--)
        if (native_module_visible(store, &native_store_registry(store)->modules[i - 1]) &&
            (!id || !id[0] || strcmp(native_store_registry(store)->modules[i - 1].id, id) == 0))
            return &native_store_registry(store)->modules[i - 1];
    return NULL;
}

waste_exec_engine *native_selected_engine(native_store *store, const char *id) {
    native_linked_module *module = native_selected_module(store, id);
    return module ? module->engine : NULL;
}

static int native_store_check_memory_limit(const exec_memory *memory,
                                           uint64_t new_linear_pages,
                                           uint64_t added_virtual_pages,
                                           uint64_t added_resident_pages,
                                           void *context) {
    native_store *store = (native_store *)context;
    const posix_kernel *kernel = store ? store->kernel : NULL;
    if (!kernel) return 0;
    return native_store_check_kernel_memory_limits(
        kernel, memory, 0, new_linear_pages,
        added_virtual_pages, added_resident_pages);
}

int native_store_add(native_store *store, waste_exec_engine *engine,
                     const wast_module *identity,
                     const wast_module *metadata) {
    for (uint32_t i = 0; i < engine->memory_count; i++)
        if (engine->owns_memories[i]) {
            engine->memories[i]->atomic_control = &store->execution_control;
            if (!engine->memories[i]->limit_check) {
                engine->memories[i]->limit_check = native_store_check_memory_limit;
                engine->memories[i]->limit_check_context = store;
            }
        }
    if (native_store_registry(store)->module_count == native_store_registry(store)->module_capacity) {
        int next_capacity = native_store_registry(store)->module_capacity ?
                            native_store_registry(store)->module_capacity * 2 : 16;
        native_linked_module *next = realloc(
            native_store_registry(store)->modules, (size_t)next_capacity * sizeof(*next));
        if (!next) return 0;
        native_store_registry(store)->modules = next;
        native_store_registry(store)->module_capacity = next_capacity;
    }
    native_process_capsule *capsule = native_store_active_capsule(store);
    if (capsule && capsule->initial_thread.module_count &&
        native_process_capsule_register_thread_engine(capsule, engine)) return 0;
    native_linked_module *linked = &native_store_registry(store)->modules[native_store_registry(store)->module_count++];
    memset(linked, 0, sizeof(*linked));
    linked->engine = engine;
    linked->module = metadata;
    if (capsule && capsule->handler.kind != NATIVE_PROCESS_HANDLER_NONE)
        linked->owner_pid = store->active_pid;
    if (identity) {
        snprintf(linked->id, sizeof(linked->id), "%s", identity->id);
        snprintf(linked->registered, sizeof(linked->registered), "%s",
                 identity->register_name);
    }
    return 1;
}

const wast_module *native_find_definition(const wast_script *script,
                                           int before_group,
                                           const char *id) {
    for (int i = before_group - 1; i >= 0; i--) {
        const wast_module *module = &script->groups[i].module;
        if (module->is_definition && strcmp(module->id, id) == 0)
            return module;
    }
    return NULL;
}

/* ---- module loading ---- */

enum {
    NATIVE_DYLINK_BINDING_MASK = 0x3,
    NATIVE_DYLINK_WEAK = 0x1,
    NATIVE_DYLINK_UNDEFINED = 0x10
};

static int native_read_dylink_name(wasm_reader *reader, const uint8_t **bytes,
                                  uint32_t *size) {
    return wasm_reader_read_u32(reader, size) &&
        wasm_reader_read_bytes(reader, *size, bytes) &&
        !memchr(*bytes, 0, *size) && valid_utf8(*bytes, *size);
}

static int native_store_read_symbol_name(wasm_reader *reader, char *name) {
    uint32_t size;
    const uint8_t *bytes;
    if (!native_read_dylink_name(reader, &bytes, &size) || size >= WAST_MAX_EXPORT_NAME) return 0;
    memcpy(name, bytes, size);
    name[size] = 0;
    return 1;
}

static int native_store_mark_weak_import(wasm_module *module, const char *name,
        const char *module_name) {
    if (!module) return 0;
    int bare = !strcmp(module_name, "env");
    int direct = 0;
    const char *got_module = NULL;
    for (uint32_t i = 0; bare && i < module->import_count; i++) {
        const wasm_import *import = &module->imports[i];
        if (import->kind == WASM_IMPORT_FUNCTION &&
            !strcmp(import->module, module_name) && !strcmp(import->name, name)) direct = 1;
    }
    for (uint32_t i = 0; i < module->import_count; i++) {
        wasm_import *import = &module->imports[i];
        if (strcmp(import->name, name)) continue;
        int exact = !strcmp(import->module, module_name);
        int got = import->kind == WASM_IMPORT_GLOBAL &&
            (!strcmp(import->module, "GOT.func") ||
             (!direct && !strcmp(import->module, "GOT.mem")));
        if (!exact && !(bare && got)) continue;
        if ((!got && import->kind != WASM_IMPORT_FUNCTION) || import->dylink_weak) return -1;
        if (bare && got) {
            if (got_module && strcmp(got_module, import->module)) return -1;
            got_module = import->module;
        }
        import->dylink_weak = 1;
    }
    return 0;
}

static int native_store_symbol_metadata(const uint8_t *bytes, size_t size,
        wasm_module *module, waste_exec_engine *engine) {
    if (!bytes || size < 8) return -1;
    wasm_reader input;
    wasm_reader_init(&input, bytes + 8, size - 8);
    int seen_imports = 0;
    while (wasm_reader_remaining(&input)) {
        uint8_t id; uint32_t length;
        wasm_reader section;
        if (!wasm_reader_read_u8(&input, &id) || !wasm_reader_read_u32(&input, &length) ||
            !wasm_reader_read_subreader(&input, length, &section)) return -1;
        if (id) continue;
        const uint8_t *name;
        if (!wasm_reader_read_u32(&section, &length) || !wasm_reader_read_bytes(&section, length, &name)) return -1;
        if (length != 8 || memcmp(name, "dylink.0", 8)) continue;
        while (wasm_reader_remaining(&section)) {
            uint8_t kind; wasm_reader info;
            if (!wasm_reader_read_u8(&section, &kind) || !wasm_reader_read_u32(&section, &length) ||
                !wasm_reader_read_subreader(&section, length, &info)) return -1;
            if (kind != 3 && kind != 4) continue; /* EXPORT_INFO / IMPORT_INFO */
            uint32_t count;
            if ((kind == 4 && seen_imports++) ||
                !wasm_reader_read_u32(&info, &count) ||
                (kind == 4 && count > WASM_MAX_IMPORTS) ||
                count > wasm_reader_remaining(&info) / (kind == 4 ? 3u : 2u)) return -1;
            for (uint32_t i = 0; i < count; i++) {
                uint32_t flags;
                if (kind == 4) {
                    char module_name[WAST_MAX_EXPORT_NAME], symbol[WAST_MAX_EXPORT_NAME];
                    if (!native_store_read_symbol_name(&info, module_name) ||
                        !native_store_read_symbol_name(&info, symbol) ||
                        !wasm_reader_read_u32(&info, &flags) || (flags & ~0x3ffu))
                        return -1;
                    if ((flags & (NATIVE_DYLINK_BINDING_MASK | NATIVE_DYLINK_UNDEFINED)) ==
                        (NATIVE_DYLINK_WEAK | NATIVE_DYLINK_UNDEFINED) &&
                        native_store_mark_weak_import(module, symbol, module_name))
                        return -1;
                    continue;
                }
                if (!wasm_reader_read_u32(&info, &length) || !wasm_reader_read_bytes(&info, length, &name) ||
                    !wasm_reader_read_u32(&info, &flags) || (flags & ~0x3ffu)) return -1;
                for (uint32_t j = 0; engine && j < engine->export_count; j++)
                    if (strlen(engine->exports[j].name) == length && !memcmp(engine->exports[j].name, name, length))
                        engine->exports[j].symbol_flags |= flags;
            }
            if (wasm_reader_remaining(&info)) return -1;
        }
    }
    return 0;
}

static uint32_t native_store_engine_memory_base(native_store *store,
                                                 waste_exec_engine *engine) {
    native_process_capsule *capsule = native_store_active_capsule(store);
    if (!capsule || !engine) return 0;
    for (uint32_t i = 0; i < capsule->loaded_library_count; i++) {
        waste_exec_engine *library = capsule->loaded_libraries[i].engine;
        if (library && (library == engine ||
            native_store_process_engine(store, library) == engine))
            return capsule->loaded_libraries[i].memory_base;
    }
    return 0;
}

static exec_status native_store_retain_relocation_owner(native_store *store,
        waste_exec_engine *consumer, waste_exec_engine *provider,
        exec_error *error) {
    native_library_load_context *context = &store->library_load_ctx;
    native_process_capsule *capsule = native_store_active_capsule(store);
    if (!context->active || !context->dependency_handles ||
        !context->dependency_count || !provider || provider == consumer ||
        !capsule) return EXEC_OK;

    for (uint32_t i = 0; i < capsule->loaded_library_count; i++) {
        native_loaded_library *library = &capsule->loaded_libraries[i];
        if (!library->engine ||
            (library->engine != provider &&
             native_store_process_engine(store, library->engine) != provider))
            continue;
        uint32_t handle = i + 1;
        for (uint8_t j = 0; j < *context->dependency_count; j++)
            if (context->dependency_handles[j] == handle) return EXEC_OK;
        if (!library->ref_count || library->failed || library->unloading)
            return exec_fail(error, EXEC_ERROR_NOT_FOUND,
                             "relocation provider is not available");
        if (*context->dependency_count >= NATIVE_LOADED_LIBRARY_MAX ||
            library->ref_count == UINT32_MAX)
            return exec_fail(error, EXEC_ERROR_RESOURCE,
                             "cannot retain relocation provider");
        library->ref_count++;
        context->dependency_handles[(*context->dependency_count)++] = handle;
        return EXEC_OK;
    }
    return EXEC_OK;
}

static int native_store_function_address(native_store *store,
                                         waste_exec_engine *owner,
                                         uint32_t function_index,
                                         uint32_t *address_out, int bounded,
                                         native_link_journal *journal) {
    native_process_capsule *capsule = native_store_active_capsule(store);
    exec_table *table = native_store_process_table(store);
    if (!table || (bounded && (table->is_64 || table->element_type != WASM_VALTYPE_FUNCREF))) return 0;
    for (uint64_t i = 1; i < table->size; i++) {
        if (table->elements[i].owner && native_store_process_engine(store,
                exec_clone_resolve(capsule->engine, table->elements[i].owner)) == owner &&
            table->elements[i].func_idx == function_index) {
            *address_out = (uint32_t)i;
            return 1;
        }
    }
    uint64_t slot = table->size ? table->size : 1;
    if (slot >= UINT32_MAX || slot + 1 > SIZE_MAX / sizeof(*table->elements) ||
        (table->has_max && slot + 1 > table->max_size)) return 0;
    if (journal && native_link_save_table(journal, table, NULL) != EXEC_OK) return 0;
    exec_table_element *elements = realloc(
        table->elements, (size_t)(slot + 1) * sizeof(*elements));
    if (!elements) return 0;
    table->elements = elements;
    memset(&table->elements[table->size], 0,
           (size_t)(slot + 1 - table->size) * sizeof(*elements));
    table->elements[slot].owner = owner;
    table->elements[slot].func_idx = function_index;
    table->elements[slot].type = WASM_VALTYPE_FUNCREF;
    table->elements[slot].dynamic_type = WASM_VALTYPE_FUNCREF;
    table->size = slot + 1;
    if (!table->has_max)
        table->max_size = table->size;
    *address_out = (uint32_t)slot;
    return 1;
}

int native_store_open_main_library(native_store *store) {
    native_process_capsule *capsule = store ? native_store_active_capsule(store) : NULL;
    if (!capsule || !capsule->engine) return -POSIX_EINVAL;
    if (capsule->loader_error.status != EXEC_OK) return -POSIX_ENOEXEC;
    if (capsule->main_library_refs == UINT32_MAX) return -POSIX_EOVERFLOW;
    capsule->main_library_refs++;
    return (int)NATIVE_DL_MAIN_HANDLE;
}

int native_store_close_main_library(native_store *store) {
    native_process_capsule *capsule = store ? native_store_active_capsule(store) : NULL;
    if (!capsule || !capsule->main_library_refs) return -POSIX_EINVAL;
    capsule->main_library_refs--;
    return 0;
}

static int native_store_symbol_in_engine(native_store *store, waste_exec_engine *engine,
        const char *name, uint32_t *address) {
    if (!engine) return -POSIX_ENOENT;
    native_process_capsule *capsule = native_store_active_capsule(store);
    for (uint32_t i = 0; i < capsule->loaded_library_count; i++)
        if (capsule->loaded_libraries[i].engine == engine && capsule->loaded_libraries[i].failed)
            return -POSIX_ENOENT;
    uint32_t flags = 0;
    for (uint32_t i = 0; i < engine->export_count; i++)
        if (!strcmp(engine->exports[i].name, name)) { flags = engine->exports[i].symbol_flags; break; }
    if ((flags & 0x14u) || (flags & 3u) == 2u) return -POSIX_ENOENT; /* hidden, undefined, local */
    if (flags & 0x100u) return -POSIX_ENOSYS; /* Dynamic TLS addresses need their own admission path. */
    uint32_t function = 0;
    if (exec_find_export(engine, name, &function, NULL) == EXEC_OK) {
        if (function < engine->import_func_count &&
            engine->function_imports[function].function == native_missing_weak_call)
            return -POSIX_ENOENT;
        return native_store_function_address(store, engine, function, address, 1, NULL) ? 0 : -POSIX_ENOMEM;
    }
    exec_global *global = NULL;
    if (exec_find_export_global(engine, name, &global, NULL) != EXEC_OK || !global)
        return -POSIX_ENOENT;
    if (global->value.type != WASM_VALTYPE_I32 || global->mutable_) return -POSIX_ENOEXEC;
    uint64_t value = (flags & 0x200u ? 0 : (uint64_t)native_store_engine_memory_base(store, engine)) +
                     (uint32_t)global->value.i32;
    if (value > UINT32_MAX) return -POSIX_EOVERFLOW;
    *address = (uint32_t)value;
    return 0;
}

static native_loaded_library *native_store_engine_library(native_store *store,
                                         native_process_capsule *capsule,
                                         waste_exec_engine *engine) {
    if (!capsule || !engine) return NULL;
    for (uint32_t i = 0; i < capsule->loaded_library_count; i++) {
        native_loaded_library *library = &capsule->loaded_libraries[i];
        if (!library->engine) continue;
        if (library->engine == engine ||
            native_store_process_engine(store, library->engine) == engine)
            return library;
    }
    return NULL;
}

static void native_store_record_executable_provider(native_store *store,
        native_executable_link *link, waste_exec_engine *engine) {
    if (!link || !engine) return;
    native_process_capsule *capsule = native_store_active_capsule(store);
    native_loaded_library *lib = native_store_engine_library(store, capsule, engine);
    if (lib) link->providers |= UINT32_C(1) << (lib - capsule->loaded_libraries);
}

static exec_status native_store_adopt_executable_providers(native_store *store,
        const native_executable_link *link, exec_error *error) {
    native_process_capsule *capsule = native_store_active_capsule(store);
    for (uint32_t i = 0; i < capsule->loaded_library_count; i++) {
        uint32_t bit = UINT32_C(1) << i;
        if (!(link->providers & bit)) continue;
        const native_loaded_library *lib = &capsule->loaded_libraries[i];
        if (!native_store_library_bindable(store, lib) || !lib->ref_count || lib->unloading)
            return exec_fail(error, EXEC_ERROR_NOT_FOUND, "executable provider is unavailable");
        if (!lib->executable_owner && !(link->new_refs & bit) && lib->ref_count == UINT32_MAX)
            return exec_fail(error, EXEC_ERROR_RESOURCE, "cannot retain executable provider");
    }
    for (uint32_t i = 0; i < capsule->loaded_library_count; i++) {
        uint32_t bit = UINT32_C(1) << i;
        if (!(link->providers & bit)) continue;
        native_loaded_library *lib = &capsule->loaded_libraries[i];
        if (!lib->executable_owner && !(link->new_refs & bit)) lib->ref_count++;
        lib->executable_owner = 1;
    }
    return EXEC_OK;
}

static int native_store_collect_library_scope(native_process_capsule *capsule,
        const uint32_t *roots, uint32_t root_count, uint32_t *queue, uint32_t *count_out) {
    uint8_t seen[NATIVE_LOADED_LIBRARY_MAX] = {0};
    uint32_t next = 0, count = 0;
    for (uint32_t i = 0; i < root_count; i++) {
        uint32_t handle = roots[i];
        if (!handle || handle > capsule->loaded_library_count ||
            handle > NATIVE_LOADED_LIBRARY_MAX) return -POSIX_EINVAL;
        if (seen[handle - 1]) continue;
        queue[count++] = handle;
        seen[handle - 1] = 1;
    }
    while (next < count) {
        native_loaded_library *library = &capsule->loaded_libraries[queue[next++] - 1];
        if (!library->engine || !library->ref_count || library->failed)
            return -POSIX_ENOEXEC;
        if (library->unloading) return -POSIX_EBUSY;
        if (library->dependency_count > NATIVE_LOADED_LIBRARY_MAX ||
            library->scope_dependency_count > library->dependency_count) return -POSIX_ENOEXEC;
        for (uint32_t i = 0; i < library->scope_dependency_count; i++) {
            uint32_t dependency = library->dependency_handles[i];
            if (!dependency || dependency > capsule->loaded_library_count ||
                dependency > NATIVE_LOADED_LIBRARY_MAX) return -POSIX_ENOEXEC;
            if (seen[dependency - 1]) continue;
            if (count == NATIVE_LOADED_LIBRARY_MAX) return -POSIX_ENOEXEC;
            seen[dependency - 1] = 1;
            queue[count++] = dependency;
        }
    }
    *count_out = count;
    return 0;
}

static int native_store_publish_library_scope(native_process_capsule *capsule,
        const uint32_t *roots, uint32_t root_count) {
    uint32_t queue[NATIVE_LOADED_LIBRARY_MAX], count = 0;
    int result = native_store_collect_library_scope(capsule, roots, root_count, queue, &count);
    if (result) return result;
    uint32_t last_order = 0, additions = 0;
    for (uint32_t i = 0; i < capsule->loaded_library_count; i++) {
        native_loaded_library *library = &capsule->loaded_libraries[i];
        if (library->engine && library->global_scope && library->global_order > last_order)
            last_order = library->global_order;
    }
    for (uint32_t i = 0; i < count; i++)
        additions += !capsule->loaded_libraries[queue[i] - 1].global_scope;
    if (additions > UINT32_MAX - last_order) return -POSIX_EOVERFLOW;
    /* Commit the fully validated group's new members in breadth-first order.
     * Physical registration is dependency-first and is not a search scope.
     * Existing global groups retain precedence, including shared subtrees. */
    for (uint32_t i = 0; i < count; i++) {
        native_loaded_library *library = &capsule->loaded_libraries[queue[i] - 1];
        if (library->global_scope) continue;
        library->global_order = ++last_order;
        library->global_scope = 1;
    }
    return 0;
}

static int native_store_promote_library(native_process_capsule *capsule, uint32_t handle) {
    return native_store_publish_library_scope(capsule, &handle, 1);
}

typedef int (*native_symbol_visitor)(native_store *, waste_exec_engine *, void *);

/* One ordered process scope for public lookup and PIC relocation. */
static int native_store_visit_global_scope(native_store *store,
        native_symbol_visitor visit, void *context) {
    native_process_capsule *capsule = native_store_active_capsule(store);
    if (!capsule) return -POSIX_EINVAL;
    int result = visit(store, capsule->engine, context);
    if (result != -POSIX_ENOENT) return result;
    native_module_registry *registry = native_store_registry(store);
    waste_exec_engine *global_engines[NATIVE_LOADED_LIBRARY_MAX];
    uint32_t global_orders[NATIVE_LOADED_LIBRARY_MAX], global_count = 0;
    for (int i = 0; i < registry->module_count; i++) {
        native_linked_module *module = &registry->modules[i];
        if (module->owner_pid && module->owner_pid != store->active_pid) continue;
        waste_exec_engine *engine = native_store_process_engine(store, module->engine);
        if (!engine || engine == capsule->engine) continue;
        native_loaded_library *library = native_store_engine_library(store, capsule, engine);
        if (library) {
            if (!library->global_scope || !library->ref_count || library->failed) continue;
            if (!library->global_order || global_count == NATIVE_LOADED_LIBRARY_MAX)
                return -POSIX_ENOEXEC;
            uint32_t at = global_count++;
            while (at && global_orders[at - 1] > library->global_order) {
                global_orders[at] = global_orders[at - 1];
                global_engines[at] = global_engines[at - 1];
                at--;
            }
            global_orders[at] = library->global_order;
            global_engines[at] = engine;
            continue;
        }
        /* Startup/runtime providers retain their registration order before
         * dynamically published groups. Registry membership also excludes an
         * importer already unpublished during yielding dependency teardown. */
        result = visit(store, engine, context);
        if (result != -POSIX_ENOENT) return result;
    }
    for (uint32_t i = 0; i < global_count; i++) {
        result = visit(store, global_engines[i], context);
        if (result != -POSIX_ENOENT) return result;
    }
    return -POSIX_ENOENT;
}

typedef struct { const char *name; uint32_t *address; } native_symbol_query;
static int native_store_visit_symbol(native_store *store, waste_exec_engine *engine, void *context) {
    native_symbol_query *query = context;
    return native_store_symbol_in_engine(store, engine, query->name, query->address);
}

typedef struct {
    const char *name;
    uint8_t kind, allow_private;
    const waste_exec_engine *exclude;
    waste_exec_engine *owner;
    exec_global *global;
    uint32_t function, flags;
} native_relocation_symbol;

static const exec_export *native_store_named_export(waste_exec_engine *engine, const char *name) {
    if (engine)
        for (uint32_t i = 0; i < engine->export_count; i++)
            if (!strcmp(engine->exports[i].name, name)) return &engine->exports[i];
    return NULL;
}

static int native_store_visit_relocation(native_store *store,
        waste_exec_engine *engine, void *context) {
    (void)store;
    native_relocation_symbol *symbol = context;
    if (engine == symbol->exclude) return -POSIX_ENOENT;
    const exec_export *entry = native_store_named_export(engine, symbol->name);
    if (!entry || (entry->symbol_flags & 0x10u)) return -POSIX_ENOENT;
    if (entry->kind == WASM_IMPORT_FUNCTION && entry->index < engine->import_func_count) {
        exec_host_func function = engine->function_imports[entry->index].function;
        if (function == native_unbound_pic_call || function == native_missing_weak_call)
            return -POSIX_ENOENT;
    }
    if (!symbol->allow_private &&
        ((entry->symbol_flags & 4u) || (entry->symbol_flags & 3u) == 2u)) return -POSIX_ENOENT;
    if (entry->symbol_flags & 0x100u) return -POSIX_ENOSYS;
    if (entry->kind != symbol->kind) return -POSIX_ENOEXEC;
    exec_global *global = NULL;
    uint32_t function = 0;
    if (symbol->kind == WASM_IMPORT_GLOBAL) {
        if (exec_find_export_global(engine, symbol->name, &global, NULL) != EXEC_OK ||
            !global || global->mutable_ || global->value.type != WASM_VALTYPE_I32)
            return -POSIX_ENOEXEC;
    } else if (exec_find_export(engine, symbol->name, &function, NULL) != EXEC_OK) {
        return -POSIX_ENOEXEC;
    }
    symbol->owner = engine;
    symbol->global = global;
    symbol->function = function;
    symbol->flags = entry->symbol_flags;
    return 0;
}

static int native_store_visit_relocation_scope(native_store *store,
        native_process_capsule *capsule, const uint32_t *handles, uint32_t length,
        native_relocation_symbol *symbol) {
    uint32_t queue[NATIVE_LOADED_LIBRARY_MAX], count = 0;
    int status = native_store_collect_library_scope(capsule, handles, length, queue, &count);
    if (status) return status == -POSIX_EINVAL ? -POSIX_ENOEXEC : status;
    for (uint32_t i = 0; i < count; i++) {
        int result = native_store_visit_relocation(store, capsule->loaded_libraries[queue[i] - 1].engine, symbol);
        if (result != -POSIX_ENOENT) return result;
    }
    return -POSIX_ENOENT;
}

static int native_store_resolve_relocation(native_store *store, waste_exec_engine *self,
        native_relocation_symbol *symbol) {
    const exec_export *own = native_store_named_export(self, symbol->name);
    /* Hidden/local definitions bind internally even when an earlier global
     * owner exports the same name. Undefined entries are never definitions. */
    if (own && ((own->symbol_flags & 4u) || (own->symbol_flags & 3u) == 2u)) {
        symbol->allow_private = 1;
        int result = native_store_visit_relocation(store, self, symbol);
        if (result != -POSIX_ENOENT) return result;
    }
    symbol->allow_private = 0;
    native_process_capsule *capsule = native_store_active_capsule(store);
    native_library_group_plan *plan = store->library_group_plan;
    native_executable_startup *startup = plan && plan->capsule == capsule ? plan->startup : NULL;
    if (startup) {
        int result = native_store_visit_relocation(store, startup->engine, symbol);
        if (result != -POSIX_ENOENT) return result;
    }
    int result = native_store_visit_global_scope(store, native_store_visit_relocation, symbol);
    if (result != -POSIX_ENOENT) return result;
    if (startup) {
        result = native_store_visit_relocation_scope(store, capsule, startup->handles,
                                                     startup->source.dependency_count, symbol);
        if (result != -POSIX_ENOENT) return result;
    }
    symbol->allow_private = 1;
    result = native_store_visit_relocation(store, self, symbol);
    if (result != -POSIX_ENOENT) return result;
    symbol->allow_private = 0;
    if (startup) return -POSIX_ENOENT;

    native_library_load_context *context = &store->library_load_ctx;
    if (!context->active || !context->dependency_count || !context->dependency_handles)
        return -POSIX_ENOENT;
    if (*context->dependency_count > NATIVE_LOADED_LIBRARY_MAX ||
        context->scope_dependency_count > *context->dependency_count) return -POSIX_ENOEXEC;
    result = native_store_visit_relocation_scope(store, capsule, context->dependency_handles,
                                                 context->scope_dependency_count, symbol);
    if (result != -POSIX_ENOENT) return result;
    if (!plan || plan->capsule != capsule || !plan->sources[0].handle)
        return -POSIX_ENOENT;
    /* Keep the established consumer scope first. Forward references may
     * then use the root and its breadth-first declared dependency closure. */
    uint32_t root = plan->sources[0].handle;
    return native_store_visit_relocation_scope(store, capsule, &root, 1, symbol);
}

static int native_store_symbol_in_dependencies(native_store *store,
        native_process_capsule *capsule, uint32_t handle,
        const char *symbol, uint32_t *address) {
    /* Stable slots preserve direct dependency order across fork. Enqueue on
     * first visit so diamonds and even malformed cycles remain bounded. This
     * scope includes local dependencies but never unrelated global modules. */
    uint32_t queue[NATIVE_LOADED_LIBRARY_MAX];
    uint8_t seen[NATIVE_LOADED_LIBRARY_MAX] = {0};
    uint32_t next = 0, count = 1;
    if (!handle || handle > NATIVE_LOADED_LIBRARY_MAX) return -POSIX_EINVAL;
    queue[0] = handle;
    seen[handle - 1] = 1;
    while (next < count) {
        native_loaded_library *library = &capsule->loaded_libraries[queue[next++] - 1];
        if (!library->engine || !library->ref_count || library->failed)
            return -POSIX_ENOEXEC;
        int result = native_store_symbol_in_engine(store, library->engine, symbol, address);
        if (result != -POSIX_ENOENT) return result;
        if (library->dependency_count > NATIVE_LOADED_LIBRARY_MAX ||
            library->scope_dependency_count > library->dependency_count) return -POSIX_ENOEXEC;
        for (uint32_t i = 0; i < library->scope_dependency_count; i++) {
            uint32_t dependency = library->dependency_handles[i];
            if (!dependency || dependency > capsule->loaded_library_count ||
                dependency > NATIVE_LOADED_LIBRARY_MAX) return -POSIX_ENOEXEC;
            if (seen[dependency - 1]) continue;
            if (count == NATIVE_LOADED_LIBRARY_MAX) return -POSIX_ENOEXEC;
            seen[dependency - 1] = 1;
            queue[count++] = dependency;
        }
    }
    return -POSIX_ENOENT;
}

int native_store_lookup_symbol(native_store *store, uint32_t handle,
        const char *name, size_t length, uint32_t *address) {
    native_process_capsule *capsule = store ? native_store_active_capsule(store) : NULL;
    if (!capsule || !capsule->engine || !name || !address || !length ||
        length >= WAST_MAX_EXPORT_NAME || memchr(name, 0, length)) return -POSIX_EINVAL;
    if (capsule->loader_error.status != EXEC_OK) return -POSIX_ENOEXEC;
    char symbol[WAST_MAX_EXPORT_NAME];
    memcpy(symbol, name, length); symbol[length] = 0;
    if (handle && handle != NATIVE_DL_MAIN_HANDLE) {
        if (handle > capsule->loaded_library_count) return -POSIX_EINVAL;
        native_loaded_library *library = &capsule->loaded_libraries[handle - 1];
        if (!library->engine || !library->ref_count || library->failed || library->staged)
            return -POSIX_EINVAL;
        return native_store_symbol_in_dependencies(store, capsule, handle, symbol, address);
    }
    if (handle == NATIVE_DL_MAIN_HANDLE && !capsule->main_library_refs) return -POSIX_EINVAL;
    native_symbol_query query = {symbol, address};
    return native_store_visit_global_scope(store, native_store_visit_symbol, &query);
}

static exec_status native_store_table_capacity(const exec_table *table,
        uint64_t minimum, exec_error *error) {
    if (!table || minimum > UINT32_MAX || minimum > SIZE_MAX / sizeof(*table->elements))
        return exec_fail(error, EXEC_ERROR_RESOURCE,
                         "function table size exceeds addressable capacity");
    if (table->has_max && minimum > table->max_size)
        return exec_fail(error, EXEC_ERROR_RESOURCE,
                         "function table maximum exceeded");
    return EXEC_OK;
}

static exec_status native_store_grow_table(exec_table *table,
                                           uint64_t minimum,
                                           exec_error *error) {
    exec_table_element *elements;
    exec_status capacity = native_store_table_capacity(table, minimum, error);
    if (capacity != EXEC_OK) return capacity;
    if (table->size >= minimum) return EXEC_OK;
    elements = realloc(table->elements,
                       (size_t)minimum * sizeof(*elements));
    if (!elements)
        return exec_fail(error, EXEC_ERROR_RESOURCE,
                         "cannot grow the function table");
    memset(&elements[table->size], 0,
           (size_t)(minimum - table->size) * sizeof(*elements));
    table->elements = elements;
    table->size = minimum;
    if (!table->has_max)
        table->max_size = minimum;
    return EXEC_OK;
}

static int native_store_find_imported_function_symbol(
        const wasm_module *decoded, const char *name, int env_only,
        uint32_t *index_out) {
    uint32_t function_index = 0;
    if (!decoded || !name || !index_out) return 0;
    for (uint32_t i = 0; i < decoded->import_count; i++) {
        const wasm_import *request = &decoded->imports[i];
        if (request->kind != WASM_IMPORT_FUNCTION) continue;
        if ((!env_only || !strcmp(request->module, "env")) && !strcmp(request->name, name)) {
            *index_out = function_index;
            return 1;
        }
        function_index++;
    }
    return 0;
}

static int native_store_legacy_libc_alias(const char *name) {
    return !strcmp(name, "exit") || !strcmp(name, "atexit") ||
           !strcmp(name, "__cxa_atexit") || !strcmp(name, "__cxa_finalize");
}

static exec_status native_store_relocation_failure(exec_error *error, exec_status status,
        const char *reason, const wasm_import *request, int result) {
    exec_fail(error, status, reason);
    if (error)
        snprintf(error->message, sizeof(error->message), "%.64s: %.8s.%.160s (status %d)",
                 reason, request->module, request->name, result);
    return status;
}

static exec_status native_store_patch_got(native_store *store,
                                          const wasm_module *decoded,
                                          waste_exec_engine *engine,
                                          const native_library_group_source *source,
                                          native_executable_link *executable,
                                          native_link_journal *journal,
                                          exec_error *error) {
    uint32_t global_slot = 0;
    for (uint32_t i = 0; i < decoded->import_count; i++) {
        const wasm_import *request = &decoded->imports[i];
        if (request->kind != WASM_IMPORT_GLOBAL) continue;
        if (global_slot >= engine->import_global_count)
            return exec_fail(error, EXEC_ERROR_FORMAT, "invalid PIC global import slot");
        exec_global *got = engine->globals[global_slot++];
        int data = !strcmp(request->module, "GOT.mem");
        if (!data && strcmp(request->module, "GOT.func")) continue;
        native_relocation_symbol symbol = {
            .name = request->name,
            .kind = data ? WASM_IMPORT_GLOBAL : WASM_IMPORT_FUNCTION
        };
        int result = -POSIX_ENOENT;
        /* An address taken for the same bare C import must name its actual
         * call target, including the consumer wrapper for a host fallback. */
        for (native_pic_import *pending = source && !data ? source->pic_imports : NULL;
             got && pending; pending = pending->next) {
            if (strcmp(pending->binding->name, request->name)) continue;
            native_linked_func *binding = pending->binding;
            if (engine->function_imports[pending->function].function != native_missing_weak_call)
                symbol.owner = binding->engine ? binding->engine : engine;
            symbol.function = binding->engine ? binding->func_idx : pending->function;
            result = 0;
            break;
        }
        /* A legacy alias can select libc even if the default symbol scope
         * contains an earlier exporter. The GOT entry must follow the direct
         * import, including preferred host ABI adapters such as env.fcntl. */
        if (!data && got && result == -POSIX_ENOENT && (executable || source) &&
            (executable || request->dylink_weak || native_store_legacy_libc_alias(request->name) ||
             !strcmp(request->name, "fcntl")) &&
            native_store_find_imported_function_symbol(decoded, request->name, 1, &symbol.function)) {
            const exec_function_import *import = &engine->function_imports[symbol.function];
            if (import->function != native_missing_weak_call) symbol.owner = engine;
            if (import->function == native_linked_call) {
                const native_linked_func *binding = import->host_data;
                symbol.owner = binding->engine;
                symbol.function = binding->func_idx;
            }
            result = 0;
        }
        if (result)
            result = got ? native_store_resolve_relocation(store, engine, &symbol) : -POSIX_ENOEXEC;
        if (!data && !request->dylink_weak && result == -POSIX_ENOENT &&
            native_store_find_imported_function_symbol(decoded, request->name, 0, &symbol.function)) {
            /* Preserve an already typed direct host/module binding when it
             * has no exported symbol in the selected scope. */
            if (engine->function_imports[symbol.function].function != native_missing_weak_call)
                symbol.owner = engine;
            result = 0;
        }
        if (!symbol.owner && (result == 0 || result == -POSIX_ENOENT) && got && request->dylink_weak) {
            got->value.i32 = 0;
            if (!data) engine->imported_function_slots[global_slot - 1] = 0;
            continue;
        }
        if (!symbol.owner && !result) result = -POSIX_ENOENT;
        if (result) {
            exec_status status = result == -POSIX_ENOENT ? EXEC_ERROR_NOT_FOUND :
                result == -POSIX_ENOSYS ? EXEC_ERROR_UNSUPPORTED : EXEC_ERROR_FORMAT;
            return native_store_relocation_failure(error, status, "cannot resolve PIC relocation", request, result);
        }
        uint32_t address = 0;
        if (data) {
            uint64_t base = symbol.flags & 0x200u ? 0 :
                symbol.owner == engine && store->library_load_ctx.active ?
                    (uint32_t)store->library_load_ctx.memory_base_global.value.i32 :
                    native_store_engine_memory_base(store, symbol.owner);
            uint64_t value = base + (uint32_t)symbol.global->value.i32;
            if (value > UINT32_MAX)
                return native_store_relocation_failure(error, EXEC_ERROR_FORMAT,
                    "PIC data address overflows", request, -POSIX_EOVERFLOW);
            address = (uint32_t)value;
        }
        exec_status retained = native_store_retain_relocation_owner(store, engine, symbol.owner, error);
        if (retained != EXEC_OK) return retained;
        native_store_record_executable_provider(store, executable, symbol.owner);
        if (!data && !native_store_function_address(store, symbol.owner, symbol.function,
                                                     &address, 0, journal))
            return native_store_relocation_failure(error, EXEC_ERROR_RESOURCE,
                "cannot publish PIC function address", request, -POSIX_ENOMEM);
        got->value.type = WASM_VALTYPE_I32;
        got->value.i32 = (int32_t)address;
        if (!data) engine->imported_function_slots[global_slot - 1] = address;
    }
    return EXEC_OK;
}

static exec_status native_load_module_internal(native_store *store,
        const uint8_t *bytes, size_t size, native_library_group_source *source,
        native_executable_link *executable,
        native_link_journal *journal,
        waste_exec_engine **engine_out, exec_error *error) {
    wasm_module decoded;
    wasm_decode_error decode_error;
    size_t function_count = 0, global_count = 0, got_count = 0;
    size_t memory_count = 0, table_count = 0, tag_count = 0;
    const wasm_import *decoded_imports;
    uint32_t decoded_import_count;
    exec_status load_status = EXEC_OK;

    if (!store || !engine_out) {
        if (error) {
            error->status = EXEC_ERROR_FORMAT;
            snprintf(error->message, sizeof(error->message),
                     "invalid linker input");
        }
        return EXEC_ERROR_FORMAT;
    }
    *engine_out = NULL;
    if (wasm_decode_module(bytes, size, &decoded, &decode_error) !=
        WASM_DECODE_OK) {
        if (error) {
            error->status = EXEC_ERROR_FORMAT;
            snprintf(error->message, sizeof(error->message), "%s at byte %zu",
                     decode_error.message, decode_error.offset);
        }
        return EXEC_ERROR_FORMAT;
    }
    decoded_imports = decoded.imports;
    decoded_import_count = decoded.import_count;
    for (uint32_t i = 0; i < decoded_import_count; i++) {
        function_count += decoded_imports[i].kind == WASM_IMPORT_FUNCTION;
        table_count += decoded_imports[i].kind == WASM_IMPORT_TABLE;
        memory_count += decoded_imports[i].kind == WASM_IMPORT_MEMORY;
        global_count += decoded_imports[i].kind == WASM_IMPORT_GLOBAL;
        got_count += decoded_imports[i].kind == WASM_IMPORT_GLOBAL &&
            (!strcmp(decoded_imports[i].module, "GOT.func") ||
             !strcmp(decoded_imports[i].module, "GOT.mem") ||
             (store->library_load_ctx.active &&
              !strcmp(decoded_imports[i].module, "env") &&
              (!strcmp(decoded_imports[i].name, "__memory_base") ||
               !strcmp(decoded_imports[i].name, "__table_base"))));
        tag_count += decoded_imports[i].kind == WASM_IMPORT_TAG;
    }

    exec_host_import *functions = calloc(function_count ? function_count : 1,
                                          sizeof(*functions));
    exec_global_import *globals = calloc(global_count ? global_count : 1,
                                          sizeof(*globals));
    exec_memory_import *memories = calloc(memory_count ? memory_count : 1,
                                           sizeof(*memories));
    exec_table_import *tables = calloc(table_count ? table_count : 1,
                                        sizeof(*tables));
    exec_tag_import *tags = calloc(tag_count ? tag_count : 1, sizeof(*tags));
    native_call_block *call_block = calloc(1, sizeof(*call_block));
    if (call_block && function_count)
        call_block->calls = calloc(function_count, sizeof(*call_block->calls));
    if (call_block && got_count)
        call_block->got_globals = calloc(got_count, sizeof(*call_block->got_globals));
    if (!call_block ||
        (function_count && (!functions || !call_block->calls)) ||
        (got_count && !call_block->got_globals) ||
        (global_count && !globals) || (memory_count && !memories) ||
        (table_count && !tables) || (tag_count && !tags)) {
        free(functions); free(globals); free(memories); free(tables); free(tags);
        if (call_block) {
            free(call_block->calls); free(call_block->got_globals); free(call_block);
        }
        wasm_module_dispose(&decoded);
        if (error) {
            error->status = EXEC_ERROR_FORMAT;
            snprintf(error->message, sizeof(error->message),
                     "out of memory linking module");
        }
        return EXEC_ERROR_FORMAT;
    }

    int symbol_metadata = store->library_load_ctx.active || store->exec_preparing || executable;
    if (symbol_metadata && native_store_symbol_metadata(bytes, size, &decoded, NULL)) {
        exec_fail(error, EXEC_ERROR_FORMAT, "invalid dylink symbol metadata");
        goto fail;
    }
    size_t nf = 0, ng = 0, nm = 0, nt = 0, ntag = 0, ngot = 0;

    /* Resolve the declarations produced by the binary decoder for both WAT
     * output and literal binary modules. */
    for (uint32_t i = 0; i < decoded_import_count; i++) {
        const wasm_import *request = &decoded_imports[i];
        native_linked_module process_provider = {0};
        native_linked_module *provider = native_registered_module(
            store, request->module);
        native_loaded_library *loaded_provider =
            native_store_find_library(store, request->module);
        /* Older installed commands used env for libc exit functions. Resolve
         * these through the same process-local provider as named libc imports;
         * a raw fixture without libc retains only immediate env.exit. Explicit
         * WAST registrations continue to take precedence over this fallback. */
        if (!provider && !loaded_provider &&
            request->kind == WASM_IMPORT_FUNCTION &&
            strcmp(request->module, "env") == 0 &&
            native_store_legacy_libc_alias(request->name))
            loaded_provider = native_store_find_library(store, "libc");
        /* An explicit WAST (register ...) binding is the newest store
         * registration and must win over a same-named process DSO. The DSO
         * list is only a fallback for process providers missing a linked
         * module entry; otherwise Bash's libc would shadow a test's provider. */
        if (!provider && native_store_library_bindable(store, loaded_provider)) {
            process_provider.engine = loaded_provider->engine;
            provider = &process_provider;
        }
        waste_exec_engine *provider_engine = provider ?
            native_store_process_engine(store, provider->engine) : NULL;
        if (request->kind == WASM_IMPORT_FUNCTION) {
            native_host_binding host_binding = {0};
            int host_resolved = store->host_resolver &&
                store->host_resolver(request->module, request->name,
                                     store->host_context, &host_binding);
            functions[nf].module = request->module;
            functions[nf].name = request->name;
            if (!provider && (store->library_load_ctx.active || (executable && (executable->pic || got_count))) &&
                !strcmp(request->module, "env") &&
                (!host_resolved || !host_binding.prefer_over_module)) {
                if (source) {
                    native_pic_import *pending = calloc(1, sizeof(*pending));
                    if (!pending) {
                        load_status = exec_fail(error, EXEC_ERROR_RESOURCE,
                                                "cannot record pending PIC function import");
                        goto fail;
                    }
                    pending->function = (uint32_t)nf;
                    pending->binding = &call_block->calls[nf];
                    pending->weak = request->dylink_weak;
                    if (host_resolved) pending->fallback = host_binding;
                    snprintf(pending->binding->module, sizeof(pending->binding->module),
                             "%s", request->module);
                    snprintf(pending->binding->name, sizeof(pending->binding->name),
                             "%s", request->name);
                    pending->next = source->pic_imports;
                    source->pic_imports = pending;
                    functions[nf++].function = native_unbound_pic_call;
                    continue;
                }
                native_relocation_symbol symbol = {.name = request->name, .kind = WASM_IMPORT_FUNCTION};
                int scoped = native_store_resolve_relocation(store, NULL, &symbol);
                if (!scoped) {
                    /* PIC's bare env imports are C symbol references. Keep
                     * explicit module namespaces and preferred host ABIs as
                     * separate bindings; instantiate checks the actual type. */
                    process_provider.engine = symbol.owner;
                    provider = &process_provider;
                    provider_engine = symbol.owner;
                    exec_status retained = native_store_retain_relocation_owner(store, NULL, symbol.owner, error);
                    if (retained != EXEC_OK) goto fail;
                } else if (scoped != -POSIX_ENOENT) {
                    native_store_relocation_failure(error,
                        scoped == -POSIX_ENOSYS ? EXEC_ERROR_UNSUPPORTED : EXEC_ERROR_FORMAT,
                        "cannot resolve PIC function import", request, scoped);
                    goto fail;
                }
            }
            if (!provider && strcmp(request->module, "spectest") == 0 &&
                native_spectest_has_function(request->name)) {
                functions[nf].function = native_spectest_noop;
            } else if (host_resolved &&
                       (!provider || host_binding.prefer_over_module)) {
                functions[nf].function = host_binding.function;
                functions[nf].host_data = host_binding.host_data;
                functions[nf].control = host_binding.control;
                functions[nf].scalar_signature = host_binding.scalar_signature;
            } else if (provider) {
                uint32_t index = 0, type_index = 0;
                exec_status status = exec_find_export(
                    provider_engine, request->name, &index, error);
                if (status != EXEC_OK && host_resolved) {
                    functions[nf].function = host_binding.function;
                    functions[nf].host_data = host_binding.host_data;
                    functions[nf].control = host_binding.control;
                    functions[nf].scalar_signature = host_binding.scalar_signature;
                    if (error) memset(error, 0, sizeof(*error));
                    nf++;
                    continue;
                }
                if (status == EXEC_ERROR_NOT_FOUND && request->dylink_weak &&
                    !native_store_named_export(provider_engine, request->name)) {
                    functions[nf++].function = native_missing_weak_call;
                    if (error) memset(error, 0, sizeof(*error));
                    continue;
                }
                if (status != EXEC_OK) {
                    if (error) {
                        error->status = EXEC_ERROR_NOT_FOUND;
                        snprintf(error->message, sizeof(error->message),
                                 "unresolved function import %.96s.%.96s",
                                 request->module, request->name);
                    }
                    goto fail;
                }
                status = exec_get_func_type_index(
                    provider_engine, index, &type_index, error);
                if (status != EXEC_OK) goto fail;
                call_block->calls[nf].engine = provider_engine;
                call_block->calls[nf].func_idx = index;
                snprintf(call_block->calls[nf].module,
                         sizeof(call_block->calls[nf].module), "%s",
                         request->module);
                snprintf(call_block->calls[nf].name,
                         sizeof(call_block->calls[nf].name), "%s",
                         request->name);
                functions[nf].function = native_linked_call;
                functions[nf].control = EXEC_HOST_CONTROL_GUEST_CALL;
                functions[nf].host_data = &call_block->calls[nf];
                functions[nf].type_owner = provider_engine;
                functions[nf].type_index = type_index;
                functions[nf].has_wasm_type = 1;
                native_store_record_executable_provider(store, executable, provider_engine);
            }
            if (!functions[nf].function && request->dylink_weak)
                functions[nf].function = native_missing_weak_call;
            if (!functions[nf].function) {
                if (error) {
                    error->status = EXEC_ERROR_NOT_FOUND;
                    snprintf(error->message, sizeof(error->message),
                             "unresolved function import %.96s.%.96s",
                             request->module, request->name);
                }
                goto fail;
            }
            nf++;
        } else if (request->kind == WASM_IMPORT_TABLE) {
            exec_table *value = NULL;
            if (!provider && strcmp(request->module, "spectest") == 0) {
                if (strcmp(request->name, "table") == 0)
                    value = &store->spectest_table;
                else if (strcmp(request->name, "table64") == 0)
                    value = &store->spectest_table64;
            }
            if (strcmp(request->module, "env") == 0 &&
                strcmp(request->name, "__indirect_function_table") == 0) {
                native_process_capsule *capsule =
                    native_store_active_capsule(store);
                if (capsule && capsule->engine &&
                    capsule->engine->table_count)
                    value = capsule->engine->tables[0];
                if (!value) {
                    native_linked_module *runtime =
                        native_registered_module(store, "waste-runtime");
                    exec_error ignored = {0};
                if (runtime)
                        (void)exec_find_export_table(
                            native_store_process_engine(store,
                                runtime->engine), "table", &value, &ignored);
                }
            }
            if (value) provider_engine = NULL;
            if (!value && provider && exec_find_export_table(
                    provider_engine, request->name, &value, error) != EXEC_OK) {
                if (error) {
                    error->status = EXEC_ERROR_NOT_FOUND;
                    snprintf(error->message, sizeof(error->message),
                             "unresolved table import %.96s.%.96s",
                             request->module, request->name);
                }
                goto fail;
            }
            if (!value) {
                if (error) {
                    error->status = EXEC_ERROR_NOT_FOUND;
                    snprintf(error->message, sizeof(error->message),
                             "unresolved table import %.96s.%.96s",
                             request->module, request->name);
                }
                goto fail;
            }
            /* The shared-library loader coordinates table sizing across
             * executables that import `env.__indirect_function_table` from
             * `waste-runtime`.  Growing an arbitrary imported table before
             * wasm_load's spec-conformant limit check would mask
             * incompatible imports (e.g. assert_unlinkable with a larger
             * minimum than the exporter declares).  Restrict the grow to
             * the shared runtime table. */
            if (value->size < request->descriptor.table.limits.minimum &&
                strcmp(request->module, "env") == 0 &&
                strcmp(request->name, "__indirect_function_table") == 0 &&
                ((journal && native_link_save_table(journal, value, error) != EXEC_OK) ||
                 native_store_grow_table(
                    value, request->descriptor.table.limits.minimum,
                    error) != EXEC_OK))
                goto fail;
            tables[nt++] = (exec_table_import){request->module,
                                               request->name, value};
        } else if (request->kind == WASM_IMPORT_MEMORY) {
            exec_memory *value = provider ? NULL :
                (strcmp(request->module, "spectest") == 0 &&
                 strcmp(request->name, "memory") == 0 ?
                 &store->spectest_memory : NULL);
            if (strcmp(request->module, "env") == 0 &&
                strcmp(request->name, "memory") == 0) {
                native_process_capsule *capsule =
                    native_store_active_capsule(store);
                if (capsule && capsule->engine)
                    value = capsule->engine->memory;
                if (!value) {
                    native_linked_module *runtime =
                        native_registered_module(store, "waste-runtime");
                    exec_error ignored = {0};
                if (runtime)
                        (void)exec_find_export_memory(
                            native_store_process_engine(store,
                                runtime->engine), "memory", &value, &ignored);
                }
            }
            if (value) provider_engine = NULL;
            if (!value && provider && exec_find_export_memory(
                    provider_engine, request->name, &value, error) != EXEC_OK) {
                if (error) {
                    error->status = EXEC_ERROR_NOT_FOUND;
                    snprintf(error->message, sizeof(error->message),
                             "unresolved memory import %.96s.%.96s",
                             request->module, request->name);
                }
                goto fail;
            }
            if (!value) {
                if (error) {
                    error->status = EXEC_ERROR_NOT_FOUND;
                    snprintf(error->message, sizeof(error->message),
                             "unresolved memory import %.96s.%.96s",
                             request->module, request->name);
                }
                goto fail;
            }
            /* A process memory reserves a sparse virtual address space in
             * memory->pages, while linear_pages remains the Wasm-visible
             * memory size.  Executables linked with --import-memory may
             * require a larger initial linear memory than the runtime image
             * that owns the address space.  Grow the linear mapping before
             * wasm_load_module validates the import and applies data
             * segments. */
            if (value->process_virtual_memory &&
                value->linear_pages < request->descriptor.memory.limits.minimum) {
                if (journal && native_link_save_memory(journal, value, error) != EXEC_OK)
                    goto fail;
                exec_status resize_status = exec_memory_resize_pages(
                    value, request->descriptor.memory.limits.minimum, error);
                if (resize_status != EXEC_OK) goto fail;
            }
            memories[nm++] = (exec_memory_import){request->module,
                                                  request->name, value};
        } else if (request->kind == WASM_IMPORT_GLOBAL) {
            exec_global *value = NULL;
            /* PIC shared library globals: __memory_base, __table_base, and
             * __stack_pointer are provided by the library load context. */
            if (store->library_load_ctx.active &&
                strcmp(request->module, "env") == 0) {
                /* Each DSO owns its relocation bases. The transient load
                 * context is overwritten when the next library is loaded. */
                if (strcmp(request->name, "__memory_base") == 0) {
                    value = &call_block->got_globals[ngot++];
                    *value = store->library_load_ctx.memory_base_global;
                } else if (strcmp(request->name, "__table_base") == 0) {
                    value = &call_block->got_globals[ngot++];
                    *value = store->library_load_ctx.table_base_global;
                }
                else if (strcmp(request->name, "__stack_pointer") == 0)
                    value = store->library_load_ctx.stack_pointer;
            }
            if (!value && strcmp(request->module, "env") == 0 &&
                strcmp(request->name, "__stack_pointer") == 0) {
                native_linked_module *runtime = native_registered_module(store, "waste-runtime");
                exec_error ignored = {0};
                if (runtime)
                    (void)exec_find_export_global(native_store_process_engine(
                        store, runtime->engine), request->name, &value, &ignored);
            }
            /* GOT.func and GOT.mem globals are resolved as mutable i32
             * globals.  The loader fills them after instantiation. */
            if (!value && (strcmp(request->module, "GOT.func") == 0 ||
                           strcmp(request->module, "GOT.mem") == 0)) {
                if (source) source->has_got = 1;
                /* For now, unresolved GOT entries are provided as zero-
                 * initialized mutable globals.  The loader patches them
                 * after all libraries are instantiated. */
                exec_global *got = &call_block->got_globals[ngot++];
                got->value.type = WASM_VALTYPE_I32;
                got->value.i32 = 0;
                got->mutable_ = 1;
                value = got;
            }
            if (!value && !provider)
                value = strcmp(request->module, "spectest") == 0 ?
                    native_spectest_global(store, request->name) : NULL;
            if (value) provider_engine = NULL;
            if (!value && provider && exec_find_export_global(
                    provider_engine, request->name, &value, error) != EXEC_OK) {
                if (error) {
                    error->status = EXEC_ERROR_NOT_FOUND;
                    snprintf(error->message, sizeof(error->message),
                             "unresolved global import %.96s.%.96s",
                             request->module, request->name);
                }
                goto fail;
            }
            if (!value) {
                if (error) {
                    error->status = EXEC_ERROR_NOT_FOUND;
                    snprintf(error->message, sizeof(error->message),
                             "unresolved global import %.96s.%.96s",
                             request->module, request->name);
                }
                goto fail;
            }
            globals[ng++] = (exec_global_import){request->module,
                                                  request->name, value};
        } else if (request->kind == WASM_IMPORT_TAG) {
            exec_tag *value = NULL;
            if (provider && exec_find_export_tag(
                    provider_engine, request->name, &value, error) != EXEC_OK) {
                if (error) {
                    error->status = EXEC_ERROR_NOT_FOUND;
                    snprintf(error->message, sizeof(error->message),
                             "unresolved tag import %.96s.%.96s",
                             request->module, request->name);
                }
                goto fail;
            }
            if (!value) {
                if (error) {
                    error->status = EXEC_ERROR_NOT_FOUND;
                    snprintf(error->message, sizeof(error->message),
                             "unresolved tag import %.96s.%.96s",
                             request->module, request->name);
                }
                goto fail;
            }
            tags[ntag++] = (exec_tag_import){request->module,
                                              request->name, value};
        }
        if (request->kind != WASM_IMPORT_FUNCTION)
            native_store_record_executable_provider(store, executable, provider_engine);
    }

    {
        exec_imports imports = {
            .functions = functions, .function_count = nf,
            .globals = globals, .global_count = ng,
            .memories = memories, .memory_count = nm,
            .tables = tables, .table_count = nt,
            .tags = tags, .tag_count = ntag,
            .execution_control = &store->execution_control,
            .defer_start = journal || executable,
            .segment_context = journal,
            .before_data = journal ? native_link_before_data : NULL,
            .before_elements = journal ? native_link_save_table : NULL
        };
        load_status = wasm_instantiate_module(
            &decoded, &imports, engine_out, error);
        if (load_status != EXEC_OK && !*engine_out) {
            /* A yielding host import need not populate error.status. Preserve
             * the returned start status when disposing the partial instance;
             * otherwise failure cleanup can incorrectly return EXEC_OK. */
            if (error) error->status = load_status;
            goto fail;
        }
        /* wasm-ld uses GOT.mem/GOT.func imports for both shared objects and
         * position-independent executables.  Patch every instantiated
         * module; modules without GOT imports make this a no-op. */
        if (load_status == EXEC_OK) {
            for (uint32_t i = 0; i < (*engine_out)->import_func_count; i++) {
                exec_function_import *imp = &(*engine_out)->function_imports[i];
                if (imp->function == native_linked_call && imp->host_data) {
                    const native_linked_func *b = imp->host_data;
                    imp->linked_engine = b->engine;
                    imp->linked_func_idx = b->func_idx;
                    imp->linked_module = b->module;
                    imp->linked_name = b->name;
                }
            }
            if (symbol_metadata) (void)native_store_symbol_metadata(bytes, size, NULL, *engine_out);
            if (!source)
                load_status = native_store_patch_got(store, &decoded, *engine_out, NULL,
                                                     executable, journal, error);
            if (load_status != EXEC_OK) {
                if (!journal) native_store_clear_library_references(store, *engine_out);
                exec_free(*engine_out);
                *engine_out = NULL;
                goto fail;
            }
        }
    }
    free(functions); free(globals); free(memories); free(tables); free(tags);
    wasm_module_dispose(&decoded);
    if (function_count || got_count) {
        call_block->next = native_store_registry(store)->call_blocks;
        native_store_registry(store)->call_blocks = call_block;
    } else {
        free(call_block->calls);
        free(call_block->got_globals);
        free(call_block);
    }
    return load_status;

fail:
    free(functions); free(globals); free(memories); free(tables); free(tags);
    wasm_module_dispose(&decoded);
    free(call_block->calls); free(call_block->got_globals); free(call_block);
    return error ? error->status : EXEC_ERROR_FORMAT;
}

exec_status native_load_module(native_store *store, const wast_module *module,
        const uint8_t *bytes, size_t size, waste_exec_engine **engine_out,
        exec_error *error) {
    (void)module;
    return native_load_module_internal(store, bytes, size, NULL, NULL, NULL, engine_out, error);
}

/* ---- module encoding ---- */

uint8_t *encode_group_module(const wast_group *group, size_t *size_out,
                              char *error) {
    return encode_module_source(&group->module, &group->raw_module,
                                size_out, error);
}

uint8_t *encode_module_source(const wast_module *module,
                             const wast_raw_module *raw, size_t *size_out,
                             char *error) {
    if (raw->kind == WAST_RAW_BINARY) {
        size_t allocation = raw->length ? raw->length : 1;
        uint8_t *copy = malloc(allocation);
        if (!copy) {
            snprintf(error, 256, "out of memory copying binary module");
            return NULL;
        }
        if (raw->length)
            memcpy(copy, raw->bytes, raw->length);
        *size_out = raw->length;
        return copy;
    }
    if (raw->kind == WAST_RAW_QUOTE) {
        size_t length = raw->length;
        uint8_t *wasm = NULL;
        if (waste_wat_compile((const char *)raw->bytes, length,
                              &wasm, size_out,
                              error, 256) != 0)
            wasm = NULL;
        return wasm;
    }
    return wast_encode_module(module, size_out, error);
}

/* ---- shared library loading ---- */

#include "wasm/reader.h"

static int native_read_dylink(const uint8_t *bytes, size_t size,
                              native_dylink_info *info) {
    static const uint8_t header[] = {0,97,115,109,1,0,0,0};
    if (!bytes || !info || size < sizeof(header)) return -1;
    memset(info, 0, sizeof(*info));
    if (memcmp(bytes, header, sizeof(header))) return -1;
    wasm_reader reader;
    wasm_reader_init(&reader, bytes + sizeof(header), size - sizeof(header));
    int found = 0, memory_info = 0, target_info = 0;
    while (wasm_reader_remaining(&reader)) {
        uint8_t section_id; uint32_t length;
        wasm_reader section;
        if (!wasm_reader_read_u8(&reader, &section_id) ||
            !wasm_reader_read_u32(&reader, &length) ||
            !wasm_reader_read_subreader(&reader, length, &section)) return -1;
        if (section_id) continue;
        const uint8_t *name;
        if (!wasm_reader_read_u32(&section, &length) ||
            !wasm_reader_read_bytes(&section, length, &name)) return -1;
        if (length != 8 || memcmp(name, "dylink.0", 8)) continue;
        found = 1;
        while (wasm_reader_remaining(&section)) {
            uint8_t kind; wasm_reader sub;
            if (!wasm_reader_read_u8(&section, &kind) ||
                !wasm_reader_read_u32(&section, &length) ||
                !wasm_reader_read_subreader(&section, length, &sub)) return -1;
            if (kind == 1) {
                if (memory_info++ ||
                    !wasm_reader_read_u32(&sub, &info->memory_size) ||
                    !wasm_reader_read_u32(&sub, &info->memory_alignment) ||
                    !wasm_reader_read_u32(&sub, &info->table_size) ||
                    !wasm_reader_read_u32(&sub, &info->table_alignment) ||
                    info->memory_alignment >= 32 || info->table_alignment >= 32 ||
                    wasm_reader_remaining(&sub)) return -1;
            } else if (kind == 2) {
                uint32_t count;
                if (!wasm_reader_read_u32(&sub, &count) ||
                    count > NATIVE_LOADED_LIBRARY_MAX - info->needed_count) return -1;
                for (uint32_t i = 0; i < count; i++) {
                    if (!native_read_dylink_name(&sub, &name, &length) || !length ||
                        length >= NATIVE_EXEC_PATH_MAX) return -1;
                    info->needed_names[info->needed_count] = name;
                    info->needed_lengths[info->needed_count++] = length;
                }
                if (wasm_reader_remaining(&sub)) return -1;
            } else if (kind == 5) { /* RUNTIME_PATH */
                uint32_t count;
                if (!wasm_reader_read_u32(&sub, &count) || count > wasm_reader_remaining(&sub)) return -1;
                for (uint32_t i = 0; i < count; i++)
                    if (!native_read_dylink_name(&sub, &name, &length)) return -1;
                /* Profile-specific VFS roots define dependency lookup. */
                if (wasm_reader_remaining(&sub)) return -1;
            } else if (kind == 6) { /* TARGET_ARCH */
                if (target_info++ || !native_read_dylink_name(&sub, &name, &length) ||
                    length != 6 || wasm_reader_remaining(&sub)) return -1;
                if (!memcmp(name, "wasm64", 6)) info->target_wasm64 = 1;
                else if (memcmp(name, "wasm32", 6)) return -1;
            }
        }
    }
    return found;
}

int native_parse_dylink(const uint8_t *bytes, size_t size, native_dylink_info *info) {
    return native_read_dylink(bytes, size, info) > 0 ? 0 : -1;
}

int native_store_resolve_library(native_store *store, const char *name,
                                 char *path_out, size_t path_size) {
    if (!store || !name || !path_out || !path_size) return -POSIX_EINVAL;
    struct posix_kernel *kernel = store->kernel;
    if (!kernel) return -POSIX_ENOSYS;
    /* Shared-memory processes require a matching provider closure. Never
     * fall back to the legacy directory when that profile is incomplete. */
    native_process_capsule *capsule = native_store_active_capsule(store);
    int shared = capsule && capsule->engine && capsule->engine->memory && capsule->engine->memory->is_shared;
    const char *prefixes[] = {
        shared ? "/usr/lib/waste/shared-v1/" : "/usr/lib/",
        shared ? "/lib/waste/shared-v1/" : "/lib/"};
    const char *suffixes[] = {"", ".wasm", ".so.wasm"};
    for (int p = 0; p < 2; p++) {
        for (int s = 0; s < 3; s++) {
            char trial[POSIX_PATH_NODE_NAME_MAX];
            int n = snprintf(trial, sizeof(trial), "%s%s%s",
                             prefixes[p], name, suffixes[s]);
            if (n < 0 || (size_t)n >= sizeof(trial)) continue;
            posix_path_metadata meta;
            if (posix_kernel_path_stat(kernel, (const uint8_t *)trial,
                                       (size_t)n, 1, &meta) == 0 &&
                meta.kind == POSIX_NODE_REGULAR) {
                size_t len = (size_t)n;
                if (len + 1 > path_size) continue;
                memcpy(path_out, trial, len + 1);
                return 0;
            }
        }
    }
    return -POSIX_ENOENT;
}

static int native_store_allocate_library_region(
        native_process_capsule *capsule, uint64_t page_count, uint64_t alignment,
        uint64_t *first_page_out) {
    uint64_t limit;
    uint64_t candidate;
    if (!capsule || !page_count || !alignment || !first_page_out) return -POSIX_EINVAL;
    limit = capsule->virtual_page_limit ? capsule->virtual_page_limit :
        EXEC_MEM32_MAX_PAGES;
    /* The process layout owns the top sixteen pages as stack and the page
     * immediately below them as a guard.  Keep DSOs below that fixed range
     * even while exec preflight is running against a capsule whose old
     * image-region metadata may subsequently be rebuilt. */
    if (limit <= 17 || page_count > limit - 17) return -POSIX_ENOMEM;
    if (capsule->engine && capsule->engine->memory &&
        exec_memory_check_resource_limits(capsule->engine->memory, 0, page_count, 0) != 0)
        return -POSIX_ENOMEM;
    candidate = (limit - 17 - page_count) & ~(alignment - 1);
    for (;;) {
        if (!native_process_capsule_region_is_reserved(
                capsule, candidate, page_count, NULL)) {
            int result = native_process_capsule_reserve_region(
                capsule, candidate, page_count,
                NATIVE_PROCESS_REGION_LIBRARY);
            if (result == 0) *first_page_out = candidate;
            return result;
        }
        if (candidate == 0) break;
        if (candidate < alignment) break;
        candidate -= alignment;
    }
    return -POSIX_ENOMEM;
}

native_loaded_library *native_store_find_library(native_store *store,
                                                 const char *name) {
    if (!store || !name) return NULL;
    native_process_capsule *capsule = native_store_active_capsule(store);
    if (!capsule) return NULL;
    for (uint32_t i = 0; i < capsule->loaded_library_count; i++) {
        if (strcmp(capsule->loaded_libraries[i].name, name) == 0)
            return &capsule->loaded_libraries[i];
    }
    return NULL;
}

static int native_store_callback_target_context(native_store *store, const waste_exec_engine *caller,
        uint32_t slot, waste_exec_engine **owner_out, uint32_t *library_out,
        uint32_t exit_dso, uint32_t finalizing) {
    native_process *process = NULL;
    if (store) for (int i = 0; i < NATIVE_PROCESS_MAX; i++)
        if (store->processes[i].used && !store->processes[i].zombie &&
            store->processes[i].pid == store->active_pid) process = &store->processes[i];
    native_process_capsule *capsule = process ? &process->capsule : NULL;
    if (!capsule || !capsule->engine || !caller || !caller->table_count ||
        !capsule->engine->table_count || !caller->tables[0] ||
        caller->tables[0] != capsule->engine->tables[0] ||
        caller->memory != capsule->engine->memory ||
        caller->execution_control != &store->execution_control) return -POSIX_EINVAL;
    native_thread_execution *thread = native_process_capsule_thread(capsule);
    if (!thread || thread->mutation_depth) return -POSIX_EINVAL;
    exec_table *table = caller->tables[0];
    if (slot >= table->size || !table->elements[slot].owner) return -POSIX_EINVAL;
    exec_table_element entry = table->elements[slot];
    waste_exec_engine *owner = native_store_process_engine(store,
        exec_clone_resolve(caller, entry.owner));
    if (!owner) return -POSIX_EINVAL;
    uint32_t library = 0;
    int known = owner == capsule->engine || owner == capsule->engine_source;
    for (uint32_t i = 0; i < capsule->loaded_library_count; i++)
        if (capsule->loaded_libraries[i].engine == owner) {
            native_loaded_library *loaded = &capsule->loaded_libraries[i];
            int own_exit = exit_dso && loaded->memory_size && exit_dso >= loaded->memory_base &&
                (uint64_t)exit_dso < (uint64_t)loaded->memory_base + loaded->memory_size &&
                loaded->unload_stage == 0 && (finalizing || loaded->unloader_tid == thread->tid);
            if (loaded->failed || (loaded->unloading && !own_exit))
                return -POSIX_EBUSY;
            library = i + 1; known = 1; break;
        }
    /* Permanent image providers are retained by the process namespace. */
    native_module_registry *registry = native_store_registry(store);
    for (int i = 0; !known && i < registry->module_count; i++) {
        if (registry->modules[i].owner_pid && registry->modules[i].owner_pid != process->pid) continue;
        known = native_store_process_engine(store, registry->modules[i].engine) == owner;
    }
    for (int i = 0; !known && i < registry->orphan_count; i++)
        known = native_store_process_engine(store, registry->orphan_engines[i]) == owner;
    if (!known) return -POSIX_EINVAL;
    /* Only a known live namespace owner may be dereferenced. A stale lazy
     * clone binding must not turn a rejected registration into a host UAF. */
    if ((uint64_t)entry.func_idx >= (uint64_t)owner->import_func_count + owner->func_count)
        return -POSIX_EINVAL;
    if (entry.type != WASM_VALTYPE_FUNCREF && entry.type != WASM_VALTYPE_FUNCREF_NONNULL &&
        !(WASM_VALTYPE_IS_TYPE_REF(entry.type) &&
          WASM_VALTYPE_TYPE_REF_INDEX(entry.type) < owner->type_count &&
          owner->types[WASM_VALTYPE_TYPE_REF_INDEX(entry.type)].kind == WAST_TYPE_FUNC))
        return -POSIX_EINVAL;
    *owner_out = owner;
    *library_out = library;
    return 0;
}

static int native_store_callback_target(native_store *store, const waste_exec_engine *caller,
        uint32_t slot, waste_exec_engine **owner_out, uint32_t *library_out) {
    return native_store_callback_target_context(store, caller, slot, owner_out, library_out, 0, 0);
}


static exec_status scalar_status(int status, wasm_value *results, int *count) {
    results[0] = (wasm_value){.type = WASM_VALTYPE_I32, .i32 = status};
    *count = 1;
    return EXEC_OK;
}
static wasm_valtype scalar_type(uint32_t type) {
    switch (type) {
    case WASTE_SCALAR_I32: return WASM_VALTYPE_I32;
    case WASTE_SCALAR_I64: return WASM_VALTYPE_I64;
    case WASTE_SCALAR_F32: return WASM_VALTYPE_F32;
    case WASTE_SCALAR_F64: return WASM_VALTYPE_F64;
    default: return (wasm_valtype)-1;
    }
}
static uint32_t scalar_u32(const uint8_t *bytes) {
    return (uint32_t)bytes[0] | (uint32_t)bytes[1] << 8 |
           (uint32_t)bytes[2] << 16 | (uint32_t)bytes[3] << 24;
}
static unsigned scalar_bytes(uint32_t type) {
    return type == WASTE_SCALAR_I64 || type == WASTE_SCALAR_F64 ? 8 : 4;
}
static int scalar_memory(exec_status status, const exec_error *error) {
    return status == EXEC_ERROR_RESOURCE && !error->memory_fault ? -POSIX_ENOMEM : -POSIX_EFAULT;
}

exec_status native_store_call_scalar(native_store *store, const waste_exec_engine *caller,
        uint32_t slot, uint32_t request, wasm_value *results, int *result_count, exec_error *error) {
    _Static_assert(EXEC_MAX_CALL_ARGS >= WASTE_SCALAR_CALL_MAX_ARGS, "JNI scalar argument bound");
    _Static_assert(sizeof(waste_scalar_request) == 24 && sizeof(waste_scalar_argument) == 8, "scalar wire ABI");
    native_process_capsule *capsule = native_store_active_capsule(store);
    if (!capsule || !capsule->is_application || !caller)
        return scalar_status(-POSIX_ENOSYS, results, result_count);
    native_thread_execution *thread = native_process_capsule_thread(capsule);
    if (!thread || !caller->evaluator.active_call_depth ||
        caller->evaluator.active_call_depth > EXEC_MAX_CALL_DEPTH)
        return scalar_status(-POSIX_EINVAL, results, result_count);
    uint32_t depth = caller->evaluator.active_call_depth - 1;
    uint64_t token = caller->evaluator.host_call_tokens[depth];
    if (!token || thread->mutation_depth)
        return scalar_status(-POSIX_EINVAL, results, result_count);
    native_process_prune_scalar_calls(capsule, thread);
    native_scalar_call *call = thread->scalar_calls;
    while (call && (call->caller != caller || call->depth != depth || call->token != token)) call = call->next;
    if (call && (call->slot != slot || call->request != request || call->entered))
        return exec_fail(error, EXEC_ERROR_TRAP, "scalar call activation mismatch");
    if (!call) {
        uint8_t header[24];
        exec_error local = {0};
        exec_status status = caller->memory ? exec_memory_read(caller->memory, request, header, sizeof(header), &local) : EXEC_ERROR_TRAP;
        if (status != EXEC_OK) return scalar_status(scalar_memory(status, &local), results, result_count);
        uint32_t count = scalar_u32(header + 8), result_type = scalar_u32(header + 12);
        uint32_t arguments = scalar_u32(header + 16), result = scalar_u32(header + 20);
        if (scalar_u32(header) != WASTE_SCALAR_CALL_VERSION || scalar_u32(header + 4) ||
            count > WASTE_SCALAR_CALL_MAX_ARGS || (result_type && scalar_type(result_type) == (wasm_valtype)-1))
            return scalar_status(-POSIX_EINVAL, results, result_count);
        waste_exec_engine *target = NULL;
        uint32_t library = 0, type_index = 0;
        int resolved = slot ? native_store_callback_target(store, caller, slot, &target, &library) : -POSIX_EINVAL;
        if (resolved) return scalar_status(resolved, results, result_count);
        uint32_t function = caller->tables[0]->elements[slot].func_idx;
        /* The bridge calls guest definitions. Host capabilities remain behind
         * their typed imports, never masquerading as guest native code. */
        if (function < target->import_func_count || target->memory != caller->memory ||
            target->execution_control != &store->execution_control ||
            exec_get_func_type_index(target, function, &type_index, &local) != EXEC_OK || type_index >= target->type_count)
            return scalar_status(-POSIX_EINVAL, results, result_count);
        const exec_func_type *type = &target->types[type_index];
        if (type->param_count != (int)count || type->result_count != (result_type ? 1 : 0) ||
            (result_type && type->results[0] != scalar_type(result_type)))
            return scalar_status(-POSIX_EINVAL, results, result_count);
        if (capsule->scalar_call_count >= NATIVE_SCALAR_CALL_MAX)
            return scalar_status(-POSIX_EAGAIN, results, result_count);
        if (capsule->scalar_spares) {
            call = capsule->scalar_spares;
            capsule->scalar_spares = call->next;
            call->next = NULL;
        } else {
            if (capsule->scalar_call_storage >= NATIVE_SCALAR_CALL_MAX)
                return scalar_status(-POSIX_EAGAIN, results, result_count);
            call = calloc(1, sizeof(*call));
            if (call) capsule->scalar_call_storage++;
        }
        if (!call) return scalar_status(-POSIX_ENOMEM, results, result_count);
        call->caller = (waste_exec_engine *)caller; call->target = target;
        call->token = token; call->depth = depth; call->function = function;
        call->slot = slot; call->request = request; call->count = count;
        call->result_type = result_type; call->result = result;
        int failure = 0;
        for (uint32_t i = 0; i < count; i++) {
            uint8_t descriptor[8], value[8];
            status = exec_memory_read(caller->memory, (uint64_t)arguments + (uint64_t)i * 8,
                                      descriptor, sizeof(descriptor), &local);
            if (status != EXEC_OK) { failure = scalar_memory(status, &local); break; }
            uint32_t kind = scalar_u32(descriptor);
            if (scalar_type(kind) == (wasm_valtype)-1 || type->params[i] != scalar_type(kind)) { failure = -POSIX_EINVAL; break; }
            unsigned length = scalar_bytes(kind);
            status = exec_memory_read(caller->memory, scalar_u32(descriptor + 4), value, length, &local);
            if (status != EXEC_OK) { failure = scalar_memory(status, &local); break; }
            uint64_t bits = 0;
            for (unsigned j = 0; j < length; j++) bits |= (uint64_t)value[j] << (j * 8);
            call->arguments[i].type = scalar_type(kind);
            if (kind == WASTE_SCALAR_I32) call->arguments[i].i32 = (int32_t)(uint32_t)bits;
            else if (kind == WASTE_SCALAR_I64) call->arguments[i].i64 = (int64_t)bits;
            else if (kind == WASTE_SCALAR_F32) { uint32_t word = (uint32_t)bits; memcpy(&call->arguments[i].f32, &word, 4); }
            else memcpy(&call->arguments[i].f64, &bits, 8);
        }
        if (!failure && result_type) {
            status = exec_memory_prepare_write(caller->memory, result, scalar_bytes(result_type), &local);
            if (status != EXEC_OK) failure = scalar_memory(status, &local);
        }
        if (failure) { free(call); capsule->scalar_call_storage--; return scalar_status(failure, results, result_count); }
        /* Publish before invoking: unload sees both this caller and target as
         * code interests, even if a handler edits the original table slot. */
        call->next = thread->scalar_calls; thread->scalar_calls = call;
        capsule->scalar_call_count++;
    }
    wasm_value value = {0};
    int count = 0;
    call->entered = 1;
    exec_status status = exec_invoke(call->target, call->function, call->arguments, (int)call->count, &value, &count, error);
    call->entered = 0;
    if (status == EXEC_YIELD && !call->abandoned) return status;
    int result = call->abandoned ? -POSIX_ESRCH : 0;
    if (!result && call->result_invalid) result = -POSIX_EFAULT;
    if (status == EXEC_OK && !result && call->result_type) {
        if (count != 1 || value.type != scalar_type(call->result_type))
            status = exec_fail(error, EXEC_ERROR_TRAP, "scalar call result type mismatch");
        else {
            uint64_t bits = 0;
            if (call->result_type == WASTE_SCALAR_I32) bits = (uint32_t)value.i32;
            else if (call->result_type == WASTE_SCALAR_I64) bits = (uint64_t)value.i64;
            else if (call->result_type == WASTE_SCALAR_F32) { uint32_t word; memcpy(&word, &value.f32, 4); bits = word; }
            else memcpy(&bits, &value.f64, 8);
            uint8_t bytes[8]; unsigned length = scalar_bytes(call->result_type);
            for (unsigned i = 0; i < length; i++) bytes[i] = (uint8_t)(bits >> (i * 8));
            exec_error local = {0};
            exec_status written = exec_memory_write(caller->memory, call->result, bytes, length, &local);
            if (written != EXEC_OK) result = scalar_memory(written, &local);
        }
    }
    native_scalar_call **cursor = &thread->scalar_calls;
    while (*cursor && *cursor != call) cursor = &(*cursor)->next;
    if (*cursor) { *cursor = call->next; capsule->scalar_call_count--; }
    native_process_recycle_scalar_call(capsule, thread, call);
    return status == EXEC_OK ? scalar_status(result, results, result_count) : status;
}

static int native_store_bind_thread_finalizer_version(native_store *store, const waste_exec_engine *caller,
        uint32_t slot, unsigned version) {
    waste_exec_engine *owner = NULL;
    uint32_t library = 0, type_index = 0;
    int status = native_store_callback_target(store, caller, slot, &owner, &library);
    if (status) return status;
    uint32_t function = caller->tables[0]->elements[slot].func_idx;
    if (function < owner->import_func_count ||
        exec_get_func_type_index(owner, function, &type_index, NULL) != EXEC_OK ||
        owner->types[type_index].param_count != (version == 2 ? 1 : 0) ||
        (version == 2 && owner->types[type_index].params[0] != WASM_VALTYPE_I32) ||
        owner->types[type_index].result_count)
        return -POSIX_EINVAL;
    native_process_capsule *capsule = native_store_active_capsule(store);
    if (capsule->thread_finalizer_owner) {
        waste_exec_engine *previous = native_store_process_engine(store,
            exec_clone_resolve(capsule->engine, capsule->thread_finalizer_owner));
        return previous == owner && capsule->thread_finalizer_func == function &&
            capsule->thread_finalizer_version == version ? 0 : -POSIX_EBUSY;
    }
    /* This binding itself retains code, independently of releasable callback
     * IDs and later writes to the function table. No allocation is required. */
    capsule->thread_finalizer_owner = owner;
    capsule->thread_finalizer_func = function;
    capsule->thread_finalizer_version = (uint8_t)version;
    return 0;
}

int native_store_bind_thread_finalizer(native_store *store, const waste_exec_engine *caller, uint32_t slot) {
    return native_store_bind_thread_finalizer_version(store, caller, slot, 1);
}
int native_store_bind_thread_finalizer_v2(native_store *store, const waste_exec_engine *caller, uint32_t slot) {
    return native_store_bind_thread_finalizer_version(store, caller, slot, 2);
}

static int native_store_retain_callback_context(native_store *store, const waste_exec_engine *caller,
        uint32_t slot, uint32_t dso, int exit_registration, uint32_t finalizing) {
    if (finalizing > 1) return -POSIX_EINVAL;
    waste_exec_engine *owner = NULL;
    uint32_t library = 0;
    int status = native_store_callback_target_context(store, caller, slot, &owner, &library,
        exit_registration ? dso : 0, finalizing);
    if (status) return status;
    native_process *process = NULL;
    for (int i = 0; i < NATIVE_PROCESS_MAX; i++)
        if (store->processes[i].used && store->processes[i].pid == store->active_pid)
            process = &store->processes[i];
    if (!process) return -POSIX_EINVAL;
    native_process_capsule *capsule = &process->capsule;
    uint32_t dso_library = 0;
    if (dso) {
        int known = 0;
        for (uint32_t i = 0; i < capsule->loaded_library_count; i++) {
            native_loaded_library *library = &capsule->loaded_libraries[i];
            if (!library->engine || !library->memory_size || dso < library->memory_base ||
                (uint64_t)dso >= (uint64_t)library->memory_base + library->memory_size) continue;
            native_thread_execution *thread = native_process_capsule_thread(capsule);
            if (library->failed || (library->unloading && (library->unload_stage != 0 || !exit_registration ||
                    (!finalizing && (!thread || library->unloader_tid != thread->tid)))))
                return -POSIX_EBUSY;
            dso_library = i + 1;
            known = 1;
            break;
        }
        /* LLVM's __dso_handle identifies the beginning of module data. The
         * executable's static module region has permanent image ownership.
         * Heap, TLS, stack and arbitrary unmapped addresses are not DSO IDs. */
        for (uint32_t i = 0; !known && i < capsule->region_count; i++) {
            native_process_region *region = &capsule->regions[i];
            known = region->kind == NATIVE_PROCESS_REGION_MODULE &&
                (uint64_t)dso / EXEC_PAGE_SIZE >= region->first_page &&
                (uint64_t)dso / EXEC_PAGE_SIZE - region->first_page < region->page_count;
        }
        /* Fresh application startup need not have committed the exec region
         * catalogue yet. Its immutable exported static-data boundary still
         * identifies permanent root storage; do not admit heap/stack/TLS. */
        if (!known) {
            exec_global *end = NULL;
            if (exec_find_export_global(capsule->engine, "__data_end", &end, NULL) == EXEC_OK &&
                end && !end->mutable_ && end->value.type == WASM_VALTYPE_I32 &&
                (uint64_t)(uint32_t)end->value.i32 <= capsule->engine->memory->linear_pages * EXEC_PAGE_SIZE &&
                dso < (uint32_t)end->value.i32) known = 1;
        }
        if (!known) return -POSIX_EINVAL;
    }
    uint32_t flags = exit_registration ? NATIVE_CALLBACK_EXIT : NATIVE_CALLBACK_PUBLISHED;
    if (exit_registration && dso_library) {
        native_loaded_library *home = &capsule->loaded_libraries[dso_library - 1];
        uint32_t function = 0, type_index = 0;
        if (dso == home->memory_base &&
            exec_find_export(home->engine, "__wasm_call_dtors", &function, NULL) == EXEC_OK &&
            exec_get_func_type_index(home->engine, function, &type_index, NULL) == EXEC_OK &&
            type_index < home->engine->type_count && !home->engine->types[type_index].param_count &&
            !home->engine->types[type_index].result_count)
            flags |= NATIVE_CALLBACK_UNLOAD_SCOPE;
        if (home->unloading && !(flags & NATIVE_CALLBACK_UNLOAD_SCOPE)) return -POSIX_EBUSY;
    }
    if (process->last_callback_pin == INT32_MAX) return -POSIX_EAGAIN;
    uint32_t index = 0;
    while (index < capsule->callback_pin_count && capsule->callback_pins[index].id) index++;
    if (index == NATIVE_CALLBACK_PIN_MAX) return -POSIX_ENOSPC;
    if (index == capsule->callback_pin_capacity) {
        uint32_t capacity = capsule->callback_pin_capacity ? capsule->callback_pin_capacity * 2 : 16;
        if (capacity > NATIVE_CALLBACK_PIN_MAX) capacity = NATIVE_CALLBACK_PIN_MAX;
        native_callback_pin *pins = realloc(capsule->callback_pins, (size_t)capacity * sizeof(*pins));
        if (!pins) return -POSIX_ENOMEM;
        capsule->callback_pins = pins;
        capsule->callback_pin_capacity = capacity;
    }
    uint32_t id = ++process->last_callback_pin;
    capsule->callback_pins[index] = (native_callback_pin){id, library, dso_library, flags};
    if (index == capsule->callback_pin_count) capsule->callback_pin_count++;
    return (int)id;
}

int native_store_retain_callback_dso(native_store *store, const waste_exec_engine *caller,
        uint32_t slot, uint32_t dso) {
    return native_store_retain_callback_context(store, caller, slot, dso, 0, 0);
}

int native_store_retain_exit_callback(native_store *store, const waste_exec_engine *caller,
        uint32_t slot, uint32_t dso, uint32_t finalizing) {
    return native_store_retain_callback_context(store, caller, slot, dso, 1, finalizing);
}

int native_store_publish_exit_callback(native_store *store, uint32_t id) {
    native_process_capsule *capsule = store ? native_store_active_capsule(store) : NULL;
    if (!capsule || !id || id > INT32_MAX) return -POSIX_EINVAL;
    for (uint32_t i = 0; i < capsule->callback_pin_count; i++) {
        native_callback_pin *pin = &capsule->callback_pins[i];
        if (pin->id != id) continue;
        if (!(pin->flags & NATIVE_CALLBACK_EXIT)) return -POSIX_EINVAL;
        pin->flags |= NATIVE_CALLBACK_PUBLISHED;
        return 0;
    }
    return -POSIX_EINVAL;
}

int native_store_claim_exit_callback(native_store *store, uint32_t id) {
    native_process_capsule *capsule = store ? native_store_active_capsule(store) : NULL;
    if (!capsule || !id || id > INT32_MAX) return -POSIX_EINVAL;
    for (uint32_t i = 0; i < capsule->callback_pin_count; i++) {
        native_callback_pin *pin = &capsule->callback_pins[i];
        if (pin->id != id) continue;
        if ((pin->flags & (NATIVE_CALLBACK_EXIT | NATIVE_CALLBACK_PUBLISHED | NATIVE_CALLBACK_RUNNING)) !=
                (NATIVE_CALLBACK_EXIT | NATIVE_CALLBACK_PUBLISHED)) return -POSIX_EINVAL;
        pin->flags |= NATIVE_CALLBACK_RUNNING;
        return 0;
    }
    return -POSIX_EINVAL;
}

int native_store_retain_callback(native_store *store, const waste_exec_engine *caller,
                                  uint32_t slot) {
    return native_store_retain_callback_dso(store, caller, slot, 0);
}

int native_store_release_callback(native_store *store, uint32_t id) {
    native_process_capsule *capsule = store ? native_store_active_capsule(store) : NULL;
    if (!capsule || !id || id > INT32_MAX) return -POSIX_EINVAL;
    for (uint32_t i = 0; i < capsule->callback_pin_count; i++)
        if (capsule->callback_pins[i].id == id) {
            capsule->callback_pins[i] = (native_callback_pin){0};
            return 0;
        }
    return -POSIX_EINVAL;
}

typedef enum {
    NATIVE_LIBRARY_START,
    NATIVE_LIBRARY_RELOCATE,
    NATIVE_LIBRARY_CONSTRUCT,
    NATIVE_LIBRARY_DESTRUCT
} native_library_hook;

static exec_status native_store_library_hook(native_store *store, uint32_t index,
        native_library_hook hook, exec_error *error) {
    native_process_capsule *capsule = native_store_active_capsule(store);
    exec_error local = {0};
    if (!error) error = &local;
    if (capsule->loader_error.status != EXEC_OK) {
        *error = capsule->loader_error;
        return error->status;
    }
    native_loaded_library *library = &capsule->loaded_libraries[index];
    uint8_t completed_stage = hook == NATIVE_LIBRARY_RELOCATE ? 1 :
                              hook == NATIVE_LIBRARY_CONSTRUCT ? 2 : 0;
    uint32_t function;
    if (hook == NATIVE_LIBRARY_START) {
        function = library->engine->start_func;
    } else {
        const char *name = hook == NATIVE_LIBRARY_RELOCATE ? "__wasm_apply_data_relocs" :
                           hook == NATIVE_LIBRARY_CONSTRUCT ? "__wasm_call_ctors" :
                           "__wasm_call_dtors";
        if (exec_find_export(library->engine, name, &function, NULL) != EXEC_OK) {
            if (completed_stage > library->initialization_stage)
                library->initialization_stage = completed_stage;
            return EXEC_OK;
        }
    }
    library->initializing = 1;
    uint64_t quantum = store->execution_control.pump_quantum_ns;
    store->execution_control.pump_quantum_ns = 0;
    exec_status status = exec_invoke(library->engine, function, NULL, 0, NULL, NULL, error);
    store->execution_control.pump_quantum_ns = quantum;
    /* Reentrant loads may grow the list. Never keep its entry pointer across
     * guest code, and never turn a nested initialization failure into success. */
    library = &capsule->loaded_libraries[index];
    if (capsule->loader_error.status != EXEC_OK) {
        library->initializing = 0;
        library->failed = 1;
        *error = capsule->loader_error;
        return error->status;
    }
    if (status == EXEC_YIELD) {
        native_library_load_activation *activation = &store->library_load_activation;
        int initializer_resume = hook != NATIVE_LIBRARY_DESTRUCT && activation->active &&
            activation->caller && activation->token &&
            library->initializer_caller == activation->caller &&
            library->initializer_depth == activation->depth &&
            library->initializer_tid == activation->tid &&
            library->initializer_token == activation->token;
        int destructor_resume = hook == NATIVE_LIBRARY_DESTRUCT && library->unloading &&
            activation->active && activation->caller && activation->token &&
            library->unloader_caller == activation->caller &&
            library->unloader_depth == activation->depth &&
            library->unloader_tid == activation->tid &&
            library->unloader_token == activation->token;
        if (initializer_resume || destructor_resume)
            return EXEC_YIELD;
        status = exec_fail(error, EXEC_ERROR_UNSUPPORTED,
                           "shared-library hook cannot yield without a guest dlopen activation");
    }
    library->initializing = 0;
    if (capsule->loader_error.status != EXEC_OK) {
        library->failed = 1;
        *error = capsule->loader_error;
        return error->status;
    }
    if (status == EXEC_ERROR_LONGJMP)
        status = exec_fail(error, EXEC_ERROR_UNSUPPORTED, "shared-library hook cannot escape");
    if (status != EXEC_OK) {
        error->status = status;
        library->failed = 1;
        capsule->loader_error = *error;
    } else if (hook == NATIVE_LIBRARY_START) {
        library->start_pending = 0;
    } else if (completed_stage > library->initialization_stage) {
        library->initialization_stage = completed_stage;
    }
    return status;
}

static int native_store_resume_library_initialization(native_store *store,
        uint32_t index, exec_error *error) {
    native_process_capsule *capsule = native_store_active_capsule(store);
    if (!capsule || index >= capsule->loaded_library_count) return -POSIX_EINVAL;
    native_loaded_library *library = &capsule->loaded_libraries[index];
    if (!library->engine) return -POSIX_ENOENT;
    exec_status status;
    if (library->start_pending) {
        status = native_store_library_hook(store, index, NATIVE_LIBRARY_START, error);
        if (status == EXEC_YIELD) return EXEC_YIELD;
        if (status != EXEC_OK) return -POSIX_ENOEXEC;
        library = &capsule->loaded_libraries[index];
    }
    if (library->initialization_stage < 1) {
        status = native_store_library_hook(store, index,
            NATIVE_LIBRARY_RELOCATE, error);
        if (status == EXEC_YIELD) return EXEC_YIELD;
        if (status != EXEC_OK) return -POSIX_ENOEXEC;
    }
    /* The hook may load another DSO, which can reallocate the owner list. */
    library = &capsule->loaded_libraries[index];
    if (!store->exec_preparing && library->initialization_stage < 2) {
        status = native_store_library_hook(store, index,
            NATIVE_LIBRARY_CONSTRUCT, error);
        if (status == EXEC_YIELD) return EXEC_YIELD;
        if (status != EXEC_OK) return -POSIX_ENOEXEC;
    }
    library = &capsule->loaded_libraries[index];
    if (library->global_requested) {
        int promoted = native_store_promote_library(capsule, index + 1);
        if (promoted) {
            exec_error local = {0};
            if (!error) error = &local;
            exec_fail(error, EXEC_ERROR_FORMAT, "cannot publish shared-library dependency scope");
            library->failed = 1;
            library->initializing = 0;
            capsule->loader_error = *error;
            return promoted;
        }
        library->global_requested = 0;
    }
    library->initializing = 0;
    if (!store->exec_preparing) library->initialized = 1;
    return 0;
}

static exec_status native_store_library_finalizer_contract(
        const wasm_module *module, exec_error *error) {
    int required = 0;
    for (uint32_t i = 0; i < module->import_count; i++) {
        const wasm_import *import = &module->imports[i];
        if (import->kind == WASM_IMPORT_FUNCTION &&
            (!strcmp(import->module, "libc") || !strcmp(import->module, "env")) &&
            (!strcmp(import->name, "__cxa_atexit") || !strcmp(import->name, "__waste_dso_atexit"))) required = 1;
    }
    if (!required) return EXEC_OK;
    static const char hook[] = "__wasm_call_dtors";
    for (uint32_t i = 0; i < module->section_count; i++) {
        const wasm_section *section = &module->sections[i];
        if (section->id != 7) continue;
        if (section->payload_offset > module->source_size ||
            section->payload_size > module->source_size - section->payload_offset)
            return exec_fail(error, EXEC_ERROR_FORMAT, "invalid library finalizer export section");
        wasm_reader reader;
        wasm_reader_init(&reader, module->source + section->payload_offset, section->payload_size);
        uint32_t count;
        if (!wasm_reader_read_u32(&reader, &count) || count > wasm_reader_remaining(&reader))
            return exec_fail(error, EXEC_ERROR_FORMAT, "invalid library finalizer export count");
        for (uint32_t j = 0; j < count; j++) {
            uint32_t length, index;
            uint8_t kind;
            const uint8_t *name;
            if (!wasm_reader_read_u32(&reader, &length) ||
                !wasm_reader_read_bytes(&reader, length, &name) ||
                !wasm_reader_read_u8(&reader, &kind) || !wasm_reader_read_u32(&reader, &index))
                return exec_fail(error, EXEC_ERROR_FORMAT, "invalid library finalizer export");
            if (kind == 0 && length == sizeof(hook) - 1 && !memcmp(name, hook, length))
                return EXEC_OK;
        }
    }
    return exec_fail(error, EXEC_ERROR_FORMAT,
        "shared library using scoped exit registrations requires a function __wasm_call_dtors");
}

static exec_status native_store_check_library_hooks(const waste_exec_engine *engine,
        exec_error *error) {
    for (uint32_t i = 0; i < engine->export_count; i++) {
        const exec_export *hook = &engine->exports[i];
        if (strcmp(hook->name, "__wasm_apply_data_relocs") &&
            strcmp(hook->name, "__wasm_call_ctors") &&
            strcmp(hook->name, "__wasm_call_dtors")) continue;
        uint32_t type;
        if (hook->kind != 0 ||
            exec_get_func_type_index(engine, hook->index, &type, NULL) != EXEC_OK ||
            engine->types[type].param_count || engine->types[type].result_count)
            return exec_fail(error, EXEC_ERROR_FORMAT,
                             "shared-library lifecycle hook must have type () -> ()");
    }
    return EXEC_OK;
}

/* Reopening an active initializer on its own thread may retain its handle.
 * Other uncompleted members remain private to the group. */
static int native_store_reopen_library(native_store *store,
        native_process_capsule *capsule, uint32_t index, int global_scope) {
    native_loaded_library *lib = &capsule->loaded_libraries[index];
    if (lib->staged || lib->unloading || lib->failed) return -POSIX_EBUSY;
    native_library_load_activation *activation = &store->library_load_activation;
    if (lib->initializing) {
        if (!activation->active || !activation->tid ||
            lib->initializer_tid != activation->tid) return -POSIX_EBUSY;
    } else if (!lib->initialized && !store->exec_preparing) {
        return -POSIX_EBUSY;
    }
    if (lib->ref_count == UINT32_MAX) return -POSIX_EOVERFLOW;
    if (global_scope) {
        int status = native_store_promote_library(capsule, index + 1);
        if (status) return status;
    }
    lib->ref_count++;
    return 0;
}

static int native_store_stage_library(native_store *store,
        native_library_group_source *source, native_link_journal *journal,
        int global_scope, exec_error *error) {
    native_process_capsule *capsule = native_store_active_capsule(store);
    const char *path = source->path;
    const uint8_t *bytes = source->bytes;
    size_t size = source->size;
    if (capsule->loaded_library_count >= NATIVE_LOADED_LIBRARY_MAX) {
        if (error) {
            error->status = EXEC_ERROR_TRAP;
            snprintf(error->message, sizeof(error->message),
                     "shared-library table is full");
        }
        return -POSIX_ENOMEM;
    }

    /* Fork clones allocate only the inherited entries. Reserve room before
     * appending another DSO, and before publishing any loader state. */
    if (capsule->loaded_library_count >= capsule->loaded_library_capacity) {
        native_loaded_library *libraries = realloc(capsule->loaded_libraries,
            NATIVE_LOADED_LIBRARY_MAX * sizeof(*libraries));
        if (!libraries) return -POSIX_ENOMEM;
        memset(libraries + capsule->loaded_library_capacity, 0,
            (NATIVE_LOADED_LIBRARY_MAX - capsule->loaded_library_capacity) *
                sizeof(*libraries));
        capsule->loaded_libraries = libraries;
        capsule->loaded_library_capacity = NATIVE_LOADED_LIBRARY_MAX;
    }

    /* Parse dylink.0 section. */
    wasm_module decoded;
    wasm_decode_error decode_error;
    wasm_module_init(&decoded);
    wasm_decode_status decode_status = wasm_decode_module(bytes, size, &decoded, &decode_error);
    exec_status profile_status = decode_status == WASM_DECODE_OK ?
        native_store_memory_profile(store, &decoded, 0, error) :
        exec_fail(error, decode_status == WASM_DECODE_OUT_OF_MEMORY ? EXEC_ERROR_RESOURCE : EXEC_ERROR_FORMAT,
                  "cannot decode library memory profile");
    if (profile_status == EXEC_OK)
        profile_status = native_store_table_profile(store, &decoded, 0, error);
    if (profile_status == EXEC_OK)
        profile_status = native_store_library_finalizer_contract(&decoded, error);
    wasm_module_dispose(&decoded);
    if (profile_status != EXEC_OK) return -POSIX_ENOEXEC;
    native_dylink_info dylink;
    if (native_store_symbol_metadata(bytes, size, NULL, NULL)) {
        exec_fail(error, EXEC_ERROR_FORMAT, "invalid dylink symbol metadata");
        return -POSIX_ENOEXEC;
    }
    if (native_parse_dylink(bytes, size, &dylink) != 0) {
        if (error)
            snprintf(error->message, sizeof(error->message),
                     "missing dylink.0 section in %.200s", path);
        return -POSIX_ENOEXEC;
    }

    /* Real GOT bindings of earlier staged members can consume more slots
     * than the declared-region projection. Check the actual remaining space. */
    exec_table *shared_table = native_store_process_table(store);
    uint64_t aligned_base = 0, new_table_size = 0;
    if (dylink.table_size) {
        uint64_t alignment = UINT64_C(1) << dylink.table_alignment;
        aligned_base = shared_table ? (shared_table->size + alignment - 1) & ~(alignment - 1) : 0;
        new_table_size = aligned_base + dylink.table_size;
        if (new_table_size < aligned_base ||
            native_store_table_capacity(shared_table, new_table_size, error) != EXEC_OK)
            return -POSIX_ENOMEM;
    }

    native_module_registry *registry = native_store_registry(store);
    waste_exec_engine *lib_engine = NULL;
    int linked_status = -POSIX_ENOMEM;

    /* Allocate memory region for library data. */
    uint32_t memory_pages = (uint32_t)(((uint64_t)dylink.memory_size + 65535) / 65536);
    if (memory_pages == 0) memory_pages = 1;
    uint32_t memory_base = 0;
    if (dylink.memory_size > 0) {
        uint64_t memory_first_page = 0;
        exec_memory *shared_memory = capsule->engine ?
            capsule->engine->memory : NULL;
        if (shared_memory && native_link_save_memory(journal, shared_memory, error) != EXEC_OK)
            goto reject_link;
        int region_status = shared_memory ?
            native_store_allocate_library_region(
                capsule, memory_pages, dylink.memory_alignment > 16 ?
                    UINT64_C(1) << (dylink.memory_alignment - 16) : 1,
                &memory_first_page) : -POSIX_ENOMEM;
        uint64_t required_pages = memory_first_page + memory_pages;
        if (region_status != 0 ||
            (required_pages > shared_memory->pages &&
             exec_memory_reserve_virtual_pages(
                 shared_memory, required_pages, NULL) != EXEC_OK) ||
            exec_memory_map_pages(
                shared_memory, memory_first_page, memory_pages,
                EXEC_MEMORY_PROT_READ | EXEC_MEMORY_PROT_WRITE, 0, NULL) !=
                EXEC_OK) {
            if (error) {
                error->status = EXEC_ERROR_TRAP;
                snprintf(error->message, sizeof(error->message),
                         "cannot reserve %u pages for %.160s", memory_pages,
                         path);
            }
            goto reject_link;
        }
        memory_base = (uint32_t)(memory_first_page * EXEC_PAGE_SIZE);
    }

    /* Allocate table space for the library's indirect-callable functions.
     * The shared table lives in the process's main engine; grow it by
     * dylink.table_size so __table_base points past existing entries. */
    uint32_t table_base = 0;
    if (dylink.table_size > 0) {
        if (shared_table) {
            if (native_link_save_table(journal, shared_table, error) != EXEC_OK)
                goto reject_link;
            if (native_store_grow_table(shared_table, new_table_size, error) != EXEC_OK) {
                if (error) {
                    error->status = EXEC_ERROR_RESOURCE;
                    snprintf(error->message, sizeof(error->message),
                             "cannot grow the function table for %.150s",
                             path);
                }
                goto reject_link;
            }
            table_base = (uint32_t)aligned_base;
        }
    }

    /* Set up the library load context so native_load_module resolves
     * __memory_base and __table_base during import resolution. */
    store->library_load_ctx.active = 1;
    store->library_load_ctx.memory_base_global.value.type = WASM_VALTYPE_I32;
    store->library_load_ctx.memory_base_global.value.i32 =
        (int32_t)memory_base;
    store->library_load_ctx.memory_base_global.mutable_ = 0;
    store->library_load_ctx.table_base_global.value.type = WASM_VALTYPE_I32;
    store->library_load_ctx.table_base_global.value.i32 = (int32_t)table_base;
    store->library_load_ctx.table_base_global.mutable_ = 0;
    /* The stack pointer comes from the main module's exported
     * __stack_pointer global.  Look it up from the first linked engine
     * in the process capsule. */
    store->library_load_ctx.stack_pointer = NULL;
    if (capsule->engine) {
        exec_global *sp = NULL;
        exec_error ignored = {0};
        if (exec_find_export_global(capsule->engine, "__stack_pointer",
                                    &sp, &ignored) == EXEC_OK)
            store->library_load_ctx.stack_pointer = sp;
    }
    if (!store->library_load_ctx.stack_pointer) {
        native_linked_module *runtime = native_registered_module(store, "waste-runtime");
        exec_global *sp = NULL;
        exec_error ignored = {0};
        if (runtime && exec_find_export_global(native_store_process_engine(
                store, runtime->engine), "__stack_pointer", &sp, &ignored) == EXEC_OK)
            store->library_load_ctx.stack_pointer = sp;
    }

    /* Resolve imports and GOT slots before invoking the Wasm start function. */
    exec_status status = native_load_module_internal(store, bytes, size, source, NULL, journal,
                                                      &lib_engine, error);
    store->library_load_ctx.active = 0;

    if (status != EXEC_OK) {
        if (error && !error->message[0]) {
            error->status = status;
            snprintf(error->message, sizeof(error->message),
                     "cannot instantiate shared library %.160s", path);
        }
        linked_status = -POSIX_ENOEXEC;
        goto reject_link;
    }

    if (native_store_check_library_hooks(lib_engine, error) != EXEC_OK) {
        linked_status = -POSIX_ENOEXEC;
        goto reject_link;
    }

    if (!capsule->initial_thread.module_count && capsule->initial_thread.storage) {
        int enrolled = native_store_enroll_thread_graph(store);
        if (enrolled) { linked_status = enrolled; goto reject_link; }
    }
    if (capsule->initial_thread.module_count) {
        int admitted = native_process_capsule_register_library_engine(capsule, lib_engine);
        if (admitted) {
            if (error) {
                error->status = admitted == -POSIX_ENOMEM ? EXEC_ERROR_RESOURCE : EXEC_ERROR_FORMAT;
                snprintf(error->message, sizeof(error->message),
                         "shared-library thread context is incompatible: %.140s", path);
            }
            linked_status = admitted;
            goto reject_link;
        }
    }

    /* Extract the library name from the path for registration. */
    const char *basename = path;
    for (const char *p = path; *p; p++)
        if (*p == '/') basename = p + 1;
    char reg_name[WAST_MAX_EXPORT_NAME];
    snprintf(reg_name, sizeof(reg_name), "%s", basename);
    /* Strip .so.wasm or .wasm suffix for the registration name. */
    size_t rlen = strlen(reg_name);
    if (rlen > 8 && strcmp(reg_name + rlen - 8, ".so.wasm") == 0)
        reg_name[rlen - 8] = '\0';
    else if (rlen > 5 && strcmp(reg_name + rlen - 5, ".wasm") == 0)
        reg_name[rlen - 5] = '\0';

    /* Dependencies loaded while resolving imports must not consume this last
     * slot unnoticed. All fallible publication work precedes guest hooks. */
    if (capsule->loaded_library_count == NATIVE_LOADED_LIBRARY_MAX ||
        !native_store_add(store, lib_engine, NULL, NULL)) {
        native_process_capsule_forget_thread_engine(capsule, lib_engine);
        goto reject_link;
    }
    native_linked_module *linked = &registry->modules[registry->module_count - 1];
    snprintf(linked->id, sizeof(linked->id), "%s", reg_name);
    snprintf(linked->registered, sizeof(linked->registered), "%s",
             reg_name);

    /* Record in the capsule's loaded library list. */
    uint32_t library_index = capsule->loaded_library_count++;
    native_loaded_library *lib = &capsule->loaded_libraries[library_index];
    memset(lib, 0, sizeof(*lib));
    snprintf(lib->name, sizeof(lib->name), "%s", reg_name);
    snprintf(lib->path, sizeof(lib->path), "%s", path);
    lib->engine = lib_engine;
    lib->memory_base = memory_base;
    lib->table_base = table_base;
    lib->memory_size = dylink.memory_size;
    lib->table_size = dylink.table_size;
    lib->ref_count = 1;
    lib->start_pending = lib_engine->has_start;
    lib->staged = 1;
    /* Prepared executable providers belong to an isolated startup namespace.
     * A running process's dlopen group stays local until its hooks finish. */
    lib->global_requested = global_scope != 0;
    native_library_load_activation *activation = &store->library_load_activation;
    if (activation->active) {
        lib->initializer_caller = activation->caller;
        lib->initializer_depth = activation->depth;
        lib->initializer_tid = activation->tid;
        lib->initializer_token = activation->token;
    }
    source->handle = library_index + 1;
    return 0;

reject_link:
    /* Borrowed objects are restored by the enclosing group before it frees
     * the earlier provisional owners. No guest code runs in between. */
    exec_free(lib_engine);
    return linked_status;
}

exec_status native_store_initialize_libraries(native_store *store, exec_error *error) {
    native_process_capsule *capsule = native_store_active_capsule(store);
    if (!capsule) return exec_fail(error, EXEC_ERROR_FORMAT, "missing library namespace");
    if (capsule->loader_error.status != EXEC_OK) {
        if (error) *error = capsule->loader_error;
        return capsule->loader_error.status;
    }
    for (uint32_t i = 0; i < capsule->loaded_library_count; i++) {
        native_loaded_library *library = &capsule->loaded_libraries[i];
        if (!library->engine || library->initialized || library->initializing || library->staged) continue;
        exec_status status = native_store_library_hook(store, i, NATIVE_LIBRARY_CONSTRUCT, error);
        if (status != EXEC_OK) return status;
        capsule->loaded_libraries[i].initialized = 1;
    }
    return EXEC_OK;
}

static int native_store_library_index_by_path(native_process_capsule *capsule,
                                              const char *path) {
    if (!capsule || !path) return -1;
    for (uint32_t i = 0; i < capsule->loaded_library_count; i++)
        if (capsule->loaded_libraries[i].engine &&
            strcmp(capsule->loaded_libraries[i].path, path) == 0)
            return (int)i;
    return -1;
}

/* A zero result denotes a materialized runtime/host provider, one denotes a
 * loadable path, and a negative result denotes a missing required dependency. */
static int native_store_library_dependency_path(native_store *store,
        const char *module, const wasm_import *import, char *path, size_t capacity) {
    native_loaded_library *loaded = native_store_find_library(store, module);
    char base[NATIVE_EXEC_PATH_MAX];
    if (!import && !loaded && !strchr(module, '/')) {
        size_t length = strlen(module);
        if (length < sizeof(base)) {
            memcpy(base, module, length + 1);
            if (length > 8 && !strcmp(base + length - 8, ".so.wasm")) base[length - 8] = 0;
            else if (length > 5 && !strcmp(base + length - 5, ".wasm")) base[length - 5] = 0;
            else if (length > 3 && !strcmp(base + length - 3, ".so")) base[length - 3] = 0;
            loaded = native_store_find_library(store, base);
        }
    }
    if (loaded && loaded->engine && loaded->path[0]) {
        snprintf(path, capacity, "%s", loaded->path);
        return 1;
    }
    if (native_registered_module(store, module) ||
        (import && native_executable_runtime_module(module))) return 0;
    if (strchr(module, '/')) {
        int status = posix_kernel_realpath(store->kernel, (const uint8_t *)module,
                                          strlen(module), path, capacity);
        if (status >= 0) return 1;
    } else if (!native_store_resolve_library(store, module, path, capacity)) {
        return 1;
    }
    if (import && import->kind == WASM_IMPORT_FUNCTION && store->host_resolver) {
        native_host_binding binding = {0};
        if (store->host_resolver(module, import->name, store->host_context, &binding)) return 0;
    }
    return -POSIX_ENOENT;
}

static int native_store_library_plan_add(native_library_group_plan *plan, const char *path) {
    int found = native_store_library_plan_index(plan, path);
    if (found >= 0) return found;
    size_t length = 0;
    while (length < NATIVE_EXEC_PATH_MAX && path[length]) length++;
    if (length == NATIVE_EXEC_PATH_MAX) return -POSIX_ENAMETOOLONG;
    if (plan->count == NATIVE_LOADED_LIBRARY_MAX) return -POSIX_ENOMEM;
    int loaded = native_store_library_index_by_path(plan->capsule, path) >= 0;
    if (!loaded && plan->new_count >= NATIVE_LOADED_LIBRARY_MAX - plan->capsule->loaded_library_count)
        return -POSIX_ENOMEM;
    native_library_group_source *source = &plan->sources[plan->count];
    memcpy(source->path, path, length + 1);
    source->loaded = loaded != 0;
    plan->new_count += !loaded;
    return (int)plan->count++;
}

static int native_store_library_plan_dependency(native_store *store,
        native_library_group_plan *plan, native_library_group_source *source, const char *module,
        const wasm_import *import, exec_error *error) {
    char path[NATIVE_EXEC_PATH_MAX];
    int status = native_store_library_dependency_path(store, module, import, path, sizeof(path));
    if (!status) return 0;
    if (status == -POSIX_ENOENT && import && import->dylink_weak) return 0;
    if (status < 0) {
        exec_fail(error, EXEC_ERROR_NOT_FOUND, "required shared-library dependency is missing");
        if (error) snprintf(error->message, sizeof(error->message),
            "required dependency %.96s of %.96s is missing", module, source->path);
        return -POSIX_ENOEXEC;
    }
    int child = native_store_library_plan_add(plan, path);
    if (child < 0) {
        exec_fail(error, EXEC_ERROR_RESOURCE, "shared-library dependency graph exceeds its limit");
        return child;
    }
    if (import) source->named_dependencies |= UINT32_C(1) << child;
    for (uint32_t i = 0; i < source->dependency_count; i++)
        if (source->dependencies[i] == (uint8_t)child) return 0;
    if (source->dependency_count == NATIVE_LOADED_LIBRARY_MAX) return -POSIX_ENOMEM;
    source->dependencies[source->dependency_count++] = (uint8_t)child;
    return 0;
}

static int native_store_library_plan_imports(native_store *store,
        native_library_group_plan *plan, native_library_group_source *source,
        const native_dylink_info *dylink, const wasm_module *decoded, exec_error *error) {
    int status = 0;
    for (uint32_t i = 0; !status && i < dylink->needed_count; i++) {
        char name[NATIVE_EXEC_PATH_MAX];
        uint32_t length = dylink->needed_lengths[i];
        memcpy(name, dylink->needed_names[i], length);
        name[length] = 0;
        status = native_store_library_plan_dependency(store, plan, source, name, NULL, error);
    }
    for (uint32_t i = 0; !status && i < decoded->import_count; i++) {
        const wasm_import *import = &decoded->imports[i];
        status = native_store_library_plan_dependency(store, plan, source, import->module, import, error);
    }
    return status;
}

static int native_store_library_plan_capture(native_store *store,
        native_library_group_plan *plan, uint32_t index, exec_error *error) {
    native_library_group_source *source = &plan->sources[index];
    if (source->loaded) return 0; /* Existing instances keep their fixed graph. */
    posix_path_metadata metadata;
    int status = posix_kernel_path_read_snapshot(store->kernel,
        (const uint8_t *)source->path, strlen(source->path), NATIVE_EXEC_BYTES_MAX,
        &source->bytes, &source->size, &metadata);
    if (status) {
        exec_fail(error, status == -POSIX_ENOMEM ? EXEC_ERROR_RESOURCE : EXEC_ERROR_NOT_FOUND,
                  "cannot snapshot a shared-library group input");
        return status;
    }
    wasm_module decoded; wasm_decode_error decode_error;
    wasm_module_init(&decoded);
    wasm_decode_status decoded_status = wasm_decode_module(source->bytes, source->size, &decoded, &decode_error);
    native_dylink_info dylink;
    if (decoded_status != WASM_DECODE_OK || native_parse_dylink(source->bytes, source->size, &dylink) ||
        native_store_symbol_metadata(source->bytes, source->size, &decoded, NULL)) {
        exec_fail(error, decoded_status == WASM_DECODE_OUT_OF_MEMORY ? EXEC_ERROR_RESOURCE : EXEC_ERROR_FORMAT,
                  "invalid shared-library group input");
        wasm_module_dispose(&decoded);
        return -POSIX_ENOEXEC;
    }
    exec_status checked = dylink.target_wasm64 ?
        exec_fail(error, EXEC_ERROR_UNSUPPORTED, "64-bit shared-library relocations are unsupported") :
        native_store_memory_profile(store, &decoded, 0, error);
    if (checked == EXEC_OK) checked = native_store_table_profile(store, &decoded, 0, error);
    if (checked == EXEC_OK) checked = native_store_library_finalizer_contract(&decoded, error);
    if (checked == EXEC_OK)
        checked = exec_validate_module_streamed(&decoded, native_store_check_library_hooks, error);
    if (checked != EXEC_OK) {
        wasm_module_dispose(&decoded);
        return checked == EXEC_ERROR_RESOURCE ? -POSIX_ENOMEM : -POSIX_ENOEXEC;
    }
    source->table_size = dylink.table_size;
    source->table_alignment = dylink.table_alignment;
    for (uint32_t i = 0; i < decoded.import_count; i++) {
        const wasm_import *import = &decoded.imports[i];
        if (import->kind == WASM_IMPORT_TABLE && !strcmp(import->module, "env") &&
            !strcmp(import->name, "__indirect_function_table") &&
            import->descriptor.table.limits.minimum > source->table_minimum)
            source->table_minimum = import->descriptor.table.limits.minimum;
    }
    /* Declared dependencies define the primary order. Named imports extend
     * that list without taking duplicate interests in the same path. */
    status = native_store_library_plan_imports(store, plan, source, &dylink, &decoded, error);
    wasm_module_dispose(&decoded);
    return status;
}

static native_library_group_plan *native_store_create_library_plan(native_store *store,
        exec_error *error) {
    native_library_group_plan *plan = calloc(1, sizeof(*plan));
    if (!plan) {
        exec_fail(error, EXEC_ERROR_RESOURCE, "cannot allocate a shared-library source plan");
        return NULL;
    }
    plan->references = 1;
    plan->capsule = native_store_active_capsule(store);
    return plan;
}

static int native_store_order_library_plan(native_store *store,
        native_library_group_plan *plan, exec_error *error) {
    /* Prefer the existing dependency-first DFS order. Within a declared cycle
     * a back edge cannot determine who instantiates first. */
    uint8_t visited[NATIVE_LOADED_LIBRARY_MAX] = {0}, stack[NATIVE_LOADED_LIBRARY_MAX];
    uint8_t cursor[NATIVE_LOADED_LIBRARY_MAX] = {0};
    uint8_t preferred[NATIVE_LOADED_LIBRARY_MAX], preferred_count = 0;
    for (uint32_t root = 0; root < plan->count; root++) {
        if (visited[root]) continue;
        uint32_t depth = 1;
        stack[0] = (uint8_t)root;
        visited[root] = 1;
        while (depth) {
            uint8_t node = stack[depth - 1];
            native_library_group_source *source = &plan->sources[node];
            if (cursor[node] == source->dependency_count) {
                preferred[preferred_count++] = node;
                depth--;
                continue;
            }
            uint8_t child = source->dependencies[cursor[node]++];
            if (!visited[child]) {
                visited[child] = 1;
                stack[depth++] = child;
            }
        }
    }
    /* Each member waits for all dependencies outside its strongly connected
     * component. Explicit Wasm imports also need their provider within a cycle
     * because instantiation borrows its actual function or extern object. */
    uint32_t reachable[NATIVE_LOADED_LIBRARY_MAX] = {0};
    uint32_t required[NATIVE_LOADED_LIBRARY_MAX];
    for (uint32_t i = 0; i < plan->count; i++) {
        const native_library_group_source *source = &plan->sources[i];
        for (uint8_t j = 0; j < source->dependency_count; j++)
            reachable[i] |= UINT32_C(1) << source->dependencies[j];
    }
    for (uint32_t through = 0; through < plan->count; through++)
        for (uint32_t from = 0; from < plan->count; from++)
            if (reachable[from] & (UINT32_C(1) << through)) reachable[from] |= reachable[through];
    for (uint32_t i = 0; i < plan->count; i++) {
        required[i] = plan->sources[i].named_dependencies;
        for (uint32_t j = 0; j < plan->count; j++)
            if ((reachable[i] & (UINT32_C(1) << j)) && !(reachable[j] & (UINT32_C(1) << i)))
                required[i] |= UINT32_C(1) << j;
    }
    exec_table *table = native_store_process_table(store);
    uint64_t table_size = table ? table->size : 0;
    uint32_t emitted = 0;
    while (plan->order_count < plan->count) {
        uint8_t rank = 0;
        for (; rank < preferred_count; rank++) {
            uint8_t node = preferred[rank];
            if (!(emitted & (UINT32_C(1) << node)) && !(required[node] & ~emitted)) break;
        }
        if (rank == preferred_count) {
            exec_fail(error, EXEC_ERROR_FORMAT, "cyclic explicit shared-library imports");
            return -POSIX_ELOOP;
        }
        uint8_t node = preferred[rank];
        plan->order[plan->order_count++] = node;
        emitted |= UINT32_C(1) << node;
        const native_library_group_source *source = &plan->sources[node];
        if (source->loaded || (!source->table_size && !source->table_minimum)) continue;
        if (source->table_size) {
            uint64_t alignment = UINT64_C(1) << source->table_alignment;
            table_size = ((table_size + alignment - 1) & ~(alignment - 1)) + source->table_size;
        }
        if (source->table_minimum > table_size) table_size = source->table_minimum;
        if (native_store_table_capacity(table, table_size, error) != EXEC_OK) return -POSIX_ENOMEM;
    }
    return 0;
}

static int native_store_finish_library_plan(native_store *store,
        native_library_group_plan *plan, exec_error *error) {
    int status = 0;
    for (uint32_t i = 0; !status && i < plan->count; i++)
        status = native_store_library_plan_capture(store, plan, i, error);
    if (!status) status = native_store_order_library_plan(store, plan, error);
    native_thread_execution *thread = native_process_capsule_thread(plan->capsule);
    uint64_t tid = store->library_load_activation.active ? store->library_load_activation.tid : thread ? thread->tid : 0;
    for (uint32_t i = 0; !status && i < plan->count; i++)
        if (native_store_library_blocked(store, tid, plan->sources[i].path))
            status = -POSIX_EBUSY;
    return status;
}

static int native_store_prepare_library_group(native_store *store, const char *path,
        native_library_group_plan **out, exec_error *error) {
    *out = NULL;
    native_library_group_plan *plan = native_store_create_library_plan(store, error);
    if (!plan) return -POSIX_ENOMEM;
    int status = native_store_library_plan_add(plan, path);
    if (status < 0)
        exec_fail(error, status == -POSIX_ENAMETOOLONG ? EXEC_ERROR_FORMAT : EXEC_ERROR_RESOURCE,
                  "shared-library source plan exceeds its limit");
    else
        status = native_store_finish_library_plan(store, plan, error);
    if (status) { native_store_library_plan_release(plan); return status; }
    *out = plan;
    return 0;
}

static int native_store_library_load_activation_matches(
        const native_library_load_activation *activation,
        const native_library_load_transaction *transaction,
        native_process_capsule *capsule, const char *path) {
    return activation && transaction && capsule && path && activation->active &&
        activation->caller && activation->token && transaction->active &&
        transaction->capsule == capsule && transaction->caller == activation->caller &&
        transaction->depth == activation->depth && transaction->tid == activation->tid &&
        transaction->token == activation->token && strcmp(transaction->path, path) == 0;
}

static native_library_load_transaction *native_store_find_library_transaction(
        native_store *store, native_process_capsule *capsule, const char *path) {
    if (!store || !capsule || !path) return NULL;
    for (uint32_t i = 0; i < NATIVE_LOADED_LIBRARY_MAX; i++)
        if (native_store_library_load_activation_matches(
                &store->library_load_activation,
                &store->library_load_transactions[i], capsule, path))
            return &store->library_load_transactions[i];
    return NULL;
}

static native_library_load_transaction *native_store_begin_library_transaction(
        native_store *store, native_process_capsule *capsule, const char *path) {
    native_library_load_activation *activation = &store->library_load_activation;
    if (!activation->active || !activation->caller || !activation->token)
        return NULL;
    for (uint32_t i = 0; i < NATIVE_LOADED_LIBRARY_MAX; i++) {
        native_library_load_transaction *transaction =
            &store->library_load_transactions[i];
        if (transaction->active) continue;
        *transaction = (native_library_load_transaction){
            .capsule = capsule, .caller = activation->caller,
            .depth = activation->depth, .tid = activation->tid,
            .token = activation->token, .dlopen_flags = activation->dlopen_flags,
            .active = 1
        };
        snprintf(transaction->path, sizeof(transaction->path), "%s", path);
        return transaction;
    }
    return NULL;
}

static void native_store_wake_library_waiters(native_process_capsule *capsule,
        const char *path) {
    if (!capsule || !path) return;
    for (native_thread_execution *thread = &capsule->initial_thread;
         thread; thread = thread->next)
        if (thread->library_waiting &&
            thread->atomic_kind == NATIVE_WORD_WAIT_LOADER &&
            thread->atomic_state == NATIVE_ATOMIC_WAITING &&
            (!strcmp(thread->library_wait_path, path) ||
             !strcmp(thread->library_wait_dependency, path)))
            thread->atomic_state = NATIVE_ATOMIC_NOTIFIED;
}

static void native_store_fail_library_initializers(native_library_group_plan *plan) {
    if (!plan) return;
    native_process_capsule *capsule = plan->capsule;
    /* An initialized member can still depend on the failed initializer
     * through a declared or relocation back edge. Keep that member failed
     * too, while leaving completed independent dependencies available. */
    int changed;
    do {
        changed = 0;
        for (uint32_t i = 0; i < plan->order_count; i++) {
            const native_library_group_source *source = &plan->sources[plan->order[i]];
            if (source->loaded || !source->handle) continue;
            native_loaded_library *lib = &capsule->loaded_libraries[source->handle - 1];
            int failed = lib->failed || lib->staged || lib->initializing;
            for (uint8_t j = 0; !failed && j < lib->dependency_count; j++)
                failed = capsule->loaded_libraries[lib->dependency_handles[j] - 1].failed;
            if (!failed) continue;
            changed |= !lib->failed;
            lib->failed = 1;
            lib->staged = lib->initializing = 0;
        }
    } while (changed);
}

static int native_store_same_unload(const native_loaded_library *a,
        const native_loaded_library *b) {
    return a->unloader_tid == b->unloader_tid && a->unloader_caller == b->unloader_caller &&
        a->unloader_depth == b->unloader_depth && a->unloader_token == b->unloader_token;
}

static int native_store_owns_unload(const native_library_load_activation *activation,
        const native_loaded_library *library) {
    return library->unloading && activation->active && activation->caller &&
        activation->token && library->unloader_caller == activation->caller &&
        library->unloader_depth == activation->depth && library->unloader_tid == activation->tid &&
        library->unloader_token == activation->token;
}

void native_store_retire_library_transactions(native_store *store,
        native_process_capsule *capsule, uint64_t tid, int recoverable) {
    if (!store || !capsule || !tid) return;
    int abandoned = 0;
    for (uint32_t i = 0; i < NATIVE_LOADED_LIBRARY_MAX; i++) {
        native_library_load_transaction *transaction =
            &store->library_load_transactions[i];
        if (!transaction->active || transaction->capsule != capsule ||
            transaction->tid != tid) continue;
        native_store_fail_library_initializers(transaction->plan);
        native_store_library_plan_release(transaction->plan);
        native_store_wake_library_waiters(capsule, transaction->path);
        memset(transaction, 0, sizeof(*transaction));
        abandoned = 1;
    }
    /* A dependency close or group journal can outlive its thread. A direct
     * destructor with no unpublished ancestor retains its failed image. */
    for (uint32_t i = 0; recoverable && i < capsule->loaded_library_count; i++) {
        native_loaded_library *parent = &capsule->loaded_libraries[i];
        if (!parent->unloading || parent->unloader_tid != tid ||
            (parent->unload_stage < 2 && !parent->unload_group_root))
            continue;
        for (uint32_t j = 0; j < capsule->loaded_library_count; j++) {
            native_loaded_library *member = &capsule->loaded_libraries[j];
            if (member->unloading && native_store_same_unload(parent, member)) {
                member->unload_abandoned = 1;
                if (!member->unload_stage && member->initializing)
                    member->unload_skip_destructor = 1;
            }
        }
    }
    for (uint32_t i = 0; i < capsule->loaded_library_count; i++) {
        native_loaded_library *library = &capsule->loaded_libraries[i];
        if ((library->initializing && library->initializer_tid == tid) ||
            (library->unloading && library->unloader_tid == tid)) {
            library->initializing = 0;
            library->unloading = 0;
            library->failed = 1;
            native_store_wake_library_waiters(capsule, library->path);
            abandoned = 1;
        }
    }
    if (abandoned && !recoverable && capsule->loader_error.status == EXEC_OK) {
        capsule->loader_error.status = EXEC_ERROR_UNSUPPORTED;
        snprintf(capsule->loader_error.message,
            sizeof(capsule->loader_error.message),
            "loader activation owner exited during library initialization");
    }
}

static void native_store_finish_library_transaction(
        native_library_load_transaction *transaction) {
    if (!transaction) return;
    native_process_capsule *capsule = transaction->capsule;
    char path[NATIVE_EXEC_PATH_MAX];
    snprintf(path, sizeof(path), "%s", transaction->path);
    native_store_library_plan_release(transaction->plan);
    memset(transaction, 0, sizeof(*transaction));
    native_store_wake_library_waiters(capsule, path);
}

static int native_store_pic_host_type(const exec_func_type *type,
        const exec_scalar_signature *signature) {
    if (!signature) return 1;
    if (signature->param_count != (uint32_t)type->param_count ||
        signature->result_count != (uint32_t)type->result_count) return 0;
    for (uint32_t i = 0; i < signature->param_count; i++)
        if (type->params[i] != signature->params[i]) return 0;
    for (uint32_t i = 0; i < signature->result_count; i++)
        if (type->results[i] != signature->results[i]) return 0;
    return 1;
}

static exec_status native_store_bind_pic_function(native_store *store,
        waste_exec_engine *consumer, native_pic_import *pending,
        native_executable_link *executable, exec_error *error) {
    native_linked_func *binding = pending->binding;
    exec_function_import *import = &consumer->function_imports[pending->function];
    /* A DSO can export a wrapper for its own bare host import. A call to the
     * import must not resolve back into that wrapper via the group scope. */
    native_relocation_symbol symbol = {
        .name = binding->name, .kind = WASM_IMPORT_FUNCTION, .exclude = consumer
    };
    /* Libc's explicit env imports are its legacy kernel boundary. A guest
     * export with the same C name must not replace the syscall adapter. */
    native_loaded_library *library = pending->fallback.function ?
        native_store_engine_library(store, native_store_active_capsule(store), consumer) : NULL;
    int scoped = library && !strcmp(library->name, "libc") ?
        -POSIX_ENOENT : native_store_resolve_relocation(store, NULL, &symbol);
    exec_status status;
    const char *reason;
    if (scoped == -POSIX_ENOENT && pending->fallback.function) {
        if (native_store_pic_host_type(&consumer->types[import->type_index],
                                       pending->fallback.scalar_signature)) {
            import->function = pending->fallback.function;
            import->host_data = pending->fallback.host_data;
            import->control = pending->fallback.control;
            return EXEC_OK;
        }
        status = EXEC_ERROR_FORMAT;
        reason = "host function import type mismatch";
    } else if (scoped == -POSIX_ENOENT && pending->weak) {
        import->function = native_missing_weak_call;
        return EXEC_OK;
    } else if (scoped) {
        status = scoped == -POSIX_ENOENT ? EXEC_ERROR_NOT_FOUND :
                 scoped == -POSIX_ENOSYS ? EXEC_ERROR_UNSUPPORTED : EXEC_ERROR_FORMAT;
        reason = "cannot resolve PIC function import";
    } else {
        uint32_t type;
        if (exec_get_func_type_index(symbol.owner, symbol.function, &type, NULL) == EXEC_OK &&
            func_type_is_subtype(symbol.owner, type, consumer, import->type_index)) {
            status = native_store_retain_relocation_owner(store, consumer, symbol.owner, error);
            if (status != EXEC_OK) return status;
            native_store_record_executable_provider(store, executable, symbol.owner);
            binding->engine = symbol.owner;
            binding->func_idx = symbol.function;
            import->function = native_linked_call;
            import->host_data = binding;
            import->control = EXEC_HOST_CONTROL_GUEST_CALL;
            import->linked_engine = symbol.owner;
            import->linked_func_idx = symbol.function;
            import->linked_module = binding->module;
            import->linked_name = binding->name;
            return EXEC_OK;
        }
        status = EXEC_ERROR_FORMAT;
        reason = "function import type mismatch";
    }
    if (error) {
        error->status = status;
        snprintf(error->message, sizeof(error->message), "%.64s: %.16s.%.160s",
                 reason, binding->module, binding->name);
    }
    return status;
}

static exec_status native_store_bind_pic_functions(native_store *store, waste_exec_engine *engine,
        native_library_group_source *source, native_executable_link *executable, exec_error *error) {
    for (native_pic_import *pending = source->pic_imports; pending; pending = pending->next) {
        exec_status status = native_store_bind_pic_function(store, engine, pending, executable, error);
        if (status != EXEC_OK) return status;
    }
    return EXEC_OK;
}

static exec_status native_store_bind_pic_globals(native_store *store, waste_exec_engine *engine,
        native_library_group_source *source, const uint8_t *bytes, size_t size,
        native_executable_link *executable, native_link_journal *journal, exec_error *error) {
    if (!source->has_got) return EXEC_OK;
    wasm_module decoded;
    wasm_decode_error decode_error;
    wasm_decode_status status = wasm_decode_module(bytes, size, &decoded, &decode_error);
    if (status != WASM_DECODE_OK)
        return exec_fail(error, status == WASM_DECODE_OUT_OF_MEMORY ? EXEC_ERROR_RESOURCE : EXEC_ERROR_FORMAT,
                         "cannot decode staged PIC relocation imports");
    exec_status linked = native_store_symbol_metadata(bytes, size, &decoded, NULL) ?
        exec_fail(error, EXEC_ERROR_FORMAT, "invalid dylink symbol metadata") :
        native_store_patch_got(store, &decoded, engine, source, executable, journal, error);
    wasm_module_dispose(&decoded);
    return linked;
}

static void native_store_pic_load_context(native_store *store, native_loaded_library *lib) {
    store->library_load_ctx = (native_library_load_context){
        .active = 1,
        .dependency_handles = lib->dependency_handles,
        .dependency_count = &lib->dependency_count,
        .scope_dependency_count = lib->scope_dependency_count
    };
    store->library_load_ctx.memory_base_global.value.i32 = (int32_t)lib->memory_base;
}

static int native_store_bind_library_group(native_store *store,
        native_library_group_plan *plan, native_link_journal *journal, exec_error *error) {
    for (uint32_t step = 0; step < plan->order_count; step++) {
        native_library_group_source *source = &plan->sources[plan->order[step]];
        if (source->loaded || !source->pic_imports) continue;
        native_loaded_library *lib = &plan->capsule->loaded_libraries[source->handle - 1];
        native_store_pic_load_context(store, lib);
        if (native_store_bind_pic_functions(store, lib->engine, source, NULL, error) != EXEC_OK)
            return -POSIX_ENOEXEC;
    }
    native_executable_startup *startup = plan->startup;
    if (startup) {
        store->library_load_ctx = (native_library_load_context){0};
        if (native_store_bind_pic_functions(store, startup->engine, &startup->source,
                                            &startup->link, error) != EXEC_OK)
            return -POSIX_ENOEXEC;
    }
    for (uint32_t step = 0; step < plan->order_count; step++) {
        native_library_group_source *source = &plan->sources[plan->order[step]];
        if (source->loaded || !source->has_got) continue;
        native_loaded_library *lib = &plan->capsule->loaded_libraries[source->handle - 1];
        native_store_pic_load_context(store, lib);
        if (native_store_bind_pic_globals(store, lib->engine, source, source->bytes,
                                         source->size, NULL, journal, error) != EXEC_OK)
            return -POSIX_ENOEXEC;
    }
    if (startup) {
        store->library_load_ctx = (native_library_load_context){0};
        if (native_store_bind_pic_globals(store, startup->engine, &startup->source,
                startup->bytes, startup->size, &startup->link, journal, error) != EXEC_OK)
            return -POSIX_ENOEXEC;
    }
    return 0;
}

static int native_store_stage_executable(native_store *store, native_library_group_plan *plan,
        native_link_journal *journal, exec_error *error) {
    native_executable_startup *startup = plan->startup;
    for (uint8_t i = 0; i < startup->source.dependency_count; i++) {
        native_library_group_source *source = &plan->sources[startup->source.dependencies[i]];
        startup->handles[i] = source->handle;
        uint32_t bit = UINT32_C(1) << (source->handle - 1);
        startup->link.providers |= bit;
        if (!source->loaded) startup->link.new_refs |= bit;
    }
    store->library_load_ctx = (native_library_load_context){0};
    exec_status status = native_load_module_internal(store, startup->bytes, startup->size,
        &startup->source, &startup->link, journal, &startup->engine, error);
    if (status == EXEC_OK)
        status = exec_find_export(startup->engine, startup->entry, &startup->entry_func, error);
    if (status == EXEC_OK) {
        uint32_t type_index;
        status = exec_get_func_type_index(startup->engine, startup->entry_func, &type_index, error);
        if (status == EXEC_OK && (type_index >= startup->engine->type_count ||
            startup->engine->types[type_index].param_count || startup->engine->types[type_index].result_count))
            status = exec_fail(error, EXEC_ERROR_FORMAT, "process entry must have type () -> ()");
    }
    return status == EXEC_OK ? 0 : -POSIX_ENOEXEC;
}

static int native_store_retain_declared_dependencies(native_library_group_plan *plan,
        exec_error *error) {
    native_loaded_library *libraries = plan->capsule->loaded_libraries;
    for (uint32_t i = 0; i < plan->count; i++) {
        const native_library_group_source *source = &plan->sources[i];
        if (source->loaded) continue;
        native_loaded_library *consumer = &libraries[source->handle - 1];
        for (uint8_t j = 0; j < source->dependency_count; j++) {
            uint32_t handle = plan->sources[source->dependencies[j]].handle;
            native_loaded_library *provider = &libraries[handle - 1];
            if (provider->ref_count == UINT32_MAX) {
                exec_fail(error, EXEC_ERROR_RESOURCE, "cannot retain declared shared-library dependency");
                return -POSIX_EOVERFLOW;
            }
            provider->ref_count++;
            consumer->dependency_handles[j] = handle;
        }
        consumer->scope_dependency_count = consumer->dependency_count = source->dependency_count;
    }
    return 0;
}

static int native_store_materialize_library_group(native_store *store,
        native_library_group_plan *plan, int global_scope, native_link_journal *journal,
        exec_error *error) {
    native_process_capsule *capsule = plan->capsule;
    native_module_registry *registry = native_store_registry(store);
    struct {
        uint32_t references, order;
        uint8_t global, executable_owner;
    } original[NATIVE_LOADED_LIBRARY_MAX];
    uint32_t original_libraries = capsule->loaded_library_count;
    uint32_t original_regions = capsule->region_count;
    int original_modules = registry->module_count;
    native_call_block *original_calls = registry->call_blocks;
    for (uint32_t i = 0; i < original_libraries; i++) {
        const native_loaded_library *lib = &capsule->loaded_libraries[i];
        original[i].references = lib->ref_count;
        original[i].order = lib->global_order;
        original[i].global = lib->global_scope;
        original[i].executable_owner = lib->executable_owner;
    }
    native_library_group_plan *previous_plan = store->library_group_plan;
    native_library_load_context previous_context = store->library_load_ctx;
    store->library_group_plan = plan;

    int status = 0;
    for (uint32_t step = 0; !status && step < plan->order_count; step++) {
        uint8_t index = plan->order[step];
        native_library_group_source *source = &plan->sources[index];
        if (source->loaded) {
            int slot = native_store_library_index_by_path(capsule, source->path);
            if (slot < 0) { status = -POSIX_ENOENT; break; }
            native_loaded_library *lib = &capsule->loaded_libraries[slot];
            native_library_load_activation *activation = &store->library_load_activation;
            int referring_initializer = lib->initializing && activation->active &&
                activation->tid && lib->initializer_tid == activation->tid;
            if (lib->staged || lib->unloading || lib->failed ||
                (!lib->initialized && !store->exec_preparing && !referring_initializer)) {
                status = -POSIX_EBUSY;
                break;
            }
            source->handle = (uint32_t)slot + 1;
            continue;
        }

        store->library_load_ctx = (native_library_load_context){0};
        status = native_store_stage_library(store, source, journal,
                                           !plan->startup && index == 0 && global_scope, error);
    }
    /* NEEDED back edges only require stable owners once the whole graph exists.
     * Retain every declared edge before using any of them for PIC binding. */
    if (!status) status = native_store_retain_declared_dependencies(plan, error);
    if (!status && plan->startup) status = native_store_stage_executable(store, plan, journal, error);
    if (!status) status = native_store_bind_library_group(store, plan, journal, error);
    for (uint32_t i = original_libraries; !status && i < capsule->loaded_library_count; i++)
        status = native_store_prepare_library_tls(store, capsule->loaded_libraries[i].engine, error);
    if (!status && plan->startup) {
        native_executable_startup *startup = plan->startup;
        if (native_store_adopt_executable_providers(store, &startup->link, error) != EXEC_OK)
            status = -POSIX_ENOEXEC;
        else {
            status = native_store_publish_library_scope(capsule, startup->handles,
                startup->source.dependency_count);
            if (status) exec_fail(error, EXEC_ERROR_FORMAT, "cannot publish executable dependency scope");
        }
    }
    store->library_load_ctx = previous_context;
    store->library_group_plan = previous_plan;
    if (status)
        for (uint32_t i = original_libraries; i < capsule->loaded_library_count; i++)
            native_process_capsule_forget_thread_engine(capsule, capsule->loaded_libraries[i].engine);
    native_link_finish(journal, status != 0);
    if (!status) {
        /* The initial reference on each provisional member kept it available
         * during linking. Real dependency interests own all but the root. */
        for (uint32_t i = original_libraries; i < capsule->loaded_library_count; i++) {
            int keep = plan->startup ?
                (plan->startup->link.new_refs & (UINT32_C(1) << i)) != 0 :
                i + 1 == plan->sources[0].handle;
            if (!keep) capsule->loaded_libraries[i].ref_count--;
        }
        return 0;
    }
    if (plan->startup) {
        exec_free(plan->startup->engine);
        plan->startup->engine = NULL;
    }
    capsule->region_count = original_regions;
    while (capsule->loaded_library_count > original_libraries) {
        native_loaded_library *lib = &capsule->loaded_libraries[--capsule->loaded_library_count];
        native_process_capsule_forget_thread_engine(capsule, lib->engine);
        exec_free(lib->engine);
        memset(lib, 0, sizeof(*lib));
    }
    while (registry->module_count > original_modules)
        memset(&registry->modules[--registry->module_count], 0, sizeof(*registry->modules));
    while (registry->call_blocks != original_calls) {
        native_call_block *block = registry->call_blocks;
        registry->call_blocks = block->next;
        free(block->calls);
        free(block->got_globals);
        free(block);
    }
    for (uint32_t i = 0; i < original_libraries; i++) {
        native_loaded_library *lib = &capsule->loaded_libraries[i];
        lib->ref_count = original[i].references;
        lib->global_order = original[i].order;
        lib->global_scope = original[i].global;
        lib->executable_owner = original[i].executable_owner;
    }
    return status;
}

static int native_store_run_library_group(native_store *store,
        native_library_group_plan *plan, exec_error *error) {
    /* Shared-memory PIC start code can initialize passive data that an
     * earlier member's constructor reads through a forward GOT.mem entry. */
    for (; plan->hook_phase <= NATIVE_LIBRARY_CONSTRUCT; plan->hook_phase++) {
        if (plan->hook_phase == NATIVE_LIBRARY_CONSTRUCT && !plan->hook_cursor) {
            for (uint32_t i = 0; i < plan->order_count; i++) {
                native_library_group_source *source = &plan->sources[plan->order[i]];
                if (source->loaded) continue;
                native_loaded_library *lib = &plan->capsule->loaded_libraries[source->handle - 1];
                exec_status initialized = native_store_initialize_library_tls(store, lib->engine, error);
                if (initialized != EXEC_OK) {
                    lib->failed = 1;
                    plan->capsule->loader_error = *error;
                    return -POSIX_ENOEXEC;
                }
            }
        }
        for (; plan->hook_cursor < plan->order_count; plan->hook_cursor++) {
            native_library_group_source *source = &plan->sources[plan->order[plan->hook_cursor]];
            if (source->loaded) continue;
            uint32_t index = source->handle - 1;
            native_loaded_library *lib = &plan->capsule->loaded_libraries[index];
            if (plan->hook_phase == NATIVE_LIBRARY_CONSTRUCT) {
                lib->staged = 0;
                int status = native_store_resume_library_initialization(store, index, error);
                if (status) return status;
                continue;
            }
            if (plan->hook_phase == NATIVE_LIBRARY_START && !lib->start_pending) continue;
            lib->staged = 0;
            exec_status status = native_store_library_hook(store, index,
                (native_library_hook)plan->hook_phase, error);
            if (status == EXEC_YIELD) return EXEC_YIELD;
            if (status != EXEC_OK) return -POSIX_ENOEXEC;
            plan->capsule->loaded_libraries[index].staged = 1;
        }
        if (plan->hook_phase == NATIVE_LIBRARY_START && plan->startup &&
            plan->startup->engine->has_start) {
            waste_exec_engine *engine = plan->startup->engine;
            exec_status status = exec_invoke(engine, engine->start_func, NULL, 0, NULL, NULL, error);
            if (status != EXEC_OK) {
                error->status = status;
                return -POSIX_ENOEXEC;
            }
        }
        plan->hook_cursor = 0;
    }
    return 0;
}

static exec_status native_store_link_executable(native_store *store, const uint8_t *bytes,
        size_t size, const char *path, const char *entry, waste_exec_engine **engine_out,
        uint32_t *entry_out, exec_error *error) {
    exec_error local = {0};
    if (!error) error = &local;
    if (!native_store_active_capsule(store))
        return exec_fail(error, EXEC_ERROR_FORMAT, "executable requires a process namespace");
    native_executable_startup startup = {.bytes = bytes, .size = size, .entry = entry};
    snprintf(startup.source.path, sizeof(startup.source.path), "%s", path);
    native_dylink_info dylink;
    int has_dylink = native_read_dylink(bytes, size, &dylink);
    if (has_dylink < 0)
        return exec_fail(error, EXEC_ERROR_FORMAT, "invalid executable dylink metadata");
    if (dylink.target_wasm64)
        return exec_fail(error, EXEC_ERROR_UNSUPPORTED, "64-bit executable relocations are unsupported");
    startup.link.pic = has_dylink != 0;
    wasm_module decoded;
    wasm_decode_error decode_error;
    wasm_decode_status parsed = wasm_decode_module(bytes, size, &decoded, &decode_error);
    if (parsed != WASM_DECODE_OK)
        return exec_fail(error, parsed == WASM_DECODE_OUT_OF_MEMORY ? EXEC_ERROR_RESOURCE : EXEC_ERROR_FORMAT,
                         "cannot decode executable dependencies");
    if (native_store_symbol_metadata(bytes, size, &decoded, NULL)) {
        wasm_module_dispose(&decoded);
        return exec_fail(error, EXEC_ERROR_FORMAT, "invalid executable dylink symbol metadata");
    }
    native_library_group_plan *plan = native_store_create_library_plan(store, error);
    if (!plan) {
        wasm_module_dispose(&decoded);
        return EXEC_ERROR_RESOURCE;
    }
    plan->startup = &startup;
    native_link_journal journal = {0};
    int status = native_store_executable_profile(store, &decoded, &journal, error);
    if (!status)
        status = native_store_library_plan_imports(store, plan, &startup.source, &dylink, &decoded, error);
    wasm_module_dispose(&decoded);
    if (!status) status = native_store_finish_library_plan(store, plan, error);
    if (status)
        native_link_finish(&journal, 1);
    else {
        status = native_store_materialize_library_group(store, plan, 0, &journal, error);
        if (!status) {
            *engine_out = startup.engine;
            *entry_out = startup.entry_func;
            status = native_store_run_library_group(store, plan, error);
            if (status) native_store_fail_library_initializers(plan);
        }
    }
    native_store_release_pic_imports(&startup.source);
    native_store_library_plan_release(plan);
    if (!status) return EXEC_OK;
    return error->status == EXEC_OK ? exec_fail(error, EXEC_ERROR_FORMAT, "cannot link executable group") :
                                     error->status;
}

int native_store_load_library_with_flags(native_store *store, const char *path,
                                         int global_scope, exec_error *error) {
    if (!store || !path) return -POSIX_EINVAL;
    native_process_capsule *capsule = native_store_active_capsule(store);
    if (!capsule) return -POSIX_EINVAL;
    if (capsule->loader_error.status != EXEC_OK) {
        if (error) *error = capsule->loader_error;
        return -POSIX_ENOEXEC;
    }
    native_store_reap_interrupted_unloads(store);
    store->library_load_activation.blocked_path[0] = 0;
    native_thread_execution *selected = native_process_capsule_thread(capsule);
    uint64_t tid = store->library_load_activation.active ? store->library_load_activation.tid : selected ? selected->tid : 0;
    if (native_store_library_blocked(store, tid, path))
        return -POSIX_EBUSY;
    int resumed_close = native_store_resume_interrupted_close(store, path, error);
    if (resumed_close) return resumed_close;
    native_library_load_transaction *transaction =
        native_store_find_library_transaction(store, capsule, path);
    if (transaction && transaction->dlopen_flags != store->library_load_activation.dlopen_flags)
        return -POSIX_EINVAL;
    if (!transaction) {
        int index = native_store_library_index_by_path(capsule, path);
        if (index >= 0)
            return native_store_reopen_library(store, capsule, (uint32_t)index, global_scope);
        if (store->library_load_activation.active && store->library_load_activation.token) {
            transaction = native_store_begin_library_transaction(store, capsule, path);
            if (!transaction) return -POSIX_ENOMEM;
        }
    }

    native_library_group_plan *plan = transaction ? transaction->plan : NULL;
    int status = 0;
    if (plan) {
        if (!native_store_library_plan_retain(plan)) return -POSIX_ENOMEM;
    } else {
        status = native_store_prepare_library_group(store, path, &plan, error);
        if (!status) {
            native_link_journal journal = {0};
            status = native_store_materialize_library_group(store, plan, global_scope, &journal, error);
        }
        if (status) {
            native_store_finish_library_transaction(transaction);
            native_store_library_plan_release(plan);
            return status;
        }
        if (transaction) {
            /* Materialization is synchronous and the new plan has one ref. */
            (void)native_store_library_plan_retain(plan);
            transaction->plan = plan;
        }
    }

    status = native_store_run_library_group(store, plan, error);
    if (status == EXEC_YIELD && transaction) {
        native_store_library_plan_release(plan);
        return EXEC_YIELD;
    }
    if (status) native_store_fail_library_initializers(plan);
    native_store_finish_library_transaction(transaction);
    native_store_library_plan_release(plan);
    return status;
}

int native_store_load_library(native_store *store, const char *path,
                              exec_error *error) {
    /* Engine-owned startup/provider loads remain visible in the process
     * namespace. Guest dlopen supplies the explicit POSIX scope separately. */
    return native_store_load_library_with_flags(store, path, 1, error);
}

int native_store_load_runtime_library(native_store *store, const char *path,
                                      exec_error *error) {
    native_process_capsule *capsule = native_store_active_capsule(store);
    int index = native_store_library_index_by_path(capsule, path);
    if (index >= 0 && capsule->loaded_libraries[index].executable_owner) return 0;
    int status = native_store_load_library(store, path, error);
    if (status) return status;
    index = native_store_library_index_by_path(capsule, path);
    if (index < 0) return -POSIX_ENOEXEC;
    capsule->loaded_libraries[index].executable_owner = 1;
    return 0;
}

static void native_store_run_library_dtors(waste_exec_engine *engine) {
    if (!engine) return;
    uint32_t dtors_idx;
    exec_error dtor_error = {0};
    if (exec_find_export(engine, "__wasm_call_dtors", &dtors_idx, NULL) == EXEC_OK) {
        exec_execution_control *control = engine->execution_control;
        uint64_t quantum = control ? control->pump_quantum_ns : 0;
        if (control) control->pump_quantum_ns = 0;
        (void)exec_invoke(engine, dtors_idx, NULL, 0, NULL, 0, &dtor_error);
        if (control) control->pump_quantum_ns = quantum;
    }
}

static int native_registry_unregister_engine(native_module_registry *registry,
                                          waste_exec_engine *engine) {
    int removed = 0;
    if (!registry || !engine) return 0;
    for (int i = 0; i < registry->module_count;) {
        if (registry->modules[i].engine != engine) {
            i++;
            continue;
        }
        if (i + 1 < registry->module_count)
            memmove(&registry->modules[i], &registry->modules[i + 1],
                    (size_t)(registry->module_count - i - 1) *
                        sizeof(*registry->modules));
        registry->module_count--;
        memset(&registry->modules[registry->module_count], 0,
               sizeof(*registry->modules));
        removed = 1;
    }
    return removed;
}

void native_store_release_process_libraries(
        native_store *store, native_process_capsule *capsule) {
    if (!store || !capsule) return;
    for (uint32_t i = capsule->loaded_library_count; i > 0; i--) {
        native_loaded_library *lib = &capsule->loaded_libraries[i - 1];
        waste_exec_engine *engine = lib->engine;
        if (!engine) continue;
        /* Reaping or discarding a stopped process is host-side reclamation.
         * Its guest exit path already owned any permitted finalization; do
         * not execute hooks after termination or in the waiting parent's
         * process context. Explicit live-owner release retains its legacy
         * destructor behavior. */
        if (capsule->initial_thread.state != NATIVE_PROCESS_EXITED &&
            lib->initialized && !lib->failed && !lib->unloading)
            native_store_run_library_dtors(engine);
        /* Process exit releases its complete address space even though an
         * ordinary dlclose currently leaves virtual ranges reserved.  DSO
         * engines import the process memory, so explicitly remove their data
         * mappings before the process graph is destroyed or cloned again. */
        if (lib->memory_size && engine->memory) {
            uint64_t first_page = lib->memory_base / EXEC_PAGE_SIZE;
            uint64_t last_byte = (uint64_t)lib->memory_base +
                                 lib->memory_size;
            uint64_t last_page = (last_byte + EXEC_PAGE_SIZE - 1) /
                                 EXEC_PAGE_SIZE;
            if (last_page > first_page)
                (void)exec_memory_unmap_pages(
                    engine->memory, first_page, last_page - first_page, NULL);
        }
        /* A provider loaded by this process is registered with its exact
         * engine pointer.  Inherited providers point at graph clones instead;
         * native_process_capsule_destroy owns and releases those clones. */
        int registered = native_registry_unregister_engine(
            capsule->namespace ? &capsule->namespace->registry : &store->registry,
            engine);
        if (registered || lib->unload_stage >= 2) {
            native_process_capsule_forget_thread_engine(capsule, engine);
            exec_free(engine);
        }
        lib->engine = NULL;
        lib->ref_count = 0;
        lib->executable_owner = 0;
        lib->initialized = 0;
        lib->name[0] = '\0';
        lib->path[0] = '\0';
        lib->dependency_count = 0;
        lib->scope_dependency_count = 0;
        memset(lib->dependency_handles, 0, sizeof(lib->dependency_handles));
    }
    capsule->loaded_library_count = 0;
    for (uint32_t i = 0; i < NATIVE_LOADED_LIBRARY_MAX; i++)
        if (store->library_load_transactions[i].capsule == capsule) {
            native_store_library_plan_release(store->library_load_transactions[i].plan);
            memset(&store->library_load_transactions[i], 0,
                   sizeof(store->library_load_transactions[i]));
        }
}

static void native_store_clear_library_table_references(native_store *store,
        waste_exec_engine *module, waste_exec_engine *owner) {
    if (!module) return;
    for (uint32_t i = 0; i < module->table_count; i++) {
        exec_table *table = module->tables[i];
        if (!table) continue;
        for (uint64_t j = 0; j < table->size; j++) {
            exec_table_element *entry = &table->elements[j];
            if (entry->owner && native_store_process_engine(store,
                    exec_clone_resolve(module, entry->owner)) == owner) {
                entry->owner = NULL;
                entry->func_idx = 0;
            }
        }
    }
}

static void native_store_clear_library_references(native_store *store, waste_exec_engine *engine) {
    native_process_capsule *capsule = native_store_active_capsule(store);
    if (!capsule || !engine) return;
    native_module_registry *registry = native_store_registry(store);
    native_store_clear_library_table_references(store, engine, engine);
    native_store_clear_library_table_references(store, capsule->engine, engine);
    for (uint32_t i = 0; i < capsule->linked_engine_count; i++)
        native_store_clear_library_table_references(store, capsule->linked_engines[i], engine);
    for (int i = 0; i < registry->module_count; i++)
        native_store_clear_library_table_references(store,
            native_store_process_engine(store, registry->modules[i].engine), engine);
    for (int i = 0; i < registry->orphan_count; i++)
        native_store_clear_library_table_references(store,
            native_store_process_engine(store, registry->orphan_engines[i]), engine);
}

static int native_store_module_imports(native_store *store, waste_exec_engine *module,
        waste_exec_engine *target) {
    if (!module || module == target) return 0;
    for (uint32_t i = 0; i < module->import_func_count; i++) {
        exec_function_import *import = &module->function_imports[i];
        if (import->function != native_linked_call || !import->host_data) continue;
        native_linked_func *binding = import->host_data;
        if (native_store_process_engine(store,
                exec_clone_resolve(module, binding->engine)) == target) return 1;
    }
    native_process_capsule *capsule = native_store_active_capsule(store);
    exec_table *table = capsule->engine && capsule->engine->table_count ? capsule->engine->tables[0] : NULL;
    for (uint32_t i = 0; table && i < module->import_global_count; i++) {
        uint32_t slot = module->imported_function_slots[i];
        if (slot && slot < table->size && table->elements[slot].owner &&
            native_store_process_engine(store,
                exec_clone_resolve(module, table->elements[slot].owner)) == target) return 1;
    }
    for (uint32_t i = 0; i < module->import_tag_count; i++) {
        for (uint32_t k = target->import_tag_count; k < target->tag_count; k++)
            if (module->tags[i] == target->tags[k]) return 1;
    }
    return 0;
}

static int native_store_library_group_contains(native_process_capsule *capsule,
        uint32_t members, waste_exec_engine *engine) {
    for (uint32_t i = 0; i < capsule->loaded_library_count; i++)
        if ((members & (UINT32_C(1) << i)) &&
            capsule->loaded_libraries[i].engine == engine) return 1;
    return 0;
}

static int native_store_library_has_importers(native_store *store,
        waste_exec_engine *target, uint32_t members) {
    native_process_capsule *capsule = native_store_active_capsule(store);
    native_module_registry *registry = native_store_registry(store);
    if (!native_store_library_group_contains(capsule, members, capsule->engine) &&
        native_store_module_imports(store, capsule->engine, target)) return 1;
    for (uint32_t i = 0; i < capsule->linked_engine_count; i++)
        if (!native_store_library_group_contains(capsule, members, capsule->linked_engines[i]) &&
            native_store_module_imports(store, capsule->linked_engines[i], target)) return 1;
    for (int i = 0; i < registry->module_count; i++) {
        if (registry->modules[i].owner_pid && registry->modules[i].owner_pid != store->active_pid) continue;
        waste_exec_engine *module = native_store_process_engine(store, registry->modules[i].engine);
        if (!native_store_library_group_contains(capsule, members, module) &&
            native_store_module_imports(store, module, target)) return 1;
    }
    for (int i = 0; i < registry->orphan_count; i++) {
        waste_exec_engine *module = native_store_process_engine(store, registry->orphan_engines[i]);
        if (!native_store_library_group_contains(capsule, members, module) &&
            native_store_module_imports(store, module, target)) return 1;
    }
    return 0;
}

static void native_store_unpublish_library(native_store *store, uint32_t index) {
    native_process_capsule *capsule = native_store_active_capsule(store);
    native_module_registry *registry = native_store_registry(store);
    native_loaded_library *lib = &capsule->loaded_libraries[index];
    waste_exec_engine *engine = lib->engine;
    native_store_clear_library_references(store, engine);
    if (capsule->namespace) {
        for (int i = 0; i < registry->module_count; i++) {
            waste_exec_engine *canonical = registry->modules[i].engine;
            if (native_store_process_engine(store, canonical) != engine) continue;
            (void)native_registry_unregister_engine(registry, canonical);
            if (canonical != engine) exec_free(canonical);
            break;
        }
    } else {
        (void)native_registry_unregister_engine(registry, engine);
    }
    for (uint32_t i = 0; i < capsule->linked_engine_count; i++)
        if (capsule->linked_engines[i] == engine)
            capsule->linked_engines[i] = NULL;
    native_process_capsule_forget_thread_engine(capsule, engine);
    lib->unload_stage = 2;
}

typedef struct {
    uint32_t members;
    uint32_t handles[NATIVE_LOADED_LIBRARY_MAX];
    uint8_t count;
} native_library_unload_plan;

static void native_store_library_group_postorder(native_process_capsule *capsule,
        uint32_t index, native_library_unload_plan *plan, uint8_t *colors,
        int *cyclic) {
    colors[index] = 1;
    native_loaded_library *lib = &capsule->loaded_libraries[index];
    for (uint32_t i = 0; i < lib->dependency_count; i++) {
        uint32_t target = lib->dependency_handles[i] - 1;
        if (!(plan->members & (UINT32_C(1) << target))) continue;
        if (colors[target] == 1) *cyclic = 1;
        else if (!colors[target])
            native_store_library_group_postorder(capsule, target, plan, colors, cyclic);
    }
    colors[index] = 2;
    plan->handles[plan->count++] = index + 1;
}

/* An unpublished owner retains only the pending prefix of its dependency
 * list, even after the activation that was releasing it has exited. */
static int native_store_library_edges(native_process_capsule *capsule,
        uint32_t index, uint32_t releasing_owner, uint32_t *valid,
        uint32_t *edges, uint32_t *incoming) {
    uint32_t count = capsule->loaded_library_count;
    if (count > NATIVE_LOADED_LIBRARY_MAX) return -POSIX_EINVAL;
    for (uint32_t i = 0; i < count; i++) {
        native_loaded_library *lib = &capsule->loaded_libraries[i];
        if (!lib->engine) continue;
        *valid |= UINT32_C(1) << i;
        if (lib->dependency_count > NATIVE_LOADED_LIBRARY_MAX ||
            lib->scope_dependency_count > lib->dependency_count)
            return -POSIX_EINVAL;
        uint32_t owned = lib->unload_stage >= 2 ?
            lib->unload_dependency_cursor : lib->dependency_count;
        if (owned > lib->dependency_count) return -POSIX_EINVAL;
        for (uint32_t j = 0; j < owned; j++) {
            uint32_t handle = lib->dependency_handles[j];
            if (!handle || handle > count || !capsule->loaded_libraries[handle - 1].engine)
                return -POSIX_EINVAL;
            uint32_t bit = UINT32_C(1) << (handle - 1);
            if (edges[i] & bit) return -POSIX_EINVAL;
            if (releasing_owner == i + 1 && j + 1 == owned && handle == index + 1)
                continue;
            edges[i] |= bit;
            incoming[handle - 1]++;
        }
    }
    return 0;
}

/* Compute outside interests after the requested release. The releasing owner
 * still records its pending edge until a nested close completes, so omit that
 * one edge as well as the reference being released. No counters are changed
 * until the complete group has passed admission. */
static int native_store_plan_library_unload(native_process_capsule *capsule,
        uint32_t index, uint32_t releasing_owner, native_library_unload_plan *plan) {
    uint32_t incoming[NATIVE_LOADED_LIBRARY_MAX] = {0};
    uint32_t edges[NATIVE_LOADED_LIBRARY_MAX] = {0};
    uint32_t live = 0, valid = 0;
    int status = native_store_library_edges(capsule, index, releasing_owner,
                                          &valid, edges, incoming);
    if (status) return status;
    uint32_t count = capsule->loaded_library_count;
    for (uint32_t i = 0; i < count; i++) {
        native_loaded_library *lib = &capsule->loaded_libraries[i];
        if (!lib->engine) continue;
        uint32_t refs = lib->ref_count;
        if (i == index) {
            if (!refs) return -POSIX_EINVAL;
            refs--;
        }
        if (lib->executable_owner && refs <= incoming[i]) return -POSIX_EBUSY;
        if (refs < incoming[i]) return -POSIX_EINVAL;
        if (refs > incoming[i] || lib->initializing || lib->unloading ||
            lib->failed || !lib->initialized)
            live |= UINT32_C(1) << i;
    }
    uint32_t previous;
    do {
        previous = live;
        for (uint32_t i = 0; i < count; i++)
            if (live & (UINT32_C(1) << i)) live |= edges[i];
    } while (live != previous);
    if (live & (UINT32_C(1) << index)) return 0;

    /* Include unrooted incoming owners too: an unreachable cycle may retain
     * the requested component without being reachable from it. */
    plan->members = UINT32_C(1) << index;
    do {
        previous = plan->members;
        for (uint32_t i = 0; i < count; i++) {
            uint32_t bit = UINT32_C(1) << i;
            if (!(valid & bit) || (live & bit)) continue;
            if ((plan->members & bit) || (edges[i] & plan->members))
                plan->members |= bit | (edges[i] & ~live);
        }
    } while (plan->members != previous);

    uint8_t colors[NATIVE_LOADED_LIBRARY_MAX] = {0};
    int cyclic = 0;
    native_store_library_group_postorder(capsule, index, plan, colors, &cyclic);
    for (uint32_t i = 0; i < count; i++)
        if ((plan->members & (UINT32_C(1) << i)) && !colors[i])
            native_store_library_group_postorder(capsule, i, plan, colors, &cyclic);
    for (uint32_t i = 0; i < plan->count / 2; i++) {
        uint32_t tmp = plan->handles[i];
        plan->handles[i] = plan->handles[plan->count - 1 - i];
        plan->handles[plan->count - 1 - i] = tmp;
    }
    return cyclic;
}

static int native_store_library_group_pinned(native_process_capsule *capsule,
        uint32_t members, uint32_t scoped) {
    for (uint32_t i = 0; i < capsule->callback_pin_count; i++) {
        native_callback_pin *pin = &capsule->callback_pins[i];
        if (!pin->id) continue;
        uint32_t code = pin->library && pin->library <= NATIVE_LOADED_LIBRARY_MAX ?
            UINT32_C(1) << (pin->library - 1) : 0;
        uint32_t home = pin->dso_library && pin->dso_library <= NATIVE_LOADED_LIBRARY_MAX ?
            UINT32_C(1) << (pin->dso_library - 1) : 0;
        if (!(members & (code | home))) continue;
        if ((scoped & home) &&
            (pin->flags & (NATIVE_CALLBACK_UNLOAD_SCOPE | NATIVE_CALLBACK_PUBLISHED | NATIVE_CALLBACK_RUNNING)) ==
                (NATIVE_CALLBACK_UNLOAD_SCOPE | NATIVE_CALLBACK_PUBLISHED)) continue;
        return 1;
    }
    return 0;
}

static int native_store_library_in_use(native_store *store, waste_exec_engine *engine,
        uint32_t members) {
    native_process_capsule *capsule = native_store_active_capsule(store);
    return native_store_library_has_importers(store, engine, members) ||
        native_process_capsule_thread_engine_busy(capsule, engine) ||
        (capsule->thread_finalizer_owner && native_store_process_engine(store,
            exec_clone_resolve(capsule->engine, capsule->thread_finalizer_owner)) == engine);
}

static int native_store_library_needs_destructor(const native_loaded_library *lib) {
    uint32_t hook;
    return !lib->unload_stage && !lib->unload_skip_destructor &&
        exec_find_export(lib->engine, "__wasm_call_dtors", &hook, NULL) == EXEC_OK;
}

/* Recover at a boundary where the canceled thread's frames have been dropped.
 * Hookless dependencies can be retired here too. A dependency whose destructor
 * still needs to run keeps its last incoming edges for a later release. */
void native_store_reap_interrupted_unloads(native_store *store) {
    native_process_capsule *capsule = native_store_active_capsule(store);
    if (!capsule || capsule->loader_error.status != EXEC_OK) return;
    uint32_t count = capsule->loaded_library_count;
    native_loaded_library *libraries = capsule->loaded_libraries;
    uint32_t candidates = 0, hookless = 0;
    for (uint32_t i = 0; i < count; i++)
        if (libraries[i].unload_abandoned && !libraries[i].unloading)
            candidates |= UINT32_C(1) << i;
    if (!candidates) return;

    uint32_t incoming[NATIVE_LOADED_LIBRARY_MAX] = {0};
    uint32_t edges[NATIVE_LOADED_LIBRARY_MAX] = {0};
    uint32_t valid = 0;
    if (native_store_library_edges(capsule, 0, 0, &valid, edges, incoming)) return;
    for (uint32_t i = 0; i < count; i++) {
        native_loaded_library *lib = &libraries[i];
        if (lib->engine && lib->initialized && !lib->failed && !lib->initializing &&
            !lib->unloading && !lib->staged &&
            !native_store_library_needs_destructor(lib))
            hookless |= UINT32_C(1) << i;
    }
    uint32_t before;
    do {
        before = candidates;
        for (uint32_t i = 0; i < count; i++)
            if (candidates & (UINT32_C(1) << i)) candidates |= edges[i] & hookless;
    } while (candidates != before);

    uint32_t live = valid & ~candidates;
    for (uint32_t i = 0; i < count; i++) {
        uint32_t bit = UINT32_C(1) << i;
        if (!(candidates & bit)) continue;
        native_loaded_library *lib = &libraries[i];
        uint32_t refs = incoming[i] + (lib->unload_abandoned && lib->unload_user_release);
        if (lib->ref_count < refs) return;
        if (lib->ref_count > refs || lib->executable_owner ||
            native_store_library_needs_destructor(lib) ||
            native_store_library_group_pinned(capsule, bit, 0) ||
            native_process_capsule_thread_engine_busy(capsule, lib->engine) ||
            (capsule->thread_finalizer_owner && native_store_process_engine(store,
                exec_clone_resolve(capsule->engine, capsule->thread_finalizer_owner)) == lib->engine))
            live |= bit;
    }

    /* Recompute released edges as additional survivors are found. Preserve a
     * surviving member's activation and any owners of its last reference. */
    uint32_t removed[NATIVE_LOADED_LIBRARY_MAX];
    do {
        before = live;
        uint32_t retiring = candidates & ~before;
        memset(removed, 0, sizeof(removed));
        for (uint32_t i = 0; i < count; i++) {
            uint32_t bit = UINT32_C(1) << i;
            if (before & bit) live |= edges[i];
            if (!(retiring & bit)) continue;
            if (native_store_library_has_importers(store, libraries[i].engine, retiring))
                live |= bit;
            for (uint32_t j = 0; j < count; j++)
                if (edges[i] & (UINT32_C(1) << j)) removed[j]++;
        }
        for (uint32_t i = 0; i < count; i++) {
            uint32_t bit = UINT32_C(1) << i;
            if (!(before & bit)) continue;
            for (uint32_t j = 0; j < count; j++) {
                uint32_t owner = UINT32_C(1) << j;
                if (!(retiring & owner)) continue;
                if ((removed[i] >= libraries[i].ref_count && (edges[j] & bit)) ||
                    (libraries[i].unload_abandoned && libraries[j].unload_abandoned &&
                     native_store_same_unload(&libraries[i], &libraries[j])))
                    live |= owner;
            }
        }
    } while (live != before);

    uint32_t retiring = candidates & ~live;
    for (uint32_t i = 0; i < count; i++) {
        if ((retiring & (UINT32_C(1) << i)) && libraries[i].unload_stage < 2)
            native_store_unpublish_library(store, i);
    }
    for (uint32_t i = 0; i < count; i++) {
        native_loaded_library *lib = &libraries[i];
        if (live & (UINT32_C(1) << i)) lib->ref_count -= removed[i];
        if (!(retiring & (UINT32_C(1) << i))) continue;
        native_store_wake_library_waiters(capsule, lib->path);
        exec_free(lib->engine);
        memset(lib, 0, sizeof(*lib));
    }
}

static int native_store_unload_library_impl(native_store *store, uint32_t index,
        exec_error *error, uint32_t releasing_owner, int recovering);

static int native_store_fail_library_group(native_store *store, uint32_t root,
        exec_error *error, int status) {
    native_process_capsule *capsule = native_store_active_capsule(store);
    native_loaded_library *journal = &capsule->loaded_libraries[root];
    for (uint32_t i = 0; i < journal->unload_group_count; i++) {
        native_loaded_library *member = &capsule->loaded_libraries[journal->unload_group_handles[i] - 1];
        member->failed = 1;
        member->unloading = member->initializing = 0;
        native_store_wake_library_waiters(capsule, member->path);
    }
    if (error->status == EXEC_OK)
        exec_fail(error, EXEC_ERROR_TRAP, "shared-library retention group teardown failed");
    if (capsule->loader_error.status == EXEC_OK) capsule->loader_error = *error;
    return status;
}

static int native_store_unload_library_group(native_store *store, uint32_t root,
        exec_error *error, int recovering) {
    native_process_capsule *capsule = native_store_active_capsule(store);
    native_loaded_library *journal = &capsule->loaded_libraries[root];
    uint32_t members = 0;
    for (uint32_t i = 0; i < journal->unload_group_count; i++)
        members |= UINT32_C(1) << (journal->unload_group_handles[i] - 1);
    while (!journal->unload_group_stage &&
           journal->unload_group_cursor < journal->unload_group_count) {
        uint32_t index = journal->unload_group_handles[journal->unload_group_cursor] - 1;
        exec_status status = capsule->loaded_libraries[index].unload_skip_destructor ?
            EXEC_OK : native_store_library_hook(store, index, NATIVE_LIBRARY_DESTRUCT, error);
        journal = &capsule->loaded_libraries[root];
        if (status == EXEC_YIELD) return EXEC_YIELD;
        if (status != EXEC_OK)
            return native_store_fail_library_group(store, root, error, -POSIX_ENOEXEC);
        capsule->loaded_libraries[index].unload_stage = 1;
        journal->unload_group_cursor++;
    }
    if (!journal->unload_group_stage) {
        if (native_store_library_group_pinned(capsule, members, 0)) {
            if (recovering) return -POSIX_EBUSY;
            exec_fail(error, EXEC_ERROR_TRAP, "shared-library teardown left live callback registrations");
            return native_store_fail_library_group(store, root, error, -POSIX_ENOEXEC);
        }
        /* A peer can use an existing function pointer while a hook yields.
         * Admission alone cannot prove it has finished when hooks return. */
        for (uint32_t i = 0; i < journal->unload_group_count; i++) {
            waste_exec_engine *engine = capsule->loaded_libraries[
                journal->unload_group_handles[i] - 1].engine;
            if (native_store_library_in_use(store, engine, members)) {
                if (recovering) return -POSIX_EBUSY;
                exec_fail(error, EXEC_ERROR_TRAP, "shared-library teardown left active member references");
                return native_store_fail_library_group(store, root, error, -POSIX_ENOEXEC);
            }
        }
        /* All hooks have finished while every peer was still published. No
         * member may be freed until all pending outside releases complete. */
        for (uint32_t i = 0; i < journal->unload_group_count; i++)
            native_store_unpublish_library(store, journal->unload_group_handles[i] - 1);
        journal->unload_group_stage = 1;
        journal->unload_group_cursor = 0;
    }
    while (journal->unload_group_cursor < journal->unload_group_count) {
        uint32_t index = journal->unload_group_handles[journal->unload_group_cursor] - 1;
        native_loaded_library *member = &capsule->loaded_libraries[index];
        while (member->unload_dependency_cursor) {
            uint32_t handle = member->dependency_handles[member->unload_dependency_cursor - 1];
            int status = 0;
            if (members & (UINT32_C(1) << (handle - 1))) {
                native_loaded_library *provider = &capsule->loaded_libraries[handle - 1];
                if (!provider->ref_count) status = -POSIX_EINVAL;
                else provider->ref_count--;
            } else {
                status = native_store_unload_library_impl(store, handle - 1, error, index + 1, recovering);
            }
            journal = &capsule->loaded_libraries[root];
            member = &capsule->loaded_libraries[index];
            if (status == EXEC_YIELD || (recovering && status == -POSIX_EBUSY)) return status;
            if (status)
                return native_store_fail_library_group(store, root, error, status);
            member->unload_dependency_cursor--;
        }
        journal->unload_group_cursor++;
    }
    if (!journal->ref_count)
        return native_store_fail_library_group(store, root, error, -POSIX_EINVAL);
    journal->ref_count--; /* Consume the outside release reserved at admission. */
    for (uint32_t i = 0; i < journal->unload_group_count; i++)
        if (capsule->loaded_libraries[journal->unload_group_handles[i] - 1].ref_count)
            return native_store_fail_library_group(store, root, error, -POSIX_EINVAL);
    native_library_unload_plan retired = {.count = journal->unload_group_count};
    memcpy(retired.handles, journal->unload_group_handles,
           (size_t)retired.count * sizeof(retired.handles[0]));
    for (uint32_t i = 0; i < retired.count; i++) {
        native_loaded_library *member = &capsule->loaded_libraries[retired.handles[i] - 1];
        char path[NATIVE_EXEC_PATH_MAX];
        snprintf(path, sizeof(path), "%s", member->path);
        exec_free(member->engine);
        memset(member, 0, sizeof(*member));
        native_store_wake_library_waiters(capsule, path);
    }
    return 0;
}

static int native_store_unload_library_impl(native_store *store, uint32_t index,
        exec_error *error, uint32_t releasing_owner, int recovering) {
    exec_error local_error = {0};
    if (!error) error = &local_error;
    if (!store) return -POSIX_EINVAL;
    native_process_capsule *capsule = native_store_active_capsule(store);
    if (!capsule) return -POSIX_EINVAL;
    if (index >= capsule->loaded_library_count) return -POSIX_EINVAL;
    native_loaded_library *lib = &capsule->loaded_libraries[index];
    if (!lib->engine || !lib->ref_count) return -POSIX_EINVAL;
    native_library_load_activation *activation = &store->library_load_activation;
    int resume_unload = native_store_owns_unload(activation, lib);
    if (lib->staged || (lib->failed && !(recovering && resume_unload && lib->unload_abandoned)))
        return -POSIX_EBUSY;
    if (lib->unloading && !resume_unload) return -POSIX_EBUSY;
    if (lib->unload_group_root) {
        if (lib->unload_group_root != index + 1 || !resume_unload) return -POSIX_EBUSY;
        return native_store_unload_library_group(store, index, error, recovering);
    }
    if (!resume_unload) {
        native_library_unload_plan plan = {0};
        int grouped = native_store_plan_library_unload(capsule, index, releasing_owner, &plan);
        if (grouped < 0) return grouped;
        if (grouped) {
            for (uint32_t i = 0; i < plan.count; i++) {
                native_loaded_library *member = &capsule->loaded_libraries[plan.handles[i] - 1];
                if (native_store_library_in_use(store, member->engine, plan.members))
                    return -POSIX_EBUSY;
            }
            if (native_store_library_group_pinned(capsule, plan.members, plan.members)) return -POSIX_EBUSY;
            native_thread_execution *thread = native_process_capsule_thread(capsule);
            for (uint32_t i = 0; i < plan.count; i++) {
                native_loaded_library *member = &capsule->loaded_libraries[plan.handles[i] - 1];
                member->unloading = 1;
                member->unload_stage = 0;
                member->unload_dependency_cursor = member->dependency_count;
                member->unload_group_root = index + 1;
                member->unloader_tid = thread ? thread->tid : 0;
                if (activation->active && activation->caller && activation->token) {
                    member->unloader_caller = activation->caller;
                    member->unloader_depth = activation->depth;
                    member->unloader_tid = activation->tid;
                    member->unloader_token = activation->token;
                }
            }
            lib->unload_user_release = !releasing_owner;
            lib->unload_group_count = plan.count;
            lib->unload_group_cursor = lib->unload_group_stage = 0;
            memcpy(lib->unload_group_handles, plan.handles,
                   (size_t)plan.count * sizeof(plan.handles[0]));
            return native_store_unload_library_group(store, index, error, recovering);
        }
    }
    if (lib->ref_count > 1) { lib->ref_count--; return 0; }
    if (lib->initializing && !resume_unload) return -POSIX_EBUSY;

    uint8_t dependency_count = lib->dependency_count;
    if (dependency_count > NATIVE_LOADED_LIBRARY_MAX) return -POSIX_EINVAL;

    waste_exec_engine *engine = lib->engine;
    char unload_path[NATIVE_EXEC_PATH_MAX];
    snprintf(unload_path, sizeof(unload_path), "%s", lib->path);

    /* An imported callback table entry can name its importer's wrapper. Keep
     * every live import edge intact, so retaining that owner also retains its
     * provider chain. Resolve the selected process's fork bindings. */
    if (!resume_unload) {
        uint32_t bit = UINT32_C(1) << index;
        if (native_store_library_in_use(store, engine, 0) ||
            native_store_library_group_pinned(capsule, bit, bit)) return -POSIX_EBUSY;
    }

    /* Run __wasm_call_dtors if the library exports a destructor. */
    if (!resume_unload) {
        native_thread_execution *thread = native_process_capsule_thread(capsule);
        lib->unloader_tid = thread ? thread->tid : 0;
        if (activation->active && activation->caller && activation->token) {
            lib->unloader_caller = activation->caller;
            lib->unloader_depth = activation->depth;
            lib->unloader_tid = activation->tid;
            lib->unloader_token = activation->token;
        }
        lib->unloading = 1;
        lib->unload_stage = 0;
        lib->unload_dependency_cursor = dependency_count;
        lib->unload_user_release = !releasing_owner;
    }

    if (lib->unload_stage == 0) {
        /* Run __wasm_call_dtors if the library exports a destructor. */
        exec_status dtor_status = lib->unload_skip_destructor ? EXEC_OK :
            native_store_library_hook(store, index, NATIVE_LIBRARY_DESTRUCT, error);
        lib = &capsule->loaded_libraries[index];
        if (dtor_status == EXEC_YIELD && native_store_owns_unload(activation, lib)) return EXEC_YIELD;
        if (dtor_status != EXEC_OK) {
            lib->unloading = 0;
            native_store_wake_library_waiters(capsule, unload_path);
            return -POSIX_ENOEXEC;
        }
        lib->unload_stage = 1;
    }

    if (lib->unload_stage == 1) {
        /* Hooks can yield while another thread still uses a function pointer. */
        int pinned = native_store_library_group_pinned(capsule, UINT32_C(1) << index, 0);
        if (pinned || native_store_library_in_use(store, engine, 0)) {
            if (recovering) return -POSIX_EBUSY;
            lib->failed = 1;
            lib->unloading = 0;
            native_store_wake_library_waiters(capsule, unload_path);
            exec_fail(error, EXEC_ERROR_TRAP, pinned ?
                "shared-library teardown left live callback registrations" :
                "shared-library teardown left active references");
            capsule->loader_error = *error;
            return -POSIX_ENOEXEC;
        }
        /* Unpublish the importer after its destructor and before releasing
         * provider references. Keep its engine and stable slot alive so a
         * dependent destructor may yield and resume this transaction. */
        native_store_unpublish_library(store, index);
    }

    /* Provider destructors unwind in reverse import order. Retain the cursor
     * and importer slot across yields from any nested provider destructor. */
    while (lib->unload_dependency_cursor) {
        uint32_t dependency = lib->dependency_handles[
            lib->unload_dependency_cursor - 1];
        int status = dependency && dependency <= capsule->loaded_library_count ?
            native_store_unload_library_impl(store, dependency - 1,
                error, index + 1, recovering) : -POSIX_EINVAL;
        lib = &capsule->loaded_libraries[index];
        if (status == EXEC_YIELD || (recovering && status == -POSIX_EBUSY)) return status;
        if (status != 0) {
            lib->failed = 1;
            lib->unloading = 0;
            if (capsule->loader_error.status == EXEC_OK && error &&
                error->status != EXEC_OK)
                capsule->loader_error = *error;
            native_store_wake_library_waiters(capsule, unload_path);
            return status;
        }
        lib->unload_dependency_cursor--;
    }

    /* Mark the slot as unused.  The slot is not compacted so that existing
     * dlopen handles (1-based indices) remain stable for other callers. */
    if (engine) exec_free(engine);
    /* A destructor may have loaded another DSO and grown this metadata. */
    lib = &capsule->loaded_libraries[index];
    memset(lib, 0, sizeof(*lib));
    native_store_wake_library_waiters(capsule, unload_path);
    return 0;
}

/* Transfer a paused close to a live guest dlopen. The saved hook and
 * dependency cursors belong to the close. Evaluator frames belong to the
 * thread that actually entered each hook. */
static int native_store_resume_interrupted_close(native_store *store,
        const char *path, exec_error *error) {
    native_library_load_activation *activation = &store->library_load_activation;
    if (!activation->active || !activation->caller || !activation->token) return 0;
    native_process_capsule *capsule = native_store_active_capsule(store);
    native_loaded_library *libraries = capsule->loaded_libraries;
    uint32_t count = capsule->loaded_library_count;
    int root = native_store_library_index_by_path(capsule, path);
    if (root < 0 || !libraries[root].unload_abandoned ||
        !libraries[root].unload_user_release) return 0;
    if (libraries[root].unloading && !native_store_owns_unload(activation, &libraries[root]))
        return -POSIX_EBUSY;

    if (!libraries[root].unloading) {
        uint32_t members = 0, scoped = 0;
        for (uint32_t i = 0; i < count; i++) {
            native_loaded_library *lib = &libraries[i];
            if (!lib->unload_abandoned || !native_store_same_unload(&libraries[root], lib))
                continue;
            uint32_t bit = UINT32_C(1) << i;
            members |= bit;
            if (native_store_library_needs_destructor(lib)) scoped |= bit;
        }
        if (native_store_library_group_pinned(capsule, members, scoped)) return -POSIX_EBUSY;
        uint32_t valid = 0;
        uint32_t edges[NATIVE_LOADED_LIBRARY_MAX] = {0};
        uint32_t incoming[NATIVE_LOADED_LIBRARY_MAX] = {0};
        int status = native_store_library_edges(capsule, 0, 0, &valid, edges, incoming);
        if (status) return status;
        for (uint32_t i = 0; i < count; i++) {
            native_loaded_library *lib = &libraries[i];
            if (!(members & (UINT32_C(1) << i))) {
                if (edges[i] & members) return -POSIX_EBUSY;
            } else if (lib->ref_count != incoming[i] + lib->unload_user_release ||
                lib->executable_owner || native_store_library_in_use(store, lib->engine, members)) {
                return -POSIX_EBUSY;
            }
        }
        for (uint32_t i = 0; i < count; i++) {
            if (!(members & (UINT32_C(1) << i))) continue;
            native_loaded_library *lib = &libraries[i];
            lib->unloading = 1;
            lib->unloader_caller = activation->caller;
            lib->unloader_depth = activation->depth;
            lib->unloader_tid = activation->tid;
            lib->unloader_token = activation->token;
        }
    }

    int status = native_store_unload_library_impl(store, (uint32_t)root, error, 0, 1);
    if (status && status != EXEC_YIELD) {
        /* A busy provider may release its interest later. Keep work that
         * already committed and let another activation retry the journal. */
        for (uint32_t i = 0; i < capsule->loaded_library_count; i++) {
            native_loaded_library *lib = &capsule->loaded_libraries[i];
            if (!native_store_owns_unload(activation, lib)) continue;
            lib->unloading = 0;
            lib->unload_abandoned = lib->failed = 1;
            native_store_wake_library_waiters(capsule, lib->path);
        }
    }
    return status;
}

int native_store_unload_library_with_error(native_store *store, uint32_t index,
        exec_error *error) {
    return native_store_unload_library_impl(store, index, error, 0, 0);
}

int native_store_unload_library(native_store *store, uint32_t index) {
    return native_store_unload_library_with_error(store, index, NULL);
}
