#include "wast/handler.h"
#include "wast/runner.h"
#include "runtime_internal.h"
#include "guest_posix.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define HANDLER_COMMAND_MAX 1024u

void wast_process_handler_init(wast_process_handler *handler, native_store *store,
                               wast_handler_result result, void *data) {
    memset(handler, 0, sizeof(*handler));
    handler->store = store;
    handler->pid = store ? store->active_pid : 0;
    handler->result = result;
    handler->result_data = data;
}

void wast_process_handler_reset(void *opaque) {
    wast_process_handler *handler = opaque;
    if (handler->stream_active) wast_stream_destroy(&handler->stream);
    memset(&handler->stream, 0, sizeof(handler->stream));
    handler->stream_active = handler->pending = handler->failed = 0;
    handler->stopped = handler->exit_code = 0;
    handler->assertion_engine = NULL;
    handler->wait_reason = EXEC_YIELD_NONE;
    handler->module_start = handler->store ? native_store_registry(handler->store)->module_count : 0;
    handler->orphan_start = handler->store ? native_store_registry(handler->store)->orphan_count : 0;
    handler->retained_start = handler->retained_count;
    handler->total = handler->passed = 0;
    handler->verbose = 0;
    handler->first_failure[0] = '\0';
}

/* Remove only this process's definitions. Other runnable handlers may have
 * appended modules after ours, so truncating a shared registry is invalid. */
static void handler_release_modules(wast_process_handler *handler) {
    native_store *store = handler->store;
    if (!store) return;
    native_module_registry *registry = native_store_process_registry(store, handler->pid);
    for (int i = registry->module_count; i > 0; i--) {
        if (registry->modules[i - 1].owner_pid != handler->pid) continue;
        exec_free(registry->modules[i - 1].engine);
        memmove(&registry->modules[i - 1], &registry->modules[i],
                (size_t)(registry->module_count - i) * sizeof(*registry->modules));
        registry->module_count--;
    }
    for (unsigned j = 0; j < handler->owned_orphan_count; j++) {
        for (int i = 0; i < registry->orphan_count; i++) {
            if (registry->orphan_engines[i] != handler->owned_orphans[j]) continue;
            exec_free(registry->orphan_engines[i]);
            memmove(&registry->orphan_engines[i], &registry->orphan_engines[i + 1],
                    (size_t)(registry->orphan_count - i - 1) * sizeof(*registry->orphan_engines));
            registry->orphan_count--;
            break;
        }
    }
    free(handler->owned_orphans);
    handler->owned_orphans = NULL;
    handler->owned_orphan_count = 0;
}

static int handler_keep_orphan(wast_process_handler *handler, waste_exec_engine *engine) {
    waste_exec_engine **owned = realloc(handler->owned_orphans,
        (handler->owned_orphan_count + 1u) * sizeof(*owned));
    if (!owned) return 0;
    handler->owned_orphans = owned;
    if (!native_store_keep_orphan(handler->store, engine)) return 0;
    owned[handler->owned_orphan_count++] = engine;
    return 1;
}

void *wast_process_handler_create(void *opaque) {
    wast_process_handler *template = opaque;
    wast_process_handler *handler = calloc(1, sizeof(*handler));
    if (handler)
        wast_process_handler_init(handler, template->store, template->result,
                                   template->result_data);
    return handler;
}

void wast_process_handler_destroy_owned(void *opaque) {
    wast_process_handler *handler = opaque;
    handler_release_modules(handler);
    wast_process_handler_destroy(handler);
    free(handler);
}

void wast_process_handler_destroy(wast_process_handler *handler) {
    wast_process_handler_reset(handler);
    for (unsigned i = 0; i < handler->retained_count; i++) {
        wast_script_free(handler->retained[i]);
        free(handler->retained[i]);
    }
    free(handler->retained);
    free(handler->owned_orphans);
    memset(handler, 0, sizeof(*handler));
}

