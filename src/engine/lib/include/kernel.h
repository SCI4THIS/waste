#ifndef WASTE_POSIX_KERNEL_H
#define WASTE_POSIX_KERNEL_H

#include "select.h"
#include "path.h"
#include "resource.h"
#include "../../../vfs/usr/include/waste/abi/fcntl.h"
#include "../../../vfs/usr/include/waste/abi/credentials.h"
#include "../../../vfs/usr/include/waste/abi/resource.h"
#include "../../../vfs/usr/include/waste/abi/message.h"
#include "../../../vfs/usr/include/waste/abi/mqueue.h"
#include "../../../vfs/usr/include/waste/abi/aio.h"

#include <stdint.h>
#include <stddef.h>

/* --- Constants --- */

#define POSIX_SHM_NAME_MAX      128
#define POSIX_CLOCK_REALTIME      0
#define POSIX_CLOCK_MONOTONIC     1
#define POSIX_SHM_OBJECT_MAX     64
#define POSIX_PIPE_CAPACITY    4096
#define POSIX_TERMINAL_INPUT_CAPACITY TERMINAL_INPUT_CAPACITY
#define POSIX_TERMIOS_CC_COUNT 32

/* Stable wasm32 terminal ABI.  The layout matches musl's struct termios
 * so that guest binaries compiled with musl can pass their termios structs
 * directly through tcgetattr/tcsetattr without field misalignment. */
#define POSIX_TERMIOS_IFLAG_ICRNL 0x0100u
#define POSIX_TERMIOS_OFLAG_OPOST 0x0001u
#define POSIX_TERMIOS_OFLAG_ONLCR 0x0004u
#define POSIX_TERMIOS_LFLAG_ISIG  0x0001u
#define POSIX_TERMIOS_LFLAG_ICANON 0x0002u
#define POSIX_TERMIOS_LFLAG_ECHO  0x0008u
#define POSIX_TERMIOS_LFLAG_IEXTEN 0x8000u
#define POSIX_TERMIOS_VINTR  0
#define POSIX_TERMIOS_VEOF   4
#define POSIX_TERMIOS_VERASE 2
#define POSIX_TERMIOS_VKILL  3
#define POSIX_TERMIOS_VMIN   6
#define POSIX_TERMIOS_VTIME  5
#define POSIX_TCIFLUSH 0
#define POSIX_TCOFLUSH 1
#define POSIX_TCIOFLUSH 2
#define POSIX_TCOOFF 0
#define POSIX_TCOON 1
#define POSIX_TCIOFF 2
#define POSIX_TCION 3
#define POSIX_SIGWINCH 28
#define POSIX_SIGABRT 6
#define POSIX_SIGBUS 7
#define POSIX_SIGSEGV 11
#define POSIX_SIGKILL 9
#define POSIX_SIGALRM 14
#define POSIX_SIGXFSZ 25
#define POSIX_SIGSTOP 19
#define POSIX_SIG_DFL UINT32_C(0)
#define POSIX_SIG_IGN UINT32_C(0xfffffffe)
#define POSIX_SA_RESTART UINT32_C(0x10000000)

typedef enum {
    POSIX_SIGNAL_DEFAULT = 0,
    POSIX_SIGNAL_IGNORE = 1,
    POSIX_SIGNAL_HANDLER = 2
} posix_signal_disposition;

typedef struct {
    uint32_t iflag;
    uint32_t oflag;
    uint32_t cflag;
    uint32_t lflag;
    uint8_t line;
    uint8_t cc[POSIX_TERMIOS_CC_COUNT];
    uint8_t _pad[3];
    uint32_t ispeed;
    uint32_t ospeed;
} posix_termios;

typedef struct {
    uint16_t rows;
    uint16_t columns;
    uint16_t xpixels;
    uint16_t ypixels;
} posix_winsize;

/* Readiness mask bits */
#define POSIX_POLL_IN   0x01   /* readable data available */
#define POSIX_POLL_OUT  0x02   /* writable without blocking */
#define POSIX_POLL_ERR  0x04   /* error condition (e.g. broken pipe) */
#define POSIX_POLL_HUP  0x08   /* hangup / EOF */

