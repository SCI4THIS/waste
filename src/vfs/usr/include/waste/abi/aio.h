#ifndef WASTE_ABI_AIO_H
#define WASTE_ABI_AIO_H

#define WASTE_AIO_READ 1u
#define WASTE_AIO_WRITE 2u
#define WASTE_AIO_FSYNC 3u
#define WASTE_AIO_ERROR 4u
#define WASTE_AIO_RETURN 5u
#define WASTE_AIO_CANCEL 6u
#define WASTE_AIO_SUSPEND 7u
#define WASTE_AIO_LISTIO 8u
#define WASTE_AIO_OFFSET64 256u
#define WASTE_AIO_MAX 64u
#define WASTE_AIO_MAX_BYTES 1048576u
#define WASTE_AIO_CB_BYTES 64u
#define WASTE_AIO_CANCELED 0
#define WASTE_AIO_NOTCANCELED 1
#define WASTE_AIO_ALLDONE 2
#define WASTE_LIO_READ 0
#define WASTE_LIO_WRITE 1
#define WASTE_LIO_NOP 2
#define WASTE_LIO_WAIT 0
#define WASTE_LIO_NOWAIT 1
#define WASTE_AIO_SYNC 04010000
#define WASTE_AIO_DSYNC 010000

/* aio_v1(op, a, b, c, d) -> i32 result or negative errno.
 * READ/WRITE: a=control block; other words zero. FSYNC: b=O_SYNC/O_DSYNC.
 * ERROR/RETURN: a=control block; other words zero.
 * CANCEL: a=fd, b=optional control block; c/d zero.
 * SUSPEND: a=array of wasm32 control-block addresses, b=count,
 *          c=optional relative monotonic timespec; d zero.
 * LISTIO: a=array, b=count, c=LIO_WAIT/NOWAIT, d=optional sigevent.
 * aiocb is LE {fd:i32, reqprio:i32, buffer:u32, count:u32, offset:i64,
 *              lio_opcode:i32, reserved:u32, sigevent:32 bytes}. The
 * WASTE_AIO_OFFSET64 operation bit selects i64 offsets; otherwise the offset
 * is sign-extended from its low i32 word and its padding word is ignored.
 * Registry keys and read-output addresses are integers in the process's
 * primary C-ABI memory. Requests copy metadata and write payloads and pin
 * open descriptions. No guest pointer or evaluator frame is retained.
 */
#endif
