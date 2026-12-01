/* Valid C, incompatible with the actual installed provider's one-argument ABI. */
extern void *malloc(unsigned, unsigned);
int main(void) { return malloc(1, 2) != 0; }
