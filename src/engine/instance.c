#include "engine_internal.h"
#include "runtime_internal.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

exec_status exec_fail(exec_error *error, exec_status status, const char *msg) {
    if (error) {
        error->status = status;
        snprintf(error->message, sizeof(error->message), "%s", msg);
    }
    return status;
}

void exec_dispose_function_code(exec_func *function) {
    for (uint32_t i = 0; i < function->code_size; i++) {
        exec_instr *instruction = &function->code[i];
        if (instruction->opcode == 0x0e) {
            uint32_t *depths;
            memcpy(&depths, instruction->v128_imm.bytes, sizeof(depths));
            free(depths);
        }
        if (instruction->opcode == 0x1f) free(instruction->catches);
    }
    free(function->code);
    free(function->fast_code);
    free(function->fast_branch_targets);
    function->code = NULL;
    function->fast_code = NULL;
    function->fast_branch_targets = NULL;
    function->code_size = 0;
    function->fast_code_size = 0;
    function->fast_entry_pc = 0;
    function->fast_eligible = 0;
}

void exec_dispose_function(exec_func *function) {
    exec_dispose_function_code(function);
    free(function->locals);
    free(function->encoded_body);
    function->locals = NULL;
    function->encoded_body = NULL;
    function->encoded_body_size = function->local_count = function->validated = 0;
}

int exec_retain(waste_exec_engine *engine) {
    if (!engine || engine->instance_references == UINT32_MAX) return 0;
    if (!engine->instance_references) engine->instance_references = 1;
    engine->instance_references++;
    return 1;
}

void exec_free(waste_exec_engine *engine) {
    if (!engine) return;
    if (engine->instance_references > 1) {
        engine->instance_references--;
        return;
    }
    int free_static = !engine->shared_static;
    if (engine->static_ref_count) {
        if (*engine->static_ref_count > 0)
            (*engine->static_ref_count)--;
        free_static = *engine->static_ref_count == 0;
        if (free_static) free(engine->static_ref_count);
    }
    free(engine->clone_bindings);
    exec_evaluator_state_destroy(&engine->evaluator);
    for (uint32_t i = 0; i < engine->elem_count; i++)
        free(engine->elem_values[i]);
    for (uint32_t i = 0; i < engine->data_count; i++)
        free(engine->data_segs[i]);
    for (uint32_t i = 0; i < engine->gc_object_count; i++)
        free(engine->gc_objects[i].values);
    free(engine->gc_objects);
    free(engine->exception_objects);
    if (free_static)
    for (uint32_t i = 0; i < engine->func_count; i++)
        exec_dispose_function(&engine->funcs[i]);
    if (free_static) {
        free(engine->types);
        free(engine->funcs);
        free(engine->exports);
        free(engine->function_imports);
        free(engine->declared_funcs);
    }
    for (uint32_t i = 0; i < engine->memory_count; i++)
        if (engine->owns_memories[i]) exec_memory_release(engine->memories[i]);
    for (uint32_t i = engine->import_table_count; i < engine->table_count; i++)
        free(engine->owned_tables[i].elements);
    free(engine);
}

