/* allocator.c — Boundary-tag allocator for the WASTE guest libc.
 *
 * This implements malloc/calloc/realloc/free and aligned allocation
 * using a boundary-tag free-list allocator with 16-byte aligned blocks.
 * Each block has a 16-byte header (size|flags, prev, next, padding) and a
 * 4-byte boundary tag at the end.  The allocator calls memory.grow via
 * compiler builtins when it needs more memory.
 *
 * When building as a PIC shared library (-fPIC, wasm-ld -shared), the
 * globals are relocated via __memory_base.
 */

#include "include/helper.h"
#include "include/mutation.h"
#include "include/environment.h"
#ifdef WASTE_SHARED_MEMORY_V1
#include <pthread.h>
#include <waste/wait.h>
static pthread_mutex_t heap_mutex = PTHREAD_MUTEX_INITIALIZER;
#endif

void waste_exit_reset(void);
void waste_stdio_reset(void);
void waste_locale_reset(void);
void waste_identity_reset(void);

/* ---- internal state --------------------------------------------------- */

static i32 initialized;
#ifdef WASTE_SHARED_MEMORY_V1
static _Thread_local i32 thread_errno;
#else
static i32 errno_address;
#endif
static i32 heap_base;
static i32 program_break;
static i32 free_head;
static i32 grow_calls;

/* ---- helpers ---------------------------------------------------------- */

static inline i32 align16(i32 value) {
    return (value + 15) & ~15;
}

static void set_errno(i32 value) {
    i32 *location = __errno_location();
    if (location) *location = value;
}

static int heap_enter(void) {
#ifdef WASTE_SHARED_MEMORY_V1
    if (!initialized) { set_errno(22); return 0; }
    for (;;) {
        int status = waste_kernel_mutation_enter_v1();
        if (status < 0) { set_errno(-status); return 0; }
        status = pthread_mutex_trylock(&heap_mutex);
        if (!status) return 1;
        if (waste_kernel_mutation_leave_v1()) __builtin_trap();
        if (status != EBUSY) { set_errno(status); return 0; }
        /* Register waits outside the mutation scope. Entering before trylock
         * closes the lock-publication window against caught signal handlers. */
        status = waste_wait_word(&heap_mutex._state, 1, WASTE_WAIT_CLOCK_NONE, 0);
        if (status && status != -EAGAIN && status != -EINTR) { set_errno(-status); return 0; }
    }
#else
    return 1;
#endif
}

#ifdef WASTE_SHARED_MEMORY_V1
void __waste_mutex_after_fork(pthread_mutex_t *, pthread_t)
    __attribute__((visibility("hidden")));
void __waste_allocator_after_fork(pthread_t survivor) {
    __waste_mutex_after_fork(&heap_mutex, survivor);
}
#endif

static void heap_leave(void) {
#ifdef WASTE_SHARED_MEMORY_V1
    if (pthread_mutex_unlock(&heap_mutex) || waste_kernel_mutation_leave_v1()) __builtin_trap();
#endif
}

i32 *__errno_location(void) {
#ifdef WASTE_SHARED_MEMORY_V1
    return &thread_errno;
#else
    return (i32 *)(u32)errno_address;
#endif
}

/* Read a 32-bit value at address a. */
static inline i32 ld32(i32 a) { return *(i32 *)(u32)a; }
/* Write a 32-bit value at address a. */
static inline void st32(i32 a, i32 v) { *(i32 *)(u32)a = v; }

/* ---- memory management ------------------------------------------------ */

static i32 ensure_capacity(i32 end) {
    for (;;) {
        u64 bound = (u64)(u32)__builtin_wasm_memory_size(0) * 65536ULL;
        if (bound >= (u64)(u32)end)
            return 1;
        if (__builtin_wasm_memory_grow(0, 1) == (size_t)-1) {
            set_errno(12); /* ENOMEM */
            return 0;
        }
        grow_calls++;
    }
}

i32 waste_allocator_init(i32 base) {
#ifdef WASTE_SHARED_MEMORY_V1
    /* Startup is serialized before constructors/worker entry. Never reset a
     * live shared heap through a repeated bootstrap call. */
    if (initialized) { set_errno(22); return 0; }
#endif
    i32 err = (base + 3) & ~3;
    i32 first = align16(err + 4);
    if (first < base) return 0;
    if (!ensure_capacity(first)) return 0;
#ifndef WASTE_SHARED_MEMORY_V1
    errno_address = err;
#endif
    heap_base = first;
    program_break = first;
    free_head = 0;
    grow_calls = 0;
    *__errno_location() = 0;
    initialized = 1;
    waste_exit_reset();
    waste_stdio_reset();
    waste_environment_reset();
    waste_locale_reset();
    waste_identity_reset();
    return 1;
}

