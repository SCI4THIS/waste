/* Real pinned HotSpot Atomic API over the WASTE target; expectations are WAST. */
#include "runtime/atomic.hpp"
#include <pthread.h>
#include <unistd.h>

static volatile uint32_t constructed, flag, acknowledged;
static volatile uint64_t counter = UINT64_C(1) << 40;
static uint32_t payload, sum;
static thread_local uint32_t local_value = 23;
static struct Startup {
    Startup() { Atomic::store(&constructed, uint32_t(1)); }
} startup;

static void *consumer(void *) {
    for (uint32_t i = 1; i <= 32; i++) {
        while (Atomic::load_acquire(&flag) != i) usleep(100);
        sum += payload;
        Atomic::add(&counter, uint64_t(1));
        Atomic::release_store(&acknowledged, i);
    }
    return nullptr;
}

#ifdef WASTE_ZERO_MAIN_NO_ARGS
int main() {
#else
int main(int, char **) {
#endif
    uint32_t rows[44] = {};
    rows[0] = sizeof(void *);
    rows[1] = sizeof(long);
    rows[2] = sizeof(pthread_t);
    rows[3] = sizeof(jlong);
    rows[4] = Atomic::load(&constructed);
    rows[5] = local_value;
    volatile uint64_t word = 7;
    Atomic::store(&word, uint64_t(9));
    rows[6] = Atomic::cmpxchg(&word, uint64_t(9), uint64_t(15));
    rows[7] = Atomic::add(&word, uint64_t(4));
    rows[8] = Atomic::load(&word);
    volatile uint32_t packed = UINT32_C(0xaabbcc7f);
    rows[9] = Atomic::cmpxchg(reinterpret_cast<volatile uint8_t *>(&packed),
                              uint8_t(127), uint8_t(128));
    rows[10] = Atomic::load(&packed);
    volatile uint16_t narrow = 0;
    Atomic::store(&narrow, uint16_t(65530));
    rows[11] = Atomic::load(&narrow);
    uint32_t elements[4] = {};
    uint32_t *volatile pointer = elements;
    rows[12] = Atomic::add(&pointer, ptrdiff_t(2)) - elements;
    rows[13] = Atomic::cmpxchg(&pointer, elements + 2, elements + 3) - elements;
    rows[14] = Atomic::load(&pointer) - elements;
    pthread_t thread;
    rows[15] = pthread_create(&thread, nullptr, consumer, nullptr);
    if (!rows[15]) {
        for (uint32_t i = 1; i <= 32; i++) {
            payload = 7 * i;
            Atomic::release_store(&flag, i);
            while (Atomic::load_acquire(&acknowledged) != i) usleep(100);
        }
        rows[16] = pthread_join(thread, nullptr);
    }
    rows[17] = sum;
    rows[18] = Atomic::load(&acknowledged);
    uint64_t completed = Atomic::load(&counter);
    rows[19] = uint32_t(completed);
    rows[20] = uint32_t(completed >> 32);
    rows[21] = Atomic::xchg(&word, UINT64_C(0x100000001));
    completed = Atomic::load(&word);
    rows[22] = uint32_t(completed);
    rows[23] = uint32_t(completed >> 32);
    volatile uint64_t copied = 0;
    atomic_copy64(&word, &copied);
    completed = Atomic::load(&copied);
    rows[24] = uint32_t(completed);
    rows[25] = uint32_t(completed >> 32);
    volatile int32_t signed_word = INT32_MAX;
    rows[26] = uint32_t(Atomic::fetch_then_add(&signed_word, int32_t(1)));
    rows[27] = uint32_t(Atomic::load(&signed_word));
    volatile int64_t signed_wide = INT64_MAX;
    int64_t old_wide = Atomic::fetch_then_add(&signed_wide, int64_t(1));
    rows[28] = uint32_t(uint64_t(old_wide));
    rows[29] = uint32_t(uint64_t(old_wide) >> 32);
    completed = uint64_t(Atomic::load(&signed_wide));
    rows[30] = uint32_t(completed);
    rows[31] = uint32_t(completed >> 32);
    Atomic::store(&pointer, elements);
    rows[32] = Atomic::fetch_then_add(&pointer, ptrdiff_t(2)) - elements;
    rows[33] = Atomic::load(&pointer) - elements;
    rows[34] = Atomic::xchg(reinterpret_cast<volatile uint8_t *>(&packed), uint8_t(129));
    rows[35] = Atomic::load(&packed);
    rows[36] = Atomic::cmpxchg(&narrow, uint16_t(65530), uint16_t(65500));
    rows[37] = Atomic::load(&narrow);
    rows[38] = Atomic::xchg(&narrow, uint16_t(12));
    rows[39] = Atomic::load(&narrow);
    volatile uint8_t tiny = 255;
    rows[40] = Atomic::fetch_then_add(&tiny, uint8_t(1));
    rows[41] = Atomic::load(&tiny);
    Atomic::store(&narrow, uint16_t(65535));
    rows[42] = Atomic::add(&narrow, uint16_t(1));
    rows[43] = Atomic::load(&narrow);
    return write(1, rows, sizeof(rows)) == sizeof(rows) ? 0 : 91;
}
