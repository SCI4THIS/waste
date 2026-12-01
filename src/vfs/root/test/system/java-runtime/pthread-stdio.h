#ifndef JAVA_PTHREAD_STDIO_PROBE_H
#define JAVA_PTHREAD_STDIO_PROBE_H
#include <stdio.h>
#include <pthread.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include <errno.h>
#include <unistd.h>

/* The common CRT already binds this symbol to libc before import rewriting. */
#ifdef __cplusplus
extern "C" {
#endif
extern int fflush(FILE *) __attribute__((import_module("libc"), import_name("fflush")));

extern FILE *waste_fmemopen(void *, uint32_t, uint32_t, uint32_t);
extern uint32_t waste_file_length(FILE *);
#ifdef __cplusplus
}
#endif
struct stdio_probe {
    FILE *output, *input, *reader;
    unsigned ready, finished, reading, rows[4][8], seen[32], received;
    unsigned char bytes[2];
};
struct stdio_argument { struct stdio_probe *probe; unsigned index; };
struct stdio_write_argument { FILE *file; unsigned char byte; size_t count; };
static inline void *stdio_probe_pipe_writer(void *pointer) {
    struct stdio_write_argument *arg = (struct stdio_write_argument *)pointer;
    unsigned char *payload = (unsigned char *)malloc(131072);
    if (!payload) return NULL;
    memset(payload, arg->byte, 131072);
    arg->count = fwrite(payload, 1, 131072, arg->file);
    free(payload);
    return NULL;
}

static void *stdio_probe_worker(void *pointer) {
    struct stdio_argument *arg = (struct stdio_argument *)pointer;
    struct stdio_probe *probe = arg->probe;
    unsigned *row = probe->rows[arg->index];
    errno = 80 + arg->index;
    int tried = ftrylockfile(probe->output);
    row[0] = tried != 0;
    if (!tried) funlockfile(probe->output);
    __atomic_add_fetch(&probe->ready, 1, __ATOMIC_RELEASE);
    char *line = NULL;
    size_t capacity = 0;
    for (unsigned round = 0; round < 8; round++) {
        flockfile(probe->output); flockfile(probe->output);
        if (fprintf(probe->output, "[%u:", arg->index) != 3) row[1]++;
        usleep(1000);
        if (fputs("record]\n", probe->output) < 0) row[1]++;
        funlockfile(probe->output); funlockfile(probe->output);
        ssize_t count = getline(&line, &capacity, probe->input);
        unsigned tag = 99;
        if (count != 188 || memcmp(line, "line", 4) || line[6] != ':' || line[187] != '\n') row[2]++;
        else {
            tag = (unsigned)(line[4] - '0') * 10 + (unsigned)(line[5] - '0');
            if (tag >= 32) row[2]++;
            else __atomic_add_fetch(probe->seen + tag, 1, __ATOMIC_RELAXED);
            for (unsigned i = 7; i < 187; i++) if (line[i] != 'X') row[2]++;
        }
        char temporary[32], expected[32];
        FILE *file = waste_fmemopen(temporary, sizeof(temporary), 0, 2);
        if (!file || fputs("temporary", file) < 0) row[5]++;
        if (fflush(NULL)) row[6]++;
        if (file && fclose(file)) row[5]++;
        char *message = strerror(9000 + arg->index);
        usleep(1000);
        snprintf(expected, sizeof(expected), "errno %u", 9000 + arg->index);
        if (strcmp(message, expected)) row[7]++;
        row[4]++;
    }
    free(line);
    row[3] = errno;
    __atomic_add_fetch(&probe->finished, 1, __ATOMIC_RELEASE);
    return (void *)(uintptr_t)(700 + arg->index);
}
static inline void *stdio_probe_reader(void *pointer) {
    struct stdio_probe *probe = (struct stdio_probe *)pointer;
    __atomic_store_n(&probe->reading, 1, __ATOMIC_RELEASE);
    probe->received = fread(probe->bytes, 1, 2, probe->reader);
    return (void *)(uintptr_t)probe->received;
}
#endif
