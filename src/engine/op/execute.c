#include "dispatch_gen.h"
#include "../store.h"

/* The core evaluator is also linked by standalone tests that do not include
 * the native store.  Keep image pinning optional at that layer; the browser
 * store supplies the strong definitions. */
extern void native_process_image_pin(native_process_image *image)
    __attribute__((weak));
extern void native_process_image_unpin(native_process_image *image)
    __attribute__((weak));

#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

exec_status exec_execution_check(exec_execution_control *control,
                                  exec_error *error) {
    if (!control) return EXEC_OK;
    if (!control->stopped && control->resources && control->resources->exhausted)
        control->stopped = EXEC_STOP_RESOURCE;
    if (!control->stopped && control->poll)
        control->stopped = control->poll(control->context);
    if (!control->stopped) {
        int signal = control->signal_poll ? control->signal_poll(control->signal_context) : 0;
        if (!signal) return EXEC_OK;
        exec_fail(error, EXEC_ERROR_EXIT, "process terminated by signal");
        error->signal = signal;
        error->exit_code = 128 + signal;
        return EXEC_ERROR_EXIT;
    }
    return exec_fail(error, EXEC_ERROR_INTERRUPTED,
        control->stopped == EXEC_STOP_TIMEOUT ? "execution deadline exceeded" :
        control->stopped == EXEC_STOP_RESOURCE ? "execution resource limit exceeded" :
                                               "execution cancelled");
}

void exec_evaluator_state_destroy(exec_evaluator_state *state) {
    if (!state) return;
    for (uint32_t i = 0; i < EXEC_MAX_CALL_DEPTH; i++) {
        free(state->local_frames[i]);
        free(state->operand_frames[i]);
        free(state->control_frames[i]);
        free(state->call_arg_frames[i]);
    }
    for (uint32_t i = 0; i < state->jump_snapshot_count; i++)
        free(state->jump_snapshots[i].locals);
    free(state->jump_snapshots);
    free(state->fast_slots);
    free(state->fast_frames);
    free(state->fast_mem_tlb);
    free(state->validate_scratch);
    memset(state, 0, sizeof(*state));
}

exec_status exec_evaluator_state_exchange(waste_exec_engine *engine,
    exec_evaluator_state *inactive, exec_error *error) {
    if (!engine || !inactive || inactive == &engine->evaluator)
        return exec_fail(error, EXEC_ERROR_FORMAT, "invalid evaluator exchange");
    if (engine->evaluator.active_call_depth || inactive->active_call_depth)
        return exec_fail(error, EXEC_ERROR_TRAP, "evaluator exchange during a live call");
    if ((inactive->owner && inactive->owner != engine) ||
        (engine->evaluator.owner && engine->evaluator.owner != engine))
        return exec_fail(error, EXEC_ERROR_TRAP, "evaluator belongs to another instance");
    exec_evaluator_state previous = engine->evaluator;
    engine->evaluator = *inactive;
    *inactive = previous;
    engine->evaluator.owner = engine;
    inactive->owner = engine;
    return EXEC_OK;
}

void runtime_free_jump_snapshots(waste_exec_engine *eng) {
    for (uint32_t i = 0; i < eng->evaluator.jump_snapshot_count; i++)
        free(eng->evaluator.jump_snapshots[i].locals);
    free(eng->evaluator.jump_snapshots);
}

void exec_continuation_init(exec_continuation *continuation) {
    if (continuation) memset(continuation, 0, sizeof(*continuation));
}

void exec_continuation_destroy(exec_continuation *continuation) {
    if (!continuation) return;
    for (uint32_t i = 0; i < EXEC_MAX_CALL_DEPTH; i++)
        free(continuation->frames[i].locals);
    if (continuation->jump_snapshots) {
        for (uint32_t i = 0; i < continuation->jump_snapshot_count; i++)
            free(continuation->jump_snapshots[i].locals);
    }
    if (continuation->image && native_process_image_unpin)
        native_process_image_unpin(continuation->image);
    free(continuation->jump_snapshots);
    memset(continuation, 0, sizeof(*continuation));
}

static exec_status continuation_allocation_error(exec_error *error,
                                                 const char *message) {
    return exec_fail(error, EXEC_ERROR_RESOURCE, message);
}

static exec_status continuation_state_error(exec_error *error,
                                            const char *message) {
    return exec_fail(error, EXEC_ERROR_TRAP, message);
}

exec_status exec_continuation_capture(waste_exec_engine *engine,
                                      exec_continuation *continuation,
                                      exec_error *error) {
    if (!engine || !continuation)
        return continuation_state_error(error,
                                             "invalid continuation capture");
    exec_continuation_destroy(continuation);
    continuation->state = EXEC_CONTINUATION_CAPTURED;
    continuation->engine = engine;
    continuation->owner_engine = engine;
    continuation->active_call_depth = engine->evaluator.active_call_depth;
    continuation->next_host_call_token = engine->evaluator.next_host_call_token;
    memcpy(continuation->host_call_tokens, engine->evaluator.host_call_tokens,
           sizeof(continuation->host_call_tokens));
    for (uint32_t i = 0; i < EXEC_MAX_CALL_DEPTH; i++) {
        exec_continuation_frame *saved = &continuation->frames[i];
        continuation->local_frame_capacities[i] =
            engine->evaluator.local_frame_capacities[i];
        continuation->frame_generations[i] = engine->evaluator.frame_generations[i];
        continuation->yield_frames[i] = engine->evaluator.yield_frames[i];
        saved->allocated = (engine->evaluator.local_frames[i] != NULL ||
                            engine->evaluator.operand_frames[i] != NULL ||
                            engine->evaluator.control_frames[i] != NULL);
        if (engine->evaluator.operand_frames[i])
            saved->operand = *engine->evaluator.operand_frames[i];
        if (engine->evaluator.control_frames[i])
            memcpy(saved->controls, engine->evaluator.control_frames[i],
                   sizeof(saved->controls));
        saved->local_capacity = engine->evaluator.local_frame_capacities[i];
        if (saved->local_capacity) {
            saved->locals = (wasm_value *)malloc(
                (size_t)saved->local_capacity * sizeof(*saved->locals));
            if (!saved->locals)
                goto allocation_failure;
            if (engine->evaluator.local_frames[i])
                memcpy(saved->locals, engine->evaluator.local_frames[i],
                       (size_t)saved->local_capacity * sizeof(*saved->locals));
            else
                memset(saved->locals, 0,
                       (size_t)saved->local_capacity * sizeof(*saved->locals));
        }
    }
    continuation->jump_snapshot_count = engine->evaluator.jump_snapshot_count;
    if (continuation->jump_snapshot_count) {
        continuation->jump_snapshots = (exec_jump_snapshot *)calloc(
            continuation->jump_snapshot_count,
            sizeof(*continuation->jump_snapshots));
        if (!continuation->jump_snapshots) goto allocation_failure;
        for (uint32_t i = 0; i < continuation->jump_snapshot_count; i++) {
            exec_jump_snapshot *source = &engine->evaluator.jump_snapshots[i];
            exec_jump_snapshot *saved = &continuation->jump_snapshots[i];
            *saved = *source;
            saved->locals = NULL;
            if (source->local_count) {
                saved->locals = (wasm_value *)malloc(
                    (size_t)source->local_count * sizeof(*saved->locals));
                if (!saved->locals) goto allocation_failure;
                memcpy(saved->locals, source->locals,
                       (size_t)source->local_count * sizeof(*saved->locals));
            }
        }
    }
    return EXEC_OK;

allocation_failure:
    exec_continuation_destroy(continuation);
    return continuation_allocation_error(error,
                                         "continuation snapshot allocation failed");
}

static exec_status continuation_prepare_frames(
        exec_continuation *continuation, exec_error *error) {
    waste_exec_engine *engine = continuation->engine;
    for (uint32_t i = 0; i < EXEC_MAX_CALL_DEPTH; i++) {
        exec_continuation_frame *saved = &continuation->frames[i];
        if (!saved->allocated) continue;
        if (!engine->evaluator.operand_frames[i]) {
            engine->evaluator.operand_frames[i] = (exec_stack *)calloc(1,
                sizeof(*engine->evaluator.operand_frames[i]));
            if (!engine->evaluator.operand_frames[i])
                return continuation_allocation_error(error,
                    "continuation operand frame allocation failed");
        }
        if (!engine->evaluator.control_frames[i]) {
            engine->evaluator.control_frames[i] = (exec_control *)calloc(
                EXEC_MAX_CONTROL, sizeof(*engine->evaluator.control_frames[i]));
            if (!engine->evaluator.control_frames[i])
                return continuation_allocation_error(error,
                    "continuation control frame allocation failed");
        }
        if (saved->local_capacity && !engine->evaluator.local_frames[i]) {
            engine->evaluator.local_frames[i] = (wasm_value *)malloc(
                (size_t)saved->local_capacity * sizeof(*engine->evaluator.local_frames[i]));
            if (!engine->evaluator.local_frames[i])
                return continuation_allocation_error(error,
                    "continuation local frame allocation failed");
        } else if (saved->local_capacity &&
                   engine->evaluator.local_frame_capacities[i] < saved->local_capacity) {
            wasm_value *next = (wasm_value *)realloc(
                engine->evaluator.local_frames[i],
                (size_t)saved->local_capacity * sizeof(*next));
            if (!next)
                return continuation_allocation_error(error,
                    "continuation local frame growth failed");
            engine->evaluator.local_frames[i] = next;
        }
    }
    return EXEC_OK;
}

exec_status exec_continuation_restore(exec_continuation *continuation,
                                      exec_error *error) {
    if (!continuation || !continuation->engine)
        return continuation_state_error(error,
                                         "invalid continuation restore");
    if (continuation->state != EXEC_CONTINUATION_CAPTURED)
        return continuation_state_error(error,
                                             "continuation is not resumable");
    waste_exec_engine *engine = continuation->engine;
    exec_status prepared = continuation_prepare_frames(continuation, error);
    if (prepared != EXEC_OK) return prepared;
    for (uint32_t i = 0; i < EXEC_MAX_CALL_DEPTH; i++) {
        exec_continuation_frame *saved = &continuation->frames[i];
        if (!saved->allocated) {
            free(engine->evaluator.local_frames[i]);
            free(engine->evaluator.operand_frames[i]);
            free(engine->evaluator.control_frames[i]);
            engine->evaluator.local_frames[i] = NULL;
            engine->evaluator.operand_frames[i] = NULL;
            engine->evaluator.control_frames[i] = NULL;
            engine->evaluator.local_frame_capacities[i] = 0;
            continue;
        }
        if (engine->evaluator.operand_frames[i])
            *engine->evaluator.operand_frames[i] = saved->operand;
        if (engine->evaluator.control_frames[i])
            memcpy(engine->evaluator.control_frames[i], saved->controls,
                   sizeof(saved->controls));
        if (saved->local_capacity && engine->evaluator.local_frames[i])
            memcpy(engine->evaluator.local_frames[i], saved->locals,
                   (size_t)saved->local_capacity * sizeof(*saved->locals));
        engine->evaluator.local_frame_capacities[i] = saved->local_capacity;
    }
    engine->evaluator.active_call_depth = continuation->active_call_depth;
    engine->evaluator.next_host_call_token = continuation->next_host_call_token;
    memcpy(engine->evaluator.host_call_tokens, continuation->host_call_tokens,
           sizeof(engine->evaluator.host_call_tokens));
    memcpy(engine->evaluator.frame_generations, continuation->frame_generations,
           sizeof(engine->evaluator.frame_generations));
    memcpy(engine->evaluator.yield_frames, continuation->yield_frames,
           sizeof(engine->evaluator.yield_frames));

    exec_jump_snapshot *restored = NULL;
    if (continuation->jump_snapshot_count) {
        restored = (exec_jump_snapshot *)calloc(
            continuation->jump_snapshot_count, sizeof(*restored));
        if (!restored)
            return continuation_allocation_error(error,
                "continuation jump snapshot allocation failed");
        for (uint32_t i = 0; i < continuation->jump_snapshot_count; i++) {
            restored[i] = continuation->jump_snapshots[i];
            restored[i].locals = NULL;
            if (restored[i].local_count) {
                restored[i].locals = (wasm_value *)malloc(
                    (size_t)restored[i].local_count * sizeof(*restored[i].locals));
                if (!restored[i].locals) {
                    for (uint32_t j = 0; j <= i; j++) free(restored[j].locals);
                    free(restored);
                    return continuation_allocation_error(error,
                        "continuation jump local allocation failed");
                }
                memcpy(restored[i].locals,
                       continuation->jump_snapshots[i].locals,
                       (size_t)restored[i].local_count * sizeof(*restored[i].locals));
            }
        }
    }
    runtime_free_jump_snapshots(engine);
    engine->evaluator.jump_snapshots = restored;
    engine->evaluator.jump_snapshot_count = continuation->jump_snapshot_count;
    engine->evaluator.jump_snapshot_capacity = continuation->jump_snapshot_count;
    engine->evaluator.fast_slot_top = 0;
    return EXEC_OK;
}

void exec_continuation_describe(exec_continuation *continuation,
                                waste_exec_engine *engine,
                                uint32_t root_func_idx,
                                const wasm_value *root_args, int root_arg_count,
                                exec_yield_reason reason, int owner_pid,
                                uint64_t generation) {
    if (!continuation) return;
    continuation->owner_engine = engine;
    continuation->root_func_idx = root_func_idx;
    continuation->root_arg_count = root_arg_count < 0 ? 0 :
                                   root_arg_count > WAST_MAX_ARGS ?
                                   WAST_MAX_ARGS : root_arg_count;
    for (int i = 0; i < continuation->root_arg_count; i++)
        continuation->root_args[i] = root_args[i];
    continuation->expected_yield = reason;
    continuation->owner_pid = owner_pid;
    continuation->generation = generation;
}

void exec_continuation_pin_image(exec_continuation *continuation,
                                 native_process_image *image) {
    if (!continuation || continuation->state != EXEC_CONTINUATION_CAPTURED ||
        !image || continuation->image == image)
        return;
    if (continuation->image && native_process_image_unpin)
        native_process_image_unpin(continuation->image);
    continuation->image = image;
    if (native_process_image_pin)
        native_process_image_pin(image);
}

exec_status exec_continuation_resume(exec_continuation *continuation,
                                     waste_exec_engine *engine, int owner_pid,
                                     exec_yield_reason reason,
                                     exec_error *error) {
    if (!continuation || continuation->state != EXEC_CONTINUATION_CAPTURED)
        return continuation_state_error(error,
                                             "continuation already consumed");
    if (continuation->owner_engine && continuation->owner_engine != engine)
        return continuation_state_error(error,
                                             "continuation engine mismatch");
    if (continuation->expected_yield &&
        continuation->expected_yield != reason)
        return continuation_state_error(error,
                                             "continuation yield mismatch");
    if (continuation->owner_pid && continuation->owner_pid != owner_pid)
        return continuation_state_error(error,
                                             "continuation process mismatch");
    exec_status status = exec_continuation_restore(continuation, error);
    if (status != EXEC_OK) return status;
    continuation->state = EXEC_CONTINUATION_CONSUMED;
    if (continuation->image) {
        if (native_process_image_unpin)
            native_process_image_unpin(continuation->image);
        continuation->image = NULL;
    }
    if (error) {
        error->status = EXEC_OK;
        error->yield_reason = EXEC_YIELD_NONE;
    }
    return EXEC_OK;
}

static void invalidate_jump_depth(waste_exec_engine *eng, uint32_t depth) {
    for (uint32_t i = 0; i < eng->evaluator.jump_snapshot_count; i++)
        if (eng->evaluator.jump_snapshots[i].valid &&
            eng->evaluator.jump_snapshots[i].depth == depth)
            eng->evaluator.jump_snapshots[i].valid = 0;
}

static void invalidate_jump_frame(waste_exec_engine *eng, uint32_t depth,
                                  uint64_t frame_generation) {
    for (uint32_t i = 0; i < eng->evaluator.jump_snapshot_count; i++) {
        exec_jump_snapshot *snapshot = &eng->evaluator.jump_snapshots[i];
        if (snapshot->valid && snapshot->depth == depth &&
            snapshot->frame_generation == frame_generation)
            snapshot->valid = 0;
    }
}

static exec_status save_jump_frame(waste_exec_context *ctx,
                                   uint32_t environment, int save_mask) {
    waste_exec_engine *eng = ctx->engine;
    exec_jump_snapshot *snapshot = (void *)0;
    /* Buffers are copied by Bash while nested activations temporarily reuse
     * their address. Keep each live activation's snapshot and put an opaque
     * token in guest memory so restoring a buffer restores its identity. */
    uint8_t token_bytes[4];
    if (!eng->memory || exec_memory_read(eng->memory, environment, token_bytes,
                                        sizeof(token_bytes), ctx->error) != EXEC_OK)
        return exec_fail(ctx->error, EXEC_ERROR_TRAP, "invalid setjmp buffer");
    posix_sigset mask = {{0}};
    exec_execution_control *control = eng->execution_control;
    if (save_mask && (!control || !control->signal_mask_get ||
        control->signal_mask_get(control->signal_context, &mask)))
        return exec_fail(ctx->error, EXEC_ERROR_TRAP,
                         "setjmp signal mask unavailable");
    if (eng->next_jump_token == UINT32_MAX)
        return exec_fail(ctx->error, EXEC_ERROR_TRAP, "setjmp token exhausted");
    for (uint32_t i = 0; i < eng->evaluator.jump_snapshot_count; i++) {
        exec_jump_snapshot *saved = &eng->evaluator.jump_snapshots[i];
        if (saved->valid && saved->environment == environment &&
            saved->depth == ctx->depth &&
            saved->frame_generation == ctx->frame_generation &&
            saved->func_idx == ctx->function_index) {
            snapshot = saved;
            break;
        }
    }
    if (!snapshot) {
        for (uint32_t i = 0; i < eng->evaluator.jump_snapshot_count; i++)
            if (!eng->evaluator.jump_snapshots[i].valid) {
                snapshot = &eng->evaluator.jump_snapshots[i];
                break;
            }
    }
    if (!snapshot) {
        if (eng->evaluator.jump_snapshot_count == eng->evaluator.jump_snapshot_capacity) {
            uint32_t capacity = eng->evaluator.jump_snapshot_capacity ?
                                eng->evaluator.jump_snapshot_capacity * 2u : 8u;
            exec_jump_snapshot *next = (exec_jump_snapshot *)realloc(
                eng->evaluator.jump_snapshots, (size_t)capacity * sizeof(*next));
            if (!next)
                return exec_fail(ctx->error, EXEC_ERROR_RESOURCE,
                                 "setjmp snapshot allocation failed");
            memset(next + eng->evaluator.jump_snapshot_capacity, 0,
                   (size_t)(capacity - eng->evaluator.jump_snapshot_capacity) *
                   sizeof(*next));
            eng->evaluator.jump_snapshots = next;
            eng->evaluator.jump_snapshot_capacity = capacity;
        }
        snapshot = &eng->evaluator.jump_snapshots[eng->evaluator.jump_snapshot_count++];
    }
    if (ctx->local_count) {
        wasm_value *next = (wasm_value *)realloc(
            snapshot->locals, (size_t)ctx->local_count * sizeof(*next));
        if (!next)
            return exec_fail(ctx->error, EXEC_ERROR_RESOURCE,
                             "setjmp locals allocation failed");
        snapshot->locals = next;
        memcpy(snapshot->locals, ctx->locals,
               (size_t)ctx->local_count * sizeof(*ctx->locals));
    }
    snapshot->valid = 0;
    snapshot->token = ++eng->next_jump_token;
    for (unsigned i = 0; i < sizeof(token_bytes); i++)
        token_bytes[i] = (uint8_t)(snapshot->token >> (8u * i));
    exec_status written = exec_memory_write(eng->memory, environment, token_bytes,
                                             sizeof(token_bytes), ctx->error);
    if (written != EXEC_OK) return written;
    snapshot->stack_pointer_global = UINT32_MAX;
    for (uint32_t i = 0; i < eng->export_count; i++) {
        exec_export *export = &eng->exports[i];
        if (export->kind == 3 && !strcmp(export->name, "__stack_pointer") &&
            export->index < eng->global_count &&
            eng->globals[export->index]->mutable_ &&
            eng->globals[export->index]->value.type == WASM_VALTYPE_I32) {
            snapshot->stack_pointer_global = export->index;
            snapshot->stack_pointer = eng->globals[export->index]->value;
            break;
        }
    }
    snapshot->valid = 1;
    snapshot->environment = environment;
    snapshot->depth = ctx->depth;
    snapshot->frame_generation = ctx->frame_generation;
    snapshot->func_idx = ctx->function_index;
    snapshot->pc = *ctx->pc;
    snapshot->stack = *ctx->operand_stack;
    snapshot->control_top = *ctx->control_top;
    if (*ctx->control_top)
        memcpy(snapshot->controls, ctx->controls,
               (size_t)*ctx->control_top * sizeof(*ctx->controls));
    snapshot->local_count = ctx->local_count;
    snapshot->has_signal_mask = save_mask != 0;
    snapshot->signal_mask = mask;
    return EXEC_OK;
}

static int restore_jump_frame(waste_exec_context *ctx) {
    waste_exec_engine *eng = ctx->engine;
    exec_error *err = ctx->error;
    if (!err || err->status != EXEC_ERROR_LONGJMP ||
        err->jump_owner != eng)
        return 0;
    for (uint32_t i = 0; i < eng->evaluator.jump_snapshot_count; i++) {
        exec_jump_snapshot *snapshot = &eng->evaluator.jump_snapshots[i];
        if (!snapshot->valid ||
            snapshot->token != err->jump_environment ||
            snapshot->depth != ctx->depth ||
            snapshot->frame_generation != ctx->frame_generation ||
            snapshot->func_idx != ctx->function_index)
            continue;
        if (snapshot->local_count != ctx->local_count) {
            exec_fail(err, EXEC_ERROR_TRAP, "setjmp frame shape changed");
            return -1;
        }
        exec_execution_control *control = eng->execution_control;
        if (snapshot->has_signal_mask && (!control || !control->signal_mask_set ||
            control->signal_mask_set(control->signal_context, &snapshot->signal_mask))) {
            exec_fail(err, EXEC_ERROR_TRAP, "longjmp signal mask unavailable");
            return -1;
        }
        *ctx->pc = snapshot->pc;
        *ctx->operand_stack = snapshot->stack;
        *ctx->control_top = snapshot->control_top;
        if (*ctx->control_top)
            memcpy(ctx->controls, snapshot->controls,
                   (size_t)*ctx->control_top * sizeof(*ctx->controls));
        if (ctx->local_count)
            memcpy(ctx->locals, snapshot->locals,
                   (size_t)ctx->local_count * sizeof(*ctx->locals));
        if (snapshot->stack_pointer_global < eng->global_count)
            eng->globals[snapshot->stack_pointer_global]->value =
                snapshot->stack_pointer;
        int32_t value = err->jump_value ? err->jump_value : 1;
        memset(err, 0, sizeof(*err));
        if (!stack_push(ctx->operand_stack, i32_value((uint32_t)value))) {
            exec_fail(err, EXEC_ERROR_TRAP, "stack overflow after longjmp");
            return -1;
        }
        return 1;
    }
    return 0;
}

/* Handle post-call status: exceptions, longjmp, normal errors, and success.
 * Callers must check EXEC_YIELD and restore arguments before calling this. */
static int handle_call_result(waste_exec_context *ctx,
                              exec_status status,
                              const wasm_value *call_results,
                              int call_result_count) {
    if (status == EXEC_ERROR_EXCEPTION) {
        int handled = handle_exception(
            ctx, ctx->error->exception_tag, ctx->error->exception_tag_identity,
            ctx->error->exception_payload,
            ctx->error->exception_payload_count, ctx->error->exception_owner,
            ctx->error->exception_ref);
        if (handled < 0) return ctx->error->status;
        if (handled == 0) return EXEC_ERROR_EXCEPTION;
        if (handled == 2) return WASM_DISPATCH_RETURN;
        return EXEC_OK;
    }
    if (status == EXEC_ERROR_LONGJMP) {
        int restored = restore_jump_frame(ctx);
        if (restored < 0) return ctx->error->status;
        if (restored > 0) return EXEC_OK;
        invalidate_jump_frame(ctx->engine, ctx->depth, ctx->frame_generation);
        return EXEC_ERROR_LONGJMP;
    }
    if (status != EXEC_OK) return status;
    for (int i = 0; i < call_result_count; i++)
        if (!stack_push(ctx->operand_stack, call_results[i]))
            return exec_fail(ctx->error, EXEC_ERROR_TRAP, "stack overflow");
    return EXEC_OK;
}

static void save_yield_frame(waste_exec_context *ctx) {
    waste_exec_engine *eng = ctx->engine;
    eng->evaluator.yield_frames[ctx->depth].valid = 1;
    eng->evaluator.yield_frames[ctx->depth].func_idx = ctx->function_index;
    eng->evaluator.yield_frames[ctx->depth].pc = *ctx->pc;
    eng->evaluator.yield_frames[ctx->depth].control_top = *ctx->control_top;
}

/* ---- Invoke ---- */

static exec_status exec_invoke_frame(waste_exec_engine *eng,
                                     uint32_t func_idx,
                                     const wasm_value *args, int arg_count,
                                     wasm_value *results, int *result_count,
                                     exec_error *err, uint32_t depth);

static exec_status exec_invoke_managed(waste_exec_engine *eng,
                                       uint32_t func_idx,
                                       const wasm_value *args, int arg_count,
                                       wasm_value *results,
                                       int *result_count, exec_error *err) {
    uint32_t depth;
    exec_status status;
    if (!eng) return exec_fail(err, EXEC_ERROR_NOT_FOUND, "null engine");
    depth = eng->evaluator.active_call_depth;
    if (depth >= EXEC_MAX_CALL_DEPTH) {
        char message[512];
        int pos = snprintf(message, sizeof(message),
                 "call stack exhausted at depth %u (limit %u) calling func %u; trace:",
                 depth, EXEC_MAX_CALL_DEPTH, func_idx);
        /* Dump last 16 frames of the call chain */
        uint32_t start = depth > 16 ? depth - 16 : 0;
        for (uint32_t i = start; i < depth && pos < (int)sizeof(message) - 8; i++)
            pos += snprintf(message + pos, sizeof(message) - (size_t)pos,
                            " %u", eng->evaluator.call_func_trace[i]);
        return exec_fail(err, EXEC_ERROR_TRAP, message);
    }
    eng->evaluator.call_func_trace[depth] = func_idx;
    eng->evaluator.active_call_depth = depth + 1;
    status = exec_invoke_frame(eng, func_idx, args, arg_count, results,
                               result_count, err, depth);
    if (status != EXEC_YIELD) {
        exec_yield_frame *frame = &eng->evaluator.yield_frames[depth];
        if (frame->valid && frame->func_idx < eng->import_func_count &&
            eng->function_imports[frame->func_idx].control == EXEC_HOST_CONTROL_YIELD)
            frame->valid = 0;
        if (status == EXEC_OK) {
            eng->evaluator.host_call_tokens[depth] = 0;
        } else {
            memset(&eng->evaluator.host_call_tokens[depth], 0,
                   (EXEC_MAX_CALL_DEPTH - depth) * sizeof(uint64_t));
        }
    }
    if (status == EXEC_YIELD && eng->execution_control &&
        eng->execution_control->synchronous_callbacks) {
        eng->evaluator.yield_frames[depth].valid = 0;
        eng->evaluator.host_call_tokens[depth] = 0;
        status = exec_fail(err, EXEC_ERROR_UNSUPPORTED,
                           "blocking operations in signal handlers are unsupported");
    }
    eng->evaluator.active_call_depth = depth;
    return status;
}

