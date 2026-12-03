#ifndef WASTE_RUNTIME_INTERNAL_H
#define WASTE_RUNTIME_INTERNAL_H

#include "engine_internal.h"
#include "../config.h"

#include <stdint.h>
#include <string.h>

enum {
    EXEC_MAX_TYPES = WASM_MAX_TYPES,
    EXEC_MAX_FUNCS = WASM_MAX_FUNCTIONS,
    EXEC_MAX_EXPORTS = 65536,
    EXEC_MAX_NAME = WAST_MAX_EXPORT_NAME,
    EXEC_MAX_STACK = 512,
    EXEC_MAX_LOCALS = WAST_MAX_LOCALS,
    EXEC_MAX_CONTROL = EXECUTION_MAX_CONTROL_DEPTH,
    EXEC_MAX_CALL_DEPTH = 512,
    EXEC_MAX_CALL_ARGS = 257,
    EXEC_MAX_GLOBALS = 2048,
    EXEC_MAX_TABLES = 16,
    EXEC_PAGE_SIZE = 65536,
    EXEC_MAX_GC_OBJECT_BYTES = 64 * 1024 * 1024,
    EXEC_MEMORY_PROT_READ = 1u << 0,
    EXEC_MEMORY_PROT_WRITE = 1u << 1,
    EXEC_MEMORY_PROT_EXEC = 1u << 2,
    EXEC_MEMORY_MAPPING_SHARED = 1u << 0,
    EXEC_MEMORY_MAPPING_FIXED_NOREPLACE = 1u << 1,
    EXEC_MEMORY_MAPPING_REPLACE = 1u << 2,
    EXEC_MEMORY_MAPPING_NORESERVE = 1u << 3,
};

/* Maximum page counts for memory32 and memory64 */
#define EXEC_MEM32_MAX_PAGES UINT64_C(65536)
#define EXEC_MEM64_MAX_PAGES UINT64_C(0x1000000000000)

typedef struct {
    uint8_t kind;
    uint32_t tag_index;
    uint32_t depth;
} exec_catch;

enum {
    EXEC_INSTR_VALIDATED = 1u << 0,
    EXEC_INSTR_RESOLVED_TYPE = 1u << 1,
    EXEC_INSTR_RESOLVED_BRANCH = 1u << 2,
    EXEC_INSTR_RESOLVED_IMMEDIATE = 1u << 3,
};

typedef struct {
    uint32_t opcode;
    uint32_t simd_op;
    uint32_t u32_imm;
    /* The opcode/subopcode selects one payload. Catch pointers are owned only
       by try_table (0x1f); other payloads must never be inspected as pointers. */
    union {
        struct {
            uint64_t u64_imm;
            uint32_t memory_index;
            uint32_t source_memory_index;
            uint32_t alignment;
            uint32_t lane_index;
        };
        struct {
            int32_t block_type_index;
            wasm_valtype block_result_type;
            exec_catch *catches;
            uint32_t catch_count;
            uint8_t has_block_result_type;
            uint16_t block_param_count;
            uint8_t block_result_count;
        };
        struct {
            int32_t heap_type;
            int32_t target_heap_type;
            uint32_t cast_flags;
        };
        wasm_v128 v128_imm;
    };

    /* Filled exactly once by wasm_validate_function, then read-only. */
    uint32_t validation_flags;
    uint32_t resolved_type_index;
    uint32_t resolved_target;
    wasm_valtype resolved_value_type;
} exec_instr;

typedef struct {
    wast_type_kind kind;
    uint32_t type_index;
    uint32_t length;
    wasm_value *values;
} exec_gc_object;

typedef struct {
    const exec_tag *tag;
    uint32_t tag_identity;
    uint32_t reference;
    wasm_value payload[WAST_MAX_PARAMS];
    int payload_count;
} exec_exception_object;

typedef struct {
    wasm_valtype params[EXEC_MAX_LOCALS];
    wasm_valtype results[WAST_MAX_RESULTS];
    int param_count;
    int result_count;
    wast_type_kind kind;
    uint32_t rec_group_start;
    uint32_t rec_group_size;
    wasm_valtype fields[WAST_MAX_TYPE_FIELDS];
    uint8_t field_mutable[WAST_MAX_TYPE_FIELDS];
    uint8_t field_packed[WAST_MAX_TYPE_FIELDS];
    int field_count;
    int32_t supertype;
    uint8_t is_final;
} exec_func_type;

typedef struct {
    uint8_t opcode;
    uint8_t subop;
    uint16_t aux16;
    uint32_t u0;
    uint64_t u1;
} exec_fast_op;

enum {
    EXEC_FAST_CALL_IMPORT = 1u << 0,
    EXEC_FAST_CALL_SETJMP = 1u << 1,
    EXEC_FAST_CALL_LINKED = 1u << 2
};

enum {
    EXEC_FAST_OP_BR_RETURN   = 1u << 0,
    EXEC_FAST_OP_BR_BACKWARD = 1u << 1
};

enum {
    EXEC_FAST_BR_BACKWARD   = 1u << 14,
    EXEC_FAST_BR_RETURN     = 1u << 15,
    EXEC_FAST_BR_ARITY_MASK = (1u << 14) - 1u
};