/* Errno values (POSIX, independent of host libc) */
#define POSIX_EBADF    9
#define POSIX_E2BIG    7
#define POSIX_ENOEXEC  8
#define POSIX_EINTR    4
#define POSIX_ECANCELED 125
#define POSIX_EINPROGRESS 115
#define POSIX_ESRCH    3
#define POSIX_ENOMEM  12
#define POSIX_EAGAIN  11
#define POSIX_EINVAL  22
#define POSIX_ENOTTY  25
#define POSIX_EMFILE  24
#define POSIX_EPIPE   32
#define POSIX_ECHILD  10
#define POSIX_EFAULT  14
#define POSIX_EIO      5
#define POSIX_EEXIST  17
#define POSIX_EBUSY   16
#define POSIX_ETIMEDOUT 110
#define POSIX_ENOSYS  38
#define POSIX_EDEADLK 35
#define POSIX_ENOLCK 37
#define POSIX_ENOMSG 42
#define POSIX_EIDRM 43
#define POSIX_EMSGSIZE 90
#define POSIX_EOVERFLOW 75
#define POSIX_F_GETLK WASTE_F_GETLK
#define POSIX_F_SETLK WASTE_F_SETLK
#define POSIX_F_SETLKW WASTE_F_SETLKW
#define POSIX_F_RDLCK WASTE_F_RDLCK
#define POSIX_F_WRLCK WASTE_F_WRLCK
#define POSIX_F_UNLCK WASTE_F_UNLCK
#define POSIX_WNOHANG 1
#define POSIX_WEXITED 4
#define POSIX_WNOWAIT 0x01000000
#define POSIX_WUNTRACED 2
#define POSIX_WCONTINUED 8
#define POSIX_TIOCGWINSZ 0x5413u
#define POSIX_TIOCSWINSZ 0x5414u
#define POSIX_FIONREAD 0x541bu
#define POSIX_F_DUPFD WASTE_F_DUPFD
#define POSIX_F_GETFD WASTE_F_GETFD
#define POSIX_F_SETFD WASTE_F_SETFD
#define POSIX_F_GETFL WASTE_F_GETFL
#define POSIX_F_SETFL WASTE_F_SETFL
#define POSIX_F_DUPFD_CLOEXEC WASTE_F_DUPFD_CLOEXEC
#define POSIX_FD_CLOEXEC 1
#define POSIX_O_WRONLY 1
#define POSIX_O_RDWR 2
#define POSIX_O_CREAT 64
#define POSIX_O_EXCL  128
#define POSIX_O_TRUNC 512
#define POSIX_O_APPEND 1024
#define POSIX_O_NONBLOCK 04000
#define POSIX_O_DIRECTORY 0200000
#define POSIX_O_NOCTTY 0400000
#define POSIX_O_NOFOLLOW 01000000
#define POSIX_O_CLOEXEC 02000000

#define POSIX_WAIT_BLOCKED 0
#define POSIX_WAIT_READY   1
#define POSIX_WAIT_TIMEOUT 2
#define POSIX_WAIT_SIGNAL  3
#define POSIX_SIGNAL_MAX   (POSIX_SIGSET_BYTES * 8)

/* --- Types --- */

typedef enum {
    POSIX_OFD_TERMINAL,
    POSIX_OFD_PIPE_READ,
    POSIX_OFD_PIPE_WRITE,
    POSIX_OFD_REGULAR,
    POSIX_OFD_DIRECTORY,
    /* Bounded input queue/output capability supplied by an embedding runtime. */
    POSIX_OFD_STREAM,
    POSIX_OFD_NULL,
} posix_ofd_kind;

typedef struct posix_kernel_path_node posix_kernel_path_node;
typedef struct posix_file_object posix_file_object;
typedef struct posix_file_view {
    uint64_t offset;
    size_t length;
    uint8_t *data;
    void *backing;
    void (*release)(void *);
    struct posix_file_view *next;
} posix_file_view;
typedef struct posix_record_lock posix_record_lock;
typedef struct posix_lock_owner posix_lock_owner;
typedef struct posix_message_namespace posix_message_namespace;
typedef struct posix_message_queue posix_message_queue;
typedef struct posix_message posix_message;
typedef struct posix_mqueue posix_mqueue;
typedef struct posix_mqueue_description posix_mqueue_description;
typedef struct { uint32_t flags, maxmsg, msgsize, curmsgs; } posix_mqueue_attr;

typedef struct {
    int32_t key, lspid, lrpid;
    uint32_t uid, gid, cuid, cgid, mode, count, capacity;
    uint64_t bytes, sent_at, received_at, changed_at;
} posix_message_info;

typedef struct {
    int type, whence;
    int64_t start, length;
    int pid;
} posix_flock;

struct posix_file_object {
    waste_resource_budget *resources;
    uint64_t resource_bytes;
    uint8_t *data;
    size_t data_capacity;
    /* Inode-owned, stable shared backing; never guest pointers. */
    posix_file_view *views;
    uint32_t refs;
    uint64_t inode;
    /* Shared inode attributes survive pathname removal and descriptor use.
     * Symlink objects own a NUL-terminated target in data. */
    posix_path_metadata metadata;
    posix_record_lock *locks;
    uint32_t lock_count;
};

typedef struct {
    uint32_t refs;
    uint64_t next;
} posix_inode_sequence;

typedef struct {
    char name[POSIX_SHM_NAME_MAX];
    posix_file_object *file;
    uint32_t mode;
    uint32_t uid;
    uint32_t gid;
} posix_shm_object;