static inline void exec_copy_value_fast(wasm_value *dst, const wasm_value *src) {
    if (src->type == WASM_VALTYPE_I32) {
        dst->type = WASM_VALTYPE_I32;
        dst->i32 = src->i32;
    } else if (src->type <= WASM_VALTYPE_F64) {
        dst->type = src->type;
        dst->i64 = src->i64;
    } else {
        *dst = *src;
    }
}

/* ---- Dispatch handler functions ---- */

static inline int exec_end_block(waste_exec_context *ctx) {
    if (*ctx->control_top > 0) {
        exec_control target = ctx->controls[--(*ctx->control_top)];
        wasm_value values[WAST_MAX_RESULTS];
        if (target.end_arity > ctx->operand_stack->top - target.stack_height)
            return exec_fail(ctx->error, EXEC_ERROR_TRAP, "block results missing");
        for (int i = target.end_arity; i-- > 0;)
            stack_pop(ctx->operand_stack, &values[i]);
        ctx->operand_stack->top = target.stack_height;
        for (int i = 0; i < target.end_arity; i++)
            if (!stack_push(ctx->operand_stack, values[i]))
                return exec_fail(ctx->error, EXEC_ERROR_TRAP, "stack overflow");
    } else {
        return WASM_DISPATCH_RETURN;
    }
    return EXEC_OK;
}

int execute_op_end(waste_exec_context *ctx, const exec_instr *instr) {
    (void)instr;
    return exec_end_block(ctx);
}

int execute_op_throw(waste_exec_context *ctx, const exec_instr *instr) {
    waste_exec_engine *eng = ctx->engine;
    if (instr->u32_imm >= eng->tag_count)
        return exec_fail(ctx->error, EXEC_ERROR_TRAP,
                         "throw tag index out of range");
    uint32_t tag_type_index = eng->tag_types[instr->u32_imm];
    if (tag_type_index >= eng->type_count)
        return exec_fail(ctx->error, EXEC_ERROR_TRAP, "invalid tag type");
    exec_func_type *tag_type = &eng->types[tag_type_index];
    wasm_value payload[WAST_MAX_PARAMS];
    if (tag_type->param_count > ctx->operand_stack->top)
        return exec_fail(ctx->error, EXEC_ERROR_TRAP,
                         "throw payload missing");
    for (int i = tag_type->param_count; i-- > 0;)
        stack_pop(ctx->operand_stack, &payload[i]);
    exec_raise(ctx->error, eng->tags[instr->u32_imm], eng->tags[instr->u32_imm]->identity, payload,
               tag_type->param_count, NULL, UINT32_MAX);
    int handled = handle_exception(
        ctx, eng->tags[instr->u32_imm], eng->tags[instr->u32_imm]->identity, payload, tag_type->param_count,
        NULL, UINT32_MAX);
    if (handled < 0) return ctx->error ? ctx->error->status : EXEC_ERROR_TRAP;
    if (handled == 0) return EXEC_ERROR_EXCEPTION;
    if (handled == 2) return WASM_DISPATCH_RETURN;
    return EXEC_OK;
}

int execute_op_throw_ref(waste_exec_context *ctx, const exec_instr *instr) {
    (void)instr;
    waste_exec_engine *eng = ctx->engine;
    wasm_value reference;
    if (!stack_pop(ctx->operand_stack, &reference) ||
        !global_type_is_compat(eng, reference.type, eng,
                               WASM_VALTYPE_EXNREF, 0))
        return exec_fail(ctx->error, EXEC_ERROR_TRAP,
                         "throw_ref operand missing");
    if (reference.ref == UINT32_MAX)
        return exec_fail(ctx->error, EXEC_ERROR_TRAP,
                         "null exception reference");
    waste_exec_engine *owner = exception_owner(eng, &reference);
    exec_exception_object *object = exception_object(eng, &reference);
    if (!owner || !object)
        return exec_fail(ctx->error, EXEC_ERROR_TRAP,
                         "invalid exception reference");
    exec_raise(ctx->error, object->tag, object->tag_identity, object->payload,
               object->payload_count, owner, reference.ref);
    int handled = handle_exception(
        ctx, object->tag, object->tag_identity, object->payload, object->payload_count,
        owner, reference.ref);
    if (handled < 0) return ctx->error ? ctx->error->status : EXEC_ERROR_TRAP;
    if (handled == 0) return EXEC_ERROR_EXCEPTION;
    if (handled == 2) return WASM_DISPATCH_RETURN;
    return EXEC_OK;
}

int execute_op_unreachable(waste_exec_context *ctx, const exec_instr *instr) {
    (void)instr;
    if (ctx->error) {
        ctx->error->status = EXEC_ERROR_TRAP;
        snprintf(ctx->error->message, sizeof(ctx->error->message),
                 "unreachable in function %u at pc %u",
                 ctx->function_index, *ctx->pc);
    }
    return EXEC_ERROR_TRAP;
}

int execute_op_nop(waste_exec_context *ctx, const exec_instr *instr) {
    (void)ctx; (void)instr;
    return EXEC_OK;
}

static inline int exec_enter_block(waste_exec_context *ctx,
                                   const exec_instr *instr) {
    int condition = 1;
    if (instr->opcode == 0x04) {
        wasm_value value;
        if (!stack_pop(ctx->operand_stack, &value))
            return exec_fail(ctx->error, EXEC_ERROR_TRAP, "if condition missing");
        condition = value.i32 != 0;
    }
    if (*ctx->control_top >= EXEC_MAX_CONTROL)
        return exec_fail(ctx->error, EXEC_ERROR_TRAP, "control stack overflow");
    int parameter_count = instr->block_param_count;
    int result_count_for_block = instr->block_result_count;
    if (parameter_count > ctx->operand_stack->top)
        return exec_fail(ctx->error, EXEC_ERROR_TRAP, "block parameters missing");
    ctx->controls[(*ctx->control_top)++] = (exec_control){
        .start_pc = *ctx->pc + 1u,
        .end_pc = instr->resolved_target,
        .stack_height = (uint16_t)(ctx->operand_stack->top - parameter_count),
        .branch_arity = (uint16_t)(instr->opcode == 0x03 ? parameter_count : result_count_for_block),
        .kind = (uint8_t)instr->opcode,
        .end_arity = (uint8_t)result_count_for_block
    };
    if (!condition) *ctx->pc = instr->u32_imm - 1;
    return EXEC_OK;
}

int execute_op_block(waste_exec_context *ctx, const exec_instr *instr) {
    return exec_enter_block(ctx, instr);
}

int execute_op_else(waste_exec_context *ctx, const exec_instr *instr) {
    *ctx->pc = instr->u32_imm - 1;
    return EXEC_OK;
}

static inline int exec_branch_to(waste_exec_context *ctx, uint32_t depth) {
    if (depth > (uint32_t)*ctx->control_top)
        return exec_fail(ctx->error, EXEC_ERROR_TRAP, "branch depth out of range");
    if (depth == (uint32_t)*ctx->control_top) {
        /* Branch to implicit function body block — act as return */
        if (!stack_carry(ctx->operand_stack, ctx->type->result_count, 0))
            return exec_fail(ctx->error, EXEC_ERROR_TRAP, "branch values missing");
        return WASM_DISPATCH_RETURN;
    }
    int target_index = *ctx->control_top - 1 - (int)depth;
    exec_control target = ctx->controls[target_index];
    if (!stack_carry(ctx->operand_stack, target.branch_arity, target.stack_height))
        return exec_fail(ctx->error, EXEC_ERROR_TRAP, "branch values missing");
    if (target.kind == 0x03) {
        *ctx->control_top = target_index + 1;
        *ctx->pc = target.start_pc - 1;
    } else {
        *ctx->control_top = target_index;
        *ctx->pc = target.end_pc;
    }
    return EXEC_OK;
}

int execute_op_branch(waste_exec_context *ctx, const exec_instr *instr) {
    uint32_t depth = instr->resolved_target;
    if (instr->opcode == 0x0d) {
        wasm_value condition;
        if (!stack_pop(ctx->operand_stack, &condition))
            return exec_fail(ctx->error, EXEC_ERROR_TRAP, "br_if condition missing");
        if (!condition.i32) return EXEC_OK;
    } else if (instr->opcode == 0x0e) {
        wasm_value index;
        if (!stack_pop(ctx->operand_stack, &index))
            return exec_fail(ctx->error, EXEC_ERROR_TRAP, "br_table index missing");
        uint32_t selected = (uint32_t)index.i32;
        if (selected > instr->u32_imm) selected = instr->u32_imm;
        uint32_t *depths; memcpy(&depths, instr->v128_imm.bytes, sizeof(depths));
        depth = depths[selected];
    } else if (instr->opcode == 0xd5 || instr->opcode == 0xd6) {
        wasm_value reference;
        if (!stack_pop(ctx->operand_stack, &reference) ||
            !is_reference_type(reference.type))
            return exec_fail(ctx->error, EXEC_ERROR_TRAP,
                             "reference branch operand missing");
        int nonnull = reference.ref != UINT32_MAX;
        reference.type = nonnullable_reference_type(reference.type);
        if (instr->opcode == 0xd5 && !nonnull) {
            /* null: take the branch without carrying the reference */
        } else if (instr->opcode == 0xd5) {
            if (!stack_push(ctx->operand_stack, reference))
                return exec_fail(ctx->error, EXEC_ERROR_TRAP,
                                 "stack overflow");
            return EXEC_OK;
        } else if (!nonnull) {
            /* br_on_non_null consumes the null reference on its
             * fall-through path. */
            return EXEC_OK;
        } else if (!stack_push(ctx->operand_stack, reference)) {
            return exec_fail(ctx->error, EXEC_ERROR_TRAP, "stack overflow");
        }
    } else if (instr->opcode == 0xfb) {
        wasm_value reference;
        int32_t target_heap = instr->target_heap_type;
        if (!stack_pop(ctx->operand_stack, &reference) ||
            !is_reference_type(reference.type))
            return exec_fail(ctx->error, EXEC_ERROR_TRAP,
                             "br_on_cast reference missing");
        int matches = reference_matches_heap(
            ctx->engine, &reference, target_heap,
            (instr->cast_flags & 2u) != 0);
        int take = instr->simd_op == 0x18 ? matches : !matches;
        if (!stack_push(ctx->operand_stack, reference))
            return exec_fail(ctx->error, EXEC_ERROR_TRAP, "stack overflow");
        if (!take) return EXEC_OK;
    }
    return exec_branch_to(ctx, depth);
}

int execute_op_local_get(waste_exec_context *ctx, const exec_instr *instr) {
    if (!stack_push(ctx->operand_stack, ctx->locals[instr->u32_imm]))
        return exec_fail(ctx->error, EXEC_ERROR_TRAP, "stack overflow");
    return EXEC_OK;
}

int execute_op_local_set(waste_exec_context *ctx, const exec_instr *instr) {
    wasm_value value;
    if (!stack_pop(ctx->operand_stack, &value))
        return exec_fail(ctx->error, EXEC_ERROR_TRAP, "local value missing");
    ctx->locals[instr->u32_imm] = value;
    if (instr->opcode == 0x22 && !stack_push(ctx->operand_stack, value))
        return exec_fail(ctx->error, EXEC_ERROR_TRAP, "stack overflow");
    return EXEC_OK;
}

int execute_op_global(waste_exec_context *ctx, const exec_instr *instr) {
    waste_exec_engine *eng = ctx->engine;
    if (instr->opcode == 0x23) {
        if (!stack_push(ctx->operand_stack, eng->globals[instr->u32_imm]->value))
            return exec_fail(ctx->error, EXEC_ERROR_TRAP, "stack overflow");
    } else {
        wasm_value value;
        exec_global *global = eng->globals[instr->u32_imm];
        if (!stack_pop(ctx->operand_stack, &value))
            return exec_fail(ctx->error, EXEC_ERROR_TRAP, "global value mismatch");
        value.type = global->value.type;
        if ((eng->abi_global_kinds[instr->u32_imm] & EXEC_ABI_GLOBAL_STACK) &&
            eng->execution_control && eng->execution_control->stack_check) {
            exec_status status = eng->execution_control->stack_check(
                eng->execution_control->stack_context, eng, (uint32_t)value.i32, ctx->error);
            if (status != EXEC_OK) return status;
        }
        global->value = value;
    }
    return EXEC_OK;
}

int execute_op_table(waste_exec_context *ctx, const exec_instr *instr) {
    exec_status status = exec_table_get_set(ctx, instr, ctx->error);
    if (status != EXEC_OK) return status;
    return EXEC_OK;
}

int execute_op_memory(waste_exec_context *ctx, const exec_instr *instr) {
    exec_status status = exec_memory_instruction(ctx, instr, ctx->error);
    if (status != EXEC_OK) return status;
    return EXEC_OK;
}

int execute_op_atomic(waste_exec_context *ctx, const exec_instr *instr) {
    exec_status status = exec_atomic_instruction(ctx, instr, ctx->error);
    if (status == EXEC_YIELD) save_yield_frame(ctx);
    return status;
}

int execute_op_gc(waste_exec_context *ctx, const exec_instr *instr) {
    /* br_on_cast (0x18/0x19) is handled by the branch logic */
    if (instr->simd_op == 0x18 || instr->simd_op == 0x19)
        return execute_op_branch(ctx, instr);
    int handled = exec_gc_instruction(ctx->engine, instr,
                                      ctx->operand_stack, ctx->error);
    if (handled < 0) return ctx->error ? ctx->error->status : EXEC_ERROR_TRAP;
    if (handled > 0) return EXEC_OK;
    return exec_fail(ctx->error, EXEC_ERROR_UNSUPPORTED, "unsupported opcode");
}

int execute_op_ref_null(waste_exec_context *ctx, const exec_instr *instr) {
    wasm_value value; memset(&value, 0, sizeof(value));
    if (!nullable_reference_for_heap(
            ctx->engine, (int32_t)instr->u32_imm, &value.type))
        return exec_fail(ctx->error, EXEC_ERROR_TRAP,
                         "invalid ref.null heap type");
    value.ref = UINT32_MAX;
    set_reference_dynamic_type(&value, value.type);
    if (!stack_push(ctx->operand_stack, value))
        return exec_fail(ctx->error, EXEC_ERROR_TRAP, "stack overflow");
    return EXEC_OK;
}

int execute_op_ref_func(waste_exec_context *ctx, const exec_instr *instr) {
    waste_exec_engine *eng = ctx->engine;
    wasm_value value; memset(&value, 0, sizeof(value));
    uint32_t function_type =
        instr->u32_imm < eng->import_func_count ?
        eng->function_imports[instr->u32_imm].type_index :
        eng->funcs[instr->u32_imm -
                   eng->import_func_count].type_index;
    value.type = (wasm_valtype)(WASM_VALTYPE_TYPE_REF_BASE +
                                function_type);
    value.ref = instr->u32_imm;
    set_reference_dynamic_type(&value, value.type);
    if (instr->u32_imm >= eng->import_func_count + eng->func_count)
        return exec_fail(ctx->error, EXEC_ERROR_TRAP, "ref.func index out of range");
    if (!stack_push(ctx->operand_stack, value))
        return exec_fail(ctx->error, EXEC_ERROR_TRAP, "stack overflow");
    return EXEC_OK;
}

int execute_op_ref_is_null(waste_exec_context *ctx, const exec_instr *instr) {
    (void)instr;
    wasm_value value;
    if (!stack_pop(ctx->operand_stack, &value) ||
        !is_reference_type(value.type))
        return exec_fail(ctx->error, EXEC_ERROR_TRAP, "ref.is_null operand missing");
    if (!stack_push(ctx->operand_stack, i32_value(value.ref == UINT32_MAX)))
        return exec_fail(ctx->error, EXEC_ERROR_TRAP, "stack overflow");
    return EXEC_OK;
}

int execute_op_ref_eq(waste_exec_context *ctx, const exec_instr *instr) {
    (void)instr;
    wasm_value right, left;
    if (!stack_pop(ctx->operand_stack, &right) || !is_reference_type(right.type) ||
        !stack_pop(ctx->operand_stack, &left) || !is_reference_type(left.type))
        return exec_fail(ctx->error, EXEC_ERROR_TRAP,
                         "ref.eq operands missing");
    if (!stack_push(ctx->operand_stack, i32_value(left.ref == right.ref)))
        return exec_fail(ctx->error, EXEC_ERROR_TRAP, "stack overflow");
    return EXEC_OK;
}

int execute_op_ref_as_non_null(waste_exec_context *ctx, const exec_instr *instr) {
    (void)instr;
    wasm_value value;
    if (!stack_pop(ctx->operand_stack, &value) || !is_reference_type(value.type))
        return exec_fail(ctx->error, EXEC_ERROR_TRAP,
                         "ref.as_non_null operand missing");
    if (value.ref == UINT32_MAX)
        return exec_fail(ctx->error, EXEC_ERROR_TRAP, "null reference");
    value.type = nonnullable_reference_type(value.type);
    if (!stack_push(ctx->operand_stack, value))
        return exec_fail(ctx->error, EXEC_ERROR_TRAP, "stack overflow");
    return EXEC_OK;
}

int execute_op_drop(waste_exec_context *ctx, const exec_instr *instr) {
    (void)instr;
    wasm_value ignored;
    if (!stack_pop(ctx->operand_stack, &ignored))
        return exec_fail(ctx->error, EXEC_ERROR_TRAP, "drop operand missing");
    return EXEC_OK;
}

int execute_op_select(waste_exec_context *ctx, const exec_instr *instr) {
    (void)instr;
    wasm_value condition, second, first;
    if (!stack_pop(ctx->operand_stack, &condition) ||
        !stack_pop(ctx->operand_stack, &second) ||
        !stack_pop(ctx->operand_stack, &first))
        return exec_fail(ctx->error, EXEC_ERROR_TRAP, "select operands missing");
    if (!stack_push(ctx->operand_stack, condition.i32 ? first : second))
        return exec_fail(ctx->error, EXEC_ERROR_TRAP, "stack overflow");
    return EXEC_OK;
}

int execute_op_call(waste_exec_context *ctx, const exec_instr *instr) {
    waste_exec_engine *eng = ctx->engine;
    exec_func_type *callee_type =
        &eng->types[instr->resolved_type_index];
    if (callee_type->param_count > EXEC_MAX_CALL_ARGS)
        return exec_fail(ctx->error, EXEC_ERROR_UNSUPPORTED, "call argument limit exceeded");
    if (instr->opcode == 0x12) {
        /* return_call: tail call — restart function without recursion */
        for (int i = callee_type->param_count; i-- > 0;)
            if (!stack_pop(ctx->operand_stack, &ctx->tail_args[i]))
                return exec_fail(ctx->error, EXEC_ERROR_TRAP, "call arguments missing");
        *ctx->tail_arg_count = callee_type->param_count;
        ctx->function_index = instr->u32_imm;
        return WASM_DISPATCH_TAIL_CALL;
    }
    if (!eng->evaluator.call_arg_frames[ctx->depth]) {
        eng->evaluator.call_arg_frames[ctx->depth] = (wasm_value *)calloc(
            EXEC_MAX_CALL_ARGS, sizeof(wasm_value));
        if (!eng->evaluator.call_arg_frames[ctx->depth])
            return exec_fail(ctx->error, EXEC_ERROR_RESOURCE,
                             "call arg frame allocation failed");
    }
    wasm_value *call_args = eng->evaluator.call_arg_frames[ctx->depth];
    wasm_value *call_results = eng->evaluator.call_results_buffer;
    int call_result_count = 0;
    for (int i = callee_type->param_count; i-- > 0;) {
        if (!stack_pop(ctx->operand_stack, &call_args[i]))
            return exec_fail(ctx->error, EXEC_ERROR_TRAP, "call arguments missing");
    }
    if (instr->u32_imm < eng->import_func_count &&
        eng->function_imports[instr->u32_imm].control ==
            EXEC_HOST_CONTROL_SIGSETJMP) {
        if (exec_mutation_active(eng->execution_control))
            return exec_fail(ctx->error, EXEC_ERROR_TRAP, "host operation during libc mutation");
        if ((callee_type->param_count != 1 && callee_type->param_count != 2) ||
            call_args[0].type != WASM_VALTYPE_I32 ||
            (callee_type->param_count == 2 && call_args[1].type != WASM_VALTYPE_I32) ||
            callee_type->result_count != 1 ||
            callee_type->results[0] != WASM_VALTYPE_I32)
            return exec_fail(ctx->error, EXEC_ERROR_TRAP,
                             "unsupported sigsetjmp signature");
        exec_status saved = save_jump_frame(
            ctx, (uint32_t)call_args[0].i32,
            callee_type->param_count == 2 && call_args[1].i32 != 0);
        if (saved != EXEC_OK) return saved;
        if (!stack_push(ctx->operand_stack, i32_value(0)))
            return exec_fail(ctx->error, EXEC_ERROR_TRAP,
                             "stack overflow after setjmp");
        return EXEC_OK;
    }
    exec_status status = exec_invoke_managed(
        eng, instr->u32_imm, call_args, callee_type->param_count,
        call_results, &call_result_count, ctx->error);
    if (status == EXEC_YIELD) {
        for (int i = 0; i < callee_type->param_count; i++)
            stack_push(ctx->operand_stack, call_args[i]);
        save_yield_frame(ctx);
        return EXEC_YIELD;
    }
    return handle_call_result(ctx, status, call_results, call_result_count);
}

int execute_op_call_indirect(waste_exec_context *ctx, const exec_instr *instr) {
    waste_exec_engine *eng = ctx->engine;
    wasm_value table_operand;
    exec_table *table = eng->tables[instr->simd_op];
    uint64_t element;
    if (!stack_pop(ctx->operand_stack, &table_operand) ||
        !address_value(&table_operand, table->is_64, &element))
        return exec_fail(ctx->error, EXEC_ERROR_TRAP, "call_indirect table operand missing");
    if (element >= table->size)
        return exec_fail(ctx->error, EXEC_ERROR_TRAP, "undefined element");
    exec_table_element slot = table->elements[(size_t)element];
    if (!slot.owner) {
        char message[80];
        snprintf(message, sizeof(message),
                 "uninitialized table element %llu in function %u at instruction %u",
                 (unsigned long long)element, ctx->function_index,
                 ctx->pc ? *ctx->pc : 0);
        return exec_fail(ctx->error, EXEC_ERROR_TRAP, message);
    }
    /* Imported tables also contain references defined by other modules in
     * the process graph. A fork must enter the child-owned instance even
     * when the table's owner still records the canonical parent instance. */
    waste_exec_engine *teng = exec_clone_resolve(eng, slot.owner);
    uint32_t target = slot.func_idx;
    if (target >= teng->import_func_count + teng->func_count)
        return exec_fail(ctx->error, EXEC_ERROR_TRAP, "call_indirect target out of range");
    uint32_t actual_type_index = target < teng->import_func_count ?
        teng->function_imports[target].type_index :
        teng->funcs[target - teng->import_func_count].type_index;
    if (!func_type_is_subtype(teng, actual_type_index, eng, instr->u32_imm)) {
        if (ctx->error) {
            ctx->error->status = EXEC_ERROR_TRAP;
            snprintf(ctx->error->message, sizeof(ctx->error->message),
                     "indirect call type mismatch: function %u pc %u, "
                     "table element %u targets function %u type %u, "
                     "expected type %u",
                     ctx->function_index, *ctx->pc, (unsigned)element, target,
                     actual_type_index, instr->u32_imm);
        }
        return EXEC_ERROR_TRAP;
    }
    exec_func_type *expected = &eng->types[instr->u32_imm];
    if (expected->param_count > EXEC_MAX_CALL_ARGS)
        return exec_fail(ctx->error, EXEC_ERROR_UNSUPPORTED, "call argument limit exceeded");
    if (instr->opcode == 0x13) {
        /* return_call_indirect: tail call — restart without recursion */
        for (int i = expected->param_count; i-- > 0;)
            if (!stack_pop(ctx->operand_stack, &ctx->tail_args[i]))
                return exec_fail(ctx->error, EXEC_ERROR_TRAP, "call_indirect arguments missing");
        if (teng != eng)
            return exec_invoke_managed(
                teng, target, ctx->tail_args, expected->param_count,
                ctx->results, ctx->result_count, ctx->error);
        ctx->engine = teng;
        ctx->function_index = target;
        *ctx->tail_arg_count = expected->param_count;
        return WASM_DISPATCH_TAIL_CALL;
    }
    if (!eng->evaluator.call_arg_frames[ctx->depth]) {
        eng->evaluator.call_arg_frames[ctx->depth] = (wasm_value *)calloc(
            EXEC_MAX_CALL_ARGS, sizeof(wasm_value));
        if (!eng->evaluator.call_arg_frames[ctx->depth])
            return exec_fail(ctx->error, EXEC_ERROR_RESOURCE,
                             "call arg frame allocation failed");
    }
    wasm_value *call_args = eng->evaluator.call_arg_frames[ctx->depth];
    wasm_value *call_results = eng->evaluator.call_results_buffer;
    int call_result_count = 0;
    for (int i = expected->param_count; i-- > 0;)
        if (!stack_pop(ctx->operand_stack, &call_args[i]))
            return exec_fail(ctx->error, EXEC_ERROR_TRAP, "call_indirect arguments missing");
    exec_status status = exec_invoke_managed(
        teng, target, call_args, expected->param_count,
        call_results, &call_result_count, ctx->error);
    if (status == EXEC_YIELD) {
        for (int i = 0; i < expected->param_count; i++)
            stack_push(ctx->operand_stack, call_args[i]);
        stack_push(ctx->operand_stack, table_operand);
        save_yield_frame(ctx);
        return EXEC_YIELD;
    }
    return handle_call_result(ctx, status, call_results, call_result_count);
}

