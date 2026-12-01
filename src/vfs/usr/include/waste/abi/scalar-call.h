#ifndef WASTE_ABI_SCALAR_CALL_H
#define WASTE_ABI_SCALAR_CALL_H
#include <stdint.h>

#define WASTE_SCALAR_CALL_VERSION 1
#define WASTE_SCALAR_CALL_MAX_ARGS 257
#define WASTE_SCALAR_VOID 0
#define WASTE_SCALAR_I32 1
#define WASTE_SCALAR_I64 2
#define WASTE_SCALAR_F32 3
#define WASTE_SCALAR_F64 4

/* Little-endian wasm32 wire words. Every scalar is copied by bytes; argument
 * and result storage need not have eight-byte alignment. No host pointers. */
typedef struct { uint32_t type, address; } waste_scalar_argument;
typedef struct {
    uint32_t version, flags, count, result_type, arguments, result;
} waste_scalar_request;
#endif