typedef struct posix_shm_namespace {
    uint32_t refs;
    uint32_t count;
    posix_shm_object objects[POSIX_SHM_OBJECT_MAX];
} posix_shm_namespace;

/* Shared pipe buffer between read and write endpoints. */
typedef struct posix_pipe {
    uint8_t *buffer;
    int length;        /* bytes available to read */
    int capacity;
    int readers;       /* number of read-end OFDs alive */
    int writers;       /* number of write-end OFDs alive */
} posix_pipe;

/* Open file description — shared across dup'd descriptors. */
typedef struct {
    uint32_t refs;
    int flags; /* access mode and mutable O_APPEND/O_NONBLOCK */
} posix_ofd_status;

typedef struct posix_ofd {
    posix_ofd_kind kind;
    int ref_count;     /* number of fd entries pointing here */
    /* Namespace rebasing can clone a regular/directory description. Retain
     * its status independently so fork still shares F_GETFL/F_SETFL state. */
    posix_ofd_status *status;
    /* Opaque platform capability IDs; never host descriptor numbers. */
    int input_handle, output_handle;
    uint32_t stream_mode;
    union {
        struct {
            uint8_t *input;
            int input_length;
            int input_capacity;
            int eof;
            posix_termios termios;
            posix_winsize winsize;
            int foreground_pgid;
            int controlling_session_id;
            posix_sigset pending_signals;
        } terminal;
        struct {
            posix_kernel_path_node *node;
            posix_file_object *file;
            uint64_t offset;
            int readable;
            int writable;
        } regular;
        struct {
            posix_kernel_path_node *node;
            int index;
        } directory;
        /* No namespace pointer or byte backing: dup/fork share this retained
         * inode and access mode, including after rename/unlink. */
        struct {
            posix_file_object *file;
            int readable;
            int writable;
        } null_device;
        posix_pipe *pipe;
    };
} posix_ofd;

/* Per-fd table entry. */
typedef struct {
    posix_ofd *ofd;    /* NULL = closed */
    uint8_t cloexec;
} posix_fd_entry;

struct posix_kernel_path_node {
    char path[POSIX_PATH_NODE_NAME_MAX];
    posix_path_metadata metadata;
    posix_file_object *file;
};

typedef uint64_t (*posix_clock_now_fn)(void *data);

typedef struct posix_aio_request {
    uint32_t refs, key, buffer, count;
    int fd, operation, result, completed;
    int64_t offset;
    uint64_t sequence;
    posix_ofd *ofd;
    uint8_t *bytes;
} posix_aio_request;

/* A wait contains copied interests only; it never retains guest pointers. */
typedef struct {
    int active;
    uint64_t generation;
    int nfds;
    int read_minimum; /* terminal READ threshold; SELECT keeps ordinary readiness */
    posix_fd_set readfds;
    posix_fd_set writefds;
    posix_fd_set exceptfds;
    /* Pin each descriptor object observed when this wait was registered.
     * An fd number can be closed and reused while its owner is parked. */
    posix_ofd *fd_ofds[POSIX_KERNEL_FD_MAX];
    int has_deadline;
    uint64_t deadline_ns;
    int has_signal_mask;
    posix_sigset saved_mask;
    posix_sigset temporary_mask;
    int signal_wait;
    posix_sigset signal_wait_set;
    /* Owned inode reference and normalized byte interests, never guest memory. */
    posix_file_object *lock_file;
    uint64_t lock_start, lock_end;
    int lock_type, lock_fd;
    /* Shared queue identity and copied send bytes; no borrowed guest memory. */
    posix_message_queue *message_queue;
    posix_message *message_pending;
    int message_operation;
    int32_t message_selector;
    posix_mqueue_description *mqueue_description;
    posix_message *mqueue_pending;
    int mqueue_operation, mqueue_descriptor;
    posix_aio_request *aio_requests[WASTE_AIO_MAX];
    uint32_t aio_count;
    int aio_all;
} posix_wait_record;

#define POSIX_SI_USER 0
#define POSIX_SI_KERNEL 128
#define POSIX_SI_TKILL (-6)
#define POSIX_CLD_EXITED 1
#define POSIX_CLD_KILLED 2

/* One standard occurrence per signal and queue; repeated occurrences retain
 * the first sender. Valid only while the matching pending bit is set. */
typedef struct {
    int32_t code, pid;
    uint32_t uid;
    int32_t status;
} posix_signal_info;

/* Execution-local kernel state. The process owns the context list; selecting
 * a context changes neither descriptors nor process-directed signal state. */
typedef struct posix_thread_context {
    uint64_t tid;
    posix_wait_record wait;
    posix_sigset signal_mask;
    posix_sigset pending_signals;
    posix_signal_info pending_signal_info[POSIX_SIGSET_BYTES * 8 + 1];
    /* Signal consumed by this thread's most recent interrupted wait. */
    int delivered_signal;
    posix_sigset delivered_mask;
    int aborting;
    struct posix_thread_context *next;
} posix_thread_context;

