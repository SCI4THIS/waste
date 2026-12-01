#if defined(PROVIDE_OPTIONAL)
int optional_data = 37;
int optional_function(int value) { return value + 19; }
#else
#if defined(REQUIRE_OPTIONAL)
#define OPTIONAL
#else
#define OPTIONAL __attribute__((weak))
#endif
extern OPTIONAL int optional_data;
extern OPTIONAL int optional_function(int value);

int *weak_data_address(void) { return &optional_data; }
int (*weak_function_address(void))(int) { return optional_function; }
int weak_call(void) { return optional_function(7); }
#endif
