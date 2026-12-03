#include "store.h"

#include <stdlib.h>
#include <string.h>

/* This profile covers linker templates/relocations, not arbitrary guest
 * constructors. Reachable calls stay in this module; no host service, table,
 * segment lifetime or process-global mutation can escape a failed creation. */
static int validate_initializer(waste_exec_engine *engine, uint32_t function) {
    uint32_t pending[NATIVE_THREAD_TLS_MAX], count = 1;
    pending[0] = function;
    for (uint32_t at = 0; at < count; at++) {
        uint32_t index = pending[at];
        if (index < engine->import_func_count ||
            index - engine->import_func_count >= engine->func_count) return -POSIX_ENOSYS;
        exec_error error = {0};
        exec_status status = exec_materialize_function(engine, index - engine->import_func_count, &error);
        if (status != EXEC_OK) return status == EXEC_ERROR_RESOURCE ? -POSIX_ENOMEM : -POSIX_ENOSYS;
        const exec_func *body = &engine->funcs[index - engine->import_func_count];
        for (uint32_t i = 0; i < body->code_size; i++) {
            const exec_instr *instruction = &body->code[i];
            uint32_t op = instruction->opcode;
            if (op == 0x10 || op == 0x12) {
                uint32_t target = instruction->u32_imm, found = 0;
                for (uint32_t j = 0; j < count; j++) if (pending[j] == target) found = 1;
                if (found) continue;
                if (count == NATIVE_THREAD_TLS_MAX) return -POSIX_ENOSYS;
                pending[count++] = target;
            } else if (op == 0x24) {
                uint8_t kind = engine->abi_global_kinds[instruction->u32_imm];
                if (kind != EXEC_ABI_GLOBAL_STACK && kind != EXEC_ABI_GLOBAL_TLS) return -POSIX_ENOSYS;
            } else if (op <= 0x05 || (op >= 0x0b && op <= 0x0f) ||
                       (op >= 0x1a && op <= 0x1c) || (op >= 0x20 && op <= 0x23) ||
                       (op >= 0x28 && op <= 0x3f) || (op >= 0x41 && op <= 0xc4) ||
                       (op == 0xfc && (instruction->simd_op == 8 ||
                                      instruction->simd_op == 10 || instruction->simd_op == 11))) {
                continue;
            } else return -POSIX_ENOSYS;
        }
    }
    return 0;
}

static int tls_profile(native_process_capsule *capsule, exec_global *global,
        native_thread_tls_initializer *initializer, native_thread_tls_layout *layout) {
    native_thread_execution *initial = &capsule->initial_thread;
    waste_exec_engine *owner = NULL;
    for (uint32_t i = 0; i < initial->module_count; i++) {
        waste_exec_engine *engine = initial->modules[i].engine;
        for (uint32_t j = engine->import_global_count; j < engine->global_count; j++)
            if (engine->globals[j] == global) owner = engine;
    }
    if (!owner || owner->memory_count != 1 || owner->memory != capsule->engine->memory)
        return -POSIX_ENOSYS;
    exec_global *base = NULL, *size = NULL, *alignment = NULL;
    exec_error error = {0};
    uint32_t function = 0, type_index = 0;
    if (exec_find_export_global(owner, "__tls_base", &base, &error) != EXEC_OK || base != global ||
        exec_find_export_global(owner, "__tls_size", &size, &error) != EXEC_OK ||
        exec_find_export_global(owner, "__tls_align", &alignment, &error) != EXEC_OK ||
        size->mutable_ || alignment->mutable_ || size->value.type != WASM_VALTYPE_I32 ||
        alignment->value.type != WASM_VALTYPE_I32 ||
        exec_find_export(owner, "__wasm_init_tls", &function, &error) != EXEC_OK ||
        exec_get_func_type_index(owner, function, &type_index, &error) != EXEC_OK)
        return -POSIX_ENOSYS;
    const exec_func_type *type = &owner->types[type_index];
    if (type->param_count != 1 || type->params[0] != WASM_VALTYPE_I32 || type->result_count)
        return -POSIX_ENOSYS;
    uint32_t bytes = (uint32_t)size->value.i32, align = (uint32_t)alignment->value.i32;
    if (!bytes && !align) align = 1;
    if (!align || (align & (align - 1))) return -POSIX_ENOSYS;
    int status = validate_initializer(owner, function);
    if (status) return status;
    *initializer = (native_thread_tls_initializer){owner, global, function, 0};
    /* Empty templates still receive one distinct base for context identity. */
    *layout = (native_thread_tls_layout){bytes ? bytes : 1, align};
    return 0;
}