int execute_op_call_ref(waste_exec_context *ctx, const exec_instr *instr) {
    waste_exec_engine *eng = ctx->engine;
    if (instr->u32_imm >= eng->type_count)
        return exec_fail(ctx->error, EXEC_ERROR_TRAP,
                         "call_ref type out of range");
    exec_func_type *callee_type = &eng->types[instr->u32_imm];
    if (callee_type->param_count > EXEC_MAX_CALL_ARGS)
        return exec_fail(ctx->error, EXEC_ERROR_UNSUPPORTED, "call argument limit exceeded");
    wasm_value reference;
    if (!stack_pop(ctx->operand_stack, &reference))
        return exec_fail(ctx->error, EXEC_ERROR_TRAP,
                         "call_ref target missing");
    if (reference.ref == UINT32_MAX)
        return exec_fail(ctx->error, EXEC_ERROR_TRAP,
                         "null function reference");
    uint32_t target = reference.ref;
    if (target >= eng->import_func_count + eng->func_count)
        return exec_fail(ctx->error, EXEC_ERROR_TRAP,
                         "call_ref target out of range");
    uint32_t actual_type_index = target < eng->import_func_count ?
        eng->function_imports[target].type_index :
        eng->funcs[target - eng->import_func_count].type_index;
    if (!func_type_is_subtype(eng, actual_type_index,
                              eng, instr->u32_imm))
        return exec_fail(ctx->error, EXEC_ERROR_TRAP,
                         "call_ref type mismatch");
    if (instr->opcode == 0x15) {
        /* return_call_ref: tail call — restart without recursion */
        for (int i = callee_type->param_count; i-- > 0;)
            if (!stack_pop(ctx->operand_stack, &ctx->tail_args[i]))
                return exec_fail(ctx->error, EXEC_ERROR_TRAP,
                                 "call_ref arguments missing");
        ctx->function_index = target;
        *ctx->tail_arg_count = callee_type->param_count;
        return WASM_DISPATCH_TAIL_CALL;
    }
    if (!eng->evaluator.call_arg_frames[ctx->depth]) {
        eng->evaluator.call_arg_frames[ctx->depth] = (wasm_value *)calloc(
            EXEC_MAX_CALL_ARGS, sizeof(wasm_value));
        if (!eng->evaluator.call_arg_frames[ctx->depth])
            return exec_fail(ctx->error, EXEC_ERROR_RESOURCE,
                             "call arg frame allocation failed");
    }
    wasm_value *call_args = eng->evaluator.call_arg_frames[ctx->depth];
    wasm_value *call_results = eng->evaluator.call_results_buffer;
    int call_result_count = 0;
    for (int i = callee_type->param_count; i-- > 0;)
        if (!stack_pop(ctx->operand_stack, &call_args[i]))
            return exec_fail(ctx->error, EXEC_ERROR_TRAP,
                             "call_ref arguments missing");
    exec_status status = exec_invoke_managed(
        eng, target, call_args, callee_type->param_count,
        call_results, &call_result_count, ctx->error);
    if (status == EXEC_YIELD) {
        for (int i = 0; i < callee_type->param_count; i++)
            stack_push(ctx->operand_stack, call_args[i]);
        stack_push(ctx->operand_stack, reference);
        save_yield_frame(ctx);
        return EXEC_YIELD;
    }
    return handle_call_result(ctx, status, call_results, call_result_count);
}

int execute_op_return(waste_exec_context *ctx, const exec_instr *instr) {
    (void)ctx; (void)instr;
    return WASM_DISPATCH_RETURN;
}

int execute_op_fc(waste_exec_context *ctx, const exec_instr *instr) {
    uint32_t sub = instr->simd_op;
    if (sub <= 7) {
        exec_status st = exec_sat_trunc(sub, ctx->operand_stack, ctx->error);
        if (st != EXEC_OK) return st;
    } else if (sub >= 8 && sub <= 11) {
        exec_status status = exec_memory_bulk(ctx, instr, sub, ctx->error);
        if (status != EXEC_OK) return status;
    } else if (sub >= 12 && sub <= 17) {
        exec_status status = exec_table_bulk(ctx, instr, sub, ctx->error);
        if (status != EXEC_OK) return status;
    } else {
        /* Unsupported 0xFC operation. */
    }
    return EXEC_OK;
}

int execute_op_simd(waste_exec_context *ctx, const exec_instr *instr) {
    waste_exec_engine *eng = ctx->engine;
    uint32_t op = instr->simd_op;

    if (op == 12) {
        /* v128.const */
        wasm_value v;
        v.type = WASM_VALTYPE_V128;
        memcpy(v.v128.bytes, instr->v128_imm.bytes, 16);
        if (!stack_push(ctx->operand_stack, v))
            return exec_fail(ctx->error, EXEC_ERROR_TRAP, "stack overflow");
        return EXEC_OK;
    }

    if (op <= 0x0b || (op >= 0x54 && op <= 0x5d)) {
        wasm_value base, vector, out;
        size_t address; uint32_t width = 16;
        int lane_memory = op >= 0x54 && op <= 0x5b;
        int store = op == 0x0b || (op >= 0x58 && op <= 0x5b);
        if (instr->memory_index >= eng->memory_count)
            return exec_fail(ctx->error, EXEC_ERROR_TRAP, "memory index out of range");
        exec_memory *memory = eng->memories[instr->memory_index];
        if (lane_memory || store) {
            if (!simd_pop(ctx->operand_stack, &vector) ||
                !stack_pop(ctx->operand_stack, &base) ||
                base.type != (memory->is_64 ? WASM_VALTYPE_I64 : WASM_VALTYPE_I32))
                return exec_fail(ctx->error, EXEC_ERROR_TRAP, "SIMD memory operands missing");
        } else if (!stack_pop(ctx->operand_stack, &base) ||
                   base.type != (memory->is_64 ? WASM_VALTYPE_I64 : WASM_VALTYPE_I32)) {
            return exec_fail(ctx->error, EXEC_ERROR_TRAP, "SIMD memory address missing");
        }
        if (lane_memory) width = UINT32_C(1) << ((op - 0x54) & 3u);
        else if (op == 0x01 || op == 0x02) width=8;
        else if (op == 0x03 || op == 0x04) width=8;
        else if (op == 0x05 || op == 0x06) width=8;
        else if (op >= 0x07 && op <= 0x0a) width=UINT32_C(1)<<(op-0x07);
        else if (op == 0x5c) width=4;
        else if (op == 0x5d) width=8;
        uint64_t base_address = memory->is_64 ? (uint64_t)base.i64 :
                                               (uint64_t)(uint32_t)base.i32;
        exec_status mem_status=memory_address(memory,base_address,
            instr->u64_imm,width,&address,ctx->error);
        if(mem_status!=EXEC_OK)return mem_status;
        if(store) {
            if(lane_memory) {
                uint32_t lane_width=UINT32_C(1)<<((op-0x58)&3u);
                mem_status = exec_memory_write(
                    memory, address,
                    vector.v128.bytes+instr->lane_index*lane_width,
                    lane_width, ctx->error);
            } else {
                mem_status = exec_memory_write(memory, address,
                                               vector.v128.bytes, 16,
                                               ctx->error);
            }
            if (mem_status != EXEC_OK) return mem_status;
            return EXEC_OK;
        }
        if(lane_memory) {
            uint8_t lane_bytes[16];
            mem_status = exec_memory_read(memory, address, lane_bytes,
                                          width, ctx->error);
            if (mem_status != EXEC_OK) return mem_status;
            memcpy(vector.v128.bytes+instr->lane_index*width,
                   lane_bytes, width);
            if(!stack_push(ctx->operand_stack,vector))
                return exec_fail(ctx->error,EXEC_ERROR_TRAP,"stack overflow");
            return EXEC_OK;
        }
        out=simd_zero();
        if(op==0x00) {
            mem_status = exec_memory_read(memory, address, out.v128.bytes,
                                          16, ctx->error);
            if (mem_status != EXEC_OK) return mem_status;
        }
        else if(op>=0x01&&op<=0x06) {
            uint32_t source_width=op<=0x02?1:op<=0x04?2:4;
            uint32_t dest_width=source_width*2;
            int signed_=(op&1)!=0;
            for(uint32_t i=0;i<16/dest_width;i++) {
                uint8_t source_bytes[8];
                uint64_t raw=0;
                mem_status = exec_memory_read(memory,
                                              address+i*source_width,
                                              source_bytes, source_width,
                                              ctx->error);
                if (mem_status != EXEC_OK) return mem_status;
                memcpy(&raw, source_bytes, source_width);
                if(signed_&&source_width<8&&(raw&(UINT64_C(1)<<(source_width*8-1))))
                    raw|=UINT64_MAX<<(source_width*8);
                simd_set_lane(&out,i,dest_width,raw);
            }
        } else if(op>=0x07&&op<=0x0a) {
            uint8_t source_bytes[8];
            uint64_t raw=0;
            mem_status = exec_memory_read(memory, address, source_bytes,
                                          width, ctx->error);
            if (mem_status != EXEC_OK) return mem_status;
            memcpy(&raw, source_bytes, width);
            for(uint32_t i=0;i<16/width;i++)simd_set_lane(&out,i,width,raw);
        } else {
            mem_status = exec_memory_read(memory, address, out.v128.bytes,
                                          width, ctx->error);
            if (mem_status != EXEC_OK) return mem_status;
        }
        if(!stack_push(ctx->operand_stack,out))
            return exec_fail(ctx->error,EXEC_ERROR_TRAP,"stack overflow");
        return EXEC_OK;
    }

    int standard_simd = exec_standard_simd_integer(
        op, op >= 0x15 && op <= 0x22 ? instr->lane_index : 0,
        op == 0x0d ? &instr->v128_imm : NULL, ctx->operand_stack, ctx->error);
    if (standard_simd < 0) return ctx->error->status;
    if (standard_simd > 0) return EXEC_OK;
    standard_simd = exec_standard_simd_float(op, ctx->operand_stack, ctx->error);
    if (standard_simd < 0) return ctx->error->status;
    if (standard_simd > 0) return EXEC_OK;

    /* SIMD ops that take operands from the stack */
    wasm_value a, b, c;
    memset(&a, 0, sizeof(a)); memset(&b, 0, sizeof(b)); memset(&c, 0, sizeof(c));

    switch (op) {
        /* Unary ops */
        case 257: /* i32x4.relaxed_trunc_f32x4_s */
            if (!stack_pop(ctx->operand_stack, &a))
                return exec_fail(ctx->error, EXEC_ERROR_TRAP, "stack underflow");
            if (!stack_push(ctx->operand_stack, exec_i32x4_relaxed_trunc_f32x4_s(a)))
                return exec_fail(ctx->error, EXEC_ERROR_TRAP, "stack overflow");
            break;
        case 258: /* i32x4.relaxed_trunc_f32x4_u */
            if (!stack_pop(ctx->operand_stack, &a))
                return exec_fail(ctx->error, EXEC_ERROR_TRAP, "stack underflow");
            if (!stack_push(ctx->operand_stack, exec_i32x4_relaxed_trunc_f32x4_u(a)))
                return exec_fail(ctx->error, EXEC_ERROR_TRAP, "stack overflow");
            break;
        case 259: /* i32x4.relaxed_trunc_f64x2_s_zero */
            if (!stack_pop(ctx->operand_stack, &a))
                return exec_fail(ctx->error, EXEC_ERROR_TRAP, "stack underflow");
            if (!stack_push(ctx->operand_stack, exec_i32x4_relaxed_trunc_f64x2_s_zero(a)))
                return exec_fail(ctx->error, EXEC_ERROR_TRAP, "stack overflow");
            break;
        case 260: /* i32x4.relaxed_trunc_f64x2_u_zero */
            if (!stack_pop(ctx->operand_stack, &a))
                return exec_fail(ctx->error, EXEC_ERROR_TRAP, "stack underflow");
            if (!stack_push(ctx->operand_stack, exec_i32x4_relaxed_trunc_f64x2_u_zero(a)))
                return exec_fail(ctx->error, EXEC_ERROR_TRAP, "stack overflow");
            break;

        /* Binary ops */
        case 256: /* i8x16.relaxed_swizzle */
            if (!stack_pop(ctx->operand_stack, &b) || !stack_pop(ctx->operand_stack, &a))
                return exec_fail(ctx->error, EXEC_ERROR_TRAP, "stack underflow");
            if (!stack_push(ctx->operand_stack, exec_i8x16_relaxed_swizzle(a, b)))
                return exec_fail(ctx->error, EXEC_ERROR_TRAP, "stack overflow");
            break;
        case 269: /* f32x4.relaxed_min */
            if (!stack_pop(ctx->operand_stack, &b) || !stack_pop(ctx->operand_stack, &a))
                return exec_fail(ctx->error, EXEC_ERROR_TRAP, "stack underflow");
            if (!stack_push(ctx->operand_stack, exec_f32x4_relaxed_min(a, b)))
                return exec_fail(ctx->error, EXEC_ERROR_TRAP, "stack overflow");
            break;
        case 270: /* f32x4.relaxed_max */
            if (!stack_pop(ctx->operand_stack, &b) || !stack_pop(ctx->operand_stack, &a))
                return exec_fail(ctx->error, EXEC_ERROR_TRAP, "stack underflow");
            if (!stack_push(ctx->operand_stack, exec_f32x4_relaxed_max(a, b)))
                return exec_fail(ctx->error, EXEC_ERROR_TRAP, "stack overflow");
            break;
        case 271: /* f64x2.relaxed_min */
            if (!stack_pop(ctx->operand_stack, &b) || !stack_pop(ctx->operand_stack, &a))
                return exec_fail(ctx->error, EXEC_ERROR_TRAP, "stack underflow");
            if (!stack_push(ctx->operand_stack, exec_f64x2_relaxed_min(a, b)))
                return exec_fail(ctx->error, EXEC_ERROR_TRAP, "stack overflow");
            break;
        case 272: /* f64x2.relaxed_max */
            if (!stack_pop(ctx->operand_stack, &b) || !stack_pop(ctx->operand_stack, &a))
                return exec_fail(ctx->error, EXEC_ERROR_TRAP, "stack underflow");
            if (!stack_push(ctx->operand_stack, exec_f64x2_relaxed_max(a, b)))
                return exec_fail(ctx->error, EXEC_ERROR_TRAP, "stack overflow");
            break;
        case 273: /* i16x8.relaxed_q15mulr_s */
            if (!stack_pop(ctx->operand_stack, &b) || !stack_pop(ctx->operand_stack, &a))
                return exec_fail(ctx->error, EXEC_ERROR_TRAP, "stack underflow");
            if (!stack_push(ctx->operand_stack, exec_i16x8_relaxed_q15mulr_s(a, b)))
                return exec_fail(ctx->error, EXEC_ERROR_TRAP, "stack overflow");
            break;
        case 274: /* i16x8.relaxed_dot_i8x16_i7x16_s */
            if (!stack_pop(ctx->operand_stack, &b) || !stack_pop(ctx->operand_stack, &a))
                return exec_fail(ctx->error, EXEC_ERROR_TRAP, "stack underflow");
            if (!stack_push(ctx->operand_stack, exec_i16x8_relaxed_dot_i8x16_i7x16_s(a, b)))
                return exec_fail(ctx->error, EXEC_ERROR_TRAP, "stack overflow");
            break;

        /* Ternary ops */
        case 261: /* f32x4.relaxed_madd */
            if (!stack_pop(ctx->operand_stack, &c) || !stack_pop(ctx->operand_stack, &b) || !stack_pop(ctx->operand_stack, &a))
                return exec_fail(ctx->error, EXEC_ERROR_TRAP, "stack underflow");
            if (!stack_push(ctx->operand_stack, exec_f32x4_relaxed_madd(a, b, c)))
                return exec_fail(ctx->error, EXEC_ERROR_TRAP, "stack overflow");
            break;
        case 262: /* f32x4.relaxed_nmadd */
            if (!stack_pop(ctx->operand_stack, &c) || !stack_pop(ctx->operand_stack, &b) || !stack_pop(ctx->operand_stack, &a))
                return exec_fail(ctx->error, EXEC_ERROR_TRAP, "stack underflow");
            if (!stack_push(ctx->operand_stack, exec_f32x4_relaxed_nmadd(a, b, c)))
                return exec_fail(ctx->error, EXEC_ERROR_TRAP, "stack overflow");
            break;
        case 263: /* f64x2.relaxed_madd */
            if (!stack_pop(ctx->operand_stack, &c) || !stack_pop(ctx->operand_stack, &b) || !stack_pop(ctx->operand_stack, &a))
                return exec_fail(ctx->error, EXEC_ERROR_TRAP, "stack underflow");
            if (!stack_push(ctx->operand_stack, exec_f64x2_relaxed_madd(a, b, c)))
                return exec_fail(ctx->error, EXEC_ERROR_TRAP, "stack overflow");
            break;
        case 264: /* f64x2.relaxed_nmadd */
            if (!stack_pop(ctx->operand_stack, &c) || !stack_pop(ctx->operand_stack, &b) || !stack_pop(ctx->operand_stack, &a))
                return exec_fail(ctx->error, EXEC_ERROR_TRAP, "stack underflow");
            if (!stack_push(ctx->operand_stack, exec_f64x2_relaxed_nmadd(a, b, c)))
                return exec_fail(ctx->error, EXEC_ERROR_TRAP, "stack overflow");
            break;
        case 265: /* i8x16.relaxed_laneselect */
            if (!stack_pop(ctx->operand_stack, &c) || !stack_pop(ctx->operand_stack, &b) || !stack_pop(ctx->operand_stack, &a))
                return exec_fail(ctx->error, EXEC_ERROR_TRAP, "stack underflow");
            if (!stack_push(ctx->operand_stack, exec_i8x16_laneselect(a, b, c)))
                return exec_fail(ctx->error, EXEC_ERROR_TRAP, "stack overflow");
            break;
        case 266: /* i16x8.relaxed_laneselect */
        case 267: /* i32x4.relaxed_laneselect */
        case 268: /* i64x2.relaxed_laneselect */
            if (!stack_pop(ctx->operand_stack, &c) || !stack_pop(ctx->operand_stack, &b) || !stack_pop(ctx->operand_stack, &a))
                return exec_fail(ctx->error, EXEC_ERROR_TRAP, "stack underflow");
            if (!stack_push(ctx->operand_stack, exec_bitselect(a, b, c)))
                return exec_fail(ctx->error, EXEC_ERROR_TRAP, "stack overflow");
            break;
        case 275: /* i32x4.relaxed_dot_i8x16_i7x16_add_s */
            if (!stack_pop(ctx->operand_stack, &c) || !stack_pop(ctx->operand_stack, &b) || !stack_pop(ctx->operand_stack, &a))
                return exec_fail(ctx->error, EXEC_ERROR_TRAP, "stack underflow");
            if (!stack_push(ctx->operand_stack, exec_i32x4_relaxed_dot_i8x16_i7x16_add_s(a, b, c)))
                return exec_fail(ctx->error, EXEC_ERROR_TRAP, "stack overflow");
            break;

        /* Eq ops */
        case 35: /* i8x16.eq */
            if (!stack_pop(ctx->operand_stack, &b) || !stack_pop(ctx->operand_stack, &a))
                return exec_fail(ctx->error, EXEC_ERROR_TRAP, "stack underflow");
            if (!stack_push(ctx->operand_stack, exec_i8x16_eq(a, b)))
                return exec_fail(ctx->error, EXEC_ERROR_TRAP, "stack overflow");
            break;
        case 37: /* i16x8.eq */
            if (!stack_pop(ctx->operand_stack, &b) || !stack_pop(ctx->operand_stack, &a))
                return exec_fail(ctx->error, EXEC_ERROR_TRAP, "stack underflow");
            if (!stack_push(ctx->operand_stack, exec_i16x8_eq(a, b)))
                return exec_fail(ctx->error, EXEC_ERROR_TRAP, "stack overflow");
            break;
        case 39: /* i32x4.eq */
            if (!stack_pop(ctx->operand_stack, &b) || !stack_pop(ctx->operand_stack, &a))
                return exec_fail(ctx->error, EXEC_ERROR_TRAP, "stack underflow");
            if (!stack_push(ctx->operand_stack, exec_i32x4_eq(a, b)))
                return exec_fail(ctx->error, EXEC_ERROR_TRAP, "stack overflow");
            break;
        case 214: /* i64x2.eq */
            if (!stack_pop(ctx->operand_stack, &b) || !stack_pop(ctx->operand_stack, &a))
                return exec_fail(ctx->error, EXEC_ERROR_TRAP, "stack underflow");
            if (!stack_push(ctx->operand_stack, exec_i64x2_eq(a, b)))
                return exec_fail(ctx->error, EXEC_ERROR_TRAP, "stack overflow");
            break;
        case 65: /* f32x4.eq */
            if (!stack_pop(ctx->operand_stack, &b) || !stack_pop(ctx->operand_stack, &a))
                return exec_fail(ctx->error, EXEC_ERROR_TRAP, "stack underflow");
            if (!stack_push(ctx->operand_stack, exec_f32x4_eq(a, b)))
                return exec_fail(ctx->error, EXEC_ERROR_TRAP, "stack overflow");
            break;
        case 71: /* f64x2.eq */
            if (!stack_pop(ctx->operand_stack, &b) || !stack_pop(ctx->operand_stack, &a))
                return exec_fail(ctx->error, EXEC_ERROR_TRAP, "stack underflow");
            if (!stack_push(ctx->operand_stack, exec_f64x2_eq(a, b)))
                return exec_fail(ctx->error, EXEC_ERROR_TRAP, "stack overflow");
            break;

        default: {
            char msg[64];
            snprintf(msg, sizeof(msg), "unsupported SIMD op %u", op);
            return exec_fail(ctx->error, EXEC_ERROR_UNSUPPORTED, msg);
        }
    }
    return EXEC_OK;
}

/* ---- Main execution loop ---- */

static inline exec_status exec_inline_scalar_load(
        waste_exec_engine *eng, exec_memory *mem0, exec_stack *stack,
        const exec_instr *instr, uint32_t width, wasm_valtype valtype,
        int sign_extend, exec_error *err) {
    if (stack->top <= 0)
        return exec_fail(err, EXEC_ERROR_TRAP, "load address missing");
    exec_memory *memory = instr->memory_index == 0 ?
        mem0 : eng->memories[instr->memory_index];
    wasm_value *slot = &stack->vals[stack->top - 1];
    uint64_t base_addr = memory->is_64 ? (uint64_t)slot->i64 :
                                         (uint64_t)(uint32_t)slot->i32;
    size_t addr = 0;
    exec_status st = exec_memory_address_inline(
        memory, base_addr, instr->u64_imm, width, &addr, err);
    if (st != EXEC_OK) return st;
    uint64_t bits = 0;
    st = exec_memory_read_scalar_fast(memory, addr, width, &bits, err);
    if (st != EXEC_OK) return st;
    if (sign_extend) {
        if (width == 1u) bits = (uint64_t)(int64_t)(int8_t)(uint8_t)bits;
        else if (width == 2u) bits = (uint64_t)(int64_t)(int16_t)(uint16_t)bits;
        else if (width == 4u) bits = (uint64_t)(int64_t)(int32_t)(uint32_t)bits;
    }
    slot->type = valtype;
    if (valtype == WASM_VALTYPE_I32) slot->i32 = (int32_t)(uint32_t)bits;
    else slot->i64 = (int64_t)bits;
    return EXEC_OK;
}

static inline exec_status exec_inline_scalar_store(
        waste_exec_engine *eng, exec_memory *mem0, exec_stack *stack,
        const exec_instr *instr, uint32_t width, wasm_valtype valtype,
        exec_error *err) {
    if (stack->top < 2)
        return exec_fail(err, EXEC_ERROR_TRAP, "store operands missing");
    exec_memory *memory = instr->memory_index == 0 ?
        mem0 : eng->memories[instr->memory_index];
    const wasm_value *val = &stack->vals[stack->top - 1];
    const wasm_value *base = &stack->vals[stack->top - 2];
    uint64_t base_addr = memory->is_64 ? (uint64_t)base->i64 :
                                         (uint64_t)(uint32_t)base->i32;
    size_t addr = 0;
    exec_status st = exec_memory_address_inline(
        memory, base_addr, instr->u64_imm, width, &addr, err);
    if (st != EXEC_OK) return st;
    uint64_t bits = valtype == WASM_VALTYPE_I64 ? (uint64_t)val->i64 :
                                                 (uint64_t)(uint32_t)val->i32;
    stack->top -= 2;
    return exec_memory_write_scalar_fast(memory, addr, bits, width, err);
}

