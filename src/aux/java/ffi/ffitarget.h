#ifndef WASTE_LIBFFI_TARGET_H
#define WASTE_LIBFFI_TARGET_H
/* Private Java dependency profile. Values are guest words and table indices. */
typedef unsigned long ffi_arg;
typedef signed long ffi_sarg;
typedef enum ffi_abi {
    FFI_FIRST_ABI=0, FFI_WASTE_WASM32, FFI_LAST_ABI,
    FFI_DEFAULT_ABI=FFI_WASTE_WASM32
} ffi_abi;
#define FFI_CLOSURES 0
#define FFI_NATIVE_RAW_API 0
#define FFI_TARGET_SPECIFIC_VARIADIC 1
#endif
