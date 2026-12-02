#ifndef WASTE_RUNTIME_STORE_H
#define WASTE_RUNTIME_STORE_H

#include "runtime_internal.h"
#include "wat/types.h"
#include "lib/include/kernel.h"
#include <stddef.h>

typedef struct {
    waste_exec_engine *engine;
    uint32_t func_idx;
    char module[WAST_MAX_EXPORT_NAME];
    char name[WAST_MAX_EXPORT_NAME];
} native_linked_func;

typedef struct native_call_block {
    native_linked_func *calls;
    /* Loader-created GOT globals are borrowed by instantiated/cloned engines,
     * just like call bindings. Keep their storage until store teardown. */
    exec_global *got_globals;
    struct native_call_block *next;
} native_call_block;

typedef struct {
    waste_exec_engine *engine;
    const wast_module *module;
    char id[WAST_MAX_EXPORT_NAME];
    char registered[WAST_MAX_EXPORT_NAME];
    int owner_pid; /* Zero for shared definitions; WAST commands belong to a PID. */
} native_linked_module;

typedef struct {
    native_linked_module *modules;
    int module_count;
    int module_capacity;
    native_call_block *call_blocks;
    waste_exec_engine **orphan_engines;
    int orphan_count;
    int orphan_capacity;
} native_module_registry;

/* Fork snapshots the names while retaining canonical providers and their call
 * bindings. Runtime engines are still cloned by the process graph boundary. */
typedef struct native_process_namespace {
    native_module_registry registry;
    struct native_process_namespace *parent;
    waste_exec_engine *source_root;
    uint32_t references;
} native_process_namespace;

typedef struct native_exec_preparation native_exec_preparation;
typedef struct native_spawn_request native_spawn_request;

#define NATIVE_PROCESS_MAX 16
#define NATIVE_EXEC_PATH_MAX VFS_PATH_MAX_BYTES
#define NATIVE_EXEC_ARG_MAX (PROCESS_EXEC_MAX_ARGS + 1)
#define NATIVE_EXEC_ENV_MAX (PROCESS_EXEC_MAX_ENV + 1)
#define NATIVE_EXEC_INTERPRETER_MAX 4u

typedef enum {
    NATIVE_EXEC_HANDLER_NONE = 0,
    NATIVE_EXEC_HANDLER_WAST = 1
} native_exec_handler_kind;

typedef struct native_process_image native_process_image;

typedef enum {
    NATIVE_EXEC_FORMAT_AUTO = 0,
    NATIVE_EXEC_FORMAT_WASM,
    NATIVE_EXEC_FORMAT_WAT
} native_exec_format;

/* Immutable executable metadata. Bytes are owned by the store registry and
 * remain valid while any process image is instantiated from this entry. */
typedef struct {
    char path[NATIVE_EXEC_PATH_MAX];
    uint8_t *bytes;
    size_t size;
    uint32_t abi_version;
    uint32_t mode;
    char entry[WAST_MAX_EXPORT_NAME];
    uint8_t validated;
} native_executable;

/* Owned copy of an execve request. No guest pointer may cross the import
 * boundary or survive a yield. */
typedef struct {
    char path[NATIVE_EXEC_PATH_MAX];
    char *argv[NATIVE_EXEC_ARG_MAX];
    uint32_t argc;
    char *envp[NATIVE_EXEC_ENV_MAX];
    uint32_t envc;
    int pid;
    int failure_errno;
    /* Explicit first-image interpretation; guest execve leaves these zero. */
    char entry[WAST_MAX_EXPORT_NAME];
    uint8_t format;
    uint8_t readable_input;
    uint8_t active;
    uint8_t interpreter_depth;
    uint8_t handler_kind;
    uint8_t handler_verbose;
    uint8_t *handler_bytes;
    size_t handler_size;
    native_exec_preparation *preparation;
} native_exec_request;

struct native_process_image {
    waste_exec_engine *engine;
    uint32_t entry_func;
    char path[NATIVE_EXEC_PATH_MAX];
    int pid;
    char cwd[POSIX_PATH_NODE_NAME_MAX];
    char *argv[NATIVE_EXEC_ARG_MAX];
    uint32_t argc;
    char *envp[NATIVE_EXEC_ENV_MAX];
    uint32_t envc;
    uint32_t startup_ptr;
    uint32_t startup_size;
    uint8_t runtime_initialized;
    uint8_t tls_prepared, startup_deferred;
    uint32_t references;
    uint32_t checkpoint_pins;
    native_exec_preparation *preparation;
};

typedef enum {
    NATIVE_PROCESS_RUNNABLE = 0,
    NATIVE_PROCESS_BROWSER_BLOCKED,
    NATIVE_PROCESS_WAIT_BLOCKED,
    NATIVE_PROCESS_EXITED
} native_process_run_state;

typedef enum {
    NATIVE_PROCESS_TRANSITION_NONE = 0,
    NATIVE_PROCESS_TRANSITION_EXEC,
    NATIVE_PROCESS_TRANSITION_EXIT,
    NATIVE_PROCESS_TRANSITION_WAKE
} native_process_transition;

typedef enum {
    NATIVE_PROCESS_HANDLER_NONE = 0,
    NATIVE_PROCESS_HANDLER_WAST = 1
} native_process_handler_kind;

typedef void (*native_process_handler_context_destroy)(void *context);
typedef exec_status (*native_process_handler_step)(
    const uint8_t *source, size_t source_size, size_t offset, unsigned line,
    size_t *next_offset, unsigned *next_line, void *context);

/* Process-owned non-Wasm execution state. The source buffer and cursor are
 * deliberately separate from native_process_image: a WAST handler may load
 * several modules and resume between commands. */
typedef struct {
    native_process_handler_kind kind;
    uint8_t *source;
    size_t source_size;
    size_t stream_offset;
    unsigned stream_line;
    void *context;
    native_process_handler_context_destroy destroy_context;
    exec_status status;
    int exit_code;
    exec_yield_reason wait_reason;
    int verbose;
} native_process_handler;

typedef struct native_store_checkpoint native_store_checkpoint;

typedef struct {
    uint64_t address;
    uint64_t length;
    uint64_t file_offset;
    posix_file_object *file_object;
    uint8_t shared;
    uint8_t writable;
} native_process_file_mapping;