typedef struct {
    uint32_t target_pc;
    uint16_t stack_height;
    uint16_t arity_and_flags; /* arity in bits 0..13; EXEC_FAST_BR_* in bits 14..15 */
} exec_fast_branch_target;

/* Internal fused/control fast opcodes placed in exec_fast_op (0xe0..0xef unused by Wasm). */
enum {
    EXEC_FAST_OP_CONST_I32_ADD_LSET    = 0xd8, /* i32.const u0 + i32.add + local.set u1 (+3) */
    EXEC_FAST_OP_LSET_LGET             = 0xd9, /* local.set u0 + local.get u1 (+2) */
    EXEC_FAST_OP_LGET_I32_LOAD         = 0xe0, /* local.get u0 + i32.load mem=aux16 off=u1 (+2) */
    EXEC_FAST_OP_LGET_I64_LOAD         = 0xe1, /* local.get u0 + i64.load mem=aux16 off=u1 (+2) */
    EXEC_FAST_OP_LGET_CONST_ADD32      = 0xe2, /* local.get u0 + i32.const u1 + i32.add (+3) */
    EXEC_FAST_OP_LGET_CONST_SUB32      = 0xe3, /* local.get u0 + i32.const u1 + i32.sub (+3) */
    EXEC_FAST_OP_I32_EQZ_BR_IF         = 0xe4, /* i32.eqz + br_if u0 (+2) */
    EXEC_FAST_OP_CONST_I32_ADD         = 0xe5, /* i32.const u0 + i32.add (+2) */
    EXEC_FAST_OP_LGET_LGET             = 0xe6, /* local.get u0 + local.get u1 (+2) */
    EXEC_FAST_OP_LGET_LSET             = 0xe7, /* local.get u0 + local.set u1 (+2) */
    EXEC_FAST_OP_CONST_LSET            = 0xe8, /* i32.const u0 + local.set u1 (+2) */
    EXEC_FAST_OP_I32_EQ_BR_IF          = 0xe9, /* i32.eq + br_if u0 (+2) */
    EXEC_FAST_OP_I32_NE_BR_IF          = 0xea, /* i32.ne + br_if u0 (+2) */
    EXEC_FAST_OP_LGET_I32_LOAD_LTEE    = 0xeb, /* local.get u0 + i32.load off=(u32)u1 + local.tee (u32)(u1>>32) (+3) */
    EXEC_FAST_OP_LGET_I32_LOAD_LSET    = 0xec, /* local.get u0 + i32.load off=(u32)u1 + local.set (u32)(u1>>32) (+3) */
    EXEC_FAST_OP_LGET_I32_LOAD8_U      = 0xed, /* local.get u0 + i32.load8_u mem=aux16 off=u1 (+2) */
    EXEC_FAST_OP_LGET_LGET_I32_STORE   = 0xee, /* local.get u0 + local.get (u1>>32) + i32.store off=(u32)u1 (+3) */
    EXEC_FAST_OP_LGET_CONST_I32_STORE  = 0xef, /* local.get u0 + i32.const (u1>>32) + i32.store off=(u32)u1 (+3) */
    EXEC_FAST_OP_FUSED_SKIP            = 0xf0  /* skipped tail slot of fused superop (trap if reached) */
};

typedef struct {
    uint32_t type_index;
    wasm_valtype *locals;
    uint32_t local_count;
    exec_instr *code;
    uint32_t code_size;
    exec_fast_op *fast_code;
    exec_fast_branch_target *fast_branch_targets;
    uint32_t fast_code_size;
    uint32_t fast_entry_pc;
    /* Owned by the shared static module until first materialization. All
     * bodies are validated at load time; decoded code is published once,
     * synchronously before entering a frame, and retained for owner lifetime. */
    uint8_t *encoded_body;
    uint32_t encoded_body_size;
    uint16_t max_stack;
    uint16_t max_control;
    uint8_t validated;
    uint8_t fast_eligible;
} exec_func;

void exec_dispose_function_code(exec_func *function);
void exec_dispose_function(exec_func *function);
exec_status exec_materialize_function(waste_exec_engine *engine,
                                      uint32_t defined_index,
                                      exec_error *error);

typedef struct {
    char name[EXEC_MAX_NAME];
    uint32_t index;
    uint8_t kind;
    uint32_t symbol_flags; /* Optional dylink.0 export metadata; immutable after publication. */
} exec_export;

typedef struct exec_stack {
    wasm_value vals[EXEC_MAX_STACK];
    int top;
} exec_stack;

typedef struct exec_control {
    uint32_t start_pc;
    uint32_t end_pc;
    uint16_t stack_height;
    uint16_t branch_arity;
    uint8_t kind;
    uint8_t end_arity;
} exec_control;

typedef struct exec_jump_snapshot {
    uint8_t valid;
    uint8_t has_signal_mask;
    posix_sigset signal_mask;
    uint32_t environment;
    uint32_t token;
    uint32_t stack_pointer_global;
    wasm_value stack_pointer;
    uint32_t depth;
    uint32_t func_idx;
    uint32_t pc;
    uint64_t frame_generation;
    exec_stack stack;
    exec_control controls[EXEC_MAX_CONTROL];
    int control_top;
    wasm_value *locals;
    uint32_t local_count;
} exec_jump_snapshot;