/* Per-sandbox kernel. */
typedef struct posix_kernel {
    waste_resource_budget *resources;
    posix_fd_entry fds[POSIX_KERNEL_FD_MAX];
    uint64_t nofile_cur, nofile_max;
    uint64_t nproc_cur, nproc_max;
    uint64_t stack_cur, stack_max;
    uint64_t fsize_cur, fsize_max;
    uint64_t data_cur, data_max;
    uint64_t as_cur, as_max;
    uint64_t rss_cur, rss_max;
    uint64_t core_cur, core_max;
    posix_thread_context initial_thread;
    posix_thread_context *current_thread;
    uint64_t next_tid;
    uint32_t thread_count;
    posix_clock_now_fn clock_now;
    void *clock_data;
    posix_clock_now_fn realtime_now;
    void *realtime_data;
    /* One process-owned alarm, independent of a blocking syscall's wait. */
    int alarm_active;
    uint64_t alarm_deadline_ns;
    posix_sigset pending_signals;
    posix_signal_info pending_signal_info[POSIX_SIGSET_BYTES * 8 + 1];
    int process_group_id;
    int session_id;
    int has_controlling_terminal;
    uint32_t uid;
    uint32_t gid;
    uint32_t creation_mask;
    uint32_t real_uid, saved_uid, real_gid, saved_gid;
    uint32_t supplementary_groups[WASTE_SUPPLEMENTARY_GROUP_MAX];
    uint32_t supplementary_count;
    uint8_t signal_disposition[POSIX_SIGSET_BYTES * 8 + 1];
    uint32_t signal_handlers[POSIX_SIGSET_BYTES * 8 + 1];
    posix_sigset signal_action_masks[POSIX_SIGSET_BYTES * 8 + 1];
    uint32_t signal_action_flags[POSIX_SIGSET_BYTES * 8 + 1];
    char cwd[POSIX_PATH_NODE_NAME_MAX];
    posix_kernel_path_node path_nodes[POSIX_PATH_NODE_MAX];
    int path_node_count;
    posix_inode_sequence *inode_sequence;
    posix_shm_namespace *shm_namespace;
    posix_lock_owner *lock_owner;
    posix_message_namespace *messages;
    posix_mqueue_description *mqueue_descriptors[WASTE_MQ_MAX];
    posix_aio_request *aio_requests[WASTE_AIO_MAX];
    uint64_t aio_sequence;
} posix_kernel;

int posix_kernel_aio_submit(posix_kernel *, uint32_t key, int operation, int fd,
    uint32_t buffer, uint32_t count, int64_t offset, const uint8_t *write_bytes);
int posix_kernel_aio_error(posix_kernel *, uint32_t key);
int posix_kernel_aio_return(posix_kernel *, uint32_t key);
int posix_kernel_aio_cancel(posix_kernel *, int fd, uint32_t key);
int posix_kernel_aio_suspend(posix_kernel *, const uint32_t *keys, uint32_t count,
    const uint64_t *deadline, int all);
void posix_kernel_aio_clear(posix_kernel *);
/* Pump visits requests in submission order. Prepare the returned read span
 * before transfer; complete copies output before publishing completion. */
posix_aio_request *posix_kernel_aio_next(posix_kernel *, uint64_t *cursor);
int posix_kernel_aio_ready(const posix_kernel *, const posix_aio_request *);
int posix_kernel_aio_transfer(posix_kernel *, posix_aio_request *);
void posix_kernel_aio_complete(posix_aio_request *, int result);

int posix_kernel_mq_open(posix_kernel *, const char *, int flags, uint32_t mode,
                          const posix_mqueue_attr *);
int posix_kernel_mq_named(const posix_kernel *, const char *);
int posix_kernel_mq_close(posix_kernel *, int descriptor);
int posix_kernel_mq_unlink(posix_kernel *, const char *);
int posix_kernel_mq_getsetattr(posix_kernel *, int, const posix_mqueue_attr *, posix_mqueue_attr *);
int posix_kernel_mq_send(posix_kernel *, int, const uint8_t *, uint32_t, uint32_t,
                         const uint64_t *monotonic_deadline);
int posix_kernel_mq_receive_peek(posix_kernel *, int, uint32_t, const uint64_t *monotonic_deadline);
int posix_kernel_mq_receive(posix_kernel *, int, uint8_t *, uint32_t, uint32_t *,
                            const uint64_t *monotonic_deadline);

int posix_kernel_msgget(posix_kernel *, int32_t key, int flags);
int posix_kernel_msgctl(posix_kernel *, int id, int command, posix_message_info *);
int posix_kernel_msgsnd(posix_kernel *, int id, const uint8_t *, uint32_t length,
                       int32_t type, int flags);
/* Peek may enroll a blocking receiver. It never consumes a message. */
int posix_kernel_msgrcv_peek(posix_kernel *, int id, uint32_t capacity,
                            int32_t selector, int flags);