exec_status exec_clone_engine(const waste_exec_engine *source,
                              waste_exec_engine **clone_out,
                              exec_error *error) {
    waste_exec_engine *clone;
    if (!source || !clone_out)
        return exec_fail(error, EXEC_ERROR_FORMAT, "invalid engine clone");
    *clone_out = NULL;
    clone = calloc(1, sizeof(*clone));
    if (!clone)
        return exec_fail(error, EXEC_ERROR_RESOURCE, "engine clone allocation failed");
    *clone = *source;
    clone->instance_references = 0;
    clone->evaluator.owner = clone;
    if (clone->static_ref_count)
        (*clone->static_ref_count)++;
    clone->shared_static = 1;
    clone->clone_bindings = NULL;
    clone->clone_binding_count = 0;
    clone->gc_objects = NULL;
    clone->gc_object_count = 0;
    clone->gc_object_capacity = 0;
    clone->exception_objects = NULL;
    /* No fallible allocation may leave an unvisited owned field borrowing
     * the source's storage: exec_free also handles partially built clones. */
    memset(clone->owns_memories, 0, sizeof(clone->owns_memories));
    for (uint32_t i = source->import_table_count; i < source->table_count; i++)
        clone->owned_tables[i].elements = NULL;
    memset(clone->elem_values, 0, sizeof(clone->elem_values));
    memset(clone->data_segs, 0, sizeof(clone->data_segs));
    clone->evaluator.jump_snapshots = NULL;
    clone->evaluator.jump_snapshot_count = 0;
    clone->evaluator.jump_snapshot_capacity = 0;
    clone->evaluator.fast_slots = NULL;
    clone->evaluator.fast_slot_capacity = 0;
    clone->evaluator.fast_slot_top = 0;
    clone->evaluator.fast_frames = NULL;
    clone->evaluator.fast_frame_capacity = 0;
    clone->evaluator.fast_mem_tlb = NULL;
    clone->evaluator.fast_mem_tlb_memory = NULL;
    clone->evaluator.validate_scratch = NULL;
    clone->evaluator.validate_scratch_capacity = 0;
    memset(clone->evaluator.local_frames, 0, sizeof(clone->evaluator.local_frames));
    memset(clone->evaluator.operand_frames, 0, sizeof(clone->evaluator.operand_frames));
    memset(clone->evaluator.control_frames, 0, sizeof(clone->evaluator.control_frames));
    memset(clone->evaluator.call_arg_frames, 0, sizeof(clone->evaluator.call_arg_frames));
    memcpy(clone->evaluator.local_frame_capacities, source->evaluator.local_frame_capacities,
           sizeof(clone->evaluator.local_frame_capacities));

    for (uint32_t i = source->import_global_count; i < source->global_count; i++) {
        clone->owned_globals[i] = source->owned_globals[i];
        clone->globals[i] = &clone->owned_globals[i];
    }
    for (uint32_t i = source->import_memory_count; i < source->memory_count; i++) {
        clone->owned_memories[i] = source->owned_memories[i];
        clone->memories[i] = &clone->owned_memories[i];
        clone->owns_memories[i] = 1;
        clone->owned_memories[i].virtual_max_pages =
            source->owned_memories[i].virtual_max_pages;
        clone->owned_memories[i].process_virtual_memory =
            source->owned_memories[i].process_virtual_memory;
        clone->owned_memories[i].limit_check = NULL;
        clone->owned_memories[i].limit_check_context = NULL;
        clone->owned_memories[i].page_protection = NULL;
        clone->owned_memories[i].mappings = NULL;
        clone->owned_memories[i].page_data = source->owned_memories[i].pages ?
            calloc((size_t)source->owned_memories[i].pages,
                   sizeof(*clone->owned_memories[i].page_data)) : NULL;
        clone->owned_memories[i].page_protection = source->owned_memories[i].pages ?
            malloc((size_t)source->owned_memories[i].pages) : NULL;
        if (source->owned_memories[i].pages &&
            (!clone->owned_memories[i].page_data ||
             !clone->owned_memories[i].page_protection)) goto failure;
        if (source->owned_memories[i].pages)
            memcpy(clone->owned_memories[i].page_protection,
                   source->owned_memories[i].page_protection,
                   (size_t)source->owned_memories[i].pages);
        clone->owned_memories[i].mapping_count =
            source->owned_memories[i].mapping_count;
        clone->owned_memories[i].mapping_capacity =
            source->owned_memories[i].mapping_count;
        if (clone->owned_memories[i].mapping_count) {
            clone->owned_memories[i].mappings = malloc(
                (size_t)clone->owned_memories[i].mapping_count *
                sizeof(*clone->owned_memories[i].mappings));
            if (!clone->owned_memories[i].mappings) goto failure;
            memcpy(clone->owned_memories[i].mappings,
                   source->owned_memories[i].mappings,
                   (size_t)clone->owned_memories[i].mapping_count *
                   sizeof(*clone->owned_memories[i].mappings));
        } else {
            clone->owned_memories[i].mappings = NULL;
        }
        for (uint64_t page = 0; page < source->owned_memories[i].pages; page++) {
            if (!source->owned_memories[i].page_data[page]) continue;
            clone->owned_memories[i].page_data[page] =
                source->owned_memories[i].page_data[page];
            exec_memory_page_retain(clone->owned_memories[i].page_data[page]);
        }
    }
    for (uint32_t i = source->import_table_count; i < source->table_count; i++) {
        clone->owned_tables[i] = source->owned_tables[i];
        clone->tables[i] = &clone->owned_tables[i];
        clone->owned_tables[i].elements = NULL;
        if (source->owned_tables[i].size) {
            size_t bytes = (size_t)source->owned_tables[i].size *
                           sizeof(*clone->owned_tables[i].elements);
            clone->owned_tables[i].elements = malloc(bytes);
            if (!clone->owned_tables[i].elements) goto failure;
            memcpy(clone->owned_tables[i].elements,
                   source->owned_tables[i].elements, bytes);
            for (uint64_t element = 0;
                 element < clone->owned_tables[i].size; element++)
                if (clone->owned_tables[i].elements[element].owner == source)
                    clone->owned_tables[i].elements[element].owner = clone;
        }
    }
    for (uint32_t i = 0; i < source->elem_count; i++) {
        if (!source->elem_lengths[i]) continue;
        size_t bytes = (size_t)source->elem_lengths[i] *
                       sizeof(*source->elem_values[i]);
        clone->elem_values[i] = malloc(bytes);
        if (!clone->elem_values[i]) goto failure;
        memcpy(clone->elem_values[i], source->elem_values[i], bytes);
        for (uint32_t element = 0; element < source->elem_lengths[i]; element++)
            if (clone->elem_values[i][element].owner == source)
                clone->elem_values[i][element].owner = clone;
    }
    for (uint32_t i = 0; i < source->data_count; i++) {
        if (!source->data_seg_lengths[i]) continue;
        clone->data_segs[i] = malloc(source->data_seg_lengths[i]);
        if (!clone->data_segs[i]) goto failure;
        memcpy(clone->data_segs[i], source->data_segs[i],
               source->data_seg_lengths[i]);
    }
    if (source->gc_object_count) {
        clone->gc_objects = calloc(source->gc_object_count,
                                    sizeof(*clone->gc_objects));
        if (!clone->gc_objects) goto failure;
        clone->gc_object_capacity = source->gc_object_count;
        clone->gc_object_count = source->gc_object_count;
        for (uint32_t i = 0; i < source->gc_object_count; i++) {
            clone->gc_objects[i] = source->gc_objects[i];
            clone->gc_objects[i].values = NULL;
            uint32_t length = source->gc_objects[i].length;
            if (length) {
                clone->gc_objects[i].values = malloc((size_t)length *
                                                     sizeof(wasm_value));
                if (!clone->gc_objects[i].values) goto failure;
                memcpy(clone->gc_objects[i].values,
                       source->gc_objects[i].values,
                       (size_t)length * sizeof(wasm_value));
            }
        }
    }
    for (uint32_t i = source->import_tag_count; i < source->tag_count; i++) {
        clone->owned_tags[i] = source->owned_tags[i];
        clone->owned_tags[i].type_owner = clone;
        clone->tags[i] = &clone->owned_tags[i];
    }
    if (source->exception_object_count) {
        size_t bytes = (size_t)source->exception_object_count *
                       sizeof(*clone->exception_objects);
        clone->exception_objects = malloc(bytes);
        if (!clone->exception_objects) goto failure;
        memcpy(clone->exception_objects, source->exception_objects, bytes);
        clone->exception_object_capacity = source->exception_object_count;
        for (uint32_t i = 0; i < source->exception_object_count; i++) {
            for (uint32_t t = source->import_tag_count; t < source->tag_count; t++) {
                if (clone->exception_objects[i].tag == source->tags[t]) {
                    clone->exception_objects[i].tag = clone->tags[t];
                    break;
                }
            }
        }
    }
    for (uint32_t i = 0; i < EXEC_MAX_CALL_DEPTH; i++) {
        if (source->evaluator.local_frames[i] && clone->evaluator.local_frame_capacities[i]) {
            size_t bytes = (size_t)clone->evaluator.local_frame_capacities[i] *
                           sizeof(wasm_value);
            clone->evaluator.local_frames[i] = malloc(bytes);
            if (!clone->evaluator.local_frames[i]) goto failure;
            memcpy(clone->evaluator.local_frames[i], source->evaluator.local_frames[i], bytes);
        }
        if (source->evaluator.operand_frames[i]) {
            clone->evaluator.operand_frames[i] = malloc(sizeof(*clone->evaluator.operand_frames[i]));
            if (!clone->evaluator.operand_frames[i]) goto failure;
            *clone->evaluator.operand_frames[i] = *source->evaluator.operand_frames[i];
        }
        if (source->evaluator.control_frames[i]) {
            clone->evaluator.control_frames[i] = malloc(EXEC_MAX_CONTROL *
                                              sizeof(*clone->evaluator.control_frames[i]));
            if (!clone->evaluator.control_frames[i]) goto failure;
            memcpy(clone->evaluator.control_frames[i], source->evaluator.control_frames[i],
                   EXEC_MAX_CONTROL * sizeof(*clone->evaluator.control_frames[i]));
        }
    }
    if (source->evaluator.jump_snapshot_count) {
        clone->evaluator.jump_snapshots = calloc(source->evaluator.jump_snapshot_count,
                                       sizeof(*clone->evaluator.jump_snapshots));
        if (!clone->evaluator.jump_snapshots) goto failure;
        clone->evaluator.jump_snapshot_capacity = source->evaluator.jump_snapshot_count;
        clone->evaluator.jump_snapshot_count = source->evaluator.jump_snapshot_count;
        for (uint32_t i = 0; i < source->evaluator.jump_snapshot_count; i++) {
            clone->evaluator.jump_snapshots[i] = source->evaluator.jump_snapshots[i];
            clone->evaluator.jump_snapshots[i].locals = NULL;
            if (source->evaluator.jump_snapshots[i].local_count) {
                size_t bytes = (size_t)source->evaluator.jump_snapshots[i].local_count *
                               sizeof(wasm_value);
                clone->evaluator.jump_snapshots[i].locals = malloc(bytes);
                if (!clone->evaluator.jump_snapshots[i].locals) goto failure;
                memcpy(clone->evaluator.jump_snapshots[i].locals,
                       source->evaluator.jump_snapshots[i].locals, bytes);
            }
        }
    }
    if (source->memory == source->memories[0] && source->memory_count)
        clone->memory = clone->memories[0];
    if (source->clone_binding_count) {
        size_t bytes = (size_t)source->clone_binding_count *
                       sizeof(*clone->clone_bindings);
        clone->clone_bindings = malloc(bytes);
        if (!clone->clone_bindings) goto failure;
        memcpy(clone->clone_bindings, source->clone_bindings, bytes);
        clone->clone_binding_count = source->clone_binding_count;
    }
    *clone_out = clone;
    return EXEC_OK;

failure:
    exec_free(clone);
    return exec_fail(error, EXEC_ERROR_RESOURCE, "engine clone allocation failed");
}