typedef struct {
    uint8_t valid;
    uint32_t func_idx;
    uint32_t pc;
    int control_top;
} exec_yield_frame;

/* Deep copy of resumable evaluator state. Mutable Wasm memories, tables,
 * globals, and heaps are store/process state and are checkpointed separately. */
typedef struct {
    uint8_t allocated;
    exec_stack operand;
    exec_control controls[EXEC_MAX_CONTROL];
    wasm_value *locals;
    uint32_t local_capacity;
} exec_continuation_frame;

typedef struct {
    /* Lifecycle is intentionally explicit: a continuation is either empty,
     * captured, or consumed.  It may never be resumed twice. */
    uint8_t state;
    waste_exec_engine *engine;
    struct native_process_image *image;
    waste_exec_engine *owner_engine;
    uint32_t root_func_idx;
    wasm_value root_args[WAST_MAX_ARGS];
    int root_arg_count;
    exec_yield_reason expected_yield;
    int owner_pid;
    uint64_t generation;
    uint32_t active_call_depth;
    exec_continuation_frame frames[EXEC_MAX_CALL_DEPTH];
    uint32_t local_frame_capacities[EXEC_MAX_CALL_DEPTH];
    uint64_t frame_generations[EXEC_MAX_CALL_DEPTH];
    uint64_t host_call_tokens[EXEC_MAX_CALL_DEPTH], next_host_call_token;
    exec_yield_frame yield_frames[EXEC_MAX_CALL_DEPTH];
    exec_jump_snapshot *jump_snapshots;
    uint32_t jump_snapshot_count;
} exec_continuation;

enum {
    EXEC_CONTINUATION_EMPTY = 0,
    EXEC_CONTINUATION_CAPTURED = 1,
    EXEC_CONTINUATION_CONSUMED = 2
};

typedef struct {
    exec_host_func function;
    void *host_data;
    uint32_t type_index;
    exec_host_control control;
    waste_exec_engine *linked_engine;
    uint32_t linked_func_idx;
    const char *linked_module;
    const char *linked_name;
} exec_function_import;

#if defined(__GNUC__) || defined(__clang__)
#define EXEC_ALWAYS_INLINE __attribute__((always_inline)) static inline
#define EXEC_NOINLINE __attribute__((noinline))
#define EXEC_MEMCPY(dst, src, n) __builtin_memcpy((dst), (src), (n))
#else
#define EXEC_ALWAYS_INLINE static inline
#define EXEC_NOINLINE
#define EXEC_MEMCPY(dst, src, n) memcpy((dst), (src), (n))
#endif

typedef struct {
    uint32_t func_idx;
    uint32_t defined_index;
    uint32_t pc;
    uint32_t seg_start;
    uint32_t locals_base;
    uint32_t stack_base;
    uint32_t caller_post_sp_rel;
    uint16_t local_total;
    int32_t control_top;
    uint64_t frame_generation;
} exec_fast_frame;

#define EXEC_FAST_MEM_TLB_SIZE 256u
#define EXEC_FAST_MEM_TLB_MASK (EXEC_FAST_MEM_TLB_SIZE - 1u)

typedef struct {
    uint64_t rtag;
    const uint8_t *rptr;
    uint64_t wtag;
    exec_memory_page *wpg;
} exec_fast_mem_tlb_entry;

/* Owned execution state for one thread in one module instance. Modules keep
 * one active state; an inactive thread can retain another without cloning
 * memory, tables, globals, GC objects or decoded code. */
typedef struct {
    const waste_exec_engine *owner;
    wasm_value *local_frames[EXEC_MAX_CALL_DEPTH];
    exec_stack *operand_frames[EXEC_MAX_CALL_DEPTH];
    exec_control *control_frames[EXEC_MAX_CALL_DEPTH];
    uint32_t local_frame_capacities[EXEC_MAX_CALL_DEPTH];
    uint32_t active_call_depth;
    uint32_t call_func_trace[EXEC_MAX_CALL_DEPTH];
    uint64_t frame_generations[EXEC_MAX_CALL_DEPTH];
    uint64_t host_call_tokens[EXEC_MAX_CALL_DEPTH], next_host_call_token;
    exec_jump_snapshot *jump_snapshots;
    uint32_t jump_snapshot_count;
    uint32_t jump_snapshot_capacity;
    exec_yield_frame yield_frames[EXEC_MAX_CALL_DEPTH];
    /* Per-depth arguments survive yield propagation; result/tail buffers
     * also belong to the selected evaluator rather than process globals. */
    wasm_value *call_arg_frames[EXEC_MAX_CALL_DEPTH];
    wasm_value call_results_buffer[WAST_MAX_RESULTS];
    wasm_value tail_args_buffer[EXEC_MAX_CALL_ARGS];
    /* Compact iterative scalar execution buffers (lazily allocated). */
    uint64_t *fast_slots;
    uint32_t fast_slot_capacity;
    uint32_t fast_slot_top;
    exec_fast_frame *fast_frames;
    uint32_t fast_frame_capacity;
    exec_fast_mem_tlb_entry *fast_mem_tlb;
    exec_memory *fast_mem_tlb_memory;
    void *validate_scratch;
    uint32_t validate_scratch_capacity;
} exec_evaluator_state;