int posix_kernel_msgrcv(posix_kernel *, int id, uint8_t *, uint32_t capacity,
                       int32_t selector, int flags, int32_t *type);

/* Borrowed active context; valid kernels are constructed with a non-NULL
 * selection. Context addresses remain stable until explicit removal. */
static inline posix_thread_context *posix_kernel_thread(const posix_kernel *kernel) {
    return kernel ? kernel->current_thread : NULL;
}

/* Internal process/thread boundary. Handles increase monotonically for a
 * kernel lifetime and are never recycled, including after fork. A new context
 * inherits only the caller's signal mask. Errors leave output/state unchanged. */
int posix_kernel_thread_create(posix_kernel *kernel, uint64_t *tid_out);
int posix_kernel_thread_select(posix_kernel *kernel, uint64_t tid);
int posix_kernel_thread_remove(posix_kernel *kernel, uint64_t tid);
void posix_kernel_cancel_all_waits(posix_kernel *kernel);
/* Infallible exec commit boundary: cancel every wait and retain only the
 * selected caller, moving it into the embedded slot without recycling TIDs. */
void posix_kernel_thread_exec(posix_kernel *kernel);

/* --- Lifecycle --- */

/* Create a kernel.  interactive=1 opens fds 0,1,2 as a shared terminal;
   interactive=0 leaves all fds closed (for WAST test sandboxes).
   Returns NULL on allocation failure. */
posix_kernel *posix_kernel_create(int interactive);
/* Attach a shared terminal at fds 0/1/2 while retaining mounted paths.
   All three descriptors must be empty; failure leaves the kernel unchanged.
   Returns 0 or a negative POSIX errno. */
int posix_kernel_attach_terminal(posix_kernel *kernel);
/* Attach an inherited stream to an empty descriptor. A terminal uses the
   existing kernel line discipline; other streams expose a raw byte queue.
   Negative handles disable that direction. Host access stays in the runtime. */
int posix_kernel_attach_stream(posix_kernel *kernel, int fd, int terminal,
                                int input_handle, int output_handle,
                                uint32_t mode);
posix_shm_namespace *posix_shm_namespace_create(void);
void posix_shm_namespace_retain(posix_shm_namespace *namespace_);
void posix_shm_namespace_release(posix_shm_namespace *namespace_);
posix_shm_namespace *posix_shm_namespace_clone(
    const posix_shm_namespace *namespace_);
int posix_kernel_set_shm_namespace(posix_kernel *kernel,
                                    posix_shm_namespace *namespace_);
int posix_kernel_set_credentials(posix_kernel *kernel, uint32_t uid,
                                  uint32_t gid);
int64_t posix_kernel_credentials(posix_kernel *kernel, uint32_t operation,
                                  uint32_t value);
void posix_kernel_exec_credentials(posix_kernel *kernel);
int posix_kernel_set_groups(posix_kernel *kernel, uint32_t count,
                             const uint32_t *groups);
int posix_kernel_getrlimit(const posix_kernel *kernel, int resource,
                            uint64_t *current, uint64_t *maximum);
int posix_kernel_setrlimit(posix_kernel *kernel, int resource,
                            uint64_t current, uint64_t maximum);
int posix_kernel_umask(posix_kernel *kernel, int mask);

/* Clone a process kernel.  Descriptor entries are copied while preserving
   shared open-file descriptions and pipe endpoint identity. */
posix_kernel *posix_kernel_clone(const posix_kernel *kernel);
/* Transactional kernel clones share identity. Fork assigns a fresh owner
 * before publishing the child, so it cannot inherit or release parent locks. */
int posix_kernel_set_lock_pid(posix_kernel *kernel, int pid);

/* Publish pathname and file-metadata changes made by a fork child into the
   parent's shared filesystem view before the child is reaped. Descriptor,
   cwd, credential, signal, and wait state remain process-private. */
int posix_kernel_merge_paths(posix_kernel *target,
                             const posix_kernel *source);

/* Close all file descriptors without destroying the kernel.  Called on
 * process exit to release pipe endpoints (enabling EOF for readers).  The
 * kernel remains alive for path-node merging at waitpid time. */
void posix_kernel_close_all_fds(posix_kernel *kernel);

/* Destroy a kernel and all owned resources. */
void posix_kernel_destroy(posix_kernel *kernel);

/* Install the monotonic clock used for finite wait deadlines. */
void posix_kernel_set_clock(posix_kernel *kernel, posix_clock_now_fn clock_now,
                            void *clock_data);
/* Install the UTC epoch clock used for filesystem timestamps and realtime
   libc calls. The callback returns nanoseconds since 1970-01-01 UTC. */
void posix_kernel_set_realtime_clock(posix_kernel *kernel,
                                     posix_clock_now_fn realtime_now,
                                     void *realtime_data);
