# Guest virtual memory and the Zero backend

The process capsule owns address-space regions and retained file mappings.
Its primary memory owns a sparse page table, mapping permissions and retained
backing pages. Wasm `memory.size` describes the linear heap, independently of
this virtual extent. A mapped demand-zero page, a mapped `PROT_NONE` page, an
unmapped hole and an engine-owned reservation are distinct states.

## Anonymous reservations and replacement

`MAP_NORESERVE` records the guest's demand-backed policy. Anonymous mappings
already defer physical backing until a write; this flag does not promise swap
space or host RAM. Reserving or reading untouched zero pages does not charge
resident pages. Writes and COW copies use the normal session memory budget and
can fail independently of successful reservation/protection changes. The
engine has no host swap reservation policy.

Mapping addresses and lengths are unsigned wasm32 values; offsets retain their
separate signed i64 ABI. Explicit mappings can use addresses above 2 GiB and
lengths above INT32_MAX, subject to the process layout and 4-GiB extent. Ordinary
automatic placement retains the existing lower-half preference for installed
consumers. Mapping and protection changes do not grow `memory.size`.

`MAP_FIXED_NOREPLACE` rejects collisions without changing the old mapping.
`MAP_FIXED` supports private/shared anonymous and file mappings with their
requested protection. A private anonymous replacement uses fresh demand-zero
storage. It can span several mapping fragments or holes. Engine-owned image,
heap, startup, stack and TLS regions cannot be replaced; placement checks run
before incoming backing is acquired.
The two fixed-placement flags are mutually exclusive.

File mappings and shared anonymous mappings prepare their backing before one
common capsule/executor commit. Private file pages copy current valid file
bytes into independent owned storage; shared file pages retain inode views;
shared anonymous pages start zeroed with shared identity even before first
access or fork. Pure private anonymous reservations remain demand-backed.
Preparing new backing can require temporary budget headroom while old pages
are still live. Budget refusal preserves the old mapping and permits retry.

The transaction prepares new capsule regions, split retained file records,
memory-mapping metadata and any enlarged virtual page/protection tables before
discarding backing. Failure preserves the old table pointers and virtual extent
as well as bytes, permissions, references, dirty state and output address.
Prepared backing entries and the incoming inode transfer only on success;
failure cleanup releases them without allocating. The nonallocating commit
invalidates atomic-wait/scalar-result interests while old bytes are still live,
retires only replaced pages and publishes both metadata views. Fork peers
retain their own old private pages. Replacing a shared page with a view of the
same inode/offset retains its identity throughout the transaction.
Replacing part of a file mapping removes only the affected ownership record;
unaffected fragments retain their file offsets and references. The guest import
uses the existing shared-file synchronization path in a non-yielding commit
hook after every fallible preparation has succeeded. Preparation of a new
shared page does not flush unrelated views of the same inode. Coherent input
reads may publish current view bytes to inode storage; old mapped bytes and
dirty flags remain intact until commit.

