/* Peer forks at condition queue publication, notification and retirement. */
#include <pthread.h>
#include <semaphore.h>
#include <waste/wait.h>
#include <stdint.h>
#include <stdlib.h>
#include <unistd.h>
#include <sys/wait.h>

extern void __waste_condition_fork_set(uint32_t *, unsigned);
extern void __waste_condition_fork_arm(void);
extern void __waste_condition_mutex_set(pthread_mutex_t *, uint32_t *);
extern void __waste_condition_private_repair(pthread_mutex_t *);

static pthread_cond_t condition = PTHREAD_COND_INITIALIZER;
static pthread_mutex_t mutex = PTHREAD_MUTEX_INITIALIZER;
static sem_t ready;
static uint32_t gate[3], output[34], child_output[10], mutex_gate[2];
static pthread_mutex_t private_mutex = PTHREAD_MUTEX_INITIALIZER;
static unsigned mode;
static int channel[2];

static void transfer(int fd, void *data, unsigned length, int sending) {
    unsigned done = 0;
    while (done < length) {
        ssize_t n = sending ? write(fd, (char *)data + done, length - done) :
            read(fd, (char *)data + done, length - done);
        if (n <= 0) _Exit(90);
        done += (unsigned)n;
    }
}
static void observe_child(void) {
    __waste_condition_fork_set(NULL, mode);
    child_output[0] = condition._active == 0 && !condition._head && !condition._tail && !condition._mutex;
    child_output[1] = pthread_mutex_trylock(&mutex) == 0;
    child_output[2] = pthread_mutex_unlock(&mutex) == 0;
    child_output[3] = pthread_cond_signal(&condition) == 0;
    child_output[4] = pthread_cond_destroy(&condition) == 0;
    child_output[5] = pthread_cond_init(&condition, NULL) == 0;
    child_output[6] = pthread_mutex_lock(&mutex) == 0;
    child_output[7] = pthread_mutex_unlock(&mutex) == 0;
    child_output[8] = condition._active == 0 && !condition._head && !condition._tail && !condition._mutex;
    child_output[9] = pthread_cond_destroy(&condition) == 0 && pthread_mutex_destroy(&mutex) == 0;
    transfer(channel[1], child_output, sizeof(child_output), 1);
    _Exit(0);
}
static void *target(void *unused) {
    (void)unused;
    __waste_condition_fork_arm();
    if (pthread_mutex_lock(&mutex)) _Exit(92);
    int status = pthread_cond_wait(&condition, &mutex);
    output[17] = status == 0;
    output[18] = pthread_mutex_unlock(&mutex) == 0;
    return NULL;
}
static void *peer(void *unused) {
    (void)unused;
    if (pthread_mutex_lock(&mutex) || sem_post(&ready)) _Exit(93);
    int status = pthread_cond_wait(&condition, &mutex);
    output[19] = status == 0;
    output[20] = pthread_mutex_unlock(&mutex) == 0;
    return NULL;
}
static void *mutex_peer(void *unused) {
    (void)unused;
    int status = pthread_mutex_lock(&private_mutex);
    if (!status) status = pthread_mutex_unlock(&private_mutex);
    return (void *)(uintptr_t)(unsigned)status;
}
static void wait_gate(unsigned index) {
    while (!__atomic_load_n(gate + index, __ATOMIC_ACQUIRE))
        waste_wait_word(gate + index, 0, WASTE_WAIT_CLOCK_NONE, 0);
}
int main(int argc, char **argv) {
    if (argc != 2 || (mode = (unsigned)atoi(argv[1])) > 2 || pipe(channel)) return 94;
    output[0] = sem_init(&ready, 0, 0) == 0;
    if (!output[0]) return 94;
    __waste_condition_fork_set(gate, mode);
    pthread_t first, second;
    output[1] = pthread_create(&first, NULL, target, NULL) == 0;
    if (!output[1]) return 95;
    wait_gate(2); /* Target published its node and released the mutex. */
    output[2] = pthread_create(&second, NULL, peer, NULL) == 0;
    if (!output[2]) return 96;
    if (sem_wait(&ready) || pthread_mutex_lock(&mutex)) return 97;
    output[3] = condition._active == 2;
    if (mode) {
        if (pthread_cond_signal(&condition)) return 98;
    }
    if (pthread_mutex_unlock(&mutex)) return 99;
    wait_gate(0);
    pid_t child = fork();
    if (child < 0) return 91;
    if (!child) observe_child();
    output[4] = child > 0;
    uint32_t row[10];
    transfer(channel[0], row, sizeof(row), 0);
    for (unsigned i = 0; i < 10; i++) output[5 + i] = row[i];
    int status = -1;
    output[15] = waitpid(child, &status, 0) == child && status == 0;
    output[16] = condition._active == (mode == 0 ? 2u : 1u);
    if (pthread_mutex_lock(&mutex) || pthread_cond_broadcast(&condition) || pthread_mutex_unlock(&mutex)) return 100;
    __atomic_store_n(gate + 1, 1, __ATOMIC_RELEASE);
    waste_wake_word(gate + 1, 1);
    output[21] = pthread_join(first, NULL) == 0 && pthread_join(second, NULL) == 0;
    output[22] = !condition._active && !condition._head && !condition._tail && !condition._mutex;
    output[23] = !pthread_cond_destroy(&condition) && !pthread_mutex_destroy(&mutex) && !sem_destroy(&ready);
    /* A real contending thread has registered its mutex reference but is
     * gated before enrollment/acquisition. Fork after unlocking, while that
     * reference still exists. The private repair helper must clear it even
     * though the copied mutex is free. Application objects are not repaired
     * automatically; this test shim explicitly exercises the private helper. */
    __waste_condition_mutex_set(&private_mutex, mutex_gate);
    output[24] = pthread_mutex_lock(&private_mutex) == 0;
    output[25] = pthread_create(&second, NULL, mutex_peer, NULL) == 0;
    if (!output[25]) return 102;
    while (!__atomic_load_n(mutex_gate, __ATOMIC_ACQUIRE))
        waste_wait_word(mutex_gate, 0, WASTE_WAIT_CLOCK_NONE, 0);
    output[26] = __atomic_load_n(&private_mutex._waiters, __ATOMIC_ACQUIRE) == 1;
    output[27] = pthread_mutex_unlock(&private_mutex) == 0;
    child = fork();
    if (child < 0) return 103;
    if (!child) {
        uint32_t result[2];
        __waste_condition_private_repair(&private_mutex);
        result[0] = !private_mutex._state && !private_mutex._owner &&
            !private_mutex._depth && !private_mutex._waiters;
        result[1] = pthread_mutex_destroy(&private_mutex) == 0;
        transfer(channel[1], result, sizeof(result), 1);
        _Exit(0);
    }
    uint32_t result[2];
    transfer(channel[0], result, sizeof(result), 0);
    output[28] = result[0]; output[29] = result[1];
    status = -1;
    output[30] = waitpid(child, &status, 0) == child && status == 0;
    output[31] = !private_mutex._state && private_mutex._waiters == 1;
    __atomic_store_n(mutex_gate + 1, 1, __ATOMIC_RELEASE);
    waste_wake_word(mutex_gate + 1, 1);
    void *joined = (void *)1;
    output[32] = !pthread_join(second, &joined) && !joined;
    output[33] = private_mutex._waiters == 0 && pthread_mutex_destroy(&private_mutex) == 0;
    return write(1, output, sizeof(output)) == sizeof(output) ? 0 : 101;
}
