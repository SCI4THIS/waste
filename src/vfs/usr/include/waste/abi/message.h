#ifndef WASTE_ABI_MESSAGE_H
#define WASTE_ABI_MESSAGE_H

#define WASTE_MESSAGE_GET 1u
#define WASTE_MESSAGE_CONTROL 2u
#define WASTE_MESSAGE_SEND 3u
#define WASTE_MESSAGE_RECEIVE 4u
#define WASTE_MESSAGE_INFO_BYTES 88u
#define WASTE_MESSAGE_MAX_BYTES 8192u
#define WASTE_MESSAGE_QUEUE_MAX 64u
#define WASTE_MESSAGE_COUNT_MAX 256u
#define WASTE_MESSAGE_QUEUE_BYTES 16384u
#define WASTE_MESSAGE_QUEUE_BYTES_MAX 65536u
#define WASTE_IPC_CREAT 01000
#define WASTE_IPC_EXCL 02000
#define WASTE_IPC_NOWAIT 04000
#define WASTE_IPC_RMID 0
#define WASTE_IPC_SET 1
#define WASTE_IPC_STAT 2
#define WASTE_MSG_NOERROR 010000

/* message_v1(i32 op, i32 id/key, i32 buffer, i32 size, i64 selector,
 *            i32 flags/command) -> i32 value or negative errno.
 * SEND/RECEIVE buffers begin with the wasm32 signed long message type (4
 * bytes); size excludes that word. RECEIVE selectors are sign-extended i32.
 * CONTROL uses an explicitly encoded 88-byte msqid_ds, never a host struct.
 * A parked send owns its copied payload; waits retain no guest pointers.
 * Every output span is prepared before consuming a message or changing state.
 */

#endif
