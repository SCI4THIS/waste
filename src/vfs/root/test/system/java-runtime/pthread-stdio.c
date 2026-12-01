/* Capture observations only. Canonical WAST owns all expected outcomes. */
#include "pthread-stdio.h"
#include <dlfcn.h>

static struct stdio_probe probe;
static unsigned output[136];
static unsigned char written[4096], input[32 * 188], independent[32];

int main(void) {
    pthread_t ids[4], reader;
    struct stdio_argument args[4];
    void *result = NULL;
    output[0] = sizeof(FILE *);
    void *library = dlopen("/tmp/java-stdio.so.wasm", RTLD_NOW | RTLD_LOCAL);
    void *(*foreign)(void *) = library ? (void *(*)(void *))dlsym(library, "java_stdio_worker") : NULL;
    void *(*foreign_read)(void *) = library ? (void *(*)(void *))dlsym(library, "java_stdio_reader") : NULL;
    output[1] = foreign != NULL; output[2] = foreign_read != NULL;
    if (!foreign || !foreign_read) goto finish;
    for (unsigned i = 0; i < 32; i++) {
        unsigned char *line = input + i * 188;
        memcpy(line, "line", 4); line[4] = '0' + i / 10; line[5] = '0' + i % 10; line[6] = ':';
        memset(line + 7, 'X', 180); line[187] = '\n';
    }
    probe.output = waste_fmemopen(written, sizeof(written), 0, 6);
    probe.input = waste_fmemopen(input, sizeof(input), sizeof(input), 1);
    output[3] = probe.output != NULL; output[4] = probe.input != NULL;
    if (!probe.output || !probe.input) goto finish;
    errno = 77;
    flockfile(probe.output); output[9] = ftrylockfile(probe.output); output[10] = errno;
    for (unsigned i = 0; i < 4; i++) {
        args[i] = (struct stdio_argument){&probe, i};
        output[5 + i] = pthread_create(ids + i, NULL, i & 1 ? foreign : stdio_probe_worker, args + i);
        if (output[5 + i]) goto finish;
    }
    while (__atomic_load_n(&probe.ready, __ATOMIC_ACQUIRE) != 4) usleep(1000);
    funlockfile(probe.output); usleep(3000);
    output[11] = __atomic_load_n(&probe.finished, __ATOMIC_ACQUIRE);
    funlockfile(probe.output); output[12] = errno;
    for (unsigned i = 0; i < 4; i++) {
        output[13 + i * 2] = pthread_join(ids[i], &result); output[14 + i * 2] = (uintptr_t)result;
    }
    output[21] = waste_file_length(probe.output);
    for (unsigned offset = 0; offset < output[21] && offset + 11 <= sizeof(written); offset += 11) {
        unsigned tag = (unsigned)(written[offset + 1] - '0');
        if (written[offset] != '[' || tag >= 4 || memcmp(written + offset + 2, ":record]\n", 9)) output[22]++;
        else output[23 + tag]++;
    }
    output[27] = fgetc(probe.input); output[28] = feof(probe.input);
    output[29] = ungetc('Q', probe.input); output[30] = feof(probe.input); output[31] = fgetc(probe.input);
    output[32] = fflush(NULL);
    int descriptors[2];
    output[33] = pipe(descriptors);
    if (output[33]) goto finish;
    probe.reader = fdopen(descriptors[0], "r"); output[34] = probe.reader != NULL;
    if (!probe.reader) goto finish;
    output[35] = setvbuf(probe.reader, NULL, _IONBF, 0);
    output[36] = pthread_create(&reader, NULL, foreign_read, &probe);
    if (output[36]) goto finish;
    while (!__atomic_load_n(&probe.reading, __ATOMIC_ACQUIRE)) usleep(1000);
    int busy = 0;
    for (unsigned i = 0; i < 1000; i++) {
        busy = ftrylockfile(probe.reader);
        if (busy) break;
        funlockfile(probe.reader); usleep(1000);
    }
    output[37] = busy != 0;
    FILE *other = waste_fmemopen(independent, sizeof(independent), 0, 2);
    output[38] = other ? fwrite("yes", 1, 3, other) : 0;
    output[39] = fflush(NULL);
    output[40] = write(descriptors[1], "OK", 2); output[41] = close(descriptors[1]);
    output[42] = pthread_join(reader, &result); output[43] = (uintptr_t)result;
    output[44] = probe.bytes[0] | (unsigned)probe.bytes[1] << 8; output[45] = probe.received;
    output[46] = fgetc(probe.reader); output[47] = feof(probe.reader); output[48] = fclose(probe.reader);
    FILE *disk = fopen("/tmp/java-stdio-position", "w+"); output[49] = disk != NULL;
    if (!disk) goto finish;
    char buffer[4];
    output[50] = fwrite("abcdef", 1, 6, disk); output[51] = ftell(disk);
    output[52] = fseek(disk, 0, SEEK_SET); output[53] = setvbuf(disk, buffer, _IOFBF, sizeof(buffer));
    output[54] = fgetc(disk); output[55] = __freadahead(disk); output[56] = ftell(disk);
    output[57] = ungetc('Z', disk); output[58] = ftell(disk); output[59] = fseek(disk, 0, SEEK_CUR);
    output[60] = fgetc(disk); output[61] = fflush(disk); output[62] = ftell(disk);
    output[63] = fclose(disk) + fclose(other) + fclose(probe.input) + fclose(probe.output);
    if (dlclose(library)) output[63]++;
    output[128] = pipe(descriptors);
    if (output[128]) goto finish;
    FILE *writer = fdopen(descriptors[1], "w"); output[129] = writer != NULL;
    if (!writer) goto finish;
    struct stdio_write_argument writers[2] = {{writer, 'A', 0}, {writer, 'B', 0}};
    output[130] = pthread_create(ids, NULL, stdio_probe_pipe_writer, writers);
    output[130] += pthread_create(ids + 1, NULL, stdio_probe_pipe_writer, writers + 1);
    if (output[130]) goto finish;
    unsigned char block[4096], first = 0;
    while (output[131] < 262144) {
        ssize_t received = read(descriptors[0], block, sizeof(block));
        if (received <= 0) break;
        if (!first) first = block[0];
        for (unsigned i = 0; i < (unsigned)received; i++) {
            unsigned char expected = output[131] + i < 131072 ? first : first == 'A' ? 'B' : 'A';
            if ((first != 'A' && first != 'B') || block[i] != expected) output[132]++;
        }
        output[131] += (unsigned)received;
    }
    output[133] = pthread_join(ids[0], NULL) + pthread_join(ids[1], NULL);
    output[134] = writers[0].count + writers[1].count;
    output[135] = fclose(writer) + close(descriptors[0]);
finish:
    memcpy(output + 64, probe.rows, sizeof(probe.rows));
    memcpy(output + 96, probe.seen, sizeof(probe.seen));
    return write(1, output, sizeof(output)) == sizeof(output) ? 0 : 3;
}