uint64_t posix_kernel_realtime_now(const posix_kernel *kernel);
/* Read a supported clock, returning -EINVAL/-ENOSYS when unavailable. */
int posix_kernel_clock_now(const posix_kernel *kernel, int clock_id,
                           uint64_t *nanoseconds);
/* Unsigned remaining seconds or negative errno; zero cancels. Expiry queues
 * SIGALRM through ordinary disposition/mask handling, exactly once. */
int64_t posix_kernel_alarm(posix_kernel *kernel, uint32_t seconds);
void posix_kernel_alarm_poll(posix_kernel *kernel);

/* Poll/cancel the guest-pointer-free wait record and release its pinned OFDs. */
int posix_kernel_wait_poll(posix_kernel *kernel);
int posix_kernel_wait_active(const posix_kernel *kernel);
uint64_t posix_kernel_wait_generation(const posix_kernel *kernel);
void posix_kernel_cancel_wait(posix_kernel *kernel);

/* Register a descriptor-read wait without retaining guest pointers.  Returns
   zero when readable now, or -POSIX_EAGAIN after registration. */
int posix_kernel_wait_read(posix_kernel *kernel, int fd);

/* Register an absolute monotonic deadline using the ordinary wait record.
 * Returns zero when expired, -EAGAIN when registered, or -ENOSYS without a
 * clock. Child readiness and signal delivery belong to the process adapter. */
int posix_kernel_wait_until(posix_kernel *kernel, uint64_t deadline_ns);

/* Per-sandbox signal state.  Signal numbers are one-based POSIX numbers. */
void posix_kernel_set_signal_mask(posix_kernel *kernel,
                                  const posix_sigset *mask);
void posix_kernel_get_signal_mask(const posix_kernel *kernel,
                                  posix_sigset *mask);
int posix_kernel_signal_raise(posix_kernel *kernel, int signal);
int posix_kernel_thread_signal_raise(posix_kernel *kernel, uint64_t tid, int signal);
int posix_kernel_signal_raise_info(posix_kernel *kernel, int signal,
                                   const posix_signal_info *info);
int posix_kernel_thread_signal_raise_info(posix_kernel *kernel, uint64_t tid,
                                          int signal, const posix_signal_info *info);
/* Selected thread's process/thread union, without consuming either queue. */
int posix_kernel_signal_unmasked_pending(const posix_kernel *kernel);
/* Copy interests once, accept one selected-thread/process occurrence, or
 * retain an ordinary wait and return -EAGAIN. Unrelated delivery is -EINTR. */
int posix_kernel_signal_wait(posix_kernel *kernel, const posix_sigset *set);
/* As above, with an absolute monotonic deadline. A timeout returns -EAGAIN. */
int posix_kernel_signal_timedwait(posix_kernel *kernel, const posix_sigset *set,
                                  uint64_t deadline_ns);
/* Output is copied on acceptance only and is never retained across a wait. */
int posix_kernel_signal_wait_info(posix_kernel *kernel, const posix_sigset *set,
                                   const uint64_t *deadline_ns, posix_signal_info *info);
int posix_kernel_signal_clear(posix_kernel *kernel, int signal);
int posix_kernel_signal_pending(const posix_kernel *kernel, int signal);
int posix_kernel_signal_last_delivered(posix_kernel *kernel);
/* Take the claimed number and its mask before interrupted-wait restoration.
 * The copied mask belongs to this delivery, never to a later nested handler. */
int posix_kernel_signal_take_delivery(posix_kernel *kernel, posix_sigset *mask);
/* Consume one unmasked pending signal, cancel the interrupted wait, and
   publish its number through signal_last_delivered. Returns 0 or -EINTR. */
int posix_kernel_signal_interrupt(posix_kernel *kernel);
int posix_kernel_signal_default_pending(posix_kernel *kernel);
void posix_kernel_signal_exec(posix_kernel *kernel);
int posix_kernel_signal_set_disposition(posix_kernel *kernel, int signal,
                                        posix_signal_disposition disposition);
int posix_kernel_signal_get_disposition(const posix_kernel *kernel, int signal,
                                        posix_signal_disposition *disposition);
int posix_kernel_signal_set_handler(posix_kernel *kernel, int signal,
                                    uint32_t handler);
int posix_kernel_signal_get_handler(const posix_kernel *kernel, int signal,
                                    uint32_t *handler);
int posix_kernel_signal_set_action_mask(posix_kernel *kernel, int signal,
                                         const posix_sigset *mask);
int posix_kernel_signal_get_action_mask(const posix_kernel *kernel, int signal,
                                        posix_sigset *mask);
int posix_kernel_signal_enter_handler(posix_kernel *kernel, int signal,
                                      const posix_sigset *entry_mask,
                                      posix_sigset *saved_mask);
void posix_kernel_signal_leave_handler(posix_kernel *kernel,
                                       const posix_sigset *saved_mask);