typedef enum {
    NATIVE_PROCESS_REGION_MODULE = 1,
    NATIVE_PROCESS_REGION_STACK,
    NATIVE_PROCESS_REGION_STARTUP,
    NATIVE_PROCESS_REGION_BRK,
    NATIVE_PROCESS_REGION_MAPPING,
    NATIVE_PROCESS_REGION_GUARD,
    NATIVE_PROCESS_REGION_LIBRARY,
    NATIVE_PROCESS_REGION_THREAD
} native_process_region_kind;

typedef struct {
    uint64_t first_page;
    uint64_t page_count;
    native_process_region_kind kind;
} native_process_region;

#define NATIVE_LOADED_LIBRARY_MAX 32
#define NATIVE_DL_MAIN_HANDLE 0x7fffffffu

/* Dynamically loaded shared library instance.  The engine owns the
 * instantiated PIC module; memory_base and table_base record the offsets
 * assigned by the loader so that dlsym can compute addresses. */
typedef struct {
    char name[WAST_MAX_EXPORT_NAME];
    char path[NATIVE_EXEC_PATH_MAX];
    waste_exec_engine *engine;
    uint32_t memory_base;
    uint32_t table_base;
    uint32_t memory_size;
    uint32_t table_size;
    uint32_t ref_count;
    uint8_t executable_owner; /* one reference held until process image retirement */
    /* Stable retained slots. The prefix contains declared search dependencies;
     * the remaining slots retain interposition providers without exposing them
     * through this handle or promoting their namespace. */
    uint32_t dependency_handles[NATIVE_LOADED_LIBRARY_MAX];
    uint8_t dependency_count, scope_dependency_count;
    uint8_t initialized, unloading, initializing, failed, global_scope;
    uint8_t global_requested; /* commit the group's visibility after initialization */
    /* Nonzero global publication order, independent of dependency load order.
     * New group members append breadth-first; already-global owners keep rank.
     * Fork copies this process-private metadata with the stable owner slots. */
    uint32_t global_order;
    /* A guest dlopen activation may suspend while its own initializer waits.
     * The stateful import identity owns the resumable hook stage; other
     * activations cannot mistake an in-progress publication for a completed
     * handle. */
    uint8_t initialization_stage, start_pending, staged;
    uint32_t initializer_depth;
    uint64_t initializer_tid, initializer_token;
    waste_exec_engine *initializer_caller;
    /* Final dlclose may suspend inside guest destructor code. Keep its
     * stateful caller identity separate from constructor ownership. */
    uint32_t unloader_depth;
    uint64_t unloader_tid, unloader_token;
    waste_exec_engine *unloader_caller;
    uint8_t unload_stage;
    uint8_t unload_dependency_cursor;
    uint8_t unload_abandoned, unload_user_release, unload_skip_destructor;
    /* A cyclic retention component keeps every member published until all
     * hooks finish. Stable handles and cursors survive explicit returns from
     * yielding destructors; only the root owns the ordered journal. */
    uint32_t unload_group_root;
    uint32_t unload_group_handles[NATIVE_LOADED_LIBRARY_MAX];
    uint8_t unload_group_count, unload_group_cursor, unload_group_stage;
} native_loaded_library;

/* Stable library slot rather than an engine pointer: fork can copy this
 * process-owned lifetime interest without borrowing the parent's graph. */
enum {
    NATIVE_CALLBACK_EXIT = 1,
    NATIVE_CALLBACK_UNLOAD_SCOPE = 2,
    NATIVE_CALLBACK_PUBLISHED = 4,
    NATIVE_CALLBACK_RUNNING = 8
};
typedef struct { uint32_t id, library, dso_library, flags; } native_callback_pin;

/* Metadata extracted from the wasm dylink.0 custom section.  Tells the
 * loader how much shared memory and table space a PIC module requires. */
typedef struct {
    uint32_t memory_size;
    uint32_t memory_alignment;  /* log2 */
    uint32_t table_size;
    uint32_t table_alignment;   /* log2 */
    /* Borrowed slices of the parsed module bytes, never NUL-terminated.
     * The caller must keep that source alive while using these entries. */
    const uint8_t *needed_names[NATIVE_LOADED_LIBRARY_MAX];
    uint32_t needed_lengths[NATIVE_LOADED_LIBRARY_MAX];
    uint32_t needed_count;
    uint8_t target_wasm64;
} native_dylink_info;

typedef struct native_library_group_plan native_library_group_plan;

/* Transient context used during PIC module loading.  Set on the store
 * before calling native_load_module so the import resolver can provide
 * __memory_base, __table_base, and __stack_pointer globals. */
typedef struct {
    exec_global memory_base_global;
    exec_global table_base_global;
    exec_global *stack_pointer;     /* points to the main module's stack pointer */
    uint32_t *dependency_handles;   /* transient current-load dependency list */
    uint8_t *dependency_count;
    uint8_t scope_dependency_count; /* fixed prefix, never enlarged by bindings */
    uint8_t active;
} native_library_load_context;

typedef struct {
    waste_exec_engine *caller;
    uint32_t depth, dlopen_flags;
    uint64_t tid, token;
    uint8_t active;
    /* Structured blocker for a plan that overlaps a different activation. */
    char blocked_path[NATIVE_EXEC_PATH_MAX];
} native_library_load_activation;

typedef struct native_process_capsule native_process_capsule;

/* A guest dlopen activation owns a staged group and resumes its hook cursor
 * without rediscovering dependencies or reacquiring provider references. */
typedef struct {
    native_process_capsule *capsule;
    waste_exec_engine *caller;
    char path[NATIVE_EXEC_PATH_MAX];
    /* Original guest flags must match when a yielded activation resumes. */
    uint32_t depth, dlopen_flags;
    uint64_t tid, token;
    native_library_group_plan *plan;
    uint8_t active;
} native_library_load_transaction;

/* A thread owns its invocation and suspended evaluator graph. Engine pointers
 * in that graph borrow the process image/library instances; they do not own
 * another address space. Every current process begins with this record. */
typedef struct {
    waste_exec_engine *engine;
    exec_evaluator_state evaluator;
    /* Borrowed module ABI global and this thread's saved value. Aliased
     * globals have identical values in every slot that names the alias. */
    exec_global *tls_global;
    uint32_t tls_base;
    uint8_t tls_pending;
} native_thread_module;

typedef struct {
    waste_exec_engine *engine;
    uint32_t base;
} native_thread_tls_binding;