void exec_evaluator_state_destroy(exec_evaluator_state *state);
/* Exchange ownership after guest calls have returned. No allocation occurs.
 * The caller must separately select process ABI stack/TLS globals before
 * entering compiled guest C, and exchange every live linked-provider state. */
exec_status exec_evaluator_state_exchange(waste_exec_engine *engine,
    exec_evaluator_state *inactive, exec_error *error);

struct waste_exec_engine {
    /* Cloned process engines share immutable decoded code/type/export tables;
     * static_ref_count keeps those tables alive until the last clone is
     * released. shared_static remains for compatibility with synthetic test
     * engines that do not own a reference counter. */
    uint8_t shared_static;
    uint32_t *static_ref_count;
    /* Zero represents the initial owner. Additional namespace owners retain
     * the instance identity independently of shared immutable clone metadata. */
    uint32_t instance_references;
    exec_func_type *types;
    uint32_t type_count;
    exec_func *funcs;
    uint32_t func_count;
    uint32_t import_func_count;
    exec_function_import *function_imports;
    exec_export *exports;
    uint32_t export_count;
    exec_global *globals[EXEC_MAX_GLOBALS];
    exec_global owned_globals[EXEC_MAX_GLOBALS];
    uint32_t global_count;
    uint32_t import_global_count;
    /* Compiler ABI globals, identified by explicit imports/exports. Ordinary
     * mutable globals remain shared when evaluator threads are selected. */
    uint8_t abi_global_kinds[EXEC_MAX_GLOBALS];
    /* Loader-resolved GOT.func handles. Capture their original table slots;
     * mutable GOT globals can change after clients have copied the address. */
    uint32_t imported_function_slots[EXEC_MAX_GLOBALS];
    exec_memory *memories[WAST_MAX_MEMORIES];
    exec_memory owned_memories[WAST_MAX_MEMORIES];
    uint8_t owns_memories[WAST_MAX_MEMORIES];
    uint32_t memory_count;
    uint32_t import_memory_count;
    exec_memory *memory;
    exec_table *tables[EXEC_MAX_TABLES];
    exec_table owned_tables[EXEC_MAX_TABLES];
    uint32_t table_count;
    uint32_t import_table_count;
    exec_tag *tags[WAST_MAX_TAGS];
    exec_tag owned_tags[WAST_MAX_TAGS];
    uint32_t tag_types[WAST_MAX_TAGS];
    uint32_t tag_count;
    uint32_t import_tag_count;
    uint32_t start_func;
    int has_start;
    uint32_t declared_data_count;
    uint8_t has_data_count;
    uint8_t uses_data_count_instruction;
    uint8_t *declared_funcs;
    exec_table_element *elem_values[WAST_MAX_ELEM_SEGS];
    uint32_t elem_lengths[WAST_MAX_ELEM_SEGS];
    wasm_valtype elem_types[WAST_MAX_ELEM_SEGS];
    uint8_t elem_dropped[WAST_MAX_ELEM_SEGS];
    uint32_t elem_count;
    uint8_t *data_segs[WAST_MAX_DATA_SEGS];
    uint32_t data_seg_lengths[WAST_MAX_DATA_SEGS];
    uint8_t data_dropped[WAST_MAX_DATA_SEGS];
    uint32_t data_count;
    uint8_t instantiation_trapped;
    uint32_t next_opaque_ref;
    exec_gc_object *gc_objects;
    uint32_t gc_object_count;
    uint32_t gc_object_capacity;
    exec_exception_object *exception_objects;
    uint32_t exception_object_count;
    uint32_t exception_object_capacity;
    char instantiation_error[256];
    exec_evaluator_state evaluator;
    exec_execution_control *execution_control;
    /* Tokens remain unique across all thread states in this process instance. */
    uint32_t next_jump_token;
    exec_clone_binding *clone_bindings;
    uint32_t clone_binding_count;
};

enum {
    EXEC_ABI_GLOBAL_STACK = 1,
    EXEC_ABI_GLOBAL_TLS = 2
};

/* Return values for opcode dispatch execute handlers.
 * Non-negative values match exec_status and propagate to the caller.
 * Negative values are internal actions consumed by the instruction loop. */
enum {
    WASM_DISPATCH_RETURN    = -1, /* function complete, results on stack */
    WASM_DISPATCH_TAIL_CALL = -2, /* restart with updated context fields */
};

/* One active interpreter frame. Opcode helpers receive this bounded view
 * instead of depending on evaluator-local variables or parser state. */
typedef struct {
    waste_exec_engine *engine;
    exec_func *function;
    exec_func_type *type;
    exec_stack *operand_stack;
    exec_control *controls;
    wasm_value *locals;
    uint32_t local_count;
    uint32_t function_index;
    uint32_t depth;
    uint64_t frame_generation;
    /* Extended fields for dispatch handlers — set by the instruction loop
     * so that handlers can modify evaluator-local state. */
    int *control_top;
    uint32_t *pc;
    exec_error *error;
    wasm_value *results;
    int *result_count;
    wasm_value *tail_args;
    int *tail_arg_count;
} waste_exec_context;

exec_status exec_raise(exec_error *error, const exec_tag *tag, uint32_t tag_identity,
                       const wasm_value *payload, int payload_count,
                       waste_exec_engine *owner, uint32_t reference);

