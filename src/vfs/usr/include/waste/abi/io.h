#ifndef WASTE_ABI_IO_H
#define WASTE_ABI_IO_H

/* io_result_v1(op, fd, buffer, count, offset:i64, whence, receipt) -> i32.
 * The aligned, nonzero 16-byte receipt is LE {result:i64, completed:u32,
 * reserved:u32}, initially all zero. A completed call returns zero and writes
 * the signed byte count/position or negative errno, then completed=1 in the
 * same host call as the descriptor effect. A wait leaves the receipt empty.
 * Buffer and receipt ranges must not overlap. Seek requires buffer=count=0;
 * read/write require offset=whence=0. Invalid arguments return -EINVAL without
 * I/O; invalid memory or allocation failure uses normal engine errors before
 * descriptor effects. Recheck storage on every resume; no pointer is retained.
 */
#define WASTE_IO_RESULT_BYTES 16u
#define WASTE_IO_READ 1u
#define WASTE_IO_WRITE 2u
#define WASTE_IO_SEEK 3u

#endif