static inline exec_status exec_inline_atomic(
        waste_exec_engine *eng, exec_memory *mem0, exec_stack *stack,
        const exec_instr *instr, exec_error *err, int *handled) {
    uint32_t sub = instr->simd_op;
    if (sub == 0x03u) { /* atomic.fence */
        *handled = 1;
        return EXEC_OK;
    }
    if (instr->memory_index >= eng->memory_count) {
        *handled = 0;
        return EXEC_OK;
    }
    exec_memory *memory = instr->memory_index == 0 ?
        mem0 : eng->memories[instr->memory_index];
    if (sub >= 0x10u && sub <= 0x13u) { /* i32.atomic.load/8_u/16_u, i64.atomic.load */
        uint32_t width = sub == 0x10u ? 4u : sub == 0x11u ? 8u : sub == 0x12u ? 1u : 2u;
        wasm_valtype vtype = sub == 0x11u ? WASM_VALTYPE_I64 : WASM_VALTYPE_I32;
        uint64_t base_addr = 0;
        if (stack->top < 1 || !address_value(&stack->vals[stack->top - 1], memory->is_64, &base_addr)) {
            *handled = 0;
            return EXEC_OK;
        }
        *handled = 1;
        if (base_addr <= UINT64_MAX - instr->u64_imm &&
            ((base_addr + instr->u64_imm) & (width - 1u)))
            return exec_fail(err, EXEC_ERROR_TRAP, "unaligned atomic memory access");
        size_t addr = 0;
        exec_status st = exec_memory_address_inline(memory, base_addr, instr->u64_imm, width, &addr, err);
        if (st != EXEC_OK) return st;
        uint64_t bits = 0;
        st = exec_memory_read_scalar_fast(memory, addr, width, &bits, err);
        if (st != EXEC_OK) return st;
        wasm_value *slot = &stack->vals[stack->top - 1];
        slot->type = vtype;
        if (vtype == WASM_VALTYPE_I32) slot->i32 = (int32_t)(uint32_t)bits;
        else slot->i64 = (int64_t)bits;
        return EXEC_OK;
    }
    if (sub == 0x17u || sub == 0x18u) { /* i32.atomic.store, i64.atomic.store */
        uint32_t width = sub == 0x17u ? 4u : 8u;
        wasm_valtype vtype = sub == 0x17u ? WASM_VALTYPE_I32 : WASM_VALTYPE_I64;
        uint64_t base_addr = 0;
        if (stack->top < 2 || stack->vals[stack->top - 1].type != vtype ||
            !address_value(&stack->vals[stack->top - 2], memory->is_64, &base_addr)) {
            *handled = 0;
            return EXEC_OK;
        }
        *handled = 1;
        if (base_addr <= UINT64_MAX - instr->u64_imm &&
            ((base_addr + instr->u64_imm) & (width - 1u)))
            return exec_fail(err, EXEC_ERROR_TRAP, "unaligned atomic memory access");
        size_t addr = 0;
        exec_status st = exec_memory_address_inline(memory, base_addr, instr->u64_imm, width, &addr, err);
        if (st != EXEC_OK) return st;
        uint64_t bits = vtype == WASM_VALTYPE_I32 ?
            (uint64_t)(uint32_t)stack->vals[stack->top - 1].i32 :
            (uint64_t)stack->vals[stack->top - 1].i64;
        stack->top -= 2;
        return exec_memory_write_scalar_fast(memory, addr, bits, width, err);
    }
    if (sub == 0x1eu || sub == 0x1fu || sub == 0x25u || sub == 0x26u ||
        sub == 0x2cu || sub == 0x2du || sub == 0x33u || sub == 0x34u ||
        sub == 0x3au || sub == 0x3bu || sub == 0x41u || sub == 0x42u) {
        int is_64_val = (sub == 0x1fu || sub == 0x26u || sub == 0x2du ||
                         sub == 0x34u || sub == 0x3bu || sub == 0x42u);
        uint32_t width = is_64_val ? 8u : 4u;
        wasm_valtype vtype = is_64_val ? WASM_VALTYPE_I64 : WASM_VALTYPE_I32;
        uint64_t base_addr = 0;
        if (stack->top < 2 || stack->vals[stack->top - 1].type != vtype ||
            !address_value(&stack->vals[stack->top - 2], memory->is_64, &base_addr)) {
            *handled = 0;
            return EXEC_OK;
        }
        *handled = 1;
        if (base_addr <= UINT64_MAX - instr->u64_imm &&
            ((base_addr + instr->u64_imm) & (width - 1u)))
            return exec_fail(err, EXEC_ERROR_TRAP, "unaligned atomic memory access");
        size_t addr = 0;
        exec_status st = exec_memory_address_inline(memory, base_addr, instr->u64_imm, width, &addr, err);
        if (st != EXEC_OK) return st;
        uint64_t old = 0;
        st = exec_memory_read_scalar_fast(memory, addr, width, &old, err);
        if (st != EXEC_OK) return st;
        uint64_t operand = is_64_val ? (uint64_t)stack->vals[stack->top - 1].i64 :
                                       (uint64_t)(uint32_t)stack->vals[stack->top - 1].i32;
        uint64_t next = operand;
        if (sub == 0x1eu || sub == 0x1fu) next = old + operand;
        else if (sub == 0x25u || sub == 0x26u) next = old - operand;
        else if (sub == 0x2cu || sub == 0x2du) next = old & operand;
        else if (sub == 0x33u || sub == 0x34u) next = old | operand;
        else if (sub == 0x3au || sub == 0x3bu) next = old ^ operand;
        if (!is_64_val) next = (uint32_t)next;
        st = exec_memory_write_scalar_fast(memory, addr, next, width, err);
        if (st != EXEC_OK) return st;
        stack->top--;
        wasm_value *out = &stack->vals[stack->top - 1];
        out->type = vtype;
        if (is_64_val) out->i64 = (int64_t)old;
        else out->i32 = (int32_t)(uint32_t)old;
        return EXEC_OK;
    }
    if (sub == 0x48u || sub == 0x49u) { /* i32/i64.atomic.rmw.cmpxchg */
        int is_64_val = (sub == 0x49u);
        uint32_t width = is_64_val ? 8u : 4u;
        wasm_valtype vtype = is_64_val ? WASM_VALTYPE_I64 : WASM_VALTYPE_I32;
        uint64_t base_addr = 0;
        if (stack->top < 3 || stack->vals[stack->top - 1].type != vtype ||
            stack->vals[stack->top - 2].type != vtype ||
            !address_value(&stack->vals[stack->top - 3], memory->is_64, &base_addr)) {
            *handled = 0;
            return EXEC_OK;
        }
        *handled = 1;
        if (base_addr <= UINT64_MAX - instr->u64_imm &&
            ((base_addr + instr->u64_imm) & (width - 1u)))
            return exec_fail(err, EXEC_ERROR_TRAP, "unaligned atomic memory access");
        size_t addr = 0;
        exec_status st = exec_memory_address_inline(memory, base_addr, instr->u64_imm, width, &addr, err);
        if (st != EXEC_OK) return st;
        uint64_t old = 0;
        st = exec_memory_read_scalar_fast(memory, addr, width, &old, err);
        if (st != EXEC_OK) return st;
        uint64_t exp = is_64_val ? (uint64_t)stack->vals[stack->top - 2].i64 :
                                   (uint64_t)(uint32_t)stack->vals[stack->top - 2].i32;
        if (old == exp) {
            uint64_t rep = is_64_val ? (uint64_t)stack->vals[stack->top - 1].i64 :
                                       (uint64_t)(uint32_t)stack->vals[stack->top - 1].i32;
            st = exec_memory_write_scalar_fast(memory, addr, rep, width, err);
            if (st != EXEC_OK) return st;
        }
        stack->top -= 2;
        wasm_value *out = &stack->vals[stack->top - 1];
        out->type = vtype;
        if (is_64_val) out->i64 = (int64_t)old;
        else out->i32 = (int32_t)(uint32_t)old;
        return EXEC_OK;
    }
    *handled = 0;
    return EXEC_OK;
}

/* Slow safepoint handler for cancellation, signals, and cooperative yield.
 * Returns EXEC_OK normally, WASM_DISPATCH_TAIL_CALL when a signal longjmp
 * restored *resume_pc to the sigsetjmp site, or another status on exit/yield. */
static int exec_loop_safepoint(waste_exec_context *ctx, waste_exec_engine *eng,
                               exec_execution_control *control,
                               uint32_t next_pc, uint32_t *resume_pc,
                               exec_error *err) {
    if (!control) return EXEC_OK;
    if (control->stopped)
        return (int)exec_execution_check(control, err);
    if ((control->poll || control->signal_poll) && !control->remaining) {
        control->remaining = 4095;
        exec_status stop = exec_execution_check(control, err);
        if (stop != EXEC_OK) return (int)stop;
        if (control->signal_deliver && !control->synchronous_callbacks &&
            !exec_mutation_active(control)) {
            *ctx->pc = next_pc;
            stop = control->signal_deliver(control->signal_context, eng, err);
            if (stop == EXEC_ERROR_LONGJMP) {
                int restored = handle_call_result(ctx, stop, NULL, 0);
                if (restored == EXEC_OK) {
                    *resume_pc = *ctx->pc;
                    return WASM_DISPATCH_TAIL_CALL;
                }
                return restored;
            }
            if (stop != EXEC_OK) return (int)stop;
        }
        /* Cooperative pump: between opcodes the operand stack is a stable
         * value-type checkpoint, so we may save the next PC and yield. */
        if (control->pump_quantum_ns && control->pump_clock_now) {
            uint64_t now = control->pump_clock_now(control->pump_clock_context);
            if (!control->last_pump_ns) control->last_pump_ns = now;
            if (now - control->last_pump_ns >= control->pump_quantum_ns) {
                control->last_pump_ns = now;
                *ctx->pc = next_pc;
                save_yield_frame(ctx);
                if (err) err->yield_reason = EXEC_YIELD_PUMP;
                return EXEC_YIELD;
            }
        }
    }
    return EXEC_OK;
}

static exec_status exec_check_insn_limit(waste_exec_context *ctx,
                                         waste_exec_engine *eng,
                                         exec_execution_control *control,
                                         uint32_t current_pc,
                                         int *longjmp_restored,
                                         exec_error *err) {
    *longjmp_restored = 0;
    if (control->stopped || ((control->poll || control->signal_poll) && !control->remaining)) {
        uint32_t next_pc = current_pc;
        int sp = exec_loop_safepoint(ctx, eng, control, current_pc, &next_pc, err);
        if (sp == WASM_DISPATCH_TAIL_CALL) {
            *ctx->pc = next_pc;
            *longjmp_restored = 1;
            return EXEC_OK;
        }
        if (sp != EXEC_OK) return (exec_status)sp;
    } else if (control->poll || control->signal_poll) {
        control->remaining--;
    }
    waste_resource_budget *resources = control->resources;
    if (resources->instruction_limit && resources->instructions >= resources->instruction_limit) {
        if (!resources->exhausted) resources->exhausted = WASTE_RESOURCE_INSTRUCTIONS;
        return exec_execution_check(control, err);
    }
    if (resources->instructions != UINT64_MAX) resources->instructions++;
    return EXEC_OK;
}

/* ---- Compact iterative scalar interpreter (fast path) ---- */

EXEC_ALWAYS_INLINE uint64_t exec_value_to_fast(const wasm_value *v) {
    if (v->type == WASM_VALTYPE_I32) return (uint64_t)(uint32_t)v->i32;
    if (v->type == WASM_VALTYPE_I64) return (uint64_t)v->i64;
    if (v->type == WASM_VALTYPE_F32) {
        uint32_t w = 0;
        memcpy(&w, &v->f32, 4);
        return (uint64_t)w;
    }
    uint64_t bits = 0;
    memcpy(&bits, &v->f64, 8);
    return bits;
}

EXEC_ALWAYS_INLINE wasm_value exec_fast_to_value(wasm_valtype type, uint64_t raw) {
    wasm_value v;
    memset(&v, 0, sizeof(v));
    v.type = type;
    if (type == WASM_VALTYPE_I32) {
        v.i32 = (int32_t)(uint32_t)raw;
    } else if (type == WASM_VALTYPE_I64) {
        v.i64 = (int64_t)raw;
    } else if (type == WASM_VALTYPE_F32) {
        uint32_t w = (uint32_t)raw;
        memcpy(&v.f32, &w, 4);
    } else {
        memcpy(&v.f64, &raw, 8);
    }
    return v;
}

static int exec_fast_grow_frames(exec_evaluator_state *ev, uint32_t needed) {
    if (ev->fast_frame_capacity >= needed) return 1;
    uint32_t cap = ev->fast_frame_capacity ? ev->fast_frame_capacity : 64u;
    while (cap < needed) {
        if (cap >= EXEC_MAX_CALL_DEPTH) { cap = EXEC_MAX_CALL_DEPTH; break; }
        cap *= 2u;
    }
    if (cap < needed) return 0;
    exec_fast_frame *next = (exec_fast_frame *)realloc(
        ev->fast_frames, (size_t)cap * sizeof(*next));
    if (!next) return 0;
    ev->fast_frames = next;
    ev->fast_frame_capacity = cap;
    return 1;
}

static int exec_fast_grow_slots(exec_evaluator_state *ev, uint32_t needed) {
    if (ev->fast_slot_capacity >= needed) return 1;
    uint32_t cap = ev->fast_slot_capacity ? ev->fast_slot_capacity : 4096u;
    while (cap < needed) {
        if (cap > UINT32_MAX / 2u) { cap = needed; break; }
        cap *= 2u;
    }
    if (cap < needed) return 0;
    uint64_t *next = (uint64_t *)realloc(ev->fast_slots, (size_t)cap * sizeof(*next));
    if (!next) return 0;
    ev->fast_slots = next;
    ev->fast_slot_capacity = cap;
    return 1;
}

static exec_status exec_fast_depth_exhausted(waste_exec_engine *eng,
                                             uint32_t base_depth, int cur_idx,
                                             uint32_t callee_func_idx,
                                             exec_error *err) {
    uint32_t total = base_depth + (uint32_t)cur_idx + 1u;
    for (int i = 0; i <= cur_idx; i++) {
        eng->evaluator.call_func_trace[base_depth + (uint32_t)i] =
            eng->evaluator.fast_frames[base_depth + (uint32_t)i].func_idx;
    }
    char message[512];
    int pos = snprintf(message, sizeof(message),
             "call stack exhausted at depth %u (limit %u) calling func %u; trace:",
             total, EXEC_MAX_CALL_DEPTH, callee_func_idx);
    uint32_t start = total > 16u ? total - 16u : 0u;
    for (uint32_t i = start; i < total && pos < (int)sizeof(message) - 8; i++) {
        pos += snprintf(message + pos, sizeof(message) - (size_t)pos,
                        " %u", eng->evaluator.call_func_trace[i]);
    }
    return exec_fail(err, EXEC_ERROR_TRAP, message);
}

static int exec_fast_ensure_eval_depth(waste_exec_engine *eng, uint32_t depth,
                                       uint32_t storage_count, exec_error *err) {
    if (!eng->evaluator.operand_frames[depth]) {
        eng->evaluator.operand_frames[depth] =
            (exec_stack *)calloc(1, sizeof(*eng->evaluator.operand_frames[depth]));
    }
    if (!eng->evaluator.control_frames[depth]) {
        eng->evaluator.control_frames[depth] = (exec_control *)calloc(
            EXEC_MAX_CONTROL, sizeof(*eng->evaluator.control_frames[depth]));
    }
    if (!eng->evaluator.operand_frames[depth] || !eng->evaluator.control_frames[depth]) {
        exec_fail(err, EXEC_ERROR_RESOURCE, "runtime frame allocation failed");
        return 0;
    }
    if (eng->evaluator.local_frame_capacities[depth] < storage_count) {
        wasm_value *next = (wasm_value *)realloc(
            eng->evaluator.local_frames[depth],
            (size_t)storage_count * sizeof(*next));
        if (!next) {
            exec_fail(err, EXEC_ERROR_RESOURCE, "runtime locals allocation failed");
            return 0;
        }
        eng->evaluator.local_frames[depth] = next;
        eng->evaluator.local_frame_capacities[depth] = storage_count;
    }
    return 1;
}

static exec_status exec_fast_sync_to_evaluator(waste_exec_engine *eng,
                                               uint32_t base_depth, int top_idx,
                                               uint32_t leaf_sp_rel,
                                               uint32_t leaf_pc,
                                               int mark_yield,
                                               exec_error *err) {
    exec_fast_frame *frames = eng->evaluator.fast_frames;
    const uint64_t *slots = eng->evaluator.fast_slots;

    for (int fi = 0; fi <= top_idx; fi++) {
        uint32_t d = base_depth + (uint32_t)fi;
        exec_fast_frame *f = &frames[d];
        const exec_func *func = &eng->funcs[f->defined_index];
        const exec_func_type *sig = &eng->types[func->type_index];
        uint32_t storage = f->local_total ? f->local_total : 1u;
        if (!exec_fast_ensure_eval_depth(eng, d, storage, err))
            return EXEC_ERROR_RESOURCE;

        eng->evaluator.call_func_trace[d] = f->func_idx;
        eng->evaluator.frame_generations[d] = f->frame_generation;

        wasm_value *dst_locs = eng->evaluator.local_frames[d];
        for (uint32_t i = 0; i < (uint32_t)sig->param_count; i++)
            dst_locs[i] = exec_fast_to_value(sig->params[i], slots[f->locals_base + i]);
        for (uint32_t i = 0; i < func->local_count; i++) {
            uint32_t li = (uint32_t)sig->param_count + i;
            dst_locs[li] = exec_fast_to_value(func->locals[i], slots[f->locals_base + li]);
        }

        uint32_t pc_for_types = (fi < top_idx) ? f->pc : leaf_pc;
        int ctop = 0;
        if (!exec_fast_analyze_controls(eng, func, pc_for_types, NULL, NULL, 0u,
                                        eng->evaluator.control_frames[d], &ctop))
            return exec_fail(err, EXEC_ERROR_TRAP, "control stack rebuild failed");
        f->control_top = ctop;

        uint32_t op_top = (fi < top_idx) ?
            (frames[d + 1u].locals_base - f->stack_base) : leaf_sp_rel;
        if (op_top > EXEC_MAX_STACK)
            return exec_fail(err, EXEC_ERROR_TRAP, "operand stack overflow on yield sync");
        exec_stack *dst_stack = eng->evaluator.operand_frames[d];
        dst_stack->top = (int)op_top;
        for (uint32_t i = 0; i < op_top; i++)
            dst_stack->vals[i] = exec_fast_to_value(WASM_VALTYPE_I64, slots[f->stack_base + i]);

        if (mark_yield) {
            eng->evaluator.yield_frames[d].valid = 1;
            eng->evaluator.yield_frames[d].func_idx = f->func_idx;
            eng->evaluator.yield_frames[d].pc = pc_for_types;
            eng->evaluator.yield_frames[d].control_top = ctop;
        }
    }
    return EXEC_OK;
}

static exec_status exec_fast_load_yielded(waste_exec_engine *eng,
                                          uint32_t depth,
                                          const exec_func *func,
                                          exec_fast_frame *out_frame,
                                          uint32_t slots_base,
                                          uint32_t *sp_rel_out,
                                          exec_error *err) {
    exec_yield_frame yf = eng->evaluator.yield_frames[depth];
    eng->evaluator.yield_frames[depth].valid = 0;
    const exec_func_type *sig = &eng->types[func->type_index];
    uint32_t local_total = (uint32_t)sig->param_count + func->local_count;
    uint32_t need_slots = slots_base + local_total + func->max_stack + 4u;
    if (!exec_fast_grow_slots(&eng->evaluator, need_slots))
        return exec_fail(err, EXEC_ERROR_RESOURCE, "fast frame growth failed");

    const wasm_value *src_locs = eng->evaluator.local_frames[depth];
    uint64_t *dst_slots = eng->evaluator.fast_slots + slots_base;
    for (uint32_t i = 0; i < local_total; i++)
        dst_slots[i] = src_locs ? exec_value_to_fast(&src_locs[i]) : 0;

    exec_stack *src_stack = eng->evaluator.operand_frames[depth];
    int op_top = src_stack ? src_stack->top : 0;
    if (op_top < 0 || (uint32_t)op_top > func->max_stack + 4u)
        return exec_fail(err, EXEC_ERROR_TRAP, "resumed operand stack overflow");
    uint64_t *dst_op = dst_slots + local_total;
    for (int i = 0; i < op_top; i++)
        dst_op[i] = exec_value_to_fast(&src_stack->vals[i]);

    out_frame->func_idx = yf.func_idx;
    out_frame->defined_index = yf.func_idx - eng->import_func_count;
    out_frame->pc = yf.pc;
    out_frame->seg_start = yf.pc;
    out_frame->locals_base = slots_base;
    out_frame->stack_base = slots_base + local_total;
    out_frame->local_total = (uint16_t)local_total;
    out_frame->control_top = yf.control_top;
    out_frame->frame_generation = eng->evaluator.frame_generations[depth];
    *sp_rel_out = (uint32_t)op_top;
    return EXEC_OK;
}

static exec_status exec_fast_unwind_longjmp(waste_exec_engine *eng,
                                            uint32_t base_depth,
                                            int *cur_idx_io,
                                            exec_error *err,
                                            int *restored_idx_out,
                                            uint32_t *restored_pc_out,
                                            uint32_t *restored_sp_rel_out) {
    *restored_idx_out = -1;
    int fi = *cur_idx_io;
    for (; fi >= 0; fi--) {
        uint32_t d = base_depth + (uint32_t)fi;
        exec_fast_frame *f = &eng->evaluator.fast_frames[d];
        exec_func *func = &eng->funcs[f->defined_index];
        uint32_t storage = f->local_total ? f->local_total : 1u;
        if (!exec_fast_ensure_eval_depth(eng, d, storage, err))
            return EXEC_ERROR_RESOURCE;
        waste_exec_context ctx;
        memset(&ctx, 0, sizeof(ctx));
        uint32_t tmp_pc = f->pc;
        int tmp_ctop = f->control_top;
        ctx.engine = eng;
        ctx.function = func;
        ctx.type = &eng->types[func->type_index];
        ctx.locals = eng->evaluator.local_frames[d];
        ctx.local_count = f->local_total;
        ctx.function_index = f->func_idx;
        ctx.operand_stack = eng->evaluator.operand_frames[d];
        ctx.controls = eng->evaluator.control_frames[d];
        ctx.control_top = &tmp_ctop;
        ctx.depth = d;
        ctx.frame_generation = f->frame_generation;
        ctx.error = err;
        ctx.pc = &tmp_pc;
        int restored = restore_jump_frame(&ctx);
        if (restored < 0) return err ? err->status : EXEC_ERROR_TRAP;
        if (restored > 0) {
            if (eng->execution_control)
                eng->execution_control->fast_stack_bounds_valid = 0;
            uint32_t op_top = (uint32_t)ctx.operand_stack->top;
            if (!exec_fast_grow_slots(&eng->evaluator,
                    f->stack_base + func->max_stack + 4u) ||
                op_top > func->max_stack + 4u)
                return exec_fail(err, EXEC_ERROR_TRAP, "longjmp operand stack overflow");
            for (uint32_t i = 0; i < f->local_total; i++)
                eng->evaluator.fast_slots[f->locals_base + i] =
                    exec_value_to_fast(&ctx.locals[i]);
            for (uint32_t i = 0; i < op_top; i++)
                eng->evaluator.fast_slots[f->stack_base + i] =
                    exec_value_to_fast(&ctx.operand_stack->vals[i]);
            f->control_top = tmp_ctop;
            *restored_idx_out = fi;
            *restored_pc_out = tmp_pc + 1u;
            *restored_sp_rel_out = op_top;
            return EXEC_OK;
        }
        if (eng->evaluator.jump_snapshot_count)
            invalidate_jump_frame(eng, d, f->frame_generation);
    }
    return EXEC_ERROR_LONGJMP;
}

static exec_status exec_fast_handle_safepoint(waste_exec_engine *eng,
                                              uint32_t base_depth,
                                              int *cur_idx_io,
                                              uint32_t *pc_io,
                                              uint32_t *sp_rel_io,
                                              exec_error *err,
                                              int *longjmp_resumed_out) {
    *longjmp_resumed_out = 0;
    exec_execution_control *control = eng->execution_control;
    if (!control) return EXEC_OK;
    if (control->stopped)
        return exec_execution_check(control, err);
    if ((control->poll || control->signal_poll) && !control->remaining) {
        control->remaining = 4095u;
        exec_status stop = exec_execution_check(control, err);
        if (stop != EXEC_OK) return stop;
        if (control->signal_deliver && !control->synchronous_callbacks &&
            !exec_mutation_active(control)) {
            int cur_idx = *cur_idx_io;
            exec_fast_frame *f = &eng->evaluator.fast_frames[base_depth + (uint32_t)cur_idx];
            const exec_func *cur_func = &eng->funcs[f->defined_index];
            eng->evaluator.active_call_depth = base_depth + (uint32_t)cur_idx + 1u;
            eng->evaluator.fast_slot_top = f->stack_base + cur_func->max_stack + 4u;
            stop = control->signal_deliver(control->signal_context, eng, err);
            if (stop == EXEC_ERROR_LONGJMP) {
                int r_idx = -1;
                uint32_t r_pc = 0, r_sp_rel = 0;
                exec_status lj = exec_fast_unwind_longjmp(
                    eng, base_depth, cur_idx_io, err, &r_idx, &r_pc, &r_sp_rel);
                if (lj != EXEC_OK) return lj;
                *cur_idx_io = r_idx;
                *pc_io = r_pc;
                *sp_rel_io = r_sp_rel;
                *longjmp_resumed_out = 1;
                return EXEC_OK;
            }
            if (stop != EXEC_OK) return stop;
            control = eng->execution_control;
        }
        if (control && control->pump_quantum_ns && control->pump_clock_now) {
            uint64_t now = control->pump_clock_now(control->pump_clock_context);
            if (!control->last_pump_ns) control->last_pump_ns = now;
            if (now - control->last_pump_ns >= control->pump_quantum_ns) {
                control->last_pump_ns = now;
                exec_status sy = exec_fast_sync_to_evaluator(
                    eng, base_depth, *cur_idx_io, *sp_rel_io, *pc_io, 1, err);
                if (sy != EXEC_OK) return sy;
                if (err) err->yield_reason = EXEC_YIELD_PUMP;
                return EXEC_YIELD;
            }
        }
    }
    return EXEC_OK;
}

static exec_status exec_fast_handle_sigsetjmp(waste_exec_engine *eng,
                                             uint32_t base_depth,
                                             int cur_idx,
                                             uint32_t pc,
                                             int param_count,
                                             uint64_t *sp,
                                             exec_fast_frame *f,
                                             exec_error *err) {
    exec_execution_control *control = eng->execution_control;
    if (exec_mutation_active(control))
        return exec_fail(err, EXEC_ERROR_TRAP, "host operation during libc mutation");
    uint32_t d = base_depth + (uint32_t)cur_idx;
    exec_func *func = &eng->funcs[f->defined_index];
    uint32_t sp_rel = (uint32_t)(sp - (eng->evaluator.fast_slots + f->stack_base));
    exec_status sy = exec_fast_sync_to_evaluator(
        eng, base_depth, cur_idx, sp_rel, pc, 0, err);
    if (sy != EXEC_OK) return sy;
    exec_stack *estk = eng->evaluator.operand_frames[d];
    if ((param_count != 1 && param_count != 2) || estk->top < param_count)
        return exec_fail(err, EXEC_ERROR_TRAP, "unsupported sigsetjmp signature");
    uint32_t env_ptr = (uint32_t)sp[-param_count];
    int save_mask = (param_count == 2 && (uint32_t)sp[-1] != 0);
    estk->top -= param_count;
    waste_exec_context ctx;
    memset(&ctx, 0, sizeof(ctx));
    uint32_t tmp_pc = pc;
    int tmp_ctop = f->control_top;
    ctx.engine = eng;
    ctx.function = func;
    ctx.type = &eng->types[func->type_index];
    ctx.locals = eng->evaluator.local_frames[d];
    ctx.local_count = f->local_total;
    ctx.function_index = f->func_idx;
    ctx.operand_stack = estk;
    ctx.controls = eng->evaluator.control_frames[d];
    ctx.control_top = &tmp_ctop;
    ctx.depth = d;
    ctx.frame_generation = f->frame_generation;
    ctx.error = err;
    ctx.pc = &tmp_pc;
    return save_jump_frame(&ctx, env_ptr, save_mask);
}

EXEC_ALWAYS_INLINE uint64_t *exec_fast_carry(uint64_t *frame_stack, uint64_t *sp,
                                             uint16_t stack_height, uint16_t arity) {
    uint64_t *dst = frame_stack + stack_height;
    if (arity == 0u) return dst;
    if (arity == 1u) {
        *dst = sp[-1];
        return dst + 1u;
    }
    memmove(dst, sp - arity, (size_t)arity * sizeof(uint64_t));
    return dst + arity;
}

static exec_status exec_fast_invoke_core(waste_exec_engine *eng,
                                         uint32_t func_idx,
                                         const wasm_value *args, int arg_count,
                                         wasm_value *results_val,
                                         int *result_count,
                                         const uint64_t *raw_args_in,
                                         uint64_t *results_raw_out,
                                         exec_error *err, uint32_t base_depth,
                                         int resuming);

static EXEC_NOINLINE exec_status exec_fast_trap_msg(exec_error *err, const char *msg) {
    return exec_fail(err, EXEC_ERROR_TRAP, msg);
}

static EXEC_NOINLINE exec_status exec_fast_trap_unreachable(
        exec_error *err, uint32_t func_idx, uint32_t pc) {
    if (err) {
        err->status = EXEC_ERROR_TRAP;
        snprintf(err->message, sizeof(err->message),
                 "unreachable in function %u at pc %u", func_idx, pc);
    }
    return EXEC_ERROR_TRAP;
}

static EXEC_NOINLINE exec_status exec_fast_grow_call_buffers(
        exec_evaluator_state *ev, uint32_t next_depth,
        uint32_t need_slots, exec_error *err) {
    if (ev->fast_frame_capacity <= next_depth &&
        !exec_fast_grow_frames(ev, next_depth + 1u))
        return exec_fail(err, EXEC_ERROR_RESOURCE, "fast frame alloc failed");
    if (ev->fast_slot_capacity < need_slots &&
        !exec_fast_grow_slots(ev, need_slots))
        return exec_fail(err, EXEC_ERROR_RESOURCE, "fast stack alloc failed");
    return EXEC_OK;
}

