#ifndef WASTE_RUNTIME_ENGINE_INTERNAL_H
#define WASTE_RUNTIME_ENGINE_INTERNAL_H

#include "wat/types.h"
#include "wasm/module.h"
#include "lib/include/select.h"
#include "lib/include/resource.h"
#include <stddef.h>

typedef struct waste_exec_engine waste_exec_engine;
typedef struct exec_error exec_error;
typedef struct exec_tag exec_tag;
typedef struct exec_memory exec_memory;
typedef struct exec_clone_binding {
    const waste_exec_engine *source;
    waste_exec_engine *clone;
} exec_clone_binding;

typedef enum {
    EXEC_OK = 0,
    EXEC_ERROR_FORMAT,
    EXEC_ERROR_UNSUPPORTED,
    EXEC_ERROR_TRAP,
    EXEC_ERROR_EXCEPTION,
    EXEC_ERROR_NOT_FOUND,
    /* Internal non-local control transfer.  Embedders should never manufacture
     * this status; it is consumed by an active interpreted frame. */
    EXEC_ERROR_LONGJMP,
    /* Guest process termination.  Script runners may accept this for a bare
     * invocation while still keeping it distinct from a normal Wasm return. */
    EXEC_ERROR_EXIT,
    /* Host import requested a yield; interpreter frames are saved on the engine
     * for resume.  POSIX read and descriptor waits use this path. */
    EXEC_YIELD,
    /* Runtime execution policy stopped the session; never a guest trap. */
    EXEC_ERROR_INTERRUPTED,
    /* Host allocation failed; distinct from a guest Wasm trap. */
    EXEC_ERROR_RESOURCE,
} exec_status;

typedef enum {
    EXEC_STOP_NONE = 0,
    EXEC_STOP_TIMEOUT,
    EXEC_STOP_CANCELLED,
    EXEC_STOP_RESOURCE
} exec_stop_reason;

/* Borrowed per-session policy. Clones/providers share its instruction counter,
 * not a platform clock or signal handler. poll runs only at bounded safepoints. */
typedef struct {
    exec_stop_reason (*poll)(void *);
    void *context;
    /* Engine-owned process termination, separate from host cancellation. */
    int (*signal_poll)(void *);
    /* Caught process signals run at the same bounded opcode safepoint with
     * live evaluator frames, through the ordinary synchronous handler path. */
    exec_status (*signal_deliver)(void *, const waste_exec_engine *, exec_error *);
    /* Checkpoints copy the active process mask, never a host signal mask. */
    int (*signal_mask_get)(void *, posix_sigset *);
    int (*signal_mask_set)(void *, const posix_sigset *);
    void *signal_context;
    uint32_t remaining;
    /* Synchronous callbacks cannot publish a second suspended invocation. */
    uint32_t synchronous_callbacks;
    exec_stop_reason stopped;
    /* Cooperative pump: when non-zero, the dispatch-loop safepoint checks
     * the provided clock; if `pump_quantum_ns` has elapsed since the last
     * pump point, the loop saves a yield frame and returns EXEC_YIELD with
     * reason EXEC_YIELD_PUMP so the embedder can drain its event loop. */
    uint64_t pump_quantum_ns;
    uint64_t last_pump_ns;
    uint64_t (*pump_clock_now)(void *);
    void *pump_clock_context;
    waste_resource_budget *resources;
    /* Compare/enqueue and wake operations use the engine-owned scheduler. */
    exec_status (*atomic_wait)(void *, const waste_exec_engine *, exec_memory *,
        uint64_t, uint64_t, uint32_t, int64_t, uint32_t *, exec_error *);
    exec_status (*atomic_notify)(void *, exec_memory *, uint64_t, uint32_t,
        uint32_t *, exec_error *);
    void (*atomic_memory_invalidated)(void *, exec_memory *, uint64_t, uint64_t);
    void (*scalar_result_invalidated)(void *, exec_memory *, uint64_t, uint64_t);
    void *atomic_context;
    exec_status (*stack_check)(void *, const waste_exec_engine *, uint32_t, exec_error *);
    void *stack_context;
    uint8_t fast_stack_bounds_valid;
    uint32_t fast_stack_low;
    uint32_t fast_stack_high;
    /* Libc mutation scopes defer peer threads and caught handlers, while
     * ordinary pump/cancellation/resource checks remain enabled. */
    int (*mutation_active)(void *);
    void *mutation_context;
    int (*engine_valid)(void *, const waste_exec_engine *, const waste_exec_engine *);
    void *engine_context;
    /* Sandbox-owned exception IDs never rewind on unload, fork or checkpoint.
     * A recycled engine allocation must not revive an escaped stale exnref. */
    uint32_t exception_reference_cursor;
} exec_execution_control;