int native_store_prepare_library_tls(native_store *store, waste_exec_engine *engine, exec_error *error) {
    native_process_capsule *capsule = native_store_active_capsule(store);
    native_thread_execution *initial = &capsule->initial_thread;
    uint32_t index = 0;
    while (index < initial->module_count && initial->modules[index].engine != engine) index++;
    if (index == initial->module_count || !initial->modules[index].tls_pending) return 0;
    native_thread_tls_initializer initializer;
    native_thread_tls_layout layout;
    int status = tls_profile(capsule, initial->modules[index].tls_global, &initializer, &layout);
    for (native_thread_execution *thread = initial; !status && thread; thread = thread->next) {
        native_thread_storage *storage = NULL;
        status = native_store_prepare_thread_storage(store, 0, 0, &layout, 1, &storage);
        if (status) break;
        storage->tls_owner = engine;
        storage->owner_tid = thread->tid;
        for (uint32_t i = 0; i < thread->module_count; i++)
            if (thread->modules[i].tls_global == initializer.global)
                thread->modules[i].tls_base = storage->tls[0].base;
    }
    if (status) {
        native_thread_storage_forget_module(capsule, engine);
        exec_fail(error, status == -POSIX_ENOMEM ? EXEC_ERROR_RESOURCE : EXEC_ERROR_UNSUPPORTED,
                  "cannot prepare late library TLS");
    } else {
        native_thread_execution *selected = native_process_capsule_thread(capsule);
        selected->modules[index].tls_global->value.i32 = (int32_t)selected->modules[index].tls_base;
    }
    return status;
}

typedef struct {
    exec_memory_access_check previous;
    void *context;
    uint64_t stack_low, stack_high, tls_low, tls_high;
} library_tls_guard;

static int library_tls_access(const exec_memory *memory, uint64_t offset, size_t length,
        uint8_t access, void *context, void *error) {
    library_tls_guard *guard = context;
    if (access & EXEC_MEMORY_PROT_WRITE) {
        int stack = offset >= guard->stack_low && offset <= guard->stack_high &&
            length <= guard->stack_high - offset;
        int tls = offset >= guard->tls_low && offset <= guard->tls_high &&
            length <= guard->tls_high - offset;
        if (!stack && !tls)
            return exec_fail(error, EXEC_ERROR_UNSUPPORTED, "late TLS initializer writes outside its storage");
    }
    return guard->previous ? guard->previous(memory, offset, length, access, guard->context, error) : 0;
}