Full protection bits are validated before narrowing to internal flags. Anonymous
mapping publishes its requested protection directly, so PROT_NONE does not
require a second allocation after publication. Public `mprotect` and `munmap`
return -1/errno on failure, including zero-length input. No host mmap, browser
shared memory or cross-origin isolation is involved. The
[Linux mmap description](https://man7.org/linux/man-pages/man2/mmap.2.html)
provides the fixed-placement and no-reserve terminology; this guest profile
does not claim all Linux mapping modes or host overcommit behavior.

Shared regular-file mappings use inode-owned backing views. Separate mappings
and fork peers retain the same backing page. The kernel uses bounded byte
ranges and an opaque backing-release callback; it does not depend on executor
page types or store guest pointers. Descriptor reads, positional reads, private
mapping inputs and loader snapshots see current shared bytes before `msync`.
Descriptor writes refresh only their changed range, preserving unrelated mapped
writes. Append and growth preserve bytes below the old EOF and zero newly
exposed file bytes. Shrink and `O_TRUNC` clear discarded backing bytes, so
regrowth cannot resurrect them. Detached shared-memory namespace snapshots copy
current bytes into independent inode storage.

Writeback through a read-only alias can flush bytes dirtied through another
writable alias. It does not require write permission on the synchronizing
mapping's original descriptor. Admission of shared writable access remains
checked by `mmap` and `mprotect`; adding write access to a shared mapping opened
read-only returns `EACCES`. The compiled observer reproduces the former
`msync`/`munmap` refusal and verifies both successful writeback and this retained
protection boundary after the original descriptors close.

The inode owns one backing reference, while bound memories and explicit C
callers own external page interests. There is no per-store file/page cache.
`native_store_shared_file_page` returns an owned temporary reference: release
it after binding a memory or when preparation fails. The final external release
invokes a generic page-idle hook, publishes valid file bytes and retires the
inode view and its page charge without allocation. Closing/unlinking the last
name/descriptor and retiring the final mapping also returns the inode payload
charge. A linked inode retains its written bytes after resident backing retires;
a fork peer keeps the shared page charged until its mapping is retired.

The inode release hook first clears the page's borrowed idle context, so an
independent C page interest can safely survive inode or store destruction. A
page-idle hook may free the page: the executor must not access it after the
callback returns. The session resource policy must outlive all retained inodes
and page interests. Allocation refusal at page-object, page-data or inode-view
creation publishes no view or output and returns the page charge. Private
sanitizer checks sweep these three points, including immediate idle flush and
charge return without store teardown.

File mapping admission permits ranges beyond EOF and empty files. Ownership
records cover the rounded mapping pages, including the rest of a page when the
requested length is only one byte. Access checks use the current inode length:
the final partial file page remains accessible, while reads or writes touching
a whole page beyond EOF produce structured `SIGBUS` metadata. The retained
internal fault-kind name is `FILE_TRUNCATED`, including initially absent pages.
A failed cross-page access preserves its destination or the writable prefix.
New backing pages have zero partial-page tails, and shared tail writes cannot
extend the file through `msync`, unmap or replacement. Synchronization covers
whole touched pages, writes only existing file bytes, and skips wholly absent pages. It can
therefore succeed after truncation to zero without reading inaccessible pages.

The [Linux mmap manual](https://man7.org/linux/man-pages/man2/mmap.2.html)
documents partial-page zero filling, non-file tail exclusion and `SIGBUS` for
whole pages past EOF. It leaves the effect of subsequent size changes on added
or removed regions unspecified. WASTE explicitly checks the current EOF after
both shrink and growth. Shared backing clears discarded bytes and zeroes newly
valid bytes on growth; private mappings retain their own snapshot bytes within
currently accessible pages. A fork child that accesses an absent page terminates
with `SIGBUS`, and its parent can reap that status and continue normally.

The HotSpot file-map hook replaces a requested range with read/write shared
backing from file offset zero. It uses the same transactional guest mapping
path, with ordinary descriptor, protection and alignment errors.
Fresh shared mapping admission resets non-file tail bytes in all aliases of
the admitted pages only after backing, protections and ownership records have
committed. This last step cannot allocate or yield. Existing file bytes and
their dirty state survive both successful and failed alias admission. A private
mapping gets its own zero tail without clearing an existing shared alias's
non-file bytes. Six injected alias-admission failures, including ownership
record growth, preserve the old bytes, dirty state, inode interests and mapping
topology; each retries successfully. Descriptor and collision refusal also
leave the existing tail unchanged.

## OpenJDK integration

The authored `wasteMemory.cpp` backend uses the public guest POSIX interfaces.
The HotSpot `memory_waste.cpp` bridge supplies reserve/attempt-at-address,
commit/uncommit, release, protect and guard methods. A requested reservation
uses NOREPLACE; uncommit replaces its anonymous pages with PROT_NONE zero
storage. Commit changes accessibility, leaving physical backing demand-driven.
Large-page hints do not select a nonexistent host huge-page facility.

Alignment uses a temporary over-reservation and releases the unused prefix and
tail. Failure cleanup never releases an already returned prefix, which another
thread could have reused. Invalid alignment, size and address arithmetic fail
explicitly. The target granule comes from the engine's `getpagesize` provider
(64 KiB), independently of the host OS page size.

`test-java-zero-memory` compiles the actual HotSpot-facing bridge and links
the same backend source into a C++ observer with the configured VM flags.
A legacy C observer calls the public mapping ABI directly. The 236 canonical
WAST assertions cover upper-half addresses, a 2.5-GiB sparse reservation,
unchanged linear size, alignment, collision/overflow/permission errors,
zero-fill after uncommit, parent/child isolation, engine-stack protection and
partial replacement of a real file mapping. The shared observer also verifies
two live file mappings, descriptor read/write coherence before `msync`, a fresh
private copy, shared fork writes, truncation/regrowth and mapping use after
unlink and close. Its EOF section checks empty-file and beyond-EOF admission,
shared/private/offset aliases, zero tails, shrink/regrowth, writeback without
file growth, and ten child `SIGBUS` terminations followed by parent reuse.
Its fresh-alias section checks shared tail reset, private-tail isolation,
unchanged bytes on collision/descriptor refusal and use after unlink/close.
The browser scenario adds its
launcher assertion. Standalone direct, Node worker and offline file/Blob-worker
consumers compare 832 shared and 96 legacy observation bytes to native output.
The fixed-mapping section checks private/shared file replacement, file offsets,
outside fragments, readonly shared permissions, writable private copies from
readonly descriptors, `PROT_NONE`, shared anonymous zero identity across fork,
engine-stack refusal, same-inode tail reset and use after unlink/close.
The backend section also checks aligned two-page replacement, immediate
descriptor coherence, closed/unlinked backing lifetime and zeroed address
reuse. Readonly files, invalid descriptors and misaligned ranges preserve the
old writable bytes. Successful replacement preserves errno.
Select `--java-zero-memory=build/aux/java/zero/memory-probes`.

Private lifecycle checks inspect page identity, mapping splits, retained fork
backing, inode-view lifetime, snapshot isolation, backing charges and
protection-fault classification. The EOF checks verify rounded one-byte records,
nonzero offsets, aligned EOF, empty-file access, cross-page read output
preservation and write rollback, including full signal/address/length/access
metadata. Native allocation injection sweeps
all three replacement allocation points, verifies complete rollback and retries
in the same process. Fixed backing sweeps add 6 private-file, 7 shared-file,
4 same-page inode, 7 absent-page same-inode, 8 shared-anonymous and
8 extending-hole allocation failures. The absent-page case reproduced premature
flushing of an unrelated dirty view before the redundant flush was removed.
They compare old bytes, permissions, dirty flags, file interests, all metadata
and page-table pointers, virtual/linear extents and physical charges, then retry
in the same process. An ordinary backing-quota refusal also preserves the old
mapping and succeeds after increasing the allowance. Existing process lifecycle,
checkpoint, scalar ownership,
atomic waits and executor regressions remain required compatibility gates.

The installed matching JVM has a focused file-backed heap gate:

```sh
make -C src/aux test-java-file-heap
make -C src/aux test-java-command-file-heap-browser
```

It runs `JavaGcPressureProbe` with `-Xms4m -Xmx16m
-XX:AllocateHeapAt=/tmp`, allocates 80 MiB across collection cycles, checks
16 live roots and collects/enqueues a weak reference. This 32-bit Zero profile
uses HotSpot's common POSIX file-heap reservation; the compiled backend
observer separately executes the requested-address hook. Reports are
`build/aux/java/file-hook-audit-report.json` and `build/java-file-hook-*.log`.

## Java NIO mapped buffers

`JavaMappedBufferProbe` exercises the installed JVM through standard Java APIs:

- Unaligned offsets, mapped capacity and the final byte of a multi-page range.
- Shared aliases and positional descriptor I/O before explicit writeback.
- Private copies whose writes and `force` leave the file unchanged.
- Whole/subrange `force`, `load`, and resident file-page queries.
- Readonly buffers/channels, refusal to extend a file through a readonly channel,
  negative ranges and invalid `force` ranges.
- Zero-length mappings, including an empty file.
- Writable mapping extension, a zero-filled gap and final-byte writeback.
- Cross-thread writes and mappings retained after channel close and unlink.

The host JDK 21 reference run, native guest and ASan/UBSan pass. The sanitizer
runner uses a five-minute allowance for the interpreted JVM; an initial
two-minute run reached its deadline without a sanitizer diagnostic. Actual offline Chromium
passes the same fixture in the self-contained Java page using only file/Blob
requests, without worker/browser errors. Run the focused gates with:

```sh
make -C src/aux test-java-mapped-buffers
make -C src/aux test-java-command-mapped-buffers-browser
```

The native full Java acceptance also includes the file-heap and mapped-buffer
probes. Evidence is `build/aux/java/mapped-buffer-audit-report.json` and
`build/java-mapped-buffer-*.log`.

## Profile limits and separate requirements

This profile implements the engine VM's memory contracts and the selected
Zero/Serial-GC mapping callers. Large pages remain unavailable. Mappings do not
establish a resident-memory guarantee for future demand writes or native
fault-based JVM recovery. The safepoint profile has separate
[acceptance evidence](guest-java-safepoints.md). Resource classes that remain unsupported retain their own open requirements
in [the Java plan](active-java.md). Fatal command containment and fresh JVM
reuse have separate [native/browser acceptance](guest-java-failures.md);
this does not add native fault-context recovery inside a failed JVM.
