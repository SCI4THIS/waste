# Guest process spawning

`posix_spawn` and `posix_spawnp` launch a fresh guest image through the shared C
engine. The libc wrapper returns an error number and preserves the calling
thread's errno. A failed launch leaves its PID output unchanged. Successful
children are ordinary guest processes, usable with the existing wait, pipe,
signal and process-group APIs.

The versioned `waste_kernel.spawn_v1` import copies bounded argv/environment
vectors, attributes and ordered file actions before returning `EXEC_YIELD`.
Its request belongs to the calling thread. The process driver prepares an
empty child image and private kernel descriptor table, commits the image, then
writes the PID and publishes the process. The parent evaluator and address
space are retained without a fork copy. Candidate PIDs are retired even on
later failure; a module start may have observed that identity. Checkpointing a
pending request is rejected. Completion consumes and frees that request once.

The engine supports resetting effective IDs to real IDs, process-group
selection, default signal dispositions and a starting signal mask. Caught
handlers reset on image replacement; ignored dispositions remain unless an
explicit default action overrides them. Masks, credentials, descriptors,
working directory and resource limits otherwise follow the existing process
rules. The child has no inherited alarm or pending signal notifications.

File actions execute in order before close-on-exec processing:

- Close ignores an already-closed descriptor within the current valid range.
- Duplication retains the source OFD and clears close-on-exec, including when
  source and target are the same descriptor.
- Open copies its pathname when added, closes an existing target first, and
  installs the opened file at that target.

Descriptors and signal state remain private to the child. OFD offsets, pipes
and filesystem objects retain their ordinary shared semantics. Namespace
preparation rollback does not undo filesystem effects of file actions or
module starts. The ABI bounds one launch to 128 actions, the configured
argv/environment limits and the 256-byte pathname representation. Descriptor
admission uses the current enforced `RLIMIT_NOFILE`.

`posix_spawnp` searches the parent's PATH, passing the supplied environment to
the child. Missing PATH uses `/bin:/usr/bin`; empty components use the current
directory. Missing/non-directory candidates are skipped and permission denial
is retained. Arbitrary text returns ENOEXEC. Explicit, bounded interpreter
scripts resolve through the same loader, including nested interpreters and
one optional interpreter argument. `/bin/sh` is an authored executable wrapper
around the installed Bash in POSIX mode.

Real-time scheduling attributes return ENOSYS; unknown attribute bits return
EINVAL. `POSIX_SPAWN_USEVFORK` is accepted without requiring an address-space
sharing optimization. Synchronous signal callbacks, loader starts and WAST
handler callers cannot suspend to spawn and return ENOSYS. A full-runtime
application can spawn a WAST child through `/bin/wast`. The standalone binary
profile retains its existing lack of a text interpreter.

## Verification

`make -C src/aux test-java-zero-spawn` builds real shared-v1 C++ and legacy C
executables. Native Bash passes 168 and 26 parent assertions, plus the two
assertions in spawned WAST children. The production worker and actual offline
Chromium report all 197 assertions including the launcher. Checks cover fresh
globals, copied paths/arguments/environment, shell scripts, PATH search,
permission and format errors, ordered pipe/open/dup/close actions, signal and
process-group state, concurrent pthread callers and live-task refusal/retry.

Use `--java-zero-spawn=build/aux/java/zero/spawn-probes` with
`src/html-rt/test/offline-browser.cjs`, `embedding.mjs` and
`embedding-browser.cjs`. The standalone consumers pass `portable` to the same
executables: their file-action case launches installed `true`, while the full
runtime scenario retains WAST-child coverage. Native/direct/Node-worker and
actual offline Blob-worker results match all 664 shared and 96 legacy bytes.

The private native/browser lifecycle suite checks wire validation, copied
ownership after guest mutation, pending-request/checkpoint lifetime, fresh
kernel/image separation, child-only attributes and PID retirement. Native
allocation injection covers all six input-copy and two child-kernel allocation
points, including cleanup and same-process retry. Common exec-preparation and
commit allocation probes also run; this is not an exhaustive fault sweep of
every complete spawn-driver path. Evidence lives under
`build/engine/logs/java-spawn-*` and `spawn-probes/report.json`.

These capabilities remove a HotSpot compilation barrier. They do not establish
Java ProcessBuilder, JVM startup, native-library registration, safepoint/GC
integration or PlantUML execution.

The close and same-fd duplication cases follow the behavior documented in
[glibc's spawn implementation](https://github.com/bminor/glibc/blob/master/sysdeps/unix/sysv/linux/spawni.c).