int posix_kernel_getpgid(const posix_kernel *kernel);
int posix_kernel_setpgid(posix_kernel *kernel, int pgid);
/* Process-table checks precede this allocation-free session transition. */
int posix_kernel_create_session(posix_kernel *kernel, int pid);
int posix_kernel_terminal_session(const posix_kernel *kernel, int fd);
int posix_kernel_terminal_get_foreground_pgid(const posix_kernel *kernel,
                                              int fd);
int posix_kernel_terminal_set_foreground_pgid(posix_kernel *kernel, int fd,
                                              int pgid);

/* --- Readiness --- */

/* Query readiness for a descriptor.  Returns a POSIX_POLL_* mask (>= 0)
   or a negative errno (-POSIX_EBADF, -POSIX_EINVAL). */
int posix_kernel_query_readiness(posix_kernel *kernel, int fd);

/* --- Terminal operations --- */

/* Enqueue input bytes into the terminal associated with fd.
   Returns 0 on success or negative errno. */
int posix_kernel_terminal_enqueue(posix_kernel *kernel, int fd,
                                  const uint8_t *data, int length);

/* Signal EOF on the terminal associated with fd.
   Returns 0 on success or negative errno. */
int posix_kernel_terminal_signal_eof(posix_kernel *kernel, int fd);
typedef void (*posix_terminal_echo_fn)(void *, int, const uint8_t *, int);
int posix_kernel_terminal_enqueue_echo(posix_kernel *, int, const uint8_t *, int,
                                       posix_terminal_echo_fn, void *);

/* Apply terminal output flags to a bounded byte span. */
int posix_kernel_terminal_process_output(const posix_kernel *kernel, int fd,
                                         const uint8_t *input, int length,
                                         uint8_t *output, int capacity);
int posix_kernel_isatty(const posix_kernel *kernel, int fd);
int posix_kernel_tcgetattr(posix_kernel *kernel, int fd,
                           posix_termios *termios);
int posix_kernel_tcsetattr(posix_kernel *kernel, int fd,
                           const posix_termios *termios);
int posix_kernel_tcflow(posix_kernel *kernel, int fd, int action);
int posix_kernel_terminal_get_winsize(const posix_kernel *kernel, int fd,
                                      posix_winsize *winsize);
int posix_kernel_terminal_set_winsize(posix_kernel *kernel, int fd,
                                      const posix_winsize *winsize);

/* --- Pipe --- */

/* Create a pipe.  fds[0] = read end, fds[1] = write end.
   Returns 0 on success or negative errno. */
int posix_kernel_pipe(posix_kernel *kernel, int fds[2]);
int posix_kernel_fionread(const posix_kernel *kernel, int fd, int *available);

/* --- Descriptor operations --- */

/* Close a descriptor.  Returns 0 on success or negative errno. */
int posix_kernel_close(posix_kernel *kernel, int fd);
int posix_kernel_open(posix_kernel *kernel, const uint8_t *path, size_t length,
                      int flags, int mode);
int posix_kernel_openat(posix_kernel *kernel, int directory,
                        const uint8_t *path, size_t length, int flags, int mode);
int posix_kernel_shm_open(posix_kernel *kernel, const uint8_t *name,
                          size_t length, int flags, int mode);
int posix_kernel_shm_unlink(posix_kernel *kernel, const uint8_t *name,
                            size_t length);
int posix_kernel_readdir(posix_kernel *kernel, int fd, char *name,
                         size_t capacity, posix_path_metadata *metadata);
int posix_kernel_lseek(posix_kernel *kernel, int fd, int64_t offset,
                       int whence, int64_t *result);
int posix_kernel_seek(posix_kernel *kernel, int fd, int64_t offset,
                      int whence, int64_t maximum, int64_t *result);
int posix_kernel_pread(posix_kernel *kernel, int fd, void *buffer,
                       size_t count, int64_t offset);
int posix_kernel_pwrite(posix_kernel *kernel, int fd, const void *buffer,
                        size_t count, int64_t offset);

/* Duplicate a descriptor to the lowest available fd.
   Returns the new fd or negative errno. */
int posix_kernel_dup(posix_kernel *kernel, int oldfd);

/* Duplicate oldfd to the lowest available fd >= minfd.
   Returns the new fd or negative errno. */
int posix_kernel_dupfd(posix_kernel *kernel, int oldfd, int minfd,
                       int cloexec);
int posix_kernel_fchdir(posix_kernel *kernel, int fd);

/* Duplicate oldfd to exactly newfd.  If newfd is open, it is closed first.
   Returns newfd on success or negative errno. */
int posix_kernel_dup2(posix_kernel *kernel, int oldfd, int newfd);
int posix_kernel_get_cloexec(const posix_kernel *kernel, int fd);
int posix_kernel_set_cloexec(posix_kernel *kernel, int fd, int enabled);
int posix_kernel_get_status_flags(const posix_kernel *kernel, int fd);
int posix_kernel_set_status_flags(posix_kernel *kernel, int fd, int flags);
/* F_GETLK/F_SETLK/F_SETLKW. Blocking contention registers the existing wait
 * record and returns -EAGAIN; cancellation/signal delivery uses that record. */