static EXEC_NOINLINE exec_status exec_fast_load_slow(
        exec_memory *memory, uint64_t base_raw, uint64_t offset,
        uint32_t width, uint32_t kind_flags, uint64_t *out, exec_error *err) {
    uint64_t base_addr = (memory && memory->is_64) ? base_raw : (uint64_t)(uint32_t)base_raw;
    size_t addr = 0;
    exec_status st = exec_memory_address_inline(memory, base_addr, offset, width, &addr, err);
    if (st != EXEC_OK) return st;
    uint64_t bits = 0;
    st = exec_memory_read_scalar_fast(memory, addr, width, &bits, err);
    if (st != EXEC_OK) return st;
    if (kind_flags & 1u) {
        if (width == 1u) bits = (uint64_t)(int64_t)(int8_t)(uint8_t)bits;
        else if (width == 2u) bits = (uint64_t)(int64_t)(int16_t)(uint16_t)bits;
        else if (width == 4u) bits = (uint64_t)(int64_t)(int32_t)(uint32_t)bits;
    }
    *out = (kind_flags & 2u) ? bits : (uint64_t)(uint32_t)bits;
    return EXEC_OK;
}

static EXEC_NOINLINE exec_status exec_fast_store_slow(
        exec_memory *memory, uint64_t base_raw, uint64_t offset,
        uint64_t bits, uint32_t width, exec_error *err) {
    uint64_t base_addr = (memory && memory->is_64) ? base_raw : (uint64_t)(uint32_t)base_raw;
    size_t addr = 0;
    exec_status st = exec_memory_address_inline(memory, base_addr, offset, width, &addr, err);
    if (st != EXEC_OK) return st;
    return exec_memory_write_scalar_fast(memory, addr, bits, width, err);
}

EXEC_ALWAYS_INLINE int exec_fast_resolve_linear_page(
        exec_memory *memory, uint64_t base_raw, uint64_t offset,
        uint32_t width, uint8_t req_prot,
        uint64_t *page_out, size_t *in_page_out) {
    if (__builtin_expect(
            memory && !memory->is_64 &&
            memory->page_data && memory->page_protection, 1)) {
        uint64_t visible_pages = memory->process_virtual_memory ?
            memory->pages : memory->linear_pages;
        uint64_t base_addr = (uint64_t)(uint32_t)base_raw;
        if (__builtin_expect(visible_pages <= (UINT64_MAX >> 16) &&
                             base_addr <= UINT64_MAX - offset, 1)) {
            uint64_t size = visible_pages << 16;
            uint64_t effective = base_addr + offset;
            if (__builtin_expect(effective <= size && width <= size - effective &&
                                 effective <= SIZE_MAX, 1)) {
                size_t addr = (size_t)effective;
                size_t in_page = addr & (EXEC_PAGE_SIZE - 1u);
                uint64_t page = (uint64_t)addr >> 16;
                if (__builtin_expect(
                        in_page + width <= EXEC_PAGE_SIZE &&
                        (memory->page_protection[page] & req_prot) == req_prot &&
                        (!memory->access_check ||
                         ((memory->fast_access_mask & req_prot) &&
                          (uint64_t)(page - memory->fast_exclude_first_page) >=
                              memory->fast_exclude_page_count)), 1)) {
                    *page_out = page;
                    *in_page_out = in_page;
                    return 1;
                }
            }
        }
    }
    return 0;
}

static const uint8_t exec_fast_zero_page[EXEC_PAGE_SIZE];

static EXEC_NOINLINE exec_status exec_fast_load_tlb_miss(
        exec_memory *memory, exec_fast_mem_tlb_entry *tlb,
        uint64_t base_raw, uint64_t offset,
        uint32_t width, uint32_t kind_flags, uint64_t *out, exec_error *err) {
    exec_memory_refresh_fast_cache(memory);
    uint64_t page = 0;
    size_t in_page = 0;
    if (tlb && exec_fast_resolve_linear_page(
            memory, base_raw, offset, width, EXEC_MEMORY_PROT_READ, &page, &in_page)) {
        const exec_memory_page *pg = memory->page_data[page];
        const uint8_t *rptr = pg ? pg->bytes : exec_fast_zero_page;
        if (memory->fast_byte_limit && page < (UINT64_C(1) << 17)) {
            exec_fast_mem_tlb_entry *entry = &tlb[page & EXEC_FAST_MEM_TLB_MASK];
            entry->rtag = (memory->fast_cache_epoch << 17) | page;
            entry->rptr = rptr;
        }
        uint64_t bits = exec_read_le_bytes(rptr + in_page, width);
        if (kind_flags & 1u) {
            if (width == 1u) bits = (uint64_t)(int64_t)(int8_t)(uint8_t)bits;
            else if (width == 2u) bits = (uint64_t)(int64_t)(int16_t)(uint16_t)bits;
            else if (width == 4u) bits = (uint64_t)(int64_t)(int32_t)(uint32_t)bits;
        }
        *out = (kind_flags & 2u) ? bits : (uint64_t)(uint32_t)bits;
        return EXEC_OK;
    }
    return exec_fast_load_slow(memory, base_raw, offset, width, kind_flags, out, err);
}

static EXEC_NOINLINE exec_status exec_fast_store_tlb_miss(
        exec_memory *memory, exec_fast_mem_tlb_entry *tlb,
        uint64_t base_raw, uint64_t offset,
        uint64_t bits, uint32_t width, exec_error *err) {
    exec_memory_refresh_fast_cache(memory);
    uint64_t page = 0;
    size_t in_page = 0;
    if (tlb && exec_fast_resolve_linear_page(
            memory, base_raw, offset, width, EXEC_MEMORY_PROT_WRITE, &page, &in_page)) {
        exec_memory_page *pg = memory->page_data[page];
        if (pg && (pg->refs <= 1u || pg->shared)) {
            if (memory->fast_byte_limit && page < (UINT64_C(1) << 17)) {
                exec_fast_mem_tlb_entry *entry = &tlb[page & EXEC_FAST_MEM_TLB_MASK];
                entry->wtag = (memory->fast_cache_epoch << 17) | page;
                entry->wpg = pg;
            }
            exec_write_le_bytes(pg->bytes + in_page, bits, width);
            pg->dirty = 1u;
            return EXEC_OK;
        }
    }
    exec_status st = exec_fast_store_slow(memory, base_raw, offset, bits, width, err);
    if (st != EXEC_OK) return st;
    if (tlb) {
        exec_memory_refresh_fast_cache(memory);
        if (exec_fast_resolve_linear_page(
                memory, base_raw, offset, width, EXEC_MEMORY_PROT_WRITE, &page, &in_page)) {
            exec_memory_page *pg = memory->page_data[page];
            if (pg && (pg->refs <= 1u || pg->shared) &&
                memory->fast_byte_limit && page < (UINT64_C(1) << 17)) {
                exec_fast_mem_tlb_entry *entry = &tlb[page & EXEC_FAST_MEM_TLB_MASK];
                entry->wtag = (memory->fast_cache_epoch << 17) | page;
                entry->wpg = pg;
                if ((memory->page_protection[page] & EXEC_MEMORY_PROT_READ) ==
                    EXEC_MEMORY_PROT_READ) {
                    entry->rtag = (memory->fast_cache_epoch << 17) | page;
                    entry->rptr = pg->bytes;
                }
            }
        }
    }
    return EXEC_OK;
}

EXEC_ALWAYS_INLINE exec_status exec_fast_load_val(
        exec_memory *memory, int is_mem0, exec_fast_mem_tlb_entry *tlb,
        uint64_t base_raw, uint64_t offset,
        uint32_t width, uint32_t kind_flags, uint64_t *out, exec_error *err) {
    if (__builtin_expect(is_mem0, 1)) {
        uint64_t limit = memory->fast_byte_limit;
        uint64_t base_addr = (uint64_t)(uint32_t)base_raw;
        uint64_t effective = base_addr + offset;
        size_t in_page = (size_t)(effective & (EXEC_PAGE_SIZE - 1u));
        uint64_t page = effective >> 16;
        if (__builtin_expect(
                effective >= base_addr &&
                effective <= limit &&
                width <= limit - effective &&
                in_page <= EXEC_PAGE_SIZE - width, 1)) {
            uint64_t tag = (memory->fast_cache_epoch << 17) | page;
            exec_fast_mem_tlb_entry *entry = &tlb[page & EXEC_FAST_MEM_TLB_MASK];
            if (__builtin_expect(entry->rtag == tag, 1)) {
                uint64_t bits = exec_read_le_bytes(entry->rptr + in_page, width);
                if (kind_flags & 1u) {
                    if (width == 1u) bits = (uint64_t)(int64_t)(int8_t)(uint8_t)bits;
                    else if (width == 2u) bits = (uint64_t)(int64_t)(int16_t)(uint16_t)bits;
                    else if (width == 4u) bits = (uint64_t)(int64_t)(int32_t)(uint32_t)bits;
                }
                *out = (kind_flags & 2u) ? bits : (uint64_t)(uint32_t)bits;
                return EXEC_OK;
            }
        }
        return exec_fast_load_tlb_miss(memory, tlb, base_raw, offset, width, kind_flags, out, err);
    }
    uint64_t page = 0;
    size_t in_page = 0;
    if (__builtin_expect(exec_fast_resolve_linear_page(
            memory, base_raw, offset, width, EXEC_MEMORY_PROT_READ, &page, &in_page), 1)) {
        const exec_memory_page *pg = memory->page_data[page];
        uint64_t bits = pg ? exec_read_le_bytes(pg->bytes + in_page, width) : 0u;
        if (kind_flags & 1u) {
            if (width == 1u) bits = (uint64_t)(int64_t)(int8_t)(uint8_t)bits;
            else if (width == 2u) bits = (uint64_t)(int64_t)(int16_t)(uint16_t)bits;
            else if (width == 4u) bits = (uint64_t)(int64_t)(int32_t)(uint32_t)bits;
        }
        *out = (kind_flags & 2u) ? bits : (uint64_t)(uint32_t)bits;
        return EXEC_OK;
    }
    return exec_fast_load_slow(memory, base_raw, offset, width, kind_flags, out, err);
}

EXEC_ALWAYS_INLINE exec_status exec_fast_store_val(
        exec_memory *memory, int is_mem0, exec_fast_mem_tlb_entry *tlb,
        uint64_t base_raw, uint64_t offset,
        uint64_t bits, uint32_t width, exec_error *err) {
    if (__builtin_expect(is_mem0, 1)) {
        uint64_t limit = memory->fast_byte_limit;
        uint64_t base_addr = (uint64_t)(uint32_t)base_raw;
        uint64_t effective = base_addr + offset;
        size_t in_page = (size_t)(effective & (EXEC_PAGE_SIZE - 1u));
        uint64_t page = effective >> 16;
        if (__builtin_expect(
                effective >= base_addr &&
                effective <= limit &&
                width <= limit - effective &&
                in_page <= EXEC_PAGE_SIZE - width, 1)) {
            uint64_t tag = (memory->fast_cache_epoch << 17) | page;
            exec_fast_mem_tlb_entry *entry = &tlb[page & EXEC_FAST_MEM_TLB_MASK];
            if (__builtin_expect(entry->wtag == tag, 1)) {
                exec_memory_page *pg = entry->wpg;
                if (__builtin_expect(pg->refs <= 1u || pg->shared, 1)) {
                    exec_write_le_bytes(pg->bytes + in_page, bits, width);
                    pg->dirty = 1u;
                    return EXEC_OK;
                }
            }
        }
        return exec_fast_store_tlb_miss(memory, tlb, base_raw, offset, bits, width, err);
    }
    uint64_t page = 0;
    size_t in_page = 0;
    if (__builtin_expect(exec_fast_resolve_linear_page(
            memory, base_raw, offset, width, EXEC_MEMORY_PROT_WRITE, &page, &in_page), 1)) {
        exec_memory_page *pg = memory->page_data[page];
        if (__builtin_expect(pg && (pg->refs <= 1 || pg->shared), 1)) {
            exec_write_le_bytes(pg->bytes + in_page, bits, width);
            pg->dirty = 1;
            return EXEC_OK;
        }
    }
    return exec_fast_store_slow(memory, base_raw, offset, bits, width, err);
}

EXEC_ALWAYS_INLINE exec_status exec_fast_scalar_load(
        waste_exec_engine *eng, exec_memory *mem0, exec_fast_mem_tlb_entry *tlb,
        const exec_fast_op *op, uint64_t *sp, uint32_t width,
        uint32_t kind_flags, exec_error *err) {
    exec_memory *memory = op->aux16 == 0u ? mem0 : eng->memories[op->aux16];
    uint64_t *slot = sp - 1;
    return exec_fast_load_val(
        memory, op->aux16 == 0u && mem0 != NULL, tlb, *slot, op->u1, width, kind_flags, slot, err);
}

EXEC_ALWAYS_INLINE void exec_fast_zero_locals(uint64_t *dst, uint32_t count) {
    if (__builtin_expect(count <= 16u, 1)) {
        for (uint32_t i = 0; i < count; i++) dst[i] = 0u;
    } else {
        memset(dst, 0, (size_t)count * sizeof(uint64_t));
    }
}

EXEC_ALWAYS_INLINE exec_status exec_fast_scalar_store(
        waste_exec_engine *eng, exec_memory *mem0, exec_fast_mem_tlb_entry *tlb,
        const exec_fast_op *op, uint64_t *sp, uint32_t width,
        int is_64_val, exec_error *err) {
    exec_memory *memory = op->aux16 == 0u ? mem0 : eng->memories[op->aux16];
    uint64_t bits = is_64_val ? sp[-1] : (uint64_t)(uint32_t)sp[-1];
    return exec_fast_store_val(
        memory, op->aux16 == 0u && mem0 != NULL, tlb, sp[-2], op->u1, bits, width, err);
}

static EXEC_NOINLINE exec_status exec_fast_fc_op(
        waste_exec_engine *eng, const exec_fast_op *op,
        uint64_t **sp_io, exec_error *err) {
    uint32_t sub = op->subop;
    if (sub <= 7u) {
        uint64_t *sp = *sp_io;
        if (sub == 0u || sub == 1u || sub == 4u || sub == 5u) {
            uint32_t fi = (uint32_t)sp[-1];
            float fv; memcpy(&fv, &fi, 4);
            sp[-1] = sub == 0u ? (uint64_t)trunc_sat_i32_s_f32(fv) :
                     sub == 1u ? (uint64_t)trunc_sat_i32_u_f32(fv) :
                     sub == 4u ? trunc_sat_i64_s_f32(fv) :
                                 trunc_sat_i64_u_f32(fv);
        } else {
            double dv; memcpy(&dv, &sp[-1], 8);
            sp[-1] = sub == 2u ? (uint64_t)trunc_sat_i32_s_f64(dv) :
                     sub == 3u ? (uint64_t)trunc_sat_i32_u_f64(dv) :
                     sub == 6u ? trunc_sat_i64_s_f64(dv) :
                                 trunc_sat_i64_u_f64(dv);
        }
        return EXEC_OK;
    }
    return exec_fast_memory_bulk(eng, op, sp_io, err);
}

static EXEC_NOINLINE void exec_fast_format_linked_err(
        const exec_function_import *linked_imp, exec_status st, exec_error *err) {
    if (!linked_imp || st == EXEC_OK || st == EXEC_YIELD ||
        st == EXEC_ERROR_EXIT || !err)
        return;
    char detail[sizeof(err->message)];
    snprintf(detail, sizeof(detail), "%.110s via %.48s.%.80s",
             err->message[0] ? err->message : "linked call failed",
             linked_imp->linked_module ? linked_imp->linked_module : "",
             linked_imp->linked_name ? linked_imp->linked_name : "");
    snprintf(err->message, sizeof(err->message), "%s", detail);
}

static EXEC_NOINLINE exec_status exec_fast_call_external(
        waste_exec_engine *eng, waste_exec_engine *teng,
        const exec_function_import *linked_imp, uint32_t target_idx,
        const exec_func_type *ctype, uint32_t pcount,
        uint32_t base_depth, int cur_idx, uint32_t pc,
        const uint64_t *raw_args,
        uint64_t *raw_results_out, int *rcount_out, exec_error *err) {
    exec_evaluator_state *ev = &eng->evaluator;
    exec_fast_frame *f = &ev->fast_frames[base_depth + (uint32_t)cur_idx];
    const exec_func *func = &eng->funcs[f->defined_index];
    f->pc = pc;
    ev->active_call_depth = base_depth + (uint32_t)cur_idx + 1u;
    ev->fast_slot_top = f->stack_base + func->max_stack + 4u;
    for (int fi = 0; fi <= cur_idx; fi++)
        ev->call_func_trace[base_depth + (uint32_t)fi] =
            ev->fast_frames[base_depth + (uint32_t)fi].func_idx;

    /* Candidate 4: zero-marshaling raw ABI when calling a fast_eligible DSO/engine func. */
    if (teng != eng && target_idx >= teng->import_func_count &&
        teng->evaluator.active_call_depth < EXEC_MAX_CALL_DEPTH) {
        uint32_t pdepth = teng->evaluator.active_call_depth;
        if (!teng->evaluator.yield_frames[pdepth].valid) {
            uint32_t tcdef = target_idx - teng->import_func_count;
            exec_func *tfunc = &teng->funcs[tcdef];
            if (tfunc->encoded_body) {
                exec_status ms = exec_materialize_function(teng, tcdef, err);
                if (ms != EXEC_OK) {
                    exec_fast_format_linked_err(linked_imp, ms, err);
                    return ms;
                }
            }
            exec_execution_control *tctrl = teng->execution_control;
            if (tfunc->fast_eligible &&
                !(tctrl && tctrl->resources && tctrl->resources->instruction_limit)) {
                teng->evaluator.call_func_trace[pdepth] = target_idx;
                teng->evaluator.active_call_depth = pdepth + 1u;
                exec_status st = exec_fast_invoke_core(
                    teng, target_idx, NULL, (int)pcount, NULL, rcount_out,
                    raw_args, raw_results_out, err, pdepth, 0);
                if (st != EXEC_YIELD) {
                    if (st == EXEC_OK) teng->evaluator.host_call_tokens[pdepth] = 0;
                    else memset(&teng->evaluator.host_call_tokens[pdepth], 0,
                                (EXEC_MAX_CALL_DEPTH - pdepth) * sizeof(uint64_t));
                }
                if (st == EXEC_YIELD && teng->execution_control &&
                    teng->execution_control->synchronous_callbacks) {
                    teng->evaluator.yield_frames[pdepth].valid = 0;
                    teng->evaluator.host_call_tokens[pdepth] = 0;
                    st = exec_fail(err, EXEC_ERROR_UNSUPPORTED,
                                   "blocking operations in signal handlers are unsupported");
                }
                teng->evaluator.active_call_depth = pdepth;
                exec_fast_format_linked_err(linked_imp, st, err);
                return st;
            }
        }
    }

    wasm_value call_args_buf[EXEC_MAX_CALL_ARGS];
    for (uint32_t i = 0; i < pcount; i++)
        call_args_buf[i] = exec_fast_to_value(ctype->params[i], raw_args[i]);
    wasm_value *call_results = ev->call_results_buffer;
    int call_result_count = 0;
    exec_status st = exec_invoke_managed(
        teng, target_idx, pcount ? call_args_buf : NULL, (int)pcount,
        call_results, &call_result_count, err);
    exec_fast_format_linked_err(linked_imp, st, err);
    if (st == EXEC_OK) {
        for (int i = 0; i < call_result_count; i++)
            raw_results_out[i] = exec_value_to_fast(&call_results[i]);
        *rcount_out = call_result_count;
    }
    return st;
}

EXEC_ALWAYS_INLINE exec_status exec_fast_inline_atomic(
        waste_exec_engine *eng, exec_memory *mem0, const exec_fast_op *op,
        uint64_t **sp_io, exec_error *err, int *handled) {
    uint32_t sub = op->subop;
    if (sub == 0x03u) { *handled = 1; return EXEC_OK; }
    exec_memory *memory = op->aux16 == 0u ? mem0 : eng->memories[op->aux16];
    uint64_t *sp = *sp_io;
    if (sub >= 0x10u && sub <= 0x13u) {
        uint32_t width = sub == 0x10u ? 4u : sub == 0x11u ? 8u : sub == 0x12u ? 1u : 2u;
        uint64_t base_addr = memory->is_64 ? sp[-1] : (uint64_t)(uint32_t)sp[-1];
        *handled = 1;
        if (base_addr <= UINT64_MAX - op->u1 && ((base_addr + op->u1) & (width - 1u)))
            return exec_fail(err, EXEC_ERROR_TRAP, "unaligned atomic memory access");
        size_t addr = 0;
        exec_status st = exec_memory_address_inline(memory, base_addr, op->u1, width, &addr, err);
        if (__builtin_expect(st != EXEC_OK, 0)) return st;
        uint64_t bits = 0;
        st = exec_memory_read_scalar_fast(memory, addr, width, &bits, err);
        if (__builtin_expect(st != EXEC_OK, 0)) return st;
        sp[-1] = (sub == 0x11u) ? bits : (uint64_t)(uint32_t)bits;
        return EXEC_OK;
    }
    if (sub == 0x17u || sub == 0x18u) {
        uint32_t width = sub == 0x17u ? 4u : 8u;
        uint64_t base_addr = memory->is_64 ? sp[-2] : (uint64_t)(uint32_t)sp[-2];
        *handled = 1;
        if (base_addr <= UINT64_MAX - op->u1 && ((base_addr + op->u1) & (width - 1u)))
            return exec_fail(err, EXEC_ERROR_TRAP, "unaligned atomic memory access");
        size_t addr = 0;
        exec_status st = exec_memory_address_inline(memory, base_addr, op->u1, width, &addr, err);
        if (__builtin_expect(st != EXEC_OK, 0)) return st;
        uint64_t bits = sub == 0x18u ? sp[-1] : (uint64_t)(uint32_t)sp[-1];
        *sp_io = sp - 2;
        return exec_memory_write_scalar_fast(memory, addr, bits, width, err);
    }
    if (sub == 0x1eu || sub == 0x1fu || sub == 0x25u || sub == 0x26u ||
        sub == 0x2cu || sub == 0x2du || sub == 0x33u || sub == 0x34u ||
        sub == 0x3au || sub == 0x3bu || sub == 0x41u || sub == 0x42u) {
        int is_64 = (sub == 0x1fu || sub == 0x26u || sub == 0x2du ||
                     sub == 0x34u || sub == 0x3bu || sub == 0x42u);
        uint32_t width = is_64 ? 8u : 4u;
        uint64_t base_addr = memory->is_64 ? sp[-2] : (uint64_t)(uint32_t)sp[-2];
        *handled = 1;
        if (base_addr <= UINT64_MAX - op->u1 && ((base_addr + op->u1) & (width - 1u)))
            return exec_fail(err, EXEC_ERROR_TRAP, "unaligned atomic memory access");
        size_t addr = 0;
        exec_status st = exec_memory_address_inline(memory, base_addr, op->u1, width, &addr, err);
        if (__builtin_expect(st != EXEC_OK, 0)) return st;
        uint64_t old = 0;
        st = exec_memory_read_scalar_fast(memory, addr, width, &old, err);
        if (__builtin_expect(st != EXEC_OK, 0)) return st;
        uint64_t operand = is_64 ? sp[-1] : (uint64_t)(uint32_t)sp[-1];
        uint64_t next = old;
        if (sub <= 0x1fu) next = old + operand;
        else if (sub <= 0x26u) next = old - operand;
        else if (sub <= 0x2du) next = old & operand;
        else if (sub <= 0x34u) next = old | operand;
        else if (sub <= 0x3bu) next = old ^ operand;
        else next = operand;
        st = exec_memory_write_scalar_fast(memory, addr, next, width, err);
        if (__builtin_expect(st != EXEC_OK, 0)) return st;
        sp[-2] = is_64 ? old : (uint64_t)(uint32_t)old;
        *sp_io = sp - 1;
        return EXEC_OK;
    }
    if (sub == 0x48u || sub == 0x49u) {
        int is_64 = (sub == 0x49u);
        uint32_t width = is_64 ? 8u : 4u;
        uint64_t base_addr = memory->is_64 ? sp[-3] : (uint64_t)(uint32_t)sp[-3];
        *handled = 1;
        if (base_addr <= UINT64_MAX - op->u1 && ((base_addr + op->u1) & (width - 1u)))
            return exec_fail(err, EXEC_ERROR_TRAP, "unaligned atomic memory access");
        size_t addr = 0;
        exec_status st = exec_memory_address_inline(memory, base_addr, op->u1, width, &addr, err);
        if (__builtin_expect(st != EXEC_OK, 0)) return st;
        uint64_t old = 0;
        st = exec_memory_read_scalar_fast(memory, addr, width, &old, err);
        if (__builtin_expect(st != EXEC_OK, 0)) return st;
        uint64_t exp = is_64 ? sp[-2] : (uint64_t)(uint32_t)sp[-2];
        if (old == exp) {
            uint64_t rep = is_64 ? sp[-1] : (uint64_t)(uint32_t)sp[-1];
            st = exec_memory_write_scalar_fast(memory, addr, rep, width, err);
            if (__builtin_expect(st != EXEC_OK, 0)) return st;
        }
        sp[-3] = is_64 ? old : (uint64_t)(uint32_t)old;
        *sp_io = sp - 2;
        return EXEC_OK;
    }
    *handled = 0;
    return EXEC_OK;
}

static uint64_t exec_fast_f32_minmax(uint64_t raw_a, uint64_t raw_b, int is_max) {
    uint32_t ai = (uint32_t)raw_a, bi = (uint32_t)raw_b;
    float a, b, result;
    memcpy(&a, &ai, 4);
    memcpy(&b, &bi, 4);
    int a_nan = ((ai & 0x7F800000u) == 0x7F800000u) && (ai & 0x007FFFFFu);
    int b_nan = ((bi & 0x7F800000u) == 0x7F800000u) && (bi & 0x007FFFFFu);
    if (a_nan || b_nan) return (uint64_t)0x7FC00000u;
    if (a == 0.0f && b == 0.0f) return (uint64_t)(is_max ? (ai & bi) : (ai | bi));
    result = is_max ? (a > b ? a : b) : (a < b ? a : b);
    uint32_t ri = 0;
    memcpy(&ri, &result, 4);
    return (uint64_t)ri;
}

static uint64_t exec_fast_f64_minmax(uint64_t ai, uint64_t bi, int is_max) {
    double a, b, result;
    memcpy(&a, &ai, 8);
    memcpy(&b, &bi, 8);
    int a_nan = ((ai & UINT64_C(0x7FF0000000000000)) == UINT64_C(0x7FF0000000000000)) &&
                (ai & UINT64_C(0x000FFFFFFFFFFFFF));
    int b_nan = ((bi & UINT64_C(0x7FF0000000000000)) == UINT64_C(0x7FF0000000000000)) &&
                (bi & UINT64_C(0x000FFFFFFFFFFFFF));
    if (a_nan || b_nan) return UINT64_C(0x7FF8000000000000);
    if (a == 0.0 && b == 0.0) return is_max ? (ai & bi) : (ai | bi);
    result = is_max ? (a > b ? a : b) : (a < b ? a : b);
    uint64_t ri = 0;
    memcpy(&ri, &result, 8);
    return ri;
}

