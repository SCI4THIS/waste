# Guest large-file ABI and positional I/O

The default wasm32 ABI retains four-byte `off_t` and the existing installed
binary interfaces. Compile with `_FILE_OFFSET_BITS=64` before including any
SDK header to select eight-byte signed offsets and separate large-file
symbols. This selection works with both legacy and shared-v1 memory profiles;
all translation units exchanging offset-bearing objects must agree on it.
`off64_t` is always an eight-byte signed type, and explicit wide entrypoints
are also available to default-profile code. Pointers, `int` and `long` remain
four bytes. `struct stat` remains its existing 128-byte layout with 64-bit
size and timestamp fields.

| Source interface | Default target | `_FILE_OFFSET_BITS=64` target |
| --- | --- | --- |
| `lseek` | `lseek` | `lseek64` |
| `pread` / `pwrite` | `pread` / `pwrite` | `pread64` / `pwrite64` |
| `ftruncate` | `ftruncate` | `ftruncate64` |
| `fseeko` / `ftello` | `fseeko` / `ftello` | `fseeko64` / `ftello64` |
| `fcntl` | `fcntl` | `fcntl64` |
| `posix_fallocate` / `posix_fadvise` | original names | corresponding `64` names |
| `copy_file_range` / `splice` | original names | corresponding `64` names; still return `ENOSYS` |

New source maps `vfzprintf` and `vzprintf` to wide-result `vfzprintf64` and
`vzprintf64` in both profiles. Old i32-result exports remain for already
installed guests. The current formatter still has its existing `INT_MAX`
output bound; a wider result ABI does not remove that bound.

## Cursor and buffer ownership

The engine owns unsigned 64-bit descriptor cursors constrained to `INT64_MAX`.
`seek_v1(fd, signed_offset, whence, maximum) -> i64` accepts a maximum of
`INT32_MAX` or `INT64_MAX`. It checks relative arithmetic and result width
before changing the cursor. A narrow query of an unrepresentable current
position returns `EOVERFLOW` without moving it. Duplicate descriptors retain
one shared cursor. A seek alone neither extends nor allocates a file.

`pread_v1` and `pwrite_v1` have the strict scalar signature
`(fd:i32, buffer:i32, count:i32, offset:i64) -> i32`. They transfer requested available bytes using
4,096-byte scratch chunks, returning the actual transfer length. A complete
buffer is checked before file/output publication. Callers must still handle
EOF and errors; the scratch bound does not impose an artificial short read. Counts
above `INT_MAX` and negative offsets return `EINVAL`. Readable/writable
regular-file ownership is checked even for zero-count calls; pipes return
`ESPIPE`. EOF returns zero without touching the destination.

Positional calls never move the descriptor cursor. `pwrite` uses its explicit
position even when the shared descriptor has `O_APPEND`. The complete input is
checked before file publication, then copied through bounded scratch. `pread` prepares all actual output
pages before copying a byte, including copy-on-write allocation; a bad output
range returns `EFAULT` without a partially copied result. Kernel error numbers
cross the versioned boundary negatively, and the public wrappers return
`-1`/errno. Successful calls preserve errno. No host pointer, scratch buffer
or guest address survives an import, and no seek/read/restore sequence is used.

The current mount materializes file contents in memory. Its portable per-file
bound is `WASTE_FILE_MAX_BYTES` (`UINT32_MAX` bytes), with potentially smaller
session filesystem budgets. Wide cursors beyond that storage bound are valid
and read EOF; writes, truncation or allocation beyond it return `EFBIG` before
allocation. This provides wide offset arithmetic without claiming sparse or
unbounded backing storage. Ordinary writes also check their end position
before narrowing to an allocation size.

## Streams, locks and allocation

Wide stream positions retain buffered input and pushback correction. Successful
seeks clear EOF/pushback and buffered input only after the descriptor seek
succeeds. A failed seek leaves that state intact. `ftell` keeps its four-byte
`long` result and reports `EOVERFLOW` for a wider position; `ftello64` preserves
all bits. Recursive shared-v1 FILE locks cover these operations.

| Record layout | Bytes | `l_start` | `l_len` | `l_pid` |
| --- | --- | --- | --- | --- |
| Default `struct flock` | 16 | 4 | 8 | 12 |
| Large-file `struct flock`, explicit `struct flock64` | 32 | 8 | 16 | 24 |

The `fcntl64_v1(i32, i32, i32) -> i32` adapter copies the wide layout into the
same engine lock manager. Finite ranges retain checked signed-64 arithmetic;
a zero length still means through the end of the file and beyond. Conflicting
ranges that a legacy query cannot represent return `EOVERFLOW` without writing
its output. Blocking waits retain their resolved full-width range and existing
signal/restart/close ownership.

`posix_fallocate` allocates real, zero-filled backing for any extension while
preserving previous contents, larger existing size and the descriptor cursor.
It returns error numbers directly without changing errno. Invalid ranges,
nonwritable descriptors, storage bounds and allocation failures remain errors.
Session resource ceilings retain their existing whole-session policy.
`posix_fadvise` validates its descriptor, nonnegative range and advice selector.
The entirely resident mount may ignore the hint; it has no read-ahead or eviction
policy. It also returns error numbers directly and preserves errno.

Deferred pthread cancellation remains open; these calls do not claim the
complete POSIX cancellation-point contract.

## Verification

`make -C src/aux test-libc-largefile-abi` checks C layouts, selected prototypes,
include order and actual provider signatures for both offset widths and memory
profiles. It needs both installed providers. The normal SDK gate invokes it too.
`test-java-zero-file` uses the configured Zero target flags, including
`_FILE_OFFSET_BITS=64`, and a separately compiled narrow declaration. Canonical
WAST observations are under `src/vfs/root/test/system/java-runtime/zero-file*`.
Portable buffer/fault/import-type regressions live in
`src/vfs/root/test/engine-regressions/positional-io.wast`; private kernel ownership
and overflow checks remain in `diy-posix-test/posix-kernel.c`.

The ABI selection and positional-call contracts follow the documented
[GNU large-file interfaces](https://sourceware.org/glibc/manual/latest/html_node/I_002fO-Primitives.html)
and [file-position interfaces](https://sourceware.org/glibc/manual/latest/html_node/File-Position-Primitive.html).
These references do not establish full libc or POSIX conformance for WASTE.
