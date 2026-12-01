#include <stdint.h>
extern void java_key_destructor(void *)
    __attribute__((import_module("java-keys"), import_name("java_key_destructor")));
uint32_t java_key_import_address(void) { return (uint32_t)(uintptr_t)java_key_destructor; }