#define NATIVE_THREAD_TLS_MAX 256
typedef struct { uint32_t size, alignment; } native_thread_tls_layout;
typedef struct { uint32_t base, size, alignment; } native_thread_tls_allocation;
typedef struct {
    waste_exec_engine *engine;
    exec_global *global;
    uint32_t function, base;
} native_thread_tls_initializer;
typedef struct native_thread_storage {
    struct native_thread_storage *next;
    uint64_t owner_tid, first_page, page_count;
    uint32_t stack_low, stack_high, guard_pages, tls_count;
    waste_exec_engine *tls_owner; /* NULL for combined startup arenas */
    native_thread_tls_allocation tls[];
} native_thread_storage;

enum {
    NATIVE_ATOMIC_IDLE, NATIVE_ATOMIC_WAITING, NATIVE_ATOMIC_NOTIFIED,
    NATIVE_ATOMIC_TIMED_OUT, NATIVE_ATOMIC_INVALID, NATIVE_ATOMIC_CLOCK_FAILED
};

enum { NATIVE_WORD_WAIT_WASM, NATIVE_WORD_WAIT_LIBC, NATIVE_WORD_WAIT_LOADER };
enum { NATIVE_ONCE_WAIT_NONE, NATIVE_ONCE_WAIT_ADMISSION, NATIVE_ONCE_WAIT_FORK };

/* Owned by one thread; copied arguments and target identity survive ordinary
 * return/yield/resume. Fork copies only its caller and remaps engine identity. */
#define NATIVE_SCALAR_CALL_MAX 1024
typedef struct native_scalar_call {
    struct native_scalar_call *next;
    waste_exec_engine *caller, *target;
    uint64_t token;
    uint32_t depth, function, slot, request, count, result_type, result;
    uint8_t entered, abandoned, result_invalid;
    wasm_value arguments[EXEC_MAX_CALL_ARGS];
} native_scalar_call;

typedef struct native_thread_execution {
    uint64_t tid;
    uint32_t mutation_depth;
    uint32_t once_depth;
    uint8_t once_wait_kind;
    native_scalar_call *scalar_calls;
    /* One retained record charge, independent of shared process resources. */
    waste_resource_budget *resources;
    uint32_t root_func_idx;
    wasm_value root_args[WAST_MAX_ARGS];
    int root_arg_count;
    exec_continuation *continuation;
    native_process_run_state state;
    exec_yield_reason wait_reason;
    int wait_pid;
    int pending_result;
    int pending_error;
    uint8_t pending_result_valid;
    uint8_t continuation_valid;
    waste_exec_engine **continuation_engines;
    exec_continuation *continuations;
    uint32_t continuation_count;
    /* The selected thread's evaluator slots are empty: module instances own
     * its live frames. Inactive threads own the frames in these slots. */
    native_thread_module *modules;
    uint32_t module_count;
    uint32_t stack_pointer;
    native_thread_storage *storage; /* borrowed from the process arena list */
    wasm_value return_value;
    uint64_t join_target;
    uint64_t joiner_tid;
    uint8_t detached;
    uint8_t joined;
    uint8_t cancel_pending;
    uint8_t cancel_enabled;
    uint8_t cancel_waiting;
    uint8_t cancellation_exit_pending;
    uint8_t exit_pending;
    /* A terminating thread remains schedulable until its guest dispatcher
     * returns. The saved return_value is published only after this phase. */
    uint8_t finalizing, finalization_reason;
    /* Creation keeps its private candidate ID until TLS is ready. Initializer
     * code runs on the candidate's evaluator graph, never on its creator. */
    uint64_t creating_tid, creator_tid;
    int create_result;
    uint8_t create_pending, create_done, tls_initializing;
    uint8_t tls_main;
    native_spawn_request *spawn;
    /* Pin the user start routine's module while its CRT trampoline is live,
     * including the interval before its first guest activation. */
    waste_exec_engine *routine_owner;
    native_thread_tls_initializer *tls_initializers;
    uint32_t tls_initializer_count, tls_initializer_index;
    /* Bounded one-per-thread language/libc word wait. Memory is borrowed from the
     * process graph, which invalidates waits before mapping/provider release. */
    exec_memory *atomic_memory;
    uint64_t atomic_address, atomic_deadline, atomic_expected;
    uint8_t atomic_state, atomic_width, atomic_has_deadline, atomic_kind, atomic_clock;
    waste_exec_engine *library_wait_caller;
    uint32_t library_wait_depth;
    uint64_t library_wait_token;
    char library_wait_path[NATIVE_EXEC_PATH_MAX];
    char library_wait_dependency[NATIVE_EXEC_PATH_MAX];
    uint8_t library_waiting;
    struct native_thread_execution *next;
} native_thread_execution;

/* An exit already selected by the routine or cancellation cannot be selected
 * again while its cleanup dispatcher is still schedulable. Entry disables
 * cancellation; the termination guard also rejects stale or reenabled bits. */
static inline int native_thread_termination_started(const native_thread_execution *thread) {
    return thread->exit_pending || thread->cancellation_exit_pending || thread->finalizing;
}
static inline int native_thread_cancellation_pending(const native_thread_execution *thread) {
    return thread && thread->state != NATIVE_PROCESS_EXITED &&
        !native_thread_termination_started(thread) && thread->cancel_pending && thread->cancel_enabled;
}

/* Process-owned image, provider and address-space identity. Thread execution
 * state is separate from those shared resources; fork still clones this
 * process graph, whereas future thread creation must retain its identity. */
