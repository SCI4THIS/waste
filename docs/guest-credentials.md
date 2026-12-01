# Guest process credentials

UIDs, GIDs and supplementary groups belong to the engine-owned process
kernel. Libc getters query that kernel rather than an image-local cache, so
all threads see updates and fork/exec retain the same process credentials.
The default guest process is root; this does not change the host's identity.

`setuid`/`setgid` treat effective UID zero as privileged. A privileged update
sets real, effective and saved IDs. An unprivileged update can select only
the corresponding real or saved ID and changes only the effective ID;
other requests fail with EPERM. UINT32_MAX is reserved and rejected with
EINVAL. Ordinary exec saves current effective IDs in its private candidate
kernel, published only on successful replacement. Failed preparation leaves
the caller's entire tuple unchanged. Set-ID executable mode bits and the
other credential-changing APIs remain separate work. See the
[setuid contract](https://man7.org/linux/man-pages/man3/setuid.3p.html).

Supplementary groups are a bounded inline kernel vector. `setgroups` is
privileged, validates the whole input before publication, and supports up to
64 entries; `_SC_NGROUPS_MAX` reports that bound. The effective primary GID
is not implicitly added. `getgroups(0, ...)` queries the count without touching
the pointer. Negative/insufficient capacity fails with EINVAL, invalid memory
with EFAULT, and output storage is prepared before copying so failures do not
partially overwrite the caller's array. Values are unsigned 32-bit IDs;
the public C signature uses `gid_t` arrays. See
[getgroups](https://man7.org/linux/man-pages/man3/getgroups.3p.html) and
[setgroups](https://man7.org/linux/man-pages/man2/setgroups.2.html).

Existing directory-search and named shared-memory permission checks use
effective IDs and supplementary membership. Complete regular-file access,
ownership/sticky-bit and set-ID execution semantics are not established by
this credential gate. The public C `shm_open` wrapper now converts negative
kernel errors to -1/errno through `waste_kernel.shm_open_v1`; legacy direct
`env.shm_open` retains its documented raw-error ABI.

## Guest boundary and fixture ownership

`uname` reports the guest OS identity through `sys/utsname.h`: `WASTE`,
`development`, `WASTE guest runtime` and `wasm32`, plus the same configured
hostname returned by `gethostname`. These describe the current unversioned
guest runtime, independently of the native host or browser platform. The
five fields contain 256 bytes each, with a terminating NUL and zeroed tail.
There is no domain-name extension or public hostname setter.

The function prepares a caller-independent result and obtains the hostname
under the existing identity mutex/mutation scope before publishing it.
Concurrent fixture replacement cannot tear the copied hostname. A name of
255 bytes fits; a longer name returns -1/ENAMETOOLONG without changing output.
Missing fixture state propagates EINVAL, NULL output fails with EFAULT, and
success preserves errno. The hostname remains image-local fixture state;
this does not add a kernel hostname namespace or host-information broker.

`make -C src/aux test-java-zero-system` runs 69 compiled C++ and 11 direct
legacy-provider WAST assertions. They check ABI offsets, all identity strings,
initialized field tails, caller canaries, copied fixture ownership, boundary
and failure behavior, and 96 snapshots concurrent with 64 hostname updates.
Browser Bash adds the launcher check (81 total). Standalone direct/worker/
offline consumers compare all 268 native output bytes with
`--java-zero-system=build/aux/java/zero/system-probes`.

The scalar ABI is described by `waste/abi/credentials.h`:

| Import in waste_kernel | Result |
| --- | --- |
| `credentials_v1(i32 operation, i32 value)` | i64 unsigned ID, zero setter status, or negative errno |
| `groups_get_v1(i32 capacity, i32 output)` | i32 count or negative errno |
| `groups_set_v1(i32 count, i32 input)` | i32 zero or negative errno |

Group arrays contain little-endian u32 words. Every guest range is checked;
inputs are decoded into a bounded host array before mutation. No guest pointer
is retained. These synchronous kernel transactions do not allocate group
storage, wait, invoke foreign callbacks or expose partial credential updates.

The retained private `waste_groups_set` spelling uses the same privileged
setter. `waste_identity_set` cannot alter credentials; mismatching requested
IDs fail with EPERM. Its hostname fixture data is copied before publication,
protected with a short identity mutex/mutation scope, and retired only after
readers finish copying. Private heap bootstrap restores default account/hostname
data without resetting kernel credentials. Hostname and account fixture data
remain image-local; no public hostname setter or full account database is added.
Account record/cursor ownership is described in
[guest accounts](guest-accounts.md).

## Verification

`make -C src/aux test-java-credentials` builds/installs matching providers and
runs 114 compiled C/C++ assertions. Four workers race group-vector publication
and hostname updates, then observe a process-wide UID drop. The gate checks
privilege rejection, unchanged buffers/state on invalid requests, unsigned IDs,
supplementary-group shared-memory access, per-thread errno and a rejected
private-helper bypass. Two fork/exec cases verify private child credentials
and inheritance through a fresh image. Canonical WAST owns all expectations.

Legacy coverage comprises 28 credential, three account and 84 reentrant-account
assertions. The browser scenarios add one launcher assertion (115 and 116).
Use `--java-credentials=build/aux/java/credential-probes` with browser gates,
or the space-separated form with `embedding.mjs`, for 448-byte native parity.
Private kernel checks retain saved-ID states not yet reachable through public
set-ID exec; the exec matrix checks candidate isolation and rollback.