exec_status exec_clone_engine_bind(waste_exec_engine *clone,
                                   const exec_clone_binding *bindings,
                                   uint32_t binding_count,
                                   exec_error *error) {
    if (!clone || (binding_count && !bindings))
        return exec_fail(error, EXEC_ERROR_FORMAT, "invalid clone bindings");
    if (!binding_count) {
        free(clone->clone_bindings);
        clone->clone_bindings = NULL;
        clone->clone_binding_count = 0;
        return EXEC_OK;
    }
    size_t capacity = (size_t)binding_count + clone->clone_binding_count;
    if (capacity > UINT32_MAX || capacity > SIZE_MAX / sizeof(*bindings))
        return exec_fail(error, EXEC_ERROR_TRAP, "clone bindings capacity exceeded");
    exec_clone_binding *replacement = malloc(capacity * sizeof(*replacement));
    if (!replacement)
        return exec_fail(error, EXEC_ERROR_RESOURCE, "clone bindings allocation failed");
    memcpy(replacement, bindings, (size_t)binding_count * sizeof(*replacement));
    uint32_t count = binding_count;
    /* Funcrefs retain their original owner identity across fork generations.
     * Compose inherited aliases with the new graph, rather than letting an
     * indirect call escape into an ancestor's evaluator or address space. */
    for (uint32_t i = 0; i < clone->clone_binding_count; i++) {
        exec_clone_binding inherited = clone->clone_bindings[i];
        uint32_t j;
        for (j = 0; j < count; j++)
            if (replacement[j].source == inherited.source) break;
        if (j < count) continue;
        for (j = 0; j < binding_count; j++) {
            if (bindings[j].source != inherited.clone) continue;
            replacement[count++] = (exec_clone_binding){
                inherited.source, bindings[j].clone};
            break;
        }
    }
    free(clone->clone_bindings);
    clone->clone_bindings = replacement;
    clone->clone_binding_count = count;
    return EXEC_OK;
}

