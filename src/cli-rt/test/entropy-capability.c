/* Public native session capability injection. Guest assertions remain in WAST;
 * this host probe checks absent/error/interrupted entropy and reuse after abort. */
#define _POSIX_C_SOURCE 200809L
#include "waste.h"
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

static unsigned mode, calls;
static uint64_t monotonic(void *opaque) {
    (void)opaque;
    struct timespec value;
    if (clock_gettime(CLOCK_MONOTONIC, &value)) abort();
    return (uint64_t)value.tv_sec * UINT64_C(1000000000) + value.tv_nsec;
}
static int random_bytes(void *opaque, void *buffer, uint32_t length) {
    (void)opaque; calls++;
    if (mode == 1) return -5;
    if (mode == 4) return 1;
    if (mode == 2 && calls == 1) return -4;
    memset(buffer, 0x5a, length);
    return 0;
}
static uint8_t *read_bytes(const char *path, uint32_t *length) {
    FILE *file = fopen(path, "rb");
    if (!file) return NULL;
    if (fseek(file, 0, SEEK_END)) { fclose(file); return NULL; }
    long size = ftell(file);
    if (size <= 0 || (uint64_t)size > UINT32_MAX || fseek(file, 0, SEEK_SET)) { fclose(file); return NULL; }
    uint8_t *bytes = malloc((size_t)size);
    if (!bytes || fread(bytes, 1, (size_t)size, file) != (size_t)size) { free(bytes); fclose(file); return NULL; }
    fclose(file); *length = (uint32_t)size; return bytes;
}
int main(int argc, char **argv) {
    if (argc != 3) return 2;
    uint32_t guest_size = 0, libc_size = 0;
    uint8_t *guest = read_bytes(argv[1], &guest_size), *libc = read_bytes(argv[2], &libc_size);
    if (!guest || !libc) { free(guest); free(libc); return 2; }
    waste_error error = {0};
    const unsigned modes[] = {0, 1, 4, 2, 3};
    for (unsigned test = 0; test < 5; test++) {
        mode = modes[test];
        calls = 0;
        waste_session_options options;
        waste_session_options_init(&options);
        options.monotonic_ns = monotonic; options.timeout_ms = 5000;
        options.random_bytes = mode ? random_bytes : NULL;
        waste_session *session = NULL;
        if (waste_session_create(&options, &session, &error) != WASTE_OK) goto failed;
        int ok = waste_session_mkdir(session, "/usr/lib/waste", 0755, &error) == WASTE_OK &&
            waste_session_mkdir(session, "/usr/lib/waste/shared-v1", 0755, &error) == WASTE_OK &&
            waste_session_put_file(session, "/usr/bin/thread-probe", guest, guest_size, 0755, &error) == WASTE_OK &&
            waste_session_put_file(session, "/usr/lib/waste/shared-v1/libc.so.wasm", libc, libc_size, 0644, &error) == WASTE_OK;
        const char *arguments[] = {"entropy"};
        ok = ok && waste_session_start(session, "/usr/bin/thread-probe", arguments, 1, NULL, 0, &error) == WASTE_OK;
        waste_session_result result = {0};
        while (ok) {
            ok = waste_session_inspect(session, &result) == WASTE_OK;
            if (!ok || result.state >= WASTE_SESSION_EXITED) break;
            ok = waste_session_step(session, &error) == WASTE_OK;
        }
        ok = ok && (mode < 2 || mode == 4 ? result.state == WASTE_SESSION_SIGNALED && result.signal == 6 :
            result.state == WASTE_SESSION_EXITED && result.exit_code == 0);
        ok = ok && calls == (mode == 0 ? 0u : mode == 2 ? 2u : 1u);
        waste_session_delete(&session);
        if (!ok) goto failed;
    }
    free(guest); free(libc);
    puts("Native entropy capabilities: 5 cases passed (absent, error, invalid status, interruption, success), with session reuse");
    return 0;
failed:
    fprintf(stderr, "entropy capability mode %u failed: %s\n", mode, error.message);
    free(guest); free(libc); return 1;
}