#if (defined(__GNUC__) || defined(__clang__)) && !defined(__wasm__)
#define FAST_USE_THREADED 1
#else
#define FAST_USE_THREADED 0
#endif

#if defined(__wasm__) && defined(__clang__) && defined(__wasm_tail_call__)
#define FAST_USE_WASM_TAIL_CALL 1
#else
#define FAST_USE_WASM_TAIL_CALL 0
#endif

static EXEC_NOINLINE exec_status exec_fast_check_stack_global(
        waste_exec_engine *eng, uint32_t gidx, uint64_t raw, exec_error *err) {
    exec_execution_control *control = eng->execution_control;
    if ((eng->abi_global_kinds[gidx] & EXEC_ABI_GLOBAL_STACK) && control) {
        uint32_t sp_val = (uint32_t)raw;
        if (control->fast_stack_bounds_valid) {
            if (sp_val < control->fast_stack_low ||
                sp_val > control->fast_stack_high || (sp_val & 15u)) {
                if (control->stack_check)
                    return control->stack_check(control->stack_context, eng, sp_val, err);
            }
        } else if (control->stack_check) {
            return control->stack_check(control->stack_context, eng, sp_val, err);
        }
    }
    return EXEC_OK;
}

#define FAST_DISPATCH_ENTRIES(E) \
    E(0x00), E(0x01), E(unsupported), E(unsupported), E(0x04), E(0x05), \
    E(unsupported), E(unsupported), E(unsupported), E(unsupported), E(unsupported), \
    E(unsupported), E(0x0c), E(0x0d), E(0x0e), E(0x0f), \
    E(0x10), E(0x11), E(0x10), E(0x11), \
    E(unsupported), E(unsupported), E(unsupported), E(unsupported), \
    E(unsupported), E(unsupported), \
    E(0x1a), E(0x1b), \
    E(unsupported), E(unsupported), E(unsupported), E(unsupported), \
    E(0x20), E(0x21), E(0x22), E(0x23), E(0x24), \
    E(unsupported), E(unsupported), E(unsupported), \
    E(0x28), E(0x29), E(load_misc), E(load_misc), E(load_misc), E(0x2d), \
    E(load_misc), E(0x2f), E(load_misc), E(load_misc), E(load_misc), \
    E(load_misc), E(load_misc), E(load_misc), \
    E(0x36), E(0x37), E(store_misc), E(store_misc), E(0x3a), E(0x3b), \
    E(store_misc), E(store_misc), E(store_misc), \
    E(0x3f), E(0x40), \
    E(0x41), E(0x42), E(0x41), E(0x42), \
    E(0x45), E(0x46), E(0x47), E(0x48), E(0x49), E(0x4a), E(0x4b), \
    E(0x4c), E(0x4d), E(0x4e), E(0x4f), \
    E(0x50), E(i64_cmp), E(i64_cmp), E(i64_cmp), E(i64_cmp), E(i64_cmp), \
    E(i64_cmp), E(i64_cmp), E(i64_cmp), E(i64_cmp), E(i64_cmp), \
    E(f32_cmp), E(f32_cmp), E(f32_cmp), E(f32_cmp), E(f32_cmp), E(f32_cmp), \
    E(f64_cmp), E(f64_cmp), E(f64_cmp), E(f64_cmp), E(f64_cmp), E(f64_cmp), \
    E(i32_bits), E(i32_bits), E(i32_bits), \
    E(0x6a), E(0x6b), E(0x6c), \
    E(i32_divrem), E(i32_divrem), E(i32_divrem), E(i32_divrem), \
    E(0x71), E(0x72), E(0x73), E(0x74), E(0x75), E(0x76), \
    E(i32_rot), E(i32_rot), \
    E(i64_bits), E(i64_bits), E(i64_bits), \
    E(0x7c), E(0x7d), E(0x7e), \
    E(i64_divrem), E(i64_divrem), E(i64_divrem), E(i64_divrem), \
    E(0x83), E(0x84), E(0x85), E(0x86), E(0x87), E(0x88), \
    E(i64_rot), E(i64_rot), \
    E(f32_un), E(f32_un), E(f32_un), E(f32_un), E(f32_un), E(f32_un), E(f32_un), \
    E(f32_bin), E(f32_bin), E(f32_bin), E(f32_bin), \
    E(0x96), E(0x96), E(0x98), \
    E(f64_un), E(f64_un), E(f64_un), E(f64_un), E(f64_un), E(f64_un), E(f64_un), \
    E(f64_bin), E(f64_bin), E(f64_bin), E(f64_bin), \
    E(0xa4), E(0xa4), E(0xa6), \
    E(0xa7), \
    E(f32_trunc), E(f32_trunc), E(f64_trunc), E(f64_trunc), \
    E(0xac), E(0xad), \
    E(f32_trunc), E(f32_trunc), E(f64_trunc), E(f64_trunc), \
    E(f32_conv), E(f32_conv), E(f32_conv), E(f32_conv), \
    E(0xb6), \
    E(f64_conv), E(f64_conv), E(f64_conv), E(f64_conv), \
    E(0xbb), \
    E(reinterp), E(reinterp), E(reinterp), E(reinterp), \
    E(i32_bits), E(i32_bits), \
    E(i64_bits), E(i64_bits), E(i64_bits), \
    E(unsupported), E(unsupported), E(unsupported), E(unsupported), \
    E(unsupported), E(unsupported), E(unsupported), E(unsupported), \
    E(unsupported), E(unsupported), E(unsupported), \
    E(unsupported), E(unsupported), E(unsupported), E(unsupported), \
    E(unsupported), E(unsupported), E(unsupported), E(unsupported), \
    E(0xd8), E(0xd9), E(unsupported), E(unsupported), \
    E(unsupported), E(unsupported), E(unsupported), E(unsupported), \
    E(0xe0), E(0xe1), E(0xe2), E(0xe3), E(0xe4), \
    E(0xe5), E(0xe6), E(0xe7), E(0xe8), E(0xe9), E(0xea), \
    E(0xeb), E(0xec), E(0xed), E(0xee), E(0xef), \
    E(0xf0), \
    E(unsupported), E(unsupported), E(unsupported), E(unsupported), \
    E(unsupported), E(unsupported), E(unsupported), E(unsupported), \
    E(unsupported), E(unsupported), E(unsupported), \
    E(0xfc), E(unsupported), E(0xfe), E(unsupported)

#define FAST_CUR_PC() ((uint32_t)(pc_ptr - code))

#define FAST_FLUSH_SEG(cur_pc) do { \
    exec_execution_control *_ctrl = VM(control); \
    uint32_t _cur = (cur_pc); \
    uint32_t _ops = _cur >= VM(seg_start) ? _cur - VM(seg_start) + 1u : 0u; \
    if (_ctrl) { \
        waste_resource_budget *_res = _ctrl->resources; \
        if (_res && _res->instructions <= UINT64_MAX - _ops) \
            _res->instructions += _ops; \
        if (_ctrl->poll || _ctrl->signal_poll) { \
            if (_ops >= _ctrl->remaining + 1u) _ctrl->remaining = 0u; \
            else _ctrl->remaining -= _ops; \
        } \
    } \
    VM(seg_start) = _cur + 1u; \
} while (0)

#define FAST_SAFEPOINT(next_pc_val) do { \
    if (__builtin_expect(VM(control) && (VM(control)->stopped || \
        ((VM(control)->poll || VM(control)->signal_poll) && !VM(control)->remaining)), 0)) { \
        uint32_t _npc = (next_pc_val); \
        uint32_t _sp_rel = (uint32_t)(sp - VM(frame_stack)); \
        int _lj = 0; \
        int _cidx = VM(cur_idx); \
        VM(f)->pc = _npc; \
        exec_status _sf = exec_fast_handle_safepoint( \
            VM(eng), VM(base_depth), &_cidx, &_npc, &_sp_rel, VM(err), &_lj); \
        VM(cur_idx) = _cidx; \
        if (_sf != EXEC_OK) { FAST_GOTO_FAIL(_sf); } \
        VM(control) = VM(eng)->execution_control; \
        VM(f) = &VM(ev)->fast_frames[VM(base_depth) + (uint32_t)VM(cur_idx)]; \
        VM(func) = &VM(eng)->funcs[VM(f)->defined_index]; \
        code = VM(func)->fast_code; \
        locals = VM(ev)->fast_slots + VM(f)->locals_base; \
        VM(frame_stack) = VM(ev)->fast_slots + VM(f)->stack_base; \
        sp = VM(frame_stack) + _sp_rel; \
        if (_lj) { \
            VM(seg_start) = _npc; \
            FAST_JUMP(_npc); \
        } \
        pc_ptr = code + _npc; \
    } \
} while (0)

#define FAST_TAKE_STATIC_BRANCH(cur_op, br_at_pc) do { \
    const exec_fast_op *_bop = (cur_op); \
    FAST_FLUSH_SEG((br_at_pc)); \
    if (_bop->subop & EXEC_FAST_OP_BR_RETURN) { \
        FAST_GOTO_RETURN(); \
    } \
    sp = exec_fast_carry(VM(frame_stack), sp, _bop->aux16, (uint16_t)_bop->u1); \
    uint32_t _next_pc = _bop->u0; \
    VM(seg_start) = _next_pc; \
    if (_bop->subop & EXEC_FAST_OP_BR_BACKWARD) { \
        FAST_SAFEPOINT(_next_pc); \
    } \
    FAST_JUMP(_next_pc); \
} while (0)

#define FAST_DO_TAIL_ENTER do { \
    if (__builtin_expect(VM(ev)->jump_snapshot_count != 0, 0)) \
        invalidate_jump_frame(VM(eng), VM(base_depth) + (uint32_t)VM(cur_idx), VM(f)->frame_generation); \
    { \
        uint32_t child_total_locals = VM(tail_pcount) + VM(tail_callee)->local_count; \
        uint32_t need_slots = VM(f)->locals_base + child_total_locals + VM(tail_callee)->max_stack + 4u; \
        if (__builtin_expect(VM(ev)->fast_slot_capacity < need_slots, 0)) { \
            uint32_t cur_sp_rel = (uint32_t)(sp - VM(frame_stack)); \
            uint32_t args_rel = (uint32_t)(VM(tail_args_ptr) - VM(frame_stack)); \
            exec_status st = exec_fast_grow_call_buffers( \
                VM(ev), VM(base_depth) + (uint32_t)VM(cur_idx), need_slots, VM(err)); \
            if (st != EXEC_OK) FAST_GOTO_FAIL(st); \
            VM(f) = &VM(ev)->fast_frames[VM(base_depth) + (uint32_t)VM(cur_idx)]; \
            locals = VM(ev)->fast_slots + VM(f)->locals_base; \
            VM(frame_stack) = VM(ev)->fast_slots + VM(f)->stack_base; \
            sp = VM(frame_stack) + cur_sp_rel; \
            VM(tail_args_ptr) = VM(frame_stack) + args_rel; \
        } \
        memmove(locals, VM(tail_args_ptr), (size_t)VM(tail_pcount) * sizeof(uint64_t)); \
        exec_fast_zero_locals(locals + VM(tail_pcount), VM(tail_callee)->local_count); \
        VM(f)->func_idx = VM(tail_target_idx); \
        VM(f)->defined_index = VM(tail_cdef); \
        VM(f)->pc = 0; \
        VM(f)->seg_start = 0; \
        VM(f)->stack_base = VM(f)->locals_base + child_total_locals; \
        VM(f)->local_total = (uint16_t)child_total_locals; \
        VM(f)->frame_generation = ++VM(ev)->frame_generations[VM(base_depth) + (uint32_t)VM(cur_idx)]; \
        VM(func) = VM(tail_callee); \
        code = VM(func)->fast_code; \
        VM(frame_stack) = VM(ev)->fast_slots + VM(f)->stack_base; \
        sp = VM(frame_stack); \
        VM(seg_start) = 0; \
        uint32_t entry_pc = VM(func)->fast_entry_pc; \
        pc_ptr = code + entry_pc; \
        FAST_SAFEPOINT(entry_pc); \
        FAST_JUMP(entry_pc); \
    } \
} while (0)

#define FAST_DO_SYNC_YIELD do { \
    uint32_t sp_rel_cur = (uint32_t)(sp - VM(frame_stack)); \
    exec_status sy = exec_fast_sync_to_evaluator( \
        VM(eng), VM(base_depth), VM(cur_idx), sp_rel_cur, FAST_CUR_PC(), 1, VM(err)); \
    VM(ev)->fast_slot_top = VM(entry_slot_top); \
    return sy == EXEC_OK ? EXEC_YIELD : sy; \
} while (0)

#define FAST_DO_CALL_LONGJMP do { \
    int r_idx = -1; \
    uint32_t r_pc = 0, r_sp_rel = 0; \
    int cidx = VM(cur_idx); \
    exec_status lj = exec_fast_unwind_longjmp( \
        VM(eng), VM(base_depth), &cidx, VM(err), &r_idx, &r_pc, &r_sp_rel); \
    VM(cur_idx) = cidx; \
    if (lj != EXEC_OK) FAST_GOTO_FAIL(lj); \
    VM(cur_idx) = r_idx; \
    VM(f) = &VM(ev)->fast_frames[VM(base_depth) + (uint32_t)VM(cur_idx)]; \
    VM(func) = &VM(eng)->funcs[VM(f)->defined_index]; \
    code = VM(func)->fast_code; \
    locals = VM(ev)->fast_slots + VM(f)->locals_base; \
    VM(frame_stack) = VM(ev)->fast_slots + VM(f)->stack_base; \
    sp = VM(frame_stack) + r_sp_rel; \
    VM(seg_start) = r_pc; \
    FAST_JUMP(r_pc); \
} while (0)

#define FAST_DO_FUNC_RETURN do { \
    if (__builtin_expect(VM(ev)->jump_snapshot_count != 0, 0)) \
        invalidate_jump_frame(VM(eng), VM(base_depth) + (uint32_t)VM(cur_idx), VM(f)->frame_generation); \
    { \
        const exec_func_type *rsig = &VM(eng)->types[VM(func)->type_index]; \
        int rcount = rsig->result_count; \
        if (VM(cur_idx) == 0) { \
            const uint64_t *rvals = sp - rcount; \
            if (VM(results_raw_out) && rcount > 0) { \
                for (int i = 0; i < rcount; i++) VM(results_raw_out)[i] = rvals[i]; \
            } else if (VM(results_val) && rcount > 0) { \
                for (int i = 0; i < rcount; i++) \
                    VM(results_val)[i] = exec_fast_to_value(rsig->results[i], rvals[i]); \
            } \
            if (VM(result_count)) *VM(result_count) = rcount; \
            VM(ev)->fast_slot_top = VM(entry_slot_top); \
            return EXEC_OK; \
        } \
        const uint64_t *rvals = sp - rcount; \
        VM(cur_idx)--; \
        exec_fast_frame *caller = &VM(ev)->fast_frames[VM(base_depth) + (uint32_t)VM(cur_idx)]; \
        uint64_t *caller_frame_stack = VM(ev)->fast_slots + caller->stack_base; \
        uint64_t *caller_dst = caller_frame_stack + caller->caller_post_sp_rel; \
        for (int i = 0; i < rcount; i++) caller_dst[i] = rvals[i]; \
        VM(f) = caller; \
        VM(func) = &VM(eng)->funcs[VM(f)->defined_index]; \
        code = VM(func)->fast_code; \
        locals = VM(ev)->fast_slots + VM(f)->locals_base; \
        VM(frame_stack) = caller_frame_stack; \
        sp = caller_dst + rcount; \
        uint32_t next_pc = VM(f)->pc + 1u; \
        VM(seg_start) = next_pc; \
        FAST_JUMP(next_pc); \
    } \
} while (0)

#if FAST_USE_WASM_TAIL_CALL
typedef struct exec_fast_tc_state {
    waste_exec_engine *vm_eng;
    exec_evaluator_state *vm_ev;
    exec_execution_control *vm_control;
    exec_fast_frame *vm_f;
    exec_func *vm_func;
    uint64_t *vm_frame_stack;
    exec_fast_mem_tlb_entry *vm_tlb;
    exec_error *vm_err;
    wasm_value *vm_results_val;
    int *vm_result_count;
    uint64_t *vm_results_raw_out;
    uint32_t vm_base_depth;
    uint32_t vm_entry_slot_top;
    int vm_cur_idx;
    uint32_t vm_seg_start;
    exec_func *vm_tail_callee;
    uint32_t vm_tail_cdef;
    uint32_t vm_tail_target_idx;
    uint32_t vm_tail_pcount;
    const uint64_t *vm_tail_args_ptr;
} exec_fast_tc_state;

#define TC_SIG exec_fast_tc_state *vm, const exec_fast_op *pc_ptr, uint64_t *sp, uint64_t *locals, const exec_fast_op *code, exec_memory *mem0
#define TC_ARGS vm, pc_ptr, sp, locals, code, mem0
typedef exec_status (*exec_fast_tc_fn)(TC_SIG);
static const exec_fast_tc_fn exec_fast_tc_tbl[256];

static exec_status exec_fast_tc_fail(exec_fast_tc_state *vm, exec_status st) {
    vm->vm_ev->fast_slot_top = vm->vm_entry_slot_top;
    return st;
}
static exec_status exec_fast_tc_tail_enter(TC_SIG);
static exec_status exec_fast_tc_sync_yield(TC_SIG);
static exec_status exec_fast_tc_call_longjmp(TC_SIG);
static exec_status exec_fast_tc_func_return(TC_SIG);

#define VM(x) (vm->vm_##x)
#define FAST_NEXT() do { pc_ptr++; __attribute__((musttail)) return exec_fast_tc_tbl[pc_ptr->opcode](TC_ARGS); } while (0)
#define FAST_NEXT_N(n) do { pc_ptr += (n); __attribute__((musttail)) return exec_fast_tc_tbl[pc_ptr->opcode](TC_ARGS); } while (0)
#define FAST_JUMP(target_pc) do { pc_ptr = code + (target_pc); __attribute__((musttail)) return exec_fast_tc_tbl[pc_ptr->opcode](TC_ARGS); } while (0)
#define FAST_GOTO_FAIL(st_expr) return exec_fast_tc_fail(vm, (st_expr))
#define FAST_GOTO_RETURN() __attribute__((musttail)) return exec_fast_tc_func_return(TC_ARGS)
#define FAST_GOTO_TAIL_ENTER() __attribute__((musttail)) return exec_fast_tc_tail_enter(TC_ARGS)
#define FAST_GOTO_YIELD() return exec_fast_tc_sync_yield(TC_ARGS)
#define FAST_GOTO_LONGJMP() __attribute__((musttail)) return exec_fast_tc_call_longjmp(TC_ARGS)
#define FAST_C(v)
#define FAST_H(name, cases) static exec_status exec_fast_tc_##name(TC_SIG) { (void)vm; (void)pc_ptr; (void)sp; (void)locals; (void)code; (void)mem0;
#define FAST_H_UNSUPPORTED static exec_status exec_fast_tc_unsupported(TC_SIG) { (void)vm; (void)sp; (void)locals; (void)mem0;
#define FAST_H_END }

#include "exec_fast_ops.inc"

static exec_status exec_fast_tc_tail_enter(TC_SIG) { FAST_DO_TAIL_ENTER; }
static exec_status exec_fast_tc_sync_yield(TC_SIG) { (void)locals; (void)code; (void)mem0; FAST_DO_SYNC_YIELD; }
static exec_status exec_fast_tc_call_longjmp(TC_SIG) { (void)pc_ptr; FAST_DO_CALL_LONGJMP; }
static exec_status exec_fast_tc_func_return(TC_SIG) { (void)pc_ptr; FAST_DO_FUNC_RETURN; }

#define TC_ENTRY(lbl) exec_fast_tc_##lbl
static const exec_fast_tc_fn exec_fast_tc_tbl[256] = {
    FAST_DISPATCH_ENTRIES(TC_ENTRY)
};
#undef TC_ENTRY

#undef FAST_H_END
#undef FAST_H_UNSUPPORTED
#undef FAST_H
#undef FAST_C
#undef FAST_GOTO_LONGJMP
#undef FAST_GOTO_YIELD
#undef FAST_GOTO_TAIL_ENTER
#undef FAST_GOTO_RETURN
#undef FAST_GOTO_FAIL
#undef FAST_JUMP
#undef FAST_NEXT_N
#undef FAST_NEXT
#undef VM
#undef TC_ARGS
#undef TC_SIG
#endif /* FAST_USE_WASM_TAIL_CALL */

#if FAST_USE_THREADED
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wpedantic"
#endif

static exec_status exec_fast_invoke_core(waste_exec_engine *eng,
                                         uint32_t func_idx,
                                         const wasm_value *args, int arg_count,
                                         wasm_value *results_val,
                                         int *result_count,
                                         const uint64_t *raw_args_in,
                                         uint64_t *results_raw_out,
                                         exec_error *err, uint32_t base_depth,
                                         int resuming) {
    exec_evaluator_state *ev = &eng->evaluator;
    uint32_t entry_slot_top = ev->fast_slot_top;
    uint32_t defined_index = func_idx - eng->import_func_count;
    exec_func *func = &eng->funcs[defined_index];
    const exec_func_type *sig = &eng->types[func->type_index];

    if (__builtin_expect(ev->fast_frame_capacity <= base_depth, 0)) {
        if (!exec_fast_grow_frames(ev, base_depth + 1u))
            return exec_fail(err, EXEC_ERROR_RESOURCE, "fast frame stack alloc failed");
    }

    exec_fast_frame *f = &ev->fast_frames[base_depth];
    uint32_t pc = 0;
    uint32_t sp_rel = 0;

    if (__builtin_expect(resuming, 0)) {
        exec_status lst = exec_fast_load_yielded(
            eng, base_depth, func, f, entry_slot_top, &sp_rel, err);
        if (lst != EXEC_OK) return lst;
        pc = f->pc;
    } else {
        if (__builtin_expect(arg_count != sig->param_count, 0))
            return exec_fail(err, EXEC_ERROR_TRAP, "argument count mismatch");
        if (__builtin_expect(ev->jump_snapshot_count != 0, 0))
            invalidate_jump_depth(eng, base_depth);
        uint32_t local_total = (uint32_t)arg_count + func->local_count;
        uint32_t need_slots = entry_slot_top + local_total + func->max_stack + 4u;
        if (__builtin_expect(ev->fast_slot_capacity < need_slots, 0)) {
            exec_status gs = exec_fast_grow_call_buffers(
                ev, base_depth, need_slots, err);
            if (gs != EXEC_OK) return gs;
        }
        f = &ev->fast_frames[base_depth];
        uint64_t *dst_locs = ev->fast_slots + entry_slot_top;
        if (raw_args_in) {
            for (int i = 0; i < arg_count; i++) dst_locs[i] = raw_args_in[i];
        } else {
            for (int i = 0; i < arg_count; i++) dst_locs[i] = exec_value_to_fast(&args[i]);
        }
        exec_fast_zero_locals(dst_locs + arg_count, func->local_count);
        pc = func->fast_entry_pc;
        f->func_idx = func_idx;
        f->defined_index = defined_index;
        f->pc = 0;
        f->seg_start = 0;
        f->locals_base = entry_slot_top;
        f->stack_base = entry_slot_top + local_total;
        f->caller_post_sp_rel = 0;
        f->local_total = (uint16_t)local_total;
        f->control_top = 0;
        f->frame_generation = ++ev->frame_generations[base_depth];
    }

    int cur_idx = 0;
    uint32_t seg_start = f->seg_start;
    uint64_t *locals = ev->fast_slots + f->locals_base;
    uint64_t *frame_stack = ev->fast_slots + f->stack_base;
    uint64_t *sp = frame_stack + sp_rel;
    const exec_fast_op *code = func->fast_code;
    const exec_fast_op *pc_ptr = code + (pc < func->fast_code_size ? pc : func->fast_code_size);
    exec_memory * const mem0 = eng->memory_count ? eng->memories[0] : NULL;
    if (__builtin_expect(!ev->fast_mem_tlb, 0)) {
        ev->fast_mem_tlb = calloc(EXEC_FAST_MEM_TLB_SIZE, sizeof(*ev->fast_mem_tlb));
        if (!ev->fast_mem_tlb) {
            ev->fast_slot_top = entry_slot_top;
            return exec_fail(err, EXEC_ERROR_RESOURCE, "fast mem tlb alloc failed");
        }
    }
    exec_fast_mem_tlb_entry * const tlb = ev->fast_mem_tlb;
    if (__builtin_expect(ev->fast_mem_tlb_memory != mem0, 0)) {
        memset(tlb, 0, EXEC_FAST_MEM_TLB_SIZE * sizeof(*tlb));
        ev->fast_mem_tlb_memory = mem0;
    }
    exec_execution_control *control = eng->execution_control;

    if (__builtin_expect(control &&
        (control->stopped || ((control->poll || control->signal_poll) && !control->remaining)), 0)) {
        uint32_t sp_rel_cur = (uint32_t)(sp - frame_stack);
        uint32_t npc = pc;
        int lj = 0;
        int cidx = cur_idx;
        f->pc = npc;
        exec_status sf = exec_fast_handle_safepoint(
            eng, base_depth, &cidx, &npc, &sp_rel_cur, err, &lj);
        cur_idx = cidx;
        if (sf != EXEC_OK) {
            ev->fast_slot_top = entry_slot_top;
            return sf;
        }
        control = eng->execution_control;
        f = &ev->fast_frames[base_depth + (uint32_t)cur_idx];
        func = &eng->funcs[f->defined_index];
        code = func->fast_code;
        locals = ev->fast_slots + f->locals_base;
        frame_stack = ev->fast_slots + f->stack_base;
        sp = frame_stack + sp_rel_cur;
        if (lj) {
            seg_start = npc;
            pc_ptr = code + npc;
        }
    }

    exec_func *tail_callee = NULL;
    uint32_t tail_cdef = 0;
    uint32_t tail_target_idx = 0;
    uint32_t tail_pcount = 0;
    const uint64_t *tail_args_ptr = NULL;

#if FAST_USE_WASM_TAIL_CALL
    exec_fast_tc_state vm = {
        .vm_eng = eng,
        .vm_ev = ev,
        .vm_control = control,
        .vm_f = f,
        .vm_func = func,
        .vm_frame_stack = frame_stack,
        .vm_tlb = tlb,
        .vm_err = err,
        .vm_results_val = results_val,
        .vm_result_count = result_count,
        .vm_results_raw_out = results_raw_out,
        .vm_base_depth = base_depth,
        .vm_entry_slot_top = entry_slot_top,
        .vm_cur_idx = cur_idx,
        .vm_seg_start = seg_start,
        .vm_tail_callee = tail_callee,
        .vm_tail_cdef = tail_cdef,
        .vm_tail_target_idx = tail_target_idx,
        .vm_tail_pcount = tail_pcount,
        .vm_tail_args_ptr = tail_args_ptr,
    };
    return exec_fast_tc_tbl[pc_ptr->opcode](&vm, pc_ptr, sp, locals, code, mem0);
}
#else
    exec_status fail_status = EXEC_ERROR_TRAP;
    (void)tail_callee;
    (void)tail_cdef;
    (void)tail_target_idx;
    (void)tail_pcount;
    (void)tail_args_ptr;