waste_exec_engine *exec_clone_resolve(const waste_exec_engine *caller,
                                      const waste_exec_engine *source) {
    if (!caller || !source) return (waste_exec_engine *)source;
    for (uint32_t i = 0; i < caller->clone_binding_count; i++)
        if (caller->clone_bindings[i].source == source)
            return caller->clone_bindings[i].clone;
    return (waste_exec_engine *)source;
}

exec_status exec_find_export(const waste_exec_engine *engine,
                             const char *name, uint32_t *function_out,
                             exec_error *error) {
    if (!engine || !name || !function_out)
        return exec_fail(error, EXEC_ERROR_FORMAT, "null argument");
    for (uint32_t i = 0; i < engine->export_count; i++) {
        if (engine->exports[i].kind == 0 &&
            strcmp(engine->exports[i].name, name) == 0) {
            *function_out = engine->exports[i].index;
            return EXEC_OK;
        }
    }
    return exec_fail(error, EXEC_ERROR_NOT_FOUND, "export not found");
}

exec_status exec_get_func_type_index(const waste_exec_engine *engine,
                                     uint32_t function,
                                     uint32_t *type_out,
                                     exec_error *error) {
    if (!engine || !type_out ||
        function >= engine->import_func_count + engine->func_count)
        return exec_fail(error, EXEC_ERROR_FORMAT, "invalid function index");
    *type_out = function < engine->import_func_count ?
        engine->function_imports[function].type_index :
        engine->funcs[function - engine->import_func_count].type_index;
    return EXEC_OK;
}

