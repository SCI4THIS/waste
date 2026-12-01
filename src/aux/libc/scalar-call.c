#include <waste/scalar-call.h>
extern int call_scalar(uint32_t, const waste_scalar_request *)
    __attribute__((import_module("waste_kernel"), import_name("call_scalar_v1")));
int waste_call_scalar(uint32_t target, const waste_scalar_request *request) {
    return call_scalar(target, request);
}
