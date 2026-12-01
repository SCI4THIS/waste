/* Clang's hosted wasm32 C++ main(argc, argv) is named __main_argc_argv.
 * A no-argument main already has a strong main wrapper. Both use WASTE's
 * ordinary shared CRT and process startup; this weak adapter covers the former. */
extern int __main_argc_argv(int argc, char **argv);

__attribute__((weak)) int main(int argc, char **argv) {
    return __main_argc_argv(argc, argv);
}