/* sbrk — returns the previous break or -1 on failure. */
static i32 sbrk_unlocked(i32 increment) {
    if (!initialized) {
        set_errno(22); /* EINVAL */
        return -1;
    }
    i32 old = program_break;
    i64 next = (i64)(u32)old + (i64)increment;
    if (next < (i64)(u32)heap_base) {
        set_errno(12);
        return -1;
    }
    /* Block sizes and address arithmetic use signed i32 internally. */
    if ((u64)next > 0x7fffffffULL) {
        set_errno(12);
        return -1;
    }
    if (!ensure_capacity((i32)next)) return -1;
    program_break = (i32)next;
    return old;
}

/* ---- block management ------------------------------------------------- */

/* Block layout (16-byte header):
 *   offset 0: size | allocated_flag   (4 bytes)
 *   offset 4: prev free pointer       (4 bytes)
 *   offset 8: next free pointer       (4 bytes)
 *   offset 12: padding                (4 bytes)
 *   ...user data...
 *   offset size-4: size | allocated_flag  (boundary tag, 4 bytes)
 */

static void write_block(i32 block, i32 size, i32 allocated) {
    i32 tag = size | allocated;
    st32(block, tag);
    st32(block + size - 4, tag);
}

static void remove_free(i32 block) {
    i32 prev = ld32(block + 4);
    i32 next = ld32(block + 8);
    if (prev)
        st32(prev + 8, next);
    else
        free_head = next;
    if (next)
        st32(next + 4, prev);
}

static void insert_free(i32 block) {
    st32(block + 4, 0);
    st32(block + 8, free_head);
    if (free_head)
        st32(free_head + 4, block);
    free_head = block;
}

static void release_block(i32 block) {
    i32 size = ld32(block) & ~1;

    /* Coalesce with next block if free. */
    i32 next = block + size;
    if ((u32)next < (u32)program_break) {
        if (!(ld32(next) & 1)) {
            remove_free(next);
            size += ld32(next) & ~1;
        }
    }

    /* Coalesce with previous block if free. */
    if ((u32)block > (u32)heap_base) {
        i32 prev_size = ld32(block - 4) & ~1;
        if (prev_size >= 32) {
            i32 prev = block - prev_size;
            if ((u32)prev >= (u32)heap_base) {
                if (!(ld32(prev) & 1)) {
                    remove_free(prev);
                    block = prev;
                    size += prev_size;
                }
            }
        }
    }

    write_block(block, size, 0);
    insert_free(block);
}

/* ---- public API ------------------------------------------------------- */

static void *malloc_unlocked(size_t requested_sz) {
    if (!initialized) { set_errno(22); return (void *)0; }
    /* Round before narrowing: SIZE_MAX-near requests must not wrap to a
     * small successful allocation or enter signed block-size arithmetic. */
    u64 total64 = ((u64)(requested_sz ? requested_sz : 1) + 35) & ~15ULL;
    if (total64 > 0x7ffffff0ULL) { set_errno(12); return (void *)0; }
    i32 total = (i32)total64;

    /* Search free list. */
    i32 block = free_head;
    while (block) {
        i32 block_size = ld32(block) & ~1;
        if (block_size >= total) {
            remove_free(block);
            i32 remaining = block_size - total;
            if (remaining >= 32) {
                write_block(block, total, 1);
                write_block(block + total, remaining, 0);
                insert_free(block + total);
            } else {
                write_block(block, block_size, 1);
            }
            return (void *)(u32)(block + 16);
        }
        block = ld32(block + 8);
    }

    /* No suitable free block found — extend the heap. */
    if ((u64)(u32)program_break + 15 + (u32)total > 0x7fffffffULL) {
        set_errno(12);
        return (void *)0;
    }
    i32 aligned_break = align16(program_break);
    i32 old_break = sbrk_unlocked(aligned_break - program_break + total);
    if (old_break == -1) return (void *)0;
    write_block(aligned_break, total, 1);
    return (void *)(u32)(aligned_break + 16);
}

/* Retain the ordinary header immediately before the aligned result. Split
 * padding into reusable boundary-tag blocks instead of hiding a base pointer
 * in user bytes; free, realloc and coalescing then use their usual paths. */
