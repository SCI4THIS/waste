#include <stdint.h>
#include <stdlib.h>
#include <unistd.h>
#include <errno.h>

static void probe(unsigned phase) {
    uint32_t row[3] = {phase, 0, 0};
    row[1] = fork() == -1;
    row[2] = (uint32_t)errno;
    int ready = atoi(getenv("LOADER_FORK_READY"));
    int gate = atoi(getenv("LOADER_FORK_GATE"));
    if (write(ready, row, sizeof(row)) != sizeof(row)) _Exit(87);
    char byte;
    if (read(gate, &byte, 1) != 1) _Exit(88);
}
__attribute__((constructor)) static void initialize(void) { probe(0); }
void __wasm_call_dtors(void) { probe(1); }
