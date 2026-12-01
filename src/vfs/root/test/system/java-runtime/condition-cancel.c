/* A signaled waiter cannot consume its peer's notification by cancellation.
 * Covers notification-before-cancel, cancel-before-notification, cancel without
 * signal, chained replacement, broadcast + later waiter, destruction/reuse
 * during mutex reacquisition, and disabled cancellation. */
#include <pthread.h>
#include <sched.h>
#include <stdint.h>
#include <string.h>
#include <unistd.h>
#include <stdlib.h>

static pthread_mutex_t mutex = PTHREAD_MUTEX_INITIALIZER;
static pthread_cond_t condition = PTHREAD_COND_INITIALIZER;
static pthread_cond_t *active_cond = &condition;
static unsigned mode, disable_wait[3];
static volatile uint32_t ready[3];
static unsigned cleanup_calls[3], unlocked[3], returned[3], disabled[3];
static uint32_t output[128], used;
static void emit(int value) { output[used++] = !!value; }
typedef struct { unsigned index; uint32_t canary[16]; } cleanup_argument;
static void cleanup(void *pointer) {
    cleanup_argument *argument = pointer;
    unsigned index = argument->index;
    cleanup_calls[index]++;
    for (unsigned i = 0; i < 16; i++)
        if (argument->canary[i] != UINT32_C(0xb7000000) + i) _Exit(80);
    if (!index) {
        int old = -1;
        disabled[index] = !pthread_setcancelstate(PTHREAD_CANCEL_DISABLE, &old) && old == PTHREAD_CANCEL_DISABLE;
    }
    unlocked[index] = !pthread_mutex_unlock(&mutex);
}
static void *worker(void *pointer) {
    unsigned index = (unsigned)(uintptr_t)pointer;
    cleanup_argument argument = {.index = index};
    for (unsigned i = 0; i < 16; i++) argument.canary[i] = UINT32_C(0xb7000000) + i;
    if (pthread_mutex_lock(&mutex)) _Exit(81);
    if (disable_wait[index] && pthread_setcancelstate(PTHREAD_CANCEL_DISABLE, NULL)) _Exit(91);
    pthread_cleanup_push(cleanup, &argument);
    __atomic_store_n(&ready[index], 1, __ATOMIC_RELEASE);
    struct timespec deadline = {INT64_C(0x100000000), 0};
    int status = mode == 0 ? pthread_cond_wait(active_cond, &mutex) :
        mode == 1 ? pthread_cond_timedwait(active_cond, &mutex, &deadline) :
        pthread_cond_clockwait(active_cond, &mutex, CLOCK_MONOTONIC, &deadline);
    if (status) _Exit(82);
    returned[index]++;
    pthread_cleanup_pop(1);
    if (disable_wait[index]) {
        if (pthread_setcancelstate(PTHREAD_CANCEL_ENABLE, NULL)) _Exit(92);
        pthread_testcancel();
    }
    return (void *)77;
}
static void reset_slots(void) {
    for (unsigned i = 0; i < 3; i++)
        ready[i] = cleanup_calls[i] = unlocked[i] = returned[i] = disabled[i] = disable_wait[i] = 0;
}
static void enroll(pthread_t *thread, unsigned index, unsigned expected) {
    if (pthread_create(thread, NULL, worker, (void *)(uintptr_t)index)) _Exit(83);
    while (!__atomic_load_n(&ready[index], __ATOMIC_ACQUIRE)) sched_yield();
    /* Acquiring this mutex after ready proves the waiter published its node
     * and released the mutex. Queue order is therefore deterministic. */
    if (pthread_mutex_lock(&mutex)) _Exit(84);
    emit(active_cond->_active == expected);
    if (pthread_mutex_unlock(&mutex)) _Exit(85);
}
static void reinit_condition(void) {
    emit(!pthread_cond_destroy(&condition));
    emit(!pthread_cond_init(&condition, NULL));
}
int main(void) {
    /* Cases 0..2: notification-before-cancel for wait, timedwait, clockwait (3 * 11 = 33). */
    for (mode = 0; mode < 3; mode++) {
        reset_slots();
        pthread_t first, second;
        enroll(&first, 0, 1);
        enroll(&second, 1, 2);
        if (pthread_mutex_lock(&mutex)) return 86;
        emit(!pthread_cond_signal(&condition));
        emit(!pthread_cancel(first));
        if (pthread_mutex_unlock(&mutex)) return 87;
        void *value = NULL;
        emit(!pthread_join(first, &value) && value == PTHREAD_CANCELED);
        emit(cleanup_calls[0] == 1 && unlocked[0] && disabled[0] && !returned[0]);
        if (pthread_mutex_lock(&mutex)) return 88;
        emit(condition._active == 0 && condition._head == 0);
        if (pthread_cond_broadcast(&condition) || pthread_mutex_unlock(&mutex)) return 89;
        value = NULL;
        emit(!pthread_join(second, &value) && value == (void *)77);
        emit(cleanup_calls[1] == 1 && unlocked[1] && returned[1] == 1);
        reinit_condition();
    }
    mode = 0;
    /* Case 3: cancel-before-notification (11 words). */
    {
        reset_slots();
        pthread_t first, second;
        enroll(&first, 0, 1);
        enroll(&second, 1, 2);
        if (pthread_mutex_lock(&mutex)) return 86;
        emit(!pthread_cancel(first));
        emit(!pthread_cond_signal(&condition));
        if (pthread_mutex_unlock(&mutex)) return 87;
        void *value = NULL;
        emit(!pthread_join(first, &value) && value == PTHREAD_CANCELED);
        emit(cleanup_calls[0] == 1 && unlocked[0] && disabled[0] && !returned[0]);
        if (pthread_mutex_lock(&mutex)) return 88;
        emit(condition._active == 0 && condition._head == 0);
        if (pthread_cond_broadcast(&condition) || pthread_mutex_unlock(&mutex)) return 89;
        value = NULL;
        emit(!pthread_join(second, &value) && value == (void *)77);
        emit(cleanup_calls[1] == 1 && unlocked[1] && returned[1] == 1);
        reinit_condition();
    }
    /* Case 4: cancel without notification leaves peer queued (10 words). */
    {
        reset_slots();
        pthread_t first, second;
        enroll(&first, 0, 1);
        enroll(&second, 1, 2);
        if (pthread_mutex_lock(&mutex)) return 86;
        emit(!pthread_cancel(first));
        if (pthread_mutex_unlock(&mutex)) return 87;
        void *value = NULL;
        emit(!pthread_join(first, &value) && value == PTHREAD_CANCELED);
        emit(cleanup_calls[0] == 1 && unlocked[0] && !returned[0]);
        if (pthread_mutex_lock(&mutex)) return 88;
        emit(condition._active == 1 && condition._head != 0);
        emit(!pthread_cond_signal(&condition));
        if (pthread_mutex_unlock(&mutex)) return 89;
        value = NULL;
        emit(!pthread_join(second, &value) && value == (void *)77);
        emit(cleanup_calls[1] == 1 && unlocked[1] && returned[1] == 1);
        reinit_condition();
    }
    /* Case 5: chained cancellation across two signaled waiters wakes third (9 words). */
    {
        reset_slots();
        pthread_t first, second, third;
        enroll(&first, 0, 1);
        enroll(&second, 1, 2);
        enroll(&third, 2, 3);
        if (pthread_mutex_lock(&mutex)) return 86;
        emit(!pthread_cond_signal(&condition));
        emit(!pthread_cancel(first));
        emit(!pthread_cancel(second));
        if (pthread_mutex_unlock(&mutex)) return 87;
        void *v1 = NULL, *v2 = NULL, *v3 = NULL;
        emit(!pthread_join(first, &v1) && v1 == PTHREAD_CANCELED);
        emit(!pthread_join(second, &v2) && v2 == PTHREAD_CANCELED);
        if (pthread_mutex_lock(&mutex)) return 88;
        emit(condition._active == 0 && condition._head == 0);
        if (pthread_cond_broadcast(&condition) || pthread_mutex_unlock(&mutex)) return 89;
        emit(!pthread_join(third, &v3) && v3 == (void *)77);
        emit(cleanup_calls[2] == 1 && unlocked[2] && returned[2] == 1);
        reinit_condition();
    }
    /* Case 6: broadcast + canceled waiter does not spuriously wake later waiter (10 words). */
    {
        reset_slots();
        pthread_t first, second, third;
        enroll(&first, 0, 1);
        enroll(&second, 1, 2);
        if (pthread_mutex_lock(&mutex)) return 86;
        emit(!pthread_cond_broadcast(&condition));
        emit(!pthread_cancel(first));
        if (pthread_mutex_unlock(&mutex)) return 87;
        void *v1 = NULL, *v2 = NULL, *v3 = NULL;
        emit(!pthread_join(first, &v1) && v1 == PTHREAD_CANCELED);
        emit(!pthread_join(second, &v2) && v2 == (void *)77 && returned[1] == 1);
        enroll(&third, 2, 1);
        if (pthread_mutex_lock(&mutex)) return 88;
        emit(condition._active == 1 && condition._head != 0);
        emit(!pthread_cond_signal(&condition));
        if (pthread_mutex_unlock(&mutex)) return 89;
        emit(!pthread_join(third, &v3) && v3 == (void *)77 && returned[2] == 1);
        reinit_condition();
    }
    /* Case 7: destroy and poison/free or reuse condition before notified/canceled waiter gets mutex (11 words). */
    {
        reset_slots();
        pthread_cond_t *heap_cond = malloc(sizeof(*heap_cond));
        if (!heap_cond || pthread_cond_init(heap_cond, NULL)) return 93;
        active_cond = heap_cond;
        pthread_t first, second;
        enroll(&first, 0, 1);
        if (pthread_mutex_lock(&mutex)) return 86;
        emit(!pthread_cond_signal(heap_cond));
        emit(!pthread_cancel(first));
        emit(!pthread_cond_destroy(heap_cond));
        memset(heap_cond, 0xa5, sizeof(*heap_cond));
        free(heap_cond);
        if (pthread_mutex_unlock(&mutex)) return 87;
        void *value = NULL;
        emit(!pthread_join(first, &value) && value == PTHREAD_CANCELED);
        emit(cleanup_calls[0] == 1 && unlocked[0] && !returned[0]);
        active_cond = &condition;
        reset_slots();
        enroll(&first, 0, 1);
        if (pthread_mutex_lock(&mutex)) return 86;
        emit(!pthread_cond_signal(&condition));
        emit(!pthread_cancel(first));
        reinit_condition();
        if (pthread_mutex_unlock(&mutex)) return 87;
        value = NULL;
        emit(!pthread_join(first, &value) && value == PTHREAD_CANCELED);
        enroll(&second, 1, 1);
        if (pthread_mutex_lock(&mutex)) return 88;
        emit(!pthread_cond_signal(&condition));
        if (pthread_mutex_unlock(&mutex)) return 89;
        value = NULL;
        emit(!pthread_join(second, &value) && value == (void *)77 && returned[1] == 1);
        reinit_condition();
    }
    /* Case 8: disabled cancellation owns notification and keeps peer queued (9 words). */
    {
        reset_slots();
        disable_wait[0] = 1;
        pthread_t first, second;
        enroll(&first, 0, 1);
        enroll(&second, 1, 2);
        if (pthread_mutex_lock(&mutex)) return 86;
        emit(!pthread_cond_signal(&condition));
        emit(!pthread_cancel(first));
        if (pthread_mutex_unlock(&mutex)) return 87;
        void *v1 = NULL, *v2 = NULL;
        emit(!pthread_join(first, &v1) && v1 == PTHREAD_CANCELED);
        emit(returned[0] == 1 && cleanup_calls[0] == 1 && unlocked[0]);
        if (pthread_mutex_lock(&mutex)) return 88;
        emit(condition._active == 1 && condition._head != 0);
        emit(!pthread_cond_signal(&condition));
        if (pthread_mutex_unlock(&mutex)) return 89;
        emit(!pthread_join(second, &v2) && v2 == (void *)77 && returned[1] == 1);
    }
    emit(!pthread_cond_destroy(&condition) && !pthread_mutex_destroy(&mutex));
    return write(1, output, used * 4) == (ssize_t)(used * 4) ? 0 : 90;
}