int posix_kernel_record_lock(posix_kernel *kernel, int fd, int command,
                              posix_flock *lock);
int posix_kernel_record_lock64(posix_kernel *kernel, int fd, int command,
                                posix_flock *lock);
int posix_kernel_fallocate(posix_kernel *kernel, int fd, int64_t offset, int64_t length);
int posix_kernel_fadvise(posix_kernel *kernel, int fd, int64_t offset, int64_t length, int advice);
void posix_kernel_close_on_exec(posix_kernel *kernel);

/* --- I/O (negative errno; blocking EAGAIN registers a resumable wait) --- */

/* Read up to count bytes from fd.  Returns bytes read (> 0), 0 at EOF,
   or negative errno (-POSIX_EBADF, -POSIX_EAGAIN). */
int posix_kernel_read(posix_kernel *kernel, int fd, void *buf, int count);

/* Read immutable file contents for a future file-backed mapping without
   changing the descriptor's file offset.  The requested range must be fully
   inside the regular file; returns bytes copied (the requested length) or a
   negative errno. */
int posix_kernel_file_read_at(posix_kernel *kernel, int fd, uint64_t offset,
                              void *buf, size_t count);
int posix_kernel_file_write_at(posix_kernel *kernel, int fd, uint64_t offset,
                               const void *buf, size_t count);
int posix_kernel_file_size(posix_kernel *kernel, int fd, uint64_t *size_out);
int posix_kernel_ftruncate(posix_kernel *kernel, int fd, uint64_t size);
int posix_kernel_fsync(posix_kernel *kernel, int fd);
int posix_kernel_file_identity(posix_kernel *kernel, int fd,
                               uint64_t *object_id_out,
                               int *writable_out);
int posix_kernel_file_retain(posix_kernel *kernel, int fd,
                             posix_file_object **object_out,
                             int *writable_out);
void posix_file_object_retain(posix_file_object *object);
/* Count directory entries in this kernel's namespace, excluding fd, mapping
 * and fork references. Namespace reconciliation remains explicit at wait. */
uint32_t posix_kernel_file_link_count(const posix_kernel *kernel,
                                      const posix_file_object *object);
void posix_kernel_file_release(posix_file_object *object);
posix_file_view *posix_kernel_file_find_view(posix_file_object *object,
                                             uint64_t offset, size_t length);
/* Takes backing ownership only on success. Data must be independent stable
 * storage, initialized from the file, and views must not overlap. */
int posix_kernel_file_add_view(posix_file_object *object, uint64_t offset,
                               size_t length, uint8_t *data, void *backing,
                               void (*release)(void *));
void posix_kernel_file_sync_views(posix_file_object *object);
/* With no external backing users, publish valid bytes, detach the owned view
 * and release its backing. The caller owns that lifetime precondition. */
int posix_kernel_file_remove_view(posix_file_object *object, posix_file_view *view);
/* Nonallocating mapping commit: reset only non-file bytes in this range. */
void posix_kernel_file_zero_view_tails(posix_file_object *object,
                                      uint64_t offset, uint64_t length);
int posix_kernel_file_write_object(posix_kernel *kernel,
                                   posix_file_object *object,
                                   uint64_t offset, const void *buf,
                                   size_t count);

/* Write up to count bytes to fd.  Returns bytes written (> 0) or
   negative errno (-POSIX_EBADF, -POSIX_EAGAIN, -POSIX_EPIPE). */
int posix_kernel_write(posix_kernel *kernel, int fd,
                       const void *buf, int count);

/* --- Select/pselect --- */

/* Synchronous select.  fd sets are in/out: on input they contain the
   interest bits; on output only the ready bits remain.
   timeout may be NULL (indefinite wait) or point to {0,0} (poll).
   Returns the total ready-bit count across all output sets,
   0 when nothing is ready and the timeout is zero,
   -POSIX_EAGAIN when a wait was registered for the scheduler, or negative
   errno on error
   (-POSIX_EINVAL, -POSIX_EBADF). */
int posix_kernel_select(posix_kernel *kernel, int nfds,
                        posix_fd_set *readfds, posix_fd_set *writefds,
                        posix_fd_set *exceptfds, const posix_timeval *timeout);

/* pselect.  Same wait semantics as select but with a timespec timeout (const
   per POSIX) and an optional temporary signal mask. */
int posix_kernel_pselect(posix_kernel *kernel, int nfds,
                         posix_fd_set *readfds, posix_fd_set *writefds,
                         posix_fd_set *exceptfds,
                         const posix_timespec *timeout,
                         const posix_sigset *sigmask);

#endif /* WASTE_POSIX_KERNEL_H */
