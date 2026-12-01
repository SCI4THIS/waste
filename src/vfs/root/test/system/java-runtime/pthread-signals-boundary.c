#include <signal.h>
#include <pthread.h>
void thread_signal_declarations(void) {
    (void)&pthread_kill; (void)&pthread_sigmask; (void)&sigwait; (void)&sigwaitinfo; (void)&sigtimedwait;
}
#ifdef WASTE_SHARED_MEMORY_V1
_Static_assert(sizeof(pthread_t)==8,"thread signal handles remain full-width");
#endif

_Static_assert(sizeof(siginfo_t)==128,"signal info preserves waitid ABI");