static exec_status find_extern_export(const waste_exec_engine *engine,
                                      const char *name, uint8_t kind,
                                      uint32_t *index_out,
                                      exec_error *error) {
    if (!engine || !name || !index_out)
        return exec_fail(error, EXEC_ERROR_FORMAT, "null argument");
    for (uint32_t i = 0; i < engine->export_count; i++) {
        if (engine->exports[i].kind == kind &&
            strcmp(engine->exports[i].name, name) == 0) {
            *index_out = engine->exports[i].index;
            return EXEC_OK;
        }
    }
    return exec_fail(error, EXEC_ERROR_NOT_FOUND, "export not found");
}

exec_status exec_find_export_global(const waste_exec_engine *engine,
                                    const char *name, exec_global **global_out,
                                    exec_error *error) {
    uint32_t index = 0;
    if (!global_out)
        return exec_fail(error, EXEC_ERROR_FORMAT, "null argument");
    exec_status status = find_extern_export(engine, name, 3, &index, error);
    if (status == EXEC_OK) *global_out = engine->globals[index];
    return status;
}

exec_status exec_find_export_memory(const waste_exec_engine *engine,
                                    const char *name, exec_memory **memory_out,
                                    exec_error *error) {
    uint32_t index = 0;
    if (!memory_out)
        return exec_fail(error, EXEC_ERROR_FORMAT, "null argument");
    exec_status status = find_extern_export(engine, name, 2, &index, error);
    if (status == EXEC_OK) *memory_out = engine->memories[index];
    return status;
}

exec_status exec_find_export_table(const waste_exec_engine *engine,
                                   const char *name, exec_table **table_out,
                                   exec_error *error) {
    uint32_t index = 0;
    if (!table_out)
        return exec_fail(error, EXEC_ERROR_FORMAT, "null argument");
    exec_status status = find_extern_export(engine, name, 1, &index, error);
    if (status == EXEC_OK) *table_out = engine->tables[index];
    return status;
}

exec_status exec_find_export_tag(const waste_exec_engine *engine,
                                 const char *name, exec_tag **tag_out,
                                 exec_error *error) {
    uint32_t index = 0;
    if (!tag_out)
        return exec_fail(error, EXEC_ERROR_FORMAT, "null argument");
    exec_status status = find_extern_export(engine, name, 4, &index, error);
    if (status == EXEC_OK) *tag_out = engine->tags[index];
    return status;
}