static inline int stack_push(exec_stack *s, wasm_value v) {
    if (s->top >= EXEC_MAX_STACK) return 0;
    s->vals[s->top++] = v;
    return 1;
}

static inline int stack_pop(exec_stack *s, wasm_value *out) {
    if (s->top <= 0) return 0;
    *out = s->vals[--s->top];
    return 1;
}

/* Pop arity values, reset stack to target height, re-push.
 * Returns 1 on success, 0 if the stack lacks sufficient values or
 * overflows during re-push. */
static inline int stack_carry(exec_stack *stack, int arity, int height) {
    wasm_value carried[WAST_MAX_RESULTS];
    if (arity > stack->top - height) return 0;
    if (arity == 0) {
        stack->top = height;
        return 1;
    }
    if (arity == 1) {
        if (stack->top - 1 != height)
            stack->vals[height] = stack->vals[stack->top - 1];
        stack->top = height + 1;
        return 1;
    }
    for (int i = arity; i-- > 0;) stack_pop(stack, &carried[i]);
    stack->top = height;
    for (int i = 0; i < arity; i++)
        if (!stack_push(stack, carried[i])) return 0;
    return 1;
}

static inline wasm_value i32_value(uint32_t bits) {
    wasm_value value = {.type = WASM_VALTYPE_I32, .i32 = (int32_t)bits};
    return value;
}

static inline wasm_value i64_value(uint64_t bits) {
    wasm_value value = {.type = WASM_VALTYPE_I64, .i64 = (int64_t)bits};
    return value;
}
static inline int address_value(const wasm_value *value, int is_64, uint64_t *out) {
    if (value->type != (is_64 ? WASM_VALTYPE_I64 : WASM_VALTYPE_I32))
        return 0;
    *out = is_64 ? (uint64_t)value->i64 : (uint64_t)(uint32_t)value->i32;
    return 1;
}
uint64_t load_le(const uint8_t *memory, size_t address, uint32_t width);
void store_le(uint8_t *memory, size_t address, uint64_t value,
              uint32_t width);
exec_status exec_memory_read(const exec_memory *memory, uint64_t offset,
                             void *destination, size_t length,
                             exec_error *error);
exec_status exec_memory_read_backing(const exec_memory *memory,
                                     uint64_t offset, void *destination,
                                     size_t length, exec_error *error);
exec_status exec_memory_write(exec_memory *memory, uint64_t offset,
                              const void *source, size_t length,
                              exec_error *error);
/* Validate and prepare private backing before an irreversible kernel action.
 * Preserves bytes and dirty bits; repeat on resume, retaining no guest pointer. */
exec_status exec_memory_prepare_write(exec_memory *memory, uint64_t offset,
                                      size_t length, exec_error *error);
exec_status exec_memory_copy(exec_memory *destination, uint64_t destination_offset,
                             const exec_memory *source, uint64_t source_offset,
                             size_t length, exec_error *error);
exec_status exec_memory_fill(exec_memory *memory, uint64_t offset,
                              uint8_t value, size_t length, exec_error *error);
void exec_memory_release(exec_memory *memory);
static inline void exec_memory_invalidate_fast_cache(exec_memory *memory) {
    if (!memory) return;
    memory->fast_byte_limit = 0;
    memory->fast_cache_epoch++;
    if (!memory->fast_cache_epoch) memory->fast_cache_epoch = 1u;
}
static inline void exec_memory_refresh_fast_cache(exec_memory *memory) {
    if (!memory || memory->is_64 || !memory->page_data || !memory->page_protection) {
        if (memory) memory->fast_byte_limit = 0;
        return;
    }
    uint64_t visible_pages = memory->process_virtual_memory ?
        memory->pages : memory->linear_pages;
    if (visible_pages == 0u || visible_pages > 65536u) {
        memory->fast_byte_limit = 0;
        return;
    }
    if (!memory->fast_cache_epoch) memory->fast_cache_epoch = 1u;
    memory->fast_byte_limit = visible_pages << 16;
}
void exec_memory_page_retain(exec_memory_page *page);
exec_memory_page *exec_memory_page_allocate(waste_resource_budget *resources);
void exec_memory_page_release(exec_memory_page *page);
exec_status exec_memory_resize_pages(exec_memory *memory, uint64_t pages,
                                     exec_error *error);
exec_status exec_memory_reserve_virtual_pages(exec_memory *memory,
                                              uint64_t pages,
                                              exec_error *error);
exec_status exec_memory_promote_linear_pages(exec_memory *memory,
                                             uint64_t pages,
                                             exec_error *error);
uint64_t exec_memory_mapped_page_count(const exec_memory *memory);
uint64_t exec_memory_resident_page_count(const exec_memory *memory);
int exec_memory_check_resource_limits(const exec_memory *memory,
                                      uint64_t new_linear_pages,
                                      uint64_t added_virtual_pages,
                                      uint64_t added_resident_pages);
exec_status exec_memory_share_pages(exec_memory *destination,
                                    uint64_t destination_first,
                                    exec_memory *source, uint64_t source_first,
                                    uint64_t page_count, exec_error *error);
