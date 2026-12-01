#ifndef WASTE_AIO_H
#define WASTE_AIO_H
#include <sys/types.h>
#include <time.h>
#include <sys/sigevent.h>
#include <waste/abi/aio.h>

struct aiocb {
    int aio_fildes, aio_reqprio;
    volatile void *aio_buf;
    size_t aio_nbytes;
    /* The union preserves one 64-byte control-block layout in both public
     * off_t profiles; the matching read/write/list entry selects its width. */
    union { off_t aio_offset; int64_t __offset_storage; };
    int aio_lio_opcode;
    unsigned int __reserved;
    struct sigevent aio_sigevent;
};
#define AIO_CANCELED WASTE_AIO_CANCELED
#define AIO_NOTCANCELED WASTE_AIO_NOTCANCELED
#define AIO_ALLDONE WASTE_AIO_ALLDONE
#define LIO_READ WASTE_LIO_READ
#define LIO_WRITE WASTE_LIO_WRITE
#define LIO_NOP WASTE_LIO_NOP
#define LIO_WAIT WASTE_LIO_WAIT
#define LIO_NOWAIT WASTE_LIO_NOWAIT
#ifdef __cplusplus
static_assert(sizeof(struct aiocb) == WASTE_AIO_CB_BYTES, "wasm32 AIO control block ABI");
extern "C" {
#else
_Static_assert(sizeof(struct aiocb) == WASTE_AIO_CB_BYTES, "wasm32 AIO control block ABI");
#endif
#if defined(_FILE_OFFSET_BITS) && _FILE_OFFSET_BITS == 64
int aio_read(struct aiocb *) __asm__("aio_read64");
int aio_write(struct aiocb *) __asm__("aio_write64");
int lio_listio(int, struct aiocb *const[], int, struct sigevent *) __asm__("lio_listio64");
#else
int aio_read(struct aiocb *);
int aio_write(struct aiocb *);
int lio_listio(int, struct aiocb *const[], int, struct sigevent *);
#endif
int aio_fsync(int, struct aiocb *);
int aio_error(const struct aiocb *);
ssize_t aio_return(struct aiocb *);
int aio_cancel(int, struct aiocb *);
int aio_suspend(const struct aiocb *const[], int, const struct timespec *);
#ifdef __cplusplus
}
#endif
#endif