static inline int exec_mutation_active(exec_execution_control *control) {
    return control && control->mutation_active &&
        control->mutation_active(control->mutation_context);
}


typedef enum {
    EXEC_MEMORY_FAULT_NONE = 0,
    EXEC_MEMORY_FAULT_OUT_OF_RANGE,
    EXEC_MEMORY_FAULT_UNMAPPED,
    EXEC_MEMORY_FAULT_PROTECTION,
    EXEC_MEMORY_FAULT_FILE_TRUNCATED,
    EXEC_MEMORY_FAULT_STACK
} exec_memory_fault_kind;

typedef enum {
    EXEC_YIELD_NONE = 0,
    EXEC_YIELD_READ,
    EXEC_YIELD_SELECT,
    /* Internal process transition. Browser drivers consume this without
     * returning to JavaScript, because no external I/O is pending. */
    EXEC_YIELD_FORK,
    /* Internal executable-image transition. The C process driver consumes
     * this after the caller's path/argv/envp have been copied into owned
     * storage; it is never exposed as browser I/O. */
    EXEC_YIELD_EXEC,
    /* Guest requested a browser-side host I/O operation (file upload or
     * download dialog).  The worker inspects the pending request, messages
     * the main thread, and resumes once the user completes or cancels. */
    EXEC_YIELD_HOST_IO,
    /* Cooperative pump yield emitted at a dispatch-loop safepoint or an
     * admitted guest scheduler yield. Lets the embedder drain its event
     * loop (process cancel messages, user input) and resume via the normal
     * yield_frames path. The selected guest thread remains runnable. */
    EXEC_YIELD_PUMP,
    /* Engine scheduler wait; never exposed as platform I/O. */
    EXEC_YIELD_WAITPID,
    /* Internal thread lifecycle transitions, consumed by the shared driver. */
    EXEC_YIELD_THREAD_JOIN,
    EXEC_YIELD_THREAD_EXIT,
    EXEC_YIELD_ATOMIC_WAIT,
    EXEC_YIELD_THREAD_CREATE,
    /* No guest timer or external descriptor can make progress. Retain the
     * continuations while the host waits for control/signal/cancellation. */
    EXEC_YIELD_PARK,
    /* Internal once/fork admission barrier, mapped to PARK/SELECT by driver. */
    EXEC_YIELD_ONCE,
    /* Owned spawn request; the driver prepares a fresh child after C returns. */
    EXEC_YIELD_SPAWN,
} exec_yield_reason;

struct exec_error {
    exec_status status;
    char message[256];
    /* An exception is a distinct execution result, not a trap.  Keep its
     * tag identity and payload here so it can cross ordinary and imported
     * calls until a surrounding try_table handles it. */
    const exec_tag *exception_tag;
    uint32_t exception_tag_identity;
    wasm_value exception_payload[WAST_MAX_PARAMS];
    int exception_payload_count;
    waste_exec_engine *exception_owner;
    uint32_t exception_ref;
    waste_exec_engine *jump_owner;
    uint32_t jump_environment;
    int32_t jump_value;
    int32_t exit_code;
    int signal;
    exec_memory_fault_kind memory_fault;
    uint64_t memory_fault_address;
    size_t memory_fault_length;
    uint8_t memory_fault_access;
    exec_yield_reason yield_reason;
};

exec_status exec_execution_check(exec_execution_control *control,
                                  exec_error *error);

typedef exec_status (*exec_host_func)(void *host_data,
                                      const wasm_value *args, int arg_count,
                                      wasm_value *results, int *result_count,
                                      exec_error *error,
                                      const waste_exec_engine *caller);