exec_status native_store_initialize_library_tls(native_store *store, waste_exec_engine *engine,
        exec_error *error) {
    native_process_capsule *capsule = native_store_active_capsule(store);
    native_thread_execution *selected = native_process_capsule_thread(capsule);
    uint32_t index = 0;
    while (index < selected->module_count && selected->modules[index].engine != engine) index++;
    if (index == selected->module_count || !selected->modules[index].tls_pending) return EXEC_OK;
    native_thread_tls_initializer init;
    native_thread_tls_layout layout;
    int prepared = tls_profile(capsule, selected->modules[index].tls_global, &init, &layout);
    if (prepared) return exec_fail(error, prepared == -POSIX_ENOMEM ? EXEC_ERROR_RESOURCE : EXEC_ERROR_UNSUPPORTED,
                                   "invalid late TLS initializer");
    /* A private scratch stack avoids modifying suspended callers or consuming
     * their configured stack limit. It is an internal TLS-only arena. */
    native_thread_tls_layout scratch_layout = {EXEC_PAGE_SIZE, 16};
    native_thread_storage *scratch = NULL;
    if (native_store_prepare_thread_storage(store, 0, 0, &scratch_layout, 1, &scratch))
        return exec_fail(error, EXEC_ERROR_RESOURCE, "late TLS scratch allocation failed");
    scratch->stack_high = scratch->tls[0].base + scratch_layout.size;
    exec_memory *memory = engine->memory;
    library_tls_guard guard = {.previous = memory->access_check, .context = memory->access_check_context,
        .stack_low = scratch->stack_low, .stack_high = scratch->stack_high};
    native_thread_storage *original_storage = selected->storage;
    exec_global *stack = capsule->thread_stack_global;
    uint32_t original_stack = stack ? (uint32_t)stack->value.i32 : 0;
    uint32_t original_tls = (uint32_t)init.global->value.i32;
    uint64_t quantum = store->execution_control.pump_quantum_ns;
    memory->fast_access_mask = 0;
    memory->access_check = library_tls_access;
    memory->access_check_context = &guard;
    exec_memory_invalidate_fast_cache(memory);
    selected->storage = scratch;
    store->execution_control.fast_stack_bounds_valid = 0;
    store->execution_control.pump_quantum_ns = 0;
    exec_status status = EXEC_OK;
    for (native_thread_execution *thread = &capsule->initial_thread; thread; thread = thread->next) {
        native_thread_module *module = &thread->modules[index];
        guard.tls_low = module->tls_base;
        guard.tls_high = guard.tls_low + layout.size;
        init.global->value.i32 = (int32_t)module->tls_base;
        if (stack) stack->value.i32 = (int32_t)scratch->stack_high;
        wasm_value argument = {.type = WASM_VALTYPE_I32, .i32 = (int32_t)module->tls_base};
        status = exec_invoke(engine, init.function, &argument, 1, NULL, NULL, error);
        if (status != EXEC_OK) break;
        if ((uint32_t)init.global->value.i32 != module->tls_base ||
            (stack && (uint32_t)stack->value.i32 != scratch->stack_high)) {
            status = exec_fail(error, EXEC_ERROR_UNSUPPORTED, "late TLS initializer changed its ABI context");
            break;
        }
    }
    /* No permitted initializer can publish guest callbacks or service waits. */
    if (status != EXEC_OK) exec_evaluator_state_destroy(&engine->evaluator);
    store->execution_control.pump_quantum_ns = quantum;
    selected->storage = original_storage;
    store->execution_control.fast_stack_bounds_valid = 0;
    if (stack) stack->value.i32 = (int32_t)original_stack;
    init.global->value.i32 = (int32_t)original_tls;
    memory->access_check = guard.previous;
    memory->access_check_context = guard.context;
    exec_memory_invalidate_fast_cache(memory);
    native_process_sync_memory_access_flags(capsule);
    (void)native_store_release_thread_storage(store, scratch);
    if (status == EXEC_OK)
        for (native_thread_execution *thread = &capsule->initial_thread; thread; thread = thread->next)
            thread->modules[index].tls_pending = 0;
    else if (status == EXEC_YIELD)
        status = exec_fail(error, EXEC_ERROR_UNSUPPORTED, "late TLS initializer cannot suspend");
    return status;
}

static int engine_has_tls(const waste_exec_engine *engine) {
    if (engine) for (uint32_t i = 0; i < engine->global_count; i++)
        if (engine->abi_global_kinds[i] == EXEC_ABI_GLOBAL_TLS) return 1;
    return 0;
}