static void handler_result(wast_process_handler *handler, int passed,
                            const char *name, const char *message) {
    if (!passed) handler->failed = 1;
    handler->total++;
    if (passed) handler->passed++;
    if (!passed && !handler->first_failure[0])
        snprintf(handler->first_failure, sizeof(handler->first_failure), "%.63s: %.189s",
                 name ? name : "(assertion)", message ? message : "failed");
    if (handler->verbose) {
        const uint8_t mark = passed ? '.' : 'F';
        if (guest_posix_write_bytes(handler->store, 1, &mark, 1) != 1)
            handler->failed = 1;
    }
    if (handler->result)
        handler->result(handler->result_data, passed, name, message);
}

static wast_script *handler_retain(wast_process_handler *handler, wast_script *parsed) {
    if (handler->retained_count >= HANDLER_COMMAND_MAX) return NULL;
    /* Streaming parses reserve large group arrays for ordinary full scripts. */
    if (parsed->group_count && parsed->group_capacity != parsed->group_count) {
        wast_group *groups = realloc(parsed->groups,
                                    (size_t)parsed->group_count * sizeof(*groups));
        if (!groups) return NULL;
        parsed->groups = groups;
        parsed->group_capacity = parsed->group_count;
    }
    wast_script **retained = realloc(handler->retained,
        (handler->retained_count + 1u) * sizeof(*retained));
    if (!retained) return NULL;
    handler->retained = retained;
    wast_script *owned = malloc(sizeof(*owned));
    if (!owned) return NULL;
    *owned = *parsed;
    memset(parsed, 0, sizeof(*parsed));
    handler->retained[handler->retained_count++] = owned;
    return owned;
}

static const wast_module *handler_definition(wast_process_handler *handler,
                                             const char *id) {
    for (unsigned i = handler->retained_count; i > 0; i--) {
        const wast_script *script = handler->retained[i - 1];
        for (int j = script->group_count; j > 0; j--) {
            const wast_module *module = &script->groups[j - 1].module;
            if (module->is_definition && !strcmp(module->id, id)) return module;
        }
    }
    return NULL;
}

static exec_status handler_invoke(void *opaque, waste_exec_engine *engine,
    uint32_t function, const wasm_value *args, int count, wasm_value *results,
    int *result_count, exec_error *error) {
    wast_process_handler *handler = opaque;
    /* Do not recursively enter the enclosing Bash process driver. This engine
     * retains its evaluator state, while the enclosing driver retains Bash. */
    /* VM imports operate on the active process capsule. A WAST exec has no
       executable image, so bind the assertion's engine for this invocation
       without entering the process driver or changing the handler cursor. */
    native_process_capsule *capsule = native_store_active_capsule(handler->store);
    waste_exec_engine *saved_engine = capsule ? capsule->engine : NULL;
    if (capsule) {
        capsule->engine = engine;
        (void)native_process_capsule_bind_memory(capsule);
    }
    exec_status status = exec_invoke(engine, function, args, count,
                                     results, result_count, error);
    if (capsule) capsule->engine = saved_engine;
    if (status == EXEC_ERROR_EXIT) {
        handler->stopped = 1;
        handler->exit_code = error->exit_code;
    }
    if (status == EXEC_YIELD && error->yield_reason != EXEC_YIELD_READ &&
        error->yield_reason != EXEC_YIELD_SELECT &&
        error->yield_reason != EXEC_YIELD_PUMP &&
        error->yield_reason != EXEC_YIELD_ATOMIC_WAIT &&
        error->yield_reason != EXEC_YIELD_HOST_IO) {
        handler->stopped = 1;
        handler->exit_code = 126;
        return exec_fail(error, EXEC_ERROR_UNSUPPORTED,
                         "WAST handler cannot enter nested process transitions");
    }
    return status;
}