typedef enum {
    EXEC_HOST_CONTROL_NONE = 0,
    EXEC_HOST_CONTROL_SIGSETJMP,
    EXEC_HOST_CONTROL_SIGLONGJMP,
    EXEC_HOST_CONTROL_EXIT,
    EXEC_HOST_CONTROL_GUEST_CALL,
    EXEC_HOST_CONTROL_MUTATION_SAFE,
    /* A yielding import with engine-owned request state keyed by activation. */
    EXEC_HOST_CONTROL_STATEFUL_CALL,
    /* A successful () -> i32 zero result yields once before returning it. */
    EXEC_HOST_CONTROL_YIELD,
} exec_host_control;

/* Optional immutable scalar ABI contract for an engine-owned host import.
 * Indexed reference types require an owning Wasm type instead. */
typedef struct {
    const wasm_valtype *params, *results;
    uint32_t param_count, result_count;
} exec_scalar_signature;

typedef struct {
    const char *module;
    const char *name;
    exec_host_func function;
    void *host_data;
    const waste_exec_engine *type_owner;
    uint32_t type_index;
    uint8_t has_wasm_type;
    exec_host_control control;
    const exec_scalar_signature *scalar_signature;
} exec_host_import;

typedef struct {
    wasm_value value;
    uint8_t mutable_;
    const waste_exec_engine *type_owner; /* engine owning the value type (for TYPE_REF) */
} exec_global;

typedef struct exec_memory_page {
    uint8_t *bytes;
    uint32_t refs;
    uint8_t shared;
    uint8_t dirty;
    waste_resource_budget *resources;
    /* The remaining owner may retire its backing when external users leave.
     * Called after a release leaves one reference; it may free this page. */
    void (*on_idle)(void *, void *);
    void *idle_context;
} exec_memory_page;

typedef int (*exec_memory_access_check)(
    const exec_memory *memory, uint64_t offset, size_t length,
    uint8_t access, void *context, void *error);

typedef int (*exec_memory_limit_check)(
    const exec_memory *memory, uint64_t new_linear_pages,
    uint64_t added_virtual_pages, uint64_t added_resident_pages,
    void *context);

typedef struct {
    uint64_t first_page;
    uint64_t page_count;
    uint8_t protection;
    uint8_t flags;
} exec_memory_mapping;

struct exec_memory {
    exec_execution_control *atomic_control;
    waste_resource_budget *resources;
    /* A NULL page is an in-bounds, zero-filled page until first write. */
    exec_memory_page **page_data;
    uint8_t *page_protection;
    exec_memory_mapping *mappings;
    uint32_t mapping_count;
    uint32_t mapping_capacity;
    uint64_t pages;
    uint64_t linear_pages;
    uint64_t max_pages;
    uint64_t virtual_max_pages;
    uint8_t has_max;
    uint8_t is_64;
    uint8_t is_shared;
    uint8_t process_virtual_memory;
    uint8_t fast_access_mask;
    uint64_t fast_exclude_first_page;
    uint64_t fast_exclude_page_count;
    exec_memory_access_check access_check;
    void *access_check_context;
    exec_memory_limit_check limit_check;
    void *limit_check_context;
    uint64_t fast_byte_limit;
    uint64_t fast_cache_epoch;
};

/* A single slot in a table: tracks the owning engine and its local function index.
 * owner==NULL means the slot is uninitialized (null reference). */
typedef struct {
    waste_exec_engine *owner;
    uint32_t func_idx;
    wasm_valtype type;
    wasm_valtype dynamic_type;
} exec_table_element;

typedef struct {
    exec_table_element *elements;
    uint64_t size;
    uint64_t max_size;
    uint8_t has_max;
    uint8_t is_64;
    wasm_valtype element_type;
    const waste_exec_engine *type_owner;
} exec_table;

struct exec_tag {
    const waste_exec_engine *type_owner;
    uint32_t type_index;
    uint32_t identity;
};

typedef struct {
    const char *module;
    const char *name;
    exec_global *global;
} exec_global_import;

typedef struct {
    const char *module;
    const char *name;
    exec_memory *memory;
} exec_memory_import;

typedef struct {
    const char *module;
    const char *name;
    exec_table *table;
} exec_table_import;

typedef struct {
    const char *module;
    const char *name;
    exec_tag *tag;
} exec_tag_import;