int native_store_graph_has_tls(native_store *store, waste_exec_engine *root) {
    /* Native automatic startup belongs to the explicit shared-v1 profile.
     * Legacy ABI/debug globals alone do not opt an image into that contract. */
    if (!root || !root->memory || !root->memory->is_shared) return 0;
    if (engine_has_tls(root)) return 1;
    native_module_registry *registry = native_store_registry(store);
    for (int i = 0; i < registry->module_count; i++)
        if ((!registry->modules[i].owner_pid || registry->modules[i].owner_pid == store->active_pid) &&
            engine_has_tls(native_store_process_engine(store, registry->modules[i].engine))) return 1;
    for (int i = 0; i < registry->orphan_count; i++)
        if (engine_has_tls(native_store_process_engine(store, registry->orphan_engines[i]))) return 1;
    return 0;
}

static int collect_initializers(native_process_capsule *capsule,
        native_thread_tls_initializer **out, native_thread_tls_layout *layouts, uint32_t *count) {
    native_thread_execution *thread = native_process_capsule_thread(capsule);
    exec_global *globals[NATIVE_THREAD_TLS_MAX];
    uint32_t total = 0;
    for (uint32_t i = 0; i < thread->module_count; i++) {
        exec_global *global = thread->modules[i].tls_global;
        if (!global) continue;
        uint32_t j = 0;
        while (j < total && globals[j] != global) j++;
        if (j != total) continue;
        if (total == NATIVE_THREAD_TLS_MAX) return -POSIX_ENOSYS;
        globals[total++] = global;
    }
    native_thread_tls_initializer *plan = total ? calloc(total, sizeof(*plan)) : NULL;
    if (total && !plan) return -POSIX_ENOMEM;
    for (uint32_t i = 0; i < total; i++) {
        int status = tls_profile(capsule, globals[i], &plan[i], &layouts[i]);
        if (status) { free(plan); return status; }
    }
    *out = plan;
    *count = total;
    return 0;
}

int native_store_prepare_main_tls(native_store *store) {
    native_process_capsule *capsule = native_store_active_capsule(store);
    if (!capsule || capsule->thread_count != 1 || capsule->selected_tid != capsule->initial_thread.tid ||
        capsule->initial_thread.storage || capsule->initial_thread.tls_initializing)
        return -POSIX_EINVAL;
    if (!native_store_graph_has_tls(store, capsule->engine)) return 0;
    /* Preloaded DSOs borrowed the resource provider's temporary stack before
     * the executable existed. Rebind only those explicit imported aliases;
     * a provider defining its own unrelated stack remains incompatible. */
    exec_global *stack = NULL, *temporary = NULL;
    if (exec_find_export_global(capsule->engine, "__stack_pointer", &stack, NULL) != EXEC_OK)
        return -POSIX_ENOSYS;
    native_module_registry *registry = native_store_registry(store);
    for (int i = 0; i < registry->module_count; i++)
        if (strcmp(registry->modules[i].registered, "waste-runtime") == 0)
            (void)exec_find_export_global(registry->modules[i].engine, "__stack_pointer", &temporary, NULL);
    if (temporary && temporary != stack) {
        for (int i = 0; i < registry->module_count; i++) {
            waste_exec_engine *engine = native_store_process_engine(store, registry->modules[i].engine);
            if (!engine) continue;
            for (uint32_t j = 0; j < engine->import_global_count; j++)
                if (engine->abi_global_kinds[j] == EXEC_ABI_GLOBAL_STACK && engine->globals[j] == temporary)
                    engine->globals[j] = stack;
        }
    }
    int discard = !capsule->initial_thread.module_count;
    int status = native_store_enroll_thread_graph(store);
    native_thread_tls_initializer *plan = NULL;
    native_thread_tls_layout layouts[NATIVE_THREAD_TLS_MAX];
    native_thread_storage *storage = NULL;
    uint32_t count = 0;
    if (!status) status = collect_initializers(capsule, &plan, layouts, &count);
    /* Match the process layout's 16-page default C-stack reservation. */
    if (!status) status = native_store_prepare_thread_storage(store, 16 * EXEC_PAGE_SIZE,
        EXEC_PAGE_SIZE, layouts, count, &storage);
    if (status) {
        free(plan);
        if (discard) native_process_capsule_discard_thread_graph(capsule);
        return status;
    }
    native_thread_execution *thread = &capsule->initial_thread;
    for (uint32_t i = 0; i < count; i++) {
        plan[i].base = storage->tls[i].base;
        plan[i].global->value.i32 = (int32_t)plan[i].base;
    }
    for (uint32_t i = 0; i < thread->module_count; i++)
        if (thread->modules[i].tls_global)
            thread->modules[i].tls_base = (uint32_t)thread->modules[i].tls_global->value.i32;
    thread->stack_pointer = storage->stack_high;
    stack->value.i32 = (int32_t)storage->stack_high;
    thread->storage = storage;
    storage->owner_tid = thread->tid;
    thread->tls_initializers = plan;
    thread->tls_initializer_count = count;
    thread->tls_initializing = thread->tls_main = 1;
    native_process_sync_memory_access_flags(capsule);
    return 0;
}