struct native_process_capsule {
    waste_exec_engine *engine;
    waste_exec_engine *engine_source;
    /* Fork's root clone is not a store module or a linked-provider clone.
     * Retain its owner across exec/handler replacement until capsule teardown;
     * linked table/function bindings can still refer to that original clone. */
    waste_exec_engine *owned_fork_engine;
    native_process_image *image;
    native_process_namespace *namespace;
    /* Loaded namespace identity survives fork's private evaluator clone and
     * later cwd/namespace changes without borrowing the parent's image. */
    char executable_path[NATIVE_EXEC_PATH_MAX];
    uint8_t is_application;
    uint64_t generation;
    native_process_transition pending_transition;
    native_thread_execution initial_thread;
    uint64_t selected_tid;
    uint32_t thread_count;
    uint32_t once_active;
    uint32_t scalar_call_count;
    uint32_t scalar_call_storage;
    native_scalar_call *scalar_spares;
    exec_global *thread_stack_global;
    native_thread_storage *thread_storage;
    native_store_checkpoint *checkpoint;
    waste_exec_engine **linked_engines;
    waste_exec_engine **linked_engine_sources;
    uint32_t linked_engine_count;
    native_process_file_mapping *file_mappings;
    uint32_t file_mapping_count;
    uint32_t file_mapping_capacity;
    native_process_region *regions;
    uint32_t region_count;
    uint32_t region_capacity;
    uint64_t virtual_page_limit;
    posix_kernel *kernel;
    native_process_handler handler;
    native_loaded_library *loaded_libraries;
    uint32_t loaded_library_count;
    uint32_t loaded_library_capacity;
    uint32_t main_library_refs;
    native_callback_pin *callback_pins;
    uint32_t callback_pin_count, callback_pin_capacity;
    /* One process-lifetime dispatcher; exec replaces this binding. */
    waste_exec_engine *thread_finalizer_owner;
    uint32_t thread_finalizer_func;
    uint8_t thread_finalizer_version;
    /* Guest loader hooks can publish irreversible registrations. Preserve the
     * first failure and their code until this image is discarded. */
    exec_error loader_error;
};

struct native_exec_preparation {
    native_process_capsule capsule;
    posix_kernel *kernel;
    int pid;
    uint64_t source_tid, source_generation;
    waste_exec_engine *source_engine;
};

typedef struct {
    int used;
    int pid;
    int ppid;
    int zombie;
    int exit_status;
    /* Never reset by exec or recycle a released ID within this PID. */
    uint32_t last_callback_pin;
    posix_kernel *kernel;
    native_process_capsule capsule;
} native_process;

typedef struct {
    uint32_t operation, mode;
    int fd, source, flags;
    char *path;
} native_spawn_action;

struct native_spawn_request {
    native_exec_request image;
    native_spawn_action *actions;
    uint32_t action_count, flags, output;
    int pgroup, result, completed;
    posix_sigset defaults, mask;
    exec_memory *memory; /* Borrowed from its caller's retained process graph. */
};

void native_spawn_request_destroy(native_spawn_request *);

/* Host function binding returned by a resolver callback. */
typedef struct {
    exec_host_func function;
    void *host_data;
    exec_host_control control;
    /* Select this ABI adapter even when a registered Wasm module exports the
     * same name.  This is for explicit compatibility shims whose signature
     * differs from the module's application ABI. */
    uint8_t prefer_over_module;
    const exec_scalar_signature *scalar_signature;
} native_host_binding;

/* Optional callback for resolving host-provided function imports that no
   registered Wasm module provides (e.g. POSIX stubs in the browser build).
   Returns 1 if resolved, 0 otherwise. */
typedef int (*native_host_resolver)(const char *module, const char *name,
                                     void *context, native_host_binding *out);

struct posix_kernel;
struct guest_posix_platform;

/* Host upload/download yield state.  The upload import copies the destination
 * path on first entry and yields; the host supplies bytes (or cancels) and the
 * resume path writes the file through the kernel.  Download is the mirror. */
typedef enum {
    NATIVE_HOST_IO_NONE = 0,
    NATIVE_HOST_IO_UPLOAD = 1,
    NATIVE_HOST_IO_DOWNLOAD = 2,
    NATIVE_HOST_IO_TEST_SUITE = 3,
    NATIVE_HOST_IO_RENDER_TEST = 4,
    NATIVE_HOST_IO_CLIPBOARD = 5
} native_host_io_kind;

typedef struct {
    int kind;
    char path[POSIX_PATH_NODE_NAME_MAX];
    int path_len;
    uint8_t *data;
    size_t data_len;
    int result;   /* 0 pending, 1 completed, -1 cancelled */
    int verbose;
} native_host_io_state;

typedef struct native_store {
    native_module_registry registry;
    /* Spectest provider (for WAST script conformance tests). */
    exec_memory spectest_memory;
    exec_table spectest_table;
    exec_table spectest_table64;
    exec_global spectest_i32;
    exec_global spectest_i64;
    exec_global spectest_f32;
    exec_global spectest_f64;
    /* Optional host function resolver for imports not satisfied by any
       registered Wasm module. */
    native_host_resolver host_resolver;
    void *host_context;
    /* Borrowed immutable adapter table and sandbox-owned callback context.
     * Their lifetime must enclose this store, including resumed invocations. */
    const struct guest_posix_platform *guest_platform;
    void *guest_platform_data;
    exec_execution_control execution_control;
    /* Per-sandbox POSIX kernel: descriptor table, readiness, and wait state. */
    struct posix_kernel *kernel;
    posix_shm_namespace *shm_namespace;
    int kernel_terminal;
    native_process processes[NATIVE_PROCESS_MAX];
    native_executable *executables;
    uint32_t executable_count;
    uint32_t executable_capacity;
    native_exec_request exec_request;
    int process_count;
    int active_pid;
    int next_pid;
    int fork_child_resume;
    int fork_parent_resume;
    int fork_parent_pid;
    int fork_child_pid;
    int last_wait_pid;
    int last_wait_status;
    /* Transient context for PIC shared library loading.  Set by
     * native_store_load_library before calling native_load_module,
     * then cleared afterward. */
    native_library_load_context library_load_ctx;
    /* Current guest dlopen activation. Nested dlopen calls save/restore this
     * value, and published in-progress libraries copy it before guest hooks. */
    native_library_load_activation library_load_activation;
    native_library_load_transaction library_load_transactions[NATIVE_LOADED_LIBRARY_MAX];
    /* Borrowed only during a synchronous loader call; transactions retain it
     * across explicit yields, never this transient selected-store pointer. */
    native_library_group_plan *library_group_plan;
    /* Synchronous dependency discovery stack. Entries borrow the path strings
     * owned by the active loader calls and are valid only while depth > 0. */
    native_host_io_state host_io;
    int test_suite_enabled; /* runtime opt-in; no nested batch capability */
    int render_test_enabled; /* browser shell opt-in; unavailable in batch/CLI */
    int exec_preparing; /* Synchronous loader view; no process publication. */
} native_store;

/* Legacy language sandboxes use the store registry. An exec namespace hides
 * that registry completely; no old image/provider is an implicit fallback. */