typedef struct {
    const exec_host_import *functions;
    size_t function_count;
    const exec_global_import *globals;
    size_t global_count;
    const exec_memory_import *memories;
    size_t memory_count;
    const exec_table_import *tables;
    size_t table_count;
    const exec_tag_import *tags;
    size_t tag_count;
    exec_execution_control *execution_control;
    /* The DSO loader owns start execution after linking and registration. */
    uint8_t defer_start;
    /* Record undo state before active segments change borrowed objects. */
    void *segment_context;
    exec_status (*before_data)(void *, exec_memory *, uint64_t, size_t, exec_error *);
    exec_status (*before_elements)(void *, exec_table *, exec_error *);
} exec_imports;

/*
 * Load a binary Wasm module supported by the developing C executor.
 * On success, *engine_out is set and EXEC_OK returned.
 * On failure, error is populated and NULL engine returned.
 */
exec_status exec_load(const uint8_t *bytes, size_t size,
                      waste_exec_engine **engine_out, exec_error *error);

exec_status exec_load_with_imports(const uint8_t *bytes, size_t size,
                                   const exec_imports *imports,
                                   waste_exec_engine **engine_out,
                                   exec_error *error);

/* Load using import declarations already decoded from the same byte buffer.
 * This is the linker path; it prevents section 2 from being decoded twice. */
exec_status exec_load_decoded_with_imports(
    const uint8_t *bytes, size_t size, const wasm_module *module,
    const exec_imports *imports, waste_exec_engine **engine_out,
    exec_error *error);

/* Decode-only sizing: no binding, validation, instantiation or execution.
 * Completed bodies are released immediately. Other section contents are not
 * validated. This never returns an executable engine or changes load limits. */
typedef struct {
    uint32_t defined_functions, imported_functions, measured_functions;
    uint32_t largest_function;
    uint64_t instructions, instruction_bytes, local_bytes, payload_bytes;
    uint64_t encoded_instruction_bytes, peak_function_buffer_bytes;
    uint64_t metadata_bytes;
} exec_module_footprint;
exec_status exec_measure_module(const wasm_module *module,
                               exec_module_footprint *footprint,
                               exec_error *error);
/* Validate every body and release it immediately. Imports use inert functions
 * and private placeholder objects. Private module objects may be
 * initialized, but no guest function runs and no executable engine escapes. */
exec_status exec_validate_functions_streamed(const wasm_module *module,
                                           exec_module_footprint *footprint,
                                           exec_error *error);
/* Run a caller's declaration checks against the analysis instance before its
 * private objects are discarded. The inspector must not retain the instance. */
exec_status exec_validate_module_streamed(const wasm_module *module,
        exec_status (*inspect)(const waste_exec_engine *, exec_error *),
        exec_error *error);

/*
 * Exported extern pointers are stable for the lifetime of their owning engine.
 * They may be passed directly in exec_imports to another engine. Consumers must
 * be destroyed before the engine that owns a shared extern.
 */

exec_status exec_fail(exec_error *error, exec_status status,
                      const char *message);
void exec_free(waste_exec_engine *engine);
int exec_retain(waste_exec_engine *engine);

/* Find an exported function by name -> function index */
exec_status exec_find_export(const waste_exec_engine *engine,
                             const char *name, uint32_t *func_idx,
                             exec_error *error);

exec_status exec_get_func_type_index(const waste_exec_engine *engine,
                                     uint32_t func_idx, uint32_t *type_index,
                                     exec_error *error);

exec_status exec_find_export_global(const waste_exec_engine *engine,
                                    const char *name, exec_global **global,
                                    exec_error *error);
exec_status exec_find_export_memory(const waste_exec_engine *engine,
                                    const char *name, exec_memory **memory,
                                    exec_error *error);
exec_status exec_find_export_table(const waste_exec_engine *engine,
                                   const char *name, exec_table **table,
                                   exec_error *error);
exec_status exec_find_export_tag(const waste_exec_engine *engine,
                                 const char *name, exec_tag **tag,
                                 exec_error *error);

/*
 * Invoke a function with given arguments and collect results.
 * args/results are wasm_value arrays.
 */
exec_status exec_invoke(waste_exec_engine *engine,
                        uint32_t func_idx,
                        const wasm_value *args, int arg_count,
                        wasm_value *results, int *result_count,
                        exec_error *error);

#endif /* WASTE_RUNTIME_ENGINE_INTERNAL_H */
