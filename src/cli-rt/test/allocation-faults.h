#ifndef WASTE_TEST_ALLOCATION_FAULTS_H
#define WASTE_TEST_ALLOCATION_FAULTS_H

/* Native host-only allocation ownership tracking. Enable only around the
 * operation under test; frees remain tracked after injection is disabled. */
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>

void *__real_malloc(size_t);
void *__real_calloc(size_t, size_t);
void *__real_realloc(void *, size_t);
void __real_free(void *);

static void *fault_pointers[65536];
static size_t fault_live, fault_index, fault_at;
static int fault_enabled, fault_injected;

static size_t fault_hash(void *pointer) {
    return ((uintptr_t)pointer >> 4) * (size_t)UINT32_C(2654435761) & 65535;
}
static void **fault_find(void *pointer) {
    size_t slot = fault_hash(pointer);
    for (size_t i = 0; i < 65536; i++, slot = (slot + 1) & 65535) {
        if (fault_pointers[slot] == pointer) return &fault_pointers[slot];
        if (!fault_pointers[slot]) return NULL;
    }
    return NULL;
}
static void fault_remember(void *pointer) {
    if (!pointer) return;
    size_t slot = fault_hash(pointer);
    for (size_t i = 0; i < 65536; i++, slot = (slot + 1) & 65535) {
        if (fault_pointers[slot] && fault_pointers[slot] != (void *)(uintptr_t)1) continue;
        fault_pointers[slot] = pointer;
        fault_live++;
        return;
    }
    fputs("allocation fault tracker is full\n", stderr);
    abort();
}
static int fault_fail(size_t size) {
    if (!fault_enabled || !size) return 0;
    if (fault_index++ == fault_at) { fault_injected = 1; return 1; }
    return 0;
}
static void fault_begin(size_t at) {
    if (fault_live) abort();
    for (size_t i = 0; i < 65536; i++) fault_pointers[i] = NULL;
    fault_index = 0;
    fault_at = at;
    fault_injected = 0;
    fault_enabled = 1;
}
static void fault_end(void) { fault_enabled = 0; }
void *__wrap_malloc(size_t size) {
    if (fault_fail(size)) return NULL;
    void *pointer = __real_malloc(size);
    if (fault_enabled) fault_remember(pointer);
    return pointer;
}
void *__wrap_calloc(size_t count, size_t size) {
    if (fault_fail(count && size ? size : 0)) return NULL;
    void *pointer = __real_calloc(count, size);
    if (fault_enabled) fault_remember(pointer);
    return pointer;
}
void *__wrap_realloc(void *pointer, size_t size) {
    if (fault_fail(size)) return NULL;
    void **old = pointer ? fault_find(pointer) : NULL;
    void *next = __real_realloc(pointer, size);
    if (!next && size) return NULL;
    int tracked = old != NULL;
    if (old) { *old = (void *)(uintptr_t)1; fault_live--; }
    if (fault_enabled || tracked) fault_remember(next);
    return next;
}
void __wrap_free(void *pointer) {
    void **old = pointer ? fault_find(pointer) : NULL;
    if (old) { *old = (void *)(uintptr_t)1; fault_live--; }
    __real_free(pointer);
}
#endif