static inline native_module_registry *native_store_process_registry(const native_store *store, int pid) {
    for (int i = 0; i < NATIVE_PROCESS_MAX; i++)
        if (store->processes[i].used && store->processes[i].pid == pid &&
            store->processes[i].capsule.namespace)
            return &store->processes[i].capsule.namespace->registry;
    return (native_module_registry *)&store->registry;
}

static inline native_module_registry *native_store_registry(const native_store *store) {
    return native_store_process_registry(store, store->active_pid);
}

native_process_namespace *native_store_clone_namespace(const native_process_capsule *);
void native_process_namespace_release(native_process_namespace *);
waste_exec_engine *native_store_create_resources(uint32_t pages, uint32_t table_entries,
    waste_resource_budget *, exec_error *);
exec_status native_store_instantiate_replacement(native_store *, native_exec_request *,
    native_process_image **, exec_error *);
void native_exec_preparation_destroy(native_exec_preparation *);
exec_status native_store_initialize_libraries(native_store *, exec_error *);

void native_exec_request_init(native_exec_request *request);
void native_exec_request_destroy(native_exec_request *request);
int native_exec_request_check_limits(const native_exec_request *request);
int native_exec_request_take_handler(native_exec_request *request,
                                     native_exec_handler_kind kind,
                                     uint8_t **bytes_out, size_t *size_out);
void native_process_image_init(native_process_image *image);
exec_status native_process_image_startup_block(native_process_image *,
    const native_exec_request *, native_store *, exec_error *);
void native_process_image_retain(native_process_image *image);
void native_process_image_pin(native_process_image *image);
void native_process_image_unpin(native_process_image *image);
void native_process_image_release(native_process_image *image);
void native_thread_execution_init(native_thread_execution *thread, uint64_t tid);
void native_thread_execution_destroy(native_thread_execution *thread);
native_thread_execution *native_process_capsule_thread(
    native_process_capsule *capsule);
native_thread_execution *native_process_capsule_find_thread(
    native_process_capsule *capsule, uint64_t tid);
void native_process_sync_memory_access_flags(native_process_capsule *capsule);
int native_process_once_fork_waiters(const native_process_capsule *capsule);
void native_process_discard_scalar_calls(native_process_capsule *, native_thread_execution *);
void native_process_prune_scalar_calls(native_process_capsule *, native_thread_execution *);
void native_process_recycle_scalar_call(native_process_capsule *, native_thread_execution *, native_scalar_call *);
void native_store_scalar_invalidate(void *, exec_memory *, uint64_t, uint64_t);
exec_status native_store_call_scalar(native_store *, const waste_exec_engine *, uint32_t, uint32_t,
    wasm_value *, int *, exec_error *);
/* Internal lifecycle APIs include borrowed contexts and engine-owned arenas.
 * Guest pthread entrypoints require their separate public ABI/lifetime work. */
int native_process_capsule_register_thread_engine(
    native_process_capsule *capsule, waste_exec_engine *engine);
int native_process_capsule_register_library_engine(native_process_capsule *, waste_exec_engine *);
int native_store_prepare_library_tls(native_store *, waste_exec_engine *, exec_error *);
exec_status native_store_initialize_library_tls(native_store *, waste_exec_engine *, exec_error *);
int native_process_capsule_thread_engine_busy(native_process_capsule *capsule,
    waste_exec_engine *engine);
void native_process_capsule_forget_thread_engine(native_process_capsule *capsule,
    waste_exec_engine *engine);
int native_store_create_thread(native_store *store, uint32_t function,
    const wasm_value *args, int count, uint32_t stack_pointer,
    uint32_t tls_base, uint64_t *tid_out);
/* Internal prepared-context admission: exactly one binding per distinct TLS
 * global, named through one of its enrolled engines. The caller supplies
 * initialized storage and retains ownership; this API does not initialize it.
 * The legacy helper above accepts only a graph with one aliased TLS base. */
int native_store_create_thread_with_tls(native_store *store, uint32_t function,
    const wasm_value *args, int count, uint32_t stack_pointer,
    const native_thread_tls_binding *tls, uint32_t tls_count, uint64_t *tid_out);
/* Internal process-owned arena preparation. Templates must be initialized by
 * the caller before creation; these APIs do not expose guest pthreads. */
typedef struct {
    uint64_t tid;
    uint32_t flags, stack_low, stack_high, guard_low, guard_bytes, stack_pointer;
} native_thread_info;
int native_store_get_thread_info(native_store *, uint64_t, native_thread_info *);

int native_store_prepare_thread_storage(native_store *, uint32_t stack_bytes,
    uint32_t guard_bytes, const native_thread_tls_layout *, uint32_t tls_count,
    native_thread_storage **out);
int native_store_release_thread_storage(native_store *, native_thread_storage *);
int native_store_create_thread_with_storage(native_store *, uint32_t function,
    const wasm_value *args, int count, native_thread_storage *,
    const native_thread_tls_binding *, uint32_t tls_count, uint64_t *tid_out);
enum { NATIVE_THREAD_CREATE_PENDING = 1 };
/* Retried from one live creation import. PENDING means return through
 * EXEC_YIELD_THREAD_CREATE; zero publishes tid_out, negative errno is failure.
 * In particular, -EAGAIN is admission rejection, never a pending wait. */
int native_store_create_thread_auto(native_store *, uint32_t function,
    const wasm_value *, int count, uint32_t stack_bytes, uint32_t guard_bytes,
    uint64_t *tid_out);
int native_store_graph_has_tls(native_store *, waste_exec_engine *root);
int native_store_prepare_main_tls(native_store *);
void native_store_finish_main_tls(native_store *);
int native_store_enroll_thread_graph(native_store *);
void native_process_capsule_discard_thread_graph(native_process_capsule *);
exec_status native_store_step_thread_tls(native_store *, exec_error *);
int native_store_finish_thread_tls(native_store *, exec_status);
void native_store_cancel_thread_creation(native_store *, native_thread_execution *);
/* Release after evaluator teardown. Capsule destruction frees metadata before
 * the memory graph performs its own page teardown. */
