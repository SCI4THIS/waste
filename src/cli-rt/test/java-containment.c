/* Real JVM failure/reuse through the public native embedding API in one host
 * process. Assets are a generated TSV: guest path, host path, octal mode. */
#define _POSIX_C_SOURCE 200809L
#include "include/waste.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

typedef struct {
    char guest[256];
    uint8_t *bytes;
    uint32_t length, mode;
} asset;
static asset assets[512];
static unsigned asset_count, checks;
static waste_error error;
static FILE *entropy;
#define CHECK(value) do { checks++; if (!(value)) { \
    fprintf(stderr, "native Java containment:%d: %s (%s)\n", __LINE__, #value, error.message); \
    exit(1); \
} } while (0)

static uint64_t read_clock(clockid_t id) {
    struct timespec now;
    CHECK(!clock_gettime(id, &now));
    return (uint64_t)now.tv_sec * UINT64_C(1000000000) + (uint64_t)now.tv_nsec;
}
static uint64_t monotonic(void *context) {
    (void)context;
    return read_clock(CLOCK_MONOTONIC);
}
static uint64_t realtime(void *context) {
    (void)context;
    return read_clock(CLOCK_REALTIME);
}
static int32_t random_bytes(void *context, void *bytes, uint32_t length) {
    (void)context;
    return fread(bytes, 1, length, entropy) == length ? 0 : -5;
}
static void load_assets(const char *manifest) {
    FILE *file = fopen(manifest, "r");
    CHECK(file != NULL);
    char line[1536], host[1024], mode[16];
    while (fgets(line, sizeof(line), file)) {
        CHECK(strchr(line, '\n') != NULL && asset_count < 512);
        asset *item = &assets[asset_count];
        int used = 0;
        CHECK(sscanf(line, "%255[^\t]\t%1023[^\t]\t%15[0-7]%n",
            item->guest, host, mode, &used) == 3 && !strcmp(line + used, "\n"));
        char *end = NULL;
        unsigned long value = strtoul(mode, &end, 8);
        CHECK(end && !*end && value <= 0777 && item->guest[0] == '/');
        item->mode = (uint32_t)value;
        FILE *input = fopen(host, "rb");
        CHECK(input != NULL && !fseek(input, 0, SEEK_END));
        long length = ftell(input);
        CHECK(length >= 0 && (unsigned long)length <= UINT32_MAX && !fseek(input, 0, SEEK_SET));
        item->length = (uint32_t)length;
        item->bytes = malloc((size_t)length + 1);
        CHECK(item->bytes != NULL && fread(item->bytes, 1, (size_t)length, input) == (size_t)length);
        CHECK(!fclose(input));
        asset_count++;
    }
    CHECK(!ferror(file) && !fclose(file) && asset_count > 0);
}
static waste_session *create(void) {
    waste_session_options options;
    waste_session_options_init(&options);
    options.monotonic_ns = monotonic;
    options.realtime_ns = realtime;
    options.random_bytes = random_bytes;
    options.max_filesystem_bytes = 128 * 1024 * 1024;
    options.max_memory_pages = 2048;
    options.max_output_bytes = 1024 * 1024;
    options.timeout_ms = 300000;
    options.quantum_ms = 10;
    waste_session *session = NULL;
    CHECK(waste_session_create(&options, &session, &error) == WASTE_OK);
    CHECK(waste_session_set_thread_limit(session, 64, &error) == WASTE_OK);
    for (unsigned i = 0; i < asset_count; i++) {
        char parent[256];
        memcpy(parent, assets[i].guest, strlen(assets[i].guest) + 1);
        for (char *slash = parent + 1; (slash = strchr(slash, '/')) != NULL; slash++) {
            *slash = '\0';
            waste_session_file_info info;
            waste_status status = waste_session_stat(session, parent, &info, &error);
            if (status == WASTE_ERROR_NOT_FOUND)
                CHECK(waste_session_mkdir(session, parent, 0755, &error) == WASTE_OK);
            else CHECK(status == WASTE_OK && info.kind == 2);
            *slash = '/';
        }
        CHECK(waste_session_put_file(session, assets[i].guest, assets[i].bytes,
            assets[i].length, assets[i].mode, &error) == WASTE_OK);
    }
    return session;
}
static waste_session_result run(waste_session *session, const char *const *args, uint32_t count) {
    CHECK(waste_session_start(session, "/usr/bin/java", args, count, NULL, 0, &error) == WASTE_OK);
    CHECK(waste_session_input(session, NULL, 0, 1, &error) == WASTE_OK);
    waste_session_result result;
    CHECK(waste_session_inspect(session, &result) == WASTE_OK);
    while (result.state < WASTE_SESSION_EXITED) {
        CHECK(waste_session_step(session, &error) == WASTE_OK);
        CHECK(waste_session_inspect(session, &result) == WASTE_OK);
    }
    return result;
}
static char *output(waste_session *session, const waste_session_result *result) {
    uint64_t total = (uint64_t)result->stdout_bytes + result->stderr_bytes;
    CHECK(total <= 1024 * 1024);
    char *text = malloc((size_t)total + 1);
    CHECK(text != NULL);
    uint32_t copied;
    CHECK(waste_session_copy_output(session, 1, 0, (uint8_t *)text, result->stdout_bytes,
        &copied, &error) == WASTE_OK && copied == result->stdout_bytes);
    CHECK(waste_session_copy_output(session, 2, 0, (uint8_t *)text + result->stdout_bytes,
        result->stderr_bytes, &copied, &error) == WASTE_OK && copied == result->stderr_bytes);
    text[total] = '\0';
    return text;
}
int main(int argc, char **argv) {
    CHECK(argc == 2);
    load_assets(argv[1]);
    entropy = fopen("/dev/urandom", "rb");
    CHECK(entropy != NULL);
    const char *modes[] = {"4", "10"};
    for (unsigned i = 0; i < 2; i++) {
        waste_session *session = create();
        const char *args[] = {"-cp", "/tmp", "JavaExternalJniFaultProbe", modes[i]};
        waste_session_result result = run(session, args, 4);
        char *text = output(session, &result);
        CHECK(result.state == (i ? WASTE_SESSION_SIGNALED : WASTE_SESSION_TRAPPED));
        CHECK(result.signal == (i ? 6u : 7u));
        CHECK(strstr(text, "before-external-jni-fault") && !strstr(text, "after-external-jni-fault") &&
            !strstr(text, "unexpected-fatal-shutdown-hook"));
        CHECK(!i || strstr(text, "WASTE injected JNI FatalError"));
        free(text);
        waste_session_delete(&session);
        session = create();
        const char *version[] = {"-version"};
        result = run(session, version, 1);
        text = output(session, &result);
        CHECK(result.state == WASTE_SESSION_EXITED && result.exit_code == 0 &&
            strstr(text, "OpenJDK Zero VM"));
        free(text);
        waste_session_delete(&session);
        printf("PASS native embedding JVM fault %s and same-host Java recovery\n", modes[i]);
        fflush(stdout);
    }
    CHECK(!fclose(entropy));
    for (unsigned i = 0; i < asset_count; i++) free(assets[i].bytes);
    printf("native embedding JVM containment: 2 faults, 2 recovery sessions, %u checks passed\n", checks);
    return 0;
}
