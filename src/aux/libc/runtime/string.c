/*
 * string.c — Portable string/memory operations.
 *
 * Shared by both native and Wasm builds.  Extracted from freestanding_lib.c.
 */

#include <stddef.h>
#include <stdint.h>

void *memcpy(void *dst, const void *src, size_t n) {
#if defined(__wasm__) && defined(__wasm_bulk_memory__)
    return __builtin_memcpy(dst, src, n);
#else
    unsigned char *d = dst;
    const unsigned char *s = src;
    for (size_t i = 0; i < n; i++) d[i] = s[i];
    return dst;
#endif
}

int memcmp(const void *a, const void *b, size_t n) {
    const unsigned char *p = a, *q = b;
    for (size_t i = 0; i < n; i++) {
        if (p[i] != q[i]) return p[i] < q[i] ? -1 : 1;
    }
    return 0;
}

void *memset(void *dst, int c, size_t n) {
#if defined(__wasm__) && defined(__wasm_bulk_memory__)
    return __builtin_memset(dst, c, n);
#else
    unsigned char *d = dst;
    for (size_t i = 0; i < n; i++) d[i] = (unsigned char)c;
    return dst;
#endif
}

int strcmp(const char *a, const char *b) {
    while (*a && *a == *b) { a++; b++; }
    return (unsigned char)*a - (unsigned char)*b;
}

size_t strlen(const char *s) {
    size_t n = 0;
    while (s[n]) n++;
    return n;
}

char *strncpy(char *dst, const char *src, size_t n) {
    size_t i = 0;
    for (; i < n && src[i]; i++) dst[i] = src[i];
    for (; i < n; i++) dst[i] = '\0';
    return dst;
}

char *strcpy(char *dst, const char *src) {
    char *d = dst;
    while ((*d++ = *src++)) ;
    return dst;
}

int strncmp(const char *a, const char *b, size_t n) {
    for (size_t i = 0; i < n; i++) {
        if (a[i] != b[i]) return (unsigned char)a[i] - (unsigned char)b[i];
        if (a[i] == '\0') return 0;
    }
    return 0;
}

void *memmove(void *dst, const void *src, size_t n) {
#if defined(__wasm__) && defined(__wasm_bulk_memory__)
    return __builtin_memmove(dst, src, n);
#else
    unsigned char *d = dst;
    const unsigned char *s = src;
    if (d < s) {
        for (size_t i = 0; i < n; i++) d[i] = s[i];
    } else if (d > s) {
        for (size_t i = n; i > 0; i--) d[i - 1] = s[i - 1];
    }
    return dst;
#endif
}

void *memchr(const void *source, int value, size_t length) {
    const unsigned char *bytes = source;
    for (size_t i = 0; i < length; i++)
        if (bytes[i] == (unsigned char)value) return (void *)(bytes + i);
    return NULL;
}

char *strchr(const char *text, int value) {
    do {
        if ((unsigned char)*text == (unsigned char)value) return (char *)text;
    } while (*text++);
    return NULL;
}

char *strrchr(const char *text, int value) {
    const char *found = NULL;
    do {
        if ((unsigned char)*text == (unsigned char)value) found = text;
    } while (*text++);
    return (char *)found;
}
