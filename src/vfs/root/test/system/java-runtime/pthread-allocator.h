#ifndef JAVA_PTHREAD_ALLOCATOR_PROBE_H
#define JAVA_PTHREAD_ALLOCATOR_PROBE_H
#include <pthread.h>
#include <stdlib.h>
#include <stdint.h>
#include <errno.h>
#include <unistd.h>

struct allocator_probe { unsigned ready, start, finished, rows[4][8]; };
struct allocator_argument { struct allocator_probe *probe; unsigned index; };

static void *allocator_probe_worker(void *pointer) {
    struct allocator_argument *arg = (struct allocator_argument *)pointer;
    unsigned *row = arg->probe->rows[arg->index];
    errno = 80 + arg->index;
    __atomic_add_fetch(&arg->probe->ready, 1, __ATOMIC_RELEASE);
    while (!__atomic_load_n(&arg->probe->start, __ATOMIC_ACQUIRE)) usleep(1000);
    for (unsigned round = 0; round < 16; round++) {
        void *memory[3] = {0, 0, 0};
        unsigned length[3] = {1000 + round * 37, 400 + arg->index * 51, 2048};
        memory[0] = malloc(length[0]);
        int status = posix_memalign(memory + 1, 64, length[1]);
        if (status) row[3]++;
        memory[2] = aligned_alloc(128, length[2]);
        unsigned *zero = (unsigned *)calloc(32, sizeof(unsigned));
        if (!zero) row[0]++;
        else for (unsigned i = 0; i < 32; i++) if (zero[i]) row[7]++;
        for (unsigned slot = 0; slot < 3; slot++) {
            if (!memory[slot]) { row[0]++; continue; }
            if ((uintptr_t)memory[slot] % (slot == 0 ? 16 : slot == 1 ? 64 : 128)) row[2]++;
            unsigned char *bytes = (unsigned char *)memory[slot];
            for (unsigned i = 0; i < length[slot]; i++)
                bytes[i] = (unsigned char)(arg->index * 61 + round * 7 + slot);
        }
        usleep(1000);
        for (unsigned slot = 0; slot < 3; slot++) {
            if (!memory[slot]) continue;
            unsigned char *bytes = (unsigned char *)memory[slot];
            for (unsigned i = 0; i < length[slot]; i++)
                if (bytes[i] != (unsigned char)(arg->index * 61 + round * 7 + slot)) row[1]++;
        }
        void *grown = realloc(memory[0], length[0] * 2 + 128);
        if (!grown) row[0]++;
        else {
            memory[0] = grown;
            unsigned char *bytes = (unsigned char *)grown;
            for (unsigned i = 0; i < length[0]; i++)
                if (bytes[i] != (unsigned char)(arg->index * 61 + round * 7)) row[1]++;
            unsigned previous = length[0];
            length[0] = previous * 2 + 128;
            for (unsigned i = previous; i < length[0]; i++)
                bytes[i] = (unsigned char)(arg->index * 61 + round * 7);
        }
        usleep(1000);
        for (unsigned slot = 0; slot < 3; slot++) {
            if (!memory[slot]) continue;
            unsigned char *bytes = (unsigned char *)memory[slot];
            for (unsigned i = 0; i < length[slot]; i++)
                if (bytes[i] != (unsigned char)(arg->index * 61 + round * 7 + slot)) row[1]++;
        }
        for (unsigned slot = 0; slot < 3; slot++) free(memory[slot]);
        free(zero);
        row[5]++;
    }
    row[4] = errno;
    void *overflow = malloc(SIZE_MAX);
    row[6] = !overflow && errno == ENOMEM;
    free(overflow);
    __atomic_add_fetch(&arg->probe->finished, 1, __ATOMIC_RELEASE);
    return (void *)(uintptr_t)(500 + arg->index);
}
#endif
