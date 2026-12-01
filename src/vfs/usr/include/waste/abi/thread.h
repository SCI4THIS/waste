#ifndef WASTE_ABI_THREAD_H
#define WASTE_ABI_THREAD_H

/* wasm32 shared-v1 lifecycle ABI. Wire words are little-endian u32; TIDs
 * are u64 and are never narrowed to guest long or a host pointer. */
#define WASTE_THREAD_ABI_VERSION 1
#define WASTE_THREAD_MAX 64
#define WASTE_THREAD_KEYS_MAX 128
#define WASTE_THREAD_DESTRUCTOR_ITERATIONS 4
#define WASTE_THREAD_CREATE_BYTES 32
#define WASTE_THREAD_CREATE_DETACHED 1
#define WASTE_THREAD_STACK_MIN 16384
#define WASTE_THREAD_STACK_DEFAULT 1048576
#define WASTE_THREAD_GUARD_DEFAULT 65536
#define WASTE_THREAD_ATTR_MAGIC 0x57545001u

/* thread_info_v1(tid:u64, output:u32, bytes:u32)->i32. Zero selects the
 * calling thread. Ten LE32 output words: version, flags, TID low/high,
 * stack low/high, guard low/bytes, sampled stack pointer, reserved zero. */
#define WASTE_THREAD_INFO_VERSION 1
#define WASTE_THREAD_INFO_BYTES 40
#define WASTE_THREAD_INFO_CURRENT 1
#define WASTE_THREAD_INFO_INITIAL 2

#endif
