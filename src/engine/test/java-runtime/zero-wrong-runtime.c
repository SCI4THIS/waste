/* A known runtime name with an incompatible signature must fail validation. */
extern int sigpending(void *, int);
int main(int argc, char **argv) { return sigpending(argv, argc); }