exec_status exec_memory_bind_shared_page(exec_memory *memory,
                                         uint64_t page_index,
                                         exec_memory_page *page,
                                         exec_error *error);
exec_status exec_memory_mark_shared_pages(exec_memory *memory,
                                          uint64_t first_page,
                                          uint64_t page_count,
                                          exec_error *error);
int exec_memory_page_is_dirty(const exec_memory *memory, uint64_t page);
exec_status exec_memory_clear_dirty_pages(exec_memory *memory,
                                          uint64_t first_page,
                                          uint64_t page_count,
                                          exec_error *error);
exec_status exec_memory_unmap_pages(exec_memory *memory, uint64_t first_page,
                                    uint64_t page_count, exec_error *error);
exec_status exec_memory_map_pages(exec_memory *memory, uint64_t first_page,
                                  uint64_t page_count, uint8_t protection,
                                  uint8_t flags, exec_error *error);
/* May extend the virtual tables. Each non-NULL backing entry is an owned
 * reference, transferred and cleared only on successful commit. */
typedef exec_status (*exec_memory_map_commit_hook)(void *, exec_error *);
exec_status exec_memory_map_backing_pages(exec_memory *memory, uint64_t first_page,
    uint64_t page_count, uint8_t protection, uint8_t flags,
    exec_memory_page **backing, exec_memory_map_commit_hook hook, void *hook_context,
    exec_error *error);
int exec_memory_page_is_mapped(const exec_memory *memory, uint64_t page);
exec_status exec_memory_set_protection(exec_memory *memory, uint64_t first_page,
                                       uint64_t page_count, uint8_t protection,
                                       exec_error *error);
exec_status memory_address(exec_memory *memory, uint64_t base,
                           uint64_t offset, uint32_t width,
                           size_t *address, exec_error *error);

static inline exec_status exec_memory_address_inline(exec_memory *memory,
                                                     uint64_t base,
                                                     uint64_t offset,
                                                     uint32_t width,
                                                     size_t *address,
                                                     exec_error *error) {
    if (memory && (!memory->pages ||
                   (memory->page_data && memory->page_protection)) &&
        base <= UINT64_MAX - offset) {
        uint64_t visible_pages = memory->process_virtual_memory ?
            memory->pages : memory->linear_pages;
        if (visible_pages <= UINT64_MAX / EXEC_PAGE_SIZE) {
            uint64_t size = visible_pages * EXEC_PAGE_SIZE;
            uint64_t effective = base + offset;
            if (effective <= size && width <= size - effective &&
                effective <= SIZE_MAX) {
                *address = (size_t)effective;
                return EXEC_OK;
            }
        }
    }
    return memory_address(memory, base, offset, width, address, error);
}

#if defined(__BYTE_ORDER__) && defined(__ORDER_LITTLE_ENDIAN__) && __BYTE_ORDER__ == __ORDER_LITTLE_ENDIAN__
static inline uint64_t exec_read_le_bytes(const uint8_t *src, uint32_t width) {
#if defined(__GNUC__) || defined(__clang__)
    if (width == 4u) { uint32_t v; __builtin_memcpy(&v, src, 4); return (uint64_t)v; }
    if (width == 8u) { uint64_t v; __builtin_memcpy(&v, src, 8); return v; }
    if (width == 2u) { uint16_t v; __builtin_memcpy(&v, src, 2); return (uint64_t)v; }
    if (width == 1u) return (uint64_t)*src;
    uint64_t bits = 0;
    __builtin_memcpy(&bits, src, width);
    return bits;
#else
    uint64_t bits = 0;
    memcpy(&bits, src, width);
    return bits;
#endif
}
static inline void exec_write_le_bytes(uint8_t *dst, uint64_t bits, uint32_t width) {
#if defined(__GNUC__) || defined(__clang__)
    if (width == 4u) { uint32_t v = (uint32_t)bits; __builtin_memcpy(dst, &v, 4); return; }
    if (width == 8u) { __builtin_memcpy(dst, &bits, 8); return; }
    if (width == 2u) { uint16_t v = (uint16_t)bits; __builtin_memcpy(dst, &v, 2); return; }
    if (width == 1u) { *dst = (uint8_t)bits; return; }
    __builtin_memcpy(dst, &bits, width);
#else
    memcpy(dst, &bits, width);
#endif
}
#else
static inline uint64_t exec_read_le_bytes(const uint8_t *src, uint32_t width) {
    return load_le(src, 0, width);
}
static inline void exec_write_le_bytes(uint8_t *dst, uint64_t bits, uint32_t width) {
    store_le(dst, 0, bits, width);
}
#endif