void native_thread_storage_reap(native_process_capsule *, native_thread_storage *);
void native_thread_storage_reap_tid(native_process_capsule *, uint64_t);
void native_thread_storage_forget_module(native_process_capsule *, waste_exec_engine *);
void native_thread_storage_clear(native_process_capsule *, int unmap);
int native_thread_storage_clone(native_process_capsule *, const native_process_capsule *);
exec_status native_store_check_stack(void *, const waste_exec_engine *, uint32_t, exec_error *);
/* Attach existing uncharged records atomically; repeated attachment is inert.
 * The budget must outlive every charged record, including unreaped children. */
int native_store_attach_thread_resources(native_store *store);
int native_store_select_thread(native_store *store, uint64_t tid);
int native_store_mutation_active(void *store);
int native_store_remove_thread(native_store *store, uint64_t tid);
/* Join returns -EAGAIN while waiting; its stable TID claim survives retries.
 * Prepare guest output storage before consuming a completed join. */
int native_store_join_thread(native_store *store, uint64_t tid, wasm_value *result);
int native_store_detach_thread(native_store *store, uint64_t tid);
void native_store_cancel_thread_join(native_store *store);
/* Request inside an import, then return EXEC_YIELD_THREAD_EXIT. Finish only
 * after ordinary C returns; returns the number of remaining live threads. */
int native_store_request_thread_exit(native_store *store, const wasm_value *result);
int native_store_begin_thread_finalization(native_store *, const wasm_value *);
int native_store_finish_thread(native_store *store, const wasm_value *result);
void native_store_reap_detached_threads(native_store *store);
void native_process_capsule_stop_threads(native_process_capsule *capsule);
exec_status native_store_atomic_wait(void *, const waste_exec_engine *, exec_memory *,
    uint64_t, uint64_t, uint32_t, int64_t, uint32_t *, exec_error *);
exec_status native_store_atomic_notify(void *, exec_memory *, uint64_t, uint32_t,
    uint32_t *, exec_error *);
void native_store_atomic_invalidate(void *, exec_memory *, uint64_t, uint64_t);
int native_thread_atomic_ready(native_thread_execution *, const posix_kernel *);
int native_thread_atomic_remaining(const native_thread_execution *, const posix_kernel *, uint64_t *);
exec_status native_store_wait_word(native_store *, const waste_exec_engine *, exec_memory *,
    uint32_t, uint32_t, int, uint64_t, int32_t *, exec_error *);
exec_status native_store_wake_word(native_store *, exec_memory *, uint32_t, uint32_t,
    int32_t *, exec_error *);
void native_process_capsule_init(native_process_capsule *capsule);
int native_process_capsule_clone(native_process_capsule *destination,
                                 const native_process_capsule *source);
void native_process_capsule_destroy(native_process_capsule *capsule);
int native_process_capsule_select_entry(native_process_capsule *capsule,
                                         waste_exec_engine *engine,
                                         uint32_t func_idx,
                                         const wasm_value *args,
                                         int arg_count);
int native_process_capsule_bind_memory(native_process_capsule *capsule);
exec_status native_process_prepare_runtime_stack(native_process_capsule *capsule,
                                                 exec_error *error);
int native_store_check_kernel_memory_limits(const posix_kernel *kernel,
                                            const exec_memory *memory,
                                            uint64_t guard_pages,
                                            uint64_t new_linear_pages,
                                            uint64_t added_virtual_pages,
                                            uint64_t added_resident_pages);
/* Process-owned region metadata is page-based and independent of Wasm
 * linear-memory visibility.  It is the address-space allocator's collision
 * boundary; mappings remain represented by exec_memory VMAs. */
int native_process_capsule_reserve_region(
    native_process_capsule *capsule, uint64_t first_page,
    uint64_t page_count, native_process_region_kind kind);
int native_process_capsule_region_is_reserved(
    const native_process_capsule *capsule, uint64_t first_page,
    uint64_t page_count, native_process_region_kind *kind_out);
int native_process_capsule_allocate_region(
    native_process_capsule *capsule, uint64_t page_count,
    native_process_region_kind kind, int top_down, uint64_t *first_page_out);
void native_process_capsule_clear_regions(native_process_capsule *capsule);
/* Process-owned virtual-memory entry points for the future POSIX mmap
 * adapter. Page numbers are engine virtual pages, not host pointers. */
int native_process_capsule_map_pages(native_process_capsule *capsule,
                                     uint64_t first_page, uint64_t page_count,
                                     uint8_t protection, uint8_t flags);
int native_process_capsule_unmap_pages(native_process_capsule *capsule,
                                       uint64_t first_page,
                                       uint64_t page_count);
int native_process_capsule_mmap_range(native_process_capsule *capsule,
                                      uint64_t address, uint64_t length,
                                      uint8_t protection, uint8_t flags,
                                      uint64_t *address_out);
/* Nonmutating placement/preflight. Commit revalidates the selected interval. */
int native_process_capsule_mmap_location(const native_process_capsule *capsule,
    uint64_t address, uint64_t length, uint8_t protection, uint8_t flags,
    uint64_t *address_out);
/* On success, transfer the backing entries and one optional retained inode
 * reference. Failure leaves those interests and the old mapping untouched. */
int native_process_capsule_mmap_backing_range(native_process_capsule *capsule,
    uint64_t address, uint64_t length, uint8_t protection, uint8_t flags,
    exec_memory_page **backing, posix_file_object *file_object,
    uint64_t file_offset, int file_writable, exec_memory_map_commit_hook hook,
    void *hook_context, uint64_t *address_out);
int native_process_capsule_munmap_range(native_process_capsule *capsule,
                                        uint64_t address, uint64_t length);
int native_process_capsule_mprotect_range(native_process_capsule *capsule,
                                          uint64_t address, uint64_t length,
                                          uint8_t protection);
int native_process_capsule_advise_range(const native_process_capsule *capsule,
                                       uint64_t address, uint64_t length,
                                       int advice);
int native_process_capsule_record_file_mapping(
    native_process_capsule *capsule, uint64_t address, uint64_t length,
    posix_file_object *file_object, uint64_t file_offset, int shared,
    int writable);
int native_process_capsule_forget_file_mapping(
    native_process_capsule *capsule, uint64_t address, uint64_t length);
int native_process_capsule_install_handler(
    native_process_capsule *capsule, native_process_handler_kind kind,
    uint8_t *source, size_t source_size, void *context,
    native_process_handler_context_destroy destroy_context);
int native_process_capsule_attach_handler_context(
    native_process_capsule *capsule, void *context,
    native_process_handler_context_destroy destroy_context);
