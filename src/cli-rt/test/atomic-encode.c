/* Export the first canonical atomic module and its authored assertions for an
 * independent host Wasm engine. No expected values are invented here. */
#include "wast/runner.h"
#include "wasm/encode.h"

#include <inttypes.h>
#include <stdio.h>
#include <stdlib.h>

static void json_string(const char *value) {
    putchar('"');
    for (const unsigned char *p = (const unsigned char *)value; *p; p++) {
        if (*p == '"' || *p == '\\') putchar('\\');
        if (*p < 32) printf("\\u%04x", (unsigned)*p);
        else putchar(*p);
    }
    putchar('"');
}

static int values(const wasm_value *items, int count) {
    putchar('[');
    for (int i = 0; i < count; i++) {
        if (i) putchar(',');
        if (items[i].type == WASM_VALTYPE_I32)
            printf("{\"type\":\"i32\",\"value\":\"%" PRId32 "\"}", items[i].i32);
        else if (items[i].type == WASM_VALTYPE_I64)
            printf("{\"type\":\"i64\",\"value\":\"%" PRId64 "\"}", items[i].i64);
        else return 0;
    }
    putchar(']');
    return 1;
}

int main(int argc, char **argv) {
    if (argc != 3) return 2;
    int failed = 1;
    wast_script *script = calloc(1, sizeof(*script));
    if (!script) return 1;
    if (wast_parse_file(argv[1], script) || script->error[0] || !script->group_count) {
        fprintf(stderr, "atomic reference parse: %s\n", script->error);
        goto done;
    }
    const wast_group *group = &script->groups[0];
    size_t length = 0;
    char error[256] = {0};
    uint8_t *binary = wast_encode_module(&group->module, &length, error);
    if (!binary) {
        fprintf(stderr, "atomic reference encode: %s\n", error);
        goto done;
    }
    FILE *file = fopen(argv[2], "wb");
    int written = file && fwrite(binary, 1, length, file) == length;
    if (file && fclose(file)) written = 0;
    free(binary);
    if (!written) goto done;
    putchar('[');
    for (int i = 0; i < group->assertion_count; i++) {
        const wast_assertion *a = &script->assertions[group->assertion_start + i];
        if (a->action_kind != WAST_ACTION_INVOKE || a->alt_count > 1 ||
            (a->kind != WAST_ASSERT_RETURN && a->kind != WAST_ASSERT_TRAP)) goto done;
        if (i) putchar(',');
        printf("{\"function\":");
        json_string(a->func_name);
        printf(",\"trap\":%s,\"args\":", a->kind == WAST_ASSERT_TRAP ? "true" : "false");
        if (!values(a->args, a->arg_count)) goto done;
        printf(",\"results\":");
        if (!values(a->alternatives[0], a->result_count)) goto done;
        putchar('}');
    }
    puts("]");
    failed = ferror(stdout) != 0;
done:
    wast_script_free(script);
    free(script);
    return failed;
}