static inline exec_status exec_memory_read_scalar_fast(exec_memory *memory,
                                                       size_t address,
                                                       uint32_t width,
                                                       uint64_t *bits_out,
                                                       exec_error *err) {
    size_t in_page = address & (EXEC_PAGE_SIZE - 1u);
    uint64_t page = (uint64_t)address >> 16;
    if (in_page + width <= EXEC_PAGE_SIZE &&
        (memory->page_protection[page] & EXEC_MEMORY_PROT_READ) ==
            EXEC_MEMORY_PROT_READ) {
        if (((memory->fast_access_mask & EXEC_MEMORY_PROT_READ) &&
             (uint64_t)(page - memory->fast_exclude_first_page) >=
                 memory->fast_exclude_page_count) ||
            !memory->access_check) {
            const exec_memory_page *pg = memory->page_data[page];
            *bits_out = pg ? exec_read_le_bytes(pg->bytes + in_page, width) : 0;
            return EXEC_OK;
        }
        exec_status status = (exec_status)memory->access_check(
            memory, address, width, EXEC_MEMORY_PROT_READ,
            memory->access_check_context, err);
        if (status != EXEC_OK) return status;
        const exec_memory_page *pg = memory->page_data[page];
        *bits_out = pg ? exec_read_le_bytes(pg->bytes + in_page, width) : 0;
        return EXEC_OK;
    }
    uint8_t bytes[8];
    exec_status status = exec_memory_read(memory, address, bytes, width, err);
    if (status != EXEC_OK) return status;
    *bits_out = load_le(bytes, 0, width);
    return EXEC_OK;
}

static inline exec_status exec_memory_write_scalar_fast(exec_memory *memory,
                                                        size_t address,
                                                        uint64_t bits,
                                                        uint32_t width,
                                                        exec_error *err) {
    size_t in_page = address & (EXEC_PAGE_SIZE - 1u);
    uint64_t page = (uint64_t)address >> 16;
    if (in_page + width <= EXEC_PAGE_SIZE &&
        (memory->page_protection[page] & EXEC_MEMORY_PROT_WRITE) ==
            EXEC_MEMORY_PROT_WRITE) {
        exec_memory_page *pg = memory->page_data[page];
        if (pg && (pg->refs <= 1 || pg->shared)) {
            if ((!(memory->fast_access_mask & EXEC_MEMORY_PROT_WRITE) ||
                 (uint64_t)(page - memory->fast_exclude_first_page) <
                     memory->fast_exclude_page_count) &&
                memory->access_check) {
                exec_status status = (exec_status)memory->access_check(
                    memory, address, width, EXEC_MEMORY_PROT_WRITE,
                    memory->access_check_context, err);
                if (status != EXEC_OK) return status;
            }
            exec_write_le_bytes(pg->bytes + in_page, bits, width);
            pg->dirty = 1;
            return EXEC_OK;
        }
    }
    uint8_t bytes[8];
    store_le(bytes, 0, bits, width);
    return exec_memory_write(memory, address, bytes, width, err);
}

exec_status exec_memory_instruction(waste_exec_context *context,
                                    const exec_instr *instruction,
                                    exec_error *error);
exec_status exec_atomic_instruction(waste_exec_context *, const exec_instr *, exec_error *);
exec_status exec_memory_bulk(waste_exec_context *context,
                             const exec_instr *instruction,
                             uint32_t subopcode, exec_error *error);
exec_status exec_fast_memory_grow(waste_exec_engine *engine,
                                  uint32_t memory_index,
                                  uint64_t *sp_top,
                                  exec_error *error);
exec_status exec_fast_memory_bulk(waste_exec_engine *engine,
                                  const exec_fast_op *op,
                                  uint64_t **sp_inout,
                                  exec_error *error);
exec_status exec_fast_atomic_slow(waste_exec_engine *engine,
                                  const exec_fast_op *op,
                                  uint64_t **sp_inout,
                                  exec_error *error);
int exec_fast_analyze_controls(const waste_exec_engine *eng,
                               const exec_func *func,
                               uint32_t stop_pc,
                               exec_fast_op *fast_out,
                               exec_fast_branch_target *targets_out,
                               uint32_t target_cap,
                               exec_control *controls_out,
                               int *control_top_out);
exec_status exec_table_get_set(waste_exec_context *context,
                               const exec_instr *instruction,
                               exec_error *error);
exec_status exec_table_bulk(waste_exec_context *context,
                            const exec_instr *instruction,
                            uint32_t subopcode, exec_error *error);

wasm_valtype reference_dynamic_type(const wasm_value *value);
void set_reference_dynamic_type(wasm_value *value,
                                wasm_valtype dynamic_type);
wasm_value default_value(wasm_valtype type);
exec_gc_object *gc_object(waste_exec_engine *engine,
                          const wasm_value *value);
int gc_allocate(waste_exec_engine *engine, wast_type_kind kind,
                uint32_t type_index, uint32_t length,
                wasm_value *out, exec_error *error);
int reference_matches_heap(waste_exec_engine *engine,
                           const wasm_value *value,
                           int32_t heap_type, int nullable);
wasm_value packed_field_value(wasm_value value, uint8_t packed);
int gc_push(exec_stack *stack, wasm_value value, exec_error *error);
int is_exnref_value(const wasm_value *value);
waste_exec_engine *exception_owner_raw(const wasm_value *value);
void set_exception_owner(wasm_value *value, waste_exec_engine *owner);
waste_exec_engine *exception_owner(waste_exec_engine *engine,
                                   const wasm_value *value);
exec_exception_object *exception_object(waste_exec_engine *engine,
                                        const wasm_value *value);
int handle_exception(waste_exec_context *ctx,
                     const exec_tag *tag, uint32_t tag_identity, const wasm_value *payload,
                     int payload_count, waste_exec_engine *source_owner,
                     uint32_t source_reference);