/* Borrow the handler source and current cursor for one command-driver step. */
int native_process_capsule_handler_cursor(
    const native_process_capsule *capsule, const uint8_t **source_out,
    size_t *size_out, size_t *offset_out, unsigned *line_out);
/* Commit a monotonically advancing source cursor after a resumable command. */
int native_process_capsule_advance_handler(native_process_capsule *capsule,
                                           size_t offset, unsigned line);
/* Mark a handler blocked at an ordinary host wait and resume it later. */
int native_process_capsule_suspend_handler(native_process_capsule *capsule,
                                           native_process_run_state state);
int native_process_capsule_resume_handler(native_process_capsule *capsule);
int native_process_capsule_set_handler_exit_code(native_process_capsule *capsule,
                                                 int exit_code);
/* Run one parser/command-driver step. A yielded step may leave the cursor at
 * the same command; failed steps never commit their proposed cursor. */
exec_status native_process_capsule_run_handler_step(
    native_process_capsule *capsule, native_process_handler_step callback,
    void *context);
/* Run a handler step with the context owned by the capsule.  Browser drivers
 * use this form so a later resume cannot accidentally depend on stack state. */
exec_status native_process_capsule_run_attached_handler_step(
    native_process_capsule *capsule, native_process_handler_step callback);
/* Dispatch one step through the store's currently selected process. */
exec_status native_store_run_process_handler_step(
    native_store *store, native_process_handler_step callback);
int native_store_process_handler_cursor(
    const native_store *store, const uint8_t **source_out,
    size_t *size_out, size_t *offset_out, unsigned *line_out);
int native_store_process_handler_context(const native_store *store,
                                         void **context_out);
int native_store_process_handler_result(const native_store *store,
                                        exec_status *status_out,
                                        int *exit_code_out);
int native_store_advance_process_handler(native_store *store,
                                          size_t offset, unsigned line);
int native_store_suspend_process_handler(native_store *store,
                                         native_process_run_state state);
int native_store_suspend_process_handler_for_yield(
    native_store *store, exec_yield_reason reason);
int native_store_process_handler_wait_reason(
    const native_store *store, exec_yield_reason *reason_out);
int native_store_resume_process_handler(native_store *store);
void native_process_capsule_clear_handler(native_process_capsule *capsule);
/* Finish the active handler and enter the ordinary process-exit path. The
 * handler payload/context are released before the process becomes a zombie. */
int native_store_complete_process_handler(native_store *store,
                                           exec_status status, int exit_code);
/* Complete a handler using the shell-visible default status for its result. */
int native_store_complete_process_handler_default(native_store *store,
                                                  exec_status status);
int native_store_complete_process_handler_signal(native_store *store,
                                                 exec_status status,
                                                 int signal);
/* Browser/process-driver handoff: validate the live parent and its transition
 * slot, publish child completion, then queue exactly one parent wake. */
int native_store_complete_process_handler_and_wake(
        native_store *store, exec_status status, int exit_code);
/* Complete and wake using the handler result recorded by its last step. */
int native_store_complete_process_handler_result_and_wake(native_store *store);
int native_store_complete_process_handler_and_wake_default(
        native_store *store, exec_status status);
int native_process_handler_default_exit_code(exec_status status,
                                             int explicit_exit_code);
native_process_capsule *native_store_active_capsule(native_store *store);
native_process_capsule *native_store_process_capsule(native_store *store,
                                                     int pid);

int native_store_register_executable(native_store *store, const char *path,
                                     const uint8_t *bytes, size_t size,
                                     uint32_t mode, uint32_t abi_version,
                                     const char *entry);
/* Mirror registered executable manifests into the active kernel namespace so
 * path metadata and exec lookup cannot disagree. */
int native_store_bind_executable_paths(native_store *store);
/* Install the immutable interpreter handler nodes used by loader-owned
 * shebang dispatch. Their contents are intentionally empty until the handler
 * image implementation is installed. */
int native_store_bind_interpreter_paths(native_store *store);
const native_executable *native_store_find_executable(
    const native_store *store, const char *path);
exec_status native_store_instantiate_executable(
    native_store *store, native_exec_request *request,
    native_process_image **image_out, exec_error *error);
int native_store_commit_process_image(native_store *store,
                                      native_process_image *image);
int native_store_commit_process_handler(native_store *store,
                                        native_exec_request *request,
                                        native_process_handler_kind kind);
int native_store_commit_process_handler_with_context(
    native_store *store, native_exec_request *request,
    native_process_handler_kind kind, void *context,
    native_process_handler_context_destroy destroy_context);
int native_store_prepare_process_exec(native_store *store,
                                      const native_exec_request *request);
void native_store_abort_process_exec(native_store *store);
int native_store_wake_process(native_store *store, int pid, int result);
void native_store_complete_process_wake(native_store *store);
int native_store_take_process_wake(native_store *store, int *result_out);

/* A reversible snapshot of mutable store and evaluator state. The snapshot
 * retains pointers to the live store objects, but owns copied bytes and
 * resumable frames for every linked engine; decoded modules and engine code
 * remain shared and immutable. Live process handlers and atomic wait queues
 * cannot currently be captured or restored; rejection preserves both states. */
struct native_store_checkpoint {
    void *impl;
};

void native_store_checkpoint_init(native_store_checkpoint *checkpoint);
exec_status native_store_checkpoint_capture(native_store *store,
                                            native_store_checkpoint *checkpoint,
                                            exec_error *error);
exec_status native_store_checkpoint_restore(native_store_checkpoint *checkpoint,
                                            exec_error *error);
void native_store_checkpoint_destroy(native_store_checkpoint *checkpoint);

void native_store_init(native_store *store);
void native_store_free(native_store *store);
void native_store_enable_terminal(native_store *store);
/* Returns an owned page reference. Release it after binding or on failure. */
int native_store_shared_file_page(native_store *store,
                                  posix_file_object *file_object,
                                  uint64_t file_offset,
                                  exec_memory_page **page_out);

/* ---- shared library loading ---- */

/* Parse the dylink.0 custom section from a PIC wasm binary.  Returns 0
 * on success, -1 if the section is absent or malformed. */
int native_parse_dylink(const uint8_t *bytes, size_t size,
                        native_dylink_info *info);

/* Resolve a library name to a VFS path.  Searches /usr/lib and /lib for
 * files named <name>.wasm or <name>.so.wasm.  Returns 0 on success with
 * the resolved path written to path_out, or -ENOENT. */