#define VM_eng eng
#define VM_ev ev
#define VM_control control
#define VM_f f
#define VM_func func
#define VM_frame_stack frame_stack
#define VM_tlb tlb
#define VM_err err
#define VM_results_val results_val
#define VM_result_count result_count
#define VM_results_raw_out results_raw_out
#define VM_base_depth base_depth
#define VM_entry_slot_top entry_slot_top
#define VM_cur_idx cur_idx
#define VM_seg_start seg_start
#define VM_tail_callee tail_callee
#define VM_tail_cdef tail_cdef
#define VM_tail_target_idx tail_target_idx
#define VM_tail_pcount tail_pcount
#define VM_tail_args_ptr tail_args_ptr
#define VM(x) VM_##x

#define FAST_GOTO_FAIL(st_expr) do { fail_status = (st_expr); goto fast_fail; } while (0)
#define FAST_GOTO_RETURN() goto fast_func_return
#define FAST_GOTO_TAIL_ENTER() goto fast_tail_enter
#define FAST_GOTO_YIELD() goto fast_sync_yield
#define FAST_GOTO_LONGJMP() goto fast_call_longjmp

#if FAST_USE_THREADED
#define DT_ENTRY(lbl) &&op_##lbl
    static const void * const dispatch_tbl[256] = {
        FAST_DISPATCH_ENTRIES(DT_ENTRY)
    };
#undef DT_ENTRY
    const void * const * const dtbl = dispatch_tbl;
    #define FAST_DISPATCH_START() goto *dtbl[pc_ptr->opcode];
    #define FAST_DISPATCH_END()
    #define FAST_C(v)
    #define FAST_H(lbl, cases) op_##lbl:
    #define FAST_H_UNSUPPORTED op_unsupported:
    #define FAST_H_END
    #define FAST_NEXT() do { pc_ptr++; goto *dtbl[pc_ptr->opcode]; } while (0)
    #define FAST_NEXT_N(n) do { pc_ptr += (n); goto *dtbl[pc_ptr->opcode]; } while (0)
    #define FAST_JUMP(target_pc) do { pc_ptr = code + (target_pc); goto *dtbl[pc_ptr->opcode]; } while (0)
#else
    #define FAST_DISPATCH_START() fast_dispatch_top: switch (pc_ptr->opcode) {
    #define FAST_DISPATCH_END() }
    #define FAST_C(v) case v:
    #define FAST_H(lbl, cases) cases
    #define FAST_H_UNSUPPORTED default:
    #define FAST_H_END
    #define FAST_NEXT() do { pc_ptr++; goto fast_dispatch_top; } while (0)
    #define FAST_NEXT_N(n) do { pc_ptr += (n); goto fast_dispatch_top; } while (0)
    #define FAST_JUMP(target_pc) do { pc_ptr = code + (target_pc); goto fast_dispatch_top; } while (0)
#endif

    FAST_DISPATCH_START()
#include "exec_fast_ops.inc"
    FAST_DISPATCH_END()

fast_tail_enter:
    FAST_DO_TAIL_ENTER;

fast_sync_yield:
    FAST_DO_SYNC_YIELD;

fast_call_longjmp:
    FAST_DO_CALL_LONGJMP;

fast_func_return:
    FAST_DO_FUNC_RETURN;

fast_fail:
    ev->fast_slot_top = entry_slot_top;
    return fail_status;

#undef FAST_JUMP
#undef FAST_NEXT_N
#undef FAST_NEXT
#undef FAST_H_END
#undef FAST_H_UNSUPPORTED
#undef FAST_H
#undef FAST_C
#undef FAST_DISPATCH_END
#undef FAST_DISPATCH_START
#undef FAST_GOTO_LONGJMP
#undef FAST_GOTO_YIELD
#undef FAST_GOTO_TAIL_ENTER
#undef FAST_GOTO_RETURN
#undef FAST_GOTO_FAIL
#undef VM
#undef VM_tail_args_ptr
#undef VM_tail_pcount
#undef VM_tail_target_idx
#undef VM_tail_cdef
#undef VM_tail_callee
#undef VM_seg_start
#undef VM_cur_idx
#undef VM_entry_slot_top
#undef VM_base_depth
#undef VM_results_raw_out
#undef VM_result_count
#undef VM_results_val
#undef VM_err
#undef VM_tlb
#undef VM_frame_stack
#undef VM_func
#undef VM_f
#undef VM_control
#undef VM_ev
#undef VM_eng
}
#endif

#undef FAST_SAFEPOINT
#undef FAST_FLUSH_SEG
#undef FAST_CUR_PC
#undef FAST_DO_FUNC_RETURN
#undef FAST_DO_CALL_LONGJMP
#undef FAST_DO_SYNC_YIELD
#undef FAST_DO_TAIL_ENTER
#undef FAST_DO_TAKE_BRANCH
#undef FAST_DISPATCH_ENTRIES

#if FAST_USE_THREADED
#pragma GCC diagnostic pop
#endif

static exec_status exec_fast_invoke(waste_exec_engine *eng,
                                    uint32_t func_idx,
                                    const wasm_value *args, int arg_count,
                                    wasm_value *results, int *result_count,
                                    exec_error *err, uint32_t base_depth,
                                    int resuming) {
    return exec_fast_invoke_core(
        eng, func_idx, args, arg_count, results, result_count,
        NULL, NULL, err, base_depth, resuming);
}

static exec_status exec_invoke_frame(waste_exec_engine *eng,
                                     uint32_t func_idx,
                                     const wasm_value *args, int arg_count,
                                     wasm_value *results, int *result_count,
                                     exec_error *err, uint32_t depth) {
    waste_exec_context context;
    /* Tail-call arguments use the engine's shared buffer to reduce C stack
     * usage.  Safe because args are consumed before any nested reuse. */
    wasm_value *tail_args = eng->evaluator.tail_args_buffer;
    int tail_arg_count;
    uint32_t saved_pc = 0;

tail_entry:
    if (!eng || func_idx >= eng->import_func_count + eng->func_count)
        return exec_fail(err, EXEC_ERROR_NOT_FOUND, "function index out of range");
    if (depth >= EXEC_MAX_CALL_DEPTH)
        return exec_fail(err, EXEC_ERROR_TRAP, "call stack exhausted");
    exec_yield_frame *yielded = &eng->evaluator.yield_frames[depth];
    if (yielded->valid && yielded->func_idx < eng->import_func_count &&
        eng->function_imports[yielded->func_idx].control == EXEC_HOST_CONTROL_YIELD) {
        /* A tail-called yielding import has replaced the defined activation.
         * Resume that import, including when its caller originally took
         * arguments. This control role has a strict zero-argument signature. */
        if (eng->evaluator.host_call_tokens[depth]) {
            func_idx = yielded->func_idx;
            args = NULL;
            arg_count = 0;
        }
        yielded->valid = 0;
    }
    if (arg_count < 0 || arg_count > EXEC_MAX_CALL_ARGS)
        return exec_fail(err, EXEC_ERROR_UNSUPPORTED, "call argument limit exceeded");

    if (func_idx < eng->import_func_count) {
        exec_host_control role = eng->function_imports[func_idx].control;
        if (exec_mutation_active(eng->execution_control) &&
            role != EXEC_HOST_CONTROL_GUEST_CALL && role != EXEC_HOST_CONTROL_MUTATION_SAFE) {
            return exec_fail(err, EXEC_ERROR_TRAP, "host operation during libc mutation");
        }
        exec_func_type *type=&eng->types[eng->function_imports[func_idx].type_index];
        if (arg_count != type->param_count) return exec_fail(err, EXEC_ERROR_TRAP, "import argument count mismatch");
        if (role == EXEC_HOST_CONTROL_YIELD &&
            (type->param_count || type->result_count != 1 || type->results[0] != WASM_VALTYPE_I32))
            return exec_fail(err, EXEC_ERROR_TRAP, "unsupported yielding import signature");
        if (eng->function_imports[func_idx].control == EXEC_HOST_CONTROL_EXIT) {
            if (arg_count < 1 || args[0].type != WASM_VALTYPE_I32)
                return exec_fail(err, EXEC_ERROR_TRAP,
                                 "exit argument missing");
            if (err) {
                memset(err, 0, sizeof(*err));
                err->status = EXEC_ERROR_EXIT;
                err->exit_code = args[0].i32;
            }
            return EXEC_ERROR_EXIT;
        }
        if (eng->function_imports[func_idx].control ==
            EXEC_HOST_CONTROL_SIGLONGJMP) {
            if (arg_count < 2 || args[0].type != WASM_VALTYPE_I32 ||
                args[1].type != WASM_VALTYPE_I32)
                return exec_fail(err, EXEC_ERROR_TRAP,
                                 "siglongjmp arguments missing");
            uint8_t token_bytes[4];
            if (!eng->memory || exec_memory_read(eng->memory, (uint32_t)args[0].i32,
                    token_bytes, sizeof(token_bytes), err) != EXEC_OK)
                return exec_fail(err, EXEC_ERROR_TRAP, "invalid longjmp buffer");
            uint32_t token = 0;
            for (unsigned i = 0; i < sizeof(token_bytes); i++)
                token |= (uint32_t)token_bytes[i] << (8u * i);
            int active = 0;
            for (uint32_t i = 0; i < eng->evaluator.jump_snapshot_count; i++) {
                if (eng->evaluator.jump_snapshots[i].valid &&
                    eng->evaluator.jump_snapshots[i].token == token) {
                    active = 1;
                    break;
                }
            }
            if (!active)
                return exec_fail(err, EXEC_ERROR_TRAP,
                                 "longjmp target not active");
            if (err) {
                memset(err, 0, sizeof(*err));
                err->status = EXEC_ERROR_LONGJMP;
                err->jump_owner = eng;
                err->jump_environment = token;
                err->jump_value = args[1].i32 ? args[1].i32 : 1;
            }
            return EXEC_ERROR_LONGJMP;
        }
        int count=0;
        if (role == EXEC_HOST_CONTROL_STATEFUL_CALL && !eng->evaluator.host_call_tokens[depth]) {
            if (eng->evaluator.next_host_call_token == UINT64_MAX)
                return exec_fail(err, EXEC_ERROR_RESOURCE, "host call activation space exhausted");
            eng->evaluator.host_call_tokens[depth] = ++eng->evaluator.next_host_call_token;
        }
        exec_status status=eng->function_imports[func_idx].function(eng->function_imports[func_idx].host_data,args,arg_count,results,&count,err,eng);
        if (status == EXEC_OK && count != type->result_count)
            status = exec_fail(err, EXEC_ERROR_TRAP, "import result count mismatch");
        if (status == EXEC_OK && role == EXEC_HOST_CONTROL_YIELD && !results[0].i32 &&
            !eng->evaluator.host_call_tokens[depth]) {
            if (eng->evaluator.next_host_call_token == UINT64_MAX)
                return exec_fail(err, EXEC_ERROR_RESOURCE, "host call activation space exhausted");
            /* The existing per-activation token survives evaluator exchange,
             * continuation capture and fork. Resume retries this import once;
             * its token then completes the call instead of yielding again. */
            eng->evaluator.host_call_tokens[depth] = ++eng->evaluator.next_host_call_token;
            *yielded = (exec_yield_frame){.valid = 1, .func_idx = func_idx};
            if (err) {
                err->status = EXEC_YIELD;
                err->yield_reason = EXEC_YIELD_PUMP;
            }
            return EXEC_YIELD;
        }
        /* Rebuild the saved call chain before delivering a caught signal.
         * A cooperative handoff must nevertheless check signals before the
         * caller's next opcode, even when its normal instruction budget has
         * not expired. Synchronous callbacks cannot admit this handoff. */
        if (status == EXEC_OK && role == EXEC_HOST_CONTROL_YIELD &&
            eng->evaluator.host_call_tokens[depth] && eng->execution_control)
            eng->execution_control->remaining = 0;
        if (status != EXEC_YIELD) eng->evaluator.host_call_tokens[depth] = 0;
        if (status != EXEC_OK) return status;
        if (result_count) *result_count=count;
        return EXEC_OK;
    }

    int resuming = eng->evaluator.yield_frames[depth].valid;
    uint32_t start_pc = 0;
    int control_top = 0;

    if (resuming) {
        func_idx = eng->evaluator.yield_frames[depth].func_idx;
        control_top = eng->evaluator.yield_frames[depth].control_top;
        start_pc = eng->evaluator.yield_frames[depth].pc;
    }

    uint32_t defined_index = func_idx - eng->import_func_count;
    if (defined_index >= eng->func_count ||
        eng->funcs[defined_index].encoded_body) {
        exec_status materialized = exec_materialize_function(eng, defined_index, err);
        if (materialized != EXEC_OK) return materialized;
    }

    exec_func      *func = &eng->funcs[defined_index];
    exec_func_type *type = &eng->types[func->type_index];
    if (!func->validated)
        return exec_fail(err, EXEC_ERROR_TRAP,
                         "attempted to execute an unvalidated function");

    exec_execution_control *entry_ctrl = eng->execution_control;
    if (func->fast_eligible &&
        !(entry_ctrl && entry_ctrl->resources && entry_ctrl->resources->instruction_limit))
        return exec_fast_invoke(eng, func_idx, args, arg_count, results,
                                result_count, err, depth, resuming);

    if (resuming) eng->evaluator.yield_frames[depth].valid = 0;

    if (!eng->evaluator.operand_frames[depth]) {
        eng->evaluator.operand_frames[depth] =
            (exec_stack *)calloc(1, sizeof(*eng->evaluator.operand_frames[depth]));
    }
    if (!eng->evaluator.control_frames[depth]) {
        eng->evaluator.control_frames[depth] = (exec_control *)calloc(
            EXEC_MAX_CONTROL, sizeof(*eng->evaluator.control_frames[depth]));
    }
    if (!eng->evaluator.operand_frames[depth] || !eng->evaluator.control_frames[depth])
        return exec_fail(err, EXEC_ERROR_RESOURCE, "runtime frame allocation failed");
    exec_stack *runtime_stack = eng->evaluator.operand_frames[depth];
    exec_control *controls = eng->evaluator.control_frames[depth];
    context.engine = eng;
    context.operand_stack = runtime_stack;
    context.controls = controls;
    context.depth = depth;

    if (!resuming && eng->evaluator.jump_snapshot_count) {
        /* Reusing an interpreter depth means the previous C/Wasm activation is
         * gone.  This also runs for return_call, where the current activation is
         * deliberately replaced. */
        invalidate_jump_depth(eng, depth);
    }
    uint64_t frame_generation = resuming ? eng->evaluator.frame_generations[depth]
                                         : ++eng->evaluator.frame_generations[depth];

    if (!resuming) {
        /* Validate arg count */
        if (arg_count != type->param_count)
            return exec_fail(err, EXEC_ERROR_TRAP, "argument count mismatch");

        /* Locals are engine-owned per invocation depth.  Their storage therefore
         * scales with the module declaration without consuming the browser/C
         * control stack (the guard-page conformance case has 1,056 i64 locals). */
        uint32_t local_count = (uint32_t)arg_count + func->local_count;
        if (local_count > EXEC_MAX_LOCALS)
            return exec_fail(err, EXEC_ERROR_TRAP, "too many runtime locals");
        uint32_t storage_count = local_count ? local_count : 1;
        if (eng->evaluator.local_frame_capacities[depth] < storage_count) {
            wasm_value *next = (wasm_value *)realloc(
                eng->evaluator.local_frames[depth],
                (size_t)storage_count * sizeof(*next));
            if (!next)
                return exec_fail(err, EXEC_ERROR_RESOURCE,
                                 "runtime locals allocation failed");
            eng->evaluator.local_frames[depth] = next;
            eng->evaluator.local_frame_capacities[depth] = storage_count;
        }
        wasm_value *frame_locals = eng->evaluator.local_frames[depth];
        for (int i = 0; i < arg_count; i++)
            exec_copy_value_fast(&frame_locals[i], &args[i]);
        if (func->local_count) {
            for (uint32_t i = 0; i < func->local_count; i++) {
                wasm_value *loc = &frame_locals[arg_count + i];
                wasm_valtype lt = func->locals[i];
                loc->type = lt;
                if (lt <= WASM_VALTYPE_F64) {
                    loc->i64 = 0;
                } else {
                    memset(&loc->v128, 0, sizeof(loc->v128));
                    memset(loc->nan_mode, 0, sizeof(loc->nan_mode));
                }
            }
        }

        runtime_stack->top = 0;
    }

    uint32_t local_count = (uint32_t)type->param_count + func->local_count;
    wasm_value *locals = eng->evaluator.local_frames[depth];
    context.function = func;
    context.type = type;
    context.locals = locals;
    context.local_count = local_count;
    context.function_index = func_idx;
    context.frame_generation = frame_generation;
    context.control_top = &control_top;
    context.error = err;
    context.results = results;
    context.result_count = result_count;
    context.tail_args = tail_args;
    context.tail_arg_count = &tail_arg_count;
    /* Keep loop `pc` in a register; write `saved_pc` only before helpers that
     * inspect or modify `*context.pc` (branches, traps, yields, calls, catch). */
    context.pc = &saved_pc;

    exec_execution_control *control = eng->execution_control;
    waste_resource_budget *resources = control ? control->resources : NULL;
    int has_insn_limit = resources && resources->instruction_limit != 0;
    const exec_instr * const code = func->code;
    const uint32_t code_size = func->code_size;
    exec_memory * const mem0 = eng->memory_count ? eng->memories[0] : NULL;

    if (!has_insn_limit && control &&
        (control->stopped || ((control->poll || control->signal_poll) && !control->remaining))) {
        uint32_t resumed_pc = start_pc;
        int sp = exec_loop_safepoint(&context, eng, control, start_pc, &resumed_pc, err);
        if (sp == WASM_DISPATCH_TAIL_CALL) start_pc = resumed_pc + 1u;
        else if (sp != EXEC_OK) return (exec_status)sp;
        control = eng->execution_control;
        resources = control ? control->resources : NULL;
        has_insn_limit = resources && resources->instruction_limit != 0;
    }

    uint32_t seg_start = start_pc;

#define EXEC_FLUSH_SEGMENT(cur_pc) do { \
    if (__builtin_expect(!has_insn_limit, 1)) { \
        uint32_t _cur = (cur_pc); \
        uint32_t _ops = _cur >= seg_start ? _cur - seg_start + 1u : 0u; \
        if (resources && resources->instructions <= UINT64_MAX - _ops) \
            resources->instructions += _ops; \
        if (control && (control->poll || control->signal_poll)) { \
            if (_ops >= control->remaining + 1u) control->remaining = 0; \
            else control->remaining -= _ops; \
        } \
    } \
    seg_start = (cur_pc) + 1u; \
} while (0)