static void *allocate_aligned(size_t alignment, size_t size) {
    if (alignment <= 16) return malloc_unlocked(size);
    u64 reserve = (u64)size + alignment + 32;
    if (reserve > 0x7ffffff0ULL - 35) {
        set_errno(12);
        return (void *)0;
    }
    void *raw = malloc_unlocked((size_t)reserve);
    if (!raw) return (void *)0;
    i32 block = (i32)(u32)raw - 16;
    i32 original_size = ld32(block) & ~1;
    u64 pointer = ((u64)(u32)raw + alignment - 1) & ~((u64)alignment - 1);
    i32 prefix = (i32)(pointer - (u32)raw);
    if (prefix && prefix < 32) {
        pointer += alignment;
        prefix += (i32)alignment;
    }
    i32 aligned_block = block + prefix;
    i32 total = (i32)(((u64)(size ? size : 1) + 35) & ~15ULL);
    i32 tail = original_size - prefix - total;
    if (tail < 32) { total += tail; tail = 0; }
    write_block(aligned_block, total, 1);
    if (tail) {
        write_block(aligned_block + total, tail, 1);
        release_block(aligned_block + total);
    }
    if (prefix) {
        write_block(block, prefix, 1);
        release_block(block);
    }
    return (void *)(u32)pointer;
}

void *aligned_alloc(size_t alignment, size_t size) {
    if (!alignment || (alignment & (alignment - 1)) || size % alignment) {
        set_errno(22);
        return (void *)0;
    }
    if (!heap_enter()) return (void *)0;
    void *result = allocate_aligned(alignment, size);
    heap_leave();
    return result;
}

int posix_memalign(void **result, size_t alignment, size_t size) {
    if (!result || alignment < sizeof(void *) || (alignment & (alignment - 1)))
        return 22;
    i32 saved_errno = __errno_location() ? *__errno_location() : 0;
    int entered = heap_enter();
    void *memory = entered ? allocate_aligned(alignment, size) : (void *)0;
    if (entered) heap_leave();
    set_errno(saved_errno);
    if (!memory) return 12;
    *result = memory;
    return 0;
}

static void free_unlocked(void *ptr) {
    if (!ptr) return;
    i32 pointer = (i32)(u32)ptr;
    i32 block = pointer - 16;
    if ((u32)block < (u32)heap_base) { set_errno(22); return; }
    if ((u32)block >= (u32)program_break) { set_errno(22); return; }
    if (!(ld32(block) & 1)) { set_errno(22); return; }
    release_block(block);
}

void *calloc(size_t count, size_t size) {
    u64 bytes64 = (u64)count * (u64)size;
    if (bytes64 > 0xffffffffULL) { set_errno(12); return (void *)0; }
    void *ptr = malloc((size_t)(i32)bytes64);
    if (ptr) __builtin_memset(ptr, 0, (size_t)(i32)bytes64);
    return ptr;
}

static void *realloc_unlocked(void *ptr, size_t requested_sz) {
    i32 requested = (i32)requested_sz;
    if (!ptr) return malloc_unlocked(requested_sz);
    if (requested == 0) { free_unlocked(ptr); return (void *)0; }
    i32 pointer = (i32)(u32)ptr;
    i32 block = pointer - 16;
    i32 old_capacity = (ld32(block) & ~1) - 20;
    void *replacement = malloc_unlocked(requested_sz);
    if (!replacement) return (void *)0;
    i32 copy_size = old_capacity < requested ? old_capacity : requested;
    __builtin_memcpy(replacement, ptr, (size_t)copy_size);
    free_unlocked(ptr);
    return replacement;
}

i32 waste_malloc_usable_size(i32 pointer) {
    if (!pointer) return 0;
    if (!heap_enter()) return 0;
    i32 result = (ld32(pointer - 16) & ~1) - 20;
    heap_leave();
    return result;
}

i32 sbrk(i32 increment) {
    if (!heap_enter()) return -1;
    i32 result = sbrk_unlocked(increment);
    heap_leave();
    return result;
}
void *malloc(size_t size) {
    if (!heap_enter()) return (void *)0;
    void *result = malloc_unlocked(size);
    heap_leave();
    return result;
}
void free(void *pointer) {
    if (!pointer || !heap_enter()) return;
    free_unlocked(pointer);
    heap_leave();
}
void *realloc(void *pointer, size_t size) {
    if (!heap_enter()) return (void *)0;
    void *result = realloc_unlocked(pointer, size);
    heap_leave();
    return result;
}

i32 waste_heap_base(void) {
    if (!heap_enter()) return 0;
    i32 result = heap_base;
    heap_leave();
    return result;
}
i32 waste_heap_end(void) {
    if (!heap_enter()) return 0;
    i32 result = program_break;
    heap_leave();
    return result;
}
i32 waste_memory_pages(void) { return __builtin_wasm_memory_size(0); }
i32 waste_memory_grow_calls(void) {
    if (!heap_enter()) return 0;
    i32 result = grow_calls;
    heap_leave();
    return result;
}
