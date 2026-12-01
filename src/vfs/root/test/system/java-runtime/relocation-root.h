#ifndef WASTE_RELOCATION_ROOT_H
#define WASTE_RELOCATION_ROOT_H
#ifdef __cplusplus
extern "C" {
#endif
int reloc_root_data = 700;
int reloc_self_data = 800;
#ifdef __wasm__
__attribute__((export_name("reloc_root_function")))
#endif
int reloc_root_function(int n) { return 700 + n; }
#ifdef __cplusplus
}
#endif
#endif