void native_store_finish_main_tls(native_store *store) {
    native_process_capsule *capsule = native_store_active_capsule(store);
    native_thread_execution *thread = native_process_capsule_thread(capsule);
    free(thread->tls_initializers);
    thread->tls_initializers = NULL;
    thread->tls_initializer_count = thread->tls_initializer_index = 0;
    thread->tls_initializing = thread->tls_main = 0;
    native_process_sync_memory_access_flags(capsule);
}

int native_store_create_thread_auto(native_store *store, uint32_t function,
        const wasm_value *args, int count, uint32_t stack_bytes, uint32_t guard_bytes,
        uint64_t *tid_out) {
    native_process_capsule *capsule = native_store_active_capsule(store);
    native_thread_execution *creator = native_process_capsule_thread(capsule);
    if (creator && creator->mutation_depth) return -POSIX_EBUSY;
    if (!creator || !tid_out || count < 0 || count > WAST_MAX_ARGS || (count && !args) ||
        creator->state == NATIVE_PROCESS_EXITED || creator->exit_pending)
        return -POSIX_EINVAL;
    if (creator->create_pending) {
        if (!creator->create_done) return NATIVE_THREAD_CREATE_PENDING;
        int status = creator->create_result;
        uint64_t tid = creator->creating_tid;
        creator->create_pending = creator->create_done = 0;
        creator->creating_tid = 0;
        if (!status) *tid_out = tid;
        return status;
    }
    int discard = capsule->thread_count == 1 && !capsule->initial_thread.module_count;
    int status = native_store_enroll_thread_graph(store);
    native_thread_tls_initializer *plan = NULL;
    native_thread_storage *storage = NULL;
    uint32_t total = 0;
    if (status) goto failed;
    native_thread_tls_layout layouts[NATIVE_THREAD_TLS_MAX];
    native_thread_tls_binding bindings[NATIVE_THREAD_TLS_MAX];
    status = collect_initializers(capsule, &plan, layouts, &total);
    if (status) goto failed;
    status = native_store_prepare_thread_storage(store, stack_bytes, guard_bytes, layouts, total, &storage);
    if (status) goto failed;
    for (uint32_t i = 0; i < total; i++) {
        plan[i].base = storage->tls[i].base;
        bindings[i] = (native_thread_tls_binding){plan[i].engine, plan[i].base};
    }
    uint64_t tid = 0;
    status = native_store_create_thread_with_storage(store, function, args, count, storage, bindings, total, &tid);
    if (status) goto failed;
    native_thread_execution *candidate = native_process_capsule_find_thread(capsule, tid);
    candidate->tls_initializers = plan;
    candidate->tls_initializer_count = total;
    candidate->tls_initializing = 1;
    native_process_sync_memory_access_flags(capsule);
    candidate->creator_tid = creator->tid;
    creator->creating_tid = tid;
    creator->create_pending = 1;
    creator->create_done = 0;
    creator->create_result = 0;
    return NATIVE_THREAD_CREATE_PENDING;
failed:
    if (storage) (void)native_store_release_thread_storage(store, storage);
    free(plan);
    if (discard) native_process_capsule_discard_thread_graph(capsule);
    return status;
}