#define EXEC_RUN_SAFEPOINT(next_pc_val) do { \
    if (__builtin_expect(control && (control->stopped || \
        ((control->poll || control->signal_poll) && !control->remaining)), 0)) { \
        uint32_t _resume_pc = (next_pc_val); \
        int _sp = exec_loop_safepoint(&context, eng, control, (next_pc_val), &_resume_pc, err); \
        if (_sp == WASM_DISPATCH_TAIL_CALL) { \
            pc = _resume_pc; \
            seg_start = pc + 1u; \
            control = eng->execution_control; \
            resources = control ? control->resources : NULL; \
            has_insn_limit = resources && resources->instruction_limit != 0; \
            continue; \
        } \
        if (_sp != EXEC_OK) return (exec_status)_sp; \
        control = eng->execution_control; \
        resources = control ? control->resources : NULL; \
        has_insn_limit = resources && resources->instruction_limit != 0; \
    } \
} while (0)

    for (uint32_t pc = start_pc; pc < code_size; pc++) {
        if (__builtin_expect(has_insn_limit, 0)) {
            int longjmp_restored = 0;
            saved_pc = pc;
            exec_status stop = exec_check_insn_limit(
                &context, eng, control, pc, &longjmp_restored, err);
            if (longjmp_restored) {
                pc = saved_pc;
                seg_start = pc + 1u;
                continue;
            }
            if (stop != EXEC_OK) return stop;
            control = eng->execution_control;
            resources = control ? control->resources : NULL;
            has_insn_limit = resources && resources->instruction_limit != 0;
            seg_start = pc + 1u;
        }
        const exec_instr *instr = &code[pc];
        int action = EXEC_OK;
        switch (instr->opcode) {
        case 0x01: /* nop */
            continue;
        case 0x02: /* block */
            if (control_top >= EXEC_MAX_CONTROL) {
                EXEC_FLUSH_SEGMENT(pc);
                return exec_fail(err, EXEC_ERROR_TRAP, "control stack overflow");
            }
            if (instr->block_param_count > runtime_stack->top) {
                EXEC_FLUSH_SEGMENT(pc);
                return exec_fail(err, EXEC_ERROR_TRAP, "block parameters missing");
            }
            controls[control_top++] = (exec_control){
                .start_pc = pc + 1u,
                .end_pc = instr->resolved_target,
                .stack_height = (uint16_t)(runtime_stack->top - instr->block_param_count),
                .branch_arity = (uint16_t)instr->block_result_count,
                .kind = 0x02u,
                .end_arity = instr->block_result_count
            };
            continue;
        case 0x03: /* loop */
            saved_pc = pc;
            action = exec_enter_block(&context, instr);
            if (action == EXEC_OK) continue;
            break;
        case 0x04: /* if */
            EXEC_FLUSH_SEGMENT(pc);
            saved_pc = pc;
            action = exec_enter_block(&context, instr);
            if (action == EXEC_OK) {
                pc = saved_pc;
                seg_start = pc + 1u;
                continue;
            }
            break;
        case 0x05: /* else */
            EXEC_FLUSH_SEGMENT(pc);
            pc = instr->u32_imm - 1;
            seg_start = pc + 1u;
            continue;
        case 0x0b: /* end */
            if (control_top > 0) {
                exec_control target = controls[control_top - 1];
                if (target.end_arity == 0 && runtime_stack->top >= target.stack_height) {
                    control_top--;
                    runtime_stack->top = target.stack_height;
                    continue;
                }
            } else {
                EXEC_FLUSH_SEGMENT(pc);
                goto func_return;
            }
            saved_pc = pc;
            action = exec_end_block(&context);
            if (action == EXEC_OK) continue;
            break;
        case 0x0c: /* br */
            EXEC_FLUSH_SEGMENT(pc);
            saved_pc = pc;
            action = exec_branch_to(&context, instr->resolved_target);
            if (action == EXEC_OK) {
                uint32_t branch_pc = pc;
                pc = saved_pc;
                seg_start = pc + 1u;
                if (pc < branch_pc) EXEC_RUN_SAFEPOINT(pc + 1u);
                continue;
            }
            break;
        case 0x0d: { /* br_if */
            if (runtime_stack->top <= 0)
                return exec_fail(err, EXEC_ERROR_TRAP, "br_if condition missing");
            int32_t cond = runtime_stack->vals[--runtime_stack->top].i32;
            if (!cond) continue;
            EXEC_FLUSH_SEGMENT(pc);
            saved_pc = pc;
            action = exec_branch_to(&context, instr->resolved_target);
            if (action == EXEC_OK) {
                uint32_t branch_pc = pc;
                pc = saved_pc;
                seg_start = pc + 1u;
                if (pc < branch_pc) EXEC_RUN_SAFEPOINT(pc + 1u);
                continue;
            }
            break;
        }
        case 0x0e: { /* br_table */
            if (runtime_stack->top <= 0)
                return exec_fail(err, EXEC_ERROR_TRAP, "br_table index missing");
            uint32_t selected = (uint32_t)runtime_stack->vals[--runtime_stack->top].i32;
            if (selected > instr->u32_imm) selected = instr->u32_imm;
            uint32_t *depths; memcpy(&depths, instr->v128_imm.bytes, sizeof(depths));
            EXEC_FLUSH_SEGMENT(pc);
            saved_pc = pc;
            action = exec_branch_to(&context, depths[selected]);
            if (action == EXEC_OK) {
                uint32_t branch_pc = pc;
                pc = saved_pc;
                seg_start = pc + 1u;
                if (pc < branch_pc) EXEC_RUN_SAFEPOINT(pc + 1u);
                continue;
            }
            break;
        }
        case 0x0f: /* return */
            EXEC_FLUSH_SEGMENT(pc);
            goto func_return;
        case 0x10: { /* call */
            exec_func_type *callee_type = &eng->types[instr->resolved_type_index];
            int param_count = callee_type->param_count;
            if (param_count > EXEC_MAX_CALL_ARGS)
                return exec_fail(err, EXEC_ERROR_UNSUPPORTED, "call argument limit exceeded");
            if (runtime_stack->top < param_count)
                return exec_fail(err, EXEC_ERROR_TRAP, "call arguments missing");
            EXEC_FLUSH_SEGMENT(pc);
            int is_import = instr->u32_imm < eng->import_func_count;
            if (is_import &&
                eng->function_imports[instr->u32_imm].control == EXEC_HOST_CONTROL_SIGSETJMP) {
                saved_pc = pc;
                action = execute_op_call(&context, instr);
                break;
            }
            const wasm_value *direct_args = param_count ?
                &runtime_stack->vals[runtime_stack->top - param_count] : NULL;
            runtime_stack->top -= param_count;
            wasm_value *call_results = eng->evaluator.call_results_buffer;
            int call_result_count = 0;
            exec_status st;
            if (is_import && eng->function_imports[instr->u32_imm].linked_engine) {
                const exec_function_import *imp = &eng->function_imports[instr->u32_imm];
                waste_exec_engine *provider =
                    exec_clone_resolve_fast(eng, imp->linked_engine);
                st = exec_invoke_managed(
                    provider, imp->linked_func_idx, direct_args, param_count,
                    call_results, &call_result_count, err);
                if (st != EXEC_OK && st != EXEC_YIELD &&
                    st != EXEC_ERROR_EXIT && err) {
                    char detail[sizeof(err->message)];
                    snprintf(detail, sizeof(detail), "%.110s via %.48s.%.80s",
                             err->message[0] ? err->message : "linked call failed",
                             imp->linked_module ? imp->linked_module : "",
                             imp->linked_name ? imp->linked_name : "");
                    snprintf(err->message, sizeof(err->message), "%s", detail);
                }
            } else {
                st = exec_invoke_managed(
                    eng, instr->u32_imm, direct_args, param_count,
                    call_results, &call_result_count, err);
            }
            if (st == EXEC_YIELD) {
                runtime_stack->top += param_count;
                saved_pc = pc;
                save_yield_frame(&context);
                return EXEC_YIELD;
            }
            if (st == EXEC_OK) {
                if (runtime_stack->top + call_result_count > EXEC_MAX_STACK)
                    return exec_fail(err, EXEC_ERROR_TRAP, "stack overflow");
                for (int i = 0; i < call_result_count; i++)
                    exec_copy_value_fast(&runtime_stack->vals[runtime_stack->top++],
                                         &call_results[i]);
                if (is_import) EXEC_RUN_SAFEPOINT(pc + 1u);
                continue;
            }
            saved_pc = pc;
            action = handle_call_result(&context, st, call_results, call_result_count);
            if (action == EXEC_OK) {
                pc = saved_pc;
                seg_start = pc + 1u;
                continue;
            }
            break;
        }
        case 0x11: { /* call_indirect */
            if (runtime_stack->top <= 0)
                return exec_fail(err, EXEC_ERROR_TRAP, "call_indirect table operand missing");
            exec_table *table = eng->tables[instr->simd_op];
            wasm_value table_operand = runtime_stack->vals[--runtime_stack->top];
            uint64_t element;
            if (!address_value(&table_operand, table->is_64, &element))
                return exec_fail(err, EXEC_ERROR_TRAP, "call_indirect table operand missing");
            if (element >= table->size)
                return exec_fail(err, EXEC_ERROR_TRAP, "undefined element");
            exec_table_element slot = table->elements[(size_t)element];
            if (!slot.owner) {
                EXEC_FLUSH_SEGMENT(pc);
                saved_pc = pc;
                char message[128];
                snprintf(message, sizeof(message),
                         "uninitialized table element %llu in function %u at instruction %u",
                         (unsigned long long)element, context.function_index, pc);
                return exec_fail(err, EXEC_ERROR_TRAP, message);
            }
            waste_exec_engine *teng = exec_clone_resolve_fast(eng, slot.owner);
            uint32_t target = slot.func_idx;
            if (target >= teng->import_func_count + teng->func_count)
                return exec_fail(err, EXEC_ERROR_TRAP, "call_indirect target out of range");
            uint32_t actual_type_index = target < teng->import_func_count ?
                teng->function_imports[target].type_index :
                teng->funcs[target - teng->import_func_count].type_index;
            if (!(teng == eng && actual_type_index == instr->u32_imm) &&
                !func_type_is_subtype(teng, actual_type_index, eng, instr->u32_imm)) {
                EXEC_FLUSH_SEGMENT(pc);
                saved_pc = pc;
                if (err) {
                    err->status = EXEC_ERROR_TRAP;
                    snprintf(err->message, sizeof(err->message),
                             "indirect call type mismatch: function %u pc %u, "
                             "table element %u targets function %u type %u, "
                             "expected type %u",
                             context.function_index, pc, (unsigned)element, target,
                             actual_type_index, instr->u32_imm);
                }
                return EXEC_ERROR_TRAP;
            }
            exec_func_type *expected = &eng->types[instr->u32_imm];
            int param_count = expected->param_count;
            if (param_count > EXEC_MAX_CALL_ARGS)
                return exec_fail(err, EXEC_ERROR_UNSUPPORTED, "call argument limit exceeded");
            if (runtime_stack->top < param_count)
                return exec_fail(err, EXEC_ERROR_TRAP, "call_indirect arguments missing");
            EXEC_FLUSH_SEGMENT(pc);
            const wasm_value *direct_args = param_count ?
                &runtime_stack->vals[runtime_stack->top - param_count] : NULL;
            runtime_stack->top -= param_count;
            wasm_value *call_results = eng->evaluator.call_results_buffer;
            int call_result_count = 0;
            exec_status st = exec_invoke_managed(
                teng, target, direct_args, param_count,
                call_results, &call_result_count, err);
            if (st == EXEC_YIELD) {
                runtime_stack->top += param_count;
                runtime_stack->vals[runtime_stack->top++] = table_operand;
                saved_pc = pc;
                save_yield_frame(&context);
                return EXEC_YIELD;
            }
            if (st == EXEC_OK) {
                if (runtime_stack->top + call_result_count > EXEC_MAX_STACK)
                    return exec_fail(err, EXEC_ERROR_TRAP, "stack overflow");
                for (int i = 0; i < call_result_count; i++)
                    exec_copy_value_fast(&runtime_stack->vals[runtime_stack->top++],
                                         &call_results[i]);
                if (target < teng->import_func_count) EXEC_RUN_SAFEPOINT(pc + 1u);
                continue;
            }
            saved_pc = pc;
            action = handle_call_result(&context, st, call_results, call_result_count);
            if (action == EXEC_OK) {
                pc = saved_pc;
                seg_start = pc + 1u;
                continue;
            }
            break;
        }
        case 0x1a: /* drop */
            if (runtime_stack->top <= 0)
                return exec_fail(err, EXEC_ERROR_TRAP, "drop operand missing");
            runtime_stack->top--;
            continue;
        case 0x1b: { /* select */
            if (runtime_stack->top < 3)
                return exec_fail(err, EXEC_ERROR_TRAP, "select operands missing");
            int32_t cond = runtime_stack->vals[runtime_stack->top - 1].i32;
            if (!cond)
                exec_copy_value_fast(&runtime_stack->vals[runtime_stack->top - 3],
                                     &runtime_stack->vals[runtime_stack->top - 2]);
            runtime_stack->top -= 2;
            continue;
        }
        case 0x20: { /* local.get */
            if (runtime_stack->top >= EXEC_MAX_STACK)
                return exec_fail(err, EXEC_ERROR_TRAP, "stack overflow");
            exec_copy_value_fast(&runtime_stack->vals[runtime_stack->top++],
                                 &locals[instr->u32_imm]);
            continue;
        }
        case 0x21: /* local.set */
            if (runtime_stack->top <= 0)
                return exec_fail(err, EXEC_ERROR_TRAP, "local value missing");
            exec_copy_value_fast(&locals[instr->u32_imm],
                                 &runtime_stack->vals[--runtime_stack->top]);
            continue;
        case 0x22: /* local.tee */
            if (runtime_stack->top <= 0)
                return exec_fail(err, EXEC_ERROR_TRAP, "local value missing");
            exec_copy_value_fast(&locals[instr->u32_imm],
                                 &runtime_stack->vals[runtime_stack->top - 1]);
            continue;
        case 0x23: /* global.get */
            if (runtime_stack->top >= EXEC_MAX_STACK)
                return exec_fail(err, EXEC_ERROR_TRAP, "stack overflow");
            exec_copy_value_fast(&runtime_stack->vals[runtime_stack->top++],
                                 &eng->globals[instr->u32_imm]->value);
            continue;
        case 0x24: { /* global.set */
            if (runtime_stack->top <= 0)
                return exec_fail(err, EXEC_ERROR_TRAP, "global value mismatch");
            exec_global *global = eng->globals[instr->u32_imm];
            const wasm_value *src = &runtime_stack->vals[runtime_stack->top - 1];
            if ((eng->abi_global_kinds[instr->u32_imm] & EXEC_ABI_GLOBAL_STACK) && control) {
                uint32_t sp_val = (uint32_t)src->i32;
                if (control->fast_stack_bounds_valid) {
                    if (sp_val < control->fast_stack_low ||
                        sp_val > control->fast_stack_high || (sp_val & 15u)) {
                        if (control->stack_check) {
                            exec_status status = control->stack_check(
                                control->stack_context, eng, sp_val, err);
                            if (status != EXEC_OK) return status;
                        }
                    }
                } else if (control->stack_check) {
                    exec_status status = control->stack_check(
                        control->stack_context, eng, sp_val, err);
                    if (status != EXEC_OK) return status;
                }
            }
            runtime_stack->top--;
            wasm_valtype gtype = global->value.type;
            exec_copy_value_fast(&global->value, src);
            global->value.type = gtype;
            continue;
        }
        case 0x28: { /* i32.load */
            if (runtime_stack->top <= 0)
                return exec_fail(err, EXEC_ERROR_TRAP, "load address missing");
            exec_memory *memory = instr->memory_index == 0 ?
                mem0 : eng->memories[instr->memory_index];
            wasm_value *slot = &runtime_stack->vals[runtime_stack->top - 1];
            uint64_t base_addr = memory->is_64 ? (uint64_t)slot->i64 :
                                                 (uint64_t)(uint32_t)slot->i32;
            size_t addr = 0;
            exec_status st = exec_memory_address_inline(
                memory, base_addr, instr->u64_imm, 4u, &addr, err);
            if (st != EXEC_OK) return st;
            uint64_t bits = 0;
            st = exec_memory_read_scalar_fast(memory, addr, 4u, &bits, err);
            if (st != EXEC_OK) return st;
            slot->type = WASM_VALTYPE_I32;
            slot->i32 = (int32_t)(uint32_t)bits;
            continue;
        }
        case 0x36: { /* i32.store */
            if (runtime_stack->top < 2)
                return exec_fail(err, EXEC_ERROR_TRAP, "store operands missing");
            exec_memory *memory = instr->memory_index == 0 ?
                mem0 : eng->memories[instr->memory_index];
            const wasm_value *val = &runtime_stack->vals[runtime_stack->top - 1];
            const wasm_value *base = &runtime_stack->vals[runtime_stack->top - 2];
            uint64_t base_addr = memory->is_64 ? (uint64_t)base->i64 :
                                                 (uint64_t)(uint32_t)base->i32;
            size_t addr = 0;
            exec_status st = exec_memory_address_inline(
                memory, base_addr, instr->u64_imm, 4u, &addr, err);
            if (st != EXEC_OK) return st;
            runtime_stack->top -= 2;
            st = exec_memory_write_scalar_fast(memory, addr, (uint32_t)val->i32, 4u, err);
            if (st != EXEC_OK) return st;
            continue;
        }
        case 0x29: /* i64.load */
            action = exec_inline_scalar_load(eng, mem0, runtime_stack, instr, 8u, WASM_VALTYPE_I64, 0, err);
            if (action == EXEC_OK) continue;
            break;
        case 0x2c: /* i32.load8_s */
            action = exec_inline_scalar_load(eng, mem0, runtime_stack, instr, 1u, WASM_VALTYPE_I32, 1, err);
            if (action == EXEC_OK) continue;
            break;
        case 0x2d: /* i32.load8_u */
            action = exec_inline_scalar_load(eng, mem0, runtime_stack, instr, 1u, WASM_VALTYPE_I32, 0, err);
            if (action == EXEC_OK) continue;
            break;
        case 0x2e: /* i32.load16_s */
            action = exec_inline_scalar_load(eng, mem0, runtime_stack, instr, 2u, WASM_VALTYPE_I32, 1, err);
            if (action == EXEC_OK) continue;
            break;
        case 0x2f: /* i32.load16_u */
            action = exec_inline_scalar_load(eng, mem0, runtime_stack, instr, 2u, WASM_VALTYPE_I32, 0, err);
            if (action == EXEC_OK) continue;
            break;
        case 0x30: /* i64.load8_s */
            action = exec_inline_scalar_load(eng, mem0, runtime_stack, instr, 1u, WASM_VALTYPE_I64, 1, err);
            if (action == EXEC_OK) continue;
            break;
        case 0x31: /* i64.load8_u */
            action = exec_inline_scalar_load(eng, mem0, runtime_stack, instr, 1u, WASM_VALTYPE_I64, 0, err);
            if (action == EXEC_OK) continue;
            break;
        case 0x32: /* i64.load16_s */
            action = exec_inline_scalar_load(eng, mem0, runtime_stack, instr, 2u, WASM_VALTYPE_I64, 1, err);
            if (action == EXEC_OK) continue;
            break;
        case 0x33: /* i64.load16_u */
            action = exec_inline_scalar_load(eng, mem0, runtime_stack, instr, 2u, WASM_VALTYPE_I64, 0, err);
            if (action == EXEC_OK) continue;
            break;
        case 0x34: /* i64.load32_s */
            action = exec_inline_scalar_load(eng, mem0, runtime_stack, instr, 4u, WASM_VALTYPE_I64, 1, err);
            if (action == EXEC_OK) continue;
            break;
        case 0x35: /* i64.load32_u */
            action = exec_inline_scalar_load(eng, mem0, runtime_stack, instr, 4u, WASM_VALTYPE_I64, 0, err);
            if (action == EXEC_OK) continue;
            break;
        case 0x37: /* i64.store */
            action = exec_inline_scalar_store(eng, mem0, runtime_stack, instr, 8u, WASM_VALTYPE_I64, err);
            if (action == EXEC_OK) continue;
            break;
        case 0x3a: /* i32.store8 */
            action = exec_inline_scalar_store(eng, mem0, runtime_stack, instr, 1u, WASM_VALTYPE_I32, err);
            if (action == EXEC_OK) continue;
            break;
        case 0x3b: /* i32.store16 */
            action = exec_inline_scalar_store(eng, mem0, runtime_stack, instr, 2u, WASM_VALTYPE_I32, err);
            if (action == EXEC_OK) continue;
            break;
        case 0x3c: /* i64.store8 */
            action = exec_inline_scalar_store(eng, mem0, runtime_stack, instr, 1u, WASM_VALTYPE_I64, err);
            if (action == EXEC_OK) continue;
            break;
        case 0x3d: /* i64.store16 */
            action = exec_inline_scalar_store(eng, mem0, runtime_stack, instr, 2u, WASM_VALTYPE_I64, err);
            if (action == EXEC_OK) continue;
            break;
        case 0x3e: /* i64.store32 */
            action = exec_inline_scalar_store(eng, mem0, runtime_stack, instr, 4u, WASM_VALTYPE_I64, err);
            if (action == EXEC_OK) continue;
            break;
        case 0x2a: case 0x2b: case 0x38: case 0x39:
        case 0x3f: case 0x40:
            saved_pc = pc;
            action = exec_memory_instruction(&context, instr, err);
            if (action == EXEC_OK) continue;
            break;
        case 0x41: { /* i32.const */
            if (runtime_stack->top >= EXEC_MAX_STACK)
                return exec_fail(err, EXEC_ERROR_TRAP, "stack overflow");
            wasm_value *slot = &runtime_stack->vals[runtime_stack->top++];
            slot->type = WASM_VALTYPE_I32;
            slot->i32 = (int32_t)instr->u32_imm;
            continue;
        }
        case 0x42: { /* i64.const */
            if (runtime_stack->top >= EXEC_MAX_STACK)
                return exec_fail(err, EXEC_ERROR_TRAP, "stack overflow");
            wasm_value *slot = &runtime_stack->vals[runtime_stack->top++];
            slot->type = WASM_VALTYPE_I64;
            memcpy(&slot->i64, instr->v128_imm.bytes, sizeof(slot->i64));
            continue;
        }
        case 0x45: { /* i32.eqz */
            if (runtime_stack->top <= 0 ||
                runtime_stack->vals[runtime_stack->top - 1].type != WASM_VALTYPE_I32)
                return exec_fail(err, EXEC_ERROR_TRAP, "i32 operand missing");
            wasm_value *v = &runtime_stack->vals[runtime_stack->top - 1];
            v->i32 = (v->i32 == 0) ? 1 : 0;
            continue;
        }
        case 0x46: case 0x47: case 0x48: case 0x49: case 0x4a: case 0x4b:
        case 0x4c: case 0x4d: case 0x4e: case 0x4f:
        case 0x6a: case 0x6b: case 0x6c: case 0x71: case 0x72: case 0x73:
        case 0x74: case 0x75: case 0x76: case 0x77: case 0x78: {
            if (runtime_stack->top < 2 ||
                runtime_stack->vals[runtime_stack->top - 1].type != WASM_VALTYPE_I32 ||
                runtime_stack->vals[runtime_stack->top - 2].type != WASM_VALTYPE_I32) {
                const wasm_opcode_dispatch *d = wasm_opcode_get_dispatch(instr);
                saved_pc = pc;
                action = d->execute(&context, instr);
                break;
            }
            wasm_value *left = &runtime_stack->vals[runtime_stack->top - 2];
            uint32_t a = (uint32_t)left->i32;
            uint32_t b = (uint32_t)runtime_stack->vals[runtime_stack->top - 1].i32;
            uint32_t res = 0;
            switch (instr->opcode) {
            case 0x46: res = a == b; break;
            case 0x47: res = a != b; break;
            case 0x48: res = (int32_t)a < (int32_t)b; break;
            case 0x49: res = a < b; break;
            case 0x4a: res = (int32_t)a > (int32_t)b; break;
            case 0x4b: res = a > b; break;
            case 0x4c: res = (int32_t)a <= (int32_t)b; break;
            case 0x4d: res = a <= b; break;
            case 0x4e: res = (int32_t)a >= (int32_t)b; break;
            case 0x4f: res = a >= b; break;
            case 0x6a: res = a + b; break;
            case 0x6b: res = a - b; break;
            case 0x6c: res = a * b; break;
            case 0x71: res = a & b; break;
            case 0x72: res = a | b; break;
            case 0x73: res = a ^ b; break;
            case 0x74: res = a << (b & 31u); break;
            case 0x75: res = (uint32_t)((int32_t)a >> (b & 31u)); break;
            case 0x76: res = a >> (b & 31u); break;
            case 0x77: { uint32_t s = b & 31u; res = s ? (a << s) | (a >> (32u - s)) : a; break; }
            case 0x78: { uint32_t s = b & 31u; res = s ? (a >> s) | (a << (32u - s)) : a; break; }
            }
            runtime_stack->top--;
            left->i32 = (int32_t)res;
            continue;
        }
        case 0x50: { /* i64.eqz */
            if (runtime_stack->top <= 0 ||
                runtime_stack->vals[runtime_stack->top - 1].type != WASM_VALTYPE_I64)
                return exec_fail(err, EXEC_ERROR_TRAP, "i64 operand missing");
            wasm_value *v = &runtime_stack->vals[runtime_stack->top - 1];
            v->type = WASM_VALTYPE_I32;
            v->i32 = (v->i64 == 0) ? 1 : 0;
            continue;
        }
        case 0x51: case 0x52: case 0x53: case 0x54: case 0x55:
        case 0x56: case 0x57: case 0x58: case 0x59: case 0x5a: {
            if (runtime_stack->top < 2 ||
                runtime_stack->vals[runtime_stack->top - 1].type != WASM_VALTYPE_I64 ||
                runtime_stack->vals[runtime_stack->top - 2].type != WASM_VALTYPE_I64) {
                const wasm_opcode_dispatch *d = wasm_opcode_get_dispatch(instr);
                saved_pc = pc;
                action = d->execute(&context, instr);
                break;
            }
            wasm_value *left = &runtime_stack->vals[runtime_stack->top - 2];
            uint64_t a = (uint64_t)left->i64;
            uint64_t b = (uint64_t)runtime_stack->vals[runtime_stack->top - 1].i64;
            int32_t res = 0;
            switch (instr->opcode) {
            case 0x51: res = a == b; break;
            case 0x52: res = a != b; break;
            case 0x53: res = (int64_t)a < (int64_t)b; break;
            case 0x54: res = a < b; break;
            case 0x55: res = (int64_t)a > (int64_t)b; break;
            case 0x56: res = a > b; break;
            case 0x57: res = (int64_t)a <= (int64_t)b; break;
            case 0x58: res = a <= b; break;
            case 0x59: res = (int64_t)a >= (int64_t)b; break;
            case 0x5a: res = a >= b; break;
            }
            runtime_stack->top--;
            left->type = WASM_VALTYPE_I32;
            left->i32 = res;
            continue;
        }
        case 0x67: case 0x68: case 0x69:
        case 0xc0: case 0xc1: { /* i32 unary: clz, ctz, popcnt, extend8_s, extend16_s */
            if (runtime_stack->top <= 0 ||
                runtime_stack->vals[runtime_stack->top - 1].type != WASM_VALTYPE_I32)
                return exec_fail(err, EXEC_ERROR_TRAP, "i32 operand missing");
            wasm_value *v = &runtime_stack->vals[runtime_stack->top - 1];
            uint32_t b = (uint32_t)v->i32;
            switch (instr->opcode) {
            case 0x67: v->i32 = (int32_t)(b ? (uint32_t)__builtin_clz(b) : 32u); break;
            case 0x68: v->i32 = (int32_t)(b ? (uint32_t)__builtin_ctz(b) : 32u); break;
            case 0x69: v->i32 = (int32_t)(uint32_t)__builtin_popcount(b); break;
            case 0xc0: v->i32 = (int32_t)(int8_t)(uint8_t)b; break;
            case 0xc1: v->i32 = (int32_t)(int16_t)(uint16_t)b; break;
            }
            continue;
        }
        case 0x7c: case 0x7d: case 0x7e:
        case 0x83: case 0x84: case 0x85: case 0x86: case 0x87: case 0x88: {
            if (runtime_stack->top < 2 ||
                runtime_stack->vals[runtime_stack->top - 1].type != WASM_VALTYPE_I64 ||
                runtime_stack->vals[runtime_stack->top - 2].type != WASM_VALTYPE_I64) {
                const wasm_opcode_dispatch *d = wasm_opcode_get_dispatch(instr);
                saved_pc = pc;
                action = d->execute(&context, instr);
                break;
            }
            wasm_value *left = &runtime_stack->vals[runtime_stack->top - 2];
            uint64_t a = (uint64_t)left->i64;
            uint64_t b = (uint64_t)runtime_stack->vals[runtime_stack->top - 1].i64;
            uint64_t res = 0;
            switch (instr->opcode) {
            case 0x7c: res = a + b; break;
            case 0x7d: res = a - b; break;
            case 0x7e: res = a * b; break;
            case 0x83: res = a & b; break;
            case 0x84: res = a | b; break;
            case 0x85: res = a ^ b; break;
            case 0x86: res = a << (b & 63u); break;
            case 0x87: res = (uint64_t)((int64_t)a >> (b & 63u)); break;
            case 0x88: res = a >> (b & 63u); break;
            }
            runtime_stack->top--;
            left->i64 = (int64_t)res;
            continue;
        }
        case 0xa7: { /* i32.wrap_i64 */
            if (runtime_stack->top <= 0 ||
                runtime_stack->vals[runtime_stack->top - 1].type != WASM_VALTYPE_I64)
                return exec_fail(err, EXEC_ERROR_TRAP, "i64 operand missing");
            wasm_value *v = &runtime_stack->vals[runtime_stack->top - 1];
            v->type = WASM_VALTYPE_I32;
            v->i32 = (int32_t)v->i64;
            continue;
        }
        case 0xac: case 0xad: { /* i64.extend_i32_s, i64.extend_i32_u */
            if (runtime_stack->top <= 0 ||
                runtime_stack->vals[runtime_stack->top - 1].type != WASM_VALTYPE_I32)
                return exec_fail(err, EXEC_ERROR_TRAP, "i32 operand missing");
            wasm_value *v = &runtime_stack->vals[runtime_stack->top - 1];
            int32_t b = v->i32;
            v->type = WASM_VALTYPE_I64;
            v->i64 = instr->opcode == 0xac ? (int64_t)b : (int64_t)(uint64_t)(uint32_t)b;
            continue;
        }
        case 0xc2: case 0xc3: case 0xc4: { /* i64.extend8_s, extend16_s, extend32_s */
            if (runtime_stack->top <= 0 ||
                runtime_stack->vals[runtime_stack->top - 1].type != WASM_VALTYPE_I64)
                return exec_fail(err, EXEC_ERROR_TRAP, "i64 operand missing");
            wasm_value *v = &runtime_stack->vals[runtime_stack->top - 1];
            int64_t b = v->i64;
            v->i64 = instr->opcode == 0xc2 ? (int64_t)(int8_t)(uint8_t)b :
                     instr->opcode == 0xc3 ? (int64_t)(int16_t)(uint16_t)b :
                                             (int64_t)(int32_t)(uint32_t)b;
            continue;
        }
        case 0xfe: { /* atomic */
            int handled = 0;
            action = exec_inline_atomic(eng, mem0, runtime_stack, instr, err, &handled);
            if (handled) {
                if (action == EXEC_OK) continue;
                saved_pc = pc;
                break;
            }
            action = exec_atomic_instruction(&context, instr, err);
            if (action == EXEC_YIELD) {
                EXEC_FLUSH_SEGMENT(pc);
                saved_pc = pc;
                save_yield_frame(&context);
                return EXEC_YIELD;
            }
            if (action == EXEC_OK) continue;
            saved_pc = pc;
            break;
        }
        default: {
            const wasm_opcode_dispatch *dispatch = wasm_opcode_get_dispatch(instr);
            if (!dispatch || !dispatch->execute)
                return exec_fail(err, EXEC_ERROR_UNSUPPORTED, "unsupported opcode");
            saved_pc = pc;
            action = dispatch->execute(&context, instr);
            break;
        }
        }
        /* Call opcodes already handle this status. Other callback-capable
         * operations, including atomic wait, need the same owning-frame check. */
        if (action == EXEC_ERROR_LONGJMP) {
            saved_pc = pc;
            action = handle_call_result(&context, (exec_status)action, NULL, 0);
        }
        if (action == EXEC_OK) {
            pc = saved_pc;
            seg_start = pc + 1u;
            control = eng->execution_control;
            resources = control ? control->resources : NULL;
            has_insn_limit = resources && resources->instruction_limit != 0;
            continue;
        }
        EXEC_FLUSH_SEGMENT(pc);
        if (action == WASM_DISPATCH_RETURN) goto func_return;
        if (action == WASM_DISPATCH_TAIL_CALL) {
            eng = context.engine;
            func_idx = context.function_index;
            args = tail_args;
            arg_count = tail_arg_count;
            goto tail_entry;
        }
        return (exec_status)action;
    }
    if (code_size > 0) EXEC_FLUSH_SEGMENT(code_size - 1u);
#undef EXEC_RUN_SAFEPOINT
#undef EXEC_FLUSH_SEGMENT
func_return:
    if (eng->evaluator.jump_snapshot_count)
        invalidate_jump_frame(eng, depth, frame_generation);
    /* Collect results */
    if (runtime_stack->top < type->result_count)
        return exec_fail(err, EXEC_ERROR_TRAP, "missing result");
    if (results && type->result_count) {
        int base = runtime_stack->top - type->result_count;
        for (int i = 0; i < type->result_count; i++)
            exec_copy_value_fast(&results[i], &runtime_stack->vals[base + i]);
    }
    runtime_stack->top -= type->result_count;
    if (result_count) *result_count = type->result_count;

    return EXEC_OK;
}

exec_status exec_invoke(waste_exec_engine *eng,
                        uint32_t func_idx,
                        const wasm_value *args, int arg_count,
                        wasm_value *results, int *result_count,
                        exec_error *err) {
    exec_error local_error;
    int local_count = 0;
    if (!err) {
        memset(&local_error, 0, sizeof(local_error));
        local_error.exception_ref = UINT32_MAX;
        err = &local_error;
    }
    exec_status status = exec_invoke_managed(
        eng, func_idx, args, arg_count, results,
        result_count ? result_count : &local_count, err);
    if (status == EXEC_OK && results) {
        int count = result_count ? *result_count : local_count;
        for (int i = 0; i < count; i++)
            if (results[i].type <= WASM_VALTYPE_F64)
                memset(results[i].nan_mode, 0, sizeof(results[i].nan_mode));
    }
    return status;
}