int exec_standard_simd_integer(uint32_t operation, uint32_t lane_index,
                               const wasm_v128 *immediate,
                               exec_stack *stack, exec_error *error);
int exec_standard_simd_float(uint32_t operation, exec_stack *stack,
                             exec_error *error);
int simd_pop(exec_stack *stack, wasm_value *value);
wasm_value simd_zero(void);
void simd_set_lane(wasm_value *value, uint32_t lane, uint32_t width,
                   uint64_t bits);
wasm_value exec_i8x16_laneselect(wasm_value a, wasm_value b, wasm_value c);
wasm_value exec_bitselect(wasm_value a, wasm_value b, wasm_value c);
wasm_value exec_i8x16_relaxed_swizzle(wasm_value a, wasm_value b);
wasm_value exec_i8x16_eq(wasm_value a, wasm_value b);
wasm_value exec_i16x8_eq(wasm_value a, wasm_value b);
wasm_value exec_i32x4_eq(wasm_value a, wasm_value b);
wasm_value exec_i64x2_eq(wasm_value a, wasm_value b);
wasm_value exec_f32x4_eq(wasm_value a, wasm_value b);
wasm_value exec_f64x2_eq(wasm_value a, wasm_value b);
wasm_value exec_f32x4_relaxed_min(wasm_value a, wasm_value b);
wasm_value exec_f32x4_relaxed_max(wasm_value a, wasm_value b);
wasm_value exec_f64x2_relaxed_min(wasm_value a, wasm_value b);
wasm_value exec_f64x2_relaxed_max(wasm_value a, wasm_value b);
wasm_value exec_f32x4_relaxed_madd(wasm_value a, wasm_value b,
                                    wasm_value c);
wasm_value exec_f32x4_relaxed_nmadd(wasm_value a, wasm_value b,
                                     wasm_value c);
wasm_value exec_f64x2_relaxed_madd(wasm_value a, wasm_value b,
                                    wasm_value c);
wasm_value exec_f64x2_relaxed_nmadd(wasm_value a, wasm_value b,
                                     wasm_value c);
wasm_value exec_i32x4_relaxed_trunc_f32x4_s(wasm_value a);
wasm_value exec_i32x4_relaxed_trunc_f32x4_u(wasm_value a);
wasm_value exec_i32x4_relaxed_trunc_f64x2_s_zero(wasm_value a);
wasm_value exec_i32x4_relaxed_trunc_f64x2_u_zero(wasm_value a);
wasm_value exec_i16x8_relaxed_q15mulr_s(wasm_value a, wasm_value b);
wasm_value exec_i16x8_relaxed_dot_i8x16_i7x16_s(wasm_value a,
                                                 wasm_value b);
wasm_value exec_i32x4_relaxed_dot_i8x16_i7x16_add_s(
    wasm_value a, wasm_value b, wasm_value c);
int exec_gc_instruction(waste_exec_engine *engine,
                        const exec_instr *instruction,
                        exec_stack *stack, exec_error *error);
exec_status exec_sat_trunc(uint32_t subopcode, exec_stack *stack,
                           exec_error *error);
uint32_t trunc_sat_i32_s_f32(float value);
uint32_t trunc_sat_i32_u_f32(float value);
uint32_t trunc_sat_i32_s_f64(double value);
uint32_t trunc_sat_i32_u_f64(double value);
uint64_t trunc_sat_i64_s_f32(float value);
uint64_t trunc_sat_i64_u_f32(float value);
uint64_t trunc_sat_i64_s_f64(double value);
uint64_t trunc_sat_i64_u_f64(double value);

void runtime_free_jump_snapshots(waste_exec_engine *engine);

void exec_continuation_init(exec_continuation *continuation);
exec_status exec_continuation_capture(waste_exec_engine *engine,
                                      exec_continuation *continuation,
                                      exec_error *error);
exec_status exec_clone_engine(const waste_exec_engine *source,
                              waste_exec_engine **clone_out,
                              exec_error *error);
exec_status exec_clone_engine_bind(waste_exec_engine *clone,
                                   const exec_clone_binding *bindings,
                                   uint32_t binding_count,
                                   exec_error *error);
waste_exec_engine *exec_clone_resolve(const waste_exec_engine *caller,
                                      const waste_exec_engine *source);
static inline waste_exec_engine *exec_clone_resolve_fast(const waste_exec_engine *caller,
                                                         const waste_exec_engine *source) {
    if (!caller || !source || !caller->clone_binding_count)
        return (waste_exec_engine *)source;
    return exec_clone_resolve(caller, source);
}
exec_status exec_continuation_restore(exec_continuation *continuation,
                                      exec_error *error);
exec_status exec_continuation_resume(exec_continuation *continuation,
                                     waste_exec_engine *engine, int owner_pid,
                                     exec_yield_reason reason,
                                     exec_error *error);
void exec_continuation_describe(exec_continuation *continuation,
                                waste_exec_engine *engine,
                                uint32_t root_func_idx,
                                const wasm_value *root_args, int root_arg_count,
                                exec_yield_reason reason, int owner_pid,
                                uint64_t generation);
void exec_continuation_pin_image(exec_continuation *continuation,
                                 struct native_process_image *image);
void exec_continuation_destroy(exec_continuation *continuation);

#endif