exec_status native_store_step_thread_tls(native_store *store, exec_error *error) {
    native_process_capsule *capsule = native_store_active_capsule(store);
    native_thread_execution *thread = native_process_capsule_thread(capsule);
    if (!thread || !thread->tls_initializing || !thread->storage)
        return exec_fail(error, EXEC_ERROR_TRAP, "missing pending TLS initialization");
    native_thread_execution *creator = native_process_capsule_find_thread(capsule, thread->creator_tid);
    if (!thread->tls_main && (!creator || creator->state == NATIVE_PROCESS_EXITED))
        return exec_fail(error, EXEC_ERROR_TRAP, "TLS creator no longer exists");
    while (thread->tls_initializer_index < thread->tls_initializer_count) {
        native_thread_tls_initializer *init = &thread->tls_initializers[thread->tls_initializer_index];
        wasm_value argument = {.type = WASM_VALTYPE_I32, .i32 = (int32_t)init->base};
        int count = 0;
        exec_status status = exec_invoke(init->engine, init->function, &argument, 1, NULL, &count, error);
        if (status != EXEC_OK) return status;
        if ((uint32_t)init->global->value.i32 != init->base ||
            (capsule->thread_stack_global &&
             (uint32_t)capsule->thread_stack_global->value.i32 != thread->storage->stack_high))
            return exec_fail(error, EXEC_ERROR_UNSUPPORTED, "TLS initializer changed its ABI context");
        thread->tls_initializer_index++;
    }
    return EXEC_OK;
}

int native_store_finish_thread_tls(native_store *store, exec_status status) {
    native_process_capsule *capsule = native_store_active_capsule(store);
    native_thread_execution *thread = native_process_capsule_thread(capsule);
    if (!thread || !thread->tls_initializing) return -POSIX_EINVAL;
    native_thread_execution *creator = native_process_capsule_find_thread(capsule, thread->creator_tid);
    int succeeded = status == EXEC_OK && thread->tls_initializer_index == thread->tls_initializer_count &&
        creator && creator->state != NATIVE_PROCESS_EXITED;
    if (creator && creator->creating_tid == thread->tid) {
        creator->create_result = succeeded ? 0 : status == EXEC_ERROR_RESOURCE ? -POSIX_ENOMEM : -POSIX_EINVAL;
        creator->create_done = 1;
    }
    thread->tls_initializing = 0;
    native_process_sync_memory_access_flags(capsule);
    thread->creator_tid = 0;
    free(thread->tls_initializers);
    thread->tls_initializers = NULL;
    thread->tls_initializer_count = thread->tls_initializer_index = 0;
    if (succeeded) return 1;
    thread->detached = 1;
    return native_store_finish_thread(store, NULL);
}

void native_store_cancel_thread_creation(native_store *store, native_thread_execution *creator) {
    if (!creator || !creator->create_pending) return;
    native_process_capsule *capsule = native_store_active_capsule(store);
    native_thread_execution *candidate = native_process_capsule_find_thread(capsule, creator->creating_tid);
    creator->create_pending = creator->create_done = 0;
    creator->creating_tid = 0;
    if (!candidate || !candidate->tls_initializing || candidate->creator_tid != creator->tid) return;
    candidate->creator_tid = 0;
    if (candidate->tid != capsule->selected_tid) (void)native_store_remove_thread(store, candidate->tid);
}