int native_store_resolve_library(native_store *store, const char *name,
                                 char *path_out, size_t path_size);
/* Return the foreign owner currently preventing a load of this path. */
uint64_t native_store_library_wait_owner(native_store *store, uint64_t tid, const char *path);
/* Fork cannot copy a suspended loader activation into a child with no owner.
 * Guest admission reports EAGAIN for foreign/abandoned work and EDEADLK for
 * the caller's own hook. This check neither waits nor changes loader state. */
int native_store_library_fork_admission(native_store *store);

/* Load a PIC shared library from VFS into the active process.  Parses
 * dylink.0, allocates memory and table regions, resolves imports,
 * instantiates, runs constructors, and registers the module.  Returns 0
 * on success. */
int native_store_load_library(native_store *store, const char *path,
                              exec_error *error);
int native_store_load_runtime_library(native_store *store, const char *path,
                                      exec_error *error);
int native_store_load_library_with_flags(native_store *store, const char *path,
                                         int global_scope, exec_error *error);
int native_store_open_main_library(native_store *store);
int native_store_close_main_library(native_store *store);
/* Handle zero selects the published process namespace. A successful lookup
 * can return address zero; status and address are separate. */
int native_store_lookup_symbol(native_store *store, uint32_t handle,
                               const char *name, size_t length, uint32_t *address);

/* Look up a loaded library by name in the active process capsule.
 * Returns the library entry or NULL. */
native_loaded_library *native_store_find_library(native_store *store,
                                                 const char *name);

/* Release a loaded library by handle index.  Decrements the reference
 * count; when it reaches zero the library's engine and regions are freed. */
int native_store_unload_library(native_store *store, uint32_t index);
int native_store_unload_library_with_error(native_store *store,
        uint32_t index, exec_error *error);
/* Positive, nonrecycled i32 lease ID or negative errno. This retains code
 * lifetime only; invocation still uses ordinary typed guest calls. */
int native_store_retain_callback(native_store *, const waste_exec_engine *, uint32_t);
int native_store_retain_callback_dso(native_store *, const waste_exec_engine *, uint32_t, uint32_t);
int native_store_retain_exit_callback(native_store *, const waste_exec_engine *, uint32_t, uint32_t, uint32_t);
int native_store_publish_exit_callback(native_store *, uint32_t);
int native_store_claim_exit_callback(native_store *, uint32_t);
int native_store_release_callback(native_store *, uint32_t);
int native_store_bind_thread_finalizer(native_store *, const waste_exec_engine *, uint32_t);
int native_store_bind_thread_finalizer_v2(native_store *, const waste_exec_engine *, uint32_t);
/* Release dynamic-library instances owned by a process that is being reaped.
 * Store registrations are process-lifetime providers and must not survive as
 * inputs to a later fork graph. */
void native_store_release_process_libraries(
    native_store *store, native_process_capsule *capsule);
void native_store_retire_library_transactions(native_store *,
    native_process_capsule *, uint64_t tid, int recoverable);
void native_store_reap_interrupted_unloads(native_store *);

int native_store_getpid(const native_store *store);
int native_store_getppid(const native_store *store);
int native_store_getsid(const native_store *store, int pid);
int native_store_getpgid(const native_store *store, int pid);
int native_store_setsid(native_store *store);
int native_store_set_active_process(native_store *store, int pid);
int native_store_fork_process(native_store *store, int *pid_out);
int native_store_begin_spawn(native_store *, int *pid_out);
void native_store_abort_spawn(native_store *, int parent_pid, int child_pid);
void native_store_commit_spawn(native_store *, int parent_pid, int child_pid);
int native_store_spawn_attributes(native_store *, const native_spawn_request *);
/* Check the active real-UID task limit before a fork import suspends. The
 * driver snapshots immediately; no guest scheduling occurs before admission. */
int native_store_task_admission(native_store *store);
/* Internal exec commit helpers. Validate before any mutation; collapse only
 * after all fallible image/handler preparation has succeeded. */
int native_store_exec_threads_ready(native_store *store);
void native_store_commit_exec_threads(native_store *store);
int native_store_exec_preparation_ready(native_store *, const native_exec_preparation *);
void native_store_commit_exec_preparation(native_store *, native_exec_preparation *);
int native_store_clone_process_graph(native_store *store, int parent_pid,
                                     int child_pid);
int native_store_exit_process(native_store *store, int status);
int native_store_signal_process(native_store *store, int pid, int signal);
int native_store_signal_thread(native_store *store, uint64_t tid, int signal);
int native_store_default_signal(void *store);
int native_store_terminate_process(native_store *store, int signal);
int native_store_signal_foreground(native_store *store, int signal);
/* Fan a signal across every live process whose kernel pgid matches.  Returns
 * the number of delivered members (zero if the group is empty), or a negative
 * POSIX errno for invalid arguments.  Shared by guest killpg and host-side
 * process-group routing (WSC1 control-fd, browser export, worker message). */
int native_store_signal_process_group(native_store *store, int pgid, int signal);
int native_store_wait_process(native_store *store, int pid, int options,
                              int *status_out);
int native_store_wait_process_info(native_store *store, int pid, int options,
                                   int *status_out);

int native_store_add(native_store *store, waste_exec_engine *engine,
                     const wast_module *identity,
                     const wast_module *metadata);

int native_store_keep_orphan(native_store *store,
                              waste_exec_engine *engine);

native_linked_module *native_registered_module(native_store *store,
                                                const char *name);
waste_exec_engine *native_store_process_engine(native_store *store,
                                                waste_exec_engine *engine);

waste_exec_engine *native_selected_engine(native_store *store,
                                           const char *id);

native_linked_module *native_selected_module(native_store *store,
                                              const char *id);

const wast_module *native_find_definition(const wast_script *script,
                                           int before_group,
                                           const char *id);

exec_status native_load_module(native_store *store,
                                const wast_module *module,
                                const uint8_t *bytes, size_t size,
                                waste_exec_engine **engine_out,
                                exec_error *error);

uint8_t *encode_group_module(const wast_group *group, size_t *size_out,
                              char *error);
uint8_t *encode_module_source(const wast_module *module,
                             const wast_raw_module *raw, size_t *size_out,
                             char *error);

#endif /* WASTE_RUNTIME_STORE_H */