static void handler_assertion(wast_process_handler *handler) {
    exec_error error = {0};
    exec_status status = handler->assertion_engine ? wast_run_assertion_with_invoke(
        handler->assertion_engine, &handler->assertion, &error,
        handler_invoke, handler) : exec_fail(&error, EXEC_ERROR_NOT_FOUND, "unknown module id");
    handler->pending = status == EXEC_YIELD;
    if (status == EXEC_ERROR_INTERRUPTED) handler->stopped = 1;
    handler->wait_reason = handler->pending ? error.yield_reason : EXEC_YIELD_NONE;
    if (!handler->pending)
        handler_result(handler, status == EXEC_OK, handler->assertion.func_name,
                        status == EXEC_OK ? NULL : error.message);
}

static void handler_module(wast_process_handler *handler, wast_group *group) {
    const wast_module *module = &group->module;
    if (module->is_definition) return;
    if (module->instance_of[0]) {
        module = handler_definition(handler, module->instance_of);
        if (!module) {
            handler_result(handler, 0, "(module)", "unknown module definition");
            return;
        }
    }
    if (group->has_module_assertion && group->has_validation_error) {
        int passed = group->module_assert_kind == WAST_ASSERT_INVALID ||
                     group->module_assert_kind == WAST_ASSERT_MALFORMED;
        handler_result(handler, passed, "(module)", passed ? NULL : group->validation_error);
        return;
    }
    size_t size = 0;
    char message[256] = {0};
    uint8_t *binary = encode_module_source(module, &group->raw_module, &size, message);
    if (!binary) {
        int passed = group->has_module_assertion && group->module_assert_kind != WAST_ASSERT_TRAP;
        handler_result(handler, passed, "(module)", passed ? NULL : message);
        return;
    }
    waste_exec_engine *engine = NULL;
    exec_error error = {0};
    exec_status status = native_load_module(handler->store, module, binary, size, &engine, &error);
    free(binary);
    if (status == EXEC_ERROR_INTERRUPTED) {
        if (engine && !handler_keep_orphan(handler, engine)) exec_free(engine);
        handler_result(handler, 0, "(module)", error.message);
        handler->stopped = 1;
        return;
    }
    if (status == EXEC_YIELD) {
        /* Instantiation is not a resumable command transaction yet. In
         * particular, a paused start is not a satisfied assert_invalid. */
        if (engine && !handler_keep_orphan(handler, engine)) exec_free(engine);
        handler_result(handler, 0, "(module)", "yielding module starts are unsupported in WAST handlers");
        handler->stopped = 1;
        handler->exit_code = 126;
        return;
    }
    if (group->has_module_assertion) {
        int passed = group->module_assert_kind == WAST_ASSERT_TRAP ?
                     status == EXEC_ERROR_TRAP : status != EXEC_OK;
        handler_result(handler, passed, "(module)", passed ? NULL :
                        status == EXEC_OK ? "module unexpectedly instantiated" : error.message);
        /* Failed starts may already have linked callers; retain their engine. */
        if (engine && !handler_keep_orphan(handler, engine)) {
            exec_free(engine);
            handler->stopped = 1;
            handler_result(handler, 0, "(module)", "cannot retain module assertion engine");
        }
        return;
    }
    if (status != EXEC_OK) {
        if (engine && !handler_keep_orphan(handler, engine)) exec_free(engine);
        handler_result(handler, 0, "(module)", error.message);
        handler->stopped = 1;
    } else if (!native_store_add(handler->store, engine, &group->module, module)) {
        exec_free(engine);
        handler_result(handler, 0, "(module)", "cannot retain module instance");
        handler->stopped = 1;
    }
}

