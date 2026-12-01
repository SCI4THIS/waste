/* Shared-v1 thread-specific data. Definitions belong to the image; values and
 * the active destructor borrow belong to compiler TLS. No callout or allocation
 * runs while the short registry mutation scope is held. */
#ifdef WASTE_SHARED_MEMORY_V1
#include <pthread.h>
#include <waste/wait.h>
#include <unistd.h>
#include "include/mutation.h"
#include "include/callback-admission.h"

extern int key_retain_callback(uint32_t)
    __attribute__((import_module("waste_kernel"), import_name("callback_retain_v1")));
extern int key_release_callback(uint32_t)
    __attribute__((import_module("waste_kernel"), import_name("callback_release_v1")));
extern int __waste_thread_bind_finalizer(void);

/* At most one destructor borrow per engine thread. Deleted definitions remain
 * stable until those calls return, without reducing the 128 live-key bound. */
#define KEY_SLOTS (PTHREAD_KEYS_MAX + WASTE_THREAD_MAX)
typedef struct {
    uint32_t id, pin, inflight, active;
    void (*destructor)(void *);
} key_definition;
typedef struct { uint32_t id; void *value; } key_value;
static key_definition definitions[KEY_SLOTS];
static uint32_t keys_lock, keys_pid, keys_serial, keys_live;
static _Thread_local key_value values[KEY_SLOTS];
static _Thread_local key_definition *active_destructor;
static _Thread_local int dispatching;
_Static_assert(KEY_SLOTS <= 256, "key index fits the low eight bits");

static void discard_definition(key_definition *key) {
    if (key->pin && key_release_callback(key->pin)) __builtin_trap();
    *key = (key_definition){0};
}

static void keys_enter(void) {
    for (;;) {
        if (waste_kernel_mutation_enter_v1()) __builtin_trap();
        unsigned expected = 0;
        if (__atomic_compare_exchange_n(&keys_lock, &expected, 1, 0, __ATOMIC_ACQUIRE, __ATOMIC_RELAXED)) break;
        if (waste_kernel_mutation_leave_v1()) __builtin_trap();
        if (expected != 1) __builtin_trap();
        int status = waste_wait_word(&keys_lock, 1, WASTE_WAIT_CLOCK_NONE, 0);
        if (status && status != -EAGAIN && status != -EINTR) __builtin_trap();
    }
    /* Observe identity after caught handlers are deferred: a handler could
     * fork between an earlier getpid and entering this scope. */
    uint32_t pid = (uint32_t)getpid();
    if (__atomic_load_n(&keys_pid, __ATOMIC_RELAXED) != pid) {
        /* Fork retains only its calling thread. Definitions and that thread's
         * TLS survive; peer callback borrows must not retain retired modules
         * forever. This array never points into discarded peer stacks. */
        for (unsigned i = 0; i < KEY_SLOTS; i++) {
            key_definition *key = &definitions[i];
            key->inflight = active_destructor == key ? 1 : 0;
            if (key->id && !key->active && !key->inflight) discard_definition(key);
        }
        __atomic_store_n(&keys_pid, pid, __ATOMIC_RELEASE);
    }
}

static void keys_leave(void) {
    __atomic_store_n(&keys_lock, 0, __ATOMIC_RELEASE);
    if (waste_wake_word(&keys_lock, 1) < 0 || waste_kernel_mutation_leave_v1()) __builtin_trap();
}

/* dlclose needs the child repair even if it precedes every key API. No keys
 * means no repair and no extra startup imports or unsupported raw-WAST scope. */
void __waste_keys_after_fork(void) {
    if (!__atomic_load_n(&keys_pid, __ATOMIC_ACQUIRE)) return;
    /* A peer can be stopped inside the short registry critical section when
     * fork snapshots the address space. That lock belongs to vanished peers. */
    __atomic_store_n(&keys_lock, 0, __ATOMIC_RELEASE);
    keys_enter();
    keys_leave();
}

static key_definition *find_key(pthread_key_t id) {
    unsigned index = id & 255u;
    if (!id || index >= KEY_SLOTS || !definitions[index].active || definitions[index].id != id) return NULL;
    return &definitions[index];
}

void __waste_keys_finalize(void) {
    if (dispatching) return;
    dispatching = 1;
    for (unsigned iteration = 0; iteration < PTHREAD_DESTRUCTOR_ITERATIONS; iteration++) {
        int called = 0;
        for (unsigned i = 0; i < KEY_SLOTS; i++) {
            keys_enter();
            key_definition *key = &definitions[i];
            void *value = key->active && key->id == values[i].id ? values[i].value : NULL;
            void (*destructor)(void *) = value ? key->destructor : NULL;
            values[i] = (key_value){0};
            if (destructor) {
                if (key->inflight >= WASTE_THREAD_MAX) __builtin_trap();
                key->inflight++;
                active_destructor = key;
            }
            keys_leave();
            if (!destructor) continue;
            called = 1;
            destructor(value);
            keys_enter();
            if (!key->inflight || active_destructor != key) __builtin_trap();
            key->inflight--;
            active_destructor = NULL;
            if (!key->active && !key->inflight) discard_definition(key);
            keys_leave();
        }
        if (!called) break;
    }
    for (unsigned i = 0; i < KEY_SLOTS; i++) values[i] = (key_value){0};
    dispatching = 0;
}

int pthread_key_create(pthread_key_t *out, void (*destructor)(void *)) {
    if (!out) return EINVAL;
    int status = __waste_thread_bind_finalizer();
    if (status) return -status;
    /* A child must drop vanished peer borrows before a new lease admission:
     * an otherwise full callback pool could prevent reaching publication. */
    keys_enter();
    keys_leave();
    int admission = __waste_callback_admission_enter();
    int pin = destructor ? key_retain_callback((uint32_t)(uintptr_t)destructor) : 0;
    if (pin < 0) { __waste_callback_admission_leave(admission); return pin == -ENOSPC ? EAGAIN : -pin; }
    keys_enter();
    unsigned i = 0;
    while (i < KEY_SLOTS && definitions[i].id) i++;
    if (keys_live == PTHREAD_KEYS_MAX || i == KEY_SLOTS || keys_serial == 0xffffffu) {
        keys_leave();
        if (pin && key_release_callback((uint32_t)pin)) __builtin_trap();
        __waste_callback_admission_leave(admission);
        return EAGAIN;
    }
    uint32_t id = (++keys_serial << 8) | i;
    definitions[i] = (key_definition){id, (uint32_t)pin, 0, 1, destructor};
    keys_live++;
    *out = id;
    keys_leave();
    __waste_callback_admission_leave(admission);
    return 0;
}

int pthread_key_delete(pthread_key_t id) {
    keys_enter();
    key_definition *key = find_key(id);
    if (!key) { keys_leave(); return EINVAL; }
    key->active = 0;
    keys_live--;
    if (!key->inflight) discard_definition(key);
    keys_leave();
    return 0;
}

void *pthread_getspecific(pthread_key_t id) {
    keys_enter();
    key_definition *key = find_key(id);
    void *value = key && values[id & 255u].id == id ? values[id & 255u].value : NULL;
    keys_leave();
    return value;
}

int pthread_setspecific(pthread_key_t id, const void *value) {
    keys_enter();
    if (!find_key(id)) { keys_leave(); return EINVAL; }
    values[id & 255u] = (key_value){id, (void *)value};
    keys_leave();
    return 0;
}
#endif