static int handler_command(wast_stream_command_kind kind, const char *bytes,
    size_t length, size_t offset, unsigned line, wast_script *parsed, void *opaque) {
    wast_process_handler *handler = opaque;
    (void)bytes; (void)length; (void)offset; (void)line;
    if (parsed->error[0]) {
        handler_result(handler, 0, "(parse)", parsed->error);
        handler->stopped = 1;
        return 0;
    }
    if (kind == WAST_STREAM_REGISTER && parsed->group_count == 1) {
        wast_module *registration = &parsed->groups[0].module;
        native_linked_module *target = native_selected_module(handler->store,
                                                               registration->register_target);
        if (!target) handler_result(handler, 0, "(register)", "unknown module id");
        else snprintf(target->registered, sizeof(target->registered), "%s", registration->register_name);
        return 0;
    }
    if ((kind == WAST_STREAM_ASSERTION || kind == WAST_STREAM_INVOKE) &&
        parsed->group_count == 1 && !parsed->groups[0].has_module_assertion &&
        parsed->assertion_count == 1) {
        /* Copy values/expectations before the scanner frees the command. */
        handler->assertion = parsed->assertions[0];
        handler->assertion_engine = native_selected_engine(handler->store, handler->assertion.module_id);
        handler_assertion(handler);
        return 0;
    }
    if (!parsed->group_count) return 0;
    wast_script *owned = handler_retain(handler, parsed);
    if (!owned) {
        handler_result(handler, 0, "(module)", "WAST handler retained-command bound/allocation failed");
        handler->stopped = 1;
        return 0;
    }
    for (int i = 0; i < owned->group_count && !handler->stopped; i++)
        handler_module(handler, &owned->groups[i]);
    return 0;
}

exec_status wast_process_handler_step(const uint8_t *source, size_t size,
    size_t offset, unsigned line, size_t *next_offset, unsigned *next_line, void *opaque) {
    wast_process_handler *handler = opaque;
    (void)offset; (void)line;
    if (!handler || !handler->store || !source || !size || !next_offset || !next_line)
        return EXEC_ERROR_FORMAT;
    if (!handler->stream_active) {
        native_process_capsule *capsule = native_store_active_capsule(handler->store);
        handler->verbose = capsule && capsule->handler.verbose;
        wast_stream_init(&handler->stream, (const char *)source, size);
        handler->stream_active = 1;
    }
    if (handler->pending) handler_assertion(handler);
    while (!handler->pending && !handler->stopped) {
        int status = wast_stream_next(&handler->stream, handler_command, handler);
        if (status <= 0) {
            if (status < 0) handler_result(handler, 0, "(parse)", handler->stream.error);
            break;
        }
    }
    if (wast_stream_position(&handler->stream, next_offset, next_line)) return EXEC_ERROR_FORMAT;
    if (handler->pending) return EXEC_YIELD;
    wast_stream_destroy(&handler->stream);
    handler->stream_active = 0;
    /* Commands belong to this child, not the parent's module namespace.
     * Destroy them before the child provider clones are reaped, and before a
     * later fork tries to clone their no-longer-live import bindings. */
    handler_release_modules(handler);
    while (handler->retained_count > handler->retained_start) {
        wast_script *script = handler->retained[--handler->retained_count];
        wast_script_free(script);
        free(script);
    }
    native_process_capsule *capsule = native_store_active_capsule(handler->store);
    if (!capsule) return EXEC_ERROR_FORMAT;
    capsule->handler.exit_code = handler->exit_code ? handler->exit_code : handler->failed ? 1 : 0;
    if (handler->verbose) {
        char report[384];
        int count = snprintf(report, sizeof(report), "\nWAST: %u PASS, %u FAIL, %u total\n%s%s",
            handler->passed, handler->total - handler->passed, handler->total,
            handler->first_failure[0] ? handler->first_failure : "",
            handler->first_failure[0] ? "\n" : "");
        if (count < 0 || (size_t)count >= sizeof(report) ||
            guest_posix_write_bytes(handler->store, 1, (const uint8_t *)report,
                                    (uint32_t)count) != count)
            capsule->handler.exit_code = 1;
    }
    return EXEC_ERROR_EXIT;
}
